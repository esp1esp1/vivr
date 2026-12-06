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
 * nothing replaces it. GTA's process cannot send one: libScePad refuses it output reports for the wheel's handle
 * (scePadOutputReport -> 0x80920101) and scePadSetProcessPrivilege -> -1 there. Open: TODO.md, driving wheel step 3.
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
/* force feedback (open - TODO.md, driving wheel step 3): the spring's command from inside the game. In GTA's process
 * scePadSetProcessPrivilege -> -1; asked while the launcher holds this process's authid and capabilities at the
 * debugger's it is granted (native/auto/wheel_ffb.inc): this writes "want", the launcher raises them and writes "go",
 * scePadSetProcessPrivilege runs here, and "want" goes when the call is over, which is the launcher's sign to put them
 * back. The reports are refused after it all the same (libScePad's own check on the handle's entry). While
 * /data/vivr/ps5-fg-wheel-ffb-test is there (its text the spring's strength in %, empty = 25, 0 = autocentre off)
 * the command is sent again at each strength change and every 30 s. Log /data/vivr/ps5-wheel-ffb.txt */
#define WHEEL_FFB_FLAG VIVR_DIR "ps5-fg-wheel-ffb-test"
#define WHEEL_FFB_LOG VIVR_DIR "ps5-wheel-ffb.txt"
#define WHEEL_FFB_WANT VIVR_DIR "ps5-fg-wheel-ffb-want"
#define WHEEL_FFB_GO VIVR_DIR "ps5-fg-wheel-ffb-go"
#define WHEEL_FFB_WAIT_NS 2500000000ull /* without a "go" by then: given up (the launcher puts the authid back after 4 s) */
#define WHEEL_FFB_RETRY_NS 10000000000ull
#define WHEEL_FFB_RESEND_NS 30000000000ull
extern "C" int32_t scePadOutputReport(int32_t handle, int32_t type, uint8_t *report, int32_t length);
extern "C" int32_t scePadSetProcessPrivilege(int32_t privilege);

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
/* each read of the special port (hotas.inc hotas_thread): d the pad data, c its device-class data, prc the parse's
 * result. Publishes a steering wheel's state; logs (WHEEL_LOG_FLAG) any special device that is not a flight stick.
 * true = a wheel (read at the fast rate) */
static bool wheel_take(int32_t h, const uint8_t *d, const uint8_t *c, int32_t prc)
{
    static bool s_was = false;
    static uint32_t s_lines = 0;
    static uint8_t s_last[0x28];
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
static bool wheel_ffb_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}
/* the switch's text: the strength in % (a leading number, none = 25, at most 100) */
static unsigned wheel_ffb_pct(void)
{
    char t[16] = {};
    const int fd = open(WHEEL_FFB_FLAG, O_RDONLY);
    if (fd < 0)
        return 25;
    const ssize_t n = read(fd, t, sizeof(t) - 1);
    close(fd);
    if (n <= 0 || t[0] < '0' || t[0] > '9')
        return 25;
    const unsigned long v = strtoul(t, nullptr, 10);
    return v > 100 ? 100u : (unsigned)v;
}
/* one 7-byte command swept across report types 0x00..0x13f (libScePad's own selector, not a report ID), each result code
 * logged as the ranges that share one: this shows where the type floor / ceiling is (the live code's range check takes
 * 0x50..0x12f) and whether the handle check (0x80920101) runs before the type-range check (0x80920104) - if every type
 * gives 0x80920101 the handle's entry is the sole blocker and the type is irrelevant. */
