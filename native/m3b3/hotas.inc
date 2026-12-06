/* ---- FLIGHT STICK (owner 2026-12-11: a Thrustmaster T.Flight Hotas 4 "for when you enter a plane or helicopter").
 * GTA reads only the DualSense; a flight stick answers on libScePad's special port (type 2; device class 8). A thread
 * of ours (hotas_thread) opens that port for the foreground user, reads it every HOTAS_READ_US and publishes the
 * state (hotas_snap); the game's pad read (menu.inc menu_pad_hook) folds it into the DualSense's data while the
 * player sits in a helicopter or a plane (hotas_apply). Read from the console (2026-12-11, the probe: scePadOpen(user,
 * 2, 0) = a handle, class 8, scePadDeviceClassParseData valid): stick X / Y 16 bits (0 = left / forward, 32768
 * centre), twist 0 left .. 255 right, the throttle lever 0 fully FORWARD .. 255 fully back (it stays put; the owner
 * flew it 2026-12-11: forward had lowered the power), the rocker in the flight-stick data's trigger byte (0 left, 128
 * centre, sprung), the hat as the D-pad bits, the trigger as R1.
 * GTA VI's aircraft (local://hotas-scout.md): left stick pitch / roll, R2 / L2 throttle / brake (helicopter: climb /
 * descend), yaw on holding Square / Circle, R1 shoots.
 * /data/vivr/ps5-fg-hotas-off: no flight stick. /data/vivr/ps5-fg-hotas: its data logged (changes only) to /data/vivr/ps5-hotas.txt
 * while the file is there. Structures: shadPS4 pad.h, sharpemu PadExports.cs ---- */
#define HOTAS_OFF_FLAG VIVR_DIR "ps5-fg-hotas-off"
#define HOTAS_LOG_FLAG VIVR_DIR "ps5-fg-hotas"
#define HOTAS_LOG VIVR_DIR "ps5-hotas.txt"
#define HOTAS_READ_US 4000u
#define HOTAS_VA_VEHICLE 0xdcebce0ull /* the local player's vehicle (Kuroosh's vice-mod-menu-ps5 LocalPlayerVeh) */
/* the vehicle classes (their vtable, + GAME_BASE; the VR log's vehicle: lines, console 2026-12-11) */
static const uint64_t HOTAS_VT_HELI[] = {0xa38e638ull /* the Sea Sparrow */};
static const uint64_t HOTAS_VT_PLANE[] = {0xa38eaf8ull /* the Duster */};
extern "C" int32_t scePadOpen(int32_t user, int32_t type, int32_t index, const void *param);
extern "C" int32_t scePadGetHandle(int32_t user, int32_t type, int32_t index);
extern "C" int32_t scePadClose(int32_t handle);
extern "C" int32_t scePadReadState(int32_t handle, void *data);
extern "C" int32_t scePadGetControllerInformation(int32_t handle, void *info);
extern "C" int32_t scePadDeviceClassParseData(int32_t handle, const void *data, void *out);
extern "C" int32_t sceUserServiceGetForegroundUser(int32_t *user);
/* its name: libScePad gives none to the game (13.60, read from its code 2026-12-11: GetLicenseControllerInformation
 * answered -1, GetDeviceInfo 0x803b0003 - the pad driver refuses both for this stick), so the USB device's own strings
 * are read, as the console's enumeration did: each /dev/ugenB.A's device descriptor (USB_GET_DEVICE_DESC) and its
 * product / manufacturer string (USB_GET_STRING_DESC, UTF-16LE, US English). Read on the console 2026-12-11 by a
 * payload: 044f:b67b "Thrustmaster" "T.Flight Hotas"; Sony's (054c: the headset, the DualSense) and the console's
 * own (class 239, MediaTek's wireless) skipped. FreeBSD's dev/usb/usb_ioctl.h: the numbers and the offsets below */
