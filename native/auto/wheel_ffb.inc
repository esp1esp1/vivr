/* wheel_ffb.inc - a steering wheel's centring spring from the launcher (owner 2026-12-06: the G29 "still feels
 * tight"). GTA sends no force feedback, so a G29 keeps its stiff power-up spring. In GTA's process libScePad's
 * scePadOutputReport answers 0x80920104 for every report type but 0x30..0x4f and 0x80920101 for those: the kernel pad
 * driver keeps a per-process "may send output reports" permission (byte 0x89 of its 0xC0184852 query), granted through
 * scePadSetProcessPrivilege (ioctl 0x80044807), which it refuses GTA's process (-1). Read from libScePad's code in
 * GTA's process 2026-12-06. Raw USB from this launcher reached nothing: the wheel's interrupt OUT endpoint took every
 * write and the wheel ignored them, its RPM LED commands included ([INFERENCE] the console's pad driver owns it).
 * So this launcher thread (debugger authid, every capability: raise_rights) asks the driver for that permission for
 * its own process and opens the wheel through libScePad itself. While /data/vivr/ps5-fg-wheel-ffb-test is there (its
 * text the spring's strength in %, empty = 25, 0 = autocentre off) it loads libSceUserService and libScePad,
 * initialises them, asks scePadSetProcessPrivilege(1), opens the foreground user's special port (type 2, index 0) and
 * sends Logitech's classic "set autocentre" + "activate" (hid-lg4ff lg4ff_set_autocenter_default, 7 bytes, bare: the
 * type is libScePad's own selector, not a report ID) through scePadOutputReport with each type 0x30..0x4f, 7 bytes and,
 * refused, 64. Every result goes to /data/vivr/ps5-wheel-ffb.txt; again at each strength change and every 30 s. */
#include <sys/stat.h>
#include "../vivr_dir.h"

#define WFFB_FLAG VIVR_DIR "ps5-fg-wheel-ffb-test"
#define WFFB_LOG VIVR_DIR "ps5-wheel-ffb.txt"
#define WFFB_LIBS "/system/common/lib/"

