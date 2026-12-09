/* heap.cpp - M3c: override the module allocator so LARGE allocations (the driver's
 * 32 MB shader-compiler stack, ps5vk_pipeline.c PS5VK_COMPILE_STACK_BYTES) come
 * from GPU direct memory instead of the anonymous-mmap heap. In the game the
 * anonymous heap is tight (a 20 MB anonymous mmap fails) but direct memory has
 * >1 GiB free, and the driver already uses it for every GPU buffer. Without this
 * the compiler's pthread stack falls back to the small caller stack and the
 * ACO/SPIR-V compiler overflows it -> SIGSEGV in vkCreateComputePipelines.
 *
 * Small allocations (< 256 KiB) keep going to the system allocator (libSceLibcInternal),
 * whose address the loader stores in the shared struct (fn_malloc/fn_free/...). */
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <unistd.h>
#include "vivr_dir.h" /* VIVR_DIR: everything we keep lives under /data/vivr/ */

#define LSFG_LARGE_MIN   (256u * 1024u)     /* >= this -> direct memory */
#define LSFG_CHUNK       (64u * 1024u * 1024u)
#define LSFG_DIRECT_TYPE 12
#define LSFG_DIRECT_PROT 0x33
#define LSFG_PAGE        0x4000u            /* PS5 page = 16 KiB */
#define LSFG_MAX_CHUNKS  12                 /* up to 768 MiB of large allocations */

extern "C" {
int64_t sceKernelGetDirectMemorySize(void);
int32_t sceKernelAllocateDirectMemory(int64_t, int64_t, size_t, size_t, int, int64_t *);
int32_t sceKernelMapDirectMemory(void **, size_t, int, int, int64_t, size_t);
}

/* system allocator, set once by lsfg_heap_init from the shared struct */
static void *(*g_malloc)(size_t) = nullptr;
static void (*g_free)(void *) = nullptr;
static void *(*g_calloc)(size_t, size_t) = nullptr;
static void *(*g_realloc)(void *, size_t) = nullptr;
static int (*g_posix_memalign)(void **, size_t, size_t) = nullptr;

extern "C" void lsfg_heap_init(void *(*m)(size_t), void (*f)(void *), void *(*c)(size_t, size_t),
                               void *(*r)(void *, size_t), int (*pm)(void **, size_t, size_t))
{
    g_malloc = m;
    g_free = f;
    g_calloc = c;
    g_realloc = r;
    g_posix_memalign = pm;
}

/* a bump allocator over direct-memory chunks. Large allocations are page-aligned
 * (pthread_attr_setstack needs it). A freed direct block goes back on a reuse list (best fit by its
 * capacity); chunk space itself is never returned.
 *
 * 2026-11-28 (13.00, run fg60-run2): the blocks used to be leaked on free. The driver mallocs and frees
 * a 32 MiB compiler stack for EVERY pipeline (ps5vk_pipeline.c PS5VK_COMPILE_STACK_BYTES), so 76
 * compiles wanted ~2.4 GiB of the 768 MiB cap: after ~24 the chunks were full (later compiles fell
 * back to a pthread-allocated stack), and the frame worker's 8 MiB stack then got NULL from both here
 * and the tight system heap -> "worker: stack 0 ... create -99", return 18, loop never armed. */
struct chunk { uint8_t *base; size_t size; size_t used; };
static chunk g_chunks[LSFG_MAX_CHUNKS];
static int g_nchunks = 0;

/* every direct block handed out: ptr, the size asked for (realloc copies that much), its capacity
 * (what it can be reused for) and whether it is free for reuse. A block must ALWAYS be recorded here:
 * free() of an unrecorded pointer goes to the system allocator, which must never see a direct block. */
#define LSFG_MAX_LARGE 512
struct large_rec { void *ptr; size_t size; size_t cap; bool freed; };
static large_rec g_large[LSFG_MAX_LARGE];
static int g_nlarge = 0;

/* 2026-12-02 diagnostics: /data/vivr/ps5-heap.txt. A large request the direct chunks had no room for is written at once
 * (the process may not live to report it: on 13.00 the game closed inside the shader compiler when MOTION's resolve
 * grew), and lsfg_heap_dump() writes the chunks and the block table. No allocation and no formatting library here:
 * open / write / close only. At most 160 lines a session. */
static int g_heap_notes = 0;
static char *put_s(char *o, const char *t)
{
    while (*t)
        *o++ = *t++;
    return o;
}
static char *put_u(char *o, unsigned long long v)
{
    char t[24];
    int n = 0;
    do {
        t[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    while (n)
        *o++ = t[--n];
    return o;
}
static void heap_write(const char *b, size_t n)
{
    const int first = g_heap_notes++ == 0;
    const int fd = open(VIVR_DIR "ps5-heap.txt", O_WRONLY | O_CREAT | (first ? O_TRUNC : O_APPEND), 0666);
    if (fd >= 0) {
        (void)!write(fd, b, n);
        close(fd);
    }
}

/* the module allocates from several threads (its own, the driver's compile thread, the frame worker) */
static volatile int g_heap_lock = 0;
static void heap_lock(void)
{
    while (__atomic_exchange_n(&g_heap_lock, 1, __ATOMIC_ACQUIRE))
#if defined(__x86_64__) || defined(__i386__)
        __asm__ volatile("pause");
#elif defined(__aarch64__) || defined(__arm__)
        __asm__ volatile("yield");
#else
        __atomic_signal_fence(__ATOMIC_ACQUIRE);
#endif
}
static void heap_unlock(void)
{
    __atomic_store_n(&g_heap_lock, 0, __ATOMIC_RELEASE);
}

/* diagnostics: how the kernel answered the chunk requests (13.00 under the backport shim: the 64 MiB
 * type-12 chunks appear never to allocate late from the module's thread - see lsfg_heap_stats) */
static int32_t g_kernel_alloc_rc = 0, g_kernel_map_rc = 0;
static int g_kernel_tries = 0;

static void *record_new(void *p, size_t size)
{
    g_large[g_nlarge].ptr = p;
    g_large[g_nlarge].size = size;
    g_large[g_nlarge].cap = size;
    g_large[g_nlarge].freed = false;
    g_nlarge++;
    return p;
}

static void *direct_alloc_locked(size_t size, size_t align)
{
    if (size == 0)
        size = 1;
    if (align < sizeof(void *))
        align = sizeof(void *);
    if ((align & (align - 1)) != 0)
        align = LSFG_PAGE;
    /* 1. a freed block that fits (best fit, so an 8 MiB request leaves a 32 MiB block alone) */
    int best = -1;
    for (int i = 0; i < g_nlarge; i++) {
        const large_rec *r = &g_large[i];
        if (r->freed && r->cap >= size && ((uintptr_t)r->ptr & (align - 1)) == 0 &&
            (best < 0 || r->cap < g_large[best].cap))
            best = i;
    }
    if (best >= 0) {
        g_large[best].freed = false;
        g_large[best].size = size;
        return g_large[best].ptr;
    }
    /* 2. new space - only while it can be recorded */
    if (g_nlarge >= LSFG_MAX_LARGE)
        return nullptr;
    for (int i = 0; i < g_nchunks; i++) {
        /* align the ADDRESS, not the offset: the mapped base is only 16 KiB-aligned, so a 2 MiB
         * request needs base+off aligned (the old code aligned off alone and broke the contract) */
        size_t off = g_chunks[i].used;
        const size_t mis = ((uintptr_t)g_chunks[i].base + off) & (align - 1);
        if (mis)
            off += align - mis;
        if (off <= g_chunks[i].size && size <= g_chunks[i].size - off) {
            void *p = g_chunks[i].base + off;
            g_chunks[i].used = off + size;
            return record_new(p, size);
        }
    }
    if (g_nchunks >= LSFG_MAX_CHUNKS)
        return nullptr;
    size_t need = (size > LSFG_CHUNK) ? size : LSFG_CHUNK;
    need = (need + LSFG_PAGE - 1) & ~(LSFG_PAGE - 1);
    int64_t phys = -1;
    g_kernel_tries++;
    g_kernel_alloc_rc = sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), need, LSFG_PAGE,
                                                      LSFG_DIRECT_TYPE, &phys);
    if (g_kernel_alloc_rc != 0)
        return nullptr;
    void *addr = nullptr;
    g_kernel_map_rc = sceKernelMapDirectMemory(&addr, need, LSFG_DIRECT_PROT, 0, phys, LSFG_PAGE);
    if (g_kernel_map_rc != 0 || !addr)
        return nullptr;
    chunk *ch = &g_chunks[g_nchunks++];
    ch->base = (uint8_t *)addr;
    ch->size = need;
    ch->used = 0;
    size_t off = 0;
    const size_t mis = (uintptr_t)ch->base & (align - 1);
    if (mis)
        off = align - mis;
    void *p = ch->base + off;
    ch->used = off + size;
    return record_new(p, size);
}

