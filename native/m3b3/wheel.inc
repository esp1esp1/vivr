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
 * lock, for full steering (degrees, 90 .. 1080, default 360). /data/vivr/ps5-fg-wheel-deadzone: where the smallest
 * turn starts on the stick, % of its travel (0 .. 50, default 0; owner 2026-12-05: small turns did nothing - GTA's
 * own stick dead zone), the rest of the turn scaled into what is left ---- */
#define WHEEL_OFF_FLAG VIVR_DIR "ps5-fg-wheel-off"
#define WHEEL_LOG_FLAG VIVR_DIR "ps5-fg-wheel"
#define WHEEL_PAD_STICK 40 /* the DualSense's left stick this far from centre (of 128) keeps its X (wheel_apply) */
#define WHEEL_LOG VIVR_DIR "ps5-wheel.txt"
#define WHEEL_RANGE_FLAG VIVR_DIR "ps5-fg-wheel-range"
#define WHEEL_DEAD_FLAG VIVR_DIR "ps5-fg-wheel-deadzone"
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
static volatile float g_wheel_dead = 0.0f; /* 0 .. 0.5 of the stick's travel (wheel_poll) */
static volatile uint32_t g_wheel_max_deg = 0; /* its full rotation (extended information), 0 = not known */

/* hotas.inc's reader thread runs while either is wanted */
static bool wheel_wanted(void)
{
    return !g_wheel_off;
}
/* the red dial and + / - (console 2026-12-05, c113g: the pad data's device-unique data, its last byte d[0x77] - 0x04
 * clockwise, 0x02 anticlockwise, 0x01 pressed, + 0x10, - 0x08; each dial click a short pulse, so a quick turn can fall
 * between reads). The dial steps the rumble (/data/vivr/ps5-fg-wheel-rumble) up / down through the menu row's values
 * (no switch: the launcher's 30 %), which the launcher shows on the RPM lights (native/auto/wheel_usb.inc); + / - the
 * seated eye height (vr.inc vr_seat_step; owner 2026-12-05 - the spring is the menu's alone now). A press of the dial
 * is the horn (wheel_keys) */
#define WHEEL_RUMBLE_FLAG VIVR_DIR "ps5-fg-wheel-rumble"
#define WHEEL_SPRING_FLAG VIVR_DIR "ps5-fg-wheel-spring"
/* the dial's press last seen (tsc; the hotas reader thread writes it, the game's pad read uses it) */
static volatile uint64_t g_wheel_horn_t = 0;
static void win_toggle(void); /* below, with the radio */
static void eng_toggle(void);
static void ad_toggle(void);
/* the windows on L3 (win_toggle), only with WHEEL_WINDOWS_FLAG - the menu's Windows (unstable) (Peripherals, marked
 * unstable; default OFF): the game crashed twice after a windows-down (owner 2026-12-06, c114b and c114h, SIGBUS, the
 * cause not found). Auto Drive on the L2 button (ad_toggle), only with WHEEL_AUTODRIVE_FLAG, no menu row: its drive
 * task left the car standing (0.0 m in 3 s, c114m) and the player unable to get out until the game was closed */
#define WHEEL_WINDOWS_FLAG VIVR_DIR "ps5-fg-wheel-windows"
#define WHEEL_AUTODRIVE_FLAG VIVR_DIR "ps5-fg-wheel-autodrive"
static volatile bool g_win_on = false, g_ad_on = false; /* wheel_poll */
/* the vehicle Auto Drive drives (ad_tick), 0 none: wheel_apply keeps the wheel's steering and pedals from the game
 * while it is the player's, until the driver takes over (AD_TAKE of the turn, or a pedal) or the waypoint is gone -
 * the wheel always sends a little steering, and GTA's drive task gives way to the player's input */
static volatile uint64_t g_ad_veh = 0;
#define AD_TAKE 0.15f                  /* of the steering's half range: the driver takes over */
/* the map waypoint (live reads 2026-12-06, ps5debug: set on the map, cleared, set elsewhere): a table of three
 * 0x30-byte records in .bss (reset by 0x3E5468B); a record's +0xC / +0x10 the waypoint's X / Y (no height), +0x18 its
 * state, 0 = set, 3 = none. The map's waypoint was in the first both times; the first set one is taken. Not
 * 0xAE76CA8 (agent's static find: GTA's script waypoint store, never written by the map) */
#define AD_WP_TABLE_VA 0xaf92958ull
#define AD_WP_RECORDS 3u
static bool ad_waypoint(float *x, float *y)
{
    for (uint32_t k = 0; k < AD_WP_RECORDS; k++)
    {
        const uintptr_t r = (uintptr_t)(GAME_BASE + AD_WP_TABLE_VA + k * 0x30u);
        const float wx = *(volatile float *)(r + 0xc), wy = *(volatile float *)(r + 0x10);
        if (*(volatile uint32_t *)(r + 0x18) == 0u && (wx != 0.0f || wy != 0.0f))
        {
            *x = wx, *y = wy;
            return true;
        }
    }
    return false;
}
static void ad_note(unsigned code);
/* the vehicle whose engine the R2 button turned off (eng_tick), 0 none: wheel_apply keeps the accelerator from the
 * game while it is the player's - GTA started the engine again on the accelerator despite disableAutoStart (owner
 * 2026-12-06, c114f; its flag, component 18 +0x10 bit 7, was set as by its own native). Only with g_eng_push: the
 * menu's Force push to start (Peripherals; ON = WHEEL_PUSH_OFF_FLAG absent; OFF: an R2 off is GTA's, the gas starts
 * it again) */
