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
#define VEH_SNAP_FLAG VIVR_DIR "ps5-fg-veh-snap"
static volatile bool g_veh_snap_on = false; /* the window probe: L3 snapshots the vehicle (veh_snapshot) */
/* the last snapshot's number, 0x80000000 | the press count when not in a vehicle: vr.inc vr_say_poll shows it */
static volatile uint32_t g_veh_snap_note = 0;
static void veh_snapshot(void);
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
        g_veh_snap_on = sw_on(VEH_SNAP_FLAG);
        static bool s_l3 = false;
        const bool l3 = (s.buttons & 0x2u) != 0;
        if (l3 && !s_l3 && g_veh_snap_on)
            veh_snapshot();
        s_l3 = l3;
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
 * next; playing the radio strip's L1 / R1 instead opened it but never changed the station, console 2026-12-05).
 * The game's pad thread only */
#define WHEEL_HORN_NS 350000000ull
#define WHEEL_TAP_NS 120000000ull
#define WHEEL_HELD_BACK (0xc00u | 0x4u | 0x10u) /* the paddles, R3, D-pad up (the view's recentre: wheel_take) */
static void radio_step(int dir); /* below, with the radio probe */
static uint32_t wheel_keys(uint32_t wb, uint64_t now)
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
    b |= s.buttons & ~(0x300u | WHEEL_HELD_BACK | (g_veh_snap_on ? 0x2u : 0u) | 0x80000000u);
    b |= wheel_keys(s.buttons, now);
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
    if (fabsf(ang) > 1.0f && px * px + py * py <= WHEEL_PAD_STICK * WHEEL_PAD_STICK)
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
/* the station's name for the headset (owner 2026-12-05: show it on a paddle change; vr.inc vr_say_poll). Read only
 * (local radio-names-re): the station -> its asset [+0x368] -> name hash [+8] -> the radio object's UI table ([+8],
 * u16 count +0x10, 0x18-byte entries {name hash, text key, icon key ..}) -> the text key; then the game's text
 * store as its resident lookup 0x8BE9B30 walks it, over every live descriptor (count [0xE76B244], live bitmap
 * [0xE76B258], array [0xE76B238] stride [0xE76B240]): descriptor -> table -> map {u32 groups, ptr} -> SwissTable groups
 * of 0x110 (16 control bytes, 16 entries {u32 key, ptr text object}); a text object's vtable 0xA3B7D20, its UTF-8
 * string at +8. Not resident (only a game call would load it): none, retried for RADIO_NAME_RETRY_NS, then the
 * station's number. Scanned RADIO_NAME_BATCH descriptors a pass of the hotas reader thread (each read a syscall) */
