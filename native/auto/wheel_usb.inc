/* wheel_usb.inc - a Logitech wheel's centring spring over USB, sent the way OmniPad-PS5 talks to USB pads on 13.60
 * (diegobarbosaa/OmniPad-PS5 src/usb_hotplug.c: FreeBSD's usbfs ioctls USB_FS_INIT / OPEN / START / COMPLETE on the
 * device's /dev/ugenB.A node, each transfer's own completion status read back).
 * Why again over USB: c112l/m wrote to ugen's endpoint node /dev/usb/B.A.EP, and write() there only queues into ugen's
 * FIFO - a failed transfer is never reported, so "every write accepted" said nothing about the bus. usbfs reports
 * each transfer's USB_ERR_* status: 0 = the wheel took the packet. The command is what the PS5 itself sends a G29 in
 * PS4 mode (046d:c260): output report 5, byte 0 the report ID, then Logitech's classic 7-byte command
 * (bilgon32/ps5-wheel-adapter src/ffb.c, an adapter that receives a PS5's force feedback as a G29; GIMX
 * haptic_source_lg.c cmd_offset 1).
 * While /data/vivr/ps5-fg-wheel-usb is there: its text the spring's strength in % (empty = 25, 0 = autocentre off;
 * "led" anywhere = first the RPM LED test). Each route of the LED test lights its own number of LEDs: 1 = interrupt
 * OUT, report ID + command; 2 = SET_REPORT (output) on the control pipe, report ID + command; 3 = interrupt OUT, the
 * bare 7 bytes. The spring goes out on the interrupt OUT endpoint at each strength change, each reconnection and
 * every 30 s. Only the OUT endpoint is opened: the console's own driver keeps reading the wheel's input. Logs which
 * driver holds the HID interface (USB_GET_IFACE_DRIVER) - nothing is detached. Console 2026-12-06 (c112u, G29 in PS4
 * mode, assigned): every interrupt OUT transfer ends NORMAL_COMPLETION (the wheel takes the packet), SET_REPORT EIO,
 * yet no LED lit and the spring stayed. "burst" in the text: the bus traffic over 1 s idle (USB_DEVICESTATS: more
 * interrupt transfers than the IN endpoint's polling = the console's driver sends its own output reports), then all
 * RPM LEDs for 4 s and autocentre off for 6 s, each repeated every 8 ms - wins over a driver that keeps overwriting.
 * Log /data/vivr/ps5-wheel-usb.txt */
#include <sys/ioctl.h>
#include <dev/usb/usb.h>
#include <dev/usb/usb_ioctl.h>
#include <dev/usb/usbdi.h>
#include <dev/usb/usbhid.h>

#define WUSB_FLAG VIVR_DIR "ps5-fg-wheel-usb"
#define WUSB_LOG VIVR_DIR "ps5-wheel-usb.txt"
#define WUSB_TIMEOUT_MS 200
#define WUSB_MAX_OUT 8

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
static void wusb_hex(const char *what, const uint8_t *b, int n) {
    for (int i = 0; i < n; i += 32) {
        char line[72];
        int k = 0;
        for (int j = i; j < n && j < i + 32; j++)
            k += snprintf(line + k, sizeof(line) - (size_t)k, "%02x", b[j]);
        wusb_log("%s +%03x %s\n", what, i, line);
    }
}
/* FreeBSD usbdi.h's USB_ERR_* names for the statuses a transfer can end with */
static const char *wusb_status(int s) {
    switch (s) {
    case 0: return "NORMAL_COMPLETION";
    case 5: return "CANCELLED";
    case 10: return "IN_USE";
    case 12: return "NO_PIPE";
    case 18: return "IOERROR";
    case 19: return "NOT_CONFIGURED";
    case 20: return "TIMEOUT";
    case 21: return "SHORT_XFER";
    case 22: return "STALLED";
    default: return "?";
    }
}
/* a control request on the device's node; 0 or the errno */
static int wusb_request(int fd, uint8_t type, uint8_t req, uint16_t value, uint16_t index, void *data, uint16_t len,
                        int *actlen) {
    struct usb_ctl_request r;
    memset(&r, 0, sizeof(r));
    r.ucr_data = data;
    r.ucr_flags = (type & 0x80) ? USB_SHORT_XFER_OK : 0;
    r.ucr_request.bmRequestType = type;
    r.ucr_request.bRequest = req;
    USETW(r.ucr_request.wValue, value);
    USETW(r.ucr_request.wIndex, index);
    USETW(r.ucr_request.wLength, len);
    const int rc = ioctl(fd, USB_DO_REQUEST, &r);
    if (actlen)
        *actlen = r.ucr_actlen;
    return rc == 0 ? 0 : errno;
}
/* a HID report descriptor's output reports: their IDs (-1: the descriptor declares none) and sizes in bytes */
static int wusb_outputs(const uint8_t *d, int n, int *ids, int *bytes, int max) {
    static uint32_t bits[256];
    memset(bits, 0, sizeof(bits));
    uint32_t size = 0, count = 0;
    int id = 0, any_id = 0;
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
        case 0x74: size = v; break;                          /* Report Size */
        case 0x94: count = v; break;                         /* Report Count */
        case 0x84: id = (int)(v & 0xff), any_id = 1; break;  /* Report ID */
        case 0x90: bits[id] += size * count; break;          /* Output */
        }
        i += 1 + sz;
    }
    int m = 0;
    for (int k = 0; k < 256 && m < max; k++)
        if (bits[k]) {
            ids[m] = any_id ? k : -1;
            bytes[m] = (int)((bits[k] + 7) / 8);
            m++;
        }
    return m;
}