#include <sys/ioctl.h>
#define HOTAS_USB_GET_DEVICE_DESC 0x40125569ul /* _IOR('U', 105, usb_device_descriptor: 18 bytes) */
#define HOTAS_USB_GET_STRING_DESC 0xc020556eul /* _IOWR('U', 110, usb_gen_descriptor: 32 bytes) */
static char g_hotas_name[64]; /* the flight stick's product name (the menu shows it), "" = not known */
static char g_wheel_name[64]; /* a steering wheel's (wheel.inc), the same way */
/* a string descriptor as ASCII ("" = none) */
static void hotas_usb_string(int fd, uint8_t idx, char *o, size_t cap)
{
    o[0] = 0;
    if (!idx)
        return;
    alignas(8) uint8_t g[32], buf[256];
    memset(g, 0, sizeof(g));
    memset(buf, 0, sizeof(buf));
    void *p = buf;
    const uint16_t lang = 0x0409, maxlen = sizeof(buf);
    memcpy(g + 0, &p, 8);       /* ugd_data */
    memcpy(g + 8, &lang, 2);    /* ugd_lang_id */
    memcpy(g + 10, &maxlen, 2); /* ugd_maxlen */
    g[17] = idx;                /* ugd_string_index */
    if (ioctl(fd, HOTAS_USB_GET_STRING_DESC, g) != 0)
        return;
    size_t k = 0;
    for (size_t i = 2; i + 1 < buf[0] && i + 1 < sizeof(buf) && k + 1 < cap; i += 2)
        o[k++] = buf[i] >= 0x20 && buf[i] < 0x7f && !buf[i + 1] ? (char)buf[i] : '?';
    o[k] = 0;
}
/* case-insensitive: does s contain w? */
static bool hotas_has(const char *s, const char *w)
{
    for (; *s; s++)
    {
        size_t i = 0;
        while (w[i] && s[i] && (s[i] | 0x20) == (w[i] | 0x20))
            i++;
        if (!w[i])
            return true;
    }
    return false;
}
/* the USB devices neither Sony's nor of a device class of its own: a wheel's product name (Logitech's 046d, or
 * "wheel" / "racing" in its name) into g_wheel_name, any other's into g_hotas_name; every device logged */
static void hotas_usb_names(void)
{
    g_hotas_name[0] = g_wheel_name[0] = 0;
    int opened = 0, err = 0; /* err: the last open's errno other than "no such device" */
    for (int b = 0; b < 4; b++)
        for (int a = 2; a < 10; a++) /* .1: the root hubs */
        {
            char path[24];
            snprintf(path, sizeof(path), "/dev/ugen%d.%d", b, a);
            const int fd = open(path, O_RDONLY);
            if (fd < 0)
            {
                if (errno != ENOENT)
                    err = errno;
                continue;
            }
            opened++;
            alignas(8) uint8_t dd[18];
            memset(dd, 0, sizeof(dd));
            if (ioctl(fd, HOTAS_USB_GET_DEVICE_DESC, dd) == 0)
            {
                const unsigned vid = dd[8] | dd[9] << 8, pid = dd[10] | dd[11] << 8;
                char maker[64], product[64];
                hotas_usb_string(fd, dd[14], maker, sizeof(maker));
                hotas_usb_string(fd, dd[15], product, sizeof(product));
                const bool named = vid != 0x054cu && dd[4] == 0 && (product[0] || maker[0]);
                const bool wheel =
                    named && (vid == 0x046du || hotas_has(product, "wheel") || hotas_has(product, "racing"));
                char *const dst = !named ? nullptr : wheel ? g_wheel_name : g_hotas_name;
                const bool pick = dst && !dst[0];
                flog(HOTAS_LOG, "special port: USB %s %04x:%04x class %u \"%s\" \"%s\"%s\n", path, vid, pid, dd[4], maker,
                     product, !pick ? "" : wheel ? " - the wheel's name" : " - the flight stick's name");
                if (pick)
                    snprintf(dst, 64, "%s", product[0] ? product : maker);
            }
            close(fd);
        }
    if (!g_hotas_name[0] && !g_wheel_name[0])
        flog(HOTAS_LOG, "special port: no USB name found (%d devices opened, last open error %d)\n", opened, err);
}

