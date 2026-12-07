/* haze_reset.inc - zero the game's heat-haze input after every reset (ported from upstream ps5-mvfg #194:
 * eff1d34 ul_haze_after_reset, 2bd29c7 the off switch on the worker, ced6f76; adapted for VIVR, 2026-12-07).
 *
 * Upstream found (ljk1291, eff1d34): after some live resolution changes far detail turned into "wavy glass" (a heat
 * shimmer that does not match the weather) until the next reset, with TAA and any upscaler. The game's HeatHaze post
 * effect (drawn in 0x3837d00) has three 1/8-size targets, 0xbf0dc78 / 80 / 88. Every reset frees them and makes them
 * again (0x3864d90 -> 0x3868f70) WITHOUT clearing their memory. Pass 2 reads the second one (0xbf0dc80) as its
 * distortion input, and nothing ever writes it. A launch gets zeroed pages; a reset reuses memory the freed images
 * held, so the distortion field starts as leftover data (upstream base PS5 13.60: 22-100 % of its qwords not zero).
 *
 * In VIVR the resets that trigger this are the live PSSR switches (vr.inc vr_pssr_live_poll sets the game's reset
 * request byte). An earlier VIVR review asked to run this from the TAA/PSSR apply hook on the render thread
 * (mvview.inc mv_apply_hook), not from an upscale_live.inc VIVR does not carry. So: the render thread, once after
 * every reset (the target object, its descriptor or VIVR's own reset count from vr_pssr_live_poll changed), zeroes
 * that one target - only an uncompressed single-level 2D image inside a CPU-writable mapping - while the game is not
 * in a reset (0xe3bdd41 == 0). The off switch is read on the worker (hz_poll), never on the render thread, because
 * sw_on() falls back to a stat() on the first call / a full cache / no housekeeping thread (upstream 2bd29c7); a
 * /data stat every frame on the render thread is what that commit removed. The worker logs one line per zeroing.
 *
 * Switch: /data/vivr/ps5-fg-haze-reset-off turns the zeroing off (default: on - it is the #194 fix). With it off,
 * vr.inc vr_haze_poll falls back to c97's AUTO behaviour (the haze off after the first live switch). */

/* needs mv_ld / mv_plausible / mv_desc_size (mvview.inc, above) and sceKernelQueryMemoryProtection (dcbprobe.inc) */

#define HZ_HAZE_IN (GAME_BASE + 0xbf0dc80ull)         /* the second HeatHaze target's object (pass 2's distortion input) */
#define HZ_IN_RESET (GAME_BASE + 0xe3bdd41ull)        /* byte: 1 while 0x852fa50 runs a reset (vr.inc VR_IN_RESET) */
#define HZ_MAX (8ull << 20)                           /* a sanity cap: the target is ~480x270, far under this */

static volatile bool g_hz_off = false;    /* worker (hz_poll): the ps5-fg-haze-reset-off switch - zeroing disabled */
static volatile uint64_t g_hz_reset_req = 0; /* vr.inc vr_pssr_live_poll bumps this once per completed live switch */
static uint64_t g_hz_gen = 0;             /* render thread: the target last handled */
static volatile uint64_t g_hz_n = 0;      /* targets handled (the worker logs each new one) */
static struct
{
    uint64_t base, bytes, nonzero;
    uint32_t w, h, fmt, sw, why; /* why: 0 = zeroed */
} g_hz;

/* bytes per texel of GFX10 image formats 1-77 (0: not handled) */
static uint32_t hz_bpp(uint32_t f)
{
    return f == 0u ? 0u : f <= 6u ? 1u : f <= 19u ? 2u : f <= 61u ? 4u : f <= 71u ? 8u : (f >= 75u && f <= 77u) ? 16u : 0u;
}
/* level 0 in whole swizzle blocks (256 B / 4 KiB / 64 KiB; a 2D block is 2^ceil(n/2) x 2^floor(n/2) texels,
 * n = log2(block bytes / texel bytes)); 0: linear or a mode not handled */
static uint64_t hz_bytes(uint32_t w, uint32_t h, uint32_t bpp, uint32_t sw)
{
    uint32_t lb = 0;
    if (sw >= 1u && sw <= 3u)
        lb = 8;
    else if ((sw >= 4u && sw <= 7u) || (sw >= 20u && sw <= 23u))
        lb = 12;
    else if ((sw >= 8u && sw <= 11u) || (sw >= 16u && sw <= 19u) || (sw >= 24u && sw <= 27u))
        lb = 16;
    const uint32_t eb = bpp == 1u ? 0u : bpp == 2u ? 1u : bpp == 4u ? 2u : bpp == 8u ? 3u : bpp == 16u ? 4u : 99u;
    if (!lb || eb > lb)
        return 0;
    const uint32_t n = lb - eb, bw = 1u << ((n + 1u) / 2u), bh = 1u << (n / 2u);
    return (uint64_t)((w + bw - 1u) / bw * bw) * (uint64_t)((h + bh - 1u) / bh * bh) * bpp;
}