#define WHEEL_PUSH_OFF_FLAG VIVR_DIR "ps5-fg-wheel-push-start-off"
static volatile bool g_eng_push = true; /* wheel_poll */
/* the roof probe's switch (roof_tick), read by wheel_poll */
#define ROOF_PROBE_FLAG VIVR_DIR "ps5-fg-roof-probe"
static volatile bool g_roof_on = false;
static volatile uint64_t g_eng_off_veh = 0;
struct wheel_steps
{
    const char *path, *name;
    float v[7];
    int dflt; /* the step with no switch */
};
static const wheel_steps WHEEL_RUMBLE = {WHEEL_RUMBLE_FLAG, "rumble", {0, 10, 20, 30, 50, 75, 100}, 3};
#if G6_VR
static void vr_seat_step(int dir); /* vr.inc */
#endif
/* a strength one step up (dir 1) or down (-1) */
static void wheel_step(const wheel_steps &w, int dir, const char *why)
{
    char t[SW_TEXT_MAX];
    const int n = sw_text(w.path, t, sizeof(t));
    const float cur = n > 0 ? strtof(t, nullptr) : w.v[w.dflt];
    int i = 0; /* the first step at or above the strength now */
    while (i < 6 && w.v[i] < cur - 0.5f)
        i++;
    const int j = dir > 0 ? (w.v[i] > cur + 0.5f ? i : i < 6 ? i + 1 : 6) /* between two steps: up to the next one */
                          : (i > 0 ? i - 1 : 0);
    if (j == w.dflt)
        sw_set(w.path, false);
    else
    {
        char v[8];
        snprintf(v, sizeof(v), "%g", (double)w.v[j]);
        sw_set_text(w.path, v);
    }
    flog(WHEEL_LOG, "wheel: %s -> %s %g %%\n", why, w.name, (double)w.v[j]);
}
static void wheel_dial(uint8_t b)
{
    static uint8_t s_prev = 0;
    const uint8_t rise = (uint8_t)(b & ~s_prev);
    s_prev = b;
    if (b & 0x01u)
        g_wheel_horn_t = tsc();
    if (rise & 0x04u)
        wheel_step(WHEEL_RUMBLE, 1, "red dial clockwise");
    else if (rise & 0x02u)
        wheel_step(WHEEL_RUMBLE, -1, "red dial anticlockwise");
#if G6_VR
    if (rise & 0x10u)
        vr_seat_step(1);
    else if (rise & 0x08u)
        vr_seat_step(-1);
#endif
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
#if G6_VR
        /* D-pad up (0x10) recentres the view, on foot too (owner 2026-12-05): the flight stick's L3 request
         * (hotas.inc g_hotas_recenter_w, vr.inc); in a car the game does not see it (wheel_keys WHEEL_HELD_BACK) */
        static bool s_up = false;
        const bool up = (s.buttons & 0x10u) != 0;
        if (up && !s_up)
            __atomic_add_fetch(&g_hotas_recenter_w, 1u, __ATOMIC_RELEASE);
        s_up = up;
#endif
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
    const int dn = sw_text(WHEEL_DEAD_FLAG, t, sizeof(t));
    const float dz = dn > 0 ? strtof(t, nullptr) : 0.0f;
    g_wheel_dead = dz > 0.0f && dz <= 50.0f ? dz / 100.0f : 0.0f;
    g_eng_push = !sw_on(WHEEL_PUSH_OFF_FLAG);
    g_roof_on = sw_on(ROOF_PROBE_FLAG);
    g_win_on = sw_on(WHEEL_WINDOWS_FLAG);
    g_ad_on = sw_on(WHEEL_AUTODRIVE_FLAG);
    if (!g_eng_push)
        g_eng_off_veh = 0;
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
/* the wheel's own buttons for car controls with no button of their own on a G29 (owner 2026-12-05): the dial's press
 * = the horn (L3 0x2 while pressed, at least WHEEL_HORN_NS: the press is a short pulse), R3 (0x4) = the headlights (a
 * Circle 0x2000 tap, GTA VI's lights button in a car; R3 itself, look behind, is held back), the paddles (L1 0x400 /
 * R1 0x800 - in a car they would draw the sidearm and shoot) the radio station (radio_step: left previous, right
 * next; playing the radio strip's L1 / R1 instead opened it but never changed the station, console 2026-12-05), L3
 * (0x2; its horn is the dial's press) the windows (win_toggle), the R2 button (0x200; never passed on: R2 is the
 * accelerator's) the engine (eng_toggle), only with the accelerator at rest (accel 0), and the L2 button (0x100; the
 * brake's) Auto Drive (ad_toggle), only with the brake at rest: the pedals might set the same bits [not seen; the
 * report's L2 / R2 bits are kept from the game for the pedals]. The game's pad thread only */
#define WHEEL_HORN_NS 350000000ull
#define WHEEL_TAP_NS 120000000ull
#define WHEEL_HELD_BACK (0xc00u | 0x4u | 0x10u | 0x2u) /* the paddles, R3, D-pad up (the view's recentre), L3 */
static void radio_step(int dir); /* below, with the radio probe */
static uint32_t wheel_keys(uint32_t wb, uint64_t now, int accel, int brake)
{
    static uint32_t s_prev = 0;
    static uint64_t s_lights = 0; /* the Circle tap's start, 0 = none */
    const uint32_t rise = wb & ~s_prev;
    s_prev = wb;
    uint32_t out = 0;
    const uint64_t horn = g_wheel_horn_t;
    if (horn && TSC_NS(horn, now) < WHEEL_HORN_NS)
        out |= 0x2u;
    if (rise & 0x4u)
        s_lights = now;
    if (s_lights && TSC_NS(s_lights, now) < WHEEL_TAP_NS)
        out |= 0x2000u;
    else
        s_lights = 0;
    if (rise & 0x800u)
        radio_step(1);
    else if (rise & 0x400u)
        radio_step(-1);
    if ((rise & 0x2u) && g_win_on)
        win_toggle();
    if ((rise & 0x200u) && accel == 0)
        eng_toggle();
    if ((rise & 0x100u) && brake == 0 && g_ad_on)
        ad_toggle();
    return out;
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
    /* not L2 / R2 (the pedals' below), the held-back buttons (wheel_keys) nor bit 31, "intercepted": set on every G29
     * report after its PS button was pressed (console 2026-12-06); in the DualSense's data it would make the game drop
     * the pad's input */
    b |= s.buttons & ~(0x300u | WHEEL_HELD_BACK | 0x80000000u);
    /* the angle: the float, or (none there) the raw position over the wheel's full rotation */
    float ang = s.angle;
    if (!(ang == ang) || fabsf(ang) > 1800.0f || (ang == 0.0f && (s.raw < 32000u || s.raw > 33536u)))
        ang = ((float)s.raw - 32768.0f) / 32768.0f * 0.5f * (float)(g_wheel_max_deg ? g_wheel_max_deg : 900u);
    float u = fmaxf(-1.0f, fminf(1.0f, ang / (0.5f * g_wheel_range)));
    const float dead = g_wheel_dead; /* the smallest turn starts there, the rest scaled into what is left */
    if (dead > 0.0f)
        u = copysignf(dead + (1.0f - dead) * fabsf(u), u);
    /* the DualSense's left stick pushed (beyond WHEEL_PAD_STICK of 128, any direction): its own X stays - the
     * hotwiring minigame turns it while seated, and a wheel at rest is a few degrees off centre (owner 2026-12-05) */
    const int px = (int)d[4] - 128, py = (int)d[5] - 128;
    const int r2 = wheel_pedal(0, s.accel), l2 = wheel_pedal(1, s.brake);
    /* Auto Drive: from the L2 press (ad_toggle) the game gets no driver input - stick centred, no triggers, the
     * wheel's or the DualSense's: GTA drops its drive task on driver input (the Leonida Menu's "Hands off R2 / L2 and
     * the stick, try again"). Until the driver takes over with the wheel or the waypoint is gone (arrived, removed) */
    bool drive = true;
    const uint64_t ad = g_ad_veh;
    if (ad && ad != veh)
        g_ad_veh = 0;
    else if (ad)
    {
        if (fabsf(ang) > AD_TAKE * 0.5f * g_wheel_range || r2 > 16 || l2 > 16)
            g_ad_veh = 0, ad_note(4);
        else if (float wx, wy; !ad_waypoint(&wx, &wy))
            g_ad_veh = 0, ad_note(5);
        else
            drive = false;
    }
    if (drive && fabsf(ang) > 1.0f && px * px + py * py <= WHEEL_PAD_STICK * WHEEL_PAD_STICK)
        d[4] = (uint8_t)lrintf(128.0f + u * 127.0f);
    if (drive && r2 > d[9])
        d[9] = (uint8_t)r2;
    if (drive && l2 > d[8])
        d[8] = (uint8_t)l2;
    if (!drive)
    {
        d[4] = d[5] = 128;
        d[8] = d[9] = 0;
        b &= ~0x300u;
    }
    if (g_eng_off_veh == veh)
    { /* the engine off by R2: no accelerator, the wheel's nor the DualSense's (it would start the engine) */
        d[9] = 0;
        b &= ~0x200u;
    }
    else if (d[9] > 16)
        b |= 0x200u;
    b |= wheel_keys(s.buttons, now, r2, l2);
    if (d[8] > 16)
        b |= 0x100u;
    memcpy(d, &b, 4);
}
/* the radio (owner 2026-12-05: change the station without the radio strip). Addresses: VI-Patch (vipatch.c,
 * radio/custom/radiocustom.c) and our own reading of 01.002.001 (DirectCarControls, 2026-12-05). The radio object
 * [eboot+0xDCEC6C0]: +0x40 the station list (its first +0x964 entries the wheel's), +0x840 the list's length, +0xF68
 * the station playing, +0xF98 the player's vehicle, byte +0x1008 the radio on. The car's radio emitter is what the
 * game's getter 0x45149A0 returns (radio_emitter): the hash map at +0xFA8 / +0xFB0 keyed [[[eboot+0xDCDBCB0]+0x20]+0x60]
 * if that emitter's radio is on (byte +0x3D7), else the vehicle's own - its handle (+0x9C) through the entity pool
 * (0x28BD60), the entity's audio object (+0x28; +0x1B0 its extension list, sorted {u32 key, u16 index}), extension
 * 0x6E24E5B7 in the pool at [eboot+0xAD94E20], + 0x70. (On foot the map's emitter is the headphones', its radio off:
 * console 2026-12-05.) Emitter: +0x1C0 the station playing, +0x1D0 the station asked for - the audio update notices a
 * change (0xE423xx) and retunes (0xE43BC5: +0x1C0 = +0x1D0) -, +0x1E0 its sequence, +0x200 on / off request, +0x38C
 * the retune state, byte +0x3D7 the radio on. Every address is checked mapped and readable (writable for the one
 * write) first (sceKernelQueryMemoryProtection, dcbprobe.inc) */
#define RADIO_OBJ_VA 0xdcec6c0ull
#define RADIO_PED_VA 0xdcdbcb0ull
#define RADIO_HANDLE_STRIDE_VA 0xdcdbc74ull /* 0x28BD60: an entity handle's slot */
#define RADIO_HANDLE_TAB_VA 0xdcdbc80ull
#define RADIO_HANDLE_POOL_VA 0xdcdbc90ull
#define RADIO_EXT_DEFAULT_VA 0x15b1f90ull /* the audio object's default extension-list getter (vtable +0x170) */
#define RADIO_EXT_POOL_VA 0xad94e20ull
#define RADIO_EXT_KEY 0x6e24e5b7u
static bool rp_ok(uint64_t p, size_t n, uint32_t need)
{
    if (!sceKernelQueryMemoryProtection || p < 0x10000ull || p >= 0x0000800000000000ull || !n || n > 0x1000)
        return false;
    void *s = nullptr, *e = nullptr;
    uint32_t prot = 0;
    return sceKernelQueryMemoryProtection((void *)(uintptr_t)p, &s, &e, &prot) == 0 && (prot & need) == need &&
           p >= (uint64_t)(uintptr_t)s && p + n <= (uint64_t)(uintptr_t)e;
}
static bool rp_rd(uint64_t p, void *out, size_t n)
{
    if (!rp_ok(p, n, 1u))
        return false;
    memcpy(out, (const void *)(uintptr_t)p, n);
    return true;
}
static uint64_t rp_q(uint64_t p)
{
    uint64_t v = 0;
    return rp_rd(p, &v, 8) ? v : 0;
}
static uint32_t rp_d(uint64_t p)
{
    uint32_t v = 0;
    return rp_rd(p, &v, 4) ? v : 0;
}
static uint64_t rp_map_emitter(uint64_t ro)
{
    const uint64_t g = rp_q(GAME_BASE + RADIO_PED_VA), v = g ? rp_q(g + 0x20) : 0, key = v ? rp_q(v + 0x60) : 0;
    const uint32_t n = rp_d(ro + 0xfa8);
    const uint64_t tb = rp_q(ro + 0xfb0);
    if (!n || !tb || (n & (n - 1u)) || n > 4096u)
        return 0;
    const uint32_t h = (uint32_t)key, mask = n - 1u;
    const uint8_t want = h & 0x7fu;
    uint8_t bk[0x110];
    for (uint32_t step = 0, b = (h >> 7) & mask; step < n; step++, b = (b + 1u) & mask)
    {
        if (!rp_rd(tb + (uint64_t)b * 0x110u, bk, sizeof(bk)))
            return 0;
        bool empty = false;
        for (int s = 0; s < 16; s++)
        {
            if (bk[s] & 0x80u)
                empty = true;
            uint64_t k, e;
            memcpy(&k, bk + 0x10 + s * 16, 8);
            memcpy(&e, bk + 0x18 + s * 16, 8);
            if (bk[s] == want && k == key)
                return e;
        }
        if (empty)
            return 0;
    }
    return 0;
}
/* the game's getter 0x45149A0, read only; *path: 1 the map's, 2 the vehicle's, -1 the audio object overrides its
 * extension-list getter (not followed), 0 none */
static uint64_t radio_emitter(uint64_t ro, int *path)
{
    *path = 0;
    const uint64_t me = rp_map_emitter(ro);
    uint8_t on = 0;
    if (me && rp_rd(me + 0x3d7, &on, 1) && on)
        return *path = 1, me;
    const uint64_t v = rp_q(ro + 0xf98);
    const uint32_t h = v ? rp_d(v + 0x9c) : 0u;
    if ((h & 0x3e0000u) != 0x40000u)
        return 0;
    const uint32_t i = (h & 0x1ffffu) * rp_d(GAME_BASE + RADIO_HANDLE_STRIDE_VA) + 9u;
    const uint64_t tab = rp_q(GAME_BASE + RADIO_HANDLE_TAB_VA), pool = rp_q(GAME_BASE + RADIO_HANDLE_POOL_VA);
    uint16_t slot = 0xffffu;
    if (!tab || !pool || !rp_rd(tab + (uint64_t)i * 2u, &slot, 2) || slot == 0xffffu)
        return 0;
    const uint64_t ent = (uint64_t)slot * rp_q(pool + 0x98) + rp_q(pool + 0x90);
    const uint64_t ext = rp_q(ent + 0x28), vt = ext ? rp_q(ext) : 0;
    if (!vt)
        return 0;
    if (rp_q(vt + 0x170) != GAME_BASE + RADIO_EXT_DEFAULT_VA)
        return *path = -1, 0;
    const uint64_t a = ext + 0x1b0, arr = rp_q(a + 0x10);
    uint8_t fl = 0;
    uint16_t n = 0;
    if (!rp_rd(a + 0x3e, &fl, 1) || !(fl & 8u) || !rp_rd(a + 0x18, &n, 2) || !n || !arr)
        return 0;
    uint64_t lo = 0, cnt = n; /* the first entry whose key is not below RADIO_EXT_KEY */
    while (cnt)
    {
        const uint64_t half = cnt >> 1;
        if (rp_d(arr + (lo + half) * 8u) < RADIO_EXT_KEY)
            lo += half + 1u, cnt -= half + 1u;
        else
            cnt = half;
    }
    uint16_t pidx = 0;
    if (lo >= n || rp_d(arr + lo * 8u) != RADIO_EXT_KEY || !rp_rd(arr + lo * 8u + 4u, &pidx, 2))
        return 0;
    const uint64_t P = rp_q(GAME_BASE + RADIO_EXT_POOL_VA), bits_at = P ? rp_q(P + 0x20) : 0;
    if (!bits_at || (~rp_d(bits_at + (uint64_t)pidx * 4u) & rp_d(P + 0x28)))
        return 0;
    const uint64_t base = rp_q(P), e = base ? rp_q(base + (uint32_t)(pidx * rp_d(P + 8))) : 0;
    if (!e)
        return 0;
    return *path = 2, e + 0x70;
}
static int rp_index(const uint64_t *st, uint32_t n, uint64_t p)
{
    for (uint32_t i = 0; i < n; i++)
        if (p && st[i] == p)
            return (int)i;
    return -1;
}
/* a paddle (wheel_keys, the game's main thread - the audio update's too, so no race): the next / previous wheel
 * station. The audio update copies +0x1D0 each frame from the first entry of the emitter's request list ([+0x298],
 * count +0x294; entries of 0x18 bytes laid out as +0x1D0: {station, stamp, source, priority, flags}; 0xE42426) - a
 * write to +0x1D0 alone was undone within 250 ms (console 2026-12-05, c113o). So the station goes into that entry
 * (and +0x1D0), only with the radio on, the station playing found in the wheel's list, the entry asking for the same
 * station +0x1D0 holds (it is the one the game copies) and both writable. The step goes from the station asked for
 * (quick clicks). The result for radio_note_log (no file writes on the game's thread): count << 24 | next << 23 |
 * code << 16 | from << 8 | to; code 0 written, 1 no station list, 2 no emitter, 3 the radio off, 4 the station
 * playing not in the wheel, 5 not writable, 6 = 2 with the vehicle's audio object overriding its getter, 7 no
 * request entry, 8 the entry asks for another station than +0x1D0 */
static volatile uint32_t g_radio_note = 0;
static void radio_step(int dir)
{
    int code = 0, from = 0xff, to = 0xff, path = 0;
    const uint64_t ro = rp_q(GAME_BASE + RADIO_OBJ_VA);
    const uint32_t wheel = ro ? rp_d(ro + 0x964) : 0u;
    uint64_t st[64];
    uint8_t on = 0;
    uint64_t em = 0;
    if (wheel < 2u || wheel > 64u || !rp_rd(ro + 0x40, st, wheel * 8u))
        code = 1;
    else if (!(em = radio_emitter(ro, &path)))
        code = path < 0 ? 6 : 2;
    else if (!rp_rd(em + 0x3d7, &on, 1) || !on)
        code = 3;
    else
    {
        const uint64_t asked = rp_q(em + 0x1d0), rec = rp_d(em + 0x294) ? rp_q(em + 0x298) : 0;
        const int cur = rp_index(st, wheel, rp_q(em + 0x1c0)), req = rp_index(st, wheel, asked);
        if (cur < 0)
            code = 4;
        else if (!rec)
            code = 7;
        else if (rp_q(rec) != asked)
            code = 8;
        else if (!rp_ok(em + 0x1d0, 8, 3u) || !rp_ok(rec, 8, 3u))
            code = 5;
        else
        {
            from = req >= 0 ? req : cur;
            to = (from + dir + (int)wheel) % (int)wheel;
            *(volatile uint64_t *)(uintptr_t)rec = st[to];
            *(volatile uint64_t *)(uintptr_t)(em + 0x1d0) = st[to];
        }
    }
    g_radio_note = ((g_radio_note >> 24) + 1u) << 24 | (dir > 0 ? 1u << 23 : 0u) | (uint32_t)code << 16 |
                   (uint32_t)(from & 0xff) << 8 | (uint32_t)(to & 0xff);
}
/* the station's name for the headset (owner 2026-12-05: show it on a paddle change; vr.inc vr_say_poll). The game's
 * own text is not readable: its text store's descriptors hold no table until a game call loads one (c113x, console
 * 2026-12-06: 2347 live, each {0, id}), so the names come from RADIO_NAMES, lines "KEY name" - KEY the station's text
 * key in hex: the station -> its asset [+0x368] -> name hash [+8] -> the radio object's UI table ([+8], u16 count
 * +0x10, 0x18-byte entries {name hash, text key, icon key ..}) - or "#N name", N the station's place on the wheel from
 * 1, for a station whose key has no line. No file: RADIO_DEFAULT. Neither: "station N". The wheel's keys are logged once a game (the first
 * change), to turn places into keys. Read on each change (the hotas reader thread; a small file) */
#define RADIO_NAMES VIVR_DIR "ps5-radio-names.txt"
static char g_radio_name[64];                  /* the hotas reader thread writes it, then g_radio_name_seq */
static volatile uint32_t g_radio_name_seq = 0; /* vr.inc shows g_radio_name on each change */
/* the station's text key (the UI table's), 0 none */
static uint32_t radio_text_key(uint64_t ro, uint64_t station)
{
    const uint64_t as = station ? rp_q(station + 0x368) : 0, tab = rp_q(ro + 8);
    const uint32_t nh = as ? rp_d(as + 8) : 0u;
    uint16_t cnt = 0;
    if (!nh || !tab || !rp_rd(ro + 0x10, &cnt, 2) || !cnt || cnt > 256u)
        return 0;
    for (uint32_t i = 0; i < cnt; i++)
    {
        uint32_t e[2];
        if (rp_rd(tab + (uint64_t)i * 0x18u, e, 8) && e[0] == nh)
            return e[1];
    }
    return 0;
}
/* the built-in names (owner 2026-12-06: a fresh install showed "station N" - nothing ships RADIO_NAMES): the owner's
 * list in RADIO_NAMES' format, read when that file is absent. Keys from the game's UI table where they were logged,
 * places as on his radio wheel */
static const char RADIO_DEFAULT[] = "f3992334 AfroBank FM\n"
                                    "f2082835 Back Country Radio\n"
                                    "5869fb39 CircoLoco Records Radio\n"
                                    "e3d4f136 Cocoteo FM\n"
                                    "a9a65866 Dirty South Classics\n"
                                    "cbc02b72 Emotion 98.3\n"
                                    "6c585bec Flash FM\n"
                                    "89290e4e Gloriana Blues Radio\n"
                                    "bd3ee99f Honey FM\n"
                                    "8aa15692 WKTT Talk Radio\n"
                                    "acbc6409 WorldWide FM\n"
                                    "#1 AfroBank FM\n"
                                    "#2 Back Country Radio\n"
                                    "#3 CircoLoco Records Radio\n"
                                    "#4 Cocoteo FM\n"
                                    "#5 Dirty South Classics\n"
                                    "#6 Emotion 98.3\n"
                                    "#7 Flash FM\n"
                                    "#8 Gloriana Blues Radio\n"
                                    "#9 Honey FM\n"
                                    "#10 Kaleidoscope FM\n"
                                    "#11 La Ola\n"
                                    "#12 Leonida Jazz Radio\n"
                                    "#13 Radio On-U\n"
                                    "#14 Stockyard FM\n"
                                    "#15 Symphony FM\n"
                                    "#16 The Chamber 106.6\n"
                                    "#17 The Wipe\n"
                                    "#18 Vice City FM\n"
                                    "#19 Vice City Rap Radio\n"
                                    "#20 V-Rock\n"
                                    "#21 WKTT Talk Radio\n"
                                    "#22 WorldWide FM\n";
/* the name for KEY (or, no line for it, wheel place POS from 1) from RADIO_NAMES, else RADIO_DEFAULT, into out;
 * false: none */
static bool radio_name_of(uint32_t key, uint32_t pos, char *out, size_t n)
{
    static char text[4096];
    const int fd = open(RADIO_NAMES, O_RDONLY);
    if (fd >= 0)
    {
        const ssize_t got = read(fd, text, sizeof(text) - 1u);
        close(fd);
        text[got > 0 ? got : 0] = 0;
    }
    else
        snprintf(text, sizeof(text), "%s", RADIO_DEFAULT);
    const char *by_pos = nullptr;
    for (char *line = text; line && *line;)
    {
        char *next = strchr(line, '\n');
        if (next)
            *next++ = 0;
        const bool place = *line == '#';
        char *const from = line + (place ? 1 : 0), *end = nullptr;
        const unsigned long k = strtoul(from, &end, place ? 10 : 16);
        if (end != from && (place ? k == pos : key && k == key))
        {
            while (*end == ' ' || *end == '\t')
                end++;
            size_t len = strlen(end);
            while (len && (end[len - 1] == '\r' || end[len - 1] == ' '))
                end[--len] = 0;
            if (len && !place)
            {
                snprintf(out, n, "%s", end);
                return true;
            }
            if (len)
                by_pos = end;
        }
        line = next;
    }
    if (!by_pos)
        return false;
    snprintf(out, n, "%s", by_pos);
    return true;
}
/* the hotas reader thread: the paddles' results into the wheel's log, a written one's name to the headset */
static void radio_note_log(void)
{
    static uint32_t s_note = 0;
    const uint32_t note = g_radio_note;
    if (note == s_note)
        return;
    s_note = note;
    static const char *const WHY[] = {"written",
                                      "no station list",
                                      "no emitter",
                                      "radio off",
                                      "the station playing is not a wheel station",
                                      "field not writable",
                                      "no emitter (its audio object overrides the getter)",
                                      "no request entry",
                                      "the request entry asks for another station"};
    const unsigned code = (note >> 16) & 0x7fu;
    flog(WHEEL_LOG, "wheel: paddle -> radio %s: station [%u] -> [%u]: %s\n", note & 0x800000u ? "next" : "previous",
         (note >> 8) & 0xffu, note & 0xffu, code < 9 ? WHY[code] : "?");
    const uint64_t ro = code == 0 ? rp_q(GAME_BASE + RADIO_OBJ_VA) : 0;
    const uint32_t to = note & 0xffu;
    if (!ro || to >= 64u)
        return;
    static bool s_keys = false; /* the wheel's keys, once a game */
    if (!s_keys)
    {
        s_keys = true;
        const uint32_t wheel = rp_d(ro + 0x964);
        for (uint32_t i = 0; i < wheel && i < 64u; i++)
            flog(WHEEL_LOG, "wheel: radio place %u text key %08x\n", i + 1u,
                 radio_text_key(ro, rp_q(ro + 0x40 + i * 8u)));
    }
    const uint32_t key = radio_text_key(ro, rp_q(ro + 0x40 + to * 8u));
    char name[48];
    if (!radio_name_of(key, to + 1u, name, sizeof(name)))
        snprintf(name, sizeof(name), "station %u", to + 1u);
    snprintf(g_radio_name, sizeof(g_radio_name), "Radio: %s", name);
    __atomic_add_fetch(&g_radio_name_seq, 1u, __ATOMIC_RELEASE);
    flog(WHEEL_LOG, "wheel: radio [%u] text key %08x -> %s\n", to, key, g_radio_name);
}
/* the windows (owner 2026-12-05; the user approved calling GTA's roll 2026-12-06): the wheel's L3 rolls the four side
 * windows down, the next press up (per vehicle; a new vehicle starts with down), with GTA's own roll of one window,
 * WIN_ROLL_VA (vehicle, mode, window, 0) for windows 0..3 (bones 0x53..0x56 by the table at 0x9E50CE0, the doors'
 * windows: 0x9E5541C), as GTA's two window natives call it: roll down (handler 0x6D93530) mode 0, roll up (0x6D921C0)
 * mode 1. The mode picks the window's target (0x1A36530: +0xF4 = 1.0 open for mode 0's 0x1A35FE0, 0.0 closed for mode
 * 1's 0x1A36AC0); the last argument is the speed (0 -> -1.0: GTA's default; else 0.0 = no speed - c114d's "up" with
 * mode 0 rolled nothing, console 2026-12-06). GTA animates it. A window goes in only with its flag at component 15
 * +0x4CC + 0x5E - bone at 1:
 * the setter (0x1A35FE0) rolls only then; otherwise it reworks the skeleton and can remove the glass (its op 7 and a
 * damage event, as the smash). The call runs on the script thread - win_tick, from menu.inc fly_tick (the loader's
 * script tick) - under the natives' lock, as GTA's window natives do: c114b called GTA's roll of all windows
 * (0x1A35E00) from the pad thread and the game froze on its first "down" (owner 2026-12-06; no fault in the kernel
 * log), as a native from the pad thread crashed the game in c34. L3 (the pad thread) only posts g_win_req. Not the
 * 0xCC9674C536710C5C pair: those queue a window smash. g_win_note for the headset: count << 8 | code << 1 | up; code 0
 * asked, 1 not in a vehicle (or an aircraft) / no handle. g_win_done for the log: count << 16 | code << 12 | the
 * windows rolled (bits 0..3) << 4 | up; code 0 done, 1 another vehicle by then, 2 no component 15 */
#define WIN_ROLL_VA 0x1a344b0ull
#define WIN_COMP15_VA 0x11310ull /* component 15 for an entity handle (what WIN_ROLL_VA resolves it with) */
#define WIN_LOCK_VA 0x1050ull    /* the natives' lock (menu.inc FLY_VA_LOCK / _UNLOCK / _LOCK_OBJ) */
#define WIN_UNLOCK_VA 0x1000ull
#define WIN_LOCK_OBJ_VA 0xe6b6f10ull
static volatile uint32_t g_win_note = 0, g_win_req = 0, g_win_done = 0;
static volatile uint64_t g_win_req_veh = 0;
static void win_toggle(void)
{
    static uint64_t s_veh = 0;
    static uint32_t s_up = 1;
    unsigned code = 0;
    const uint64_t v = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + HOTAS_VA_VEHICLE);
    const uint32_t h = v && hotas_kind(v) == 0 ? rp_d(v + 0x9c) : 0u;
    if ((h & 0x3e0000u) != 0x40000u)
        code = 1;
    else
    {
        if (v != s_veh)
            s_veh = v, s_up = 1;
        s_up ^= 1u;
        g_win_req_veh = v;
        __atomic_store_n(&g_win_req, ((g_win_req >> 1) + 1u) << 1 | s_up, __ATOMIC_RELEASE);
    }
    g_win_note = ((g_win_note >> 8) + 1u) << 8 | code << 1 | (code ? 0u : s_up);
}
/* the script thread (menu.inc fly_tick, many times a frame): a posted L3 request, once */
static void win_tick(void)
{
    static uint32_t s_req = 0;
    const uint32_t req = __atomic_load_n(&g_win_req, __ATOMIC_ACQUIRE);
    if (req == s_req)
        return;
    s_req = req;
    const uint32_t up = req & 1u;
    const uint64_t v = g_win_req_veh;
    unsigned code = 0, rolled = 0;
    if (!v || v != *(volatile uint64_t *)(uintptr_t)(GAME_BASE + HOTAS_VA_VEHICLE))
        code = 1;
    else
    {
        void *const lk = (void *)(uintptr_t)(GAME_BASE + WIN_LOCK_OBJ_VA);
        ((void (*)(void *))(uintptr_t)(GAME_BASE + WIN_LOCK_VA))(lk);
        const uint64_t c15 = ((uint64_t (*)(uint32_t))(uintptr_t)(GAME_BASE + WIN_COMP15_VA))(
            *(volatile uint32_t *)(uintptr_t)(v + 0x9c));
        if (!c15)
            code = 2;
        else
            for (uint32_t w = 0; w < 4u; w++)
                if (*(volatile uint8_t *)(uintptr_t)(c15 + 0x4cc + 0x5e - (0x53 + w)) == 1u)
                {
                    ((void (*)(uint64_t, uint32_t, uint32_t, uint32_t))(uintptr_t)(GAME_BASE + WIN_ROLL_VA))(v, up, w,
                                                                                                            0u);
                    rolled |= 1u << w;
                }
        ((void (*)(void *))(uintptr_t)(GAME_BASE + WIN_UNLOCK_VA))(lk);
    }
    g_win_done = ((g_win_done >> 16) + 1u) << 16 | code << 12 | rolled << 4 | up;
}
/* the hotas reader thread: L3 and the script thread's result into the wheel's log */
static void win_note_log(void)
{
    static uint32_t s_note = 0, s_done = 0;
    const uint32_t note = g_win_note, done = g_win_done;
    if (note != s_note)
    {
        s_note = note;
        static const char *const WHY[] = {"asked", "not in a vehicle"};
        const unsigned code = (note >> 1) & 0x7fu;
        flog(WHEEL_LOG, "wheel: L3 -> windows %s: %s\n", note & 1u ? "up" : "down", code < 2 ? WHY[code] : "?");
    }
    if (done != s_done)
    {
        s_done = done;
        static const char *const WHY[] = {"done", "another vehicle by then", "no component 15"};
        const unsigned code = (done >> 12) & 0xfu;
        flog(WHEEL_LOG, "wheel: script thread -> windows %s: %s, rolled FL %u FR %u RL %u RR %u\n",
             done & 1u ? "up" : "down", code < 3 ? WHY[code] : "?", (done >> 4) & 1u, (done >> 5) & 1u,
             (done >> 6) & 1u, (done >> 7) & 1u);
    }
}
/* the engine (owner 2026-12-06: the R2 button, approved calling GTA's engine function; off stays off until R2): the
 * R2 button posts a request; the script thread (eng_tick, from menu.inc fly_tick, under the natives' lock as for the
 * windows) reads the engine's running flag (component 18 +0x1E4, 1 running: c113 snapshots; component 18 by
 * ENG_COMP18_VA) and calls GTA's engine on / off, ENG_SET_VA (vehicle, on, instantly, disableAutoStart; -1.0 in xmm0),
 * as its SET_VEHICLE_ENGINE_ON native (handler 0x6D9ABF0, hash 0x3465D18749B305EB) does: on with the starter (not
 * instantly), off with disableAutoStart (the accelerator does not start it again). g_eng_done for the log and the
 * headset: count << 16 | code << 12 | was running << 1 | on; code 0 done, 1 another vehicle by then, 2 no component
 * 18 */
