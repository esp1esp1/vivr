/* Host test for heap.cpp's merging allocator (the compile arena under switch ps5-fg-arena-merge, arena2 2026-12-09).
 * run_heap_tests.sh builds heap.cpp with its allocator renamed (lsfg_malloc, ...) and LSFG_HEAP_TEST (the pool walk,
 * lsfg_heap_arena_check). Random malloc / calloc / realloc / free against a shadow model, one thread and four;
 * joining of freed neighbours; growing in place; a fragmented arena; alignment. The console's direct-memory calls are
 * mmap, the "game's heap" is glibc's, counted. */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <pthread.h>
#include <sys/mman.h>
#include <vector>

extern "C" {
void *lsfg_malloc(size_t);
void lsfg_free(void *);
void *lsfg_calloc(size_t, size_t);
void *lsfg_realloc(void *, size_t);
int lsfg_posix_memalign(void **, size_t, size_t);
void lsfg_heap_init(void *(*)(size_t), void (*)(void *), void *(*)(size_t, size_t), void *(*)(void *, size_t),
                    int (*)(void **, size_t, size_t));
void lsfg_heap_arena(void *base, size_t size);
void lsfg_heap_arena_mode(int merge);
void lsfg_heap_scope(int delta);
void lsfg_heap_arena_stats(size_t *size, size_t *used, size_t *live, size_t *peak, unsigned long long *allocs,
                           unsigned long long *full);
void lsfg_heap_arena_extra(unsigned long long *game_realloc, unsigned long long *extra_cuts, int *extra_maps,
                           unsigned long long *map_fails, size_t *extra_peak, unsigned long long *game);
bool lsfg_heap_arena_merge(unsigned long long v[12]);
int lsfg_heap_arena_check(void);
int64_t sceKernelGetDirectMemorySize(void) { return INT64_C(0x355600000); }
int32_t sceKernelAllocateDirectMemory(int64_t, int64_t, size_t, size_t, int, int64_t *phys)
{
    *phys = 0x1000;
    return 0;
}
int32_t sceKernelMapDirectMemory(void **addr, size_t len, int, int, int64_t, size_t)
{
    void *p = mmap(nullptr, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED)
        return -1;
    *addr = p;
    return 0;
}
}

static int g_sys = 0, g_sys_frees = 0;
static void *sys_malloc(size_t n) { __atomic_add_fetch(&g_sys, 1, __ATOMIC_RELAXED); return std::malloc(n); }
static void sys_free(void *p) { __atomic_add_fetch(&g_sys_frees, 1, __ATOMIC_RELAXED); std::free(p); }
static void *sys_calloc(size_t a, size_t b) { __atomic_add_fetch(&g_sys, 1, __ATOMIC_RELAXED); return std::calloc(a, b); }
static void *sys_realloc(void *p, size_t n) { __atomic_add_fetch(&g_sys, 1, __ATOMIC_RELAXED); return std::realloc(p, n); }
static int sys_pm(void **m, size_t a, size_t n) { __atomic_add_fetch(&g_sys, 1, __ATOMIC_RELAXED); return posix_memalign(m, a, n); }

static int fails = 0;
#define CHECK(c, ...)                                                                                              \
    do {                                                                                                           \
        if (!(c)) {                                                                                                \
            __atomic_add_fetch(&fails, 1, __ATOMIC_RELAXED);                                                       \
            std::printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                       \
            std::printf(__VA_ARGS__);                                                                              \
            std::printf("\n");                                                                                     \
        }                                                                                                          \
    } while (0)

static const size_t ARENA = 4u << 20;
static uint8_t *g_base = nullptr;
static bool in_first(const void *p) { return (const uint8_t *)p >= g_base && (const uint8_t *)p < g_base + ARENA; }

struct rng {
    uint64_t s;
    uint32_t next()
    {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        return (uint32_t)(s >> 16);
    }
    /* the compiler's mix: mostly small, some of a few KiB, a few up to the arena's limit (256 KiB - 1) */
    size_t size()
    {
        const uint32_t r = next() % 100u;
        return r < 70 ? next() % 512u : r < 95 ? 512u + next() % 8192u : r < 99 ? next() % 65536u : next() % 262143u;
    }
};
struct blk { uint8_t *p; size_t n; uint8_t fill; };
static bool filled(const blk &b, size_t upto)
{
    for (size_t i = 0; i < upto; i += (i < 64 || i + 64 >= upto) ? 1 : 61)
        if (b.p[i] != b.fill)
            return false;
    return true;
}

