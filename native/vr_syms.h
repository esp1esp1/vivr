#pragma once
/* The PS VR2 libraries' exports, bound by name (vr.inc vr_bind; the loader's vr_syms_service in ps5fg.c).
 *
 * The module inside the game has no kernel runtime and system library code is execute-only, so it cannot look an
 * export up itself: until now it called libSceHmd2 / libSceVrTracker2 at offsets from a per-firmware table. The loader
 * can: the kernel's module table of the game's process lists every export by NID (kernel_dynlib_dlsym = the NID of
 * the name, then kernel_dynlib_resolve; ps5-payload-sdk crt/kernel.c). So once the module has loaded the two
 * libraries it writes VR_SYMS_REQ (a number of its own), the loader answers in VR_SYMS_ANS with each export's address
 * in the game's process, and the module binds to those - on any firmware that exports these names.
 *
 * The names: each one is in rikleigh/parallax-browser's vr_exports_1360.h (name -> the 13.60 offset VIVR already
 * used), and its NID is in danthespal/Backport's firmware_db export lists of libSceHmd2 / libSceVrTracker2 for
 * 7.20, 10.40, 12.40, 12.60, 12.70 and 13.60 (checked 2026-12-10). 14 of the 18 are also imports of Horizon Call
 * of the Mountain's eboot; the other four (GetFieldOfViewWithoutHandle, ReprojectionDisableVrMode, InternalGazeStart,
 * InternalGazeStop) are named in the PS5 emulator boykopovar/AnyPS5 (libSceHmd2/Export.cpp).
 *
 * The answer, text:
 *   vr-syms <the request's number, hex>
 *   libSceHmd2.sprx <base, hex>            the library's base as the kernel has it, 0 = not loaded
 *   libSceVrTracker2.sprx <base, hex>
 *   <name> <address, hex>                  one line per name, 0 = not found
 *   end
 * Needs VIVR_DIR (vivr_dir.h), <stdint.h>, <stddef.h> and <string.h> before it. C and C++. */

#define VR_SYMS_REQ VIVR_DIR "ps5-fg-vr-syms"
#define VR_SYMS_ANS VIVR_DIR "ps5-fg-vr-syms-ok"
#define VR_SYMS_TEXT_MAX 2048

enum
{
    VR_SYM_INIT = 0,
    VR_SYM_OPEN,
    VR_SYM_FOV,
    VR_SYM_REP_QBUF,
    VR_SYM_REP_QDISP,
    VR_SYM_REP_INIT,
    VR_SYM_REP_ENABLE,
    VR_SYM_REP_DISABLE,
    VR_SYM_REP_BEGIN,
    VR_SYM_REP_PREDICT,
    VR_SYM_REP_SET_PARAM,
    VR_SYM_GAZE_START,
    VR_SYM_GAZE_STOP,
    VR_SYM_GAZE_RESULT,
    VR_SYM_TRK_QUERY, /* libSceVrTracker2's from here */
    VR_SYM_TRK_INIT,
    VR_SYM_TRK_REGISTER,
    VR_SYM_TRK_RESULT,
    VR_SYMS_N
};
#define VR_SYM_LIB(i) ((i) >= VR_SYM_TRK_QUERY ? 1 : 0)

static const char *const k_vr_sym_libs[2] = {"libSceHmd2.sprx", "libSceVrTracker2.sprx"};
/* in the order of the enum, which is the order of the firmware table's offsets (vr.inc k_vr_fw) */
static const char *const k_vr_sym_names[VR_SYMS_N] = {
    "sceHmd2Initialize",
    "sceHmd2Open",
    "sceHmd2GetFieldOfViewWithoutHandle",
    "sceHmd2ReprojectionQueryBufferSizeAlign",
    "sceHmd2ReprojectionQueryDisplayBufferSizeAlign",
    "sceHmd2ReprojectionInitialize",
    "sceHmd2ReprojectionEnableVrMode",
    "sceHmd2ReprojectionDisableVrMode",
    "sceHmd2ReprojectionBeginFrame",
    "sceHmd2ReprojectionGetPredictedDisplayTime",
    "sceHmd2ReprojectionSetParam",
    "sceHmd2InternalGazeStart",
    "sceHmd2InternalGazeStop",
    "sceHmd2GazeGetResult",
    "sceVrTracker2QueryMemory",
    "sceVrTracker2Initialize",
    "sceVrTracker2RegisterDevice",
    "sceVrTracker2GetResult",
};

struct vr_syms
{
    uint64_t nonce;
    uint64_t base[2];
    uint64_t addr[VR_SYMS_N];
};

/* "<word> <hex>\n" appended at *n; 0 when it did not fit */
static int vr_syms_put(char *buf, size_t cap, size_t *n, const char *word, uint64_t v)
{
    const size_t wl = strlen(word);
    char hex[17];
    int k = 0;
    do
    {
        hex[k++] = "0123456789abcdef"[v & 15u];
        v >>= 4;
    } while (v);
    if (*n + wl + 1 + (size_t)k + 1 >= cap)
        return 0;
    memcpy(buf + *n, word, wl);
    *n += wl;
    buf[(*n)++] = ' ';
    while (k)
        buf[(*n)++] = hex[--k];
    buf[(*n)++] = '\n';
    buf[*n] = 0;
    return 1;
}

/* the answer's text; its length, or 0 when buf is too small */
__attribute__((unused)) static size_t vr_syms_format(const struct vr_syms *s, char *buf, size_t cap)
{
    size_t n = 0;
    if (!vr_syms_put(buf, cap, &n, "vr-syms", s->nonce))
        return 0;
    for (int l = 0; l < 2; l++)
        if (!vr_syms_put(buf, cap, &n, k_vr_sym_libs[l], s->base[l]))
            return 0;
    for (int i = 0; i < VR_SYMS_N; i++)
        if (!vr_syms_put(buf, cap, &n, k_vr_sym_names[i], s->addr[i]))
            return 0;
    if (n + 5 >= cap)
        return 0;
    memcpy(buf + n, "end\n", 5);
    return n + 4;
}

/* a line "<word> <hex>" at p: the value and the next line, or NULL when the line is something else */
static const char *vr_syms_take(const char *p, const char *word, uint64_t *v)
{
    const size_t wl = strlen(word);
    if (strncmp(p, word, wl) != 0 || p[wl] != ' ')
        return NULL;
    p += wl + 1;
    uint64_t x = 0;
    int digits = 0;
    for (;; p++, digits++)
    {
        const char c = *p;
        if (c >= '0' && c <= '9')
            x = (x << 4) | (uint64_t)(c - '0');
        else if (c >= 'a' && c <= 'f')
            x = (x << 4) | (uint64_t)(c - 'a' + 10);
        else
            break;
    }
    if (!digits || digits > 16 || *p != '\n')
        return NULL;
    *v = x;
    return p + 1;
}

/* a whole answer (every line in its place, "end" last): 1, else 0 with *s zeroed. text ends in a 0 */
__attribute__((unused)) static int vr_syms_parse(const char *text, struct vr_syms *s)
{
    const char *p = text;
    memset(s, 0, sizeof(*s));
    p = vr_syms_take(p, "vr-syms", &s->nonce);
    for (int l = 0; p && l < 2; l++)
        p = vr_syms_take(p, k_vr_sym_libs[l], &s->base[l]);
    for (int i = 0; p && i < VR_SYMS_N; i++)
        p = vr_syms_take(p, k_vr_sym_names[i], &s->addr[i]);
    if (p && strcmp(p, "end\n") == 0)
        return 1;
    memset(s, 0, sizeof(*s));
    return 0;
}
