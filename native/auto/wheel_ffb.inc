/* wheel_ffb.inc - the wheel's centring spring: a window for the game to ask the pad driver to accept its output reports
 * (owner 2026-12-06: the G29 "still feels tight"). GTA sends no force feedback, so a G29 keeps its stiff power-up
 * spring. In GTA's process scePadSetProcessPrivilege (ioctl 0x80044807) is refused (-1). Starting libScePad in this
 * launcher instead never worked: its start-up hung here (c112n, c112p: the launcher then can't be ended without a
 * reboot) or killed it (c112o). So the call stays in the game (the module's wheel.inc, from its reader thread) and this
 * launcher only opens a window for it: when the module writes "want", the game's authid and capabilities go to the
 * debugger's (the same change raise_rights makes here), "go" tells the module, and once "want" is gone - the call is
 * over - or 4 s have passed, the game's own are put back. Nothing here calls a system library. The ask is granted in
 * that window and the reports are still refused: libScePad's own check on the wheel's handle stops them (TODO.md,
 * driving wheel step 3). Log /data/vivr/ps5-wheel-ffb.txt. */
#include <sys/stat.h>
#include "../vivr_dir.h"

#define WFFB_WANT VIVR_DIR "ps5-fg-wheel-ffb-want"
#define WFFB_GO VIVR_DIR "ps5-fg-wheel-ffb-go"
#define WFFB_LOG VIVR_DIR "ps5-wheel-ffb.txt"
#define WFFB_WINDOW_US 4000000 /* the module gives up waiting after 2.5 s */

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
static int wffb_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}
/* the window: the game's authid and capabilities at the debugger's until the module is done */
static void wffb_window(void) {
    static const uint8_t caps[16] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                                     0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    (void)unlink(WFFB_GO);
    const pid_t game = find_game();
    if (game <= 0 || !alive(game)) {
        wffb_log("the module asked, but no game process is found - nothing raised\n");
        (void)unlink(WFFB_WANT);
        return;
    }
    const uint64_t was_authid = kernel_get_ucred_authid(game);
    uint8_t was_caps[16];
    const int gc = (int)kernel_get_ucred_caps(game, was_caps);
    const int a = (int)kernel_set_ucred_authid(game, AUTHID_DEBUGGER);
    const int c = (int)kernel_set_ucred_caps(game, caps);
    wffb_log("game pid %d: authid %#llx -> the debugger's (%d), capabilities (%d, read %d); now authid %#llx\n", (int)game,
             (unsigned long long)was_authid, a, c, gc, (unsigned long long)kernel_get_ucred_authid(game));
    touch(WFFB_GO);
    int waited;
    for (waited = 0; waited < WFFB_WINDOW_US / 50000 && wffb_exists(WFFB_WANT); waited++)
        usleep(50000);
    (void)unlink(WFFB_GO);
    const int ra = (int)kernel_set_ucred_authid(game, was_authid);
    int rc = -1;
    if (gc == 0)
        rc = (int)kernel_set_ucred_caps(game, was_caps);
    wffb_log("game pid %d: %s after %d ms; the game's own identity back (authid -> %d, capabilities -> %d); now "
             "authid %#llx\n",
             (int)game, waited < WFFB_WINDOW_US / 50000 ? "the module is done" : "the window ran out", waited * 50, ra,
             rc, (unsigned long long)kernel_get_ucred_authid(game));
}
static void *wheel_ffb_thread(void *arg) {
    (void)arg;
    for (;;) {
        sleep(1);
        if (wffb_exists(WFFB_WANT))
            wffb_window();
    }
    return NULL;
}
