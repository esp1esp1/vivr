/* wheel_usb.inc - a Logitech wheel's centring spring through USB (owner 2026-12-06: the G29 "still feels tight").
 * GTA sends no force feedback, so a G29 keeps its stiff power-up spring. The game's own route refuses: libScePad's
 * scePadOutputReport answered 0x80920104 for every report type but 48..79 (0x30..0x4f) and 0x80920101 for those
 * ([INFERENCE] shadPS4's names: invalid report ID / not permitted; console 2026-12-06, m3b3/wheel.inc). This launcher
 * thread (raised rights) talks to the wheel itself through FreeBSD's ugen. While /data/vivr/ps5-fg-wheel-ffb-test is
 * there (its text the spring's strength in %, empty = 25, 0 = autocentre off) it finds a Logitech device (vendor
 * 046d) on /dev/ugenB.A, logs its configuration and each HID interface's report descriptor (GET_DESCRIPTOR 0x22), and
 * sends Logitech's classic "set autocentre" + "activate" (hid-lg4ff lg4ff_set_autocenter_default, 7 bytes each) as
 * HID SET_REPORT (output) requests on the control pipe: behind each output report ID the descriptor declares (GIMX
 * haptic_source_lg.c: the PS4-mode G29, 046d:c260, takes the classic commands one byte in), bare when it declares
 * none. Again at each reconnection, strength change and every 30 s (the console may set it back). Log
 * /data/vivr/ps5-wheel-usb.txt. Request numbers and layouts: FreeBSD dev/usb/usb_ioctl.h. */
#include <dirent.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include "../vivr_dir.h"

#define WUSB_FLAG VIVR_DIR "ps5-fg-wheel-ffb-test"
#define WUSB_LOG VIVR_DIR "ps5-wheel-usb.txt"
#define WUSB_GET_DEVICE_DESC 0x40125569ul /* _IOR('U', 105, usb_device_descriptor: 18 bytes) */
#define WUSB_GET_FULL_DESC 0xc020556dul   /* _IOWR('U', 109, usb_gen_descriptor: 32 bytes) */
#define WUSB_DO_REQUEST 0xc018556ful      /* _IOWR('U', 111, usb_ctl_request: 24 bytes) */
#define WUSB_SHORT_XFER_OK 0x0004         /* ucr_flags: a shorter answer than asked for is fine */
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
        char line[100];
        int k = 0;
        for (int j = i; j < n && j < i + 32; j++)
            k += snprintf(line + k, sizeof(line) - (size_t)k, "%02x", b[j]);
        wusb_log("%s +%03x %s\n", what, i, line);
    }
}
/* a control request (usb_ctl_request: ucr_data +0, ucr_flags +8, ucr_actlen +10, ucr_addr +12, the 8-byte setup
 * packet +13); 0 or the errno */