/* the wheel as found and described: its node, HID interface, interrupt OUT endpoint, output report and usbfs state */
static struct {
    int fd, iface, ep_out, out_id, out_bytes, fs_ok;
    char path[24];
    struct usb_fs_endpoint ep[1];
    void *frame[1];
    uint32_t len[1];
    uint8_t tx[64];
} g_wusb = {.fd = -1, .iface = -1, .ep_out = -1, .out_id = -1};

static void wusb_close(void) {
    if (g_wusb.fd >= 0) {
        if (g_wusb.fs_ok) {
            struct usb_fs_uninit u;
            memset(&u, 0, sizeof(u));
            (void)ioctl(g_wusb.fd, USB_FS_UNINIT, &u);
        }
        close(g_wusb.fd);
    }
    g_wusb.fd = -1, g_wusb.iface = -1, g_wusb.ep_out = -1, g_wusb.out_id = -1, g_wusb.out_bytes = 0, g_wusb.fs_ok = 0;
}
/* a Logitech device's ugen node, opened read-write (OmniPad: buses 0..5, addresses 1..20) */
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
            if (ioctl(fd, USB_GET_DEVICE_DESC, &dd) == 0 && UGETW(dd.idVendor) == 0x046d) {
                wusb_log("wheel: %s %04x:%04x\n", path, UGETW(dd.idVendor), UGETW(dd.idProduct));
                g_wusb.fd = fd;
                snprintf(g_wusb.path, sizeof(g_wusb.path), "%s", path);
                return 0;
            }
            close(fd);
        }
    return -1;
}
/* the configuration: the HID interface, its interrupt OUT endpoint, which driver holds it, its first output report */
static void wusb_describe(void) {
    static uint8_t cfg[1024], rep[1024];
    struct usb_gen_descriptor g;
    memset(&g, 0, sizeof(g));
    g.ugd_data = cfg;
    g.ugd_maxlen = sizeof(cfg);
    g.ugd_config_index = USB_UNCONFIG_INDEX; /* the current configuration */
    if (ioctl(g_wusb.fd, USB_GET_FULL_DESC, &g) != 0) {
        wusb_log("configuration descriptor: error %d\n", errno);
        return;
    }
    int n = cfg[2] | cfg[3] << 8; /* wTotalLength */
    if (n > (int)sizeof(cfg))
        n = sizeof(cfg);
    int iface = -1, hid = 0;
    for (int i = 0; i + 2 <= n && cfg[i] >= 2; i += cfg[i]) {
        const uint8_t *d = cfg + i;
        if (d[1] == UDESC_INTERFACE && d[0] >= 9) {
            iface = d[2], hid = d[5] == UICLASS_HID;
            wusb_log("interface %d: class %u subclass %u protocol %u, %u endpoints\n", iface, d[5], d[6], d[7], d[4]);
            if (hid) {
                char name[64] = "";
                struct usb_gen_descriptor q;
                memset(&q, 0, sizeof(q));
                q.ugd_data = name;
                q.ugd_maxlen = sizeof(name) - 1;
                q.ugd_iface_index = (uint8_t)iface;
                const int e = ioctl(g_wusb.fd, USB_GET_IFACE_DRIVER, &q) == 0 ? 0 : errno;
                int which = iface;
                const int act = ioctl(g_wusb.fd, USB_IFACE_DRIVER_ACTIVE, &which) == 0 ? 0 : errno;
                wusb_log("  its driver: %s (%d); USB_IFACE_DRIVER_ACTIVE -> %d (0 = a driver holds it)\n",
                         e ? "-" : name, e, act);
            }
        } else if (d[1] == UDESC_ENDPOINT && d[0] >= 7) {
            wusb_log("  endpoint %#04x: type %u, %u bytes, interval %u\n", d[2], d[3] & 3u, (unsigned)(d[4] | d[5] << 8),
                     d[6]);
            if (hid && !(d[2] & UE_DIR_IN) && (d[3] & UE_XFERTYPE) == UE_INTERRUPT && g_wusb.ep_out < 0)
                g_wusb.ep_out = d[2], g_wusb.iface = iface;
        } else if (d[1] == UDESC_HID && d[0] >= 9 && hid && iface >= 0 && d[6] == UDESC_REPORT && g_wusb.out_bytes == 0) {
            int len = d[7] | d[8] << 8, act = 0;
            if (len > (int)sizeof(rep))
                len = sizeof(rep);
            const int e = wusb_request(g_wusb.fd, UT_READ_INTERFACE, UR_GET_DESCRIPTOR, UDESC_REPORT << 8,
                                       (uint16_t)iface, rep, (uint16_t)len, &act);
            if (e) {
                wusb_log("  report descriptor (%d bytes): error %d\n", len, e);
                continue;
            }
            int ids[WUSB_MAX_OUT], bytes[WUSB_MAX_OUT];
            const int m = wusb_outputs(rep, act, ids, bytes, WUSB_MAX_OUT);
            for (int k = 0; k < m; k++)
                wusb_log("  output report id %d: %d bytes\n", ids[k], bytes[k]);
            if (m > 0)
                g_wusb.out_id = ids[0], g_wusb.out_bytes = bytes[0];
            else
                wusb_hex("  report descriptor (no output report)", rep, act);
        }
    }
}
/* usbfs on the node with the interrupt OUT endpoint at index 0 (OmniPad usb_fs_setup_device; no SET_CONFIG, no IN) */
static void wusb_fs_open(void) {
    if (g_wusb.ep_out < 0) {
        wusb_log("usbfs: no interrupt OUT endpoint on a HID interface\n");
        return;
    }
    memset(g_wusb.ep, 0, sizeof(g_wusb.ep));
    struct usb_fs_init init;
    memset(&init, 0, sizeof(init));
    init.pEndpoints = g_wusb.ep;
    init.ep_index_max = 1;
    if (ioctl(g_wusb.fd, USB_FS_INIT, &init) != 0) {
        wusb_log("usbfs: USB_FS_INIT error %d\n", errno);
        return;
    }
    struct usb_fs_open o;
    memset(&o, 0, sizeof(o));
    o.max_bufsize = sizeof(g_wusb.tx);
    o.max_frames = 1;
    o.ep_index = 0;
    o.ep_no = (uint8_t)g_wusb.ep_out;
    if (ioctl(g_wusb.fd, USB_FS_OPEN, &o) != 0) {
        wusb_log("usbfs: USB_FS_OPEN endpoint %#04x error %d\n", g_wusb.ep_out, errno);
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
    wusb_log("usbfs: endpoint %#04x open (max packet %u)\n", g_wusb.ep_out, (unsigned)o.max_packet_length);
}
/* one transfer out of the interrupt OUT endpoint: its USB_ERR_* status, or -errno when it could not be started or
 * did not finish in time (OmniPad usb_fs_send_packet) */
static int wusb_fs_send(const uint8_t *b, int n) {
    if (!g_wusb.fs_ok)
        return -ENODEV;
    memcpy(g_wusb.tx, b, (size_t)n);
    g_wusb.len[0] = (uint32_t)n;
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
/* one 7-byte command by route: 0 = interrupt OUT, report ID + command padded to the report; 1 = SET_REPORT (output)
 * on the control pipe, the same bytes; 2 = interrupt OUT, the bare 7 bytes. quiet = log only failures */
static const char *const WUSB_ROUTE[3] = {"interrupt OUT, id + command", "SET_REPORT, id + command",
                                          "interrupt OUT, bare 7 bytes"};
static void wusb_send(int route, const uint8_t cmd[7], const char *what, int quiet) {
    uint8_t r[64];
    memset(r, 0, sizeof(r));
    const int off = route != 2 && g_wusb.out_id >= 0 ? 1 : 0;
    if (off)
        r[0] = (uint8_t)g_wusb.out_id;
    memcpy(r + off, cmd, 7);
    int len = route == 2 ? 7 : off + (g_wusb.out_bytes < 7 ? 7 : g_wusb.out_bytes > 63 ? 63 : g_wusb.out_bytes);
    int rc, act = 0;
    if (route == 1) {
        const uint16_t value = (uint16_t)(0x0200 | (g_wusb.out_id >= 0 ? g_wusb.out_id : 0)); /* output, report ID */
        rc = wusb_request(g_wusb.fd, UT_WRITE_CLASS_INTERFACE, 0x09 /* SET_REPORT */, value,
                          (uint16_t)(g_wusb.iface >= 0 ? g_wusb.iface : 0), r, (uint16_t)len, &act);
        if (!quiet || rc)
            wusb_log("%s (%d bytes) %s %02x %02x %02x %02x -> errno %d, %d bytes taken\n", WUSB_ROUTE[route], len, what,
                     cmd[0], cmd[1], cmd[2], cmd[3], rc, act);
        return;
    }
    rc = wusb_fs_send(r, len);
    if (!quiet || rc != 0)
        wusb_log("%s (%d bytes) %s %02x %02x %02x %02x -> %s %d (%s), %u bytes sent\n", WUSB_ROUTE[route], len, what,
                 cmd[0], cmd[1], cmd[2], cmd[3], rc < 0 ? "errno" : "status", rc < 0 ? -rc : rc,
                 rc < 0 ? "-" : wusb_status(rc), (unsigned)g_wusb.len[0]);
}
/* hid-lg4ff lg4ff_set_autocenter_default: the spring at pct %, or autocentre off at 0 */
static void wusb_autocentre(unsigned pct, int quiet) {
    if (!pct) {
        static const uint8_t OFF[7] = {0xf5};
        wusb_send(0, OFF, "autocentre off", quiet);
        return;
    }
    const uint32_t mag = 65535u * pct / 100u;
    uint32_t a = mag <= 0xaaaau ? 0x0cu * mag : 0x0cu * 0xaaaau + 0x06u * (mag - 0xaaaau);
    const uint32_t b = mag <= 0xaaaau ? 0x80u * mag : 0x80u * 0xaaaau + 0xffu * (mag - 0xaaaau);
    a >>= 1; /* not a MOMO wheel */
    const uint8_t set[7] = {0xfe, 0x0d, (uint8_t)(a / 0xaaaau), (uint8_t)(a / 0xaaaau), (uint8_t)(b / 0xaaaau), 0, 0};
    static const uint8_t ACT[7] = {0x14};
    wusb_send(0, set, "autocentre set", quiet);
    wusb_send(0, ACT, "autocentre on", quiet);
}
/* the RPM LEDs (GIMX ff_lg.h: extended command 0xf8, 0x12 SET_RPM_LEDS, a mask of five): route v lights v + 1 LEDs
 * for 3 s, then all off on every route - how many light says which route reaches the wheel */
static void wusb_led_test(void) {
    wusb_log("LED test: interrupt OUT id + command = 1 LED, SET_REPORT = 2, interrupt OUT bare = 3; 3 s each\n");
    for (int v = 0; v < 3; v++) {
        const uint8_t leds[7] = {0xf8, 0x12, (uint8_t)((1u << (v + 1)) - 1u), 0, 0, 0, 0};
        wusb_send(v, leds, "rpm leds", 0);
        sleep(3);
    }
    static const uint8_t OFF[7] = {0xf8, 0x12, 0, 0, 0, 0, 0};
    for (int v = 0; v < 3; v++)
        wusb_send(v, OFF, "rpm leds off", 0);
}
/* the bus traffic to the wheel over 1 s while nothing here sends (USB_DEVICESTATS: completed transfers per type).
 * Interrupt IN alone at the endpoint's interval is ~1000 / interval a second; more is the console's own driver
 * sending output reports, which would overwrite ours */
static void wusb_traffic(const char *when) {
    struct usb_device_stats a, b;
    if (ioctl(g_wusb.fd, USB_DEVICESTATS, &a) != 0) {
        wusb_log("traffic (%s): USB_DEVICESTATS error %d\n", when, errno);
        return;
    }
    sleep(1);
    if (ioctl(g_wusb.fd, USB_DEVICESTATS, &b) != 0)
        return;
    wusb_log("traffic (%s) in 1 s: control %u, interrupt %u ok / %u failed\n", when,
             b.uds_requests_ok[UE_CONTROL] - a.uds_requests_ok[UE_CONTROL],
             b.uds_requests_ok[UE_INTERRUPT] - a.uds_requests_ok[UE_INTERRUPT],
             b.uds_requests_fail[UE_INTERRUPT] - a.uds_requests_fail[UE_INTERRUPT]);
}
/* one command repeated every 8 ms for ms milliseconds on route 0 (the PS5's own format): wins over a console driver
 * that keeps sending its own state, if that is why single commands show nothing */
static void wusb_burst_one(const uint8_t cmd[7], const char *what, int ms) {
    int ok = 0, bad = 0, last = 0;
    for (int t = 0; t < ms; t += 8) {
        uint8_t r[64];
        memset(r, 0, sizeof(r));
        r[0] = (uint8_t)(g_wusb.out_id >= 0 ? g_wusb.out_id : 0);
        memcpy(r + 1, cmd, 7);
        const int len = 1 + (g_wusb.out_bytes < 7 ? 7 : g_wusb.out_bytes > 63 ? 63 : g_wusb.out_bytes);
        const int rc = wusb_fs_send(r, len);
        if (rc == 0)
            ok++;
        else
            bad++, last = rc;
        usleep(8000);
    }
    wusb_log("burst %s %02x %02x %02x for %d ms: %d delivered, %d failed (last %d)\n", what, cmd[0], cmd[1], cmd[2], ms,
             ok, bad, last);
}
/* the burst test: all five RPM LEDs for 4 s, off, then autocentre off for 6 s */
static void wusb_burst_test(void) {
    wusb_log("burst test: all RPM LEDs 4 s, then autocentre off 6 s, every 8 ms\n");
    static const uint8_t LEDS[7] = {0xf8, 0x12, 0x1f, 0, 0, 0, 0};
    static const uint8_t LEDS_OFF[7] = {0xf8, 0x12, 0, 0, 0, 0, 0};
    static const uint8_t AC_OFF[7] = {0xf5};
    wusb_burst_one(LEDS, "rpm leds all", 4000);
    wusb_burst_one(LEDS_OFF, "rpm leds off", 200);
    wusb_burst_one(AC_OFF, "autocentre off", 6000);
}
/* the first-byte sweep: "all RPM LEDs on" with every value 0x00..0xff as the packet's byte 0, the command at byte 1,
 * 16 ms apart (4 s); held 4 s; then "off" the same way. A G29 in PS4 mode ignores byte 0 = report ID 5 (c112u/v), yet
 * the adapter that receives a PS5's own force feedback as a G29 needs its fallback for byte 0 != 5 (ps5-wheel-adapter
 * ffb.c: "The PS5 LED diagnostic confirmed that this fallback is required") - the console's packets lead with
 * another byte. The LEDs stay lit from the first value the wheel takes. (No packet capture: the console has no
 * /dev/bpf, c112w.) */
static void wusb_sweep_one(const uint8_t cmd[7], const char *what) {
    int ok = 0, bad = 0, last = 0;
    for (int x = 0; x < 256; x++) {
        uint8_t r[64];
        memset(r, 0, sizeof(r));
        r[0] = (uint8_t)x;
        memcpy(r + 1, cmd, 7);
        const int len = 1 + (g_wusb.out_bytes < 7 ? 7 : g_wusb.out_bytes > 63 ? 63 : g_wusb.out_bytes);
        const int rc = wusb_fs_send(r, len);
        if (rc == 0)
            ok++;
        else
            bad++, last = rc;
        usleep(16000);
    }
    wusb_log("sweep %s %02x %02x %02x, byte 0 = 0x00..0xff: %d delivered, %d failed (last %d)\n", what, cmd[0], cmd[1],
             cmd[2], ok, bad, last);
}
static void wusb_sweep_test(void) {
    wusb_log("sweep test: all RPM LEDs with byte 0 = 0x00..0xff (4 s), held 4 s, then off the same way\n");
    static const uint8_t LEDS[7] = {0xf8, 0x12, 0x1f, 0, 0, 0, 0};
    static const uint8_t LEDS_OFF[7] = {0xf8, 0x12, 0, 0, 0, 0, 0};
    wusb_sweep_one(LEDS, "rpm leds all");
    sleep(4);
    wusb_sweep_one(LEDS_OFF, "rpm leds off");
}
/* the switch's text: the strength (a leading number, none = 25, at most 100), whether it asks for the LED test
 * ("led"), the burst test ("burst") and the first-byte sweep ("sweep") */
static unsigned wusb_pct(int *leds, int *burst, int *sweep) {
    char t[32] = {0};
    *leds = 0, *burst = 0, *sweep = 0;
    FILE *f = fopen(WUSB_FLAG, "r");
    if (!f)
        return 25;
    const size_t n = fread(t, 1, sizeof(t) - 1, f);
    fclose(f);
    *leds = strstr(t, "led") != NULL;
    *burst = strstr(t, "burst") != NULL;
    *sweep = strstr(t, "sweep") != NULL;
    if (!n || t[0] < '0' || t[0] > '9')
        return 25;
    const unsigned long v = strtoul(t, NULL, 10);
    return v > 100 ? 100 : (unsigned)v;
}
static void *wheel_usb_thread(void *arg) {
    (void)arg;
    unsigned sent = 1000; /* the strength last sent, 1000 = none */
    int led_done = 0;     /* the LED test ran for the switch's current text */
    int burst_done = 0;   /* the burst test ran for the switch's current text */
    int sweep_done = 0;   /* the first-byte sweep ran for the switch's current text */
    time_t last = 0;
    for (;;) {
        sleep(2);
        struct stat st;
        if (stat(WUSB_FLAG, &st) != 0) {
            wusb_close();
            sent = 1000, led_done = 0, burst_done = 0, sweep_done = 0;
            continue;
        }
        int leds = 0, burst = 0, sweep = 0;
        const unsigned pct = wusb_pct(&leds, &burst, &sweep);
        if (g_wusb.fd >= 0) { /* still there? */
            struct usb_device_descriptor dd;
            if (ioctl(g_wusb.fd, USB_GET_DEVICE_DESC, &dd) != 0) {
                wusb_log("wheel: %s gone (%d)\n", g_wusb.path, errno);
                wusb_close();
                sent = 1000;
            }
        }
        if (g_wusb.fd < 0) {
            if (wusb_find() != 0)
                continue;
            wusb_describe();
            wusb_fs_open();
            wusb_traffic("idle, as found");
        }
        if (leds && !led_done)
            wusb_led_test();
        led_done = leds;
        if (burst && !burst_done) {
            wusb_traffic("idle, before the burst");
            wusb_burst_test();
        }
        burst_done = burst;
        if (sweep && !sweep_done)
            wusb_sweep_test();
        sweep_done = sweep;
        const time_t now = time(NULL);
        if (pct != sent || now - last >= 30) {
            if (pct != sent)
                wusb_log("autocentre %u %%\n", pct);
            wusb_autocentre(pct, pct == sent);
            sent = pct, last = now;
        }
    }
    return NULL;
}
