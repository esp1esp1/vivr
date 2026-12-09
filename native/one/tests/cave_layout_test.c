/* Host test for cave_layout.h (v0.6): where frame generation's three pieces go in the game's text padding.
 *   bash native/one/tests/run_cave_layout_test.sh */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../cave_layout.h"
#include "../game_patches.h"       /* the built-in patches' lines (case 9) */
#include "../../m2r/reg_shared.h" /* the VR camera stub's usual place and size */

static int g_fail;
#define CHECK(c, ...)                                                                                                   \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            g_fail++;                                                                                                  \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

static uint8_t area[CL_HI - CL_LO];
#define REGHOOK_LEN 3885u /* native/m2r/reghook_blob.h reghook_blob_len */
#define THREAD_LEN 2068u
#define STUBS_LEN 53u

static void fill(uint32_t va, uint32_t len, uint8_t v) {
    for (uint32_t x = va; x < va + len; x++)
        if (x >= CL_LO && x < CL_HI) /* "First person" starts at 0x8f692e0, below the area */
            area[x - CL_LO] = v;
}
static void pieces(struct cl_piece *p) {
    p[0] = (struct cl_piece){"reghook", 0x8f6a000u, REGHOOK_LEN, 0};
    p[1] = (struct cl_piece){"threadblob", 0x8f6b000u, THREAD_LEN, 0};
    p[2] = (struct cl_piece){"stubs", 0x8f6af80u, STUBS_LEN, 0};
}
static int overlaps(uint32_t a, uint32_t al, uint32_t b, uint32_t bl) { return a < b + bl && b < a + al; }
/* every piece inside the area, clear of the others, clear of [va, va+len) by the margin */
static void check_clear(const struct cl_piece *p, uint32_t va, uint32_t len, const char *what) {
    for (int k = 0; k < 3; k++) {
        CHECK(p[k].va >= CL_LO && p[k].va + p[k].len <= CL_HI, "%s inside the area (%#x)", p[k].name, p[k].va);
        CHECK(!overlaps(p[k].va, p[k].len, va - CL_MARGIN, len + 2 * CL_MARGIN), "%s at %#x clear of %s",
              p[k].name, p[k].va, what);
        for (int q = 0; q < k; q++)
            CHECK(!overlaps(p[k].va, p[k].len, p[q].va, p[q].len), "%s and %s do not overlap", p[k].name, p[q].name);
    }
}
/* VI-Patch's five pieces with their bytes (non-zero, with a zero-data tail in the Weather fix) */
static void vipatch_all(void) {
    for (size_t k = 0; k < CL_NKNOWN; k++)
        fill(CL_KNOWN[k].va, CL_KNOWN[k].len, 0x90);
    fill(0x8f6a400u + 440u, 506u - 440u, 0); /* its data at the end reads zero until the game writes it */
}