/* random operations by one thread; `spans` (one thread only): no two live blocks overlap */
static void churn(uint64_t seed, int ops, size_t live_cap, std::map<uintptr_t, size_t> *spans)
{
    rng r{seed};
    std::vector<blk> live;
    size_t live_bytes = 0;
    auto add = [&](uint8_t *p, size_t n, bool zeroed) {
        CHECK(p != nullptr, "NULL for %zu bytes", n);
        if (!p)
            return;
        CHECK(((uintptr_t)p & 15u) == 0, "%p not 16-aligned", (void *)p);
        if (zeroed)
            for (size_t i = 0; i < n; i++)
                if (p[i]) {
                    CHECK(false, "calloc: byte %zu of %zu not zero", i, n);
                    break;
                }
        if (spans) {
            auto it = spans->upper_bound((uintptr_t)p);
            if (it != spans->end())
                CHECK((uintptr_t)p + (n ? n : 1) <= it->first, "block overlaps the next one");
            if (it != spans->begin()) {
                --it;
                CHECK(it->first + it->second <= (uintptr_t)p, "block overlaps the one before");
            }
            (*spans)[(uintptr_t)p] = n ? n : 1;
        }
        const blk b{p, n, (uint8_t)(r.next() | 1u)};
        memset(p, b.fill, n);
        live.push_back(b);
        live_bytes += n;
    };
    auto drop = [&](size_t i) {
        if (spans)
            spans->erase((uintptr_t)live[i].p);
        live_bytes -= live[i].n;
        live[i] = live.back();
        live.pop_back();
    };
    for (int op = 0; op < ops; op++) {
        const uint32_t what = r.next() % 100u;
        if (live.empty() || (what < 45 && live_bytes < live_cap)) {
            const size_t n = r.size();
            if (what % 5u == 0)
                add((uint8_t *)lsfg_calloc(1, n), n, true);
            else
                add((uint8_t *)lsfg_malloc(n), n, false);
        } else if (what < 60) {
            const size_t i = r.next() % live.size();
            const blk b = live[i];
            const size_t n = r.next() % 4u == 0 ? b.n / 2u : b.n + r.size() / 4u;
            CHECK(filled(b, b.n), "contents changed before realloc (%zu bytes)", b.n);
            uint8_t *const q = (uint8_t *)lsfg_realloc(b.p, n);
            CHECK(q != nullptr, "realloc %zu -> %zu NULL", b.n, n);
            if (!q)
                continue;
            const blk kept{q, b.n < n ? b.n : n, b.fill};
            CHECK(filled(kept, kept.n), "realloc %zu -> %zu lost the contents", b.n, n);
            drop(i);
            add(q, n, false);
        } else {
            const size_t i = r.next() % live.size();
            CHECK(filled(live[i], live[i].n), "contents changed before free (%zu bytes)", live[i].n);
            lsfg_free(live[i].p);
            drop(i);
        }
        if (spans && op % 20000 == 0) {
            const int bad = lsfg_heap_arena_check();
            CHECK(bad == 0, "the pools are not sound after %d operations (rule %d)", op, bad);
        }
    }
    for (const blk &b : live) {
        CHECK(filled(b, b.n), "contents changed at the end (%zu bytes)", b.n);
        lsfg_free(b.p);
    }
    if (spans)
        spans->clear();
}
struct targ { uint64_t seed; };
static void *thread_main(void *a)
{
    churn(((targ *)a)->seed, 150000, 1u << 20, nullptr);
    return nullptr;
}
static unsigned long long merge_v(int i)
{
    unsigned long long v[12];
    lsfg_heap_arena_merge(v);
    return v[i];
}
static size_t live_now()
{
    size_t size, used, live, peak;
    unsigned long long allocs, full;
    lsfg_heap_arena_stats(&size, &used, &live, &peak, &allocs, &full);
    return live;
}

