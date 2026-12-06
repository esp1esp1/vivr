/* wheel_usb.inc - a Logitech G29's centring spring, set over USB by the launcher (owner 2026-12-06: the G29 "still
 * feels tight"; 20 % "feels good for now"). GTA sends no force feedback, so the wheel keeps the stiff spring it powers
 * up with, and GTA's process cannot send any (libScePad refuses it output reports for the wheel; TODO.md, driving
 * wheel step 3). This thread talks to the wheel the way OmniPad-PS5 talks to USB pads on 13.60 (diegobarbosaa/
 * OmniPad-PS5 src/usb_hotplug.c): FreeBSD's usbfs ioctls USB_FS_INIT / OPEN / START / COMPLETE on /dev/ugenB.A, the HID
 * interface's interrupt OUT endpoint alone - the console's own driver (usb_hid) keeps the wheel and reads its input;
 * nothing is detached. Each transfer's own status is read back (ugen's endpoint node /dev/usb/B.A.EP only queues a
 * write() and never reports a failed transfer, c112l/m).
 * The packet (console 2026-12-06, c112u..z, G29 046d:c260 with its switch on PS4): byte 0 = 0x30, then Logitech's
 * classic 7-byte command (hid-lg4ff, GIMX ff_lg.h), padded to the output report's size. Found by sweeping byte 0 over
 * 0x00..0xff with the RPM LED command until the LEDs lit; report ID 5 (what the HID descriptor declares) is taken by
 * the bus and ignored by the wheel, and SET_REPORT on the control pipe stalls. The spring: lg4ff's default autocentre
 * (fe 0d k k s 00 00, then 14 to switch it on; f5 = off), whose stiffness comes in steps: 10 % -> 0, 20 % -> 1,
 * 25 % -> 2, 35 % -> 3. With the switch on PS5 the wheel declares a DualSense-like output report (id 2, 47 bytes);
 * the same packet goes out there, untested.
 * /data/vivr/ps5-fg-wheel-spring: the strength in % (0 = off, at most 100; no file = 20), only while the game says the
 * player sits in a car (bit 31 of the haptics packet's last word, below; on foot, in an aircraft or with no game the
 * spring is off and the wheel limp). Sent when that changes, when the wheel is found, at each change and every 30 s.
 * /data/vivr/ps5-fg-wheel-off leaves the wheel alone. Log /data/vivr/ps5-wheel-usb.txt
 * THE RUMBLE (c113e): GTA drives the DualSense's haptics as audio; the module sends that stream's loudest sample per
 * ~4 ms here over UDP 127.0.0.1:WUSB_HAP_PORT (native/m3b3/vib.inc vib_hap_send). An envelope of it (instant attack, a
 * 60 ms release: WUSB_DECAY a step) times ps5-fg-wheel-rumble's % (0 = off, no file = WUSB_RUMBLE_DEFAULT) is played as a
 * constant force that flips direction every WUSB_FLIP_MS (lg4ff_play FF_CONSTANT: 11 08 x 80, x = 0x80 +- force;
 * 13 = stop), on top of the spring. */
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <dev/usb/usb.h>
#include <dev/usb/usb_ioctl.h>
#include <dev/usb/usbdi.h>
#include <dev/usb/usbhid.h>

#define WUSB_SPRING_FLAG VIVR_DIR "ps5-fg-wheel-spring"
#define WUSB_OFF_FLAG VIVR_DIR "ps5-fg-wheel-off"
#define WUSB_LOG VIVR_DIR "ps5-wheel-usb.txt"
#define WUSB_SPRING_DEFAULT 20u
#define WUSB_VENDOR 0x046d  /* Logitech */
#define WUSB_PRODUCT 0xc260 /* G29 Driving Force Racing Wheel, PS4 / PS5 position */
#define WUSB_PREFIX 0x30    /* byte 0 of every command packet */
#define WUSB_TIMEOUT_MS 200
#define WUSB_RESEND_S 30
#define WUSB_RUMBLE_FLAG VIVR_DIR "ps5-fg-wheel-rumble"
#define WUSB_RUMBLE_DEFAULT 30u
#define WUSB_HAP_PORT 47291  /* native/m3b3/vib.inc VIB_HAP_PORT */
#define WUSB_TICK_US 5000u   /* the loop's step */
#define WUSB_FLIP_MS 15u     /* the force's direction flips: a ~33 Hz buzz */
#define WUSB_DECAY 0.92      /* the envelope's fall a step: exp(-5 ms / 60 ms) */
#define WUSB_STALE_MS 200u   /* no haptics for this long (the game closed, the menu paused it): the motor stops */

