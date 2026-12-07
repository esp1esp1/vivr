/* sense.inc: PS VR2 Sense controllers, M0 diagnostics for a full VR mode (experiments X1 - X4), off unless
 * /data/vivr/ps5-fg-sense.
 *
 * The VR thread (sense_tick, once a refresh after the flip, VR running): opens both controllers for the foreground user
 * (libScePad types 3 = left, 4 = right; Ghost-VR's psvr2.c), registers each with the tracker next to the headset
 * (sceVrTracker2RegisterDevice 2 = left, 1 = right), reads their state every refresh and their poses once a second,
 * and logs to SENSE_LOG:
 *   X1 the open / register answers (0x80920008: libScePad refuses this process the Sense controllers);
 *   X2 GetResult per controller: tracked flag +0x4, position +0x60, quaternion +0x70, once a second;
 *   X3 the game's own DualSense read once a second (its answer, connected byte, reads), and with
 *      /data/vivr/ps5-fg-sense-fold too, the Sense buttons, sticks and triggers added to it (sense_apply);
 *   X4 the state's bytes whenever its buttons, touches or connection change (at most SENSE_DUMPS a launch).
 * Tracker calls stay on this thread (vr_head_publish's note: GetResult from GTA's threads raised late flips) and none
 * while head_direct has GTA's camera thread asking the tracker itself. Controllers stay open and registered for the
 * launch once opened (a diagnostic build: no unregister bound yet). */
#define SENSE_FLAG VIVR_DIR "ps5-fg-sense"
#define SENSE_FOLD_FLAG VIVR_DIR "ps5-fg-sense-fold"
#define SENSE_LOG VIVR_DIR "ps5-sense.txt"
#define SENSE_DUMPS 400u

extern "C" int32_t scePadVrControllerReadState(int32_t handle, void *data);

struct sense_snap
{
    uint64_t t;           /* tsc of the read; 0: none */
    bool ok[2];           /* connected and not held by the system */
    uint32_t buttons[2];  /* DualSense bit values, the top bit dropped */
    uint8_t stick[2][2];  /* x, y: 0 .. 255, 128 centred */
    uint8_t trig[2];      /* the controller's trigger, 0 .. 255 */
};
static sense_snap g_sense_s[2];
static uint32_t g_sense_seq = 0; /* the even / odd pair hotas.inc publishes with: g_sense_s[seq & 1] is stable */
static volatile bool g_sense_fold = false;
static volatile int32_t g_sense_ds_rc = 0;   /* the game's last scePadReadState answer */
static volatile uint8_t g_sense_ds_conn = 0; /* ... its ScePadData connected byte (+0x4c) */
static volatile uint32_t g_sense_ds_reads = 0, g_sense_folds = 0;

/* in two lines of 0x34 bytes: dlog cut a whole line short after 75 bytes (console 2026-12-07) */
static void sense_dump(int side, const uint8_t *st)
{
    for (int half = 0; half < 2; half++)
    {
        char hex[0x34 * 3 + 1];
        int at = 0;
        for (int i = half * 0x34; i < (half + 1) * 0x34; i++)
            at += snprintf(hex + at, sizeof(hex) - (size_t)at, "%02x%s", st[i], (i & 15) == 15 ? "|" : " ");
        dlog(SENSE_LOG, "state %s +%02x: %s\n", side ? "right" : "left", half * 0x34, hex);
    }
}

