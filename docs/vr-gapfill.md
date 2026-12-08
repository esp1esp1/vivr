# VR gap fills on the replay (2026-12-08)

The gaps ("halos") beside near objects: one eye sees background the game frame never rendered, and the eye pass
(`native/m3b3/vrstereo.comp`, the `hole != 0.0` branch) has to make something up. Today it has two fills: BLUR (the
default, `flags` bit 3 clear: a 16-point patch 2..14 eye px into the far surface, +-12 4K rows) and MIRROR (bit 3,
`ps5-fg-vr-fill-mirror`: the far surface reflected about the edge by `hole_d`). The tester plays with MIRROR. This
note tries other fills on the PC replay (`native/tools/replay/README.md`) and scores them. The variants are replay-only; the
ones picked for a headset A/B are in the module behind trial switches (the last section), off by default.

## How to run it again

```bash
R=native/tools/replay
/usr/bin/python3 -I $R/variants/make.py /tmp/gapfill/comp            # every variants/*.glsl -> /tmp/gapfill/comp/<name>.comp
/usr/bin/python3 -I $R/score.py /tmp/gapfill/all mirror=tree:8 blur=tree:0:8 cone-xl=/tmp/gapfill/comp/cone-xl.comp ...
/usr/bin/python3 -I $R/variants/compare.py /tmp/gapfill/all mirror blur cone-xl ... -- blur mirror cone-xl
```

- `variants/make.py` puts a snippet (`variants/<name>.glsl`) in place of the tree's two fill branches, and
  `variants/helpers.glsl` in front of `main()`. A variant then ignores flags bit 3.
- The captures were taken with MIRROR on (flags bit 3 set). The scores below were made when the replay kept that bit,
  so `blur=tree` replayed the mirror and blur needed `tree:0:8` (the first run made that mistake; the blur rows are
  from a second run with the bit cleared). `replay.settings` now clears the captured gap fill (flags bit 3, phase1
  bits 8-15) before a variant's bits go on: `blur=tree` is blur, and `tree:0:8` still works.
- `compare.py` makes a labelled image per set from score.py's sheets: the hole mask and the named variants, both eyes,
  the densest 384 px of holes of the last block.

## Variants

"Points" are fill samples per hole pixel; each is one depth read and one `frame_at` (one bilinear read in SDR, four
texel fetches in HDR, which the tester's captures use). The two tree fills test depth with `disparity()` (one load, or
4 loads + 5 frame fetches where the texels disagree with edge guide on); the variants use the nearest depth texel (one
load). The grade / mix variants may also evaluate one `frame_at(q)` fallback. For scale: the normal (non-hole) pixel
runs `frame_fine` plus 4 CAS reads.

| Variant | Points | What it does |
|---|---|---|
| blur | 16 | the tree's BLUR |
| mirror | 1 | the tree's MIRROR |
| blur8 | 8 | BLUR's patch halved: 3 and 10 eye px into the far surface x 4 rows (-12..12) |
| clone | 1 | the far surface's first clean pixel (2 eye px from the edge) stretched across the gap (a backward warp with no fill) |
| clone-blur | 10 | clone over 2 and 5 eye px x 5 rows (0, +-4, +-9) |
| half | 3 | the far surface stretched 2x (the mirror at half the distance), 3 rows |
| mirblur | 5 | the mirror's sample + 4 along the edge (+-4, +-9 rows) |
| mirbox | 6 | the mirror's sample spread +-3 eye px along x 3 rows (-6, 0, 6) |
| grade-mb | 9 | by place across the gap (`hole_d` / gap width, gap = fe x (near - far)): mirror beside the far surface, blur8's patch at the near object's edge, mixed linearly |
| grade-bm | 9 | the reverse: blur beside the far surface, mirror at the near edge |
| mix50 | 9 | half mirror, half blur8 patch, everywhere |
| cone5 | 5 | mirror, plus 4 points (a +) around it at 0.35 x `hole_d` (max 10 eye px) |
| cone | 9 | mirror with a 3 x 3 grid at 0.35 x `hole_d` (max 10): sharp where the gap meets the far surface, softer toward the near object |
| cone-wide | 9 | cone at 0.6 x `hole_d` (max 14) |
| cone-xl | 9 | cone at 0.8 x `hole_d` (max 20) |

