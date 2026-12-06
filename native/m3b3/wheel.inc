/* ---- DRIVING WHEEL (owner 2026-12-06: "add driving wheel support as an option like we did with the HOTAS for
 * flight"; a Logitech G29, PlayStation). Read on the console 2026-12-06 (G29 in PS4 mode, 046d:c260: class 6, the
 * float degrees, full rotation 900); driving with it not yet tried.
 * A wheel answers on libScePad's special port as the flight stick does (type 2), as device class 6 (steering wheel).
 * hotas.inc's reader thread opens that port and hands each read here (wheel_take). scePadDeviceClassParseData's
 * steering-wheel data (shadPS4 pad.h OrbisPadDeviceClassData): +0x08 the angle (float, degrees: -83.3 at raw 27757,
 * left negative [INFERENCE: the side; the owner turned left first]), +0x0c the raw position (u16), +0x0e accelerator,
 * +0x10 brake, +0x12 clutch, +0x14 handbrake (u16 each),
 * +0x16 the gear; its buttons and D-pad in the pad data's buttons word. Its extended information
 * (scePadDeviceClassGetExtendedInformation, 0x14 bytes, shadPS4 OrbisPadDeviceClassExtendedInformation): +0x08
 * capability, +0x0a the wheel's full rotation in degrees (u16).
 * The game's pad read (menu.inc menu_pad_hook) folds it into the DualSense's data while the player sits in a vehicle
 * that is not an aircraft (wheel_apply; aircraft are the flight stick's): the angle as the left stick's X, the
 * accelerator as R2, the brake as L2, its buttons passed on. The DualSense keeps working.
 * Force feedback: GTA sends none; a G29 keeps its own stiff centring spring from power-up (console 2026-12-06), as
 * nothing replaces it. libScePad has no wheel force-feedback call (13.60's exports); the test switch looks for a way
 * to send Logitech's own autocentre command (hid-lg4ff lg4ff_set_autocenter_default) through scePadOutputReport
 * (OpenOrbis Pad.h: handle, type, report, length) - wheel_ffb_tick.
 * /data/vivr/ps5-fg-wheel-off: no wheel. /data/vivr/ps5-fg-wheel: its data logged (changes only) to
 * /data/vivr/ps5-wheel.txt while the file is there. /data/vivr/ps5-fg-wheel-range: how far the wheel turns, lock to
 * lock, for full steering (degrees, 90 .. 1080, default 360). /data/vivr/ps5-fg-wheel-ffb-test: the autocentre test,
 * its text the strength in % (1 .. 100, empty = 25); removed: autocentre off ---- */
#define WHEEL_OFF_FLAG VIVR_DIR "ps5-fg-wheel-off"
#define WHEEL_LOG_FLAG VIVR_DIR "ps5-fg-wheel"
#define WHEEL_LOG VIVR_DIR "ps5-wheel.txt"
#define WHEEL_RANGE_FLAG VIVR_DIR "ps5-fg-wheel-range"
#define WHEEL_FFB_TEST_FLAG VIVR_DIR "ps5-fg-wheel-ffb-test"
#define WHEEL_CLASS 6
#define WHEEL_RANGE_DEFAULT 360.0f
extern "C" int32_t scePadDeviceClassGetExtendedInformation(int32_t handle, void *info);
extern "C" int32_t scePadOutputReport(int32_t handle, int32_t type, uint8_t *report, int32_t length);

struct wheel_snap
{
    uint32_t buttons;
    float angle; /* degrees */
    uint16_t raw, accel, brake, clutch, hand;
    uint8_t gear;
    uint64_t t; /* tsc of the read; 0 = none */
};
static wheel_snap g_wheel_s[2];
static volatile uint32_t g_wheel_seq = 0;
static volatile uint32_t g_wheel_gen = 0;  /* + 1 at each connection: the pedals calibrate again */
static volatile bool g_wheel_off = false;
static volatile bool g_wheel_present = false; /* a wheel connected, its data valid (the menu's WHEEL chip) */
static volatile float g_wheel_range = WHEEL_RANGE_DEFAULT;
static volatile uint32_t g_wheel_ffb_pct = 0; /* the autocentre test's strength, 0 = off */
static volatile uint32_t g_wheel_max_deg = 0; /* its full rotation (extended information), 0 = not known */

