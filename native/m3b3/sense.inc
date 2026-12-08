/* sense.inc: PS VR2 Sense controllers in VR (M1), on unless /data/vivr/ps5-fg-sense-off.
 *
 * The VR thread (sense_tick, once a refresh after the flip, VR running): opens both controllers for the foreground user
 * (libScePad types 3 = left, 4 = right; Ghost-VR's psvr2.c), registers each with the tracker next to the headset
 * (sceVrTracker2RegisterDevice 2 = left, 1 = right; their poses come with the hands), reads their state every refresh
 * and publishes it. The game's pad read (sense_apply, first in menu_pad_hook) adds it to the DualSense's data, so the
 * Sense controllers play the game, the menu and Options' recentre alongside the DualSense (console 2026-12-07: with the
 * DualSense switched off mid-game the game keeps reading - answer 0, connected 0 - with no pause or disconnect screen;
 * it cannot be started without one).
 *
 * The Sense controllers have no D-pad, touchpad or PS button the game sees, so:
 *   L3 + R3 held together: the right stick is the D-pad, and the hold is the touchpad - let go soon with no tilt, the
 *     game gets a touchpad tap (the map); held MENU_TP_HOLD_NS, VIVR's menu opens or shuts (menu_pad_hook's own
 *     touchpad handling). L3 / R3 themselves do not reach the game until both are let go.
 *   the menu open: either stick moves through it as the D-pad.
 *   on foot: the right stick's x is a snap turn (vr.inc vr_snap_step, VR_SNAP_FLAG degrees a step), its y the game's.
 * L2 / R2 are the analog triggers' (on past 55 %, off under 40 %, PS5XR's): the controllers' own bits trip on a light
 * touch. A controller the system holds (top bit: room setup, the PS button's menus) adds nothing.
 *
 * /data/vivr/ps5-fg-sense-log: SENSE_LOG once a second (the game's own read, each controller's state and pose) and the
 * state's bytes whenever its buttons, touches or connection change (at most SENSE_DUMPS a launch). Tracker calls stay
 * on this thread (vr_head_publish's note: GetResult from GTA's threads raised late flips) and none while head_direct
 * has GTA's camera thread asking the tracker itself. Controllers stay open and registered for the launch once opened
 * (no unregister bound yet). */
#define SENSE_OFF_FLAG VIVR_DIR "ps5-fg-sense-off"
#define SENSE_LOG_FLAG VIVR_DIR "ps5-fg-sense-log"
#define SENSE_LOG VIVR_DIR "ps5-sense.txt"
#define SENSE_DUMPS 400u
#define SB_L2 0x100u
#define SB_R2 0x200u
#define SB_L3 0x2u
#define SB_R3 0x4u
#define SB_UP 0x10u
#define SB_RIGHT 0x20u
#define SB_DOWN 0x40u
#define SB_LEFT 0x80u
#define SB_TOUCHPAD 0x100000u
#define SENSE_TRIG_ON 140u  /* 55 % */
#define SENSE_TRIG_OFF 102u /* 40 % */
#define SENSE_DPAD_TILT 64  /* of 128: a stick past this is a D-pad press */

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
static volatile bool g_sense_on = false, g_sense_log = false;
static volatile bool g_sense_tp_cancel = false; /* this read: the layer's touchpad hold is not a tap (menu_pad_hook) */
static volatile int32_t g_sense_ds_rc = 0;      /* the game's last scePadReadState answer */
static volatile uint8_t g_sense_ds_conn = 0;    /* ... its ScePadData connected byte (+0x4c) */
static volatile uint32_t g_sense_ds_reads = 0, g_sense_folds = 0;

/* the controllers' poses (M3), asked of the tracker every refresh for the time the head's render pose is predicted for
 * (vr_head_publish's VR_RENDER_AHEAD_US), kept SENSE_POSE_RING deep: each eye pair takes the pose of its own display
 * time from them (vr_record_pair -> sense_hands_fill), so the controllers move every refresh, not every game frame */