#define TEXT_DESC_BASE_VA 0xe76b238ull
#define TEXT_DESC_STRIDE_VA 0xe76b240ull
#define TEXT_DESC_COUNT_VA 0xe76b244ull
#define TEXT_DESC_LIVE_VA 0xe76b258ull
#define TEXT_OBJ_VTABLE_VA 0xa3b7d20ull
#define RADIO_NAME_BATCH 256u
#define RADIO_NAME_RETRY_NS 2000000000ull
static char g_radio_name[64];                  /* the hotas reader thread writes it, then g_radio_name_seq */
static volatile uint32_t g_radio_name_seq = 0; /* vr.inc shows g_radio_name on each change */
/* a scan's counts for the log when a name is not found: live descriptors, their maps, KEY found, its object's vtable */
static uint32_t g_rn_live = 0, g_rn_maps = 0, g_rn_hits = 0;
static uint64_t g_rn_vt = 0;
/* KEY in live descriptor idx's map: its text object's string, 0 none */
static uint64_t text_in_desc(uint64_t descb, uint32_t dstride, uint64_t live, uint32_t idx, uint32_t key)
{
    uint8_t bits = 0;
    if (!rp_rd(live + (idx >> 3), &bits, 1) || !(bits & (1u << (idx & 7u))))
        return 0;
    g_rn_live++;
    const uint64_t tbl = rp_q(descb + (uint64_t)idx * dstride), map = tbl ? rp_q(tbl) : 0;
    const uint32_t cap = map ? rp_d(map) : 0u;
    const uint64_t groups = cap && !(cap & (cap - 1u)) && cap <= 0x100000u ? rp_q(map + 8) : 0;
    if (!groups)
        return 0;
    g_rn_maps++;
    const uint32_t mask = cap - 1u;
    const uint8_t h2 = key & 0x7fu;
    uint32_t g = (key >> 7) & mask;
    for (uint32_t probe = 0; probe <= mask; probe++, g = (g + 1u) & mask)
    {
        uint8_t grp[0x110];
        if (!rp_rd(groups + (uint64_t)g * 0x110u, grp, sizeof(grp)))
            return 0;
        bool empty = false;
        for (unsigned s = 0; s < 16u; s++)
        {
            empty |= grp[s] == 0x80u; /* the probe ends at a group with an empty slot */
            uint32_t k;
            uint64_t obj;
            memcpy(&k, grp + 0x10u + s * 0x10u, 4);
            memcpy(&obj, grp + 0x18u + s * 0x10u, 8);
            if (grp[s] != h2 || k != key || !obj)
                continue;
            g_rn_hits++;
            g_rn_vt = rp_q(obj);
            if (g_rn_vt == GAME_BASE + TEXT_OBJ_VTABLE_VA)
                return rp_q(obj + 8);
        }
        if (empty)
            return 0;
    }
    return 0;
}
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
static uint32_t g_rn_key = 0, g_rn_to = 0, g_rn_idx = 0, g_rn_hint = 0xffffffffu; /* the hotas reader thread's */
static uint64_t g_rn_t0 = 0;
static void radio_name_publish(const char *s)
{
    snprintf(g_radio_name, sizeof(g_radio_name), "Radio: %s", s);
    __atomic_add_fetch(&g_radio_name_seq, 1u, __ATOMIC_RELEASE);
    flog(WHEEL_LOG, "wheel: radio [%u] text key %08x -> %s\n", g_rn_to, g_rn_key, g_radio_name);
    g_rn_key = 0;
}
/* one pass's share of the scan for g_rn_key */
static void radio_name_poll(void)
{
    if (!g_rn_key)
        return;
    const uint32_t cnt = rp_d(GAME_BASE + TEXT_DESC_COUNT_VA), dstride = rp_d(GAME_BASE + TEXT_DESC_STRIDE_VA);
    const uint64_t descb = rp_q(GAME_BASE + TEXT_DESC_BASE_VA), live = rp_q(GAME_BASE + TEXT_DESC_LIVE_VA);
    uint64_t s = 0;
    if (cnt && cnt <= 0x100000u && dstride && descb && live)
    {
        if (!g_rn_idx)
        {
            g_rn_live = g_rn_maps = g_rn_hits = 0;
            g_rn_vt = 0;
            if (g_rn_hint < cnt) /* the descriptor that held the last name first */
                s = text_in_desc(descb, dstride, live, g_rn_hint, g_rn_key);
        }
        for (uint32_t end = g_rn_idx + RADIO_NAME_BATCH; !s && g_rn_idx < cnt && g_rn_idx < end; g_rn_idx++)
            if ((s = text_in_desc(descb, dstride, live, g_rn_idx, g_rn_key)) != 0)
                g_rn_hint = g_rn_idx;
    }
    if (s)
    {
        char t[48];
        uint32_t n = 0, o = 0;
        bool tag = false; /* ~x~ formatting tags left out */
        for (char c; n < 47u && o < sizeof(t) - 1u && rp_rd(s + n, &c, 1) && c; n++)
            if (c == '~')
                tag = !tag;
            else if (!tag)
                t[o++] = c;
        t[o] = 0;
        if (o)
        {
            radio_name_publish(t);
            return;
        }
    }
    if (g_rn_idx < cnt && cnt <= 0x100000u)
        return; /* more to scan on the next pass */
    if (TSC_NS(g_rn_t0, tsc()) < RADIO_NAME_RETRY_NS)
    {
        g_rn_idx = 0; /* not resident yet: the game may load it with the station */
        return;
    }
    flog(WHEEL_LOG,
         "wheel: radio [%u] text key %08x not found: %u descriptors (stride %#x), the last scan %u live, %u maps, key "
         "found %u times (vtable %llx, want %llx)\n",
         g_rn_to, g_rn_key, cnt, dstride, g_rn_live, g_rn_maps, g_rn_hits,
         (unsigned long long)(g_rn_vt ? g_rn_vt - GAME_BASE : 0), (unsigned long long)TEXT_OBJ_VTABLE_VA);
    /* the first live descriptors' chain as read (each read checked: 0 = unreadable), to see where it breaks */
    for (uint32_t i = 0, shown = 0; i < cnt && cnt <= 0x100000u && shown < 4u; i++)
    {
        uint8_t bits = 0;
        if (!rp_rd(live + (i >> 3), &bits, 1) || !(bits & (1u << (i & 7u))))
            continue;
        uint64_t d[2] = {};
        const bool dok = rp_rd(descb + (uint64_t)i * dstride, d, 16);
        const uint64_t map = d[0] ? rp_q(d[0]) : 0, m[2] = {map ? rp_q(map) : 0, map ? rp_q(map + 8) : 0};
        flog(WHEEL_LOG, "wheel:   descriptor %u (%s): %llx %llx -> [%llx] %llx -> %llx %llx\n", i, dok ? "read" : "unreadable",
             (unsigned long long)d[0], (unsigned long long)d[1], (unsigned long long)d[0], (unsigned long long)map,
             (unsigned long long)m[0], (unsigned long long)m[1]);
        shown++;
    }
    char t[24];
    snprintf(t, sizeof(t), "station %u", g_rn_to + 1u);
    radio_name_publish(t);
}
/* the hotas reader thread: the paddles' results into the wheel's log, a written one's name looked up */
static void radio_note_log(void)
{
    radio_name_poll();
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
    if (ro && to < 64u)
    {
        g_rn_to = to;
        g_rn_key = radio_text_key(ro, rp_q(ro + 0x40 + to * 8u));
        g_rn_idx = 0;
        g_rn_t0 = tsc();
        if (!g_rn_key)
        {
            char t[24];
            snprintf(t, sizeof(t), "station %u", to + 1u);
            radio_name_publish(t);
        }
    }
}
/* the window probe (owner 2026-12-05; VEH_SNAP_FLAG): the wheel's L3 in a vehicle writes one file per press,
 * VIVR_DIR ps5-veh-N.bin (N from 1 each game; unreadable pages zero), before and after rolling the windows with the
 * car menu, to find the window state (windows-re: the VehicleGlass pool, the vehicle's components). L3 then does not
 * reach the game (the dial's press is the horn). Read only, the hotas reader thread. Layout:
 *   0x00000 header: "VSNP3", then u64 V (HOTAS_VA_VEHICLE), E (the radio's vehicle, [RADIO_OBJ_VA]+0xF98), u32 E+0x9C
 *           handle, u32 the record's stride (u16s); at 0x40 u64 glass pool, base, u32 stride, count; at 0x100 the record
 *           (u16 a component type, 0xFFFF none); at 0x200 per type t < 64: u64 the element's address, u32 its size, u32
 *           where in this file its bytes start (0: none)
 *   0x01000 V's first 16 KiB      0x05000 E's first 16 KiB
 *   0x09000 the glass pool's per-element words (count u32)      0x0A000 its elements (count * stride, 32 KiB at most)
 *   0x12000 the components' elements whole (16 KiB each at most, 0x10-aligned, VEH_SNAP_SIZE in all) */