#define ENG_SET_VA 0x27fb7c0ull
#define ENG_COMP18_VA 0x28bdb0ull
static volatile uint32_t g_eng_req = 0, g_eng_done = 0;
static volatile uint64_t g_eng_req_veh = 0;
static void eng_toggle(void)
{
    const uint64_t v = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + HOTAS_VA_VEHICLE);
    if (!v || hotas_kind(v) != 0 || (rp_d(v + 0x9c) & 0x3e0000u) != 0x40000u)
        return;
    g_eng_req_veh = v;
    __atomic_store_n(&g_eng_req, g_eng_req + 1u, __ATOMIC_RELEASE);
}
/* the script thread (menu.inc fly_tick, many times a frame): a posted R2 request, once; and while the accelerator is
 * held back (g_eng_off_veh), every ENG_WATCH_MS of game time: the engine running again by other means (GTA's car menu,
 * a cutscene) - after it was seen stopped: its running flag stays up a moment after off (c114f: two "off, was
 * running" in a row) - ends the hold */
#define ENG_VA_TIME_MS 0xe799610ull /* game time, ms (menu.inc FLY_VA_TIME_MS) */
#define ENG_WATCH_MS 250u
static void eng_tick(void)
{
    static uint64_t s_watch = 0;
    static uint32_t s_watch_ms = 0;
    static bool s_seen_off = false;
    const uint64_t off = g_eng_off_veh;
    if (off != s_watch)
        s_watch = off, s_seen_off = false;
    const uint32_t ms = *(volatile uint32_t *)(uintptr_t)(GAME_BASE + ENG_VA_TIME_MS);
    if (off && off == *(volatile uint64_t *)(uintptr_t)(GAME_BASE + HOTAS_VA_VEHICLE) && ms - s_watch_ms >= ENG_WATCH_MS)
    {
        s_watch_ms = ms;
        const uint64_t c18 = ((uint64_t (*)(uint32_t))(uintptr_t)(GAME_BASE + ENG_COMP18_VA))(
            *(volatile uint32_t *)(uintptr_t)(off + 0x9c));
        const bool running = c18 && *(volatile uint32_t *)(uintptr_t)(c18 + 0x1e4) != 0u;
        if (!running)
            s_seen_off = true;
        else if (s_seen_off)
            g_eng_off_veh = 0, s_watch = 0;
    }
    static uint32_t s_req = 0;
    const uint32_t req = __atomic_load_n(&g_eng_req, __ATOMIC_ACQUIRE);
    if (req == s_req)
        return;
    s_req = req;
    const uint64_t v = g_eng_req_veh;
    unsigned code = 0, was = 0, on = 0;
    if (!v || v != *(volatile uint64_t *)(uintptr_t)(GAME_BASE + HOTAS_VA_VEHICLE))
        code = 1;
    else
    {
        void *const lk = (void *)(uintptr_t)(GAME_BASE + WIN_LOCK_OBJ_VA);
        ((void (*)(void *))(uintptr_t)(GAME_BASE + WIN_LOCK_VA))(lk);
        const uint64_t c18 = ((uint64_t (*)(uint32_t))(uintptr_t)(GAME_BASE + ENG_COMP18_VA))(
            *(volatile uint32_t *)(uintptr_t)(v + 0x9c));
        if (!c18)
            code = 2;
        else
        {
            was = *(volatile uint32_t *)(uintptr_t)(c18 + 0x1e4) != 0u;
            on = !was;
            ((void (*)(uint64_t, uint32_t, uint32_t, uint32_t, float))(uintptr_t)(GAME_BASE + ENG_SET_VA))(
                v, on, 0u, !on && g_eng_push ? 1u : 0u, -1.0f);
            g_eng_off_veh = !on && g_eng_push ? v : 0u;
        }
        ((void (*)(void *))(uintptr_t)(GAME_BASE + WIN_UNLOCK_VA))(lk);
    }
    g_eng_done = ((g_eng_done >> 16) + 1u) << 16 | code << 12 | was << 1 | on;
}
/* the hotas reader thread: an engine request's result into the wheel's log */
static void eng_note_log(void)
{
    static uint32_t s_done = 0;
    const uint32_t done = g_eng_done;
    if (done == s_done)
        return;
    s_done = done;
    static const char *const WHY[] = {"done", "another vehicle by then", "no component 18"};
    const unsigned code = (done >> 12) & 0xfu;
    flog(WHEEL_LOG, "wheel: R2 -> engine %s (was %s): %s\n", done & 1u ? "on" : "off",
         done & 2u ? "running" : "off", code < 3 ? WHY[code] : "?");
}
/* Auto Drive (owner 2026-12-06: the L2 button drives to the map waypoint, no Cinematic Mode; approved the calls): the
 * button posts a request; the script thread (ad_tick, from menu.inc fly_tick with PLAYER_PED_ID's result) reads the
 * waypoint (ad_waypoint: the map's, set on the map or with Quick Navigation; no height) and gives the player the
 * game's drive-to-coordinate task as the Leonida Menu's "Auto-drive to waypoint" does: _0x407CAB016DDD0CFF (ped,
 * AD_SPEED; the cruise speed [inference]), then _0x5D642A687E7D4A9E (ped, the waypoint at the car's height, AD_SPEED,
 * -1, 0 ...; it builds the task 0x7147CC0 and gives it to the ped, docs: local autodrive-re.md). Stopping is the
 * driver's: the L2 button again, a turn past AD_TAKE or a pedal hands the controls back (wheel_apply), and the task
 * gives way to them; CLEAR_PED_TASKS_IMMEDIATELY is not used - in GTA V it pulls the ped out of the car.
 * g_ad_done: count << 16 | code << 12 - 0 started, 1 another vehicle by then, 2 no waypoint, 3 off (L2), 4 taken
 * over, 5 waypoint gone (arrived) */
