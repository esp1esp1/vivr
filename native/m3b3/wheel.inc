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
#define WHEEL_PAD_STICK 40 /* the DualSense's left stick this far from centre (of 128) keeps its X (wheel_apply) */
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
/* the red dial and + / - (console 2026-12-05, c113g: the pad data's device-unique data, its last byte d[0x77] - 0x04
 * clockwise, 0x02 anticlockwise, 0x01 pressed, + 0x10, - 0x08; each dial click a short pulse, so a quick turn can fall
 * between reads). The dial steps the rumble (/data/vivr/ps5-fg-wheel-rumble) up / down, a press switches it off and
 * back to where it was; + / - step the spring (/data/vivr/ps5-fg-wheel-spring). The menu rows' values; the default
 * (no switch) 30 % / 20 %, the launcher's. The launcher shows a new level on the RPM lights (native/auto/wheel_usb.inc) */
#define WHEEL_RUMBLE_FLAG VIVR_DIR "ps5-fg-wheel-rumble"
#define WHEEL_SPRING_FLAG VIVR_DIR "ps5-fg-wheel-spring"
/* the last step played, for wheel_take's log (no file writes on the game's thread): count << 16 | next << 15 | strip
 * seen << 14 | ms held before it (capped) */
static volatile uint32_t g_wheel_radio_note = 0;
struct wheel_steps
{
    const char *path, *name;
    float v[7];
    int dflt; /* the step with no switch */
};
static const wheel_steps WHEEL_RUMBLE = {WHEEL_RUMBLE_FLAG, "rumble", {0, 10, 20, 30, 50, 75, 100}, 3};
static const wheel_steps WHEEL_SPRING = {WHEEL_SPRING_FLAG, "spring", {0, 10, 20, 25, 35, 50, 100}, 2};
/* a strength one step up (dir 1), down (-1), or off / back (0: back = *back, the step it was switched off at) */
static void wheel_step(const wheel_steps &w, int dir, int *back, const char *why)
{
    char t[SW_TEXT_MAX];
    const int n = sw_text(w.path, t, sizeof(t));
    const float cur = n > 0 ? strtof(t, nullptr) : w.v[w.dflt];
    int i = 0; /* the first step at or above the strength now */
    while (i < 6 && w.v[i] < cur - 0.5f)
        i++;
    int j;
    if (dir > 0)
        j = w.v[i] > cur + 0.5f ? i : i < 6 ? i + 1 : 6; /* between two steps: up to the next one */
    else if (dir < 0)
        j = i > 0 ? i - 1 : 0;
    else if (i > 0)
        *back = i, j = 0;
    else
        j = *back > 0 ? *back : w.dflt;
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
    static int s_back = -1;
    const uint8_t rise = (uint8_t)(b & ~s_prev);
    s_prev = b;
    if (rise & 0x04u)
        wheel_step(WHEEL_RUMBLE, 1, &s_back, "red dial clockwise");
    else if (rise & 0x02u)
        wheel_step(WHEEL_RUMBLE, -1, &s_back, "red dial anticlockwise");
    else if (rise & 0x01u)
        wheel_step(WHEEL_RUMBLE, 0, &s_back, "red dial pressed");
    int unused = -1;
    if (rise & 0x10u)
        wheel_step(WHEEL_SPRING, 1, &unused, "+");
    else if (rise & 0x08u)
        wheel_step(WHEEL_SPRING, -1, &unused, "-");
    static uint32_t s_note = 0;
    const uint32_t note = g_wheel_radio_note;
    if (note != s_note)
    {
        s_note = note;
        flog(WHEEL_LOG, "wheel: paddle -> radio %s (strip %s after %u ms)\n", note & 0x8000u ? "next" : "previous",
             note & 0x4000u ? "up" : "assumed", note & 0x3fffu);
    }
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
/* the paddles change the radio station (owner 2026-12-05: "swap radio stations with the back paddles"). A G29 has no
 * L1 / R1 on its face: its paddles report as L1 (0x400, left) and R1 (0x800, right), which in a car would draw the
 * sidearm and shoot. GTA VI has no direct station button: holding D-pad left opens the radio strip, L1 / R1 step through
 * it (leonidahub.org GTA 6 car controls, 2026-11-25; VI-Patch vipatch.c: "the wheel's own L1 / R1 change station" -
 * its other ways, writing the wheel's event queue or the emitter's next station, write game memory). So each paddle
 * click queues a step and this plays it: D-pad left (0x80) held until the strip is up - GTA's slow-time flag (byte
 * 0xadb71ac bit 2; VI-Patch: also up for the weapon wheel and slow-motion abilities, so only a rise after D-pad left
 * went down counts) or WHEEL_RADIO_OPEN_NS at most - then R1 (right paddle, next) or L1 (left, previous)
 * WHEEL_RADIO_TAP_NS down and as long up per step, D-pad left let go WHEEL_RADIO_IDLE_NS after the last. The game's pad
 * thread only */
#define WHEEL_RADIO_FLAG_VA 0xadb71acull
#define WHEEL_RADIO_OPEN_NS 800000000ull
#define WHEEL_RADIO_TAP_NS 100000000ull
#define WHEEL_RADIO_IDLE_NS 600000000ull
static uint32_t wheel_radio(uint32_t wb, uint64_t now)
{
    static uint32_t s_prev = 0;
    static int s_steps = 0;         /* queued: + next, - previous */
    static uint64_t s_held = 0;     /* when D-pad left went down, 0 = up */
    static bool s_flag0 = false;    /* the slow-time flag was up already then */
    static uint64_t s_tap = 0;      /* when the current tap went down, 0 = none */
    static uint64_t s_last = 0;     /* when the last tap ended */
    static uint32_t s_tap_bit = 0;
    const uint32_t rise = wb & ~s_prev & 0xc00u;
    s_prev = wb;
    if (rise & 0x800u)
        s_steps++;
    if (rise & 0x400u)
        s_steps--;
    if (!s_steps && !s_held)
        return 0;
    const bool flag = (*(volatile uint8_t *)(uintptr_t)(GAME_BASE + WHEEL_RADIO_FLAG_VA) & 4u) != 0u;
    if (!s_held)
        s_held = now, s_last = now, s_flag0 = flag;
    else if (!flag)
        s_flag0 = false; /* down since: its next rise is the strip */
    uint32_t out = 0x80u; /* D-pad left */
    if (s_tap)
    {
        if (TSC_NS(s_tap, now) < WHEEL_RADIO_TAP_NS)
            out |= s_tap_bit;
        else if (TSC_NS(s_tap, now) >= 2 * WHEEL_RADIO_TAP_NS)
            s_tap = 0, s_last = now; /* down and up done */
    }
    else if (s_steps)
    {
        const bool timed_out = TSC_NS(s_held, now) >= WHEEL_RADIO_OPEN_NS;
        if ((flag && !s_flag0) || timed_out)
        {
            s_tap_bit = s_steps > 0 ? 0x800u : 0x400u;
            s_steps += s_steps > 0 ? -1 : 1;
            s_tap = now;
            out |= s_tap_bit;
            const uint64_t ms = TSC_NS(s_held, now) / 1000000ull;
            g_wheel_radio_note = ((g_wheel_radio_note >> 16) + 1u) << 16 | (s_tap_bit == 0x800u ? 1u << 15 : 0u) |
                                 (flag && !s_flag0 ? 1u << 14 : 0u) | (uint32_t)(ms > 0x3fff ? 0x3fff : ms);
        }
    }
    else if (TSC_NS(s_last, now) >= WHEEL_RADIO_IDLE_NS)
    {
        s_held = 0;
        return 0; /* let go: the station picked */
    }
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
    /* not L2 / R2 (the pedals' below), L1 / R1 (the paddles: wheel_radio) nor bit 31, "intercepted": set on every G29
     * report after its PS button was pressed (console 2026-12-06); in the DualSense's data it would make the game drop
     * the pad's input */
    b |= s.buttons & ~(0x300u | 0xc00u | 0x80000000u);
    b |= wheel_radio(s.buttons, now);
    /* the angle: the float, or (none there) the raw position over the wheel's full rotation */
    float ang = s.angle;
    if (!(ang == ang) || fabsf(ang) > 1800.0f || (ang == 0.0f && (s.raw < 32000u || s.raw > 33536u)))
        ang = ((float)s.raw - 32768.0f) / 32768.0f * 0.5f * (float)(g_wheel_max_deg ? g_wheel_max_deg : 900u);
    const float u = fmaxf(-1.0f, fminf(1.0f, ang / (0.5f * g_wheel_range)));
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
/* the radio probe (owner 2026-12-05: can the station change without the radio strip?), /data/vivr/ps5-fg-radio-log ->
 * /data/vivr/ps5-radio.txt. Read only, from the hotas reader thread (hotas_thread), 4 times a second; every address
 * checked mapped and readable first (sceKernelQueryMemoryProtection, dcbprobe.inc). Fields from VI-Patch (vipatch.c,
 * radio/custom/radiocustom.c, live-confirmed there on 01.002.001): the radio object [eboot+0xDCEC6C0] - +0x40 the
 * station list (its first +0x964 entries the wheel's), +0x840 the list's length, +0xF68 the station playing, +0xF90 the
 * playing emitter, +0xF98 the player's vehicle (0 on foot), byte +0x1008 the radio on; the vehicle's radio emitter in
 * the hash map at +0xFA8 (bucket count) / +0xFB0 (buckets of 0x110: 16 control bytes, 16 {key, emitter}), key
 * [[[eboot+0xDCDBCB0]+0x20]+0x60] - its +0x1C0 station, +0x1D0 next station, +0x200 on / off request, byte +0x3D7 on.
 * Logs the wheel's stations once, then a line on each change (with both objects' bytes around those fields) and every
 * 10 s; the paddles' steps (wheel_radio) are counted in each line */
#define RADIO_LOG_FLAG VIVR_DIR "ps5-fg-radio-log"
#define RADIO_LOG VIVR_DIR "ps5-radio.txt"
#define RADIO_OBJ_VA 0xdcec6c0ull
#define RADIO_PED_VA 0xdcdbcb0ull
static bool rp_rd(uint64_t p, void *out, size_t n)
{
    if (!sceKernelQueryMemoryProtection || p < 0x10000ull || p >= 0x0000800000000000ull || !n || n > 0x1000)
        return false;
    void *s = nullptr, *e = nullptr;
    uint32_t prot = 0;
    if (sceKernelQueryMemoryProtection((void *)(uintptr_t)p, &s, &e, &prot) != 0 || !(prot & 1u) ||
        p < (uint64_t)(uintptr_t)s || p + n > (uint64_t)(uintptr_t)e)
        return false;
    memcpy(out, (const void *)(uintptr_t)p, n);
    return true;
}
static uint64_t rp_q(uint64_t p)
{
    uint64_t v = 0;
    return rp_rd(p, &v, 8) ? v : 0;
}
static uint64_t rp_emitter(uint64_t ro)
{
    const uint64_t g = rp_q(GAME_BASE + RADIO_PED_VA), v = g ? rp_q(g + 0x20) : 0, key = v ? rp_q(v + 0x60) : 0;
    uint32_t n = 0;
    const uint64_t tb = rp_q(ro + 0xfb0);
    if (!key || !rp_rd(ro + 0xfa8, &n, 4) || !n || !tb || (n & (n - 1u)) || n > 4096u)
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
static int rp_index(const uint64_t *st, uint32_t n, uint64_t p)
{
    for (uint32_t i = 0; i < n; i++)
        if (p && st[i] == p)
            return (int)i;
    return -1;
}
static void radio_probe(void)
{
    if (!sw_on(RADIO_LOG_FLAG))
        return;
    static uint64_t s_t = 0, s_t0 = 0, s_beat = 0, s_list0 = 0;
    static uint32_t s_lines = 0, s_wheel = 0;
    static uint64_t s_key[10];
    const uint64_t now = tsc();
    if ((s_t && TSC_NS(s_t, now) < 250000000ull) || s_lines > 20000u)
        return;
    s_t = now;
    if (!s_t0)
        s_t0 = now;
    const unsigned ms = (unsigned)(TSC_NS(s_t0, now) / 1000000ull);
    const uint64_t ro = rp_q(GAME_BASE + RADIO_OBJ_VA);
    uint32_t wheel = 0, count = 0, x970 = 0;
    uint64_t st[64];
    if (!ro || !rp_rd(ro + 0x964, &wheel, 4) || !rp_rd(ro + 0x840, &count, 4) || wheel < 2u || wheel > 64u ||
        !rp_rd(ro + 0x40, st, wheel * 8u))
    {
        if (!s_beat || TSC_NS(s_beat, now) > 10000000000ull)
            s_beat = now, s_lines++, flog(RADIO_LOG, "%7u ms: radio object %llx: no station list\n", ms, (unsigned long long)ro);
        return;
    }
    (void)rp_rd(ro + 0x970, &x970, 4);
    if (wheel != s_wheel || st[0] != s_list0)
    { /* the wheel's stations: pointer, u16 at +8 (VI-Patch's station id), the first 0x20 bytes */
        s_wheel = wheel, s_list0 = st[0];
        flog(RADIO_LOG, "%7u ms: radio object %llx, %u stations, %u in the wheel:\n", ms, (unsigned long long)ro, count,
             wheel);
        for (uint32_t i = 0; i < wheel; i++)
        {
            uint8_t a[0x20] = {};
            char hx[0x20 * 2 + 3]; /* hotas_hex keeps 3 spare */
            const bool ok = rp_rd(st[i], a, sizeof(a));
            hotas_hex(hx, sizeof(hx), a, sizeof(a));
            uint16_t id;
            memcpy(&id, a + 8, 2);
            flog(RADIO_LOG, "  [%2u] %llx id %5u | %s\n", i, (unsigned long long)st[i], ok ? id : 0u, ok ? hx : "-");
            s_lines++;
        }
    }
    uint64_t veh = 0, cur = 0, f90 = 0, est = 0, enx = 0;
    uint8_t on = 0, eon = 0;
    uint32_t ereq = 0;
    (void)rp_rd(ro + 0xf98, &veh, 8);
    (void)rp_rd(ro + 0xf68, &cur, 8);
    (void)rp_rd(ro + 0xf90, &f90, 8);
    (void)rp_rd(ro + 0x1008, &on, 1);
    const uint64_t em = rp_emitter(ro);
    if (em)
    {
        (void)rp_rd(em + 0x1c0, &est, 8);
        (void)rp_rd(em + 0x1d0, &enx, 8);
        (void)rp_rd(em + 0x200, &ereq, 4);
        (void)rp_rd(em + 0x3d7, &eon, 1);
    }
    const uint8_t flag = *(volatile uint8_t *)(uintptr_t)(GAME_BASE + WHEEL_RADIO_FLAG_VA);
    const uint32_t taps = g_wheel_radio_note >> 16;
    const uint64_t key[10] = {veh, cur, f90, on, em, est, enx, ereq, eon, (uint64_t)(flag & 4u) << 32 | taps};
    const bool changed = memcmp(key, s_key, sizeof(key)) != 0;
    if (!changed && s_beat && TSC_NS(s_beat, now) < 10000000000ull)
        return;
    memcpy(s_key, key, sizeof(key));
    s_beat = now;
    flog(RADIO_LOG,
         "%7u ms: %s | vehicle %llx | playing %llx [%d] on %u emitter %llx | emitter %llx: station %llx [%d] next %llx "
         "[%d] request %u on %u | +0x970 %u | strip flag %u | paddle steps %u\n",
         ms, changed ? "change" : "same  ", (unsigned long long)veh, (unsigned long long)cur, rp_index(st, wheel, cur), on,
         (unsigned long long)f90, (unsigned long long)em, (unsigned long long)est, rp_index(st, wheel, est),
         (unsigned long long)enx, rp_index(st, wheel, enx), ereq, eon, x970, (flag >> 2) & 1u, taps);
    s_lines++;
    if (changed)
    { /* the bytes around the fields: radio object +0xF40..+0x1020, the emitter +0x1A0..+0x220 and +0x3C0..+0x3E0 */
        uint8_t a[0xe0];
        char hx[0xe0 * 2 + 3];
        if (rp_rd(ro + 0xf40, a, sizeof(a)))
            hotas_hex(hx, sizeof(hx), a, sizeof(a)), flog(RADIO_LOG, "    object +f40: %s\n", hx);
        if (em && rp_rd(em + 0x1a0, a, 0x80))
            hotas_hex(hx, sizeof(hx), a, 0x80), flog(RADIO_LOG, "    emitter +1a0: %s\n", hx);
        if (em && rp_rd(em + 0x3c0, a, 0x20))
            hotas_hex(hx, sizeof(hx), a, 0x20), flog(RADIO_LOG, "    emitter +3c0: %s\n", hx);
        s_lines += 3;
    }
}