static int wusb_request(int fd, uint8_t type, uint8_t req, uint16_t value, uint16_t index, void *data, uint16_t len,
                        int *actlen) {
    _Alignas(8) uint8_t r[24];
    memset(r, 0, sizeof(r));
    memcpy(r, &data, 8);
    const uint16_t flags = (type & 0x80) ? WUSB_SHORT_XFER_OK : 0;
    memcpy(r + 8, &flags, 2);
    r[13] = type, r[14] = req;
    r[15] = (uint8_t)value, r[16] = (uint8_t)(value >> 8);
    r[17] = (uint8_t)index, r[18] = (uint8_t)(index >> 8);
    r[19] = (uint8_t)len, r[20] = (uint8_t)(len >> 8);
    const int rc = ioctl(fd, WUSB_DO_REQUEST, r);
    if (actlen) {
        uint16_t a;
        memcpy(&a, r + 10, 2);
        *actlen = a;
    }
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
        case 0x74: /* Report Size */
            size = v;
            break;
        case 0x94: /* Report Count */
            count = v;
            break;
        case 0x84: /* Report ID */
            id = (int)(v & 0xff), any_id = 1;
            break;
        case 0x90: /* Output */
            bits[id] += size * count;
            break;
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

static struct {
    int iface, id, bytes;
} g_wusb_out[WUSB_MAX_OUT];
static int g_wusb_nout;

/* the endpoint the commands go out on, as FreeBSD's ugen names it (/dev/usb/BUS.ADDR.EP): the wheel's bus and address
 * (wusb_find) and its HID interface's interrupt OUT endpoint (wusb_describe); the control pipe answered SET_REPORT
 * with EIO (console 2026-12-06: the G29 takes output reports only there) */
static int g_wusb_bus, g_wusb_addr, g_wusb_ep_out = -1, g_wusb_epfd = -1;

/* the configuration and each HID interface's report descriptor, logged; their output reports into g_wusb_out */
static void wusb_describe(int fd) {
    static uint8_t cfg[1024], rep[1024];
    g_wusb_nout = 0, g_wusb_ep_out = -1;
    if (g_wusb_epfd >= 0)
        close(g_wusb_epfd), g_wusb_epfd = -1;
    _Alignas(8) uint8_t g[32];
    memset(g, 0, sizeof(g));
    void *p = cfg;
    const uint16_t cap = sizeof(cfg);
    memcpy(g, &p, 8);       /* ugd_data */
    memcpy(g + 10, &cap, 2); /* ugd_maxlen */
    g[16] = 0xff;            /* ugd_config_index: the current configuration */
    if (ioctl(fd, WUSB_GET_FULL_DESC, g) != 0) {
        wusb_log("configuration descriptor: error %d\n", errno);
        return;
    }
    int n = cfg[2] | cfg[3] << 8; /* wTotalLength */
    if (n > (int)sizeof(cfg))
        n = sizeof(cfg);
    wusb_hex("configuration", cfg, n);
    int iface = -1, hid = 0;
    for (int i = 0; i + 2 <= n && cfg[i] >= 2; i += cfg[i]) {
        const uint8_t *d = cfg + i;
        if (d[1] == 4 && d[0] >= 9) { /* an interface */
            iface = d[2], hid = d[5] == 3;
            wusb_log("interface %d: class %u subclass %u protocol %u, %u endpoints\n", iface, d[5], d[6], d[7], d[4]);
        } else if (d[1] == 5 && d[0] >= 7) { /* an endpoint */
            wusb_log("  endpoint %#04x: type %u, %u bytes, interval %u\n", d[2], d[3] & 3u, (unsigned)(d[4] | d[5] << 8),
                     d[6]);
            if (hid && !(d[2] & 0x80) && (d[3] & 3u) == 3u && g_wusb_ep_out < 0)
                g_wusb_ep_out = d[2] & 0x0f;
        }
        else if (d[1] == 0x21 && d[0] >= 9 && hid && iface >= 0 && d[6] == 0x22) { /* its HID descriptor */
            int len = d[7] | d[8] << 8, act = 0;
            if (len > (int)sizeof(rep))
                len = sizeof(rep);
            const int e = wusb_request(fd, 0x81, 0x06, 0x2200, (uint16_t)iface, rep, (uint16_t)len, &act);
            if (e) {
                wusb_log("  report descriptor (%d bytes): error %d\n", len, e);
                continue;
            }
            char what[32];
            snprintf(what, sizeof(what), "  report descriptor %d", iface);
            wusb_hex(what, rep, act);
            int ids[WUSB_MAX_OUT], bytes[WUSB_MAX_OUT];
            const int m = wusb_outputs(rep, act, ids, bytes, WUSB_MAX_OUT);
            for (int k = 0; k < m && g_wusb_nout < WUSB_MAX_OUT; k++) {
                wusb_log("  output report id %d: %d bytes\n", ids[k], bytes[k]);
                g_wusb_out[g_wusb_nout].iface = iface;
                g_wusb_out[g_wusb_nout].id = ids[k];
                g_wusb_out[g_wusb_nout].bytes = bytes[k];
                g_wusb_nout++;
            }
            if (!m)
                wusb_log("  no output report\n");
        }
    }
}
/* a report out through the interrupt OUT endpoint's node; 0 or the errno */
static int wusb_ep_write(const uint8_t *r, int len) {
    if (g_wusb_ep_out < 0)
        return ENODEV;
    char path[32];
    snprintf(path, sizeof(path), "/dev/usb/%d.%d.%d", g_wusb_bus, g_wusb_addr, g_wusb_ep_out);
    if (g_wusb_epfd < 0) {
        g_wusb_epfd = open(path, O_WRONLY);
        if (g_wusb_epfd < 0) {
            const int e = errno;
            static int s_last = 0;
            if (e != s_last) { /* once per reason: what /dev/usb holds for the wheel */
                s_last = e;
                char pre[16], names[256] = "";
                snprintf(pre, sizeof(pre), "%d.%d.", g_wusb_bus, g_wusb_addr);
                DIR *dir = opendir("/dev/usb");
                if (dir) {
                    size_t k = 0;
                    for (struct dirent *de; (de = readdir(dir)) != NULL;)
                        if (!strncmp(de->d_name, pre, strlen(pre)) && k + strlen(de->d_name) + 2 < sizeof(names))
                            k += (size_t)snprintf(names + k, sizeof(names) - k, " %s", de->d_name);
                    closedir(dir);
                }
                wusb_log("endpoint node %s: open error %d (/dev/usb has:%s)\n", path, e, names[0] ? names : " none");
            }
            return e;
        }
        wusb_log("endpoint node %s: opened\n", path);
    }
    const ssize_t w = write(g_wusb_epfd, r, (size_t)len);
    if (w == len)
        return 0;
    const int e = w < 0 ? errno : EIO;
    close(g_wusb_epfd), g_wusb_epfd = -1;
    return e;
}
/* one 7-byte command out of the interrupt OUT endpoint in each framing of mask (bit v: framing v): 0 = the output
 * report's ID, then the command, padded to the report (GIMX: the PS4-mode G29 takes the classic commands one byte
 * in); 1 = the bare 7 bytes (the PC-mode wheels' report, no ID); 2 = as 0, padded to the 64-byte packet. The control
 * pipe answered SET_REPORT with EIO (console 2026-12-06), so only the endpoint. quiet = log only failures */
static const char *const WUSB_FRAMING[3] = {"id + report", "bare 7 bytes", "id + 64 bytes"};
static void wusb_send(const uint8_t cmd[7], const char *what, int quiet, unsigned mask) {
    if (g_wusb_nout <= 0)
        return;
    const int id = g_wusb_out[0].id, bytes = g_wusb_out[0].bytes;
    for (int v = 0; v < 3; v++) {
        if (!(mask & (1u << v)))
            continue;
        uint8_t r[64];
        memset(r, 0, sizeof(r));
        const int off = v != 1 && id >= 0 ? 1 : 0;
        if (off)
            r[0] = (uint8_t)id;
        memcpy(r + off, cmd, 7);
        const int len = v == 1 ? 7 : v == 2 ? 64 : off + (bytes < 7 ? 7 : bytes > 63 ? 63 : bytes);
        const int e = wusb_ep_write(r, len);
        if (!quiet || e)
            wusb_log("endpoint (%s, %d bytes) %s %02x %02x %02x %02x %02x -> %s %d\n", WUSB_FRAMING[v], len, what, cmd[0],
                     cmd[1], cmd[2], cmd[3], cmd[4], e ? "error" : "ok", e);
    }
}
/* hid-lg4ff lg4ff_set_autocenter_default: the spring at pct %, or autocentre off at 0 - in every framing */
static void wusb_autocentre(unsigned pct, int quiet) {
    if (!pct) {
        static const uint8_t OFF[7] = {0xf5};
        wusb_send(OFF, "autocentre off", quiet, 7u);
        return;
    }
    const uint32_t mag = 65535u * pct / 100u;
    uint32_t a = mag <= 0xaaaau ? 0x0cu * mag : 0x0cu * 0xaaaau + 0x06u * (mag - 0xaaaau);
    const uint32_t b = mag <= 0xaaaau ? 0x80u * mag : 0x80u * 0xaaaau + 0xffu * (mag - 0xaaaau);
    a >>= 1; /* not a MOMO wheel */
    const uint8_t set[7] = {0xfe, 0x0d, (uint8_t)(a / 0xaaaau), (uint8_t)(a / 0xaaaau), (uint8_t)(b / 0xaaaau), 0, 0};
    static const uint8_t ACT[7] = {0x14};
    wusb_send(set, "autocentre set", quiet, 7u);
    wusb_send(ACT, "autocentre on", quiet, 7u);
}
/* the path check (the switch's text holds "led"): the wheel's RPM LEDs (GIMX ff_lg.h: extended command 0xf8, 0x12
 * SET_RPM_LEDS, a mask of five) lit in one framing at a time for 3 s each - framing 0 lights one LED, 1 two, 2
 * three - then all off. How many light says which framing the wheel takes */
static void wusb_led_test(void) {
    wusb_log("LED test: framing 0 = 1 LED, 1 = 2 LEDs, 2 = 3 LEDs, 3 s each\n");
    for (int v = 0; v < 3; v++) {
        const uint8_t leds[7] = {0xf8, 0x12, (uint8_t)((1u << (v + 1)) - 1u), 0, 0, 0, 0};
        wusb_send(leds, "rpm leds", 0, 1u << v);
        sleep(3);
    }
    static const uint8_t OFF[7] = {0xf8, 0x12, 0, 0, 0, 0, 0};
    wusb_send(OFF, "rpm leds off", 0, 7u);
}
/* a Logitech device's ugen node, opened read-write (else read-only: described, nothing sent); -1 = none */
static int wusb_find(int *writable, char *path, size_t cap) {
    for (int bus = 0; bus < 4; bus++)
        for (int a = 2; a < 10; a++) {
            snprintf(path, cap, "/dev/ugen%d.%d", bus, a);
            int rw = 1, fd = open(path, O_RDWR);
            if (fd < 0)
                rw = 0, fd = open(path, O_RDONLY);
            if (fd < 0)
                continue;
            _Alignas(8) uint8_t dd[18];
            memset(dd, 0, sizeof(dd));
            if (ioctl(fd, WUSB_GET_DEVICE_DESC, dd) == 0 && (dd[8] | dd[9] << 8) == 0x046d) {
                wusb_log("wheel: %s %04x:%04x, opened %s\n", path, dd[8] | dd[9] << 8, dd[10] | dd[11] << 8,
                         rw ? "read-write" : "read-only (nothing can be sent)");
                *writable = rw;
                g_wusb_bus = bus, g_wusb_addr = a;
                return fd;
            }
            close(fd);
        }
    return -1;
}
/* the switch's text: the strength (a leading number, none = 25, at most 100) and whether it asks for the LED test */
static unsigned wusb_pct(int *leds) {
    char t[32] = {0};
    *leds = 0;
    FILE *f = fopen(WUSB_FLAG, "r");
    if (!f)
        return 25;
    const size_t n = fread(t, 1, sizeof(t) - 1, f);
    fclose(f);
    *leds = strstr(t, "led") != NULL;
    if (!n || t[0] < '0' || t[0] > '9')
        return 25;
    const unsigned long v = strtoul(t, NULL, 10);
    return v > 100 ? 100 : (unsigned)v;
}
static void *wheel_usb_thread(void *arg) {
    (void)arg;
    int fd = -1, writable = 0;
    unsigned sent = 1000; /* the strength last sent, 1000 = none */
    int led_done = 0;     /* the LED test ran for the switch's current text */
    time_t last = 0;
    char path[24];
    for (;;) {
        sleep(2);
        struct stat st;
        if (stat(WUSB_FLAG, &st) != 0) {
            if (fd >= 0)
                close(fd), fd = -1;
            sent = 1000, led_done = 0;
            continue;
        }
        if (fd >= 0) { /* still there? */
            _Alignas(8) uint8_t dd[18];
            if (ioctl(fd, WUSB_GET_DEVICE_DESC, dd) != 0) {
                wusb_log("wheel: %s gone (%d)\n", path, errno);
                close(fd), fd = -1;
                sent = 1000;
            }
        }
        if (fd < 0) {
            fd = wusb_find(&writable, path, sizeof(path));
            if (fd < 0)
                continue;
            wusb_describe(fd);
        }
        if (!writable)
            continue;
        int leds = 0;
        const unsigned pct = wusb_pct(&leds);
        if (leds && !led_done)
            wusb_led_test();
        led_done = leds;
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