static void *direct_alloc(size_t size, size_t align)
{
    heap_lock();
    void *const p = direct_alloc_locked(size, align);
    heap_unlock();
    return p;
}

/* requests passed to the system heap (calls, bytes asked for - not what is live), and one it refused */
static volatile unsigned long long g_sys_calls = 0, g_sys_bytes = 0;
static void heap_small(const char *what, size_t size)
{
    if (g_heap_notes >= 160)
        return;
    char b[200];
    char *o = b;
    o = put_s(o, "SYSTEM HEAP REFUSED ");
    o = put_s(o, what);
    o = put_s(o, " ");
    o = put_u(o, size);
    o = put_s(o, " bytes (after ");
    o = put_u(o, g_sys_calls);
    o = put_s(o, " calls, ");
    o = put_u(o, g_sys_bytes >> 10);
    o = put_s(o, " KiB asked for in all)");
    *o++ = (char)10;
    heap_write(b, (size_t)(o - b));
}

/* a large request with no room in the chunks: what was asked, what the system heap answered, and the chunks' state */
static void heap_note(const char *what, size_t size, int sys_tried, const void *sys)
{
    static int stacks = 0;
    if (g_heap_notes >= 160 || (size == 32u * 1024u * 1024u && ++stacks > 3))
        return;
    char b[320];
    char *o = b;
    heap_lock();
    size_t used = 0, total = 0, free_blocks = 0, free_max = 0;
    for (int i = 0; i < g_nchunks; i++)
        used += g_chunks[i].used, total += g_chunks[i].size;
    for (int i = 0; i < g_nlarge; i++)
        if (g_large[i].freed) {
            free_blocks++;
            if (g_large[i].cap > free_max)
                free_max = g_large[i].cap;
        }
    const int blocks = g_nlarge, chunks = g_nchunks;
    heap_unlock();
    o = put_s(o, what);
    o = put_s(o, " ");
    o = put_u(o, size);
    o = put_s(o, " bytes: no room in the chunks");
    o = put_s(o, !sys_tried ? " -> NULL (no system fallback)" : (sys ? " -> the system heap gave it" : " -> the system heap: NULL"));
    o = put_s(o, " | chunks ");
    o = put_u(o, (unsigned long long)chunks);
    o = put_s(o, ", used ");
    o = put_u(o, used >> 10);
    o = put_s(o, " of ");
    o = put_u(o, total >> 10);
    o = put_s(o, " KiB, blocks ");
    o = put_u(o, (unsigned long long)blocks);
    o = put_s(o, ", free ");
    o = put_u(o, free_blocks);
    o = put_s(o, " (largest ");
    o = put_u(o, free_max >> 10);
    o = put_s(o, " KiB)");
    *o++ = (char)10;
    heap_write(b, (size_t)(o - b));
}

static void lsfg_heap_arena_line(const char *title); /* below: the arena's state */
/* the chunks and every block (KiB; f = free for reuse), under a title */
extern "C" void lsfg_heap_dump(const char *title)
{
    static char b[8192];
    static volatile int busy = 0;
    if (__atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE))
        return;
    char *o = b;
    o = put_s(o, "-- ");
    o = put_s(o, title);
    o = put_s(o, ": ");
    heap_lock();
    for (int i = 0; i < g_nchunks; i++) {
        o = put_s(o, "chunk ");
        o = put_u(o, g_chunks[i].used >> 10);
        o = put_s(o, "/");
        o = put_u(o, g_chunks[i].size >> 10);
        o = put_s(o, " KiB; ");
    }
    o = put_s(o, "system heap calls ");
    o = put_u(o, g_sys_calls);
    o = put_s(o, " for ");
    o = put_u(o, g_sys_bytes >> 10);
    o = put_s(o, " KiB; kernel tries ");
    o = put_u(o, (unsigned long long)g_kernel_tries);
    o = put_s(o, "; blocks:");
    for (int i = 0; i < g_nlarge && o < b + sizeof(b) - 64; i++) {
        o = put_s(o, " ");
        o = put_u(o, g_large[i].cap >> 10);
        if (g_large[i].freed)
            o = put_s(o, "f");
        else if (g_large[i].size != g_large[i].cap) {
            o = put_s(o, "(");
            o = put_u(o, g_large[i].size >> 10);
            o = put_s(o, ")");
        }
    }
    heap_unlock();
    *o++ = (char)10;
    heap_write(b, (size_t)(o - b));
    lsfg_heap_arena_line(title);
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
}

/* the record of a direct block (live or freed), or -1 for a system-heap pointer */
static int find_direct_locked(const void *p)
{
    for (int i = 0; i < g_nlarge; i++)
        if (g_large[i].ptr == p)
            return i;
    return -1;
}

/* a LIVE direct block, and the size it was asked for */
static bool is_direct(const void *p, size_t *size_out)
{
    heap_lock();
    const int i = find_direct_locked(p);
    const bool live = i >= 0 && !g_large[i].freed;
    if (live && size_out)
        *size_out = g_large[i].size;
    heap_unlock();
    return live;
}

/* for the module's logs: kernel chunk attempts, chunks held, the last kernel rcs, blocks recorded */
extern "C" void lsfg_heap_stats(int *tries, int *chunks, int32_t *alloc_rc, int32_t *map_rc, int *records)
{
    heap_lock();
    *tries = g_kernel_tries;
    *chunks = g_nchunks;
    *alloc_rc = g_kernel_alloc_rc;
    *map_rc = g_kernel_map_rc;
    *records = g_nlarge;
    heap_unlock();
}

/* 2026-12-01: when the kernel gives this heap no 64 MiB chunk (13.00 under the backport shim: "kernel chunk tries N,
 * chunks held 0"), every driver shader compile asked for its 32 MiB stack in vain and ran on the calling thread's own
 * stack (ps5vk_pipeline.c's last fallback, whose handler catches no stack overflow). Deep enough for LSFG's and
 * MOTION's shaders; FSR3's largest resolve took the game down inside the compiler. module_start probes for a kernel
 * chunk before it hands the device-memory pool to the driver, and on a no gives the heap the pool's last 64 MiB
 * (CPU-cached type 12, CPU read/write) - the compile stacks then come from here, freed and reused per compile. */
extern "C" bool lsfg_heap_probe(void)
{
    heap_lock();
    bool ok = g_nchunks > 0;
    if (!ok && g_nchunks < LSFG_MAX_CHUNKS) {
        int64_t phys = -1;
        g_kernel_tries++;
        g_kernel_alloc_rc = sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), LSFG_CHUNK, LSFG_PAGE,
                                                          LSFG_DIRECT_TYPE, &phys);
        void *addr = nullptr;
        if (g_kernel_alloc_rc == 0)
            g_kernel_map_rc = sceKernelMapDirectMemory(&addr, LSFG_CHUNK, LSFG_DIRECT_PROT, 0, phys, LSFG_PAGE);
        if (g_kernel_alloc_rc == 0 && g_kernel_map_rc == 0 && addr) {
            chunk *ch = &g_chunks[g_nchunks++];
            ch->base = (uint8_t *)addr;
            ch->size = LSFG_CHUNK;
            ch->used = 0;
            ok = true;
        }
    }
    heap_unlock();
    return ok;
}
extern "C" void lsfg_heap_add_chunk(void *base, size_t size)
{
    heap_lock();
    if (base && size && g_nchunks < LSFG_MAX_CHUNKS) {
        chunk *ch = &g_chunks[g_nchunks++];
        ch->base = (uint8_t *)base;
        ch->size = size;
        ch->used = 0;
    }
    heap_unlock();
}