static void wusb_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void wusb_log(const char *fmt, ...) {
    FILE *f = fopen(WUSB_LOG, "a");
    if (!f)
        return;
    const time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    fprintf(f, "%02d:%02d:%02d ", tm.tm_hour, tm.tm_min, tm.tm_sec);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fclose(f);
}
/* a HID report descriptor's first output report: its size in bytes (0 = none) and ID */
static int wusb_output_bytes(const uint8_t *d, int n, int *id_out) {
    static uint32_t bits[256];
    memset(bits, 0, sizeof(bits));
    uint32_t size = 0, count = 0;
    int id = 0;
    for (int i = 0; i < n;) {
        const uint8_t b = d[i];
        if (b == 0xfe) { /* a long item */
            if (i + 1 >= n)
                break;
            i += 3 + d[i + 1];
            continue;
        }
        const int sz = (b & 3) == 3 ? 4 : (b & 3);
        if (i + 1 + sz > n)
            break;
        uint32_t v = 0;
        for (int k = 0; k < sz; k++)
            v |= (uint32_t)d[i + 1 + k] << (8 * k);
        switch (b & 0xfc) {
        case 0x74: size = v; break;                 /* Report Size */
        case 0x94: count = v; break;                /* Report Count */
        case 0x84: id = (int)(v & 0xff); break;     /* Report ID */
        case 0x90: bits[id] += size * count; break; /* Output */
        }
        i += 1 + sz;
    }
    for (int k = 0; k < 256; k++)
        if (bits[k]) {
            *id_out = k;
            return (int)((bits[k] + 7) / 8);
        }
    return 0;
}

/* the wheel: its node, interrupt OUT endpoint, output report size and usbfs state */
static struct {
    int fd, ep_out, out_bytes, fs_ok;
    char path[24];
    struct usb_fs_endpoint ep[1];
    void *frame[1];
    uint32_t len[1];
    uint8_t tx[64];
} g_wusb = {.fd = -1, .ep_out = -1};

