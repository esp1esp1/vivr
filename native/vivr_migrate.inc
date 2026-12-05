/* vivr_migrate.inc - move an older install's files out of /data's root into VIVR_DIR (native/vivr_dir.h), once, at the
 * start of the launcher (native/auto/ps5fg_auto.c) and the loader (native/one/ps5fg.c). Idempotent and cheap: with
 * nothing of ours in the root it only makes the folder. Ours are the ps5-fg-* switches, logs and locks plus the named
 * roots below; the prebuilt Vulkan driver's own files (driver/prebuilt/libps5vk.ps5.a) stay in the root - it writes
 * them there by absolute path and this build does not own them. Other tools' folders (the PS Patch System's
 * /data/user) do not match our names and are left alone. Only libc/POSIX. */
#pragma once
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

/* ours in /data's root: every ps5-fg-* entry and these other names/prefixes. Built from the /data/ps5-* paths the
 * code used before the move (git grep -o '/data/ps5-[A-Za-z0-9_.-]*' over native). */
static const char *const VIVR_OURS[] = {
    "ps5-fg-",         /* every switch, log and lock of the loader, the launcher and the in-game menu */
    "ps5-lsfg",        /* the module folder (Lossless.dll, module.img) and the module's own ps5-lsfg-*.txt logs */
    "ps5-vr.txt", "ps5-vr-prev.txt", "ps5-worker.txt", "ps5-hotas.txt",
    "ps5-cal-", "ps5-cap-", "ps5-mv-", "ps5-up-",
    "ps5-chain.txt", "ps5-dcb.", "ps5-fwprobe", "ps5-golden.txt", "ps5-heap.txt",
    "ps5-m3b2-ran.txt", "ps5-m3b2b-ran.txt", "ps5-mod-ran.txt",
    "ps5-peek.bin", "ps5-probe", "ps5-pssroff", "ps5-replica.txt",
    "ps5-timing.txt", "ps5-vi-vr", "ps5-vk-ok.txt",
};
/* the prebuilt Vulkan driver writes these in /data's root by absolute path: leave them there. The "ps5-lsfg" prefix
 * above would otherwise take agc/dbg, so these win. */
static const char *const VIVR_DRIVER[] = {
    "ps5-lsfg-agc.txt", "ps5-lsfg-dbg.txt", "ps5-isa", "ps5-devmem.txt", "ps5-hang",
};

static int vivr_starts(const char *s, const char *pfx) {
    return strncmp(s, pfx, strlen(pfx)) == 0;
}
static int vivr_is_ours(const char *name) {
    for (size_t i = 0; i < sizeof(VIVR_DRIVER) / sizeof(VIVR_DRIVER[0]); i++)
        if (vivr_starts(name, VIVR_DRIVER[i]))
            return 0;
    for (size_t i = 0; i < sizeof(VIVR_OURS) / sizeof(VIVR_OURS[0]); i++)
        if (vivr_starts(name, VIVR_OURS[i]))
            return 1;
    return 0;
}
/* log may be NULL; its signature matches the loader's out() and the launcher's logf_() */
static void vivr_migrate(void (*log)(const char *fmt, ...)) {
    (void)mkdir(VIVR_DIR_NAME, 0777);
    DIR *d = opendir("/data");
    if (!d)
        return;
    int moved = 0;
    char skipped[256];
    size_t sn = 0;
    skipped[0] = 0;
    for (struct dirent *e; (e = readdir(d)) != NULL;) {
        const char *name = e->d_name;
        if (!vivr_is_ours(name))
            continue;
        char src[320], dst[320];
        snprintf(src, sizeof(src), "/data/%s", name);
        snprintf(dst, sizeof(dst), VIVR_DIR "%s", name);
        struct stat st, ds;
        if (stat(src, &st) == 0 && S_ISDIR(st.st_mode) && stat(dst, &ds) == 0) {
            /* a folder cannot replace an existing one: leave the root copy and note it */
            const int k = snprintf(skipped + sn, sizeof(skipped) - sn, " %s", name);
            if (k > 0 && (size_t)k < sizeof(skipped) - sn)
                sn += (size_t)k;
            continue;
        }
        if (rename(src, dst) == 0) /* a file's target is replaced: the root one is this newer install's state */
            moved++;
    }
    closedir(d);
    if (log && (moved || sn))
        log("vivr: moved %d file(s) into " VIVR_DIR_NAME "%s%s\n", moved,
            sn ? "; left (folder already there):" : "", skipped);
}