/* free a direct block for reuse; false = not ours (a system-heap pointer) */
static bool direct_free(void *p)
{
    heap_lock();
    const int i = find_direct_locked(p);
    if (i >= 0)
        g_large[i].freed = true; /* a second free of the same block stays a no-op */
    heap_unlock();
    return i >= 0;
}

/* ---- the arena: the module's own small blocks while a shader is compiled (2026-12-02) ----
 * Small allocations go to the game's own heap (above), and in the game that heap is nearly full: on a PS5 Pro 13.00 it
 * refused a 6,848-byte request in the middle of compiling MOTION's resolve once that shader had grown from 12,958 to
 * 15,981 words (/data/vivr/ps5-heap.txt: "SYSTEM HEAP REFUSED"), and Mesa does not check - the game closed in
 * nir_opt_copy_prop_vars. Every compile before had fitted in what the game happened to leave free. So while a compile
 * runs (lsfg_heap_scope: MOTION's, FSR3's and the sharpening pass's pipelines) small blocks come from an arena of our
 * own instead: the 32 MiB stack of module_start's thread test, which was never freed or used again. Outside a scope
 * nothing changes; a block is recognised by its address whoever frees it, and whenever.
 * Size classes (16-byte steps to 1 KiB, then four an octave), a free list each, new blocks cut from the top; no
 * splitting or joining - a compile's blocks all come back at its end and the next one asks for the same sizes.
 * WHEN THE 32 MiB ARE CUT (arena fix, 2026-12-09): the eye pass's compile (vr_stereo_init) outgrew them - a flat launch
 * died in the compiler, NULL from malloc (`SYSTEM HEAP REFUSED malloc 32816 bytes`, console 2026-12-09, four launches
 * at 21:07 - 21:10; stack's own worker logs had 88267 requests a launch past the arena, which the game's heap had
 * still covered in VR). Its live blocks peaked at ~23 MiB of the 32 cut: the rest sat on other sizes' free lists.
 * So a request the arena's free list and top cannot serve now takes a block cut from an extra arena of our own
 * direct memory, ARENA_EXTRA_MIB each, mapped the first time one is needed, at most ARENA_EXTRA_MAX of them; only
 * then the game's heap. The extra arenas stay until the game closes: blocks cut there go on the shared free lists
 * and can outlive their compile (blocks still held after MOTION's: 542 KiB, console 2026-12-09), and the later
 * compiles (history, Gap AA, the capture, FSR3, RCAS on first switch-on) reuse them. Sized from the PC (heap.cpp
 * under lavapipe's compiler, MOTION's 18 pipelines then the eye pass, 2026-12-09): the eye pass took one extra arena,
 * 4.6 MiB live at its peak (4.9 with batch B's larger shader); the console's compiler (ACO) is another, so 16 MiB a
 * piece and up to four. Not done: a free block of a larger size lent to a dry one - on the PC it cut the requests
 * past the arena from 4989 to 101 but not the extra arena's peak (4648 -> 4600 KiB), and raised the live peak by
 * the lent blocks' unused tails (24.8 -> 27.1 MiB).
 * THE MERGING ALLOCATOR (arena2, 2026-12-09; switch ps5-fg-arena-merge, read once at start by module_start; absent =
 * the size classes above): the same arenas run by a two-level segregated fit allocator (TLSF, Masmano 2004) instead -
 * a block is cut to the request's size rounded to 16 bytes, the rest of the free block it came from stays free, and a
 * freed block joins its free neighbours, so memory one size gave back serves any other size. TLSF and not a first
 * fit over one address-ordered list: a compile makes ~130,000 blocks on the PC and ~500,000 on the console, all
 * under this heap's spin lock, and TLSF finds, splits and joins in constant time (two bitmap searches) where a list
 * walk grows with the number of free blocks. Each arena is a pool of its own, searched in the order they were
 * mapped: the first arena is always preferred, an extra arena is mapped only when no pool has a block that fits.
 * Sixteen bytes of header a block, as the size classes. See ma_* below. */
#define ARENA_CLASSES 100
#define ARENA_MAGIC 0xA7E4u
struct arena_hdr { uint32_t cap; uint16_t cls; uint16_t magic; uint64_t pad; }; /* 16 bytes: blocks stay 16-aligned */
static uint8_t *g_arena_base = nullptr;
static size_t g_arena_size = 0, g_arena_used = 0, g_arena_live = 0, g_arena_live_peak = 0;
static void *g_arena_free[ARENA_CLASSES];
static volatile int g_arena_scope = 0;
static unsigned long long g_arena_allocs = 0, g_arena_full = 0;
/* the arena fix: the extra arenas (mapped, live, live peak, blocks cut there, maps the kernel refused); requests that
 * still went to the game's heap inside a compile scope, and of those the reallocs of a block it had given before */
#define ARENA_EXTRA_MIB 16u
#define ARENA_EXTRA_MAX 4
/* the merging allocator's extra arenas: smaller and more of them (32 MiB in all at the most). There an extra arena is
 * mapped only when the blocks in use truly outgrow what is mapped - not, as with the size classes, when one size's
 * list is dry - so it is sized for the overshoot (any request, below 256 KiB, fits a new one) */
#define ARENA_MERGE_EXTRA_MIB 4u
#define ARENA_MERGE_EXTRA_MAX 8
#define ARENA_EXTRA_SLOTS 8
static size_t g_extra_bytes = (size_t)ARENA_EXTRA_MIB << 20; /* an extra arena's size, by the allocator chosen */
static int g_extra_max = ARENA_EXTRA_MAX;
struct arena_extra { uint8_t *base; size_t used; };
static arena_extra g_extra[ARENA_EXTRA_SLOTS];
static int g_nextra = 0;
static size_t g_extra_live = 0, g_extra_peak = 0;
static unsigned long long g_extra_cuts = 0, g_extra_map_fails = 0;
static unsigned long long g_scope_sys = 0, g_scope_sys_realloc = 0;
static int g_arena_merge = 0; /* 1: the merging allocator (lsfg_heap_arena_mode, before the first block) */
/* which threads took arena blocks (the scope is the module's, not a thread's: whoever allocates while it is open) */
#define ARENA_THREADS 8
static uintptr_t g_arena_thread[ARENA_THREADS];
static int g_arena_threads = 0;
static void arena_thread_note(void)
{
    const uintptr_t me = (uintptr_t)pthread_self();
    for (int i = 0; i < g_arena_threads; i++)
        if (g_arena_thread[i] == me)
            return;
    if (g_arena_threads < ARENA_THREADS)
        g_arena_thread[g_arena_threads++] = me;
}

static uint32_t arena_class(size_t size, size_t *cap)
{
    if (size <= 1024) {
        const size_t k = size ? (size + 15) >> 4 : 1;
        *cap = k << 4;
        return (uint32_t)k; /* 1..64 */
    }
    const unsigned msb = 63u - (unsigned)__builtin_clzll((unsigned long long)(size - 1)); /* 10..17 */
    const size_t step = (size_t)1 << (msb - 2);
    const size_t c = (size + step - 1) & ~(step - 1);
    *cap = c;
    return 64u + (msb - 10u) * 4u + (uint32_t)((c >> (msb - 2)) - 4u); /* 65..96 */
}
static bool arena_on(void)
{
    return g_arena_base != nullptr && __atomic_load_n(&g_arena_scope, __ATOMIC_ACQUIRE) > 0;
}
/* a block of an extra arena? Called without the lock too (free, realloc): an arena's entry is written before the
 * count that publishes it */