#define SENSE_HANDS_OFF_FLAG VIVR_DIR "ps5-fg-sense-hands-off"
#define SENSE_POSE_RING 16u
struct sense_pose_snap
{
    uint64_t t;  /* tsc of the reads; 0: none */
    uint64_t at; /* the process time (us) the poses are for */
    bool ok[2];  /* tracked */
    float pos[2][3], quat[2][4];
};
static sense_pose_snap g_sense_p[SENSE_POSE_RING];
static uint32_t g_sense_pseq = 0; /* the newest is g_sense_p[g_sense_pseq % SENSE_POSE_RING]; 0: none yet */
static volatile bool g_sense_hands = true; /* not SENSE_HANDS_OFF_FLAG */
/* sceVrTracker2GetResult for handle h at process time time_us (the head's param and result layout, vr_head_pose):
 * its answer; *tracked its +0x4 */
static int sense_pose(int32_t h, uint64_t time_us, uint32_t *tracked, float pos[3], float quat[4])
{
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
    tp.handle = h;
    tp.time = time_us;
    alignas(16) uint8_t tr[0x400];
    memset(tr, 0, sizeof(tr));
    const int trc = g_vr.trk_result(&tp, tr);
    memcpy(tracked, tr + 0x04, 4);
    memcpy(pos, tr + 0x60, 12);
    memcpy(quat, tr + 0x70, 16);
    return trc;
}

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
    static int32_t s_h[2] = {-1, -1}, s_open_rc[2] = {1, 1}, s_read_rc[2] = {1, 1};
    static bool s_reg[2] = {false, false};
    static uint64_t s_next_open = 0, s_next_log = 0;
    static uint32_t s_dumps = 0;
    alignas(16) static uint8_t s_last[2][0x68];
    const bool on = !sw_on(SENSE_OFF_FLAG);
    if (on != g_sense_on)
        flog(VR_LOG, "sense: the Sense controllers %s\n", on ? "on" : "off (ps5-fg-sense-off)");
    g_sense_on = on;
    g_sense_log = on && sw_on(SENSE_LOG_FLAG);
    if (!on)
        return;
    const uint64_t now = tsc();
    if (now >= s_next_open)
    { /* open (again) what is not open, every 2 s: a controller switched on later is taken then */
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
                flog(VR_LOG, "sense: %s scePadOpen(user %#x (rc %#x), type %d) -> %#x, handle %#x\n",
                     k ? "right" : "left", (unsigned)user, (unsigned)urc, (int)type, (unsigned)orc, (unsigned)h);
            s_open_rc[k] = h;
            if (h < 0)
                continue;
            s_h[k] = h;
            s_read_rc[k] = 1;
            if (!g_vr_head_direct)
            { /* next to the headset's RegisterDevice(0, hmd) */
                const int rrc = g_vr.trk_register(k ? 1 : 2, h);
                s_reg[k] = rrc == 0;
                flog(VR_LOG, "sense: %s sceVrTracker2RegisterDevice(%d, %#x) -> %#x\n", k ? "right" : "left", k ? 1 : 2,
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
            flog(VR_LOG, "sense: %s scePadVrControllerReadState(%#x) -> %#x\n", k ? "right" : "left", (unsigned)s_h[k],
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
        /* the whole state when its buttons, touches or connection change - not while the system holds it (room
         * setup, the PS button), which spent the whole allowance on touches before the game had them (2026-12-07) */
        if (g_sense_log && s_dumps < SENSE_DUMPS && sn.ok[k] &&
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
    g_sense_hands = !sw_on(SENSE_HANDS_OFF_FLAG);
    if (g_sense_hands && !g_vr_head_direct)
    { /* the poses, for the render pose's time */
        sense_pose_snap ps = {};
        ps.t = now;
        const uint64_t at = sceKernelGetProcessTime() + VR_RENDER_AHEAD_US;
        ps.at = at;
        for (int k = 0; k < 2; k++)
        {
            uint32_t tracked = 0;
            if (s_reg[k] && sn.ok[k] && sense_pose(s_h[k], at, &tracked, ps.pos[k], ps.quat[k]) == 0 && tracked)
            {
                float *const qk = ps.quat[k];
                const float l = sqrtf(qk[0] * qk[0] + qk[1] * qk[1] + qk[2] * qk[2] + qk[3] * qk[3]);
                if (l > 0.5f)
                {
                    for (int i = 0; i < 4; i++)
                        qk[i] /= l;
                    ps.ok[k] = true;
                }
            }
        }
        const uint32_t pq = __atomic_load_n(&g_sense_pseq, __ATOMIC_RELAXED) + 1u;
        g_sense_p[pq % SENSE_POSE_RING] = ps;
        __atomic_store_n(&g_sense_pseq, pq, __ATOMIC_RELEASE);
    }

    if (!g_sense_log || now < s_next_log)
        return;
    s_next_log = now + NS_TO_TSC(1000000000ull);
    dlog(SENSE_LOG, "DualSense: game reads %u, last answer %#x, connected %u; folds %u\n", (unsigned)g_sense_ds_reads,
         (unsigned)g_sense_ds_rc, (unsigned)g_sense_ds_conn, (unsigned)g_sense_folds);
    for (int k = 0; k < 2; k++)
    {
        if (s_h[k] < 0)
            continue;
        char pose[160] = "not registered";
        if (s_reg[k] && !g_vr_head_direct)
        { /* the pose now */
            uint32_t tracked = 0;
            float f[7];
            const int trc = sense_pose(s_h[k], sceKernelGetProcessTime(), &tracked, f, f + 3);
            snprintf(pose, sizeof(pose), "pose %#x tracked %u pos %.3f %.3f %.3f quat %.3f %.3f %.3f %.3f", (unsigned)trc,
                     (unsigned)tracked, (double)f[0], (double)f[1], (double)f[2], (double)f[3], (double)f[4], (double)f[5],
                     (double)f[6]);
        }
        dlog(SENSE_LOG, "%s %#x: %s, buttons %#x touch %u stick %u %u trigger %u | %s\n", k ? "right" : "left",
             (unsigned)s_h[k], sn.ok[k] ? "connected" : "not connected / held by the system", (unsigned)sn.buttons[k],
             (unsigned)touch[k], (unsigned)sn.stick[k][0], (unsigned)sn.stick[k][1], (unsigned)sn.trig[k], pose);
    }
}

/* a stick as a D-pad press: the axis pushed furthest, past SENSE_DPAD_TILT; 0 when neither is */
static uint32_t sense_dpad(uint8_t x, uint8_t y)
{
    const int dx = (int)x - 128, dy = (int)y - 128; /* y down */
    const int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
    if (ax < SENSE_DPAD_TILT && ay < SENSE_DPAD_TILT)
        return 0;
    if (ax >= ay)
        return dx < 0 ? SB_LEFT : SB_RIGHT;
    return dy < 0 ? SB_UP : SB_DOWN;
}

/* the game's pad read (menu_pad_hook, first, before its own buttons are read): the Sense controllers added to the
 * DualSense's data like hotas_apply - buttons added, a stick taken where the Sense's is pushed further, the larger
 * trigger - and the data marked connected; the L3 + R3 layer and the menu's D-pad (above). Memory only: no library
 * calls on the game's thread */
static void sense_apply(int32_t rc, uint8_t *d, bool menu_open)
{
    static bool s_layer = false, s_tilted = false, s_trig[2] = {false, false};
    __atomic_add_fetch(&g_sense_ds_reads, 1u, __ATOMIC_RELAXED);
    g_sense_ds_rc = rc;
    g_sense_tp_cancel = false;
    if (rc != 0 || !d)
        return;
    g_sense_ds_conn = d[0x4c];
    const uint32_t n = __atomic_load_n(&g_sense_seq, __ATOMIC_ACQUIRE);
    const sense_snap s = n ? g_sense_s[n & 1u] : sense_snap{};
    if (!g_sense_on || !s.t || TSC_NS(s.t, tsc()) > 200000000ull || (!s.ok[0] && !s.ok[1]))
    { /* off, none, stale (VR stopped), or both held by the system / switched off */
        s_layer = false, s_trig[0] = s_trig[1] = false;
        return;
    }
    uint32_t sb = 0;
    for (int k = 0; k < 2; k++)
    {
        if (!s.ok[k])
        {
            s_trig[k] = false;
            continue;
        }
        sb |= s.buttons[k] & ~(SB_L2 | SB_R2);
        s_trig[k] = s_trig[k] ? s.trig[k] > SENSE_TRIG_OFF : s.trig[k] > SENSE_TRIG_ON;
        if (s_trig[k])
            sb |= k ? SB_R2 : SB_L2;
    }
    const bool l3 = s.ok[0] && (s.buttons[0] & SB_L3), r3 = s.ok[1] && (s.buttons[1] & SB_R3);
    if (!s_layer && l3 && r3)
        s_layer = true, s_tilted = false;
    else if (s_layer && !l3 && !r3)
        s_layer = false;
    bool right_stick = true;
    if (s_layer)
    {
        sb &= ~(SB_L3 | SB_R3);
        right_stick = false;
        const uint32_t dp = s.ok[1] ? sense_dpad(s.stick[1][0], s.stick[1][1]) : 0u;
        sb |= dp;
        /* the touchpad while untilted; the read the stick first tilts it stays down once more, marked not a tap
         * (menu_pad_hook counts it as a chord), so using the D-pad never opens the map */
        const bool first_tilt = dp && !s_tilted;
        s_tilted = s_tilted || dp;
        if (!s_tilted || first_tilt)
            sb |= SB_TOUCHPAD;
        g_sense_tp_cancel = first_tilt;
    }
    else if (menu_open)
    { /* the menu reads the D-pad only */
        for (int k = 0; k < 2; k++)
            if (s.ok[k])
                sb |= sense_dpad(s.stick[k][0], s.stick[k][1]);
    }
    /* SNAP TURN (vr.inc vr_snap_step): on foot, the menu shut, not flying, the right stick's x past 95 of 128 asks for
     * one step and must come back under 45 before the next (GTAVXR's thresholds); its y still goes to the game. In a
     * vehicle, the menu or the fly it is the game's right stick as before */
    static bool s_snap_armed = true;
    const bool snap = right_stick && s.ok[1] && g_vr_snap_deg > 0.0f && !menu_open && !vr_seated() && !g_vr_cf_flying;
    if (snap)
    {
        const int dx = (int)s.stick[1][0] - 128;
        if (s_snap_armed && (dx > 95 || dx < -95))
        {
            g_vr_snap_req_tsc = tsc();
            __atomic_store_n(&g_vr_snap_req, dx < 0 ? 1 : -1, __ATOMIC_RELEASE); /* + = left */
            s_snap_armed = false;
        }
        else if (!s_snap_armed && dx < 45 && dx > -45)
            s_snap_armed = true;
    }
    else
        s_snap_armed = true;
    uint32_t b;
    memcpy(&b, d, 4);
    b |= sb;
    const auto off = [](uint8_t v) { return v > 128 ? v - 128 : 128 - v; };
    for (int k = 0; k < 2; k++)
    {
        if (!s.ok[k] || (k && !right_stick))
            continue;
        uint8_t *const sd = d + (k ? 6 : 4); /* left: the left stick, right: the right stick */
        if (k && snap)
        { /* the snap has the x: the y alone, where the Sense's is pushed further */
            if (off(s.stick[1][1]) > off(sd[1]))
                sd[1] = s.stick[1][1];
            continue;
        }
        const int sense_off = off(s.stick[k][0]) > off(s.stick[k][1]) ? off(s.stick[k][0]) : off(s.stick[k][1]);
        const int own_off = off(sd[0]) > off(sd[1]) ? off(sd[0]) : off(sd[1]);
        if (sense_off > own_off)
            sd[0] = s.stick[k][0], sd[1] = s.stick[k][1];
    }
    for (int k = 0; k < 2; k++)
        if (s.ok[k])
        {
            uint8_t &tr = d[k ? 9 : 8];
            tr = s.trig[k] > tr ? s.trig[k] : tr;
        }
    memcpy(d, &b, 4);
    d[0x4c] = 1;
    __atomic_add_fetch(&g_sense_folds, 1u, __ATOMIC_RELAXED);
}

/* v turned by the unit quaternion q (xyzw) */
static void sense_qrot(const float q[4], const float v[3], float o[3])
{
    const float tx = 2.0f * (q[1] * v[2] - q[2] * v[1]), ty = 2.0f * (q[2] * v[0] - q[0] * v[2]),
                tz = 2.0f * (q[0] * v[1] - q[1] * v[0]);
    o[0] = v[0] + q[3] * tx + (q[1] * tz - q[2] * ty);
    o[1] = v[1] + q[3] * ty + (q[2] * tx - q[0] * tz);
    o[2] = v[2] + q[3] * tz + (q[0] * ty - q[1] * tx);
}
/* M3a: the pair's hands slot (vr.inc vr_record_pair; vrstereo.comp hands_at) - each tracked controller as a sphere
 * (SENSE_BALL_R) at its pose and a pointer (SENSE_POINTER_M long) along its own -z tipped SENSE_POINTER_DOWN, in the
 * frame of the head pose this pair is drawn from: x = R_render^T (p - p_render). Hmd2 then turns them with the
 * picture, so they stay where the controllers are. The poses are those for at_us (process time), between the two
 * ring entries around it (the newest when it is later; the oldest kept when earlier). A marker to line the
 * controllers up with before they get their shapes */
#define SENSE_BALL_R 0.035f
#define SENSE_POINTER_M 0.15f
#define SENSE_POINTER_R 0.006f
#define SENSE_POINTER_DOWN 15.0f /* degrees: raw -z points that much above where the hand points (owner 2026-12-07) */
static void sense_hands_fill(uint32_t *w, const vr_pose &render, uint64_t at_us)
{
    memset(w, 0, VR_HANDS_SLOT_WORDS * 4u);
    if (!g_sense_on || !g_sense_hands || !g_vr_head_on)
        return;
    const uint32_t n = __atomic_load_n(&g_sense_pseq, __ATOMIC_ACQUIRE);
    if (!n)
        return;
    /* b: the oldest entry at or after at_us (the newest when none is); a: the one before it */
    uint32_t bi = n;
    while (bi > 1u && n - (bi - 1u) < SENSE_POSE_RING - 1u && g_sense_p[(bi - 1u) % SENSE_POSE_RING].at >= at_us)
        bi--;
    const sense_pose_snap &b = g_sense_p[bi % SENSE_POSE_RING];
    const sense_pose_snap &a = g_sense_p[(bi > 1u ? bi - 1u : bi) % SENSE_POSE_RING];
    if (!b.t || TSC_NS(b.t, tsc()) > 200000000ull)
        return;
    const float f = b.at > a.at && at_us > a.at ? (at_us >= b.at ? 1.0f : (float)(at_us - a.at) / (float)(b.at - a.at))
                                                : 1.0f;
    const float ci[4] = {-render.quat[0], -render.quat[1], -render.quat[2], render.quat[3]};
    const float ipd = g_vr_ipd_mm * 0.001f;
    memcpy(&w[1], &ipd, 4);
    static const uint32_t COLOUR[2] = {0xffff9040u, 0xff3090ffu}; /* RGBA8, red low: left blue, right orange */
    const float dn = SENSE_POINTER_DOWN * 3.14159265f / 180.0f;
    const float FWD[3] = {0.0f, -sinf(dn), -cosf(dn)};
    for (int k = 0; k < 2; k++)
    {
        if (!b.ok[k] && !a.ok[k])
            continue;
        /* the pose at at_us: a to b by f (position straight, orientation nlerp on the near side); one of them alone
         * when the other was not tracked */
        const float g = !a.ok[k] ? 1.0f : !b.ok[k] ? 0.0f : f;
        float pos[3], q[4];
        const float dot = a.quat[k][0] * b.quat[k][0] + a.quat[k][1] * b.quat[k][1] + a.quat[k][2] * b.quat[k][2] +
                          a.quat[k][3] * b.quat[k][3];
        const float sb = dot < 0.0f ? -g : g;
        float l = 0.0f;
        for (int i = 0; i < 4; i++)
        {
            q[i] = a.quat[k][i] * (1.0f - g) + b.quat[k][i] * sb;
            l += q[i] * q[i];
        }
        l = sqrtf(l);
        if (l < 1e-6f)
            continue;
        for (int i = 0; i < 4; i++)
            q[i] /= l;
        for (int i = 0; i < 3; i++)
            pos[i] = a.pos[k][i] * (1.0f - g) + b.pos[k][i] * g;
        const float v[3] = {pos[0] - render.pos[0], pos[1] - render.pos[1], pos[2] - render.pos[2]};
        float c[3], fw[3], hf[3];
        sense_qrot(ci, v, c);
        sense_qrot(q, FWD, fw);
        sense_qrot(ci, fw, hf);
        const float r = SENSE_BALL_R, pr = SENSE_POINTER_R;
        const float tip[3] = {c[0] + SENSE_POINTER_M * hf[0], c[1] + SENSE_POINTER_M * hf[1], c[2] + SENSE_POINTER_M * hf[2]};
        uint32_t *const h = w + 4 + 12 * k;
        memcpy(h, c, 12);
        memcpy(h + 3, &r, 4);
        memcpy(h + 4, tip, 12);
        memcpy(h + 7, &pr, 4);
        h[8] = COLOUR[k];
        w[0] |= 1u << k;
    }
}
