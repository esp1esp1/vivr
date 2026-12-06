/* ---- THE GAME'S CONTROLLER RUMBLE, read (owner 2026-12-05: "what will give us feedback or vibration in the wheel?").
 * GTA sends a steering wheel no force feedback; whether it rumbles the DualSense through libScePad - and so whether
 * that rumble could be passed on to the wheel's motor (the launcher's USB route, native/auto/wheel_usb.inc) - is what
 * this measures. The eboot imports scePadSetVibration (NID yFVnOdGxvZY, GOT eboot+0xa3ea7a8: two motor strengths
 * 0..255, large at +0 and small at +1 of its parameter) and scePadSetTriggerEffect (2JgFB2n9oUM, GOT eboot+0xa3ea7a0:
 * the adaptive triggers; the parameter's byte 0 the trigger mask, L2 1 / R2 2), not scePadSetVibrationMode (NIDs from
 * claimore22/ps5rs libScePad.txt; GOT slots from the eboot's .rela.plt, the same way scePadReadState's 0xa3ea780 reads).
 * Both GOT slots point here (installed with menu.inc's pad hook, only when /data/vivr/ps5-fg-vib-log is there at the
 * game's start - the console went down as the game closed after the first session with them, cause unknown: without
 * the switch the game runs as before them): each call goes to the library unchanged; a change of
 * the vibration's strengths or of the trigger parameter's first 32 bytes goes into a ring the worker writes out
 * (vib_poll, from menu_poll) while /data/vivr/ps5-fg-vib-log is there - to /data/vivr/ps5-vib.txt, with call counts.
 * Nothing is written from the game's thread.
 * Console 2026-12-05 (c113a, a motorcycle ridden and crashed, then a gun fired): scePadSetVibration ~40 calls a second,
 * all 0 / 0 but 13 pulses of 50 (one of 75), 50-100 ms, all while shooting - none while riding or crashing. So the
 * driving feel goes to the DualSense another way: its haptics are an audio stream.
 * THE AUDIO PROBE (c113b, the same switch and log): GTA imports sceAudioOutOpen / Output (GOT eboot+0xa3ea508 /
 * +0xa3ea510) and sceAudioOut2PortCreate / PortSetAttributes (+0xa3ea530 / +0xa3ea540; NIDs from ps5rs). Those four
 * pass through hooks too: an open's arguments (user, port type - 4 = the pad speaker -, length, rate, format) and its
 * handle, a PortCreate's arguments with the first 48 bytes its pointer arguments point at, a port's first four
 * PortSetAttributes with 64 bytes of its attribute list; and per sceAudioOut handle, every half second, the calls
 * and the loudest sample of each buffer's first 128 (as 16-bit and as float: the format is unknown when the port was
 * opened before the hook) - which port follows a crash is the haptics. ---- */
#define VIB_GOT (GAME_BASE + 0xa3ea7a8ull)  /* scePadSetVibration */
#define TRIG_GOT (GAME_BASE + 0xa3ea7a0ull) /* scePadSetTriggerEffect */
#define VIB_LOG_FLAG VIVR_DIR "ps5-fg-vib-log"
#define VIB_LOG VIVR_DIR "ps5-vib.txt"
#define VIB_RING 1024
#define AO_GOT_OPEN (GAME_BASE + 0xa3ea508ull)     /* sceAudioOutOpen */
#define AO_GOT_OUTPUT (GAME_BASE + 0xa3ea510ull)   /* sceAudioOutOutput */
#define AO2_GOT_CREATE (GAME_BASE + 0xa3ea530ull)  /* sceAudioOut2PortCreate */
#define AO2_GOT_SETATTR (GAME_BASE + 0xa3ea540ull) /* sceAudioOut2PortSetAttributes */
#define AO_SLOTS 16
#define AO_TEXT_RING 128
typedef int32_t (*vib_fn)(int32_t handle, const void *param);
typedef int32_t (*ao_open_fn)(int32_t user, int32_t type, int32_t index, uint32_t len, uint32_t freq, uint32_t param);
typedef uint64_t (*any6_fn)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);