static bool in_extra(const uint8_t *q)
{
    const int n = __atomic_load_n(&g_nextra, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++)
        if (q >= g_extra[i].base && q < g_extra[i].base + g_extra_bytes)
            return true;
    return false;
}
static void *arena_cut(uint8_t *base, size_t *used, size_t size, size_t cap, uint32_t cls)
{
    if (*used + cap + sizeof(arena_hdr) > size)
        return nullptr;
    arena_hdr *const h = (arena_hdr *)(base + *used);
    *used += cap + sizeof(arena_hdr);
    h->cap = (uint32_t)cap;
    h->cls = (uint16_t)cls;
    h->magic = ARENA_MAGIC;
    h->pad = 0;
    return h + 1;
}
/* an extra arena of ARENA_EXTRA_MIB from direct memory (heap lock held), or false */
static bool arena_extra_map(void)
{
    if (g_nextra >= g_extra_max)
        return false;
    const size_t len = g_extra_bytes;
    int64_t phys = -1;
    void *addr = nullptr;
    if (sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), len, LSFG_PAGE, LSFG_DIRECT_TYPE, &phys) !=
            0 ||
        sceKernelMapDirectMemory(&addr, len, LSFG_DIRECT_PROT, 0, phys, LSFG_PAGE) != 0 || !addr) {
        g_extra_map_fails++;
        return false;
    }
    g_extra[g_nextra].base = (uint8_t *)addr;
    g_extra[g_nextra].used = 0;
    __atomic_store_n(&g_nextra, g_nextra + 1, __ATOMIC_RELEASE);
    return true;
}
/* ---- a compile that runs out of memory fails; the game keeps running (arena2, 2026-12-09) ----
 * Switch ps5-fg-arena-abort (module_start, lsfg_heap_abort_mode; off: nothing below runs). Mesa does not check what
 * malloc returns: when the arena, its extra arenas and the game's heap all refuse a request inside a compile scope,
 * the compiler writes through NULL and the game closes (the flat launches of 2026-12-09). The driver runs each
 * compile on a thread of its own, under handlers for SIGABRT and SIGTRAP that jump back out of the compiler
 * (driver/ps5vk_pipeline.c ps5vk_compile_worker: made for the compiler's own abort()), and vkCreateComputePipelines
 * then returns an error. So instead of returning NULL, the request raises SIGABRT - only where that jump is the
 * driver's to take:
 *  - on the driver's compile thread: the one whose stack lies in a block of PS5VK_COMPILE_STACK_BYTES this heap gave
 *    (every other thread of the module has a static stack). A request of another thread that happens to fail while
 *    a scope is open (the scope is the module's, not a thread's) gets NULL as before: the jump buffer is not its own.
 *    Not covered: the driver's fallbacks that compile on a pthread-made stack or on the caller's - NULL as before;
 *  - with the driver's handler in place: SIGABRT's handler is neither the default nor the one seen when the scope
 *    opened. Without it (the driver's sigaction failed) the signal would end the process: NULL as before.
 * What the jump leaves behind (the driver's own comment says the same of the compiler's aborts): the compile's blocks
 * are never freed, and a lock the compiler held at that moment (Mesa's type cache takes one around its allocations)
 * stays locked - a later compile could wait on it for ever. So after one abort the compiler is not run again this
 * session: lsfg_heap_compile_dead() is 1 and the module's guard refuses every later pipeline (lsfg_test.cpp
 * compile_guard). ABORT_RESERVE bytes of the first arena are kept back while the switch is on and given out after the
 * abort: the driver's and the module's failure paths allocate too, with the arena full.
 * The TEST (ps5-fg-arena-abort-test, lsfg_heap_abort_test): once armed, the compile thread gets that many bytes more
 * and then nothing - no extra arena, not the game's heap - so one launch proves the path on the console. */
#define COMPILE_STACK_BYTES (32u * 1024u * 1024u) /* driver/ps5vk_pipeline.c PS5VK_COMPILE_STACK_BYTES */
#define ABORT_RESERVE (256u * 1024u)
static int g_abort_on = 0;
static volatile int g_compile_dead = 0, g_abort_test_armed = 0;
static volatile long long g_abort_test_left = 0;
static void (*volatile g_abort_base)(int) = SIG_DFL; /* SIGABRT's handler when the outermost scope opened */
static size_t g_arena_hold = 0;                      /* the size classes: the first arena's last bytes kept back */
static void *g_ma_reserve = nullptr;                 /* the merging allocator: a block kept back */
static unsigned long long g_abort_raised = 0, g_abort_not = 0, g_abort_back = 0;

/* ---- the merging allocator (see above): TLSF over the first arena and the extra arenas, a pool each ----
 * A block: ma_hdr (16 bytes), then its payload (a multiple of 16 bytes, 16 at least). The blocks of a pool lie end to
 * end: the next one starts where the payload ends (MA_LAST: the pool's last), the one before is found by its payload
 * size kept in `prev`. A free block's payload starts with its free list's links. No two free blocks are neighbours.
 * Free lists by size: below 512 bytes one list per 16 bytes, above 32 lists per power of two. All under the heap lock. */
#define MA_MAGIC 0x3E96u
#define MA_FREE 1u
#define MA_LAST 2u
#define MA_MIN 16u
#define MA_SL_LOG2 5u
#define MA_SL (1u << MA_SL_LOG2)
#define MA_SMALL 512u
#define MA_FL 18 /* 0: below 512 bytes; then 2^9 .. 2^25: a pool of up to 64 MiB */
#define MA_POOLS (1 + ARENA_EXTRA_SLOTS)
struct ma_hdr { uint32_t size, prev; uint16_t flags, magic; uint32_t pad; };
struct ma_links { ma_hdr *next, *prev; };
struct ma_pool {
    uint8_t *base;
    size_t size, free_bytes;
    uint32_t free_blocks, fl_map, sl_map[MA_FL];
    ma_hdr *list[MA_FL][MA_SL];
};
static ma_pool g_ma[MA_POOLS];
/* the first arena's free space when the blocks in use were at their most (bytes free, free blocks, the largest), and
 * when it first had no block for a request (the request, bytes free, the largest); pointers freed that were no block */
static size_t g_ma_peak_free = 0, g_ma_peak_largest = 0, g_ma_ovf_req = 0, g_ma_ovf_free = 0, g_ma_ovf_largest = 0;
static uint32_t g_ma_peak_blocks = 0;
static unsigned long long g_ma_bad = 0, g_ma_grown = 0;

