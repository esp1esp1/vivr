/* checks.inc (included by ps5fg.c) - the safety checks a build for other consoles needs (HANDOFF item 57).
 *  one_verify_game: called by m2inj (M2INJ_VERIFY) the moment the game is linked, BEFORE it writes anything: the
 *    game's code must hash to the build these addresses were made for (fingerprint.h from
 *    native/tools/eboot_fingerprint.py) and the code cave must still be empty. It reports which of the regions
 *    differs, so a mismatch says where. ONE_DIAG (build.sh DIAG=1, item 58) downgrades a fingerprint mismatch to a
 *    WARNING and also prints the differing bytes - to learn what a tester's build differs in. It does NOT loosen the
 *    per-write guards (m2inj's stub/GOT checks, m3b3c's SetFlip check, the world-wait apply-original and cave-empty
 *    checks, mvview's apply-original check, the exact-value checks below); those stay hard, so nothing is written to
 *    a wrong site. The code cave must still be empty even under ONE_DIAG (a non-empty cave = a module already
 *    resident). Two code changes are then made, with the game stopped, only after every check passed (each also
 *    accepted as already made):
 *    - PSSR off (unless /data/vivr/ps5-fg-keep-pssr): the PSSR availability stub returns 0 (the 13.00 backport's change)
 *      and the game's cached answer of it is cleared (on 13.60 the game has already asked by now), so the game uses
 *      the fallback upscaler (mode 6) whose motion vectors and depth the frame generation reads, not PSSR (mode 5);
 *    - TileHeap shrink: every movabs immediate of its size drops by TILEHEAP_SHRINK, so the game leaves room at
 *      the top of direct memory for the frame generation's buffers, module and GPU pool (reg_shared.h).
 *  tester_dll_ok (ONE_TESTER builds, which carry no Lossless.dll): the player's own Lossless.dll must be in
 *    /data/vivr/ps5-lsfg and be the version this was built and tested with. */
#include "fingerprint.h"
#include <sys/stat.h>
#include "../vivr_dir.h"
#if ONE_DIAG
#include "fingerprint_bytes.h" /* raw game bytes, git-ignored (eboot_fingerprint.py); diagnostic build only */
#endif
#define PRO_SHRINK_DEFAULT_MIB 256 /* pro mode: the TileHeap this much below TILEHEAP_ORIG - TILEHEAP_SHRINK */
/* PSSR kept: as far below (/data/vivr/ps5-fg-pssr-shrink in MiB, 0 = none). With PSSR live the game sizes its blocks
 * outside the TileHeap for a Pro, ~957 MiB more than with PSSR off (memory maps, console 2026-12-04), which left 118
 * MiB at VR start - no eye images, no headset. The TileHeap's own use stayed ~3.2 GiB at 1296p and PSSR 35 % alike
 * (the game's counter 0xe55d3a0), so 4700 - 640 leaves ~880 MiB above it and VR ~760 MiB (eye scale 1.35 + Hmd2) */
#define PSSR_SHRINK_DEFAULT_MIB 640
#define PRO_SHRINK_MAX_MIB 1024

/* PSSR kept at this launch: /data/vivr/ps5-fg-keep-pssr, or a VR launch at the VR resolution PSSR 35 %. Set by
 * one_patch_game (patches.inc), which m2inj runs before this check */
static int g_gp_keep_pssr = 0;
/* a VR launch: on the late recipe (every profile but 13.60's native one) the game check shrinks the TileHeap as the
 * native recipe does, and the module loader leaves the late pool out (patches.inc one_no_pool). Set by one_patch_game
 * (patches.inc), like g_gp_keep_pssr */
static int g_gp_vr = 0;

/* VIVR's one supported game version (PPSA38500). A fingerprint mismatch alone is not "unsupported": a backport of this
 * same version patches bytes in place and still works (the continue path below). So when the fingerprint differs we read
 * the running game's version and only an actual other version, or none readable, is told it is unsupported. */
#define SUPPORTED_GAME_VER "01.002.001"
/* The running game's version, from its param.json "contentVersion" (PS5 apps store the app version there as a string
 * like "01.002.001" - confirmed against ps-pkg-title-renamer's PS5 reader, github.com/bsgonzalezq/ps-pkg-title-renamer).
 * Tried on the running app's and patch's sandbox mounts first (the patch overlays the app at runtime), then the installed
 * patch/app dirs; the first file that holds the field wins. 1 = read into `ver`, else the version is unknown and the
 * caller falls back to the fingerprint result. */