Not tried: a pull-push or multi-scale inpaint (needs more passes than the eye pass has), Bowles-style iterative
warping beyond what the fixed-point steps already do (its result in a gap is `clone`).

## Scores

Flicker (luma levels, mean change of a hole pixel against the previous real frame at the same background point;
lower is steadier; README "Score gap fills") per set, the 7 real captures' mean, their share over 24 levels, and on
synth-a the flicker and the error against the true eye image. Each real set is 3 frames (2 pairs).

| variant | points | spot1 | spot2 | spot3 | spot4 | spot5 | spot6 | spot7 | spots mean | spots >24 % | synth-a flicker | synth-a truth (>24 %) |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| blur | 16 | 1.89 | 2.40 | 1.66 | 2.67 | 1.20 | 2.34 | 1.66 | **1.97** | 0.87 | 20.64 | 36.66 (62.06) |
| mirror | 1 | 3.70 | 5.17 | 5.71 | 7.00 | 2.63 | 4.12 | 2.87 | **4.46** | 3.29 | 28.08 | 33.98 (57.90) |
| blur8 | 8 | 2.12 | 3.04 | 2.06 | 3.00 | 1.43 | 2.76 | 1.72 | **2.30** | 1.10 | 21.52 | 37.34 (62.92) |
| clone | 1 | 2.96 | 4.56 | 4.73 | 4.87 | 3.16 | 3.27 | 3.34 | **3.84** | 2.43 | 37.57 | 33.72 (52.55) |
| clone-blur | 10 | 1.83 | 2.80 | 2.13 | 3.09 | 1.79 | 2.38 | 1.96 | **2.28** | 1.06 | 33.95 | 35.54 (57.94) |
| half | 3 | 2.70 | 4.10 | 3.74 | 5.25 | 2.08 | 3.50 | 2.21 | **3.37** | 2.16 | 30.15 | 35.55 (57.17) |
| mirblur | 5 | 2.71 | 4.05 | 3.58 | 5.54 | 2.12 | 3.54 | 2.17 | **3.39** | 2.24 | 28.07 | 33.71 (57.71) |
| mirbox | 6 | 2.53 | 3.53 | 3.01 | 5.11 | 1.83 | 3.12 | 2.07 | **3.03** | 1.82 | 24.32 | 32.70 (57.38) |
| grade-mb | 9 | 2.53 | 3.61 | 3.32 | 4.12 | 1.76 | 3.14 | 2.06 | **2.93** | 1.66 | 24.98 | 34.60 (58.29) |
| grade-bm | 9 | 2.62 | 3.78 | 3.52 | 5.01 | 1.85 | 3.27 | 2.15 | **3.17** | 1.96 | 24.87 | 34.51 (61.44) |
| mix50 | 9 | 2.41 | 3.37 | 3.20 | 4.30 | 1.66 | 2.91 | 1.99 | **2.83** | 1.60 | 22.63 | 33.80 (59.07) |
| cone5 | 5 | 2.74 | 3.97 | 3.47 | 5.47 | 1.91 | 3.48 | 2.20 | **3.32** | 2.09 | 26.37 | 32.77 (56.82) |
| cone | 9 | 2.52 | 3.73 | 3.00 | 5.06 | 1.73 | 3.28 | 2.03 | **3.05** | 1.86 | 25.52 | 32.22 (56.06) |
| cone-wide | 9 | 2.37 | 3.59 | 2.89 | 4.90 | 1.67 | 3.15 | 1.97 | **2.93** | 1.71 | 21.72 | 30.34 (53.07) |
| cone-xl | 9 | 2.31 | 3.52 | 2.90 | 4.16 | 1.62 | 3.08 | 1.96 | **2.79** | 1.52 | 20.71 | 29.17 (51.84) |
| (truth) | - | - | - | - | - | - | - | - | - | - | 5.26 | 0 |
| floor | - | 1.45 | 1.72 | 1.65 | 1.76 | 0.93 | 1.03 | 1.44 | 1.43 | - | 0.18 | - |
| holes % | - | 0.95 | 6.46 | 5.07 | 6.27 | 4.51 | 4.66 | 3.17 | - | - | 0.73 | - |