static inline ma_hdr *ma_next(ma_hdr *h)
{
    return (ma_hdr *)((uint8_t *)(h + 1) + h->size);
}
static void ma_map(size_t size, unsigned *fl, unsigned *sl)
{
    if (size < MA_SMALL) {
        *fl = 0;
        *sl = (unsigned)(size >> 4);
    } else {
        const unsigned msb = 63u - (unsigned)__builtin_clzll((unsigned long long)size);
        *fl = msb - 8u;
        *sl = (unsigned)(size >> (msb - MA_SL_LOG2)) ^ MA_SL;
    }
}
static void ma_insert(ma_pool *p, ma_hdr *h)
{
    unsigned fl, sl;
    ma_map(h->size, &fl, &sl);
    ma_links *const l = (ma_links *)(h + 1);
    l->prev = nullptr;
    l->next = p->list[fl][sl];
    if (l->next)
        ((ma_links *)(l->next + 1))->prev = h;
    p->list[fl][sl] = h;
    p->fl_map |= 1u << fl;
    p->sl_map[fl] |= 1u << sl;
    h->flags |= MA_FREE;
    p->free_bytes += h->size;
    p->free_blocks++;
}
static void ma_remove(ma_pool *p, ma_hdr *h)
{
    unsigned fl, sl;
    ma_map(h->size, &fl, &sl);
    ma_links *const l = (ma_links *)(h + 1);
    if (l->next)
        ((ma_links *)(l->next + 1))->prev = l->prev;
    if (l->prev)
        ((ma_links *)(l->prev + 1))->next = l->next;
    else if (!(p->list[fl][sl] = l->next)) {
        p->sl_map[fl] &= ~(1u << sl);
        if (!p->sl_map[fl])
            p->fl_map &= ~(1u << fl);
    }
    h->flags &= (uint16_t)~MA_FREE;
    p->free_bytes -= h->size;
    p->free_blocks--;
}
/* a block in use becomes free: joined with a free neighbour on either side, then on its size's list */
static void ma_release(ma_pool *p, ma_hdr *h)
{
    if (!(h->flags & MA_LAST)) {
        ma_hdr *const n = ma_next(h);
        if (n->flags & MA_FREE) {
            ma_remove(p, n);
            h->size += (uint32_t)sizeof(ma_hdr) + n->size;
            h->flags |= n->flags & MA_LAST;
            n->magic = 0;
        }
    }
    if ((uint8_t *)h != p->base) {
        ma_hdr *const q = (ma_hdr *)((uint8_t *)h - h->prev - sizeof(ma_hdr));
        if (q->flags & MA_FREE) {
            ma_remove(p, q);
            q->size += (uint32_t)sizeof(ma_hdr) + h->size;
            q->flags |= h->flags & MA_LAST;
            h->magic = 0;
            h = q;
        }
    }
    if (!(h->flags & MA_LAST))
        ma_next(h)->prev = h->size;
    ma_insert(p, h);
}
/* a block in use keeps `size` bytes; what is left over, if it can be a block, goes free */
static void ma_trim(ma_pool *p, ma_hdr *h, size_t size)
{
    if (h->size < size + sizeof(ma_hdr) + MA_MIN)
        return;
    ma_hdr *const r = (ma_hdr *)((uint8_t *)(h + 1) + size);
    r->size = h->size - (uint32_t)size - (uint32_t)sizeof(ma_hdr);
    r->prev = (uint32_t)size;
    r->flags = h->flags & MA_LAST;
    r->magic = MA_MAGIC;
    r->pad = 0;
    h->size = (uint32_t)size;
    h->flags &= (uint16_t)~MA_LAST;
    ma_release(p, r);
}
/* the largest free block of a pool (of the first 64 on its top list: they are within 1/32 of each other) */
static size_t ma_largest(const ma_pool *p)
{
    if (!p->fl_map)
        return 0;
    const unsigned fl = 31u - (unsigned)__builtin_clz(p->fl_map);
    const unsigned sl = 31u - (unsigned)__builtin_clz(p->sl_map[fl]);
    size_t best = 0;
    int n = 0;
    for (const ma_hdr *h = p->list[fl][sl]; h && n < 64; h = ((const ma_links *)(h + 1))->next, n++)
        if (h->size > best)
            best = h->size;
    return best;
}
static void ma_pool_init(ma_pool *p, uint8_t *base, size_t size)
{
    memset(p, 0, sizeof(*p));
    if (size > ((size_t)1 << 26))
        size = (size_t)1 << 26; /* what the lists and the header's 32-bit sizes are made for */
    size &= ~(size_t)15;
    p->base = base;
    p->size = size;
    ma_hdr *const h = (ma_hdr *)base;
    h->size = (uint32_t)(size - sizeof(ma_hdr));
    h->prev = 0;
    h->flags = MA_LAST;
    h->magic = MA_MAGIC;
    h->pad = 0;
    ma_insert(p, h);
}
/* `size` bytes (a multiple of 16) from this pool: a block from the first list whose every block is large enough, cut
 * to size */
static void *ma_alloc_in(ma_pool *p, size_t size)
{
    size_t s = size;
    if (s >= MA_SMALL)
        s += ((size_t)1 << (63u - (unsigned)__builtin_clzll((unsigned long long)s) - MA_SL_LOG2)) - 1u;
    unsigned fl, sl;
    ma_map(s, &fl, &sl);
    uint32_t m = fl < MA_FL ? p->sl_map[fl] & (~0u << sl) : 0u;
    if (!m) {
        const uint32_t f = fl + 1u < MA_FL ? p->fl_map & (~0u << (fl + 1u)) : 0u;
        if (!f)
            return nullptr;
        fl = (unsigned)__builtin_ctz(f);
        m = p->sl_map[fl];
    }
    ma_hdr *const h = p->list[fl][(unsigned)__builtin_ctz(m)];
    ma_remove(p, h);
    ma_trim(p, h, size);
    return h + 1;
}
/* the pool an address lies in (0: the first arena, 1..: the extra arenas), or -1. Called without the lock too */
static int ma_pool_of(const uint8_t *q)
{
    if (g_arena_base && q >= g_arena_base && q < g_arena_base + g_arena_size)
        return 0;
    const int n = __atomic_load_n(&g_nextra, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++)
        if (q >= g_extra[i].base && q < g_extra[i].base + g_extra_bytes)
            return 1 + i;
    return -1;
}
/* the header of a block in use at p, or null (heap lock held; k = ma_pool_of(p) >= 0) */
static ma_hdr *ma_block(const void *p, int k)
{
    const uint8_t *const q = (const uint8_t *)p;
    if (((uintptr_t)q & 15u) != 0 || q < g_ma[k].base + sizeof(ma_hdr) || q >= g_ma[k].base + g_ma[k].size)
        return nullptr;
    ma_hdr *const h = (ma_hdr *)q - 1;
    return h->magic == MA_MAGIC && !(h->flags & MA_FREE) && q + h->size <= g_ma[k].base + g_ma[k].size ? h : nullptr;
}
/* heap lock held: a block of at least `size` bytes, its payload size in *cap; the first arena, then the extra ones */
static void *ma_alloc(size_t size, size_t *cap)
{
    const size_t need = size <= MA_MIN ? MA_MIN : (size + 15u) & ~(size_t)15;
    if (!g_ma[0].base) {
        ma_pool_init(&g_ma[0], g_arena_base, g_arena_size);
        if (g_abort_on && !g_compile_dead) /* the reserve for after an abort (ABORT_RESERVE) */
            g_ma_reserve = ma_alloc_in(&g_ma[0], ABORT_RESERVE - sizeof(ma_hdr));
    }
    void *p = ma_alloc_in(&g_ma[0], need);
    if (!p) {
        if (!g_arena_full) {
            g_ma_ovf_req = need;
            g_ma_ovf_free = g_ma[0].free_bytes;
            g_ma_ovf_largest = ma_largest(&g_ma[0]);
        }
        g_arena_full++; /* the first arena had no block for it: the extra arenas, in the order they were mapped */
        for (int i = 0; !p && i < g_extra_max; i++) {
            if (i >= g_nextra) {
                if (!arena_extra_map())
                    break;
                ma_pool_init(&g_ma[1 + i], g_extra[i].base, g_extra_bytes);
            }
            p = ma_alloc_in(&g_ma[1 + i], need);
        }
        if (p)
            g_extra_cuts++;
    } else {
        const size_t end = (size_t)((uint8_t *)p - g_arena_base) + ((ma_hdr *)p - 1)->size;
        if (end > g_arena_used)
            g_arena_used = end; /* "cut": how far into the first arena blocks have reached */
    }
    if (p)
        *cap = ((ma_hdr *)p - 1)->size;
    return p;
}
static void arena_live_add(const void *p, size_t cap)
{
    g_arena_live += cap;
    if (g_arena_live > g_arena_live_peak) {
        g_arena_live_peak = g_arena_live;
        if (g_arena_merge) {
            g_ma_peak_free = g_ma[0].free_bytes;
            g_ma_peak_blocks = g_ma[0].free_blocks;
            g_ma_peak_largest = ma_largest(&g_ma[0]);
        }
    }
    if (in_extra((const uint8_t *)p)) {
        g_extra_live += cap;
        if (g_extra_live > g_extra_peak)
            g_extra_peak = g_extra_live;
    }
}
/* realloc of a merging-allocator block (k = its pool): grown where it lies when the block after it is free and large
 * enough. true: *out is the answer (p itself, or null for a pointer that is no block); false: the caller moves it,
 * *old its payload size */
