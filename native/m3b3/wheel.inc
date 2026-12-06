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
 * Force feedback: GTA sends none, so a G29 keeps the stiff centring spring it powers up with. The launcher sets the
 * spring itself over USB (native/auto/wheel_usb.inc, /data/vivr/ps5-fg-wheel-spring). GTA's process cannot: libScePad
 * refuses it output reports for the wheel's handle (scePadOutputReport -> 0x80920101; TODO.md, driving wheel step 3).
 * /data/vivr/ps5-fg-wheel-off: no wheel. /data/vivr/ps5-fg-wheel: its data logged (changes only) to
 * /data/vivr/ps5-wheel.txt while the file is there. /data/vivr/ps5-fg-wheel-range: how far the wheel turns, lock to
 * lock, for full steering (degrees, 90 .. 1080, default 360) ---- */
#define WHEEL_OFF_FLAG VIVR_DIR "ps5-fg-wheel-off"
#define WHEEL_LOG_FLAG VIVR_DIR "ps5-fg-wheel"
#define WHEEL_LOG VIVR_DIR "ps5-wheel.txt"
#define WHEEL_RANGE_FLAG VIVR_DIR "ps5-fg-wheel-range"
#define WHEEL_CLASS 6
#define WHEEL_RANGE_DEFAULT 360.0f
extern "C" int32_t scePadDeviceClassGetExtendedInformation(int32_t handle, void *info);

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
static volatile uint32_t g_wheel_max_deg = 0; /* its full rotation (extended information), 0 = not known */

/* hotas.inc's reader thread runs while either is wanted */
static bool wheel_wanted(void)
{
    return !g_wheel_off;
}
/* the red dial (console 2026-12-05, c113g: the pad data's device-unique data, its last byte d[0x77] - 0x04 clockwise,
 * 0x02 anticlockwise, 0x01 pressed, + 0x10, - 0x08; each a short pulse, so a quick turn can fall between reads):
 * clockwise / anticlockwise step the rumble (/data/vivr/ps5-fg-wheel-rumble, the menu's Wheel rumble values) up /
 * down, a press switches it off and back to where it was. No switch = the launcher's default, 30 %. The launcher
 * shows the new level on the wheel's RPM lights (native/auto/wheel_usb.inc) */
#define WHEEL_RUMBLE_FLAG VIVR_DIR "ps5-fg-wheel-rumble"
static void wheel_dial(uint8_t b)
{
    static uint8_t s_prev = 0;
    static int s_back = -1; /* the step a press switched off */
    const uint8_t rise = (uint8_t)(b & ~s_prev);
    s_prev = b;
    if (!(rise & 0x07u))
        return;
    static const float V[7] = {0.0f, 10.0f, 20.0f, 30.0f, 50.0f, 75.0f, 100.0f};
    char t[SW_TEXT_MAX];
    const int n = sw_text(WHEEL_RUMBLE_FLAG, t, sizeof(t));
    const float cur = n > 0 ? strtof(t, nullptr) : 30.0f;
    int i = 0; /* the first step at or above the strength now */
    while (i < 6 && V[i] < cur - 0.5f)
        i++;
    int j = i;
    if (rise & 0x04u)
        j = V[i] > cur + 0.5f ? i : i < 6 ? i + 1 : 6; /* between two steps: up to the next one */
    else if (rise & 0x02u)
        j = i > 0 ? i - 1 : 0;
    else if (i > 0)
        s_back = i, j = 0;
    else
        j = s_back > 0 ? s_back : 3;
    if (j == 3)
        sw_set(WHEEL_RUMBLE_FLAG, false);
    else
    {
        char v[8];
        snprintf(v, sizeof(v), "%g", (double)V[j]);
        sw_set_text(WHEEL_RUMBLE_FLAG, v);
    }
    flog(WHEEL_LOG, "wheel: red dial %s -> rumble %g %%\n",
         rise & 0x04u ? "clockwise" : rise & 0x02u ? "anticlockwise" : "pressed", (double)V[j]);
}
/* each read of the special port (hotas.inc hotas_thread): d the pad data, c its device-class data, prc the parse's
 * result. Publishes a steering wheel's state; logs (WHEEL_LOG_FLAG) any special device that is not a flight stick.
 * true = a wheel (read at the fast rate) */
static bool wheel_take(int32_t h, const uint8_t *d, const uint8_t *c, int32_t prc)
{
    static bool s_was = false;
    static uint32_t s_lines = 0;
    static uint8_t s_last[0x10 + 0x20 + 0x40];
    const bool wheel = !g_wheel_off && d[0x4c] && prc == 0 && c[4] && c[0] == WHEEL_CLASS;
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
        wheel_dial(d[0x77]);
    }
    const uint32_t n = g_wheel_seq + 1u;
    g_wheel_s[n & 1u] = s;
    __atomic_store_n(&g_wheel_seq, n, __ATOMIC_RELEASE);
    /* the probe: on each change, the pad data's first 16 bytes, its extension-unit and device-unique data (+0x58 ..
     * +0x78, shadPS4 OrbisPadData; past the timestamp at +0x50) and the device-class data's first 0x40 bytes - the red
     * dial and + / - were not in the first 16 / 0x18 (c112f; owner 2026-12-05: "use the red dial to increase rumble") */
    if (d[0x4c] && !(prc == 0 && c[0] == 8) && s_lines < 6000u && sw_on(WHEEL_LOG_FLAG))
    {
        uint8_t now[0x10 + 0x20 + 0x40];
        memcpy(now, d, 0x10);
        memcpy(now + 0x10, d + 0x58, 0x20);
        memcpy(now + 0x30, c, 0x40);
        if (memcmp(now, s_last, sizeof(now)) != 0)
        {
            memcpy(s_last, now, sizeof(now));
            float ang;
            uint16_t w[6];
            memcpy(&ang, c + 0x08, 4);
            memcpy(w, c + 0x0c, 12);
            uint32_t bt;
            memcpy(&bt, d, 4);
            char dh[0x10 * 2 + 3], eh[0x20 * 2 + 3], ch[0x40 * 2 + 3];
            hotas_hex(dh, sizeof(dh), d, 0x10);
            hotas_hex(eh, sizeof(eh), d + 0x58, 0x20);
            hotas_hex(ch, sizeof(ch), c, 0x40);
            flog(WHEEL_LOG, "parse %#x class %d valid %u | buttons %08x angle %.1f raw %5u accel %5u brake %5u clutch %5u "
                 "hand %5u gear %u | pad %s | pad+58 %s | class data %s\n", (unsigned)prc, (int)c[0], c[4], bt,
                 (double)ang, w[0], w[1], w[2], w[3], w[4], c[0x16], dh, eh, ch);
            s_lines++;
        }
    }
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