struct hotas_snap
{
    uint32_t buttons;
    uint16_t x, y;
    uint8_t twist, throttle, rocker;
    uint64_t t; /* tsc of the read; 0 = none */
};
static hotas_snap g_hotas_s[2];
static volatile uint32_t g_hotas_seq = 0;
static volatile bool g_hotas_off = false;
static volatile bool g_hotas_present = false; /* a flight stick connected, its data valid (the menu's HOTAS chip) */
#if G6_VR
/* L3 on the stick recenters the VR view (owner 2026-12-05: "bind L3 on HOTAS to recenter screen"). Edge-counted in
 * hotas_thread, one per press; vr.inc's vr_say_poll folds this into g_vr_recenter_w, the existing recenter request. */
static volatile uint32_t g_hotas_recenter_w = 0;
#endif

static void hotas_hex(char *o, size_t cap, const uint8_t *b, size_t n)
{
    size_t k = 0;
    for (size_t i = 0; i < n && k + 3 < cap; i++)
        k += (size_t)snprintf(o + k, cap - k, "%02x", b[i]);
    o[k < cap ? k : cap - 1] = 0;
}
/* the special port's slots (owner 2026-12-06: "could we have wheel and hotas at the same time?"). A second special
 * controller cannot share index 0 of the foreground user's port; whether it takes index 1 or the port of the user
 * picked at its PS button is unverified, so all are opened: the foreground user's index 0 and 1, index 0 of each
 * other user logged in. Each read's device by its class: 8 a flight stick, 6 a steering wheel (wheel.inc) */
#define HOTAS_SLOTS 6
struct hotas_slot
{
    int32_t user, index, h;
    int32_t rc, cls; /* the last open's result and class, as logged */
};
extern "C" int32_t sceUserServiceGetLoginUserIdList(int32_t *ids); /* 4 user ids, -1 = none */
/* the slots wanted now: the open ones kept, the rest opened (each result logged on a change), a slot whose user is
 * gone closed. true = one opened */