static bool ma_realloc(void *p, int k, size_t size, void **out, size_t *old)
{
    heap_lock();
    ma_hdr *const h = ma_block(p, k);
    if (!h) {
        g_ma_bad++;
        heap_unlock();
        *out = nullptr;
        return true;
    }
    *old = h->size;
    bool done = size <= h->size;
    const size_t need = (size + 15u) & ~(size_t)15;
    if (!done && size < LSFG_LARGE_MIN && !(h->flags & MA_LAST)) {
        ma_hdr *const n = ma_next(h);
        if ((n->flags & MA_FREE) && (size_t)h->size + sizeof(ma_hdr) + n->size >= need) {
            const size_t was = h->size;
            ma_remove(&g_ma[k], n);
            h->size += (uint32_t)sizeof(ma_hdr) + n->size;
            h->flags |= n->flags & MA_LAST;
            n->magic = 0;
            if (!(h->flags & MA_LAST))
                ma_next(h)->prev = h->size;
            ma_trim(&g_ma[k], h, need);
            g_ma_grown++;
            arena_live_add(p, h->size - was);
            if (k == 0) {
                const size_t end = (size_t)((uint8_t *)p - g_arena_base) + h->size;
                if (end > g_arena_used)
                    g_arena_used = end;
            }
            done = true;
        }
    }
    heap_unlock();
    *out = p;
    return done;
}
static void *arena_alloc(size_t size)
{
    size_t cap = 0;
    const uint32_t cls = g_arena_merge ? 0u : arena_class(size, &cap);
    heap_lock();
    void *p = nullptr;
    if (g_arena_merge)
        p = ma_alloc(size, &cap);
    else if ((p = g_arena_free[cls]) != nullptr)
        g_arena_free[cls] = *(void **)p;
    else
        p = arena_cut(g_arena_base, &g_arena_used, g_arena_size - g_arena_hold, cap, cls);
    if (!p && !g_arena_merge) {
        g_arena_full++; /* the first arena had no room: the extra arenas */
        while (!p) {
            if (g_nextra > 0) {
                arena_extra &x = g_extra[g_nextra - 1];
                p = arena_cut(x.base, &x.used, g_extra_bytes, cap, cls);
                if (p)
                    g_extra_cuts++;
            }
            if (!p && !arena_extra_map())
                break;
        }
    }
    if (p) {
        g_arena_allocs++;
        arena_thread_note();
        arena_live_add(p, cap);
    }
    heap_unlock();
    return p;
}
/* the block's capacity if p is one of the arena's, else 0 (the size classes; the merging allocator: ma_block) */
static size_t arena_cap(const void *p)
{
    const uint8_t *const q = (const uint8_t *)p;
    if (g_arena_merge || !g_arena_base || ((uintptr_t)q & 15u) != 0 ||
        ((q < g_arena_base + sizeof(arena_hdr) || q >= g_arena_base + g_arena_size) && !in_extra(q)))
        return 0;
    const arena_hdr *const h = (const arena_hdr *)q - 1;
    return h->magic == ARENA_MAGIC && h->cls < ARENA_CLASSES ? h->cap : 0;
}
static bool arena_free(void *p)
{
    if (g_arena_merge) {
        const int k = ma_pool_of((const uint8_t *)p);
        if (k < 0)
            return false;
        heap_lock();
        ma_hdr *const h = ma_block(p, k);
        if (h) {
            g_arena_live -= h->size;
            if (k > 0)
                g_extra_live -= h->size;
            ma_release(&g_ma[k], h);
        } else
            g_ma_bad++; /* inside an arena and no block in use (freed twice?): never passed on to the game's heap */
        heap_unlock();
        return true;
    }
    const size_t cap = arena_cap(p);
    if (!cap)
        return false;
    const uint32_t cls = ((const arena_hdr *)p - 1)->cls;
    heap_lock();
    *(void **)p = g_arena_free[cls];
    g_arena_free[cls] = p;
    g_arena_live -= cap;
    if (in_extra((const uint8_t *)p))
        g_extra_live -= cap;
    heap_unlock();
    return true;
}
/* module_start hands over a block nobody else uses (its thread test's stack) */
extern "C" void lsfg_heap_arena(void *base, size_t size)
{
    heap_lock();
    if (!g_arena_base && base && size >= (1u << 20) && ((uintptr_t)base & 15u) == 0) {
        g_arena_base = (uint8_t *)base;
        g_arena_size = size;
        g_arena_used = 0;
    }
    heap_unlock();
}
/* 1: the merging allocator, 0: the size classes. Only before the arena's first block (module_start, right after
 * lsfg_heap_arena): the two keep different headers */
extern "C" void lsfg_heap_arena_mode(int merge)
{
    heap_lock();
    if (g_arena_allocs == 0 && g_nextra == 0) {
        g_arena_merge = merge ? 1 : 0;
        g_extra_bytes = (size_t)(merge ? ARENA_MERGE_EXTRA_MIB : ARENA_EXTRA_MIB) << 20;
        g_extra_max = merge ? ARENA_MERGE_EXTRA_MAX : ARENA_EXTRA_MAX;
    }
    heap_unlock();
}
/* the merging allocator's numbers for the logs; false = the size classes run (only v[9], the threads, and v[11] are set).
 * v[0..2] the first arena when the blocks in use were at their most: bytes free, free blocks, the largest free block;
 * v[3..5] when it first had no block for a request: the request, bytes free, the largest free block (0: never);
 * v[6..7] now: bytes free, the largest free block; v[8] pointers freed that were no block in use; v[9] threads that
 * took arena blocks (ARENA_THREADS at the most); v[10] reallocs grown where they lay; v[11] an extra arena's size */
extern "C" bool lsfg_heap_arena_merge(unsigned long long v[12])
{
    heap_lock();
    memset(v, 0, 12 * sizeof(v[0]));
    v[9] = (unsigned long long)g_arena_threads;
    v[11] = g_extra_bytes;
    if (g_arena_merge) {
        v[0] = g_ma_peak_free;
        v[1] = g_ma_peak_blocks;
        v[2] = g_ma_peak_largest;
        v[3] = g_ma_ovf_req;
        v[4] = g_ma_ovf_free;
        v[5] = g_ma_ovf_largest;
        v[6] = g_ma[0].base ? g_ma[0].free_bytes : g_arena_size;
        v[7] = g_ma[0].base ? ma_largest(&g_ma[0]) : g_arena_size;
        v[8] = g_ma_bad;
        v[10] = g_ma_grown;
    }
    const bool on = g_arena_merge != 0;
    heap_unlock();
    return on;
}
#ifdef LSFG_HEAP_TEST
/* the host tests: every pool walked block by block. 0 = sound; else the first rule broken (1 a header's magic, 2 a
 * `prev` that is not the block before's size, 3 two free neighbours, 4 the blocks do not end at the pool's end, 5 the
 * free bytes or blocks counted differ from the pool's, 6 a free block missing from its list) */
extern "C" int lsfg_heap_arena_check(void)
{
    int bad = 0;
    heap_lock();
    for (int k = 0; !bad && g_arena_merge && k < 1 + g_nextra; k++) {
        const ma_pool *const p = &g_ma[k];
        if (!p->base)
            continue;
        size_t free_bytes = 0, prev = 0;
        uint32_t free_blocks = 0;
        bool prev_free = false;
        ma_hdr *h = (ma_hdr *)p->base;
        for (;;) {
            if (h->magic != MA_MAGIC)
                bad = 1;
            else if (h->prev != prev)
                bad = 2;
            else if (prev_free && (h->flags & MA_FREE))
                bad = 3;
            if (bad)
                break;
            if (h->flags & MA_FREE) {
                free_bytes += h->size;
                free_blocks++;
                unsigned fl, sl;
                ma_map(h->size, &fl, &sl);
                const ma_hdr *f = p->list[fl][sl];
                while (f && f != h)
                    f = ((const ma_links *)(f + 1))->next;
                if (!f) {
                    bad = 6;
                    break;
                }
            }
            prev_free = (h->flags & MA_FREE) != 0;
            prev = h->size;
            if (h->flags & MA_LAST) {
                if ((uint8_t *)(h + 1) + h->size != p->base + p->size)
                    bad = 4;
                break;
            }
            h = ma_next(h);
            if ((uint8_t *)h >= p->base + p->size) {
                bad = 4;
                break;
            }
        }
        if (!bad && (free_bytes != p->free_bytes || free_blocks != p->free_blocks))
            bad = 5;
    }
    heap_unlock();
    return bad;
}
#endif
/* is the caller the driver's compile thread? Its stack lies in a live block of COMPILE_STACK_BYTES (not the arena,
 * which was module_start's test thread's stack of the same size) */
