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
 * THE AUDIO PROBE. c113b hooked sceAudioOutOpen / Output, sceAudioOut2PortCreate / PortSetAttributes: no opens, no
 * outputs, no creates (GTA makes its ports before menu.inc's install); PortSetAttributes ~190 a second for each of 16
 * ports - 0x30001, 0x60002, 0 and objects 0x80000000..0x8000000c - each call an attribute list {u32 id; s32; const
 * void *value; size_t size} (port, list, count). AnyPS5 (boykopovar, libSceAudioOut AudioOut2PadMix.hpp /
 * AudioOut2Port.cpp): port type 3 the controller speaker, 6 the controller vibration (haptics), attribute 0 a value
 * of 8 bytes holding the grain's PCM buffer pointer. So 0x60002 is the haptics port, type in the handle's high half.
 * c113c sampled the buffers of the bed ports (bit 31 clear: types 0 / 3 / 6), console 2026-12-05 20:49, a few minutes
 * of driving and crashing: the haptics port's samples are floats (no "bad" values), silent in the menus and the
 * loading, then peaks up to 1.0 and RMS 0.1-0.8 the whole time on the road; the speaker port stays silent.
 * THE WHEEL'S RUMBLE (c113e): the haptics port's loudest sample of each grain (its buffer's first 128 floats) is kept
 * (g_hap_peak_milli, the largest since the last send) and sent to the launcher over UDP on 127.0.0.1:VIB_HAP_PORT
 * by the flight stick's reader thread (hotas.inc, every HOTAS_READ_US while a steering wheel reads): {"VHAP", seq,
 * peak x1000, grains}. The launcher turns it into the G29's vibration (native/auto/wheel_usb.inc). The
 * PortSetAttributes hook is always in; the rumble / trigger hooks and the probe's figures only with the log switch.
 * ---- */
#include <sys/socket.h>
#include <netinet/in.h>
#define VIB_GOT (GAME_BASE + 0xa3ea7a8ull)  /* scePadSetVibration */
#define TRIG_GOT (GAME_BASE + 0xa3ea7a0ull) /* scePadSetTriggerEffect */
#define VIB_LOG_FLAG VIVR_DIR "ps5-fg-vib-log"
#define VIB_LOG VIVR_DIR "ps5-vib.txt"
#define VIB_RING 1024
#define AO2_GOT_SETATTR (GAME_BASE + 0xa3ea540ull) /* sceAudioOut2PortSetAttributes */
#define AO_SLOTS 4
#define VIB_HAP_PORT 47291 /* the launcher's (native/auto/wheel_usb.inc WUSB_HAP_PORT) */
typedef int32_t (*vib_fn)(int32_t handle, const void *param);
typedef int32_t (*ao2_setattr_fn)(uint32_t port, const void *attrs, uint32_t num);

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

/* the audio probe: per bed port, this half second's buffers */
struct ao2_attr
{
    uint32_t id;
    int32_t reserved;
    const void *value;
    size_t size;
};
struct ao_port
{
    uint32_t handle; /* 0xffffffff = free (0 is a real port) */
    uint32_t sets, bufs, float_bad;
    float peak, sumsq;
    uint32_t nsq, peak16;
    uint32_t ids_seen; /* attribute ids < 32 as a mask */
    uint8_t sniff[32];
    volatile uint8_t sniff_state; /* 0 none, 1 ready for the worker, 2 logged */
};
static ao_port g_ao[AO_SLOTS] = {{0xffffffffu}, {0xffffffffu}, {0xffffffffu}, {0xffffffffu}};
static uint64_t g_ao2_setattr_orig = 0;
static volatile bool g_ao_probe = false; /* the log switch (vib_poll): the bed ports' figures */
static uint32_t g_hap_peak_milli = 0;    /* the haptics port's loudest sample since the last send, x1000 */
static uint32_t g_hap_grains = 0;        /* its buffers since the last send */
/* a haptics buffer's loudest sample (its first 128 floats; 0 when they are not samples) */
static float hap_peak(const float *pf)
{
    float m = 0.0f;
    for (int i = 0; i < 128; i++)
    {
        const float v = pf[i];
        if (!(v > -64.0f && v < 64.0f))
            return 0.0f;
        const float a = v < 0.0f ? -v : v;
        if (a > m)
            m = a;
    }
    return m;
}
/* the game's audio thread only (one writer); the worker reads and resets without a lock: rough figures are enough */
static void ao_sample(ao_port &s, const void *buf)
{
    const float *pf = (const float *)buf;
    const int16_t *p16 = (const int16_t *)buf;
    float peak = s.peak, sumsq = s.sumsq;
    bool bad = false;
    for (int i = 0; i < 128; i++)
    {
        const float v = pf[i];
        if (!(v > -64.0f && v < 64.0f)) /* NaN too */
        {
            bad = true;
            break;
        }
        const float a = v < 0.0f ? -v : v;
        if (a > peak)
            peak = a;
        sumsq += v * v;
    }
    if (bad)
        s.float_bad++;
    else
        s.peak = peak, s.sumsq = sumsq, s.nsq += 128;
    uint32_t m16 = s.peak16;
    for (int i = 0; i < 256; i++)
    {
        const uint32_t a = (uint32_t)(p16[i] < 0 ? -(int)p16[i] : p16[i]);
        if (a > m16)
            m16 = a;
    }
    s.peak16 = m16;
    s.bufs++;
    if (s.sniff_state == 0)
    {
        const uint64_t *q = (const uint64_t *)buf;
        if (q[0] | q[1] | q[2] | q[3])
        {
            memcpy(s.sniff, buf, sizeof(s.sniff));
            __atomic_store_n(&s.sniff_state, 1, __ATOMIC_RELEASE);
        }
    }
}
static int32_t ao2_setattr_hook(uint32_t port, const void *attrs, uint32_t num)
{
    if (!(port & 0x80000000u) && attrs && num && num <= 16)
    {
        const ao2_attr *a = (const ao2_attr *)attrs;
        const void *buf = nullptr;
        uint32_t ids = 0;
        for (uint32_t k = 0; k < num; k++)
        {
            if (a[k].id < 32)
                ids |= 1u << a[k].id;
            if (a[k].id == 0 && a[k].size == 8 && a[k].value)
                buf = *(const void *const *)a[k].value;
        }
        if (buf && (port >> 16) == 6)
        {
            const uint32_t m = (uint32_t)(hap_peak((const float *)buf) * 1000.0f);
            uint32_t cur = __atomic_load_n(&g_hap_peak_milli, __ATOMIC_RELAXED);
            while (m > cur &&
                   !__atomic_compare_exchange_n(&g_hap_peak_milli, &cur, m, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
            {
            }
            __atomic_fetch_add(&g_hap_grains, 1u, __ATOMIC_RELAXED);
        }
        if (g_ao_probe)
        {
            ao_port *s = nullptr;
            for (int i = 0; i < AO_SLOTS && !s; i++)
                if (g_ao[i].handle == port)
                    s = &g_ao[i];
            for (int i = 0; i < AO_SLOTS && !s; i++)
                if (g_ao[i].handle == 0xffffffffu)
                    g_ao[i].handle = port, s = &g_ao[i];
            if (s)
            {
                s->sets++;
                s->ids_seen |= ids;
                if (buf)
                    ao_sample(*s, buf);
            }
        }
    }
    return ((ao2_setattr_fn)(uintptr_t)g_ao2_setattr_orig)(port, attrs, num);
}
/* the flight stick's reader thread (hotas.inc), while a steering wheel reads: the haptics since the last call to the
 * launcher (its wheel thread drives the G29's motor from it); a lost packet only costs one 4 ms step */
static void vib_hap_send(void)
{
    static int s_fd = -2;
    static uint32_t s_seq = 0;
    if (s_fd == -2)
    {
        s_fd = socket(AF_INET, SOCK_DGRAM, 0);
        flog(VIVR_DIR "ps5-worker.txt", "wheel rumble: haptics to the launcher on UDP 127.0.0.1:%d (socket %d)\n",
             VIB_HAP_PORT, s_fd);
    }
    if (s_fd < 0)
        return;
    /* seated in a vehicle that is not an aircraft (as wheel.inc wheel_apply): bit 31 of the last word, and the haptics
     * only then - on foot the DualSense's (gunfire, footsteps, melee) must not shake the wheel, and the launcher lets
     * the wheel go limp (no spring) */
    const uint64_t veh = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + HOTAS_VA_VEHICLE);
    const bool car = veh && hotas_kind(veh) == 0;
    const uint32_t peak = __atomic_exchange_n(&g_hap_peak_milli, 0u, __ATOMIC_RELAXED);
    const uint32_t grains = __atomic_exchange_n(&g_hap_grains, 0u, __ATOMIC_RELAXED) & 0x7fffffffu;
    const uint32_t p[4] = {0x50414856u /* "VHAP" */, ++s_seq, car ? peak : 0u, grains | (car ? 0x80000000u : 0u)};
    struct sockaddr_in to;
    memset(&to, 0, sizeof(to));
    to.sin_len = sizeof(to);
    to.sin_family = AF_INET;
    to.sin_port = htons(VIB_HAP_PORT);
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    (void)sendto(s_fd, p, sizeof(p), MSG_DONTWAIT, (const struct sockaddr *)&to, sizeof(to));
}
/* the GOT slots to the hooks (menu.inc's install, after the pad hook: the same .got page): PortSetAttributes always,
 * the rumble and the trigger effects only with the log switch; a slot that does not hold a library address is left
 * alone */
static void vib_install(void)
{
    const bool logging = sw_on(VIB_LOG_FLAG);
    const uint64_t v = *(volatile uint64_t *)(uintptr_t)VIB_GOT, t = *(volatile uint64_t *)(uintptr_t)TRIG_GOT;
    const uint64_t page = VIB_GOT & ~0x3fffull; /* TRIG_GOT and AO2_GOT_SETATTR share it */
    const uint64_t cur = *(volatile uint64_t *)(uintptr_t)AO2_GOT_SETATTR;
    const bool v_ok = logging && v && !(v >= GAME_BASE && v < GAME_BASE + 0xe7c8000ull);
    const bool t_ok = logging && t && !(t >= GAME_BASE && t < GAME_BASE + 0xe7c8000ull);
    const bool a_ok =
        (AO2_GOT_SETATTR & ~0x3fffull) == page && cur && !(cur >= GAME_BASE && cur < GAME_BASE + 0xe7c8000ull);
    if (!v_ok && !t_ok && !a_ok)
    {
        g_vib_hook_rc = 1;
        flog(VIVR_DIR "ps5-worker.txt", "vibration: no hooks (no library addresses in the slots)\n");
        return;
    }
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
    if (a_ok)
    {
        g_ao2_setattr_orig = cur;
        *(volatile uint64_t *)(uintptr_t)AO2_GOT_SETATTR = (uint64_t)(uintptr_t)&ao2_setattr_hook;
    }
    mprotect((void *)(uintptr_t)page, 0x4000, 0x1);
    g_vib_hook_rc = (v_ok ? 0 : 4) | (t_ok ? 0 : 8);
    flog(VIVR_DIR "ps5-worker.txt",
         "vibration: scePadSetVibration %s, scePadSetTriggerEffect %s, sceAudioOut2PortSetAttributes %s\n",
         v_ok ? "hooked" : logging ? "NOT hooked" : "not hooked (no log switch)",
         t_ok ? "hooked" : logging ? "NOT hooked" : "not hooked (no log switch)", a_ok ? "hooked" : "NOT hooked");
}
/* the worker, twice a second: the ring's new events and the call counts, while the switch is there */
static void vib_poll(void)
{
    const uint32_t head = __atomic_load_n(&g_vib_head, __ATOMIC_ACQUIRE);
    g_ao_probe = sw_on(VIB_LOG_FLAG);
    if (!g_ao_probe)
    {
        g_vib_tail = head;
        for (int i = 0; i < AO_SLOTS; i++)
            g_ao[i].sets = g_ao[i].bufs = g_ao[i].float_bad = g_ao[i].nsq = g_ao[i].peak16 = 0, g_ao[i].peak = 0.0f,
            g_ao[i].sumsq = 0.0f;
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
        for (int i = 0; i < AO_SLOTS; i++)
        {
            ao_port &s = g_ao[i];
            if (s.handle == 0xffffffffu)
                continue;
            if (__atomic_load_n(&s.sniff_state, __ATOMIC_ACQUIRE) == 1)
            {
                char hex[72];
                for (int k = 0; k < 32; k++)
                    snprintf(hex + 2 * k, 3, "%02x", s.sniff[k]);
                flog(VIB_LOG, "%9.3f audio port %#x (type %u): first non-zero bytes %s, attribute ids %#x\n", now_s,
                     s.handle, s.handle >> 16, hex, s.ids_seen);
                s.sniff_state = 2;
            }
            const uint32_t sets = s.sets, bufs = s.bufs, bad = s.float_bad, nsq = s.nsq, p16 = s.peak16;
            const float peak = s.peak, rms = nsq ? sqrtf(s.sumsq / (float)nsq) : 0.0f;
            s.sets = s.bufs = s.float_bad = s.nsq = s.peak16 = 0, s.peak = 0.0f, s.sumsq = 0.0f;
            if (sets)
                flog(VIB_LOG, "%9.3f audio port %#x (type %u): %u sets, %u buffers | float peak %.4f rms %.4f (%u bad) | s16 peak %u\n",
                     now_s, s.handle, s.handle >> 16, sets, bufs, peak, rms, bad, p16);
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