struct vib_event
{
    uint64_t t;
    int32_t handle;
    uint8_t kind; /* 0 vibration, 1 trigger effect */
    uint8_t data[32];
};
static vib_event g_vib_ring[VIB_RING];
static volatile uint32_t g_vib_head = 0; /* events written (the ring index is head % VIB_RING) */
static uint32_t g_vib_tail = 0;          /* events the worker has looked at */
static volatile uint64_t g_vib_calls = 0, g_trig_calls = 0;
static uint64_t g_vib_orig = 0, g_trig_orig = 0, g_vib_t0 = 0;
static volatile uint8_t g_vib_large = 0, g_vib_small = 0; /* the game's latest strengths (any handle) */
static int g_vib_hook_rc = -1;

static void vib_push(int32_t handle, uint8_t kind, const uint8_t *d, size_t n)
{
    const uint32_t i = __atomic_fetch_add(&g_vib_head, 1, __ATOMIC_ACQ_REL);
    vib_event &e = g_vib_ring[i % VIB_RING];
    e.t = tsc(), e.handle = handle, e.kind = kind;
    memset(e.data, 0, sizeof(e.data));
    memcpy(e.data, d, n);
}
static int32_t vib_hook(int32_t handle, const void *param)
{
    __atomic_fetch_add(&g_vib_calls, 1, __ATOMIC_RELAXED);
    if (param)
    {
        static uint16_t s_last = 0xffff; /* both strengths, any handle */
        const uint8_t *p = (const uint8_t *)param;
        g_vib_large = p[0];
        g_vib_small = p[1];
        const uint16_t v = (uint16_t)(p[0] | p[1] << 8);
        if (v != s_last)
        {
            s_last = v;
            vib_push(handle, 0, p, 2);
        }
    }
    return ((vib_fn)(uintptr_t)g_vib_orig)(handle, param);
}
static int32_t trig_hook(int32_t handle, const void *param)
{
    __atomic_fetch_add(&g_trig_calls, 1, __ATOMIC_RELAXED);
    if (param)
    {
        static uint8_t s_last[32];
        static bool s_have = false;
        if (!s_have || memcmp(s_last, param, sizeof(s_last)) != 0)
        {
            s_have = true;
            memcpy(s_last, param, sizeof(s_last));
            vib_push(handle, 1, s_last, sizeof(s_last));
        }
    }
    return ((vib_fn)(uintptr_t)g_trig_orig)(handle, param);
}