#define AD_SPEED_VA 0x6b32640ull /* _0x407CAB016DDD0CFF's handler: ped (16 bytes), a float, an int */
#define AD_DRIVE_VA 0x6d32350ull /* _0x5D642A687E7D4A9E's: ped, Vector3, float, int, int, byte, int, float */
#define AD_SPEED 60.0f
static volatile uint32_t g_ad_req = 0, g_ad_done = 0;
static volatile uint64_t g_ad_req_veh = 0;
static void ad_note(unsigned code)
{
    uint32_t o = __atomic_load_n(&g_ad_done, __ATOMIC_RELAXED);
    while (!__atomic_compare_exchange_n(&g_ad_done, &o, ((o >> 16) + 1u) << 16 | code << 12, false, __ATOMIC_ACQ_REL,
                                        __ATOMIC_RELAXED))
    {
    }
}
static void ad_toggle(void)
{
    const uint64_t v = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + HOTAS_VA_VEHICLE);
    if (!v || hotas_kind(v) != 0 || (rp_d(v + 0x9c) & 0x3e0000u) != 0x40000u)
        return;
    if (g_ad_veh == v)
    { /* driving: hand the controls back */
        g_ad_veh = 0;
        ad_note(3);
        return;
    }
    float wx, wy;
    if (!ad_waypoint(&wx, &wy))
    {
        ad_note(2);
        return;
    }
    g_ad_veh = v; /* hands off from now: the drive task starts at the next script tick */
    g_ad_req_veh = v;
    __atomic_store_n(&g_ad_req, g_ad_req + 1u, __ATOMIC_RELEASE);
}
struct ad_nctx
{ /* the natives' context (menu.inc fly_nctx) */
    void *args;
    void *ret;
    int32_t argc;
    int32_t pad;
    uint64_t more[6];
};
static void ad_native(uint64_t va, void *args, int32_t argc)
{
    alignas(16) uint8_t ret[32] = {};
    ad_nctx c = {};
    c.args = args, c.ret = ret, c.argc = argc;
    ((void (*)(ad_nctx *))(uintptr_t)(GAME_BASE + va))(&c);
}
/* the script thread (menu.inc fly_tick; ped16: PLAYER_PED_ID's result, the player's ped): a posted request, once */
static void ad_tick(const void *ped16)
{
    static uint32_t s_req = 0;
    const uint32_t req = __atomic_load_n(&g_ad_req, __ATOMIC_ACQUIRE);
    if (req == s_req || !ped16)
        return;
    s_req = req;
    const uint64_t v = g_ad_req_veh;
    if (!v || v != *(volatile uint64_t *)(uintptr_t)(GAME_BASE + HOTAS_VA_VEHICLE) || g_ad_veh != v)
    {
        if (g_ad_veh == v)
            g_ad_veh = 0;
        ad_note(1);
        return;
    }
    float wx = 0.0f, wy = 0.0f;
    if (!ad_waypoint(&wx, &wy))
    {
        g_ad_veh = 0;
        ad_note(2);
        return;
    }
    alignas(16) uint8_t a[0x50] = {};
    memcpy(a, ped16, 16);
    *(float *)(a + 0x10) = AD_SPEED;
    ad_native(AD_SPEED_VA, a, 4);
    memset(a + 0x10, 0, sizeof(a) - 0x10);
    *(float *)(a + 0x10) = wx;
    *(float *)(a + 0x14) = wy;
    *(float *)(a + 0x18) = *(volatile float *)(uintptr_t)(v + 0x78); /* the car's height: the waypoint has none */
    *(float *)(a + 0x20) = AD_SPEED;
    *(int64_t *)(a + 0x28) = -1; /* all 8 bytes, as the Leonida Menu writes it */
    ad_native(AD_DRIVE_VA, a, 10);
    ad_note(0);
}
/* the hotas reader thread: Auto Drive's result into the wheel's log; after a start, how far the car went in its
 * first AD_MOVED_NS (the drive task taken or not) */
