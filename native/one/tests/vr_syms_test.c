/* Host test of the PS VR2 exports' answer (native/vr_syms.h): what the loader writes, the module reads back. */
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define VIVR_DIR "/data/vivr/"
#include "../../vr_syms.h"

int main(void) {
    struct vr_syms a, b;
    char text[VR_SYMS_TEXT_MAX];
    memset(&a, 0, sizeof(a));
    a.nonce = 0x1234abcdef01ull;
    a.base[0] = 0x801bc8000ull;
    a.base[1] = 0x8042a4000ull;
    for (int i = 0; i < VR_SYMS_N; i++)
        a.addr[i] = a.base[VR_SYM_LIB(i)] + 0x1000u * (uint64_t)(i + 1);
    a.addr[3] = 0;                      /* a name the firmware does not export */
    a.addr[5] = 0xffffffffffffffffull;  /* 16 digits */
    const size_t n = vr_syms_format(&a, text, sizeof(text));
    assert(n && n == strlen(text) && n < VR_SYMS_TEXT_MAX / 2); /* the longest answer fits with room to spare */
    assert(vr_syms_parse(text, &b) && memcmp(&a, &b, sizeof(a)) == 0);
    assert(strncmp(text, "vr-syms 1234abcdef01\nlibSceHmd2.sprx 801bc8000\n", 46) == 0);

    /* the request is the answer's first line */
    uint64_t nonce = 0;
    assert(vr_syms_take("vr-syms 1234abcdef01\n", "vr-syms", &nonce) && nonce == a.nonce);
    assert(!vr_syms_take("1\n", "vr-syms", &nonce) && !vr_syms_take("vr-syms \n", "vr-syms", &nonce));
    assert(!vr_syms_take("vr-syms 12", "vr-syms", &nonce));                   /* no line end: half written */
    assert(!vr_syms_take("vr-syms 11111111111111111\n", "vr-syms", &nonce)); /* 17 digits */

    /* half an answer, a name out of place, no "end": refused and zeroed */
    char cut[VR_SYMS_TEXT_MAX];
    for (size_t k = 0; k < n; k++) {
        memcpy(cut, text, k);
        cut[k] = 0;
        assert(!vr_syms_parse(cut, &b) && b.nonce == 0 && b.addr[0] == 0);
    }
    memcpy(cut, text, n + 1);
    char *p = strstr(cut, "sceHmd2Open ");
    assert(p);
    p[7] = 'o';
    assert(!vr_syms_parse(cut, &b));
    memcpy(cut, text, n + 1);
    strcat(cut, "more\n");
    assert(!vr_syms_parse(cut, &b));
    assert(!vr_syms_format(&a, cut, 64)); /* too small a buffer */

    /* the names: Hmd2's first, the tracker's from VR_SYM_TRK_QUERY, none twice */
    for (int i = 0; i < VR_SYMS_N; i++) {
        assert(strncmp(k_vr_sym_names[i], VR_SYM_LIB(i) ? "sceVrTracker2" : "sceHmd2", VR_SYM_LIB(i) ? 13 : 7) == 0);
        for (int j = 0; j < i; j++)
            assert(strcmp(k_vr_sym_names[i], k_vr_sym_names[j]) != 0);
    }
    assert(VR_SYMS_N == 18 && VR_SYM_TRK_QUERY == 14);
    printf("vr_syms_test: ok (%zu bytes)\n", n);
    return 0;
}