/* the audio probe: rare events as text lines (formatted on the caller's thread, written by the worker) */
static char g_ao_text[AO_TEXT_RING][224];
static uint64_t g_ao_text_t[AO_TEXT_RING];
static uint32_t g_ao_text_head = 0, g_ao_text_tail = 0;
static void ao_text(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void ao_text(const char *fmt, ...)
{
    const uint32_t i = __atomic_fetch_add(&g_ao_text_head, 1, __ATOMIC_ACQ_REL) % AO_TEXT_RING;
    g_ao_text_t[i] = tsc();
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_ao_text[i], sizeof(g_ao_text[i]), fmt, ap);
    va_end(ap);
}
/* an argument that looks like a user pointer (the library reads what it points at anyway) */
static bool ao_ptr(uint64_t v)
{
    return v >= 0x100000000ull && v < 0x1000000000000ull && !(v & 3);
}
static void ao_hex(char *out, size_t cap, uint64_t p, size_t n)
{
    out[0] = 0;
    if (!ao_ptr(p))
        return;
    const uint8_t *b = (const uint8_t *)(uintptr_t)p;
    size_t k = 0;
    for (size_t i = 0; i < n && k + 3 < cap; i++)
        k += (size_t)snprintf(out + k, cap - k, "%02x", b[i]);
}
/* per sceAudioOut handle: what its open said (when seen) and this half second's calls and peaks */
struct ao_slot
{
    int32_t handle; /* 0 = free */
    int32_t type;   /* -1 = opened before the hook */
    uint32_t len, freq, fmt;
    uint32_t calls, peak16, peakf_milli;
};
static ao_slot g_ao[AO_SLOTS];
static uint64_t g_ao_open_orig = 0, g_ao_output_orig = 0, g_ao2_create_orig = 0, g_ao2_setattr_orig = 0;
static ao_slot *ao_find(int32_t h, bool add)
{
    for (int i = 0; i < AO_SLOTS; i++)
        if (__atomic_load_n(&g_ao[i].handle, __ATOMIC_ACQUIRE) == h)
            return &g_ao[i];
    if (!add)
        return nullptr;
    for (int i = 0; i < AO_SLOTS; i++)
    {
        int32_t z = 0;
        if (__atomic_compare_exchange_n(&g_ao[i].handle, &z, h, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        {
            g_ao[i].type = -1;
            return &g_ao[i];
        }
    }
    return nullptr;
}
static int32_t ao_open_hook(int32_t user, int32_t type, int32_t index, uint32_t len, uint32_t freq, uint32_t param)
{
    const int32_t h = ((ao_open_fn)(uintptr_t)g_ao_open_orig)(user, type, index, len, freq, param);
    ao_text("sceAudioOutOpen(user %#x, type %d, index %d, len %u, freq %u, param %#x) -> %#x\n", (unsigned)user, type,
            index, len, freq, param, (unsigned)h);
    if (h > 0)
        if (ao_slot *s = ao_find(h, true))
            s->type = type, s->len = len, s->freq = freq, s->fmt = param & 0xff;
    return h;
}
static int32_t ao_output_hook(int32_t h, const void *ptr)
{
    if (ptr && h > 0)
        if (ao_slot *s = ao_find(h, true))
        {
            const int16_t *p16 = (const int16_t *)ptr;
            const float *pf = (const float *)ptr;
            uint32_t m16 = 0;
            float mf = 0.0f;
            for (int i = 0; i < 128; i++)
            {
                const int v = p16[i] < 0 ? -p16[i] : p16[i];
                if ((uint32_t)v > m16)
                    m16 = (uint32_t)v;
            }
            for (int i = 0; i < 64; i++)
            {
                const float v = pf[i] < 0.0f ? -pf[i] : pf[i];
                if (v > mf && v < 64.0f) /* not a float stream if larger */
                    mf = v;
            }
            __atomic_fetch_add(&s->calls, 1, __ATOMIC_RELAXED);
            if (m16 > s->peak16)
                s->peak16 = m16;
            const uint32_t fm = (uint32_t)(mf * 1000.0f);
            if (fm > s->peakf_milli)
                s->peakf_milli = fm;
        }
    return ((vib_fn)(uintptr_t)g_ao_output_orig)(h, ptr);
}
static uint64_t ao2_create_hook(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f)
{
    char ha[100], hb[100], hc[100];
    ao_hex(ha, sizeof(ha), a, 48), ao_hex(hb, sizeof(hb), b, 48), ao_hex(hc, sizeof(hc), c, 48);
    const uint64_t rc = ((any6_fn)(uintptr_t)g_ao2_create_orig)(a, b, c, d, e, f);
    ao_text("sceAudioOut2PortCreate(%#llx, %#llx, %#llx, %#llx) -> %#llx\n", (unsigned long long)a,
            (unsigned long long)b, (unsigned long long)c, (unsigned long long)d, (unsigned long long)rc);
    ao_text("  before: a %s\n", ha);
    ao_text("  before: b %s\n", hb);
    ao_text("  before: c %s\n", hc);
    char ca[40];
    ao_hex(ca, sizeof(ca), c, 8);
    char cb[40];
    ao_hex(cb, sizeof(cb), b, 8);
    ao_text("  after: b %s c %s\n", cb, ca);
    return rc;
}
static uint64_t ao2_setattr_hook(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f)
{
    static struct
    {
        uint64_t port;
        uint32_t n;
    } s_seen[16];
    static uint32_t s_nseen = 0;
    uint32_t *count = nullptr;
    for (uint32_t i = 0; i < s_nseen && i < 16; i++)
        if (s_seen[i].port == a)
            count = &s_seen[i].n;
    if (!count && s_nseen < 16)
    {
        s_seen[s_nseen].port = a;
        count = &s_seen[s_nseen++].n;
    }
    if (count && (*count)++ < 4)
    {
        char hb[140];
        ao_hex(hb, sizeof(hb), b, 64);
        ao_text("sceAudioOut2PortSetAttributes(%#llx, %#llx, %#llx, %#llx) | b %s\n", (unsigned long long)a,
                (unsigned long long)b, (unsigned long long)c, (unsigned long long)d, hb);
    }
    return ((any6_fn)(uintptr_t)g_ao2_setattr_orig)(a, b, c, d, e, f);
}
/* the GOT slots to the hooks (menu.inc's install, after the pad hook: the same .got page), only with the switch there;
 * a slot that does not hold a library address is left alone */
static void vib_install(void)
{
    if (!sw_on(VIB_LOG_FLAG))
    {
        g_vib_hook_rc = 16;
        flog(VIVR_DIR "ps5-worker.txt", "vibration: no hooks (no %s at the start)\n", VIB_LOG_FLAG);
        return;
    }
    const uint64_t v = *(volatile uint64_t *)(uintptr_t)VIB_GOT, t = *(volatile uint64_t *)(uintptr_t)TRIG_GOT;
    const bool v_ok = v && !(v >= GAME_BASE && v < GAME_BASE + 0xe7c8000ull);
    const bool t_ok = t && !(t >= GAME_BASE && t < GAME_BASE + 0xe7c8000ull);
    if (!v_ok && !t_ok)
    {
        g_vib_hook_rc = 1;
        return;
    }
    const uint64_t page = VIB_GOT & ~0x3fffull; /* TRIG_GOT and the four audio slots share it */
    if (mprotect((void *)(uintptr_t)page, 0x4000, 0x3) != 0)
    {
        g_vib_hook_rc = 2;
        return;
    }
    g_vib_t0 = tsc();
    if (v_ok)
    {
        g_vib_orig = v;
        *(volatile uint64_t *)(uintptr_t)VIB_GOT = (uint64_t)(uintptr_t)&vib_hook;
    }
    if (t_ok)
    {
        g_trig_orig = t;
        *(volatile uint64_t *)(uintptr_t)TRIG_GOT = (uint64_t)(uintptr_t)&trig_hook;
    }
    struct
    {
        uint64_t got, *orig, hook;
        const char *name;
    } const ao[4] = {
        {AO_GOT_OPEN, &g_ao_open_orig, (uint64_t)(uintptr_t)&ao_open_hook, "sceAudioOutOpen"},
        {AO_GOT_OUTPUT, &g_ao_output_orig, (uint64_t)(uintptr_t)&ao_output_hook, "sceAudioOutOutput"},
        {AO2_GOT_CREATE, &g_ao2_create_orig, (uint64_t)(uintptr_t)&ao2_create_hook, "sceAudioOut2PortCreate"},
        {AO2_GOT_SETATTR, &g_ao2_setattr_orig, (uint64_t)(uintptr_t)&ao2_setattr_hook, "sceAudioOut2PortSetAttributes"},
    };
    char aolog[256];
    size_t k = 0;
    for (const auto &x : ao)
    {
        const uint64_t cur = *(volatile uint64_t *)(uintptr_t)x.got;
        const bool ok = (x.got & ~0x3fffull) == page && cur && !(cur >= GAME_BASE && cur < GAME_BASE + 0xe7c8000ull);
        if (ok)
        {
            *x.orig = cur;
            *(volatile uint64_t *)(uintptr_t)x.got = x.hook;
        }
        k += (size_t)snprintf(aolog + k, sizeof(aolog) - k, " %s %s", x.name, ok ? "hooked" : "NOT hooked");
    }
    mprotect((void *)(uintptr_t)page, 0x4000, 0x1);
    g_vib_hook_rc = (v_ok ? 0 : 4) | (t_ok ? 0 : 8);
    flog(VIVR_DIR "ps5-worker.txt", "vibration: scePadSetVibration %s (%#llx), scePadSetTriggerEffect %s (%#llx);%s\n",
         v_ok ? "hooked" : "NOT hooked", (unsigned long long)v, t_ok ? "hooked" : "NOT hooked", (unsigned long long)t,
         aolog);
}
/* the worker, twice a second: the ring's new events and the call counts, while the switch is there */
static void vib_poll(void)
{
    const uint32_t head = __atomic_load_n(&g_vib_head, __ATOMIC_ACQUIRE);
    if (!sw_on(VIB_LOG_FLAG))
    {
        g_vib_tail = head;
        g_ao_text_tail = __atomic_load_n(&g_ao_text_head, __ATOMIC_ACQUIRE);
        for (int i = 0; i < AO_SLOTS; i++)
            g_ao[i].calls = 0, g_ao[i].peak16 = 0, g_ao[i].peakf_milli = 0;
        return;
    }
    static uint64_t s_calls = 0, s_tcalls = 0;
    const uint64_t calls = g_vib_calls, tcalls = g_trig_calls;
    uint32_t from = g_vib_tail;
    if (head - from > VIB_RING)
    {
        flog(VIB_LOG, "(%u events lost)\n", head - from - VIB_RING);
        from = head - VIB_RING;
    }
    for (uint32_t i = from; i != head; i++)
    {
        const vib_event &e = g_vib_ring[i % VIB_RING];
        const double s = (double)TSC_NS(g_vib_t0, e.t) / 1e9;
        if (e.kind == 0)
            flog(VIB_LOG, "%9.3f vibration pad %#x: large %3u small %3u\n", s, (unsigned)e.handle, e.data[0], e.data[1]);
        else
        {
            char hex[72];
            for (int k = 0; k < 32; k++)
                snprintf(hex + 2 * k, 3, "%02x", e.data[k]);
            flog(VIB_LOG, "%9.3f trigger pad %#x: mask %u | %s\n", s, (unsigned)e.handle, e.data[0], hex);
        }
    }
    g_vib_tail = head;
    {
        const double now_s = (double)TSC_NS(g_vib_t0, tsc()) / 1e9;
        const uint32_t th = __atomic_load_n(&g_ao_text_head, __ATOMIC_ACQUIRE);
        uint32_t tf = g_ao_text_tail;
        if (th - tf > AO_TEXT_RING)
            tf = th - AO_TEXT_RING;
        for (; tf != th; tf++)
            flog(VIB_LOG, "%9.3f %s", (double)TSC_NS(g_vib_t0, g_ao_text_t[tf % AO_TEXT_RING]) / 1e9,
                 g_ao_text[tf % AO_TEXT_RING]);
        g_ao_text_tail = th;
        for (int i = 0; i < AO_SLOTS; i++)
        {
            ao_slot &s = g_ao[i];
            if (!s.handle)
                continue;
            const uint32_t calls = __atomic_exchange_n(&s.calls, 0, __ATOMIC_RELAXED);
            const uint32_t p16 = s.peak16, pf = s.peakf_milli;
            s.peak16 = 0, s.peakf_milli = 0;
            if (calls)
                flog(VIB_LOG, "%9.3f audio %#x (type %d, len %u, freq %u, fmt %u): %u calls, peak s16 %5u float %.3f\n",
                     now_s, (unsigned)s.handle, s.type, s.len, s.freq, s.fmt, calls, p16, pf / 1000.0);
        }
    }
    if (calls != s_calls || tcalls != s_tcalls)
    {
        flog(VIB_LOG, "%9.3f calls: vibration %llu (+%llu), trigger effect %llu (+%llu)\n",
             (double)TSC_NS(g_vib_t0, tsc()) / 1e9, (unsigned long long)calls, (unsigned long long)(calls - s_calls),
             (unsigned long long)tcalls, (unsigned long long)(tcalls - s_tcalls));
        s_calls = calls, s_tcalls = tcalls;
    }
}