#define AD_MOVED_NS 3000000000ull
static void ad_car_xy(uint64_t v, float *xy)
{ /* the entity's position: a 32 m map cell (int16 at +0x7c / +0x7e) and the float within it (+0x70 / +0x74) */
    uint8_t p[16] = {};
    rp_rd(v + 0x70, p, sizeof(p));
    float fx, fy;
    int16_t cx, cy;
    memcpy(&fx, p, 4), memcpy(&fy, p + 4, 4), memcpy(&cx, p + 0xc, 2), memcpy(&cy, p + 0xe, 2);
    xy[0] = (float)cx * 32.0f + fx, xy[1] = (float)cy * 32.0f + fy;
}
static void ad_note_log(void)
{
    static uint32_t s_done = 0;
    static uint64_t s_t0 = 0, s_veh = 0;
    static float s_xy[2];
    if (s_t0 && TSC_NS(s_t0, tsc()) >= AD_MOVED_NS)
    {
        s_t0 = 0;
        if (s_veh == g_ad_veh && s_veh == *(volatile uint64_t *)(uintptr_t)(GAME_BASE + HOTAS_VA_VEHICLE))
        {
            float xy[2];
            ad_car_xy(s_veh, xy);
            flog(WHEEL_LOG, "wheel: Auto Drive: the car moved %.1f m in its first 3 s\n",
                 (double)hypotf(xy[0] - s_xy[0], xy[1] - s_xy[1]));
        }
    }
    const uint32_t done = g_ad_done;
    if (done == s_done)
        return;
    s_done = done;
    static const char *const WHY[] = {"started to the waypoint", "another vehicle by then", "no waypoint",
                                      "off (L2)", "taken over", "waypoint gone (arrived)"};
    const unsigned code = (done >> 12) & 0xfu;
    flog(WHEEL_LOG, "wheel: L2 -> Auto Drive: %s\n", code < 6 ? WHY[code] : "?");
    const uint64_t v = g_ad_veh;
    if (code == 0 && v)
        s_veh = v, s_t0 = tsc(), ad_car_xy(v, s_xy);
}
/* the convertible roof probe (owner 2026-12-06: approved; read only - nothing written to the game): with
 * ROOF_PROBE_FLAG, in a car, the script thread (roof_tick, from menu.inc fly_tick) every ROOF_MS of game time looks
 * up two components by the car's handle under the natives' lock, as GTA's natives do: component 16 (0x65B8C0; an
 * articulated part - +0xE4 positions, +0xE8 target, +0xEC aux, +0x8C progress, +0xD4 / +0xDC bounds; natives
 * 0x5480F51BCA4DD119 / 0xAD1695F626AD9EE8 / 0x6EAD60F401AD0CBB) and component 26 (0xDA9CF0; +0x14 count, +0x40 a
 * state). The hotas reader thread logs each change to ROOF_LOG: the in-game Roof action lowering / raising the roof
 * shows which one is the roof (local convertible-roof.md) */