static void wheel_ffb_send(int32_t h, const uint8_t cmd[7], const char *what)
{
    uint8_t r[64];
    memset(r, 0, sizeof(r));
    memcpy(r, cmd, 7);
    int taken = 0;
    int32_t run_from = 0, prev = 0;
    bool have = false;
    for (int32_t t = 0; t <= 0x140; t++)
    {
        int32_t a = 0;
        if (t < 0x140)
        {
            a = scePadOutputReport(h, t, r, 7);
            taken += a >= 0;
        }
        if (!have) { run_from = t; prev = a; have = true; continue; }
        if (t == 0x140 || a != prev)
        {
            flog(WHEEL_FFB_LOG, "%s types %#x..%#x -> %#x\n", what, (unsigned)run_from, (unsigned)(t - 1), (unsigned)prev);
            run_from = t;
            prev = a;
        }
    }
    flog(WHEEL_FFB_LOG, "%s %02x %02x %02x %02x %02x: taken by %d of 0x140 types\n", what, cmd[0], cmd[1], cmd[2],
         cmd[3], cmd[4], taken);
}
/* hid-lg4ff lg4ff_set_autocenter_default: the spring at pct %, or autocentre off at 0 */
static void wheel_ffb_autocentre(int32_t h, unsigned pct)
{
    if (!pct)
    {
        static const uint8_t OFF[7] = {0xf5};
        wheel_ffb_send(h, OFF, "autocentre off");
        return;
    }
    const uint32_t mag = 65535u * pct / 100u;
    uint32_t a = mag <= 0xaaaau ? 0x0cu * mag : 0x0cu * 0xaaaau + 0x06u * (mag - 0xaaaau);
    const uint32_t b = mag <= 0xaaaau ? 0x80u * mag : 0x80u * 0xaaaau + 0xffu * (mag - 0xaaaau);
    a >>= 1; /* not a MOMO wheel */
    const uint8_t set[7] = {0xfe, 0x0d, (uint8_t)(a / 0xaaaau), (uint8_t)(a / 0xaaaau), (uint8_t)(b / 0xaaaau), 0, 0};
    static const uint8_t ACT[7] = {0x14};
    wheel_ffb_send(h, set, "autocentre set");
    wheel_ffb_send(h, ACT, "autocentre on");
}
/* libScePad 13.60 in the running game, 2026-12-06 (the live code; the export scePadOutputReport is a 12-byte forwarder
 * to the body): the 0x80920101 of scePadOutputReport is its own check before any driver call - the handle's entry,
 * found in its table (the wheel's special-port handle IS there), must have +0x10 in {0, 2, 16} and +0x20 non-zero. With
 * the game's authid at the debugger's the ask is granted (scePadSetProcessPrivilege -> 0) and the reports sent in that
 * window are refused all the same (c112q, c112r), so this check, not the driver, is what stops the wheel. Which of the
 * two fields fails was not read: a diagnostic that took &scePadOutputReport for the library's function read from a wrong
 * address and crashed the game (c112s) - the module's import is not the function's address in libScePad. Also open: the
 * live code's type range is 0x50..0x12f and every send so far used 0x30..0x4f. */
/* hotas.inc's reader thread, each loop: h the wheel's handle (-1 = none connected) */
static void wheel_ffb(int32_t h)
{
    static unsigned s_sent = 1000; /* the strength last sent, 1000 = none */
    static bool s_ok = false; /* the last send's window: the ask granted */
    static uint64_t s_last = 0, s_next = 0;
    if (!wheel_ffb_exists(WHEEL_FFB_FLAG))
    {
        s_sent = 1000, s_ok = false;
        return;
    }
    const unsigned pct = wheel_ffb_pct();
    uint64_t now = tsc();
    /* sent again at each strength change and every 30 s, each time in its own window */
    if (now < s_next)
        return;
    if (s_ok && pct == s_sent && TSC_NS(s_last, now) < WHEEL_FFB_RESEND_NS)
        return;
    s_next = now + NS_TO_TSC(WHEEL_FFB_RETRY_NS);
    (void)unlink(WHEEL_FFB_GO); /* one left by an earlier try */
    if (!wheel_ffb_exists(WHEEL_FFB_WANT))
    {
        const int fd = open(WHEEL_FFB_WANT, O_WRONLY | O_CREAT | O_TRUNC, 0777);
        if (fd >= 0)
            close(fd);
    }
    const uint64_t until = now + NS_TO_TSC(WHEEL_FFB_WAIT_NS);
    while (!wheel_ffb_exists(WHEEL_FFB_GO) && tsc() < until)
        usleep(50000);
    const bool go = wheel_ffb_exists(WHEEL_FFB_GO);
    const int32_t pr = go ? scePadSetProcessPrivilege(1) : -2;
    flog(WHEEL_FFB_LOG, "wheel %d: %s; scePadSetProcessPrivilege(1) -> %#x\n", (int)h,
         go ? "the launcher raised this process's authid (\"go\" seen)" : "no \"go\" from the launcher in 2.5 s",
         (unsigned)pr);
    if (go)
        wheel_ffb_autocentre(h, pct); /* inside the window: "want" stays until the reports are out */
    (void)unlink(WHEEL_FFB_GO);
    (void)unlink(WHEEL_FFB_WANT); /* the launcher puts the authid back now */
    s_ok = pr == 0, s_sent = pct, s_last = tsc();
    if (!s_ok)
        s_next = tsc() + NS_TO_TSC(WHEEL_FFB_RETRY_NS);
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