/* render thread, after the apply forwards: zero the heat-haze input once per reset */
static void hz_after_reset(void)
{
    if (g_hz_off)
        return;
    if (*(const volatile uint8_t *)(uintptr_t)HZ_IN_RESET != 0)
        return;
    const uint64_t obj = *(const volatile uint64_t *)(uintptr_t)HZ_HAZE_IN;
    const uint64_t desc = mv_ld(mv_ld(mv_ld(obj, 8), 0x28), 0x18);
    if (!mv_plausible(desc))
        return;
    const uint64_t gen = obj ^ (mv_ld(desc, 0) << 3) ^ (__atomic_load_n(&g_hz_reset_req, __ATOMIC_ACQUIRE) << 47);
    if (gen == g_hz_gen)
        return;
    g_hz_gen = gen;
    uint32_t t[8];
    for (int i = 0; i < 8; i++)
        t[i] = *(const volatile uint32_t *)(uintptr_t)(desc + 4u * (uint64_t)i);
    const uint64_t base = ((uint64_t)(t[1] & 0xffu) << 32 | t[0]) << 8;
    const uint64_t meta = ((uint64_t)t[7] << 8 | (t[6] >> 24)) << 8;
    uint32_t w = 0, h = 0;
    mv_desc_size(t[1], t[2], &w, &h);
    const uint32_t fmt = (t[1] >> 20) & 0x1ffu, sw = (t[3] >> 20) & 0x1fu;
    const uint64_t bytes = hz_bytes(w, h, hz_bpp(fmt), sw);
    void *ms = nullptr, *me = nullptr;
    uint32_t prot = 0, why = 0;
    uint64_t nonzero = 0;
    if ((t[3] >> 28) != 9u || ((t[3] >> 12) & 0xffu) != 0u || !base || w > 4096u || h > 4096u)
        why = 1; /* not 2D, or base / last level not 0 */
    else if (!bytes)
        why = 2;
    else if (meta || ((t[6] >> 21) & 1u))
        why = 3;
    else if (bytes > HZ_MAX)
        why = 4;
    else if (!sceKernelQueryMemoryProtection ||
             sceKernelQueryMemoryProtection((void *)(uintptr_t)base, &ms, &me, &prot) != 0 ||
             base < (uint64_t)(uintptr_t)ms || base + bytes > (uint64_t)(uintptr_t)me || (prot & 3u) != 3u)
        why = 5;
    else
    {
        for (uint64_t o = 0; o < bytes; o += 8u)
            nonzero += *(const volatile uint64_t *)(uintptr_t)(base + o) != 0;
        memset((void *)(uintptr_t)base, 0, (size_t)bytes);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
    }
    g_hz.base = base;
    g_hz.bytes = bytes;
    g_hz.nonzero = nonzero;
    g_hz.w = w;
    g_hz.h = h;
    g_hz.fmt = fmt;
    g_hz.sw = sw;
    g_hz.why = why;
    __atomic_add_fetch(&g_hz_n, 1u, __ATOMIC_RELEASE);
}

/* worker (mvview_poll, twice a second): refresh the off switch (so the render thread never stats) and log each
 * zeroing the render thread did */
static void hz_poll(void)
{
    g_hz_off = sw_on(VIVR_DIR "ps5-fg-haze-reset-off");
    static uint64_t logged = 0;
    const uint64_t n = __atomic_load_n(&g_hz_n, __ATOMIC_ACQUIRE);
    if (n == logged)
        return;
    logged = n;
    static const char *const why[] = {"", "not a single-level 2D image", "format or swizzle not handled",
                                      "compressed", "larger than 8 MiB", "not in a CPU-writable mapping"};
    const uint32_t y = g_hz.why; /* 0-5; the render thread may overwrite the record meanwhile: a log line only */
    if (y == 0u)
        flog(VIVR_DIR "ps5-worker.txt",
             "haze reset: heat-haze input %ux%u (fmt %u sw %u) zeroed, %llu bytes; %llu of %llu qwords were not zero\n",
             g_hz.w, g_hz.h, g_hz.fmt, g_hz.sw, (unsigned long long)g_hz.bytes, (unsigned long long)g_hz.nonzero,
             (unsigned long long)(g_hz.bytes / 8u));
    else
        flog(VIVR_DIR "ps5-worker.txt", "haze reset: heat-haze input NOT zeroed: %s (base %#llx %ux%u fmt %u sw %u)\n",
             why[y], (unsigned long long)g_hz.base, g_hz.w, g_hz.h, g_hz.fmt, g_hz.sw);
}