#define ROOF_C16_VA 0x65b8c0ull
#define ROOF_C26_VA 0xda9cf0ull
#define ROOF_MS 250u
#define ROOF_LOG VIVR_DIR "ps5-roof.txt"
struct roof_snap
{
    uint64_t veh;
    uint32_t has16, has26;
    int32_t count, target, aux, c26n, c26s;
    float prog, lo, hi;
};
static roof_snap g_roof_s[2];
static volatile uint32_t g_roof_seq = 0;
static void roof_tick(void)
{
    static uint32_t s_ms = 0;
    if (!g_roof_on)
        return;
    const uint32_t ms = *(volatile uint32_t *)(uintptr_t)(GAME_BASE + ENG_VA_TIME_MS);
    if (ms - s_ms < ROOF_MS)
        return;
    s_ms = ms;
    const uint64_t v = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + HOTAS_VA_VEHICLE);
    if (!v || hotas_kind(v) != 0 || (rp_d(v + 0x9c) & 0x3e0000u) != 0x40000u)
        return;
    roof_snap r = {};
    r.veh = v;
    void *const lk = (void *)(uintptr_t)(GAME_BASE + WIN_LOCK_OBJ_VA);
    ((void (*)(void *))(uintptr_t)(GAME_BASE + WIN_LOCK_VA))(lk);
    const uint32_t h = *(volatile uint32_t *)(uintptr_t)(v + 0x9c);
    const uint64_t c16 = ((uint64_t (*)(uint32_t))(uintptr_t)(GAME_BASE + ROOF_C16_VA))(h);
    const uint64_t c26 = ((uint64_t (*)(uint32_t))(uintptr_t)(GAME_BASE + ROOF_C26_VA))(h);
    if (c16)
    {
        r.has16 = 1;
        r.count = *(volatile int32_t *)(uintptr_t)(c16 + 0xe4);
        r.target = *(volatile int32_t *)(uintptr_t)(c16 + 0xe8);
        r.aux = *(volatile int32_t *)(uintptr_t)(c16 + 0xec);
        r.prog = *(volatile float *)(uintptr_t)(c16 + 0x8c);
        r.lo = *(volatile float *)(uintptr_t)(c16 + 0xd4);
        r.hi = *(volatile float *)(uintptr_t)(c16 + 0xdc);
    }
    if (c26)
    {
        r.has26 = 1;
        r.c26n = *(volatile int32_t *)(uintptr_t)(c26 + 0x14);
        r.c26s = *(volatile int32_t *)(uintptr_t)(c26 + 0x40);
    }
    ((void (*)(void *))(uintptr_t)(GAME_BASE + WIN_UNLOCK_VA))(lk);
    const uint32_t n = g_roof_seq + 1u;
    g_roof_s[n & 1u] = r;
    __atomic_store_n(&g_roof_seq, n, __ATOMIC_RELEASE);
}
/* the hotas reader thread: a line on each change */
static void roof_note_log(void)
{
    static uint32_t s_seq = 0;
    static roof_snap s_last = {};
    const uint32_t n = __atomic_load_n(&g_roof_seq, __ATOMIC_ACQUIRE);
    if (n == s_seq)
        return;
    s_seq = n;
    const roof_snap r = g_roof_s[n & 1u];
    if (memcmp(&r, &s_last, sizeof(r)) == 0)
        return;
    s_last = r;
    flog(ROOF_LOG,
         "roof: car %llx c16 %u count %d target %d aux %d prog %.4f lo %.4f hi %.4f | c26 %u count %d state %d\n",
         (unsigned long long)r.veh, r.has16, r.count, r.target, r.aux, (double)r.prog, (double)r.lo, (double)r.hi,
         r.has26, r.c26n, r.c26s);
}
/* the radio probe, /data/vivr/ps5-fg-radio-log -> /data/vivr/ps5-radio.txt (read only, the hotas reader thread, 4
 * times a second): the wheel's stations once, then a line on each change and every 10 s. "strip flag": GTA's
 * slow-time flag (byte 0xadb71ac bit 2; up for the radio strip, the weapon wheel, slow motion) */