static void wffb_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void wffb_log(const char *fmt, ...) {
    FILE *f = fopen(WFFB_LOG, "a");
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

static int (*f_us_init)(const void *);
static int (*f_us_foreground)(int32_t *);
static int (*f_pad_init)(void);
static int (*f_pad_privilege)(int32_t);
static int (*f_pad_open)(int32_t, int32_t, int32_t, const void *);
static int (*f_pad_close)(int32_t);
static int (*f_pad_output)(int32_t, int32_t, uint8_t *, int32_t);

/* a system library's function in this process, the library loaded first if it is not yet (sceKernelLoadStartModule,
 * from libkernel: sensors.inc sensors_sym) */
static void *wffb_sym(const char *lib, const char *name) {
    const char *base = strrchr(lib, '/') ? strrchr(lib, '/') + 1 : lib;
    uint32_t h = 0;
    if (kernel_dynlib_handle(getpid(), base, &h) != 0) {
        static int (*load)(const char *, size_t, const void *, uint32_t, void *, int *);
        if (!load)
            load = (int (*)(const char *, size_t, const void *, uint32_t, void *, int *))sensors_sym(
                "sceKernelLoadStartModule");
        if (!load) {
            wffb_log("no sceKernelLoadStartModule\n");
            return NULL;
        }
        const int m = load(lib, 0, NULL, 0, NULL, NULL);
        if (kernel_dynlib_handle(getpid(), base, &h) != 0) {
            wffb_log("%s: load -> %#x, not loaded\n", lib, (unsigned)m);
            return NULL;
        }
        wffb_log("%s: loaded (%#x)\n", lib, (unsigned)m);
    }
    const intptr_t a = kernel_dynlib_dlsym(getpid(), h, name);
    if (!a)
        wffb_log("%s: no %s\n", base, name);
    return (void *)a;
}
/* the launcher's own identity (the one before raise_rights) for a library's start-up: c112n's user service start
 * never returned and c112o's scePadInit killed the launcher, both under the debugger authid - the suspect, not
 * proven. The authid and capabilities are the process's, so the launcher's other threads run under them too for
 * these calls (finding and arming the game needs no more). 1 = switched */
static int wffb_as_orig(void) {
    if (!g_orig_authid) {
        wffb_log("no identity saved (the launcher started as the debugger): the calls run as the debugger\n");
        return 0;
    }
    const int a = (int)kernel_set_ucred_authid(getpid(), g_orig_authid);
    const int c = (int)kernel_set_ucred_caps(getpid(), g_orig_caps);
    wffb_log("the launcher's own identity for the libraries' start-up: authid -> %d, caps -> %d; now authid %#llx\n", a,
             c, (unsigned long long)kernel_get_ucred_authid(getpid()));
    return a == 0 && c == 0;
}
/* the libraries, their initialisation and the permission: once; 1 = ready. Each call is logged before it runs (c112n
 * stopped after loading both libraries, with no result from sceUserServiceInitialize, console 2026-12-06). Both
 * start-up calls run as the launcher's own identity, then the debugger's again for the permission, whose answer is
 * logged whether or not the rest works. */
static int wffb_setup(void) {
    static int s_state = 0; /* 0 = not tried, 1 = ready, -1 = failed (logged) */
    if (s_state)
        return s_state > 0;
    s_state = -1;
    f_pad_init = (int (*)(void))wffb_sym(WFFB_LIBS "libScePad.sprx", "scePadInit");
    f_pad_privilege = (int (*)(int32_t))wffb_sym(WFFB_LIBS "libScePad.sprx", "scePadSetProcessPrivilege");
    f_pad_open = (int (*)(int32_t, int32_t, int32_t, const void *))wffb_sym(WFFB_LIBS "libScePad.sprx", "scePadOpen");
    f_pad_close = (int (*)(int32_t))wffb_sym(WFFB_LIBS "libScePad.sprx", "scePadClose");
    f_pad_output = (int (*)(int32_t, int32_t, uint8_t *, int32_t))wffb_sym(WFFB_LIBS "libScePad.sprx",
                                                                          "scePadOutputReport");
    f_us_init = (int (*)(const void *))wffb_sym(WFFB_LIBS "libSceUserService.sprx", "sceUserServiceInitialize");
    f_us_foreground = (int (*)(int32_t *))wffb_sym(WFFB_LIBS "libSceUserService.sprx", "sceUserServiceGetForegroundUser");
    if (!f_us_init || !f_us_foreground || !f_pad_init || !f_pad_privilege || !f_pad_open || !f_pad_close ||
        !f_pad_output)
        return 0;
    wffb_log("symbols found\n");
    (void)wffb_as_orig();
    wffb_log("calling scePadInit\n");
    wffb_log("scePadInit -> %#x; calling sceUserServiceInitialize\n", (unsigned)f_pad_init());
    wffb_log("sceUserServiceInitialize -> %#x\n", (unsigned)f_us_init(NULL));
    raise_rights();
    wffb_log("the debugger again (authid %#llx); calling scePadSetProcessPrivilege(1)\n",
             (unsigned long long)kernel_get_ucred_authid(getpid()));
    wffb_log("scePadSetProcessPrivilege(1) -> %#x\n", (unsigned)f_pad_privilege(1));
    s_state = 1;
    return 1;
}

static int32_t g_wffb_h = -1;
/* one 7-byte command with each report type 0x30..0x4f (7 bytes, refused: 64); quiet = only a count that changed */
static void wffb_send(const uint8_t cmd[7], const char *what, int quiet) {
    static int s_taken = -1;
    uint8_t r[64];
    memset(r, 0, sizeof(r));
    memcpy(r, cmd, 7);
    int taken = 0;
    for (int32_t t = 0x30; t < 0x50; t++) {
        const int a = f_pad_output(g_wffb_h, t, r, 7);
        const int b = a >= 0 ? a : f_pad_output(g_wffb_h, t, r, 64);
        taken += a >= 0 || b >= 0;
        if (!quiet) {
            if (a >= 0)
                wffb_log("%s type %#x: 7 bytes TAKEN (%#x)\n", what, (unsigned)t, (unsigned)a);
            else
                wffb_log("%s type %#x: 7 bytes -> %#x, 64 bytes -> %#x%s\n", what, (unsigned)t, (unsigned)a,
                         (unsigned)b, b >= 0 ? " TAKEN" : "");
        }
    }
    if (!quiet || taken != s_taken)
        wffb_log("%s %02x %02x %02x %02x %02x: taken by %d of the 32 types\n", what, cmd[0], cmd[1], cmd[2], cmd[3],
                 cmd[4], taken);
    s_taken = taken;
}
/* hid-lg4ff lg4ff_set_autocenter_default: the spring at pct %, or autocentre off at 0 */
static void wffb_autocentre(unsigned pct, int quiet) {
    if (!pct) {
        static const uint8_t OFF[7] = {0xf5};
        wffb_send(OFF, "autocentre off", quiet);
        return;
    }
    const uint32_t mag = 65535u * pct / 100u;
    uint32_t a = mag <= 0xaaaau ? 0x0cu * mag : 0x0cu * 0xaaaau + 0x06u * (mag - 0xaaaau);
    const uint32_t b = mag <= 0xaaaau ? 0x80u * mag : 0x80u * 0xaaaau + 0xffu * (mag - 0xaaaau);
    a >>= 1; /* not a MOMO wheel */
    const uint8_t set[7] = {0xfe, 0x0d, (uint8_t)(a / 0xaaaau), (uint8_t)(a / 0xaaaau), (uint8_t)(b / 0xaaaau), 0, 0};
    static const uint8_t ACT[7] = {0x14};
    wffb_send(set, "autocentre set", quiet);
    wffb_send(ACT, "autocentre on", quiet);
}
/* the switch's text: the strength in % (a leading number, none = 25, at most 100) */
static unsigned wffb_pct(void) {
    char t[16] = {0};
    FILE *f = fopen(WFFB_FLAG, "r");
    if (!f)
        return 25;
    const size_t n = fread(t, 1, sizeof(t) - 1, f);
    fclose(f);
    if (!n || t[0] < '0' || t[0] > '9')
        return 25;
    const unsigned long v = strtoul(t, NULL, 10);
    return v > 100 ? 100 : (unsigned)v;
}
static void *wheel_ffb_thread(void *arg) {
    (void)arg;
    unsigned sent = 1000; /* the strength last sent, 1000 = none */
    time_t last = 0;
    int last_open = 1; /* the last scePadOpen result logged */
    for (;;) {
        sleep(2);
        struct stat st;
        if (stat(WFFB_FLAG, &st) != 0) {
            if (g_wffb_h >= 0)
                f_pad_close(g_wffb_h), g_wffb_h = -1;
            sent = 1000;
            continue;
        }
        if (!wffb_setup())
            continue;
        if (g_wffb_h < 0) {
            int32_t user = -1;
            const int ur = f_us_foreground(&user);
            const int h = ur == 0 ? f_pad_open(user, 2, 0, NULL) : ur;
            if (h != last_open)
                wffb_log("scePadOpen(user %#x, special port 2, index 0) -> %#x\n", (unsigned)user, (unsigned)h);
            last_open = h;
            if (h < 0)
                continue;
            g_wffb_h = h, sent = 1000;
        }
        const unsigned pct = wffb_pct();
        const time_t now = time(NULL);
        if (pct != sent || now - last >= 30) {
            if (pct != sent)
                wffb_log("autocentre %u %%\n", pct);
            wffb_autocentre(pct, pct == sent);
            sent = pct, last = now;
        }
    }
    return NULL;
}
