/* Host test for heap.cpp's compile abort (switch ps5-fg-arena-abort, arena2 2026-12-09): a request inside a compile
 * scope that nothing can serve raises SIGABRT on the driver's compile thread - here a thread built as
 * driver/ps5vk_pipeline.c builds its own: a 32 MiB stack from this heap, handlers for SIGABRT, sigsetjmp around the
 * "compile" - and nowhere else. argv[1]: "classes" or "merge" (the arena's allocator), argv[2]: "real" (the arena
 * full, no extra arena, the game's heap refusing) or "test" (lsfg_heap_abort_test's budget). */
#include <csetjmp>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <pthread.h>
#include <sys/mman.h>

extern "C" {
void *lsfg_malloc(size_t);
void lsfg_free(void *);
void lsfg_heap_init(void *(*)(size_t), void (*)(void *), void *(*)(size_t, size_t), void *(*)(void *, size_t),
                    int (*)(void **, size_t, size_t));
void lsfg_heap_arena(void *base, size_t size);
void lsfg_heap_arena_mode(int merge);
void lsfg_heap_abort_mode(int on);
void lsfg_heap_abort_test(long long bytes);
int lsfg_heap_compile_dead(void);
void lsfg_heap_abort_stats(unsigned long long v[4]);
void lsfg_heap_scope(int delta);
static bool g_kernel_refuses = false; /* no more direct memory (the extra arenas) */
int64_t sceKernelGetDirectMemorySize(void) { return INT64_C(0x355600000); }
int32_t sceKernelAllocateDirectMemory(int64_t, int64_t, size_t, size_t, int, int64_t *phys)
{
    if (g_kernel_refuses)
        return (int32_t)0x8002000c;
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

static bool g_game_refuses = false; /* the game's heap is full */
static void *sys_malloc(size_t n) { return g_game_refuses ? nullptr : std::malloc(n); }
static void sys_free(void *p) { std::free(p); }
static void *sys_calloc(size_t a, size_t b) { return g_game_refuses ? nullptr : std::calloc(a, b); }
static void *sys_realloc(void *p, size_t n) { return g_game_refuses ? nullptr : std::realloc(p, n); }
static int sys_pm(void **m, size_t a, size_t n) { return g_game_refuses ? 12 : posix_memalign(m, a, n); }

static int fails = 0;
#define CHECK(c, ...)                                                                                              \
    do {                                                                                                           \
        if (!(c)) {                                                                                                \
            fails++;                                                                                               \
            std::printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                       \
            std::printf(__VA_ARGS__);                                                                              \
            std::printf("\n");                                                                                     \
        }                                                                                                          \
    } while (0)

/* the driver's wrapper (ps5vk_compile_worker), with a "compiler" that allocates 1 KiB blocks and writes through each
 * without a check, as Mesa does */
static sigjmp_buf g_jump;
static void on_abort(int) { siglongjmp(g_jump, 1); }
struct call { bool handlers; int blocks; bool aborted; int got; bool null_seen; };
static void *compile_worker(void *a)
{
    call *const c = (call *)a;
    struct sigaction act, saved;
    memset(&act, 0, sizeof(act));
    act.sa_handler = on_abort;
    sigemptyset(&act.sa_mask);
    if (c->handlers)
        sigaction(SIGABRT, &act, &saved);
    if (!c->handlers || sigsetjmp(g_jump, 1) == 0) {
        for (int i = 0; i < c->blocks; i++) {
            volatile unsigned char *p = (volatile unsigned char *)lsfg_malloc(1000);
            if (!p) { /* Mesa would write here and the game would close */
                c->null_seen = true;
                break;
            }
            p[0] = 1;
            c->got = i + 1;
        }
    } else
        c->aborted = true;
    if (c->handlers)
        sigaction(SIGABRT, &saved, nullptr);
    return nullptr;
}
static call compile(bool handlers, int blocks)
{
    call c{handlers, blocks, false, 0, false};
    void *const stack = lsfg_malloc(32u << 20);
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstack(&at, stack, 32u << 20);
    pthread_t th;
    pthread_create(&th, &at, compile_worker, &c);
    pthread_attr_destroy(&at);
    pthread_join(th, nullptr);
    lsfg_free(stack);
    return c;
}
static unsigned long long stat(int i)
{
    unsigned long long v[4];
    lsfg_heap_abort_stats(v);
    return v[i];
}

int main(int argc, char **argv)
{
    const bool merge = argc > 1 && !strcmp(argv[1], "merge"), test = argc > 2 && !strcmp(argv[2], "test");
    lsfg_heap_init(sys_malloc, sys_free, sys_calloc, sys_realloc, sys_pm);
    const size_t arena = 1u << 20;
    lsfg_heap_arena(mmap(nullptr, arena, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0), arena);
    lsfg_heap_arena_mode(merge ? 1 : 0);
    lsfg_heap_abort_mode(1);
    void *const warm = lsfg_malloc(32u << 20); /* the heap's chunk for the compile stacks, before the kernel refuses */
    lsfg_free(warm);
    lsfg_heap_scope(1);
    if (test) {
        /* the test switch: memory everywhere, the compile thread's budget 100 KiB, then its next request aborts it */
        lsfg_heap_abort_test(100 * 1024);
        const call c = compile(true, 5000);
        CHECK(c.aborted && !c.null_seen, "the test did not abort the compile (aborted %d, NULL seen %d)", c.aborted, c.null_seen);
        CHECK(c.got >= 100 && c.got <= 105, "blocks before the abort: %d (want ~102: 100 KiB of 1000-byte blocks)", c.got);
        CHECK(lsfg_heap_compile_dead() == 1 && stat(1) == 1, "dead %d, aborted %llu (want 1, 1)", lsfg_heap_compile_dead(), stat(1));
        /* the test is spent: the next "compile" (the module's guard would refuse it) gets its memory, no signal */
        const call d = compile(true, 300);
        CHECK(!d.aborted && d.got == 300, "after the test: aborted %d, %d of 300 blocks", d.aborted, d.got);
    } else {
        /* 1. a full arena, no extra arena to be had, the game's heap full: another thread's request gets NULL, no signal */
        g_kernel_refuses = true;
        g_game_refuses = true;
        int filled = 0;
        while (lsfg_malloc(1000))
            filled++;
        CHECK(filled > 600 && filled < 1100, "blocks of 1000 in a 1 MiB arena less its reserve: %d", filled);
        CHECK(lsfg_heap_compile_dead() == 0 && stat(1) == 0 && stat(2) >= 1, "a bystander's failure: dead %d, aborted %llu, not aborted %llu",
              lsfg_heap_compile_dead(), stat(1), stat(2));
        /* 2. the compile thread without the driver's handlers (its sigaction failed): NULL as before, the process lives */
        const call n = compile(false, 10);
        CHECK(!n.aborted && n.null_seen && n.got == 0, "no handlers: aborted %d, NULL seen %d, got %d", n.aborted, n.null_seen, n.got);
        CHECK(lsfg_heap_compile_dead() == 0, "no handlers: the compiler was marked dead");
        /* 3. the compile thread under the driver's handlers: aborted, never handed a NULL */
        const call c = compile(true, 10);
        CHECK(c.aborted && !c.null_seen && c.got == 0, "aborted %d, NULL seen %d, got %d", c.aborted, c.null_seen, c.got);
        CHECK(lsfg_heap_compile_dead() == 1 && stat(1) == 1 && stat(3) == 0, "dead %d, aborted %llu, came back %llu",
              lsfg_heap_compile_dead(), stat(1), stat(3));
        /* 4. the reserve: the failure paths get memory after the abort, with everything else still full */
        int after = 0;
        while (after < 1000 && lsfg_malloc(1000))
            after++;
        CHECK(after >= 200 && after <= 256, "blocks of 1000 from the 256 KiB reserve after the abort: %d", after);
        /* 5. dead stays dead: a further failure on a compile thread is NULL, no second signal */
        const call e = compile(true, 10);
        CHECK(!e.aborted && e.null_seen && stat(1) == 1, "after the abort: aborted %d, NULL seen %d, aborts %llu", e.aborted,
              e.null_seen, stat(1));
    }
    lsfg_heap_scope(-1);
    std::printf("%s (%s, %s)\n", fails ? "FAILED" : "all compile abort checks passed", merge ? "the merging allocator" : "the size classes",
                test ? "the test's budget" : "memory truly out");
    return fails ? 1 : 0;
}