static void wusb_close(void) {
    if (g_wusb.fd >= 0) {
        if (g_wusb.fs_ok) {
            struct usb_fs_uninit u;
            memset(&u, 0, sizeof(u));
            (void)ioctl(g_wusb.fd, USB_FS_UNINIT, &u);
        }
        close(g_wusb.fd);
    }
    g_wusb.fd = -1, g_wusb.ep_out = -1, g_wusb.out_bytes = 0, g_wusb.fs_ok = 0;
}
/* the G29's ugen node, opened read-write (OmniPad: buses 0..5, addresses 1..20) */
static int wusb_find(void) {
    for (int bus = 0; bus <= 5; bus++)
        for (int a = 1; a <= 20; a++) {
            char path[24];
            snprintf(path, sizeof(path), "/dev/ugen%d.%d", bus, a);
            const int fd = open(path, O_RDWR | O_NONBLOCK);
            if (fd < 0)
                continue;
            struct usb_device_descriptor dd;
            memset(&dd, 0, sizeof(dd));
            if (ioctl(fd, USB_GET_DEVICE_DESC, &dd) == 0 && UGETW(dd.idVendor) == WUSB_VENDOR &&
                UGETW(dd.idProduct) == WUSB_PRODUCT) {
                g_wusb.fd = fd;
                snprintf(g_wusb.path, sizeof(g_wusb.path), "%s", path);
                return 0;
            }
            close(fd);
        }
    return -1;
}
/* the HID interface's interrupt OUT endpoint and its output report's size */
static void wusb_describe(void) {
    static uint8_t cfg[1024], rep[1024];
    struct usb_gen_descriptor g;
    memset(&g, 0, sizeof(g));
    g.ugd_data = cfg;
    g.ugd_maxlen = sizeof(cfg);
    g.ugd_config_index = USB_UNCONFIG_INDEX; /* the current configuration */
    if (ioctl(g_wusb.fd, USB_GET_FULL_DESC, &g) != 0) {
        wusb_log("%s: configuration descriptor error %d\n", g_wusb.path, errno);
        return;
    }
    int n = cfg[2] | cfg[3] << 8; /* wTotalLength */
    if (n > (int)sizeof(cfg))
        n = sizeof(cfg);
    int iface = -1, hid = 0, out_id = -1;
    for (int i = 0; i + 2 <= n && cfg[i] >= 2; i += cfg[i]) {
        const uint8_t *d = cfg + i;
        if (d[1] == UDESC_INTERFACE && d[0] >= 9)
            iface = d[2], hid = d[5] == UICLASS_HID;
        else if (d[1] == UDESC_ENDPOINT && d[0] >= 7 && hid && !(d[2] & UE_DIR_IN) &&
                 (d[3] & UE_XFERTYPE) == UE_INTERRUPT && g_wusb.ep_out < 0)
            g_wusb.ep_out = d[2];
        else if (d[1] == UDESC_HID && d[0] >= 9 && hid && iface >= 0 && d[6] == UDESC_REPORT && !g_wusb.out_bytes) {
            struct usb_ctl_request r;
            memset(&r, 0, sizeof(r));
            int len = d[7] | d[8] << 8;
            if (len > (int)sizeof(rep))
                len = sizeof(rep);
            r.ucr_data = rep;
            r.ucr_flags = USB_SHORT_XFER_OK;
            r.ucr_request.bmRequestType = UT_READ_INTERFACE;
            r.ucr_request.bRequest = UR_GET_DESCRIPTOR;
            USETW(r.ucr_request.wValue, UDESC_REPORT << 8);
            USETW(r.ucr_request.wIndex, iface);
            USETW(r.ucr_request.wLength, len);
            if (ioctl(g_wusb.fd, USB_DO_REQUEST, &r) == 0)
                g_wusb.out_bytes = wusb_output_bytes(rep, r.ucr_actlen, &out_id);
        }
    }
    wusb_log("wheel: %s, interrupt OUT %#04x, output report %d of %d bytes (%s)\n", g_wusb.path, g_wusb.ep_out, out_id,
             g_wusb.out_bytes, out_id == 5 ? "switch on PS4" : out_id == 2 ? "switch on PS5, spring untested" : "?");
}
/* usbfs on the node with the interrupt OUT endpoint at index 0 (OmniPad usb_fs_setup_device; no SET_CONFIG, no IN) */
static void wusb_fs_open(void) {
    if (g_wusb.ep_out < 0) {
        wusb_log("wheel: no interrupt OUT endpoint on a HID interface\n");
        return;
    }
    memset(g_wusb.ep, 0, sizeof(g_wusb.ep));
    struct usb_fs_init init;
    memset(&init, 0, sizeof(init));
    init.pEndpoints = g_wusb.ep;
    init.ep_index_max = 1;
    if (ioctl(g_wusb.fd, USB_FS_INIT, &init) != 0) {
        wusb_log("wheel: USB_FS_INIT error %d\n", errno);
        return;
    }
    struct usb_fs_open o;
    memset(&o, 0, sizeof(o));
    o.max_bufsize = sizeof(g_wusb.tx);
    o.max_frames = 1;
    o.ep_index = 0;
    o.ep_no = (uint8_t)g_wusb.ep_out;
    if (ioctl(g_wusb.fd, USB_FS_OPEN, &o) != 0) {
        wusb_log("wheel: USB_FS_OPEN endpoint %#04x error %d\n", g_wusb.ep_out, errno);
        struct usb_fs_uninit u;
        memset(&u, 0, sizeof(u));
        (void)ioctl(g_wusb.fd, USB_FS_UNINIT, &u);
        return;
    }
    g_wusb.frame[0] = g_wusb.tx;
    g_wusb.ep[0].ppBuffer = g_wusb.frame;
    g_wusb.ep[0].pLength = g_wusb.len;
    g_wusb.ep[0].nFrames = 1;
    g_wusb.ep[0].flags = USB_FS_FLAG_SINGLE_SHORT_OK;
    g_wusb.fs_ok = 1;
}
/* one command out of the interrupt OUT endpoint: 0 = the wheel took it, else its USB_ERR_* status or -errno
 * (OmniPad usb_fs_send_packet) */