#define VEH_SNAP_SIZE 0x2a000u
#define VEH_GLASS_POOL_VA 0xd51bf08ull /* VehicleGlassComponentEntity's pool: 0x3C7FF30 stores it (0xF0 x 0x80) */
static void veh_snapshot(void)
{
    static unsigned s_n = 0;
    const uint64_t v = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + HOTAS_VA_VEHICLE);
    if (!v)
    {
        flog(WHEEL_LOG, "wheel: L3 -> vehicle snapshot: not in a vehicle\n");
        g_veh_snap_note = 0x80000000u | ((g_veh_snap_note + 1u) & 0xffffu);
        return;
    }
    char path[64];
    snprintf(path, sizeof(path), VIVR_DIR "ps5-veh-%u.bin", ++s_n);
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0777);
    if (fd < 0)
        return;
    static uint8_t buf[VEH_SNAP_SIZE]; /* the hotas reader thread alone */
    memset(buf, 0, sizeof(buf));
    unsigned ok = 0, comps = 0;
    auto grab = [&](uint64_t at, uint32_t off, uint32_t len) {
        for (uint32_t k = 0; at && k < len; k += 0x1000u) /* page by page: one unmapped page loses itself alone */
        {
            const uint32_t n = len - k < 0x1000u ? len - k : 0x1000u;
            ok += rp_rd(at + k, buf + off + k, n) ? 1u : 0u;
        }
    };
    const uint64_t ro = rp_q(GAME_BASE + RADIO_OBJ_VA), e = ro ? rp_q(ro + 0xf98) : 0;
    const uint32_t h = e ? rp_d(e + 0x9c) : 0u, stride = rp_d(GAME_BASE + RADIO_HANDLE_STRIDE_VA);
    const uint64_t tab = rp_q(GAME_BASE + RADIO_HANDLE_TAB_VA), pool = rp_q(GAME_BASE + RADIO_HANDLE_POOL_VA);
    const uint64_t gp = rp_q(GAME_BASE + VEH_GLASS_POOL_VA), gbase = gp ? rp_q(gp) : 0;
    const uint32_t gstride = gp ? rp_d(gp + 8) : 0u, gcount = gp ? rp_d(gp + 0xc) : 0u;
    memcpy(buf, "VSNP3", 5);
    memcpy(buf + 8, &v, 8);
    memcpy(buf + 0x10, &e, 8);
    memcpy(buf + 0x18, &h, 4);
    memcpy(buf + 0x1c, &stride, 4);
    memcpy(buf + 0x40, &gp, 8);
    memcpy(buf + 0x48, &gbase, 8);
    memcpy(buf + 0x50, &gstride, 4);
    memcpy(buf + 0x54, &gcount, 4);
    grab(v, 0x1000u, 0x4000u);
    grab(e, 0x5000u, 0x4000u);
    if (gp && gcount && gcount <= 0x400u)
        grab(rp_q(gp + 0x20), 0x9000u, gcount * 4u);
    if (gbase && gstride && gcount && (uint64_t)gstride * gcount <= 0x8000u)
        grab(gbase, 0xa000u, gstride * gcount);
    uint32_t at_file = 0x12000u;
    if (h && tab && pool && stride && stride <= 0x80u && rp_rd(tab + (uint64_t)(h & 0x1ffffu) * stride * 2u, buf + 0x100,
                                                                stride * 2u))
        for (uint32_t t = 0; t < stride && t < 64u; t++)
        {
            uint16_t slot;
            memcpy(&slot, buf + 0x100 + t * 2u, 2);
            const uint64_t cb = slot != 0xffffu ? rp_q(pool + t * 0x10u) : 0, cs = cb ? rp_q(pool + t * 0x10u + 8u) : 0;
            if (!cs || cs > 0x100000u)
                continue;
            const uint64_t at = cb + (uint64_t)slot * cs;
            const uint32_t len = cs < 0x4000u ? (uint32_t)cs : 0x4000u, size = (uint32_t)cs;
            memcpy(buf + 0x200 + t * 16u, &at, 8);
            memcpy(buf + 0x208 + t * 16u, &size, 4);
            if (at_file + len > VEH_SNAP_SIZE)
                continue; /* no room: its address and size only */
            memcpy(buf + 0x20c + t * 16u, &at_file, 4);
            grab(at, at_file, len);
            at_file += (len + 0xfu) & ~0xfu;
            comps++;
        }
    (void)!write(fd, buf, sizeof(buf));
    close(fd);
    g_veh_snap_note = s_n;
    flog(WHEEL_LOG,
         "wheel: L3 -> vehicle snapshot %u: %s - V %llx, E %llx (handle %x), %u components, glass pool %llx (%u x %#x), "
         "%u pages read\n",
         s_n, path, (unsigned long long)v, (unsigned long long)e, h, comps, (unsigned long long)gbase, gcount, gstride,
         ok);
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