What the numbers say:

- BLUR is the steadiest fill on every real set (1.97, 0.5 above the game's own floor) and MIRROR the least steady
  (4.46, 3.3 % of pixels over 24 levels against 0.9 %). The flicker score favours low-pass fills by construction: a
  fill drawn from visible background slides against that background as fast as the edge does (mirror: twice), and
  averaging hides the slide.
- Every fill that keeps texture lands between them. The best of them on the real sets are cone-xl (2.79), mix50
  (2.83), grade-mb and cone-wide (2.93): about 35-38 % less flicker than MIRROR, still ~45 % more than BLUR.
- On synth-a, cone-xl matches BLUR's flicker (20.7 / 20.6) and has the lowest error against the truth of all (29.2;
  BLUR 36.7, MIRROR 34.0). cone-wide is next (21.7, 30.3). Synth-a is a periodic dot texture, which flatters fills that
  average far-surface texture.
- Narrow blurs along the edge (mirblur, half, cone5) barely help: the motion that makes the flicker is along the
  baseline, across the gap.
- clone (the plain stretch) flickers more than MIRROR on synth-a and is between them on the real sets; with a blur
  (clone-blur) it scores near BLUR but looks worst (below).

## What they look like

The comparison images (densest holes, left eye then right eye, holes in red first): `/tmp/gapfill/compare-spot<N>.png`
and `compare-synth-a.png` (not committed; `compare.py` makes them again). Still images only: flicker has to be judged
in the headset.

- **blur**: an opaque, flat band beside the object, made of horizontal stripes of one tone each, often darker or
  lighter than both sides. On the fence (spot5) and the palm (spot4) it
  reads as an extra plank or a shadow strip beside the trunk; on the post (spot1) as a soft out-of-focus strip.
- **mirror**: the background carries on into the gap, which in many still crops looks the most natural (the lit wall
  beside the pole at spot7, the curtains between the slats at spot5). Where the background has a distinct object near
  the edge, it is copied: a second wooden pole beside the stop-sign post (spot1), a third fence post (spot3), the
  bushes and the shoreline folded like a Rorschach blot (spot4), a V where a horizontal bar meets the gap (spot5). It
  also shows rectangular steps along the gap, where the copied column jumps from one group of rows to the next.
- **blur8**: like blur, slightly more streaky (fewer rows).
- **clone / clone-blur**: horizontal streaks across the whole gap ("barcode"), one per row; with the blur they turn
  into smeared bands. The most obviously artificial look in every crop.
- **half**: the mirror's copy at half the distance (a 2x stretched slice of background): still a copy, a squashed one.
- **mirblur / mirbox**: the mirror with its fine detail softened; the copies stay recognisable.
- **grade-mb**: sharp mirror where the gap meets the background (no seam there, unlike blur), fading into a smear
  toward the near object. The copy is still visible on the far half of the gap but stops short of the object.
- **grade-bm**: a smear beside the background and a sharp copy against the object: the copy sits right at the
  object's outline, the worst place for it. Not worth pursuing.