static bool hotas_scan(hotas_slot *sl, int &n)
{
    int32_t fg = -1, ids[4] = {-1, -1, -1, -1};
    if (sceUserServiceGetForegroundUser(&fg) != 0)
        fg = -1;
    if (sceUserServiceGetLoginUserIdList(ids) != 0)
        ids[0] = ids[1] = ids[2] = ids[3] = -1;
    hotas_slot want[HOTAS_SLOTS];
    int nw = 0;
    const auto add = [&](int32_t u, int32_t i) {
        if (u == -1 || nw >= HOTAS_SLOTS)
            return;
        for (int k = 0; k < nw; k++)
            if (want[k].user == u && want[k].index == i)
                return;
        want[nw++] = hotas_slot{u, i, -1, 0x7fffffff, 0x7fffffff};
    };
    add(fg, 0);
    add(fg, 1);
    for (int k = 0; k < 4; k++)
        add(ids[k], 0);
    for (int k = 0; k < n; k++)
    {
        bool kept = false;
        for (int j = 0; j < nw; j++)
            if (want[j].user == sl[k].user && want[j].index == sl[k].index)
                want[j] = sl[k], kept = true;
        if (!kept && sl[k].h >= 0)
        {
            scePadClose(sl[k].h);
            flog(HOTAS_LOG, "special port: user %#x index %d closed (logged out)\n", (unsigned)sl[k].user, sl[k].index);
        }
    }
    bool opened = false;
    for (int j = 0; j < nw; j++)
    {
        hotas_slot &s = want[j];
        if (s.h >= 0)
            continue;
        int32_t h = scePadOpen(s.user, 2, s.index, nullptr);
        if ((uint32_t)h == 0x80920004u) /* already open: its handle */
            h = scePadGetHandle(s.user, 2, s.index);
        alignas(16) uint8_t info[0x100];
        memset(info, 0, sizeof(info));
        int32_t cls = -1;
        const int32_t irc = h >= 0 ? scePadGetControllerInformation(h, info) : -1;
        memcpy(&cls, info + 0x10, 4);
        if (h != s.rc || cls != s.cls)
            flog(HOTAS_LOG, "special port: user %#x index %d -> %#x, information %#x: connected %u, device class %d%s\n",
                 (unsigned)s.user, s.index, (unsigned)h, (unsigned)irc, info[0x0c], cls,
                 cls == 8 ? " (a flight stick)" : cls == 6 ? " (a steering wheel: wheel.inc)" : "");
        s.rc = h, s.cls = cls;
        if (h >= 0)
            s.h = h, opened = true;
    }
    memcpy(sl, want, sizeof(hotas_slot) * (size_t)nw);
    n = nw;
    return opened;
}
/* wheel.inc (included after this file): a steering wheel on the same port - each read, and whether it is wanted */
static bool wheel_take(int32_t h, const uint8_t *d, const uint8_t *c, int32_t prc);
static bool wheel_wanted(void);
static void vib_hap_send(void); /* vib.inc: the game's controller haptics to the launcher (the wheel's rumble) */
static void radio_probe(void);  /* wheel.inc: the radio's state, read (/data/vivr/ps5-fg-radio-log) */
static void *hotas_thread(void *)
{
    hotas_slot sl[HOTAS_SLOTS];
    int n = 0;
    uint64_t next_scan = 0;
    bool was_valid = false;
    uint32_t log_lines = 0;
    alignas(16) uint8_t last[0x30];
    memset(last, 0, sizeof(last));
    alignas(16) static uint8_t none_d[0x400], none_c[0x40]; /* no wheel: all zero */
    for (;;)
    {
        if (g_hotas_off && !wheel_wanted())
        {
            for (int k = 0; k < n; k++)
                if (sl[k].h >= 0)
                    scePadClose(sl[k].h);
            n = 0, next_scan = 0;
            g_hotas_present = was_valid = false;
            (void)wheel_take(-1, none_d, none_c, -1);
            usleep(1000000);
            continue;
        }
        if (tsc() >= next_scan)
        {
            if (hotas_scan(sl, n))
                hotas_usb_names();
            next_scan = tsc() + NS_TO_TSC(5000000000ull);
        }
        alignas(16) uint8_t d[HOTAS_SLOTS][0x400], c[HOTAS_SLOTS][0x40];
        int32_t prc[HOTAS_SLOTS];
        int fs = -1, ws = -1, other = -1; /* the flight stick's slot, the wheel's, another device's (the wheel's log) */
        for (int k = 0; k < n; k++)
        {
            prc[k] = -1;
            if (sl[k].h < 0)
                continue;
            memset(c[k], 0, sizeof(c[k]));
            const int32_t rr = scePadReadState(sl[k].h, d[k]);
            if (rr != 0)
            { /* the handle went away (another user, the controller): opened again at the next scan, 2 s on */
                flog(HOTAS_LOG, "special port: user %#x index %d: read %#x - opening again\n", (unsigned)sl[k].user,
                     sl[k].index, (unsigned)rr);
                scePadClose(sl[k].h);
                sl[k].h = -1, sl[k].rc = 0x7fffffff;
                next_scan = tsc() + NS_TO_TSC(2000000000ull);
                continue;
            }
            prc[k] = d[k][0x4c] ? scePadDeviceClassParseData(sl[k].h, d[k], c[k]) : -1;
            const bool ok = prc[k] == 0 && c[k][4];
            if (ok && c[k][0] == 8)
                fs = fs < 0 ? k : fs;
            else if (ok && c[k][0] == 6)
                ws = ws < 0 ? k : ws;
            else if (d[k][0x4c] && other < 0)
                other = k;
        }
        const bool valid = !g_hotas_off && fs >= 0;
        const int wk = ws >= 0 ? ws : other;
        const bool wheel = wk >= 0 ? wheel_take(sl[wk].h, d[wk], c[wk], prc[wk]) : wheel_take(-1, none_d, none_c, -1);
        g_hotas_present = valid;
        if (valid != was_valid)
        {
            was_valid = valid;
            flog(HOTAS_LOG, "flight stick: %s\n", valid ? "connected, its data valid" : "no data (not connected)");
        }
        hotas_snap s = {};
        if (valid)
        {
            const uint8_t *const fd = d[fs], *const fc = c[fs];
            memcpy(&s.buttons, fd, 4);
            memcpy(&s.x, fc + 0x08, 2);
            memcpy(&s.y, fc + 0x0a, 2);
            s.twist = fc[0x0c];
            s.throttle = fc[0x0d];
            s.rocker = fc[0x0e];
            s.t = tsc();
        }
#if G6_VR
        /* L3 (ScePad 0x2, as menu.inc MB_L3) on the stick: its rising edge bumps the recenter request (vr.inc) */
        static bool s_l3 = false;
        const bool l3 = valid && (s.buttons & 0x2u);
        if (l3 && !s_l3)
            __atomic_add_fetch(&g_hotas_recenter_w, 1u, __ATOMIC_RELEASE);
        s_l3 = l3;
#endif
        const uint32_t sn = g_hotas_seq + 1u;
        g_hotas_s[sn & 1u] = s;
        __atomic_store_n(&g_hotas_seq, sn, __ATOMIC_RELEASE);
        if (valid && log_lines < 4000u && sw_on(HOTAS_LOG_FLAG))
        {
            uint8_t now[0x30];
            memset(now, 0, sizeof(now));
            memcpy(now, d[fs], 10);
            memcpy(now + 0x10, c[fs], 0x18);
            if (memcmp(now, last, sizeof(now)) != 0)
            {
                memcpy(last, now, sizeof(now));
                char cl[56];
                hotas_hex(cl, sizeof(cl), c[fs], 0x18);
                flog(HOTAS_LOG, "buttons %08x X %5u Y %5u twist %3u throttle %3u rocker %3u | %s\n", s.buttons, s.x,
                     s.y, s.twist, s.throttle, s.rocker, cl);
                log_lines++;
            }
        }
        if (wheel)
            vib_hap_send();
        radio_probe();
        usleep(valid || wheel ? HOTAS_READ_US : 1000000u);
    }
    return nullptr;
}
/* the worker (menu_poll, twice a second): the off switch; the reader thread once */
static void hotas_poll(void)
{
    alignas(16) static uint8_t s_stack[64 * 1024];
    static bool s_started = false;
    g_hotas_off = sw_on(HOTAS_OFF_FLAG);
    if (s_started || (g_hotas_off && !wheel_wanted()))
        return;
    s_started = true;
    pthread_attr_t attr;
    pthread_t th = {};
    int rc = -1;
    if (pthread_attr_init(&attr) == 0)
    {
        if (pthread_attr_setstack(&attr, s_stack, sizeof(s_stack)) == 0)
            rc = pthread_create(&th, &attr, hotas_thread, nullptr);
        pthread_attr_destroy(&attr);
    }
    flog(HOTAS_LOG, "flight stick: reader thread %d\n", rc);
}
/* 1 = a helicopter, 2 = a plane, 0 = neither: a vehicle's class (vr.inc stands its pitch hold and comfort down in
 * one) */