static int wusb_send(const uint8_t cmd[7]) {
    if (!g_wusb.fs_ok)
        return -ENODEV;
    memset(g_wusb.tx, 0, sizeof(g_wusb.tx));
    g_wusb.tx[0] = WUSB_PREFIX;
    memcpy(g_wusb.tx + 1, cmd, 7);
    g_wusb.len[0] = (uint32_t)(1 + (g_wusb.out_bytes < 7 ? 7 : g_wusb.out_bytes > 63 ? 63 : g_wusb.out_bytes));
    g_wusb.ep[0].timeout = WUSB_TIMEOUT_MS;
    g_wusb.ep[0].status = -1;
    struct usb_fs_start s = {.ep_index = 0};
    if (ioctl(g_wusb.fd, USB_FS_START, &s) != 0 && errno != EBUSY)
        return -errno;
    for (int spin = 0; spin < WUSB_TIMEOUT_MS / 4 + 10; spin++) {
        struct usb_fs_complete c = {.ep_index = 0};
        if (ioctl(g_wusb.fd, USB_FS_COMPLETE, &c) == 0)
            return g_wusb.ep[0].status;
        if (errno != EBUSY)
            return -errno;
        usleep(4000);
    }
    struct usb_fs_stop st = {.ep_index = 0};
    (void)ioctl(g_wusb.fd, USB_FS_STOP, &st);
    return -ETIMEDOUT;
}
/* hid-lg4ff lg4ff_set_autocenter_default: the spring at pct %, or autocentre off at 0; 0 = the wheel took it all */
static int wusb_spring(unsigned pct) {
    if (!pct) {
        static const uint8_t OFF[7] = {0xf5};
        return wusb_send(OFF);
    }
    const uint32_t mag = 65535u * pct / 100u;
    uint32_t a = mag <= 0xaaaau ? 0x0cu * mag : 0x0cu * 0xaaaau + 0x06u * (mag - 0xaaaau);
    const uint32_t b = mag <= 0xaaaau ? 0x80u * mag : 0x80u * 0xaaaau + 0xffu * (mag - 0xaaaau);
    a >>= 1; /* not a MOMO wheel */
    const uint8_t set[7] = {0xfe, 0x0d, (uint8_t)(a / 0xaaaau), (uint8_t)(a / 0xaaaau), (uint8_t)(b / 0xaaaau), 0, 0};
    static const uint8_t ON[7] = {0x14};
    const int r = wusb_send(set);
    return r ? r : wusb_send(ON);
}
/* a strength switch's leading number (at most 100), else dflt */
static unsigned wusb_flag_pct(const char *path, unsigned dflt) {
    char t[16] = {0};
    FILE *f = fopen(path, "r");
    if (!f)
        return dflt;
    const size_t n = fread(t, 1, sizeof(t) - 1, f);
    fclose(f);
    if (!n || t[0] < '0' || t[0] > '9')
        return dflt;
    const unsigned long v = strtoul(t, NULL, 10);
    return v > 100 ? 100 : (unsigned)v;
}
static uint64_t wusb_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}
/* the module's haptics packets: a non-blocking UDP socket on 127.0.0.1:WUSB_HAP_PORT (-1 = none) */
static int wusb_hap_socket(void) {
    const int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) {
        wusb_log("rumble: socket error %d\n", errno);
        return -1;
    }
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_len = sizeof(a);
    a.sin_family = AF_INET;
    a.sin_port = htons(WUSB_HAP_PORT);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s, (const struct sockaddr *)&a, sizeof(a)) != 0) {
        wusb_log("rumble: bind 127.0.0.1:%d error %d\n", WUSB_HAP_PORT, errno);
        close(s);
        return -1;
    }
    (void)fcntl(s, F_SETFL, O_NONBLOCK);
    wusb_log("rumble: listening on UDP 127.0.0.1:%d\n", WUSB_HAP_PORT);
    return s;
}
/* the constant force: 0x80 = none (slot 1 stopped), else 0x80 +- the force */
static int wusb_force(uint8_t x) {
    if (x == 0x80) {
        static const uint8_t STOP[7] = {0x13};
        return wusb_send(STOP);
    }
    const uint8_t play[7] = {0x11, 0x08, x, 0x80, 0, 0, 0};
    return wusb_send(play);
}
/* every 2 s: the off switch, the wheel still there or found; 1 = the wheel is ready for commands (*sent = 1000: the
 * spring is to be set again) */