int main()
{
    lsfg_heap_init(sys_malloc, sys_free, sys_calloc, sys_realloc, sys_pm);
    g_base = (uint8_t *)mmap(nullptr, ARENA, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    lsfg_heap_arena(g_base, ARENA);
    lsfg_heap_arena_mode(1);
    unsigned long long v[12];
    CHECK(lsfg_heap_arena_merge(v), "the merging allocator is not on");
    lsfg_heap_scope(1);
    const size_t whole = ARENA - 16u;

    /* 1. neighbours join: three blocks side by side, freed outer ones first, leave one free block of the whole arena */
    uint8_t *a = (uint8_t *)lsfg_malloc(1000), *b = (uint8_t *)lsfg_malloc(1000), *c = (uint8_t *)lsfg_malloc(1000);
    CHECK(a && b && c && in_first(a) && in_first(b) && in_first(c), "three blocks from the first arena");
    CHECK(b == a + 1008 + 16 && c == b + 1008 + 16, "blocks are not cut side by side (%p %p %p)", (void *)a, (void *)b, (void *)c);
    lsfg_free(a);
    lsfg_free(c);
    CHECK(merge_v(6) == whole - 1008u - 32u, "free bytes %llu with one block of 1008 between two free ones", merge_v(6));
    lsfg_free(b);
    CHECK(merge_v(7) == whole && merge_v(6) == whole, "after freeing all three: largest free %llu of %zu", merge_v(7), whole);
    CHECK(lsfg_heap_arena_check() == 0, "pools not sound (rule %d)", lsfg_heap_arena_check());

    /* 2. sizes: zero, one, every small one - 16-aligned, usable to the last byte, freed back to one block */
    {
        std::vector<uint8_t *> v2;
        for (size_t n = 0; n <= 2100; n += n < 300 ? 1 : 37) {
            uint8_t *p = (uint8_t *)lsfg_malloc(n);
            CHECK(p && ((uintptr_t)p & 15u) == 0, "malloc(%zu) -> %p", n, (void *)p);
            memset(p, 0xa5, n);
            v2.push_back(p);
        }
        void *m = nullptr;
        CHECK(lsfg_posix_memalign(&m, 16, 300) == 0 && in_first(m), "posix_memalign(16) not from the arena");
        lsfg_free(m);
        const int sys = g_sys;
        CHECK(lsfg_posix_memalign(&m, 64, 300) == 0 && !in_first(m) && g_sys == sys + 1 && ((uintptr_t)m & 63u) == 0,
              "posix_memalign(64) is the game's heap's, as with the size classes");
        lsfg_free(m);
        for (uint8_t *p : v2)
            lsfg_free(p);
        CHECK(merge_v(7) == whole, "after the sizes: largest free %llu of %zu", merge_v(7), whole);
    }

    /* 3. realloc: grows where it lies while the block after it is free, moves (contents kept) when it is not */
    {
        uint8_t *p = (uint8_t *)lsfg_malloc(100);
        memset(p, 7, 100);
        uint8_t *q = (uint8_t *)lsfg_realloc(p, 5000);
        CHECK(q == p, "realloc with free space behind moved the block");
        uint8_t *wall = (uint8_t *)lsfg_malloc(100);
        uint8_t *r2 = (uint8_t *)lsfg_realloc(q, 9000);
        CHECK(r2 && r2 != q, "realloc against a block in use did not move");
        bool kept = r2 != nullptr;
        for (int i = 0; kept && i < 100; i++)
            kept = r2[i] == 7;
        CHECK(kept, "realloc lost the contents");
        CHECK(lsfg_realloc(r2, 10) == r2, "a smaller realloc moved the block");
        lsfg_free(r2);
        lsfg_free(wall);
        lsfg_free(wall); /* a second free: counted, not passed on, the pools stay sound */
        CHECK(merge_v(8) == 1, "a second free of a block: %llu counted (want 1)", merge_v(8));
        CHECK(merge_v(7) == whole && lsfg_heap_arena_check() == 0, "after realloc: largest free %llu", merge_v(7));
    }

    /* 4. a fragmented arena: filled with 64-byte blocks, every other one freed - half of it free and no 4 KiB block;
     * the 4 KiB request takes an extra arena. The other half freed: the whole arena is one block again */
    {
        std::vector<uint8_t *> v4;
        for (;;) {
            uint8_t *p = (uint8_t *)lsfg_malloc(64);
            if (!in_first(p)) {
                lsfg_free(p);
                break;
            }
            v4.push_back(p);
        }
        CHECK(v4.size() == whole / 80u || v4.size() == whole / 80u + 1, "%zu blocks of 64 in the arena", v4.size());
        for (size_t i = 0; i < v4.size(); i += 2)
            lsfg_free(v4[i]);
        CHECK(merge_v(6) >= whole / 3u && merge_v(7) <= 64u + 16u + 64u, "fragmented: free %llu, largest %llu", merge_v(6),
              merge_v(7));
        uint8_t *big = (uint8_t *)lsfg_malloc(4096);
        CHECK(big && !in_first(big), "a 4 KiB block out of 64-byte holes");
        unsigned long long gr, cuts, mf, game;
        int maps;
        size_t xp;
        lsfg_heap_arena_extra(&gr, &cuts, &maps, &mf, &xp, &game);
        CHECK(maps == 1 && game == 1, "extra arenas %d, game's heap %llu (want 1, and the 64-aligned block above)", maps, game);
        for (size_t i = 1; i < v4.size(); i += 2)
            lsfg_free(v4[i]);
        lsfg_free(big);
        CHECK(merge_v(7) == whole, "after freeing the holes' neighbours: largest free %llu of %zu", merge_v(7), whole);
        uint8_t *again = (uint8_t *)lsfg_malloc(200000);
        CHECK(in_first(again), "a 200 KiB block does not come from the first arena once it is whole again");
        lsfg_free(again);
    }

    /* 5. random operations against the shadow model, ~2 MiB live in a 4 MiB arena: the extra arenas come and go */
    {
        std::map<uintptr_t, size_t> spans;
        const int sys = g_sys, sysf = g_sys_frees;
        churn(0x9E3779B97F4A7C15ull, 400000, 3u << 20, &spans);
        CHECK(g_sys == sys && g_sys_frees == sysf, "the game's heap was used inside the scope (%d calls, %d frees)",
              g_sys - sys, g_sys_frees - sysf);
        CHECK(live_now() == 0, "live %zu after freeing everything", live_now());
        CHECK(merge_v(7) == whole && merge_v(8) == 1, "after the churn: largest free %llu of %zu, bad frees %llu",
              merge_v(7), whole, merge_v(8));
        CHECK(lsfg_heap_arena_check() == 0, "pools not sound (rule %d)", lsfg_heap_arena_check());
    }

    /* 6. four threads at once (the compile thread, its caller and whoever else allocates while a scope is open) */
    {
        pthread_t th[4];
        targ ta[4];
        for (int i = 0; i < 4; i++) {
            ta[i].seed = 0xD1B54A32D192ED03ull * (uint64_t)(i + 1);
            pthread_create(&th[i], nullptr, thread_main, &ta[i]);
        }
        for (int i = 0; i < 4; i++)
            pthread_join(th[i], nullptr);
        CHECK(live_now() == 0, "live %zu after the threads", live_now());
        CHECK(merge_v(7) == whole && lsfg_heap_arena_check() == 0, "after the threads: largest free %llu, rule %d",
              merge_v(7), lsfg_heap_arena_check());
        CHECK(merge_v(9) == 5, "threads that took arena blocks: %llu (want 5)", merge_v(9));
    }
    lsfg_heap_scope(-1);
    /* 7. after the scope: an arena block grows in place or moves to the game's heap, and is still freed here */
    {
        lsfg_heap_scope(1);
        uint8_t *p = (uint8_t *)lsfg_malloc(64);
        uint8_t *wall = (uint8_t *)lsfg_malloc(64);
        lsfg_heap_scope(-1);
        memset(p, 9, 64);
        const int sys = g_sys;
        uint8_t *q = (uint8_t *)lsfg_realloc(p, 4000);
        CHECK(q && !in_first(q) && g_sys == sys + 1 && q[63] == 9, "outside a scope a moved block goes to the game's heap");
        lsfg_free(q);
        lsfg_free(wall);
        CHECK(merge_v(7) == whole, "at the end: largest free %llu of %zu", merge_v(7), whole);
    }
    unsigned long long gr, cuts, mf, game;
    int maps;
    size_t xp;
    lsfg_heap_arena_extra(&gr, &cuts, &maps, &mf, &xp, &game);
    lsfg_heap_arena_merge(v);
    std::printf("%s: extra arenas %d (peak %zu KiB), %llu blocks from them, %llu reallocs grown in place, game's heap in "
                "a scope %llu\n",
                fails ? "FAILED" : "all merging allocator checks passed", maps, xp >> 10, cuts, v[10], game);
    return fails ? 1 : 0;
}