static int hotas_kind(uint64_t veh)
{
    if (veh < 0x100000000ull || veh >= 0x80000000000ull)
        return 0;
    const uint64_t vt = *(volatile uint64_t *)(uintptr_t)veh - GAME_BASE;
    for (uint64_t c : HOTAS_VT_HELI)
        if (vt == c)
            return 1;
    for (uint64_t c : HOTAS_VT_PLANE)
        if (vt == c)
            return 2;
    return 0;
}
/* the player's vehicle's kind (hotas_kind), logged when the vehicle changes */
static int hotas_aircraft(void)
{
    const uint64_t veh = *(volatile uint64_t *)(uintptr_t)(GAME_BASE + HOTAS_VA_VEHICLE);
    static uint64_t s_veh = 0;
    static int s_kind = 0;
    if (veh == s_veh)
        return s_kind;
    s_veh = veh;
    s_kind = hotas_kind(veh);
    const uint64_t vt =
        veh >= 0x100000000ull && veh < 0x80000000000ull ? *(volatile uint64_t *)(uintptr_t)veh - GAME_BASE : 0;
    dlog(HOTAS_LOG, "flight stick: vehicle class %#llx - %s\n", (unsigned long long)vt,
         s_kind == 1 ? "a helicopter: the flight stick flies it" : s_kind == 2 ? "a plane: the flight stick flies it"
         : veh ? "not an aircraft" : "on foot");
    return s_kind;
}
/* the game's pad read (menu_pad_hook, not masked): the flight stick into the DualSense's data in an aircraft. The
 * DualSense keeps working: buttons are added, the triggers take the larger, a stick only where the flight stick's
 * is moved */