- **mix50**: a semi-transparent copy over a smear: close to the "transparent clone" noted on the console on
  2026-12-02 (vrstereo.comp's comment).
- **cone / cone-wide / cone-xl**: the background carries on sharply at the gap's far side and gets softer toward the
  near object, like a focus falloff; copies become soft ghosts. The sparse 3 x 3 grid shows at the wider radii: in wide
  gaps with high-contrast background (spot4's water and shoreline) cone-xl draws faint diagonal X-shaped streaks
  (each grid point is a sheared copy whose offset grows with `hole_d`). cone-wide shows less of it, cone none to speak
  of. In dark scenes (spot6, foliage at night) all variants look alike at this size.

## Recommendation

For a headset A/B against the tester's MIRROR:

1. **cone-xl** (or cone-wide if the diagonal streaks show in the headset): keeps MIRROR's continuation of the
   background with soft ghosts instead of sharp copies, the lowest flicker of the texture-keeping fills on the real
   captures (2.79 vs 4.46) and the best truth score on synth-a. 9 points (18 reads, 45 in HDR) per hole pixel, against
   MIRROR's 1 and BLUR's 16.
2. **grade-mb**: a different look (sharp at the background, smear at the object), similar flicker (2.93). 9 points.

If neither beats MIRROR in the headset, BLUR stays the steadiest; blur8 gets most of it at half BLUR's points.

## Second round: the cone sized by the gap, and a spiral (2026-12-08)

Same method, same sets; `mirror=tree:8` first for the mask. cone-xl's rows reproduced to the last digit.

- **conegap** (`variants/conegap.glsl`): the 3 x 3 grid spaced 0.25 x the gap's whole width (fe x (near - far)) +
  0.5 x `hole_d`, at most 24 eye px, so a thin outline gap stays close to the mirror and a wide one gets a wide soft
  fill.
- **conerot** (`variants/conerot.glsl`): cone-xl's radius with its 9 points on a fixed golden-angle spiral (radius
  sqrt((k + 0.5) / 9), equal weights) instead of the grid, no per-frame jitter.

| variant | spot1 | spot2 | spot3 | spot4 | spot5 | spot6 | spot7 | spots mean | spots >24 % | synth-a flicker | synth-a truth (>24 %) |
|---|---|---|---|---|---|---|---|---|---|---|---|
| mirror | 3.70 | 5.17 | 5.71 | 7.00 | 2.63 | 4.12 | 2.87 | 4.46 | 3.29 | 28.08 | 33.98 (57.90) |
| cone-xl | 2.31 | 3.52 | 2.90 | 4.16 | 1.62 | 3.08 | 1.96 | 2.79 | 1.52 | 20.71 | 29.17 (51.84) |
| conegap | 2.34 | 3.43 | 3.01 | 4.28 | 1.70 | 3.04 | 2.12 | 2.85 | 1.52 | 19.73 | 28.74 (51.62) |
| conerot | 2.22 | 3.51 | 2.59 | 4.24 | 1.53 | 3.09 | 1.92 | **2.73** | 1.51 | 21.87 | 30.35 (52.79) |

- **conerot** has the lowest flicker of the texture-keeping fills on the captures (2.73, 2 % under cone-xl; 4 of 7
  sets lower), a little worse on synth-a. The diagonal X streaks are gone (spot4's water): in their place a diffuse,
  swirly haze with faint curved arcs, less structured. No new artifact seen in the crops. It went in as the fifth
  trial fill (`cone-rot`).
- **conegap** is the steadiest and closest to the truth on synth-a, but a little worse than cone-xl on the captures,
  keeps the X streaks (it is the grid) and, softening the whole width of a wide gap, shows a vertical seam where the
  fill meets the sharp background (spot4). Not wired.

Crops: `/tmp/gapfill/compare2-spot<N>.png` (mirror, cone-xl, conerot, conegap).

## On the console: trial switches (wired 2026-12-08)

`vrstereo.comp` has the fills of the recommendation and the two next to them, chosen by `pc.phase` bits 8-10 in the eye
phases (1 and 3: one fill in the fovea and the periphery). `vr.inc` reads a switch file for each next to
`VR_FILL_MIRROR_FLAG`, live; the first present in this order wins, none = today's behaviour (`ps5-fg-vr-fill-mirror`
decides blur or mirror):

| order | switch (`/data/vivr/`) | fill | `FILL_*` |
|---|---|---|---|
| 1 | `ps5-fg-vr-fill-conexl` | cone-xl | 1 |
| 2 | `ps5-fg-vr-fill-conewide` | cone-wide | 2 |
| 3 | `ps5-fg-vr-fill-grade` | grade (grade-mb) | 3 |
| 4 | `ps5-fg-vr-fill-mix50` | mix50 | 4 |
| 5 | `ps5-fg-vr-fill-conerot` | cone-rot (conerot) | 5 |

- `/data/vivr/ps5-vr.txt` logs `fill: <name>` (`cone-xl`, `cone-wide`, `grade`, `mix50`, `cone-rot`, or `blur` /
  `mirror` with none) at the start and on each change. A capture (`vrcap`) records the bits, so a replay of it shows
  the fill that was on.
- The five share one loop of 9 points, kept a loop (`[[dont_unroll]]`): the shader went from 24909 to 26549 SPIR-V
  words. A copy per fill would have grown the code the game's heap compiles (vrstereo.comp `main`'s comment: the heap
  ran out once).