#define RADIO_SLOWTIME_VA 0xadb71acull
#define RADIO_LOG_FLAG VIVR_DIR "ps5-fg-radio-log"
#define RADIO_LOG VIVR_DIR "ps5-radio.txt"
static void radio_probe(void)
{
    radio_note_log();
    win_note_log();
    eng_note_log();
    ad_note_log();
    roof_note_log();
    if (!sw_on(RADIO_LOG_FLAG))
        return;
    static uint64_t s_t = 0, s_t0 = 0, s_beat = 0, s_list0 = 0;
    static uint32_t s_lines = 0, s_wheel = 0;
    static uint64_t s_key[11];
    const uint64_t now = tsc();
    if ((s_t && TSC_NS(s_t, now) < 250000000ull) || s_lines > 20000u)
        return;
    s_t = now;
    if (!s_t0)
        s_t0 = now;
    const unsigned ms = (unsigned)(TSC_NS(s_t0, now) / 1000000ull);
    const uint64_t ro = rp_q(GAME_BASE + RADIO_OBJ_VA);
    const uint32_t wheel = ro ? rp_d(ro + 0x964) : 0u, count = ro ? rp_d(ro + 0x840) : 0u;
    uint64_t st[64];
    if (wheel < 2u || wheel > 64u || !rp_rd(ro + 0x40, st, wheel * 8u))
    {
        if (!s_beat || TSC_NS(s_beat, now) > 10000000000ull)
            s_beat = now, s_lines++, flog(RADIO_LOG, "%7u ms: radio object %llx: no station list\n", ms, (unsigned long long)ro);
        return;
    }
    if (wheel != s_wheel || st[0] != s_list0)
    {
        s_wheel = wheel, s_list0 = st[0];
        flog(RADIO_LOG, "%7u ms: radio object %llx, %u stations, %u in the wheel\n", ms, (unsigned long long)ro, count,
             wheel);
        s_lines++;
    }
    uint64_t veh = 0, cur = 0, est = 0, enx = 0;
    uint8_t on = 0, eon = 0;
    uint32_t eseq = 0, ereq = 0, estate = 0;
    (void)rp_rd(ro + 0xf98, &veh, 8);
    (void)rp_rd(ro + 0xf68, &cur, 8);
    (void)rp_rd(ro + 0x1008, &on, 1);
    int path = 0;
    const uint64_t em = radio_emitter(ro, &path);
    if (em)
    {
        est = rp_q(em + 0x1c0), enx = rp_q(em + 0x1d0);
        eseq = rp_d(em + 0x1e0), ereq = rp_d(em + 0x200), estate = rp_d(em + 0x38c);
        (void)rp_rd(em + 0x3d7, &eon, 1);
    }
    const uint8_t flag = *(volatile uint8_t *)(uintptr_t)(GAME_BASE + RADIO_SLOWTIME_VA);
    const uint64_t key[11] = {veh, cur, on, em, est, enx, eseq, ereq, estate, eon, (uint64_t)(flag & 4u)};
    const bool changed = memcmp(key, s_key, sizeof(key)) != 0;
    if (!changed && s_beat && TSC_NS(s_beat, now) < 10000000000ull)
        return;
    memcpy(s_key, key, sizeof(key));
    s_beat = now;
    flog(RADIO_LOG,
         "%7u ms: %s | vehicle %llx | playing %llx [%d] on %u | emitter %llx (%s): station %llx [%d] asked %llx [%d] "
         "seq %u request %u state %u on %u | strip flag %u\n",
         ms, changed ? "change" : "same  ", (unsigned long long)veh, (unsigned long long)cur, rp_index(st, wheel, cur), on,
         (unsigned long long)em, path == 1 ? "map" : path == 2 ? "vehicle" : path < 0 ? "override" : "none",
         (unsigned long long)est, rp_index(st, wheel, est), (unsigned long long)enx, rp_index(st, wheel, enx), eseq, ereq,
         estate, eon, (flag >> 2) & 1u);
    s_lines++;
    if (changed && em)
    { /* the request slots the audio update picks +0x1D0 from (0xE423C2..: +0x298, +0x400, +0x420, +0x4C8, +0x4E8,
       * +0x578 - {station, sequence, priority, flags}, the highest priority wins, every frame: a write to +0x1D0 alone
       * is undone, console 2026-12-05): +0x1C0 .. +0x600 */
        uint8_t a[0x80];
        char hx[0x80 * 2 + 3];
        for (uint32_t o = 0x1c0; o < 0x600; o += 0x80)
            if (rp_rd(em + o, a, sizeof(a)))
                hotas_hex(hx, sizeof(hx), a, sizeof(a)), flog(RADIO_LOG, "    emitter +%03x: %s\n", o, hx), s_lines++;
    }
}