static void hotas_apply(uint8_t *d, uint64_t now)
{
    if (g_hotas_off)
        return;
    const uint32_t n = __atomic_load_n(&g_hotas_seq, __ATOMIC_ACQUIRE);
    if (!n)
        return;
    const hotas_snap s = g_hotas_s[n & 1u];
    if (!s.t || TSC_NS(s.t, now) > 200000000ull)
        return; /* none, or stale */
    const int kind = hotas_aircraft();
    if (!kind)
        return;
    uint32_t b;
    memcpy(&b, d, 4);
    /* its own buttons, but its D-pad (the hat, below) and L2 / R2 (would be full throttle); in VR also L3, which
     * recenters the view (above) - masked here so the game does not also act on the same press */
#if G6_VR
    const uint32_t hotas_drop = 0xf0u | 0x300u | 0x80000000u | 0x2u;
#else
    const uint32_t hotas_drop = 0xf0u | 0x300u | 0x80000000u;
#endif
    b |= s.buttons & ~hotas_drop;
    /* the stick: pitch and roll, as the DualSense's left stick (GTA's invert setting applies to both) */
    const int x8 = s.x >> 8, y8 = s.y >> 8;
    if (x8 < 122 || x8 > 134 || y8 < 122 || y8 > 134)
        d[4] = (uint8_t)x8, d[5] = (uint8_t)y8;
    /* the twist: yaw - GTA VI's held Square / Circle, on past 45 of 128, off below 25 */
    static bool s_yl = false, s_yr = false;
    const int tw = (int)s.twist - 128;
    s_yl = s_yl ? tw < -25 : tw < -45;
    s_yr = s_yr ? tw > 25 : tw > 45;
    if (s_yl)
        b |= 0x8000u; /* Square */
    if (s_yr)
        b |= 0x2000u; /* Circle */
    /* the throttle lever: a plane's R2 (fully back = none); a helicopter's climb (R2) forward of the middle and
     * descend (L2) behind it, the middle's 128 +- 20 hovering. The rocker to the left: a plane's L2 (brake) */
    int r2 = 0, l2 = 0;
    const int t = 255 - (int)s.throttle; /* 0 fully back .. 255 fully forward */
    if (kind == 2)
    {
        r2 = t < 8 ? 0 : t;
        const int rk = 128 - (int)s.rocker;
        if (rk > 24)
            l2 = (rk - 24) * 255 / 104;
    }
    else
    {
        if (t > 148)
            r2 = (t - 148) * 255 / 107;
        else if (t < 108)
            l2 = (108 - t) * 255 / 108;
    }
    r2 = r2 > 255 ? 255 : r2;
    l2 = l2 > 255 ? 255 : l2;
    if (r2 > d[9])
        d[9] = (uint8_t)r2;
    if (l2 > d[8])
        d[8] = (uint8_t)l2;
    if (d[9] > 16)
        b |= 0x200u;
    if (d[8] > 16)
        b |= 0x100u;
    /* the hat: looking around (the right stick) */
    if (s.buttons & 0xf0u)
    {
        d[6] = (s.buttons & 0x80u) ? 0 : (s.buttons & 0x20u) ? 255 : 128; /* D-pad left / right */
        d[7] = (s.buttons & 0x10u) ? 0 : (s.buttons & 0x40u) ? 255 : 128; /* up / down */
    }
    memcpy(d, &b, 4);
}