static int read_content_version(char *ver, size_t cap) {
    static const char *const paths[] = {
        "/mnt/sandbox/pfsmnt/" TITLE_ID "-patch0/sce_sys/param.json",
        "/mnt/sandbox/pfsmnt/" TITLE_ID "-app0/sce_sys/param.json",
        "/user/patch/" TITLE_ID "/sce_sys/param.json",
        "/user/app/" TITLE_ID "/sce_sys/param.json",
    };
    if (cap < 2)
        return 0;
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        const int fd = open(paths[i], O_RDONLY);
        if (fd < 0)
            continue;
        static char text[16384];
        const ssize_t n = read(fd, text, sizeof(text) - 1);
        close(fd);
        if (n <= 0)
            continue;
        text[n] = 0;
        const char *at = strstr(text, "\"contentVersion\"");
        if (!at)
            continue;
        at = strchr(at, ':');
        if (!at)
            continue;
        at = strchr(at, '"'); /* the opening quote of the value string */
        if (!at)
            continue;
        at++;
        const char *end = strchr(at, '"');
        if (!end || (size_t)(end - at) >= cap)
            continue;
        memcpy(ver, at, (size_t)(end - at));
        ver[end - at] = 0;
        return 1;
    }
    return 0;
}

int one_verify_game(int pid, uintptr_t base, int native);
int one_verify_game(int pid, uintptr_t base, int native) {
    static uint8_t buf[0x1000];
    const size_t NREG = sizeof(FP_REGIONS) / sizeof(FP_REGIONS[0]);
    uint64_t h = 0xcbf29ce484222325ull;
    int mismatch = 0;
#if ONE_DIAG
    uint32_t cum = 0; /* offset into FP_BYTES */
#endif
    for (size_t r = 0; r < NREG; r++) {
        const uint32_t n = FP_REGIONS[r].len; /* every region fits in one buf (<= 0xe00) */
        if (n > sizeof(buf) || rd((pid_t)pid, base + FP_REGIONS[r].va, buf, n) != 0) {
            out("game check: could not read the game's code at %#x\n", FP_REGIONS[r].va);
            return 0;
        }
        uint64_t rh = 0xcbf29ce484222325ull;
        for (uint32_t i = 0; i < n; i++) {
            rh = (rh ^ buf[i]) * 0x100000001b3ull;
            h = (h ^ buf[i]) * 0x100000001b3ull;
        }
        if (rh != FP_REGION_FNV[r]) {
            mismatch++;
            out("game check: region %u at %#x (+%#x) differs\n", (unsigned)r, FP_REGIONS[r].va, n);
#if ONE_DIAG
            uint32_t d = 0;
            while (d < n && buf[d] == FP_BYTES[cum + d])
                d++;
            char exp[49], act[49];
            for (int k = 0; k < 16 && d + (uint32_t)k < n; k++) {
                snprintf(exp + k * 3, 4, "%02x ", FP_BYTES[cum + d + k]);
                snprintf(act + k * 3, 4, "%02x ", buf[d + k]);
            }
            out("  first differs at +%#x: expected %s| got %s\n", d, exp, act);
#endif
        }
#if ONE_DIAG
        cum += n;
#endif
    }
    /* v0.6: our code no longer needs the whole 8 KiB cave empty - it goes around other mods already in the game's text
     * padding (cave.inc). A module already resident is told by our shared struct's marker. */
    uint64_t magic = 0;
    const int resident = rd((pid_t)pid, base + VA_REG_DATA, &magic, sizeof(magic)) == 0 && magic == REG_MAGIC;
    const int cave_ok = !resident && one_cave_compute((pid_t)pid, base);
    const int fp_ok = h == FP_HASH && mismatch == 0;
    uint64_t pssr = 0;
    const int pssr_read = rd((pid_t)pid, base + FP_PSSR_VA, &pssr, 8) == 0;
    uint64_t pssr_flag = 0;
    const int flag_ok = rd((pid_t)pid, base + FP_PSSR_FLAG_VA, &pssr_flag, 8) == 0 && (pssr_flag & 0xfe) == 0;
    enum { NTH = sizeof(FP_TILEHEAP_SITES) / sizeof(FP_TILEHEAP_SITES[0]) };
    const uint64_t th_small = (uint64_t)(TILEHEAP_ORIG - TILEHEAP_SHRINK);
    /* pro mode shrinks further (below); the lowest size it can ask for, accepted as already made */
    const uint64_t th_floor = th_small - ((uint64_t)PRO_SHRINK_MAX_MIB << 20);
    uint64_t th[NTH];
    /* every site the same size, the game's own or smaller (the "GPU memory -1 GiB" patch, or our own shrink) */
    int th_ok = 1;
    for (size_t i = 0; i < NTH; i++)
        th_ok = th_ok && rd((pid_t)pid, base + FP_TILEHEAP_SITES[i], &th[i], 8) == 0 && th[i] == th[0] &&
                th[i] <= (uint64_t)TILEHEAP_ORIG && th[i] >= th_floor;
    out("game check: code fingerprint %016lx (expected %016lx), %d region(s) differ, code area %s, PSSR stub %s "
        "(answer %s), TileHeap %s%ld MiB\n",
        (unsigned long)h, (unsigned long)FP_HASH, mismatch,
        resident ? "ALREADY HOLDS frame generation" : cave_ok ? "has room for ours" : "has NO ROOM for ours",
        !pssr_read                  ? "UNKNOWN"
        : pssr == FP_PSSR_OFF_HEAD  ? "off"
        : pssr == FP_PSSR_ORIG_HEAD ? "the game's own"
                                    : "UNEXPECTED",
        !flag_ok ? "UNKNOWN" : pssr_flag & 1 ? "PSSR, cached" : "none cached", th_ok ? "" : "UNKNOWN ",
        (long)(th[0] >> 20));
    /* The fingerprint is a REPORT now, not a gate (2026-11-30): a backport patches bytes in place, so every address we
     * write stays valid while the fingerprints differ. What must hold is (a) no module already resident, and room for
     * our code in the text padding (cave.inc, v0.6: around other mods, not "the whole cave empty") and (b) every
     * individual write site still has its expected original bytes - m2inj's stub/GOT checks,
     * m3b3c's SetFlip check, mvview's apply-original and the world-wait stub all refuse on their own. Anything at a
     * site we do not recognise is skipped, so a foreign build gets "nothing done", not a half-patched game. */
    if (resident) {
        out("game check: frame generation is already resident in this game process -> refusing\n");
        return 0;
    }
    if (!cave_ok) {
        out("game check: no room for frame generation's code (the code area lines say what uses it) -> refusing\n");
        return 0;
    }
    /* 13.60 with the game's own eboot (native: m2inj picked FW_1360_NATIVE from the eboot's SDK version) turns PSSR off
     * and shrinks the TileHeap below, so those sites must hold values we know, even in a diagnostic build. The game's
     * own PSSR stub is accepted only there: on every other profile PSSR stays the launch-time patches' business
     * (patches.inc: PSSR off, or /data/vivr/ps5-fg-keep-pssr with GPU memory -1 GiB) and nothing below runs. */
    if (native && !(pssr_read && (pssr == FP_PSSR_OFF_HEAD || pssr == FP_PSSR_ORIG_HEAD) && flag_ok && th_ok)) {
        out("game check: 13.60 with the game's own eboot, but the PSSR stub, its cached answer or the TileHeap size is "
            "not as expected -> refusing\n");
        return 0;
    }
#if !ONE_DIAG
    if (!fp_ok)
        out("game check: a different build or backport (the fingerprint differs). Continuing: every write is checked\n"
            "  against its own original bytes first; unrecognised sites are skipped.\n");
    else
        out("game check: the build this was made for\n");
#else
    if (!fp_ok)
        out("game check: DIAGNOSTIC BUILD - the code differs, continuing anyway (per-site guards still apply).\n");
    else
        out("game check: the build this was made for\n");
#endif
    /* Wrong game version (2026-12-06): the fingerprint differs, so read the game's version and tell the player once per
     * launch if it is not the one VIVR supports. A known backport that reads 01.002.001 is NOT told it is unsupported
     * (its fingerprint differs but it works). The continue/refuse behaviour is unchanged - this only notifies. */
    if (!fp_ok) {
        char ver[32];
        const int have = read_content_version(ver, sizeof(ver));
        if (have && strcmp(ver, SUPPORTED_GAME_VER) == 0) {
            out("game check: the fingerprint differs but the game version reads " SUPPORTED_GAME_VER " (a known backport) "
                "- supported\n");
        } else {
            char msg[256];
            if (have) {
                out("game check: the game version is %s, not the supported " SUPPORTED_GAME_VER " - VIVR is unlikely to "
                    "load\n", ver);
                snprintf(msg, sizeof(msg), "VIVR: this game version (%s) is not supported.\nVIVR needs " SUPPORTED_GAME_VER
                         " - update the game, or expect VIVR not to load.", ver);
            } else {
                out("game check: the game version could not be read and the fingerprint differs from "
                    SUPPORTED_GAME_VER " - VIVR is unlikely to load\n");
                snprintf(msg, sizeof(msg), "VIVR: this game build is not the supported one (" SUPPORTED_GAME_VER ").\n"
                         "Update the game, or expect VIVR not to load.");
            }
            notify(msg);
        }
    }
    /* A VR launch on the late recipe (every profile but 13.60's native one, which shrinks below): the TileHeap as the
     * native recipe has it - TILEHEAP_ORIG - TILEHEAP_SHRINK, PSSR_SHRINK_DEFAULT_MIB further with PSSR kept - so the
     * VR thread's eye images and the headset's buffers fit after the game's blocks. Issue #6 (a base PS5 on 10.40,
     * 2026-12-07): with "GPU memory -1 GiB" alone (5212 MiB) 32 MiB was left when the VR thread makes the eye images -
     * stereo failed at every scale, the reprojection buffer with 0x80020023; at 4700 MiB 544 MiB: eye images at scale
     * 1.10, 90 Hz, 8283 frames. Issue #3 (a Pro on 13.40, PSSR 45 % kept, 2026-12-08): 1020 MiB free after the game's
     * 5212 MiB block, the game gone after start-up step 7. The TileHeap's peak use in the world is ~4.2 GiB (the
     * pro-mode note below); the native recipe runs PSSR kept at 4060. */
    if (!native && g_gp_vr) {
        const int vr_kept = g_gp_keep_pssr && pssr_read && pssr == FP_PSSR_ORIG_HEAD;
        const uint64_t vr_th = th_small - (vr_kept ? (uint64_t)PSSR_SHRINK_DEFAULT_MIB << 20 : 0);
        if (!th_ok) {
            out("game check: VR launch: the TileHeap sites do not all hold one known size - left as they are (the "
                "headset may get no memory for its eye images)\n");
        } else if (th[0] > vr_th) {
            uintptr_t th_at[NTH];
            uint64_t th_val[NTH];
            for (size_t i = 0; i < NTH; i++) {
                th_at[i] = base + FP_TILEHEAP_SITES[i];
                th_val[i] = vr_th;
            }
            int done = set_ptrs((pid_t)pid, NTH, th_at, th_val, th, th) == 0;
            for (size_t k = 0; k < NTH && done; k++) {
                uint64_t now = 0;
                done = rd((pid_t)pid, th_at[k], &now, 8) == 0 && now == th_val[k];
            }
            if (done)
                out("game check: VR launch: TileHeap %ld -> %ld MiB (%sroom for the headset's eye images)\n",
                    (long)(th[0] >> 20), (long)(vr_th >> 20), vr_kept ? "PSSR kept; " : "");
            else
                out("game check: VR launch: the TileHeap could not be changed - left at %ld MiB (the headset may get "
                    "no memory for its eye images)\n", (long)(th[0] >> 20));
        }
    }
    if (!native)
        return 1;
    /* main's PSSR ON (/data/vivr/ps5-fg-keep-pssr, patches.inc): PSSR stays live and #73's hooks read PSSR's apply, so the
     * stub and its cached answer are left alone; the TileHeap shrink below makes room for PSSR's ~1 GiB too (it goes
     * further than the "GPU memory -1 GiB" patch main switches on for it, which the check above accepts as a start).
     * After idarius's c795080 (#26 review). */
    struct stat ks;
    const int kept = g_gp_keep_pssr && pssr == FP_PSSR_ORIG_HEAD;
    /* pro mode (patches.inc): the stub and its cached answer are the game's "is this a Pro" for every Pro feature;
     * PSSR alone is out by the launch-time "pro-mode" patch, so both stay as they are - only if that patch is really in
     * (else PSSR would be live under frame generation): the PSSR resolver's "or byte [rbx],0x10" is a nop */
    static const uint8_t PRO_NOP[3] = {0x0f, 0x1f, 0x00};
    uint8_t pro_now[3] = {0};
    const int pro = !kept && pssr == FP_PSSR_ORIG_HEAD && stat(VIVR_DIR "ps5-fg-patch-pro-mode", &ks) == 0 &&
                    !g_gp_keep_pssr &&
                    rd((pid_t)pid, base + 0x62e5f1au, pro_now, sizeof(pro_now)) == 0 &&
                    memcmp(pro_now, PRO_NOP, sizeof(PRO_NOP)) == 0;
    /* pro mode takes ~1.1 GiB more direct memory than base (console 2026-12-09: 128 MiB free at VR start against
     * 1210, and the headset's 96 MiB reprojection buffer failed), so the TileHeap gives more back: the number in the
     * pro-mode file in MiB, PRO_SHRINK_DEFAULT_MIB without one (the TileHeap's peak use measured in the base mode's
     * world: 4.2 GiB; 4700 - 256 stays above it). PSSR kept: the same, PSSR_SHRINK_DEFAULT_MIB or
     * /data/vivr/ps5-fg-pssr-shrink's number (0 = none) */
    uint64_t th_target = th_small;
    if (pro || kept) {
        long extra = pro ? PRO_SHRINK_DEFAULT_MIB : PSSR_SHRINK_DEFAULT_MIB;
        FILE *pf = fopen(pro ? VIVR_DIR "ps5-fg-patch-pro-mode" : VIVR_DIR "ps5-fg-pssr-shrink", "r");
        char pt[16] = {0};
        if (pf) {
            if (fgets(pt, sizeof(pt), pf) && pt[0] >= '0' && pt[0] <= '9') {
                const long v = strtol(pt, NULL, 10);
                if (v >= 16 || (kept && v == 0)) /* pro mode: "1" (or empty) = on, the default */
                    extra = v;
            }
            fclose(pf);
        }
        extra = extra < 0 ? 0 : extra > PRO_SHRINK_MAX_MIB ? PRO_SHRINK_MAX_MIB : extra;
        th_target = th_small - ((uint64_t)extra << 20);
    }
    uintptr_t at[2 + NTH];
    uint64_t val[2 + NTH], old[2 + NTH];
    size_t n = 0;
    if (pssr == FP_PSSR_ORIG_HEAD && !kept && !pro) {
        at[n] = base + FP_PSSR_VA;
        old[n] = pssr;
        val[n++] = FP_PSSR_OFF_HEAD;
    }
    if ((pssr_flag & 1) && !kept && !pro) {
        at[n] = base + FP_PSSR_FLAG_VA;
        old[n] = pssr_flag;
        val[n++] = pssr_flag & ~UINT64_C(0xff);
    }
    for (size_t i = 0; i < NTH; i++)
        if (th[i] != th_target) {
            at[n] = base + FP_TILEHEAP_SITES[i];
            old[n] = th[i];
            val[n++] = th_target;
        }
    if (n == 0)
        return 1;
    /* all or none, each site re-read under the stop: the game may set its cached PSSR answer after the read above */
    int done = set_ptrs((pid_t)pid, n, at, val, old, old) == 0;
    for (size_t k = 0; k < n && done; k++) {
        uint64_t now = 0;
        done = rd((pid_t)pid, at[k], &now, 8) == 0 && now == val[k];
    }
    if (!done) {
        out("game check: could not make the code changes (%s, TileHeap shrink): not touching the game further. "
            "Close it before it gets further.\n", kept ? "PSSR kept" : pro ? "pro mode" : "PSSR off");
        return 0;
    }
    out("game check: %s, TileHeap %ld -> %ld MiB (%zu code changes)\n",
        kept ? "PSSR kept" : pro ? "pro mode (PSSR off, the Pro check kept)" : "PSSR off", (long)(th[0] >> 20),
        (long)(th_target >> 20), n);
    return 1;
}