static void sense_tick(void)
{
    static bool s_on = false;
    static int32_t s_h[2] = {-1, -1}, s_open_rc[2] = {1, 1}, s_read_rc[2] = {1, 1};
    static bool s_reg[2] = {false, false};
    static uint64_t s_next_open = 0, s_next_log = 0;
    static uint32_t s_dumps = 0;
    alignas(16) static uint8_t s_last[2][0x68];
    const bool on = sw_on(SENSE_FLAG);
    g_sense_fold = on && sw_on(SENSE_FOLD_FLAG);
    if (on != s_on)
    {
        dlog(SENSE_LOG, "sense: %s, fold %s\n", on ? "on (ps5-fg-sense)" : "off", g_sense_fold ? "on" : "off");
        s_on = on;
    }
    if (!on)
        return;
    const uint64_t now = tsc();
    if (now >= s_next_open)
    { /* X1: open (again) what is not open, every 2 s */
        s_next_open = now + NS_TO_TSC(2000000000ull);
        int32_t user = -1;
        const int32_t urc = sceUserServiceGetForegroundUser(&user);
        for (int k = 0; k < 2; k++)
        {
            if (s_h[k] >= 0)
                continue;
            const int32_t type = k ? 4 : 3;
            int32_t h = scePadOpen(user, type, 0, nullptr);
            const int32_t orc = h;
            if ((uint32_t)h == 0x80920004u) /* already open: its handle */
                h = scePadGetHandle(user, type, 0);
            if (h != s_open_rc[k])
                dlog(SENSE_LOG, "%s: scePadOpen(user %#x (rc %#x), type %d) -> %#x, handle %#x\n", k ? "right" : "left",
                     (unsigned)user, (unsigned)urc, (int)type, (unsigned)orc, (unsigned)h);
            s_open_rc[k] = h;
            if (h < 0)
                continue;
            s_h[k] = h;
            s_read_rc[k] = 1;
            if (!g_vr_head_direct)
            { /* X2: next to the headset's RegisterDevice(0, hmd) */
                const int rrc = g_vr.trk_register(k ? 1 : 2, h);
                s_reg[k] = rrc == 0;
                dlog(SENSE_LOG, "%s: sceVrTracker2RegisterDevice(%d, %#x) -> %#x\n", k ? "right" : "left", k ? 1 : 2,
                     (unsigned)h, (unsigned)rrc);
            }
        }
    }
    sense_snap sn = {};
    sn.t = now;
    uint8_t touch[2] = {0, 0};
    alignas(16) uint8_t st[2][0x68];
    for (int k = 0; k < 2; k++)
    {
        memset(st[k], 0, sizeof(st[k]));
        if (s_h[k] < 0)
            continue;
        const int32_t rc = scePadVrControllerReadState(s_h[k], st[k]);
        if (rc != s_read_rc[k])
            dlog(SENSE_LOG, "%s: scePadVrControllerReadState(%#x) -> %#x\n", k ? "right" : "left", (unsigned)s_h[k],
                 (unsigned)rc);
        s_read_rc[k] = rc;
        if (rc != 0)
        {
            if ((uint32_t)rc == 0x80920003u) /* not a handle (any more): open again */
                s_h[k] = -1, s_open_rc[k] = 1, s_reg[k] = false;
            continue;
        }
        uint32_t b, tb;
        memcpy(&b, st[k], 4);
        memcpy(&tb, st[k] + 0x0c, 4);
        sn.ok[k] = (st[k][0x40] & 1u) && !(b & 0x80000000u);
        sn.buttons[k] = b & 0x7fffffffu;
        sn.stick[k][0] = st[k][4], sn.stick[k][1] = st[k][5];
        sn.trig[k] = st[k][8] > st[k][9] ? st[k][8] : st[k][9];
        touch[k] = tb != 0;
        /* X4: the whole state when its buttons, touches or connection change - not while the system holds it (room
         * setup, the PS button), which spent the whole allowance on touches before the game had them (2026-12-07) */
        if (s_dumps < SENSE_DUMPS && sn.ok[k] &&
            (memcmp(st[k], s_last[k], 4) != 0 || memcmp(st[k] + 0x0c, s_last[k] + 0x0c, 8) != 0 ||
             st[k][0x40] != s_last[k][0x40] || st[k][0x41] != s_last[k][0x41]))
        {
            s_dumps++;
            sense_dump(k, st[k]);
            if (s_dumps == SENSE_DUMPS)
                dlog(SENSE_LOG, "state dumps: %u, no more this launch\n", SENSE_DUMPS);
        }
        memcpy(s_last[k], st[k], sizeof(s_last[k]));
    }
    const uint32_t q = __atomic_load_n(&g_sense_seq, __ATOMIC_RELAXED) + 1u;
    g_sense_s[q & 1u] = sn;
    __atomic_store_n(&g_sense_seq, q, __ATOMIC_RELEASE);

    if (now < s_next_log)
        return;
    s_next_log = now + NS_TO_TSC(1000000000ull);
    /* X3: the game's DualSense read */
    dlog(SENSE_LOG, "DualSense: game reads %u, last answer %#x, connected %u; folds %u\n", (unsigned)g_sense_ds_reads,
         (unsigned)g_sense_ds_rc, (unsigned)g_sense_ds_conn, (unsigned)g_sense_folds);
    for (int k = 0; k < 2; k++)
    {
        if (s_h[k] < 0)
            continue;
        char pose[160] = "not registered";
        if (s_reg[k] && !g_vr_head_direct)
        { /* X2: the pose now, the head's param and result layout (vr_head_pose) */
            struct
            {
                uint32_t size;
                int32_t handle;
                uint32_t flags;
                uint32_t pad;
                uint64_t time;
                uint64_t reserved;
            } tp = {};
            tp.size = sizeof(tp);
            tp.handle = s_h[k];
            tp.time = sceKernelGetProcessTime();
            alignas(16) uint8_t tr[0x400];
            memset(tr, 0, sizeof(tr));
            const int trc = g_vr.trk_result(&tp, tr);
            uint32_t tracked;
            float f[7];
            memcpy(&tracked, tr + 0x04, 4);
            memcpy(f, tr + 0x60, 12);
            memcpy(f + 3, tr + 0x70, 16);
            snprintf(pose, sizeof(pose), "pose %#x tracked %u pos %.3f %.3f %.3f quat %.3f %.3f %.3f %.3f", (unsigned)trc,
                     (unsigned)tracked, (double)f[0], (double)f[1], (double)f[2], (double)f[3], (double)f[4], (double)f[5],
                     (double)f[6]);
        }
        dlog(SENSE_LOG, "%s %#x: %s, buttons %#x touch %u stick %u %u trigger %u | %s\n", k ? "right" : "left",
             (unsigned)s_h[k], sn.ok[k] ? "connected" : "not connected / held by the system", (unsigned)sn.buttons[k],
             (unsigned)touch[k], (unsigned)sn.stick[k][0], (unsigned)sn.stick[k][1], (unsigned)sn.trig[k], pose);
    }
}