static bool on_compile_thread(void)
{
    const uint8_t *const sp = (const uint8_t *)__builtin_frame_address(0);
    bool yes = false;
    heap_lock();
    for (int i = 0; i < g_nlarge && !yes; i++) {
        const large_rec *const r = &g_large[i];
        yes = !r->freed && r->size == COMPILE_STACK_BYTES && r->ptr != (void *)g_arena_base && sp >= (const uint8_t *)r->ptr &&
              sp < (const uint8_t *)r->ptr + r->size;
    }
    heap_unlock();
    return yes;
}
static void abort_note(const char *head, const char *what, size_t size, const char *tail)
{
    char b[400];
    char *o = b;
    o = put_s(o, head);
    o = put_s(o, what);
    o = put_s(o, " ");
    o = put_u(o, size);
    o = put_s(o, " bytes: ");
    o = put_s(o, tail);
    *o++ = (char)10;
    heap_write(b, (size_t)(o - b));
}
/* a request inside a compile scope that nothing could serve (test: that the test refuses). Does not return when the
 * driver's handler takes the signal; returns for the caller to answer as before (NULL; the test: to serve it) */
static void compile_no_memory(const char *what, size_t size, bool test)
{
    if (!g_abort_on || !arena_on() || __atomic_load_n(&g_compile_dead, __ATOMIC_ACQUIRE))
        return;
    struct sigaction cur;
    memset(&cur, 0, sizeof(cur));
    const bool mine = on_compile_thread();
    const bool handler = sigaction(SIGABRT, nullptr, &cur) == 0 && cur.sa_handler != SIG_DFL && cur.sa_handler != SIG_IGN &&
                         cur.sa_handler != g_abort_base;
    if (!mine || !handler) {
        heap_lock();
        const bool first = g_abort_not++ < 8;
        heap_unlock();
        if (first)
            abort_note(test ? "COMPILE ABORT TEST, not run: " : "COMPILE OUT OF MEMORY, NOT ABORTED: ", what, size,
                       !mine ? "not on the driver's compile thread (its own stack block) - answered as before"
                             : "the driver's SIGABRT handler is not in place - answered as before");
        return;
    }
    heap_lock();
    __atomic_store_n(&g_compile_dead, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&g_abort_test_armed, 0, __ATOMIC_RELEASE);
    g_abort_raised++;
    g_arena_hold = 0; /* the reserve, for the failure paths */
    if (g_ma_reserve) {
        ma_release(&g_ma[0], (ma_hdr *)g_ma_reserve - 1);
        g_ma_reserve = nullptr;
    }
    heap_unlock();
    abort_note(test ? "COMPILE ABORTED (the test, ps5-fg-arena-abort-test): " : "COMPILE ABORTED: ", what, size,
               test ? "refused on purpose - SIGABRT to the driver's compile thread: this pipeline fails, no shader is "
                      "compiled again this session"
                    : "no memory left (the arena, its extra arenas, the game's heap) - SIGABRT to the driver's compile "
                      "thread: this pipeline fails, no shader is compiled again this session");
    pthread_kill(pthread_self(), SIGABRT);
    /* still here: the signal was blocked or its handler returned */
    heap_lock();
    g_abort_back++;
    heap_unlock();
    abort_note("COMPILE ABORT: ", what, size, "SIGABRT came back (blocked, or its handler returned) - answered as before");
}
/* the test: the compile thread's budget; false once it is spent (and the abort did not take the thread away) */
static void abort_test_count(const char *what, size_t size)
{
    if (!__atomic_load_n(&g_abort_test_armed, __ATOMIC_ACQUIRE) || !arena_on() || !on_compile_thread())
        return;
    if (__atomic_sub_fetch(&g_abort_test_left, (long long)size, __ATOMIC_ACQ_REL) >= 0)
        return;
    __atomic_store_n(&g_abort_test_armed, 0, __ATOMIC_RELEASE); /* once: whatever happens, the request is served after */
    compile_no_memory(what, size, true);
}
/* module_start, before the arena's first block: 1 = a compile out of memory is aborted (see above) */
extern "C" void lsfg_heap_abort_mode(int on)
{
    heap_lock();
    if (g_arena_allocs == 0) {
        g_abort_on = on ? 1 : 0;
        g_arena_hold = on ? ABORT_RESERVE : 0; /* an arena is 1 MiB at least (lsfg_heap_arena) */
    }
    heap_unlock();
}
/* the test: from now the compile thread gets `bytes` more from the arena, then its next request is refused and the
 * compile aborted; bytes < 0 = the test put away (the compile ended before the budget did) */
extern "C" void lsfg_heap_abort_test(long long bytes)
{
    if (!g_abort_on)
        return;
    __atomic_store_n(&g_abort_test_left, bytes < 0 ? 0 : bytes, __ATOMIC_RELEASE);
    __atomic_store_n(&g_abort_test_armed, bytes >= 0 ? 1 : 0, __ATOMIC_RELEASE);
}
/* 1 once a compile was aborted: the compiler's state is not to be trusted again (the module refuses later builds) */
extern "C" int lsfg_heap_compile_dead(void)
{
    return __atomic_load_n(&g_compile_dead, __ATOMIC_ACQUIRE);
}
/* for the logs: v[0] the switch, v[1] compiles aborted, v[2] requests out of memory in a scope that were not (another
 * thread's, or no handler), v[3] signals that came back */
extern "C" void lsfg_heap_abort_stats(unsigned long long v[4])
{
    heap_lock();
    v[0] = (unsigned long long)g_abort_on;
    v[1] = g_abort_raised;
    v[2] = g_abort_not;
    v[3] = g_abort_back;
    heap_unlock();
}
/* +1 before pipelines are built, -1 after: small blocks come from the arena in between (any thread) */
extern "C" void lsfg_heap_scope(int delta)
{
    if (delta > 0 && g_abort_on && __atomic_load_n(&g_arena_scope, __ATOMIC_ACQUIRE) == 0) {
        struct sigaction cur; /* the handler outside a compile: the driver's own, inside one, differs from it */
        memset(&cur, 0, sizeof(cur));
        if (sigaction(SIGABRT, nullptr, &cur) == 0)
            g_abort_base = cur.sa_handler;
    }
    __atomic_add_fetch(&g_arena_scope, delta, __ATOMIC_ACQ_REL);
}
extern "C" void lsfg_heap_arena_stats(size_t *size, size_t *used, size_t *live, size_t *peak, unsigned long long *allocs,
                                      unsigned long long *full)
{
    heap_lock();
    *size = g_arena_size;
    *used = g_arena_used;
    *live = g_arena_live;
    *peak = g_arena_live_peak;
    *allocs = g_arena_allocs;
    *full = g_arena_full;
    heap_unlock();
}
/* the arena fix's counts: blocks cut from the extra arenas, the extra arenas mapped (and the maps the kernel refused),
 * their live peak, and requests inside a compile scope that still went to the game's heap (of those, reallocs of a
 * block the game's heap had given before the scope: heap.cpp cannot move one, it does not know its size) */
extern "C" void lsfg_heap_arena_extra(unsigned long long *game_realloc, unsigned long long *extra_cuts, int *extra_maps,
                                      unsigned long long *map_fails, size_t *extra_peak, unsigned long long *game)
{
    heap_lock();
    *game_realloc = g_scope_sys_realloc;
    *extra_cuts = g_extra_cuts;
    *extra_maps = g_nextra;
    *map_fails = g_extra_map_fails;
    *extra_peak = g_extra_peak;
    *game = g_scope_sys;
    heap_unlock();
}

