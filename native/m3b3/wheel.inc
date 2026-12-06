/* ---- DRIVING WHEEL (owner 2026-12-06: "add driving wheel support as an option like we did with the HOTAS for
 * flight"; a Logitech G29, PlayStation). Untested on the console: written from the documented structures, to probe
 * and drive with the first wheel connected.
 * A wheel answers on libScePad's special port as the flight stick does (type 2), as device class 6 (steering wheel).
 * hotas.inc's reader thread opens that port and hands each read here (wheel_take). scePadDeviceClassParseData's
 * steering-wheel data (shadPS4 pad.h OrbisPadDeviceClassData): +0x08 the angle (float, degrees [unverified: sign,
 * range]), +0x0c the raw position (u16), +0x0e accelerator, +0x10 brake, +0x12 clutch, +0x14 handbrake (u16 each),
 * +0x16 the gear; its buttons and D-pad in the pad data's buttons word. Its extended information
 * (scePadDeviceClassGetExtendedInformation, 0x14 bytes, shadPS4 OrbisPadDeviceClassExtendedInformation): +0x08
 * capability, +0x0a the wheel's full rotation in degrees (u16).
 * The game's pad read (menu.inc menu_pad_hook) folds it into the DualSense's data while the player sits in a vehicle
 * that is not an aircraft (wheel_apply; aircraft are the flight stick's): the angle as the left stick's X, the
 * accelerator as R2, the brake as L2, its buttons passed on. The DualSense keeps working.
 * Force feedback: GTA sends none, and a G29 left alone turns freely after its startup sweep (Linux hid-lg4ff: no
 * autocentre until one is set). libScePad has no wheel force-feedback call (13.60's exports); the test switch sends
 * Logitech's own autocentre command (hid-lg4ff lg4ff_set_autocenter_default) through scePadOutputReport (OpenOrbis
 * Pad.h: handle, type, report, length), each of four type / length guesses in turn, 2 s apart, each logged.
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
/* the autocentre test (reader thread): Logitech's "set autocentre" then "activate", 7 bytes each (hid-lg4ff), sent
 * with each of four type / length guesses in turn, 2 s apart; a strength of 0 after one was sent: autocentre off */
static void wheel_ffb_tick(int32_t h, bool fresh)
{
    static uint32_t s_pct = 0, s_try = 0;
    static uint64_t s_next = 0;
    if (fresh)
        s_pct = 0, s_try = 0, s_next = 0; /* a new connection: the test from the start */
    const uint32_t pct = g_wheel_ffb_pct;
    struct guess
    {
        int32_t type, len;
    };
    static const guess G[4] = {{0, 7}, {0, 16}, {1, 7}, {1, 16}};
    alignas(16) uint8_t r[16];
    if (pct != s_pct)
    {
        if (!pct && s_pct)
        { /* off: autocentre off (0xf5) with the last guess tried */
            memset(r, 0, sizeof(r));
            r[0] = 0xf5;
            const guess g = G[s_try ? s_try - 1u : 0u];
            const int32_t rc = scePadOutputReport(h, g.type, r, g.len);
            flog(WHEEL_LOG, "ffb test: off - OutputReport(type %d, %d bytes) f5 -> %#x\n", g.type, g.len, (unsigned)rc);
        }
        s_pct = pct, s_try = 0, s_next = 0;
    }
    if (!pct || s_try >= 4u || tsc() < s_next)
        return;
    const uint32_t mag = 65535u * pct / 100u;
    uint32_t a = mag <= 0xaaaau ? 0x0cu * mag : 0x0cu * 0xaaaau + 0x06u * (mag - 0xaaaau);
    const uint32_t b = mag <= 0xaaaau ? 0x80u * mag : 0x80u * 0xaaaau + 0xffu * (mag - 0xaaaau);
    a >>= 1; /* not a MOMO wheel */
    const guess g = G[s_try];
    memset(r, 0, sizeof(r));
    r[0] = 0xfe, r[1] = 0x0d, r[2] = (uint8_t)(a / 0xaaaau), r[3] = r[2], r[4] = (uint8_t)(b / 0xaaaau);
    const int32_t rc1 = scePadOutputReport(h, g.type, r, g.len);
    memset(r, 0, sizeof(r));
    r[0] = 0x14;
    const int32_t rc2 = scePadOutputReport(h, g.type, r, g.len);
    flog(WHEEL_LOG, "ffb test %u of 4: autocentre %u %% - OutputReport(type %d, %d bytes) fe 0d %02x %02x %02x -> %#x, "
         "14 -> %#x\n", s_try + 1u, pct, g.type, g.len, (unsigned)(a / 0xaaaau), (unsigned)(a / 0xaaaau),
         (unsigned)(b / 0xaaaau), (unsigned)rc1, (unsigned)rc2);
    s_try++;
    s_next = tsc() + NS_TO_TSC(2000000000ull);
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
