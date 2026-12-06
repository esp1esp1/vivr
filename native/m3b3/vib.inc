/* ---- THE GAME'S CONTROLLER RUMBLE, read (owner 2026-12-06: "what will give us feedback or vibration in the wheel?").
 * GTA sends a steering wheel no force feedback; whether it rumbles the DualSense through libScePad - and so whether
 * that rumble could be passed on to the wheel's motor (the launcher's USB route, native/auto/wheel_usb.inc) - is what
 * this measures. The eboot imports scePadSetVibration (NID yFVnOdGxvZY, GOT eboot+0xa3ea7a8: two motor strengths
 * 0..255, large at +0 and small at +1 of its parameter) and scePadSetTriggerEffect (2JgFB2n9oUM, GOT eboot+0xa3ea7a0:
 * the adaptive triggers; the parameter's byte 0 the trigger mask, L2 1 / R2 2), not scePadSetVibrationMode (NIDs from
 * claimore22/ps5rs libScePad.txt; GOT slots from the eboot's .rela.plt, the same way scePadReadState's 0xa3ea780 reads).
 * Both GOT slots point here (installed with menu.inc's pad hook): each call goes to the library unchanged; a change of
 * the vibration's strengths or of the trigger parameter's first 32 bytes goes into a ring the worker writes out
 * (vib_poll, from menu_poll) while /data/vivr/ps5-fg-vib-log is there - to /data/vivr/ps5-vib.txt, with call counts.
 * Nothing is written from the game's thread. ---- */
#define VIB_GOT (GAME_BASE + 0xa3ea7a8ull)  /* scePadSetVibration */
#define TRIG_GOT (GAME_BASE + 0xa3ea7a0ull) /* scePadSetTriggerEffect */
#define VIB_LOG_FLAG VIVR_DIR "ps5-fg-vib-log"
#define VIB_LOG VIVR_DIR "ps5-vib.txt"
#define VIB_RING 1024
typedef int32_t (*vib_fn)(int32_t handle, const void *param);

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
/* the two GOT slots to the hooks (menu.inc's install, after the pad hook: the same .got page); a slot that does not hold
 * a library address is left alone */
static void vib_install(void)
{
    const uint64_t v = *(volatile uint64_t *)(uintptr_t)VIB_GOT, t = *(volatile uint64_t *)(uintptr_t)TRIG_GOT;
    const bool v_ok = v && !(v >= GAME_BASE && v < GAME_BASE + 0xe7c8000ull);
    const bool t_ok = t && !(t >= GAME_BASE && t < GAME_BASE + 0xe7c8000ull);
    if (!v_ok && !t_ok)
    {
        g_vib_hook_rc = 1;
        return;
    }
    const uint64_t page = VIB_GOT & ~0x3fffull; /* TRIG_GOT shares it */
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
    mprotect((void *)(uintptr_t)page, 0x4000, 0x1);
    g_vib_hook_rc = (v_ok ? 0 : 4) | (t_ok ? 0 : 8);
    flog(VIVR_DIR "ps5-worker.txt", "vibration: scePadSetVibration %s (%#llx), scePadSetTriggerEffect %s (%#llx)\n",
         v_ok ? "hooked" : "NOT hooked", (unsigned long long)v, t_ok ? "hooked" : "NOT hooked", (unsigned long long)t);
}
/* the worker, twice a second: the ring's new events and the call counts, while the switch is there */
static void vib_poll(void)
{
    const uint32_t head = __atomic_load_n(&g_vib_head, __ATOMIC_ACQUIRE);
    if (!sw_on(VIB_LOG_FLAG))
    {
        g_vib_tail = head;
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
    if (calls != s_calls || tcalls != s_tcalls)
    {
        flog(VIB_LOG, "%9.3f calls: vibration %llu (+%llu), trigger effect %llu (+%llu)\n",
             (double)TSC_NS(g_vib_t0, tsc()) / 1e9, (unsigned long long)calls, (unsigned long long)(calls - s_calls),
             (unsigned long long)tcalls, (unsigned long long)(tcalls - s_tcalls));
        s_calls = calls, s_tcalls = tcalls;
    }
}