/* hotas.inc's reader thread runs while either is wanted */
static bool wheel_wanted(void)
{
    return !g_wheel_off;
}
/* the force feedback probe (reader thread; /data/vivr/ps5-fg-wheel-ffb-test, its text a strength in %): Logitech's
 * "set autocentre" (hid-lg4ff, 7 bytes) through scePadOutputReport. Type 0 / 1 at 7 / 16 bytes were all refused
 * with 0x80920104 (console 2026-12-06; [INFERENCE] shadPS4's INVALID_REPORT_ID, 0x80920103 its INVALID_REPORT_LENGTH),
 * so the probe looks for a form the console takes: A each type 0 .. 255 with the command; B type 0 with each report
 * ID 0 .. 255 in front of it; C each length 1 .. 64 for the first try refused only for its length. A refused call
 * sends nothing; the first one taken sends the command (a spring, never a constant force) and "activate" (0x14) the
 * same way, and the probe stops there. Each run of equal results is logged; removed after one was taken: autocentre
 * off (0xf5) that way */
static int32_t wheel_ffb_send(int32_t h, int32_t type, int32_t id, int32_t len, const uint8_t cmd[7])
{
    alignas(16) uint8_t r[72] = {};
    memcpy(r + (id >= 0 ? 1 : 0), cmd, 7);
    if (id >= 0)
        r[0] = (uint8_t)id;
    return scePadOutputReport(h, type, r, len);
}
static void wheel_ffb_tick(int32_t h, bool fresh)
{
    static const char *const PHASE[3] = {"type", "report id", "length"};
    static uint32_t s_pct = 0, s_phase = 0, s_k = 0, s_run = 0;
    static int32_t s_rc = 0, s_lt = 0, s_lid = -1, s_ok_t = 0, s_ok_id = -1, s_ok_len = 0;
    static bool s_len = false, s_ok = false; /* a try refused for its length (s_lt / s_lid); one taken (s_ok_*) */
    static uint64_t s_next = 0;
    if (fresh)
        s_pct = 0, s_ok = false; /* a new connection: the probe from the start */
    const uint32_t pct = g_wheel_ffb_pct;
    if (pct != s_pct)
    {
        if (!pct && s_pct && s_ok)
        {
            static const uint8_t OFF[7] = {0xf5};
            const int32_t rc = wheel_ffb_send(h, s_ok_t, s_ok_id, s_ok_len, OFF);
            flog(WHEEL_LOG, "ffb probe: off - f5 (type %d, report id %d, %d bytes) -> %#x\n", s_ok_t, s_ok_id, s_ok_len,
                 (unsigned)rc);
        }
        s_pct = pct, s_phase = 0, s_k = 0, s_run = 0, s_len = false, s_ok = false, s_next = 0;
    }
    if (!pct || s_phase > 2 || tsc() < s_next)
        return;
    const uint32_t mag = 65535u * pct / 100u;
    uint32_t a = mag <= 0xaaaau ? 0x0cu * mag : 0x0cu * 0xaaaau + 0x06u * (mag - 0xaaaau);
    const uint32_t b = mag <= 0xaaaau ? 0x80u * mag : 0x80u * 0xaaaau + 0xffu * (mag - 0xaaaau);
    a >>= 1; /* not a MOMO wheel */
    const uint8_t set[7] = {0xfe, 0x0d, (uint8_t)(a / 0xaaaau), (uint8_t)(a / 0xaaaau), (uint8_t)(b / 0xaaaau), 0, 0};
    static const uint8_t ACT[7] = {0x14};
    for (int i = 0; i < 8 && s_phase <= 2; i++)
    {
        const uint32_t n = s_phase == 2 ? 64u : 256u;
        const int32_t t = s_phase == 0 ? (int32_t)s_k : s_phase == 1 ? 0 : s_lt;
        const int32_t id = s_phase == 1 ? (int32_t)s_k : s_phase == 2 ? s_lid : -1;
        const int32_t len = s_phase == 2 ? (int32_t)s_k + 1 : 16;
        const int32_t rc = wheel_ffb_send(h, t, id, len, set);
        if (rc >= 0)
        {
            const int32_t rc2 = wheel_ffb_send(h, t, id, len, ACT);
            flog(WHEEL_LOG, "ffb probe: TAKEN - autocentre %u %% (type %d, report id %d, %d bytes) fe 0d %02x %02x %02x -> "
                 "%#x, 14 -> %#x\n", pct, t, id, len, set[2], set[3], set[4], (unsigned)rc, (unsigned)rc2);
            s_ok = true, s_ok_t = t, s_ok_id = id, s_ok_len = len, s_phase = 3;
            return;
        }
        if (rc == (int32_t)0x80920103 && !s_len && s_phase < 2)
            s_len = true, s_lt = t, s_lid = id;
        if (s_k == 0)
            s_rc = rc, s_run = 0;
        else if (rc != s_rc)
        {
            flog(WHEEL_LOG, "ffb probe: %s %u .. %u -> %#x\n", PHASE[s_phase], s_run, s_k - 1u, (unsigned)s_rc);
            s_rc = rc, s_run = s_k;
        }
        if (++s_k < n)
            continue;
        flog(WHEEL_LOG, "ffb probe: %s %u .. %u -> %#x\n", PHASE[s_phase], s_run, n - 1u, (unsigned)s_rc);
        s_k = 0, s_phase++;
        if (s_phase == 2 && !s_len)
            s_phase = 3;
        if (s_phase > 2)
            flog(WHEEL_LOG, "ffb probe: nothing taken%s\n", s_len ? "" : " (no try refused only for its length)");
    }
    s_next = tsc() + NS_TO_TSC(100000000ull);
}
/* each read of the special port (hotas.inc hotas_thread): d the pad data, c its device-class data, prc the parse's
 * result. Publishes a steering wheel's state; logs (WHEEL_LOG_FLAG) any special device that is not a flight stick.
 * true = a wheel (read at the fast rate) */