static int wusb_housekeep(unsigned *sent) {
    struct stat st;
    if (stat(WUSB_OFF_FLAG, &st) == 0) {
        wusb_close();
        *sent = 1000;
        return 0;
    }
    if (g_wusb.fd >= 0) { /* still there? */
        struct usb_device_descriptor dd;
        if (ioctl(g_wusb.fd, USB_GET_DEVICE_DESC, &dd) != 0) {
            wusb_log("wheel: %s gone\n", g_wusb.path);
            wusb_close();
            *sent = 1000;
        }
    }
    if (g_wusb.fd < 0) {
        if (wusb_find() != 0)
            return 0;
        wusb_describe();
        wusb_fs_open();
    }
    return g_wusb.fs_ok;
}
/* a strength on the RPM lights: one per 20 % (lg4ff_set_leds: f8 12 mask), dark again after 2 s (the loop) */
static void wusb_lights(unsigned pct) {
    const unsigned lit = (pct + 19u) / 20u;
    const uint8_t leds[7] = {0xf8, 0x12, (uint8_t)((1u << lit) - 1u), 0, 0, 0, 0};
    (void)wusb_send(leds);
}
static void *wheel_usb_thread(void *arg) {
    (void)arg;
    unsigned sent = 1000; /* the spring strength last sent to this connection, 1000 = none */
    time_t last = 0;
    int ready = 0;
    unsigned rumble = WUSB_RUMBLE_DEFAULT;
    const int hs = wusb_hap_socket();
    const double decay = WUSB_DECAY;
    double env = 0.0;
    uint64_t house = 0, flip = 0, heard = 0, stats_t = 0, rumble_t = 0, leds_off = 0;
    int rumble_known = 0, spring_known = 0;
    unsigned spring_flag = WUSB_SPRING_DEFAULT;
    int car = 0; /* the game's last packet: seated in a car (bit 31 of its last word) */
    uint8_t played = 0x80; /* the force the wheel has */
    int dir = 1;
    unsigned pkts = 0, sends = 0, errs = 0, peak_milli = 0;
    for (;;) {
        usleep(WUSB_TICK_US);
        const uint64_t now = wusb_ms();
        if (now - house >= 2000) {
            house = now;
            ready = wusb_housekeep(&sent);
            if (!ready)
                played = 0x80; /* a new connection starts with no force */
        }
        /* the strengths four times a second (the menu rows; the red dial and + / -: native/m3b3/wheel.inc
         * wheel_dial); a change shows on the RPM lights for 2 s. The spring only while seated in a car (owner
         * 2026-12-05: the wheel was stiff running around), else off: it goes out when that changes, on a change, on
         * a new connection and every WUSB_RESEND_S */
        if (now - rumble_t >= 250) {
            rumble_t = now;
            const unsigned r = wusb_flag_pct(WUSB_RUMBLE_FLAG, WUSB_RUMBLE_DEFAULT);
            if (r != rumble && rumble_known && ready) {
                wusb_lights(r);
                wusb_log("rumble %u %%\n", r);
                leds_off = now + 2000;
            }
            rumble = r, rumble_known = 1;
            const unsigned sf = wusb_flag_pct(WUSB_SPRING_FLAG, WUSB_SPRING_DEFAULT);
            if (sf != spring_flag && spring_known && ready) {
                wusb_lights(sf);
                leds_off = now + 2000;
            }
            spring_flag = sf, spring_known = 1;
            const unsigned sp = car ? sf : 0u;
            const time_t secs = time(NULL);
            if (ready && (sp != sent || secs - last >= WUSB_RESEND_S)) {
                const int rc = wusb_spring(sp);
                if (sp != sent || rc)
                    wusb_log("spring %u %% (%s): %s %d\n", sp, car ? "in a car" : "not in a car", rc ? "error" : "set",
                             rc);
                sent = sp, last = secs; /* a failed send is retried with the next resend */
            }
        }
        if (leds_off && now >= leds_off && ready) {
            static const uint8_t DARK[7] = {0xf8, 0x12, 0};
            (void)wusb_send(DARK);
            leds_off = 0;
        }
        uint32_t p[4];
        double peak = 0.0;
        while (hs >= 0 && recv(hs, p, sizeof(p), 0) == (ssize_t)sizeof(p))
            if (p[0] == 0x50414856u) { /* "VHAP" */
                const double v = p[2] / 1000.0;
                if (v > peak)
                    peak = v;
                if (p[2] > peak_milli)
                    peak_milli = p[2];
                heard = now, pkts++;
                car = (p[3] & 0x80000000u) != 0;
            }
        env = peak > env * decay ? peak : env * decay;
        if (now - heard > WUSB_STALE_MS)
            env = 0.0, car = 0; /* the game closed or stopped sending */
        if (!car)
            env = 0.0;
        if (!ready)
            continue;
        const double amp = env * rumble / 100.0;
        const int force = (int)((amp > 1.0 ? 1.0 : amp) * 127.0 + 0.5);
        uint8_t want = played; /* a half wave holds until its flip */
        if (force < 3)
            want = 0x80;
        else if (now >= flip || played == 0x80) {
            flip = now + WUSB_FLIP_MS;
            dir = -dir;
            want = (uint8_t)(0x80 + dir * force);
        }
        if (want != played) {
            const int r = wusb_force(want);
            sends++;
            if (r == 0)
                played = want;
            else if (errs++ < 5)
                wusb_log("rumble: force %#04x error %d\n", want, r);
        }
        if (now - stats_t >= 10000) { /* a line every 10 s while the game sends */
            if (pkts)
                wusb_log("rumble %u %%: %u packets, loudest %.3f, %u commands, %u errors\n", rumble, pkts,
                         peak_milli / 1000.0, sends, errs);
            stats_t = now, pkts = sends = peak_milli = 0;
        }
    }
    return NULL;
}