#if ONE_TESTER
#define DLL_PATH VIVR_DIR "ps5-lsfg/Lossless.dll"
#define DLL_SIZE 7521280ull
#define DLL_FNV 0xf472bfac9b8e3813ull /* Lossless Scaling 3.2.2.0's Lossless.dll */
static int tester_dll_ok(void) {
    const int fd = open(DLL_PATH, O_RDONLY);
    if (fd < 0) {
        out("No Lossless.dll in " VIVR_DIR "ps5-lsfg (your own, Lossless Scaling 3.2.2.0, from its Steam folder, copied over "
            "FTP). ");
        return 0;
    }
    static uint8_t buf[1 << 16];
    uint64_t h = 0xcbf29ce484222325ull, size = 0;
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        size += (uint64_t)n;
        for (ssize_t i = 0; i < n; i++)
            h = (h ^ buf[i]) * 0x100000001b3ull;
    }
    close(fd);
    if (size != DLL_SIZE || h != DLL_FNV) {
        out("This Lossless.dll (%lu bytes, id %016lx) is not the version this build was tested with (Lossless Scaling "
            "3.2.2.0: %lu bytes, id %016lx). ",
            (unsigned long)size, (unsigned long)h, (unsigned long)DLL_SIZE, (unsigned long)DLL_FNV);
        return 0;
    }
    out("Lossless.dll: Lossless Scaling 3.2.2.0, OK\n");
    return 1;
}
#endif