- The tree's fills replay bit for bit as the scored variants (spot4, last block, all five: 0 words differ).
- Cost per hole pixel, against MIRROR's 1 point (`disparity()` + 1 `frame_at`): 9 nearest-texel depth loads + 10
  `frame_at` (the fallback is read always) - in HDR 9 + 40 texel loads, against MIRROR's 1-9 + 4 and BLUR's 16-144 + 64.
  Only hole pixels pay (3-6 % of the eye pixels on the captures, plus the rest of their 64-thread waves). A guess, not
  measured: the warp pass is ~2.9 ms a block for 6 passes; if a hole pixel's fill costs about as much as its warp,
  5 % holes x 8 more points is a few tenths of a ms a block at most. Read the VR log's `block:` times with a switch on
  and off.
- In the periphery's 2x2 blocks the fill runs once per block (a quarter of the cost there); the 1-point MIRROR
  outside the fovea is the cheap option if the cost shows. The replays ran with foveation off: the scores are the
  fovea's.

## Gap edges (2026-12-08)

The tester: every fill often shows as a box or a cutout, its boundary standing out more than its middle (spot1's poles
in the right eye). The edge blend is a modifier on top of any fill: near each end of the gap the fill fades into the
real pixel there - at the background's end the far surface's pixel 2 eye px past the edge (as the mirror's first
sample), at the near object's end the object's edge pixel 2 px into it. Where a hole pixel is across the gap is known
from what the cones use: `hole_d` eye px from the background's end, the gap `fe x (near - far)` wide. Two fetches per
hole pixel (one with the background's end only).

Variant names: `m-` mirror, `b-` blur, `cxl-` cone-xl; `A4` the background's end only, 4 eye px; `AB2/4/6` both ends,
fixed widths; `ABf` both, 0.25 of the gap's width at most 8; `AB4h` / `AB8h` both, 4 / 8 eye px at most half the gap
(what went in); `A4B2h` 4 px at the background's end and 2 at the object's.

Seam (new in score.py, luma levels): the jump between a gap's end pixel and the real pixel beside it along the row,
at the background's end (`seam bg`) and the near object's (`seam obj`); the last row is the same jump one pixel further
out, inside the real picture: what a step there looks like where nothing was filled. Lower is smoother; the real
picture's own step is the floor, and at the object's end a real outline is expected. Flicker as before.

| variant | flicker | >24 % | seam bg | seam obj | synth flicker | synth truth | synth seam bg | synth seam obj |
|---|---|---|---|---|---|---|---|---|
| mirror | 4.46 | 3.29 | 20.9 | 30.9 | 28.08 | 33.98 | 9.7 | 32.8 |
| m-A4 | 4.36 | 3.19 | 19.7 | 31.6 | 27.39 | 33.32 | 7.6 | 32.8 |
| m-AB2 | 4.48 | 3.24 | 22.2 | 23.3 | 40.25 | 32.75 | 8.3 | 20.3 |
| m-AB4 | 4.26 | 2.98 | 22.6 | 23.3 | 42.55 | 31.31 | 7.6 | 20.5 |
| m-AB6 | 4.11 | 2.81 | 22.7 | 23.4 | 42.90 | 29.86 | 7.3 | 20.7 |
| m-ABf | 4.33 | 3.04 | 21.1 | 24.1 | 39.68 | 32.19 | 8.1 | 20.4 |
| m-AB4h | 4.37 | 3.09 | 21.2 | 23.5 | 42.21 | 31.70 | 7.7 | 20.4 |
| m-AB8h | 4.17 | 2.85 | 21.2 | 23.5 | 42.19 | 30.97 | 7.6 | 20.5 |
| m-A4B2h | 4.48 | 3.25 | 20.9 | 24.2 | 38.95 | 32.56 | 7.7 | 20.4 |
| blur | 1.97 | 0.87 | 24.7 | 33.3 | 20.64 | 36.66 | 21.3 | 24.8 |
| b-A4 | 2.15 | 0.96 | 19.9 | 32.0 | 20.61 | 34.61 | 9.4 | 24.8 |
| b-AB2 | 2.42 | 1.20 | 22.1 | 23.3 | 27.64 | 34.52 | 12.2 | 18.3 |
| b-AB4 | 2.48 | 1.20 | 22.3 | 23.2 | 29.17 | 32.47 | 9.4 | 19.6 |
| b-AB6 | 2.57 | 1.26 | 22.4 | 23.4 | 29.31 | 30.75 | 8.2 | 20.1 |
| b-ABf | 2.61 | 1.36 | 22.9 | 25.8 | 28.75 | 33.43 | 12.0 | 19.3 |
| b-AB4h | 2.56 | 1.28 | 22.2 | 24.5 | 29.23 | 32.90 | 9.8 | 19.5 |
| b-AB8h | 2.75 | 1.44 | 22.2 | 24.6 | 29.72 | 32.03 | 9.4 | 20.0 |
| b-A4B2h | 2.51 | 1.28 | 22.1 | 25.6 | 27.08 | 33.76 | 9.8 | 18.3 |
| cxl | 2.79 | 1.52 | 20.7 | 31.8 | 20.71 | 29.17 | 9.7 | 28.9 |
| cxl-A4 | 2.85 | 1.53 | 19.6 | 32.3 | 20.05 | 28.53 | 7.6 | 29.0 |
| cxl-AB2 | 3.08 | 1.72 | 21.9 | 23.3 | 31.22 | 28.35 | 8.2 | 19.8 |
| cxl-AB4 | 3.06 | 1.64 | 22.3 | 23.3 | 33.37 | 27.29 | 7.6 | 20.4 |
| cxl-AB6 | 3.07 | 1.62 | 22.4 | 23.4 | 33.60 | 26.21 | 7.3 | 20.6 |
| cxl-ABf | 3.14 | 1.76 | 20.7 | 24.4 | 31.43 | 28.52 | 8.1 | 20.1 |
| cxl-AB4h | 3.13 | 1.73 | 20.9 | 23.7 | 33.37 | 27.64 | 7.7 | 20.3 |
| cxl-AB8h | 3.18 | 1.75 | 20.9 | 23.7 | 33.65 | 27.52 | 7.6 | 20.4 |
| cxl-A4B2h | 3.13 | 1.77 | 20.6 | 24.5 | 30.19 | 28.14 | 7.7 | 19.9 |
| (truth) | - | - | - | - | 5.26 | 0 | 6.1 | 9.0 |
| (real picture 1 px out) | - | - | 18.4 | 21.6 | - | - | 5.0 | 20.7 |

What the numbers say:

- **The object's end** is where the boxes are: its seam drops from 31-33 to 23-24 with any both-ends blend, close to
  the real picture's 21.6. The background's end changes little for the mirror and the cones (their first sample is
  already the pixel there: 20.7-20.9 against 18.4), but BLUR's drops from 24.7 to 19.9 with the background's end alone.
- **Thin gaps** (most of the boundary pixels are 1-4 px wide outline gaps): fixed widths both ends mixed the two ends'
  colours across the whole gap and made the background's seam worse (20.9 to 22.6). Capping each blend at half the gap
  (`h`) fixes that: the seam at the background's end stays at the fill's own and a thin gap becomes a ramp from the
  background to the object.
- **Truth on synth-a** improves with every both-ends blend (cone-xl 29.2 to 27.5, mirror 34.0 to 31.0, blur 36.7 to
  32.0): the synthetic mask's object end has pixels that truly show the object.
- **Flicker** is the cost. On the captures: mirror 4.46 to 4.37 / 4.17 (steadier), cone-xl 2.79 to 3.13 / 3.18, blur
  1.97 to 2.56 / 2.75 (SOFT / SOFTER). On synth-a it rises a lot (cone-xl 20.7 to 33.4, mirror 28 to 42): the object's
  colour moves with the object, and the synthetic score counts only true holes, where it does not belong. The
  background's end alone (`A4`) costs no flicker but leaves the object's end as it was.

What they look like (`/tmp/gapfill/edges-spot1.png` right eye, `edges-spot5.png`, `edges-spot7.png`: 256 eye px
around the densest holes, shown 2x; not committed): the hard vertical line where a fill meets the picture softens
over a few pixels; the fill's middle does not change. SOFTER's 8 px reads as a soft-edged band rather than a box
beside spot1's poles. On spot5's fence and spot7 the larger "cutout" is something else: the gap's boundary is a
staircase, blocks ~50 eye rows tall where the edge found by the fixed-point steps jumps from one depth texel to the
next along a slanted edge, and every fill (BLUR's tone, MIRROR's copied column) changes at each step. The edge blend
does not touch that, nor does edge-guided depth (`pc.phase` bit 5: tried on spot5, `edges-guide-spot5.png`, the steps
stay). A smoother edge position along the gap is the next thing to try for the box look.

Chosen: both ends, each at most half the gap; SOFT = 4 eye px, SOFTER = 8 (vrstereo.comp `EDGE_OBJ` 1.0,
`EDGE_FRAC` 0.5; vr.inc `VR_FILL_EDGES_SOFT` / `_SOFTER`). Off by default (HARD).

## On the console: Gaps and Gap edges in the menu (2026-12-08)

- **Gaps** (VR 3D & head): BLUR / MIRR / CONW / CONX / CONR / GRAD / MIX (the help line has the full names). Each value is its own switch
  file, as before: BLUR = none, MIRROR = `ps5-fg-vr-fill-mirror`, the others `ps5-fg-vr-fill-conewide`, `-conexl`,
  `-conerot`, `-grade`, `-mix50`. Picking one writes its file and removes the other five. Reading back follows vr.inc's
  order (cone-xl, cone-wide, grade, mix50, cone-rot, then mirror), so files made by hand still work and the row shows
  the fill drawn. An old setup with only `ps5-fg-vr-fill-mirror` is MIRROR.
- **Gap edges** (the row below): HARD (no `ps5-fg-vr-fill-edges`) / SOFT (`4`) / SOFTER (`8`); an empty file is SOFT,
  another width shows OTHER and stays until the row changes.
- The page holds 8 rows, so **Wide 3rd person** moved from VR 3D & head to the head & ride page (More).
- `pc.phase` bits 11-15 carry the width (0 = HARD) in the eye phases 1 and 3; `fill: <name>, edges soft (N eye px)` /
  `edges hard` in `/data/vivr/ps5-vr.txt` on each change.
- With edges HARD the shader draws as before: spot4 replayed with mirror and with cone-xl, 0 words differ from
  1d6c5d4's shader. SPIR-V: 27185 words (26549 at 1d6c5d4, 24909 before the trial fills: +2.4 % / +9.1 %).