static bool wheel_take(int32_t h, const uint8_t *d, const uint8_t *c, int32_t prc)
{
    static bool s_was = false;
    static uint32_t s_lines = 0;
    static uint8_t s_last[0x28];
    const bool wheel = !g_wheel_off && d[0x4c] && prc == 0 && c[4] && c[0] == WHEEL_CLASS;
    const bool fresh = wheel && !s_was;
    if (wheel != s_was)
    {
        s_was = wheel;
        if (wheel)
        {
            alignas(16) uint8_t x[0x20];
            memset(x, 0, sizeof(x));
            const int32_t xr = scePadDeviceClassGetExtendedInformation(h, x);
            uint16_t mx;
            memcpy(&mx, x + 0x0a, 2);
            g_wheel_max_deg = xr == 0 && mx >= 90u && mx <= 3600u ? mx : 0u;
            char xs[0x14 * 2 + 1];
            hotas_hex(xs, sizeof(xs), x, 0x14);
            flog(WHEEL_LOG, "wheel: connected, its data valid (\"%s\"); extended information %#x: capability %#x, full "
                 "rotation %u degrees | %s\n", g_wheel_name, (unsigned)xr, x[8], mx, xs);
            __atomic_add_fetch(&g_wheel_gen, 1u, __ATOMIC_RELEASE);
        }
        else
            flog(WHEEL_LOG, "wheel: no data (not connected)\n");
    }
    g_wheel_present = wheel;
    wheel_snap s = {};
    if (wheel)
    {
        memcpy(&s.buttons, d, 4);
        memcpy(&s.angle, c + 0x08, 4);
        memcpy(&s.raw, c + 0x0c, 2);
        memcpy(&s.accel, c + 0x0e, 2);
        memcpy(&s.brake, c + 0x10, 2);
        memcpy(&s.clutch, c + 0x12, 2);
        memcpy(&s.hand, c + 0x14, 2);
        s.gear = c[0x16];
        s.t = tsc();
    }
    const uint32_t n = g_wheel_seq + 1u;
    g_wheel_s[n & 1u] = s;
    __atomic_store_n(&g_wheel_seq, n, __ATOMIC_RELEASE);
    /* the probe: the pad data's first 16 bytes and the device-class data, on each change */
    if (d[0x4c] && !(prc == 0 && c[0] == 8) && s_lines < 6000u && sw_on(WHEEL_LOG_FLAG))
    {
        uint8_t now[0x28];
        memcpy(now, d, 0x10);
        memcpy(now + 0x10, c, 0x18);
        if (memcmp(now, s_last, sizeof(now)) != 0)
        {
            memcpy(s_last, now, sizeof(now));
            float ang;
            uint16_t w[6];
            memcpy(&ang, c + 0x08, 4);
            memcpy(w, c + 0x0c, 12);
            uint32_t bt;
            memcpy(&bt, d, 4);
            char dh[0x10 * 2 + 1], ch[0x18 * 2 + 1];
            hotas_hex(dh, sizeof(dh), d, 0x10);
            hotas_hex(ch, sizeof(ch), c, 0x18);
            flog(WHEEL_LOG, "parse %#x class %d valid %u | buttons %08x angle %.1f raw %5u accel %5u brake %5u clutch %5u "
                 "hand %5u gear %u | pad %s | class data %s\n", (unsigned)prc, (int)c[0], c[4], bt, (double)ang, w[0],
                 w[1], w[2], w[3], w[4], c[0x16], dh, ch);
            s_lines++;
        }
    }
    if (wheel)
        wheel_ffb_tick(h, fresh);
    return wheel;
}
/* the worker (menu_poll, twice a second): the switches */
static void wheel_poll(void)
{
    g_wheel_off = sw_on(WHEEL_OFF_FLAG);
    char t[SW_TEXT_MAX];
    const int rn = sw_text(WHEEL_RANGE_FLAG, t, sizeof(t));
    const float r = rn > 0 ? strtof(t, nullptr) : WHEEL_RANGE_DEFAULT;
    g_wheel_range = r >= 90.0f && r <= 1080.0f ? r : WHEEL_RANGE_DEFAULT;
    const int fn = sw_text(WHEEL_FFB_TEST_FLAG, t, sizeof(t));
    const float f = fn > 0 ? strtof(t, nullptr) : 25.0f;
    g_wheel_ffb_pct = fn < 0 ? 0u : (uint32_t)(f >= 1.0f && f <= 100.0f ? f : 25.0f);
}
/* a pedal 0 .. 255 (the game's pad thread): its rest is the first value seen after a connection, its full travel
 * the farthest from it seen since - either way round - and nothing until it has been pressed past a quarter of its
 * range once */