int main(void) {
    struct cl_piece p[3];
    struct cl_range extra[CL_MAX_EXTRA];
    const char *who[CL_NKNOWN];

    /* 1. a fresh game: everything at its usual place */
    memset(area, 0, sizeof(area));
    pieces(p);
    CHECK(cl_pad_byte(area) == 0, "fresh padding is zero");
    CHECK(cl_place(area, 0, extra, 0, p, 3) < 0, "fresh: all placed");
    CHECK(p[0].va == 0x8f6a000u && p[1].va == 0x8f6b000u && p[2].va == 0x8f6af80u, "fresh: usual places %#x %#x %#x",
          p[0].va, p[1].va, p[2].va);

    /* 2. Blossy's 13.60 Pro: the Weather fix baked in at 0x8f6a400..0x8f6a5b8 - the launch hook moves, the rest stays */
    memset(area, 0, sizeof(area));
    fill(0x8f6a400u, 440u, 0x48);
    int nk = cl_known_present(area, 0, extra, (int)CL_NKNOWN, who);
    CHECK(nk == 1 && extra[0].va == 0x8f6a400u && extra[0].len == 506u, "the Weather fix is known (%d)", nk);
    pieces(p);
    CHECK(cl_place(area, 0, extra, nk, p, 3) < 0, "Weather fix: all placed");
    CHECK(p[0].va != 0x8f6a000u && (p[0].va % CL_ALIGN) == 0, "the launch hook moved to an aligned place (%#x)",
          p[0].va);
    CHECK(p[1].va == 0x8f6b000u && p[2].va == 0x8f6af80u, "loader and counters stay (%#x %#x)", p[1].va, p[2].va);
    check_clear(p, 0x8f6a400u, 506u, "the Weather fix");

    /* 3. every VI-Patch piece (its zero tail included through the known table), no XML: still room */
    memset(area, 0, sizeof(area));
    vipatch_all();
    nk = cl_known_present(area, 0, extra, (int)CL_NKNOWN, who);
    CHECK(nk == (int)CL_NKNOWN, "all VI-Patch pieces known (%d)", nk);
    pieces(p);
    CHECK(cl_place(area, 0, extra, nk, p, 3) < 0, "all VI-Patch: all placed");
    for (size_t k = 0; k < CL_NKNOWN; k++)
        check_clear(p, CL_KNOWN[k].va, CL_KNOWN[k].len, CL_KNOWN[k].who);

    /* 4. the same plus the owner's community XML code patches below the cave, all on: written ranges given as extra */
    {
        static const struct cl_range xml[] = {{0x8f692e0u, 156u}, {0x8f69380u, 126u}, {0x8f69580u, 378u},
                                              {0x8f69700u, 233u}, {0x8f69800u, 893u}, {0x8f69b80u, 1127u}};
        for (size_t i = 0; i < sizeof(xml) / sizeof(xml[0]); i++) {
            fill(xml[i].va, xml[i].len, 0x55);
            extra[nk + (int)i] = xml[i];
        }
        pieces(p);
        const int bad = cl_place(area, 0, extra, nk + 6, p, 3);
        /* free stretches left: ~416 B, ~4640 B (between the Weather fix and Unlock hidden settings) and ~1688 B - the
         * launch hook (3877 B) takes the big one, and the module loader (2068 B) fits nowhere: told, not forced */
        CHECK(bad == 1 && p[1].va == 0 && p[0].va >= 0x8f6a600u, "all VI-Patch + all XML code: no room for the module "
              "loader (bad %d, launch hook at %#x)", bad, p[0].va);
    }

    /* 5. a full area: the first piece has no room */
    memset(area, 0x77, sizeof(area));
    fill(CL_LO, 64, 0); /* a little padding, so 0x77 is not mistaken for it */
    memset(area + 64, 0x77, sizeof(area) - 64);
    pieces(p);
    CHECK(cl_place(area, 0, extra, 0, p, 3) == 0, "full: no room for the first piece");

    /* 6. a repack padded with 0xcc: the padding byte is found, everything at its usual place */
    memset(area, 0xcc, sizeof(area));
    pieces(p);
    CHECK(cl_pad_byte(area) == 0xcc, "0xcc padding found");
    CHECK(cl_place(area, 0xcc, extra, 0, p, 3) < 0 && p[0].va == 0x8f6a000u, "0xcc padding: usual places");

    /* 7. zero data inside a written XML entry: kept clear through its line range, not just its non-zero bytes */
    memset(area, 0, sizeof(area));
    fill(0x8f6a000u, 16u, 0x11); /* an entry at the usual place of the launch hook: 16 code bytes ... */
    struct cl_range one = {0x8f6a000u, 400u}; /* ... and a 384-byte zero table after them, all one line */
    pieces(p);
    CHECK(cl_place(area, 0, &one, 1, p, 3) < 0, "XML with zero data: all placed");
    check_clear(p, one.va, one.len, "the XML entry's whole line");

    /* 8. the Graphics settings tab's code (gfxtab.inc, 303 bytes: the tab copy, the label lookup, the title fallback, usual place 0x8f6b9c0), placed after ours */
    {
        struct cl_piece gt = {"gfxtab", 0x8f6b9c0u, 303u, 0};
        memset(area, 0, sizeof(area)); /* a fresh game: its usual place, ours at theirs */
        pieces(p);
        CHECK(cl_place(area, 0, extra, 0, p, 3) < 0 && cl_place_one_more(area, 0, extra, 0, p, 3, &gt) &&
              gt.va == 0x8f6b9c0u && p[0].va == 0x8f6a000u && p[1].va == 0x8f6b000u, "gfxtab: usual places (%#x)", gt.va);
        /* upstream's Pro: Field of view + the Weather fix written, the PS Patch System file's ranges kept clear -
         * ours move, the tab's code goes where room is left, clear of everything */
        static const struct cl_range pro[] = {{0x8f6a270u, 302u}, {0x8f6a400u, 506u}, {0x8f6bfa8u, 80u},  {0x8f692e0u, 156u},
                                              {0x8f69380u, 126u}, {0x8f69580u, 378u}, {0x8f69700u, 233u}, {0x8f69800u, 893u},
                                              {0x8f69b80u, 1127u}};
        const int npro = (int)(sizeof(pro) / sizeof(pro[0]));
        for (int i = 0; i < 3; i++)
            fill(pro[i].va, pro[i].len, 0x90);
        for (int i = 0; i < npro; i++)
            extra[i] = pro[i];
        pieces(p);
        gt.va = 0;
        const int bad = cl_place(area, 0, extra, npro, p, 3);
        const int ok = bad < 0 && cl_place_one_more(area, 0, extra, npro, p, 3, &gt);
        CHECK(ok, "gfxtab on the Pro's layout: placed (bad %d)", bad);
        CHECK(p[0].va == 0x8f6a640u && p[1].va == 0x8f6b580u && p[2].va == 0x8f69440u,
              "ours where they are without the tab (%#x %#x %#x)", p[0].va, p[1].va, p[2].va);
        for (int i = 0; ok && i < npro; i++)
            CHECK(!overlaps(gt.va, gt.len, pro[i].va - CL_MARGIN, pro[i].len + 2 * CL_MARGIN), "gfxtab at %#x clear of %#x",
                  gt.va, pro[i].va);
        for (int k = 0; ok && k < 3; k++)
            CHECK(!overlaps(gt.va, gt.len, p[k].va - CL_MARGIN, p[k].len + 2 * CL_MARGIN), "gfxtab at %#x clear of %s",
                  gt.va, p[k].name);
        printf("gfxtab on the Pro's layout: %#x..%#x\n", gt.va, gt.va + gt.len);
        /* no room: the tab is left out, ours are placed as before */
        memset(area, 0, sizeof(area));
        fill(CL_LO, 0x8f6a000u - 32u - CL_LO, 0x55);
        fill(0x8f6b000u + THREAD_LEN + 32u, CL_HI - (0x8f6b000u + THREAD_LEN + 32u), 0x55);
        pieces(p);
        gt.va = 0;
        CHECK(cl_place(area, 0, extra, 0, p, 3) < 0 && !cl_place_one_more(area, 0, extra, 0, p, 3, &gt) && gt.va == 0,
              "gfxtab: no room, ours placed");
    }

    /* 9. VIVR: the tab's code with the built-in patches' own code in the padding (game_patches.h: the VR camera,
     * PSSR, square pixels, haze, first-person and the rest) and the VR camera stub as the fourth piece, the way
     * cave.inc places them: the lines written count as taken whether their bytes are zero or not. No built-in patch
     * (a flat launch as shipped), each one alone, all of them at once (more than any launch has: a VR launch's set
     * is among them) and 2000 mixes in between: ours have room, the tab has a place, clear of every line and of
     * our four by the margin. */
    {
        enum { NB = sizeof(GP_PATCHES) / sizeof(GP_PATCHES[0]) };
        uint32_t rnd = 0x2545f491u, at_none = 0, at_all = 0;
        int lines_all = 0, moved = 0;
        for (int run = 0; run < 2 + NB + 2000; run++) {
            uint8_t on[NB];
            for (int i = 0; i < NB; i++) {
                rnd = rnd * 1664525u + 1013904223u;
                on[i] = run == 0 ? 0 : run == 1 ? 1 : run < 2 + NB ? i == run - 2 : (rnd >> 24) & 1;
            }
            memset(area, 0, sizeof(area));
            int ne = 0;
            for (int i = 0; i < NB; i++)
                for (uint32_t l = 0; on[i] && l < GP_PATCHES[i].nlines; l++) {
                    const struct gp_line *ln = &GP_PATCHES[i].lines[l];
                    const uint32_t va = ln->addr - 0x400000u;
                    if (va >= CL_HI || va + ln->len <= CL_LO)
                        continue;
                    CHECK(ne + 4 < CL_MAX_EXTRA, "run %d: the lines fit cave.inc's list", run);
                    if (ne + 4 >= CL_MAX_EXTRA)
                        break;
                    for (uint32_t x = 0; x < ln->len; x++)
                        if (va + x >= CL_LO && va + x < CL_HI)
                            area[va + x - CL_LO] = ln->patch[x];
                    extra[ne].va = va, extra[ne].len = ln->len, ne++;
                }
            struct cl_piece v[4], gt = {"gfxtab", 0x8f6b9c0u, 303u, 0};
            pieces(v);
            v[3] = (struct cl_piece){"camstub", VR_CAM_STUB_PREF, VR_CAM_STUB_LEN, 0};
            const int bad = cl_place(area, 0, extra, ne, v, 4);
            CHECK(bad < 0, "run %d: ours placed with the built-in patches (bad %d)", run, bad);
            if (bad >= 0)
                continue;
            const int ok = cl_place_one_more(area, 0, extra, ne, v, 4, &gt);
            CHECK(ok && gt.va >= CL_LO && gt.va + gt.len <= CL_HI, "run %d: gfxtab placed (%#x)", run, gt.va);
            for (int i = 0; ok && i < ne; i++)
                CHECK(!overlaps(gt.va, gt.len, extra[i].va - CL_MARGIN, extra[i].len + 2 * CL_MARGIN),
                      "run %d: gfxtab at %#x clear of the line at %#x", run, gt.va, extra[i].va);
            for (int k = 0; ok && k < 4; k++)
                CHECK(!overlaps(gt.va, gt.len, v[k].va - CL_MARGIN, v[k].len + 2 * CL_MARGIN),
                      "run %d: gfxtab at %#x clear of %s at %#x", run, gt.va, v[k].name, v[k].va);
            moved += gt.va != gt.pref;
            if (run == 0)
                at_none = gt.va;
            if (run == 1) {
                at_all = gt.va, lines_all = ne;
                printf("every built-in patch (%d lines in the padding): launch hook %#x, module loader %#x, counters %#x, "
                       "camera stub %#x\n", ne, v[0].va, v[1].va, v[2].va, v[3].va);
            }
        }
        CHECK(at_none == 0x8f6b9c0u, "gfxtab with no built-in patch: its usual place (%#x)", at_none);
        printf("gfxtab with no built-in patch %#x, with every one (%d lines) %#x; moved in %d of %d runs\n", at_none,
               lines_all, at_all, moved, 2 + NB + 2000);
    }

    printf("%s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