static void lsfg_heap_arena_line(const char *title)
{
    char b[560];
    char *o = b;
    heap_lock();
    const size_t size = g_arena_size, used = g_arena_used, live = g_arena_live, peak = g_arena_live_peak;
    const unsigned long long allocs = g_arena_allocs, full = g_arena_full;
    const unsigned long long cuts = g_extra_cuts, game = g_scope_sys, game_re = g_scope_sys_realloc;
    const size_t extra_peak = g_extra_peak;
    const int extras = g_nextra, merge = g_arena_merge;
    const size_t m_free = merge && g_ma[0].base ? g_ma[0].free_bytes : 0;
    const size_t m_blocks = merge && g_ma[0].base ? g_ma[0].free_blocks : 0;
    const size_t m_largest = merge && g_ma[0].base ? ma_largest(&g_ma[0]) : 0;
    heap_unlock();
    o = put_s(o, "-- ");
    o = put_s(o, title);
    o = put_s(o, ": arena ");
    o = put_u(o, size >> 10);
    o = put_s(o, " KiB, cut ");
    o = put_u(o, used >> 10);
    o = put_s(o, ", live ");
    o = put_u(o, live >> 10);
    o = put_s(o, ", live peak ");
    o = put_u(o, peak >> 10);
    o = put_s(o, " KiB; ");
    o = put_u(o, allocs);
    o = put_s(o, " blocks handed out, ");
    o = put_u(o, full);
    o = put_s(o, " requests it had no room for (");
    o = put_u(o, cuts);
    o = put_s(o, " from ");
    o = put_u(o, (unsigned long long)extras);
    o = put_s(o, " extra arenas, peak ");
    o = put_u(o, extra_peak >> 10);
    o = put_s(o, " KiB; ");
    o = put_u(o, game);
    o = put_s(o, " to the game's heap, ");
    o = put_u(o, game_re);
    o = put_s(o, " of them reallocs of its own blocks)");
    if (merge) {
        o = put_s(o, "; merging allocator: ");
        o = put_u(o, m_free >> 10);
        o = put_s(o, " KiB free in ");
        o = put_u(o, m_blocks);
        o = put_s(o, " blocks, the largest ");
        o = put_u(o, m_largest >> 10);
        o = put_s(o, " KiB");
    }
    *o++ = (char)10;
    heap_write(b, (size_t)(o - b));
}

extern "C" void *malloc(size_t size)
{
    if (size >= LSFG_LARGE_MIN) {
        void *p = direct_alloc(size, LSFG_PAGE);
        if (p)
            return p;
        if (g_malloc) {
            void *q = g_malloc(size);
            if (arena_on())
                __atomic_add_fetch(&g_scope_sys, 1, __ATOMIC_RELAXED);
            heap_note("malloc", size, 1, q);
            if (!q)
                compile_no_memory("malloc", size, false);
            return q;
        }
    } else if (arena_on()) {
        abort_test_count("malloc", size);
        void *p = arena_alloc(size);
        if (p)
            return p;
    }
    if (g_malloc) {
        void *q = g_malloc(size);
        g_sys_calls++;
        if (arena_on())
            __atomic_add_fetch(&g_scope_sys, 1, __ATOMIC_RELAXED); /* inside a compile: should stay 0 (the arena fix) */
        g_sys_bytes += size;
        if (!q) {
            heap_small("malloc", size);
            compile_no_memory("malloc", size, false);
        }
        return q;
    }
    return direct_alloc(size, 16); /* before lsfg_heap_init: serve from direct memory too */
}

extern "C" void free(void *p)
{
    if (!p)
        return;
    if (arena_free(p))
        return; /* back on its size class's list */
    if (direct_free(p))
        return; /* back on the reuse list */
    if (g_free)
        g_free(p);
}

extern "C" void *calloc(size_t n, size_t s)
{
    if (n && s > (size_t)-1 / n)
        return nullptr;
    const size_t total = n * s;
    if (total >= LSFG_LARGE_MIN) {
        void *p = direct_alloc(total, LSFG_PAGE);
        if (p) {
            memset(p, 0, total);
            return p;
        }
        heap_note("calloc", total, 0, nullptr);
        compile_no_memory("calloc", total, false);
        return nullptr;
    }
    if (arena_on()) {
        abort_test_count("calloc", total);
        void *p = arena_alloc(total);
        if (p) {
            memset(p, 0, total ? total : 1);
            return p;
        }
    }
    if (g_calloc) {
        void *q = g_calloc(n, s);
        g_sys_calls++;
        if (arena_on())
            __atomic_add_fetch(&g_scope_sys, 1, __ATOMIC_RELAXED); /* inside a compile: should stay 0 (the arena fix) */
        g_sys_bytes += total;
        if (!q) {
            heap_small("calloc", total);
            compile_no_memory("calloc", total, false);
        }
        return q;
    }
    void *p = direct_alloc(total ? total : 1, 16);
    if (p)
        memset(p, 0, total ? total : 1);
    return p;
}

extern "C" void *realloc(void *p, size_t size)
{
    if (!p)
        return malloc(size);
    const int pool = g_arena_merge ? ma_pool_of((const uint8_t *)p) : -1;
    if (pool >= 0) {
        void *q = nullptr;
        size_t old = 0;
        if (ma_realloc(p, pool, size, &q, &old))
            return q; /* it fits where it is, or grew there */
        q = malloc(size);
        if (q) {
            memcpy(q, p, old);
            free(p);
        }
        return q;
    }
    const size_t acap = arena_cap(p);
    if (acap) {
        if (size <= acap)
            return p; /* it fits where it is */
        void *q = malloc(size);
        if (q) {
            memcpy(q, p, acap);
            free(p);
        }
        return q;
    }
    size_t old = 0;
    if (is_direct(p, &old)) {
        void *q = malloc(size);
        if (q) {
            const size_t copy = old < size ? old : size;
            if (copy)
                memcpy(q, p, copy);
            free(p); /* the old block goes back on the reuse list (after the copy) */
        }
        return q;
    }
    if (g_realloc) {
        void *q = g_realloc(p, size);
        g_sys_calls++;
        if (arena_on()) { /* a block the game's heap gave before the scope: grown where it lives (size unknown here) */
            __atomic_add_fetch(&g_scope_sys, 1, __ATOMIC_RELAXED);
            __atomic_add_fetch(&g_scope_sys_realloc, 1, __ATOMIC_RELAXED);
        }
        g_sys_bytes += size;
        if (!q && size) {
            heap_small("realloc", size);
            compile_no_memory("realloc", size, false);
        }
        return q;
    }
    return nullptr;
}

extern "C" int posix_memalign(void **memptr, size_t alignment, size_t size)
{
    if (alignment < sizeof(void *))
        alignment = sizeof(void *);
    if ((alignment & (alignment - 1)) != 0)
        return 22; /* EINVAL */
    if (size >= LSFG_LARGE_MIN || !g_posix_memalign) {
        void *p = direct_alloc(size, alignment);
        if (!p)
            return 12; /* ENOMEM */
        *memptr = p;
        return 0;
    }
    if (alignment <= 16 && arena_on()) {
        abort_test_count("posix_memalign", size);
        void *p = arena_alloc(size);
        if (p) {
            *memptr = p;
            return 0;
        }
    }
    const int rc = g_posix_memalign(memptr, alignment, size);
    g_sys_calls++;
    g_sys_bytes += size;
    if (arena_on())
        __atomic_add_fetch(&g_scope_sys, 1, __ATOMIC_RELAXED);
    if (rc != 0) {
        heap_small("posix_memalign", size);
        compile_no_memory("posix_memalign", size, false);
    }
    return rc;
}

/* aligned_alloc/memalign in terms of posix_memalign (which routes large to direct memory) */
extern "C" void *aligned_alloc(size_t alignment, size_t size)
{
    void *p = nullptr;
    if (posix_memalign(&p, alignment, size) != 0)
        return nullptr;
    return p;
}

extern "C" void *memalign(size_t alignment, size_t size)
{
    return aligned_alloc(alignment, size);
}