/* the game's pad read (menu_pad_hook, first): X3's log of its answer, and with the fold switch the Sense controllers
 * added to the DualSense's data like hotas_apply - buttons added, a stick taken where the Sense's is pushed further,
 * the larger trigger - and the data marked connected. Memory only: no library calls on the game's thread */
static void sense_apply(int32_t rc, uint8_t *d)
{
    __atomic_add_fetch(&g_sense_ds_reads, 1u, __ATOMIC_RELAXED);
    g_sense_ds_rc = rc;
    if (rc != 0 || !d)
        return;
    g_sense_ds_conn = d[0x4c];
    if (!g_sense_fold)
        return;
    const uint32_t n = __atomic_load_n(&g_sense_seq, __ATOMIC_ACQUIRE);
    if (!n)
        return;
    const sense_snap s = g_sense_s[n & 1u];
    if (!s.t || TSC_NS(s.t, tsc()) > 200000000ull)
        return; /* none, or stale (VR stopped) */
    uint32_t b;
    memcpy(&b, d, 4);
    bool any = false;
    for (int k = 0; k < 2; k++)
    {
        if (!s.ok[k])
            continue;
        any = true;
        b |= s.buttons[k];
        uint8_t *const sd = d + (k ? 6 : 4); /* left: the left stick, right: the right stick */
        const auto off = [](uint8_t v) { return v > 128 ? v - 128 : 128 - v; };
        const int sense_off = off(s.stick[k][0]) > off(s.stick[k][1]) ? off(s.stick[k][0]) : off(s.stick[k][1]);
        const int own_off = off(sd[0]) > off(sd[1]) ? off(sd[0]) : off(sd[1]);
        if (sense_off > own_off)
            sd[0] = s.stick[k][0], sd[1] = s.stick[k][1];
        uint8_t &tr = d[k ? 9 : 8];
        tr = s.trig[k] > tr ? s.trig[k] : tr;
    }
    if (!any)
        return;
    memcpy(d, &b, 4);
    d[0x4c] = 1;
    __atomic_add_fetch(&g_sense_folds, 1u, __ATOMIC_RELAXED);
}