static int wheel_pedal(int i, uint16_t v)
{
    static uint32_t s_gen = 0;
    static int32_t rest[2], full[2];
    const uint32_t gen = __atomic_load_n(&g_wheel_gen, __ATOMIC_ACQUIRE);
    if (gen != s_gen)
    {
        s_gen = gen;
        rest[0] = rest[1] = full[0] = full[1] = -1;
    }
    if (rest[i] < 0)
        rest[i] = full[i] = v;
    const int32_t off = v > rest[i] ? v - rest[i] : rest[i] - v;
    const int32_t span = full[i] > rest[i] ? full[i] - rest[i] : rest[i] - full[i];
    if (off > span)
        full[i] = v;
    if (span < 16384)
        return 0;
    const int32_t x = off * 255 / span;
    return x < 6 ? 0 : x > 255 ? 255 : x;
}
/* the game's pad read (menu_pad_hook, not masked): the wheel into the DualSense's data, seated in a vehicle that is
 * not an aircraft. Buttons are added (not L2 / R2: the pedals), the triggers take the larger, the stick's X only
 * while the wheel is turned */
static void wheel_apply(uint8_t *d, uint64_t now)
{
    if (g_wheel_off)
        return;
    const uint32_t n = __atomic_load_n(&g_wheel_seq, __ATOMIC_ACQUIRE);
    if (!n)
        return;
    const wheel_snap s = g_wheel_s[n & 1u];
    if (!s.t || TSC_NS(s.t, now) > 200000000ull)
        return; /* none, or stale */
    const uint64_t veh = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + HOTAS_VA_VEHICLE);
    if (!veh || hotas_kind(veh) != 0)
        return; /* on foot: nothing; an aircraft: the flight stick's */
    uint32_t b;
    memcpy(&b, d, 4);
    /* not L2 / R2 (the pedals' below) nor bit 31, "intercepted": set on every G29 report after its PS button was
     * pressed (console 2026-12-06); in the DualSense's data it would make the game drop the pad's input */
    b |= s.buttons & ~(0x300u | 0x80000000u);
    /* the angle: the float, or (none there) the raw position over the wheel's full rotation */
    float ang = s.angle;
    if (!(ang == ang) || fabsf(ang) > 1800.0f || (ang == 0.0f && (s.raw < 32000u || s.raw > 33536u)))
        ang = ((float)s.raw - 32768.0f) / 32768.0f * 0.5f * (float)(g_wheel_max_deg ? g_wheel_max_deg : 900u);
    const float u = fmaxf(-1.0f, fminf(1.0f, ang / (0.5f * g_wheel_range)));
    if (fabsf(ang) > 1.0f)
        d[4] = (uint8_t)lrintf(128.0f + u * 127.0f);
    const int r2 = wheel_pedal(0, s.accel), l2 = wheel_pedal(1, s.brake);
    if (r2 > d[9])
        d[9] = (uint8_t)r2;
    if (l2 > d[8])
        d[8] = (uint8_t)l2;
    if (d[9] > 16)
        b |= 0x200u;
    if (d[8] > 16)
        b |= 0x100u;
    memcpy(d, &b, 4);
}
