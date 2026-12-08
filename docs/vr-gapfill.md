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
  `mirror` with none) at the start and on each change. A capture (`vrcap`) records the bits; a replay shows the fill
  that was on only with `replay.py run --console` (without it the replay picks the fill: `--set phase1=...`, score.py's
  variants).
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
- `pc.phase` bits 11-14 carry the width (0 = HARD, at most 15; bit 15 is HDR's since PR #7) in the eye phases 1 and 3; `fill: <name>, edges soft (N eye px)` /
  `edges hard` in `/data/vivr/ps5-vr.txt` on each change.
- With edges HARD the shader draws as before: spot4 replayed with mirror and with cone-xl, 0 words differ from
  1d6c5d4's shader. SPIR-V: 27185 words (26549 at 1d6c5d4, 24909 before the trial fills: +2.4 % / +9.1 %).

## History fill (2026-12-08)

A temporal fill, after SuperDepth3D's "Memory Infill" (a half-size RGBA16F history of covered background, moved with
the motion, 8 s age limit, YCoCg neighbourhood clamp, falloff blend): a gap shows the background the game frame
itself showed at that place in earlier frames, moved along with the game's motion vectors. Prototyped on the replay
(`variants/history.comp`, `history-fill.glsl`, `hist-*.glsl`: commit `6791705`, branch `history-fill`), then ported into
the module behind a switch ("Port" below), which replaced the prototype's files.

### Design (as prototyped)

- **The history lives in the game frame's space** (render texels, `variants/history.comp`), so the eye pass needs no
  head pose for it. One pass per real frame, before its eye pairs. Per texel, on the depth the eye pass warps with
  (the dilated or steadied depth, not the snapshot's raw one):
  - **far surface here**: the frame itself (age 0);
  - **beside a nearer texel** (1 texel across or along): nothing. The frame's edge pixels carry the nearer surface's
    colour (anti-aliasing, TAA, a depth edge a texel off the colour's); stored as background they came back as a
    flickering halo in thin gaps (the first try: spot1 flicker 2.76 against cone-xl's 2.31);
  - **covered by a nearer surface whose gap can reach it** (a farther texel along the baseline within half the
    disparity step, 16 reads at 2 .. 45 render px each way): the last history at this point of the background,
    moved with **the farther texel's motion** (the background's, not the near object's), bilinear over the texels that
    held something farther, one frame older; nothing past the age limit (30 frames = 1 s);
  - anything else: the frame.
- **The fill** (`variants/history-fill.glsl`, `hist-*.glsl`): at a gap pixel, the history at the far surface's own
  hidden point (the edge `mm`, `hole_d` back behind it: the mirror's sample reflected), 4 texels bilinear, each kept
  only if it is from an earlier frame (age >= 1: age 0 at a hidden point is the edge's own pixel), not past the age
  limit and at the far surface's disparity (within a quarter of the step to the nearer one). Confidence = the kept
  bilinear weight x (1 - age / 30); blended over the spatial fill (cone-xl, or mirror in `hist-mirror`). 8 loads.
- `hist-clamp` also clamps the history (YCoCg) to the box of cone-xl's 9 far-surface taps, widened by a quarter.
- `hist-only` (diagnostic): the history alone, magenta where it has nothing.

Run it again (the module's port; the prototype's scores below were taken at `6791705`):

```bash
R=native/tools/replay
python3 -I $R/synth.py make synth-b --frames 12 --step 0.01            # walking slowly past the pole, 12 frames
python3 -I $R/synth.py make synth-c --frames 16 --step 0.02 --sway 10  # swaying left and right, 16 frames
python3 -I $R/score.py /tmp/historyfill/port conexl=tree:0:0:100 conexl-hist=tree:0:0:104 mirror=tree:8 mirror-hist=tree:8:0:4
```

score.py turns the history on for a variant with phase1-or bit 2 (block 0 from nothing, each next block from the last);
`flicker_last` / `truth_last` are the last pair / block only (block 0 never has history).

### Scores

Real captures, flicker (as above; the blur / mirror / cone-xl rows reproduce the table above exactly):

| variant | spot1 | spot2 | spot3 | spot4 | spot5 | spot6 | spot7 | spots mean |
|---|---|---|---|---|---|---|---|---|
| mirror | 3.70 | 5.17 | 5.71 | 7.00 | 2.63 | 4.12 | 2.87 | 4.46 |
| blur | 1.89 | 2.40 | 1.66 | 2.67 | 1.20 | 2.34 | 1.66 | 1.97 |
| cone-xl | 2.31 | 3.52 | 2.90 | 4.16 | 1.62 | 3.08 | 1.96 | 2.79 |
| hist-cone | 2.32 | 3.52 | 2.90 | 4.17 | 1.62 | 3.09 | 1.97 | 2.80 |
| hist-clamp | 2.31 | 3.52 | 2.90 | 4.16 | 1.62 | 3.09 | 1.97 | 2.80 |
| hist-mirror | 3.71 | 5.15 | 5.71 | 7.01 | 2.63 | 4.12 | 2.88 | 4.46 |

**The real captures cannot show it**: the history fill is its spatial fill there, to 0.01. A history only has
background to give where the near object moved against the background, and in these captures it hardly did: the
tester stood still or turned. Across depth steps (8 render px apart, depth ratio > 2) the motion differs by a median
of 0.00 .. 0.08 render px a frame (90th percentile 0.03 .. 0.64, spot2 the most), against gaps of 5 .. 20 render px.
Turning the camera moves near and far alike and uncovers nothing; only moving (walking, driving) does.

Synthetic sets (flicker / truth error; "last" = the last pair / block):

| variant | synth-a flicker | truth | truth last | synth-b flicker | last | truth | truth last | synth-c flicker | last | truth | truth last |
|---|---|---|---|---|---|---|---|---|---|---|---|
| mirror | 28.08 | 33.98 | 40.65 | 40.01 | 39.33 | 38.26 | 39.73 | 30.94 | 23.32 | 38.45 | 24.25 |
| blur | 20.64 | 36.66 | 37.50 | 21.20 | 20.32 | 36.03 | 34.31 | 18.08 | 19.65 | 35.22 | 35.43 |
| cone-xl | 20.71 | 29.17 | 33.50 | 20.91 | 18.23 | 32.72 | 33.90 | 18.70 | 21.45 | 33.15 | 23.62 |
| **hist-cone** | **5.37** | **18.84** | **19.41** | **13.82** | **9.14** | **19.89** | **18.95** | **9.72** | **7.59** | **17.38** | **11.50** |
| hist-clamp | 17.81 | 21.13 | 21.95 | 16.06 | 11.35 | 22.87 | 22.63 | 12.60 | 13.36 | 21.21 | 13.97 |
| hist-mirror | 6.98 | 21.57 | 23.53 | 26.31 | 21.53 | 23.34 | 22.50 | 14.68 | 9.90 | 20.52 | 11.53 |
| hist-cone, half size | 5.36 | 19.22 | 19.98 | 14.23 | 10.00 | 22.00 | 22.64 | 9.95 | 6.59 | 19.45 | 13.78 |
| (truth) | 5.26 | 0 | 0 | 1.21 | 0.60 | 0 | 0 | 1.28 | 0.21 | 0 | 0 |

synth-a walks at 5 cm a frame (3 frames), synth-b at 1 cm (12), synth-c sways +-3.2 cm with a 10-frame period (16).
The flicker of a synthetic set counts only true holes; its truth error is over the whole mask, block 0 included.

Where the history has something, it is close to the truth; how much of the gaps it covers is the whole question.
The hole mask's true holes per eye, the share the history covers and the error on those pixels
(`/tmp/historyfill/tools/coverage.py`, not committed):

| set, blocks | left eye covered | right eye covered | error there: history | cone-xl |
|---|---|---|---|---|
| synth-a, 1-2 | 95, 86 % | 26, 21 % | 0.3 .. 1.6 | 30 .. 37 |
| synth-b, 3-11 | 85 .. 99 % | 15 .. 27 % | 1.3 .. 5.4 | 28 .. 45 |
| synth-c, 1-15 | 20 .. 97 % | 3 .. 100 % | 0.8 .. 8.1 | 21 .. 45 |

- **Only the leading side of a moving object has history.** Walking right, the pole slides left over the wall: the
  wall behind its left edge was in view a frame ago (the left eye's gap: covered), the wall behind its right edge has
  been hidden all along (the right eye's gap: cone-xl). The right eye's 15-27 % are the twigs' and the box's gaps. In
  the sway both sides take turns. So in a steady walk one eye's gap is right and the other's is a guess: a
  difference between the eyes the spatial fills do not have (they guess in both).
- **It builds up over frames**: at 1 cm a frame the pole moves ~6.5 render px against the wall and the left eye's gap
  is ~20 render px wide, so coverage went 20, 53, 93 % over blocks 1-3. At walking speed (synth-a, 5 cm) one frame is
  enough.
- After the sway turns, coverage of the side that stops leading drops (synth-c blocks 5-8, left eye 20-30 %): texels
  deeper behind the edge than the gap's reach are written over with the nearer surface's colour as the pole moves on,
  so the way back finds them gone. Keeping every covered texel until its age runs out would fix it (it needs the
  background's motion from further away).
- **The clamp hurts** (hist-clamp, synth-a flicker 17.8 against 5.4): the box of nine taps moves with the gap and
  clips a correct history to whatever the visible far surface holds. Leave it out; the depth test and the age limit
  do the ghost rejection.
- **Half size** (`REPLAY_HIST_SCALE=2`, 864 x 486) keeps most of it on the synthetic sets but added flicker on the
  real ones (spot2 3.72, spot4 4.27, against 3.52, 4.16): one history texel spans 2 render texels, and the 1-texel edge
  test lets edge colour in. It needs a 2-texel edge test (not tried).

### What it looks like

`/tmp/historyfill/compare-<set>.png` (holes, mirror, cone-xl, hist-cone, hist-only, blur; the densest holes of the
last block, left eye then right; not committed, `score.py` + the merge script remake them). On the synthetic sets
hist-cone's leading gap is the wall carrying on behind the pole with its own pattern (no copy, no smear); the trailing
gap is cone-xl's. hist-only shows the trailing gap magenta. On the captures hist-cone and cone-xl look the same; hist-only
is magenta in every wide gap.

### Cost (estimates: the console was not used)

- **Memory**: two histories (ping-pong: the pass reads the last one at other places than it writes). As prototyped,
  RGBA16F + R32F = 12 bytes a texel: 2 x 20 MB at PSSR 45 % (1728 x 972), 2 x 44 MB at the generator's 2560 x 1440
  maximum. Packed into one RG32UI (R11G11B10 colour, half-float depth, 8-bit age): 2 x 13 MB, 2 x 29 MB; at half
  size 2 x 3.4 MB, 2 x 7.4 MB.
- **The history pass**: one thread a texel, 8 x 8 groups: 216 x 122 groups at PSSR 45 % (108 x 61 at half size). Up to
  ~20 depth reads (2 each with the steadied depth; after phase 0 they could be 1 `dmap` read each), 1 motion read,
  then 8 history reads or 1 frame read, 2 writes. On lavapipe, warmed up, it took 16-22 ms against 155 ms for one
  eye pair (phases 2, 0, 1, 3, foveation off): 10-14 % of a pair, 3 % at half size. Scaled to the console's ~1 ms a
  pair: **~0.1-0.15 ms a block** at render size, ~0.03 ms at half size; by memory traffic (~70 MB) about the same.
- **The fill**: 8 loads per gap pixel on top of the spatial fill (1-6.5 % of the eye pixels are gaps): small next to
  the warp. With a branch that skips the spatial fill at full confidence it is cheaper than cone-xl alone there.

### Cuts and resets

The prototype's plan, below; the port does it differently (all on the GPU, see "Starting again" under "Port"): no seq
kept on the CPU and no reset bit from vr.inc for a skipped block or a size change, but `vrhist.comp` comparing the
state words it wrote (the seq and render size of each half) with this block's, and B's snapshot tag with `seq`; vr.inc
sets the reset bit (`pc.flags` bit 2) only on the first block after switching on and while paused.

The history must start again whenever the motion from the last real frame to this one is not there:

- **A camera cut**: mvfg_classic.comp PASS 0 tags the snapshot slot `seq | CUT` (`0x40000000`; vr.inc marks the snap
  turn and the game's cut bits, VR log `snap: ... marked cuts`); `STALE` (`0x80000000`) in menus. The eye pass binds
  the same tags buffer (binding 3), so the history pass can test `tags.tag[slot_of(seq)] == seq` (no CUT, no STALE)
  and `tags.tag[slot_of(seq - 1)] & ~CUT == seq - 1` (the last block ran) as the resolve (PASS 6 / 7) does, and set history.comp's
  reset bit (flags bit 1) otherwise.
- **The generator's resets** (`g_vr_plan_resets`, a skipped block, VR starting, the render size changing): vr.inc
  keeps the seq it last wrote the history for and sets the reset bit unless it is `seq - 1`.
- A missed reset is limited by the depth test (a history at another depth is not used) and the 1 s age limit.

### Open risks

- **No real evidence yet.** Everything for it is synthetic: flat surfaces, exact motion and depth, no TAA, no
  lighting. The captures show only that it is neutral when nothing moves (and that edge colour has to be kept out).
- **Motion vectors**: the background's motion is taken from the farthest texel within reach; wrong where the game's
  motion is (foliage, water, particles, transparent surfaces), and where two background layers move differently.
- **Resampling blur**: every frame is a bilinear resample of the last; 30 frames of it soften the history (fine for a
  gap fill, a reason not to raise the age limit toward SuperDepth3D's 8 s).
- **One-sided**: in a steady walk or drive one eye's gap is right and the other's a guess.
- **Generated frames**: the eye pairs of the in-between frames look into B's history: the hidden point has to be moved
  to B's time with the background's motion (`dep.xy` at the mirror's sample, as `depth_at` does for the steadied
  depth). Not prototyped (the replay has real frames only).
- **HDR**: the history holds the unpacked 10-bit values (as the other fills blend them); fine in PQ for a fill.

### Worth porting?

**Not yet.** On the synthetic walks it is the only fill near the truth (gap flicker 5-14 against cone-xl's 18-21,
truth error 17-20 against 29-33, ~1-5 levels where it covers), at a modest cost (~0.1 ms a block, 13-40 MB). But the
7 real captures cannot tell whether play gives it anything: they have no parallax motion. Before porting, take
captures with motion and score them with this prototype (3 frames are enough at walking speed, synth-a):

1. walking sideways past a post or a pole about 1 m away;
2. driving, with the A-pillar or the mirror against the street;
3. walking forward past parked cars.

Port if hist-cone clearly beats cone-xl there (say 20 % less flicker) and the history covers a fair share of the
holes (`hist-only`). A port is ~7 files:

- new `native/m3b3/vrhist.comp` (history.comp reading the snapshot ring, slot `seq % 3`, stride 2560, and the tags
  for the reset) with its `gen_vrhist_spv_h.sh` and `vrhist_spv_h.h` (a separate module: vrstereo.comp is already near
  the compiler's heap limit, its header comment);
- `vr.inc`: the two history images (packed RG32UI), a pipeline and descriptor set, one dispatch per real frame before
  the real pair in `vr_record_pair`, the reset bit, a switch file (e.g. `ps5-fg-vr-fill-history`, read next to
  `VR_FILL_MIRROR_FLAG`, or a phase bit as for `fill-soft` above);
- `vrstereo.comp` + `vrstereo_spv.h`: two bindings, `hist_at` and the blend in the hole branch, the generated frames'
  move to B's time;
- `docs/SETTINGS.md` for the switch (and the menu's Gaps row if it goes there).

### Port: in the module behind a switch (2026-12-08, for a headset test)

The tester approved a headset test before captures with motion exist. `/data/vivr/ps5-fg-vr-fill-history` (live;
absent = off = the gap-fill build's behaviour, word for word) turns it on over whichever fill the Gaps row picks, and
the Gap edges blend runs after it.

- **`native/m3b3/vrhist.comp`** (`gen_vrhist_spv_h.sh`, `vrhist_spv.h`; 4773 SPIR-V words): the prototype's
  `history.comp` at render size, reading the snapshot ring (slot `seq % 3`, stride 2560) and the tags. The history
  is one RG32UI image of two halves (block `seq` writes half `seq & 1`, reads the other): colour 10:10:10, depth
  float bits with the age in the low 8 bits (255 = nothing).
- **`vrstereo.comp`** (27185 -> 28799 words, +1614: the blend ~1300, the generated frames' move to B's time 172, the
  log's counters 147): bindings 11 (the history) and 12 (state words), `pc.phase` bit 2 = on, bit 3 = the half. The
  blend sits after the fills and before the Gap edges; 4 texel loads (the prototype's 8: one packed image).
  Generated frames: the hidden point moved by `(1 - tg) x dep.xy` at the mirror's sample, as `depth_at` does.
- **`native/m3b3/vrhist.inc`** (included by `vr.inc`): off = one cached switch look per VR poll and one bool per
  block; no dispatch, no history memory (an 8x8 stand-in image and a 64-byte state buffer from VR start). The first
  switch-on (on the worker, which records the blocks) makes the history for the live render size (2 x 13.4 MB at
  PSSR 45 %, 1728 x 972; at most 2 x 29.5 MB), its pipeline and 3 sets, and points the 7 stereo sets' binding 11 at
  it (this driver reads a set's descriptors when a dispatch is recorded, `ps5vk_descriptor_set.c`, so the blocks
  already recorded keep the stand-in). Switching off keeps the memory until the game closes. One dispatch per
  headset block, after `vr_record_begin`, before the pairs (none while frozen), then a compute barrier.
- **Starting again**, on the GPU (no CPU write into a late buffer, vrcap.inc's rule): B's snapshot tag not exactly
  `seq` (CUT: camera cuts, STALE: menus, or not snapshotted), the other half's state word not `seq - 1` (a skipped or
  unrecorded block), another render size; from vrhist.inc on the first block after switching on and while paused
  (`g_vr_paused`). Plus the 1 s age limit and the depth test, as prototyped.
- **The VR log**: `history: on (...)` / `history: off (...)` on each change; `history: buffers for render WxH (N KiB),
  pass and sets in N ms -> ready`; while on, every second `history: on, N resets, covered X % of hole pixels (N
  sampled) in the last second` (every 64th gap pixel of phase 1, both eyes, all pairs); `history: render ... is larger
  than its buffers' ...` if the render size grows past the allocation (once), and while it is, every second
  `history: on but skipped in N blocks of the last second ...` in place of the covered line.
- **A failure at VR start** (the 8x8 stand-in or the state buffer not made): `history: no state buffer (..) or
  stand-in image (..) - the history fill stays off`; the stereo sets get the steadied depth image and the tags buffer
  at bindings 11 and 12 (never read with `pc.phase` bit 2 clear), so the eye pairs still run. A failed first
  switch-on (`-> FAILED: the history fill stays off`) frees what it made.
- **vrcap**: the switch is in the captured `phase1` (bits 2, 3). `replay.py` clears them unless `--console`;
  score.py's phase1-or `4` runs the module's `vrhist.comp` chained over a set (README "VR stereo").

The port scores as the prototype did (flicker / truth error, means over the blocks; `/tmp/historyfill/port/score`):

| set | CONE-XL | + history | CONE-XL, edges 4 | + history | MIRROR | + history | truth's own flicker |
|---|---|---|---|---|---|---|---|
| spot1 | 2.31 | 2.32 | 2.71 | 2.72 | 3.70 | 3.71 | |
| spot4 | 4.16 | 4.17 | 4.59 | 4.59 | 7.00 | 7.01 | |
| synth-a | 20.71 / 29.17 | 5.41 / 18.83 | 33.37 / 27.64 | 30.96 / 20.67 | 28.08 / 33.98 | 7.01 / 21.57 | 5.26 |
| synth-b | 20.91 / 32.72 | 13.82 / 19.89 | 21.56 / 30.75 | 16.22 / 21.26 | 40.01 / 38.26 | 26.31 / 23.33 | 1.21 |
| synth-c | 18.70 / 33.15 | 9.72 / 17.38 | 19.51 / 31.15 | 13.12 / 19.23 | 30.94 / 38.45 | 14.68 / 20.52 | 1.28 |

The replay's `history: covered` line (the same count as the log's): synth-a ~60 % of the sampled gap pixels per
block after the first (both eyes: the leading eye's gaps nearly all, the trailing eye's few), spot1 2-5 %. With Gap
edges on, the history helps less on the synthetic sets (synth-a flicker 31 against 5 without edges): the edge blend
fades its ends toward the frame's pixels. Worth trying both ways in the headset.

With the switch off the eye images are the gap-fill build's (`f820014`) word for word: spot1, spot4 and synth-b,
first and last block, with the replay's settings, `--console`, CONE-XL, MIRROR + edges 6, CONE-XL + edges 6.

## Gap band (2026-12-08)

The tester in the headset (console 2026-12-08): a single very contrasty line along one edge of a gap beside a near
object (a pole, the stop sign), whatever the Gaps fill and Gap edges, drawing the eye more than any fill; Gap edges SOFT
helped a little standing still, not in motion. And with the history fill, "raindrops in a puddle" in the gaps, also
standing completely still (the VR log: the history covered 33-45 % of gap pixels for 40 s with nothing moving).

### What the line is

Measured on the captures (spot1-7, walk1-5 taken walking past the pole with history on, show1-4 taken by the tester of
what looked bad; analysis scripts not committed):

- **The colour edge is wider than a texel and not where the depth's step is.** Over 32481 horizontal depth steps
  (depth ratio > 2, 3 texels steady each side) on spot1, spot3, spot5, spot7, walk1 and walk5, the frame's luma across
  the raw snapshot's step, 0 = the near surface's colour, 1 = the far one's: -1 4K px 0.14, at the step 0.46, +1 0.81,
  +2 0.94, +3 0.97 (medians); in 10 % of steps the far side is still at 0.49 / 0.65 / 0.83 2 / 3 / 4 4K px out. The
  colour's 50 % point sits at the step on average (+0.1 4K px) but from -1.6 to +1.8 (10th / 90th percentile): the
  game's jitter moves the depth, not the TAA-resolved colour. 24 % of steps overshoot past the far colour (sharpening
  halos).
- **The eye pass warps with the steadied depth**, whose step lands from a texel inside the colour edge to 3 past it:
  near side ending at the raw step -1 texel (19 %), 0 (32 %), +1 (35 %), +2 (9 %), +3 (5 %); a texel is 2.2 4K px,
  1.5 eye px. (The dilated depth alone: +1 in 87 %.)
- So a 1-2 eye px strip of the edge's mixed colour goes with the wrong surface. In the eye images (spot1, block 2,
  MIRROR as captured), the first real pixel past each end of a gap is a ridge (brighter or darker than both pixels
  beside it) of 18 (background's end) and 17 (object's end) luma levels against 6-9 three to seven pixels further out;
  12 and 11 against 2-4 with the sharpening off, so it is in the picture, and CAS makes it stronger. At the
  background's end that pixel is pulled toward the object's colour (median 0.2 of the way, over 0.25 in 47 % of the
  ends): **the object's outline left behind on the background, separated from the object by the gap**. At the
  object's end it is half background (0.52): the background strip the depth carries with the object.
- In the crops it is the background's end that shows: a thin dark line in the sky beside the gap, a ghost of the
  trunk's or the post's edge (`/tmp/edgeband/show2-L.png`: the palm trunk against the sky, left eye, 4x; `show4-L.png`:
  the shelter's post; not committed). Which eye shows it depends on where the steadied step sits on that edge, so it
  is often one edge of one gap. SOFT / SOFTER edges blend toward the object's pixel 2 px in, which is the mixed colour:
  the object's end gets its own line (the `line_obj` column below: 18.6 hard, 25.6 SOFT).

The new score columns (`score.py`, README "Score gap fills"): `line_bg` / `line_obj`, the strongest 1-2 px ridge
among the gap's last pixel and the 4 real pixels past it at each end; `line_ref` the same in the real picture 8 px
further out (what the picture's own texture gives); `flicker_end` the flicker of the 3 real pixels past each end.

### The band

`vrstereo.comp` main, step 4 (`pc.eye_geom` bits 30-31: `pc.phase` has no bit left), after the gap is found: within
`band` eye px of a depth step whose gap opens in this eye, both sides become gap - the far surface's pixels (the
gap's far end moves `band` px out, where every fill then starts) and the near surface's (the object loses that strip
on its gap side, which the dilated depth had added to it). Not where either surface is thinner than two bands plus a
pixel (wires, twigs, fence slats keep their pixels and their lines). It composes with every fill, Gap edges (the
object's end blends toward its pixel past the band) and the history (it reads the far surface's hidden point as
before). Per pixel: 2 nearest-texel depth loads; a band pixel 5 more (3 halvings to place the step, 2 width checks).

Which side: a band on one side only fixes that side's line (cone-wide, band 2: `bg2` / `obj2`). Both are needed.

Means over the 16 real captures (spot1-7, walk1-5, show1-4; CONE-WIDE, edges hard; luma levels):

| variant | line_bg | line_obj | line_ref | flicker | flicker24 | flicker_end | seam_bg | seam_obj |
|---|---|---|---|---|---|---|---|---|
| no band | 19.64 | 18.22 | 11.97 | 6.76 | 6.77 | 10.02 | 21.19 | 31.69 |
| band 1 | 14.46 | 17.34 | 11.89 | 6.45 | 6.41 | 9.90 | 15.37 | 21.65 |
| **band 2** | **10.57** | **13.78** | 11.89 | **6.30** | 6.11 | **8.61** | 15.50 | 19.20 |
| band 3 | 9.63 | 12.43 | 11.90 | 6.26 | 6.04 | 8.12 | 15.99 | 19.74 |
| band 2, background side only | 10.54 | 18.18 | 11.96 | 6.37 | 6.20 | 9.07 | 15.75 | 33.33 |
| band 2, object side only | 19.62 | 13.67 | 11.90 | 6.70 | 6.69 | 9.60 | 21.14 | 18.14 |

Every fill and Gap edges, band 2 against none (means over spot1, spot4, walk5, show1, show4):

| fill | line_bg | line_obj | flicker | flicker_end |
|---|---|---|---|---|
| MIRROR | 22.41 -> 11.48 | 18.61 -> 13.36 | 6.33 -> 5.79 | 7.48 -> 6.48 |
| BLUR | 20.81 -> 9.36 | 18.56 -> 12.52 | 3.46 -> 3.02 | 7.53 -> 5.71 |
| CONE-XL | 21.79 -> 10.68 | 18.85 -> 13.39 | 4.19 -> 3.78 | 7.50 -> 5.97 |
| CONE-ROT | 21.85 -> 10.70 | 18.78 -> 13.14 | 4.19 -> 3.72 | 7.50 -> 6.00 |
| GRADE | 21.83 -> 10.49 | 19.11 -> 12.68 | 4.40 -> 3.82 | 7.50 -> 6.04 |
| MIX | 21.50 -> 10.23 | 18.36 -> 12.69 | 4.30 -> 3.86 | 7.47 -> 5.89 |
| CONE-WIDE, edges SOFT | 22.22 -> 10.66 | 25.57 -> 14.32 | 5.09 -> 4.33 | 7.48 -> 5.39 |
| CONE-WIDE, edges SOFTER | 22.32 -> 10.64 | 25.76 -> 13.74 | 5.34 -> 4.47 | 7.49 -> 5.21 |

- Band 2 brings the background's line down to the real picture's own ridges (10.6 against `line_ref` 11.9) and the
  object's most of the way (13.8). Band 3 is a little lower again; 2 is the default (an empty switch file): less of the
  object taken, less to fill.
- The flicker in the gaps drops a little with every fill (the fill no longer starts on the edge's colour), and the
  real pixels past the ends flicker less (`flicker_end` 10.0 -> 8.6; spot1 6.6 -> 2.6).
- On synth-a (exact edges, no jitter: nothing to fix) the band only costs: truth error 30.3 -> 32.3 (CONE-WIDE). Its
  object line drops to the truth's own (14.8 -> 3.5, truth 3.5): the synthetic object's anti-aliased edge.
- With the band off, the eye images are 6442688's word for word (spot1, spot5, show4: CONE-XL; MIRROR + edges 6), and
  de9175c's after the merge and the edges' narrowing to bits 11-14 (those, and CONE-WIDE + edges 8).

Crops (`/tmp/edgeband/`, not committed): `show2-L.png` and `show4-L.png` (left eye, the hole mask, no band, band 2,
...; `show4-L.png` also SOFTER without and with band 2), `show4-R.png`, `spot1-R-band.png` (bands 0-3),
`spot1-L-sign.png`; the score sheets `A/sheet-<set>.png`, `B/sheet-<set>.png`.

### History: what the speckle was, and the fix

The history pass (`vrhist.comp`) stored a far texel's frame colour unless a nearer texel was 1 texel away, and a
covered texel took the last frame's history there. Standing still, the jitter moves the steadied step back and forth
over 1-3 texels: a texel in that band is background one frame (stored, with the edge's colour, the measurement above:
1 texel is not enough) and covered the next (kept, age 1 and up, for up to 30 frames), so a random set of the hidden
points behind each edge held edge colour, read back into scattered gap pixels each frame. Replaying spot1 (standing
still) as a loop of its 3 frames (the jitter of 3 frames, nothing moving), CONE-WIDE + history, the coverage grows
2.4, 5.7, 10.4, 14.4, 16.7 % over 12 frames (the console's 33-45 % after longer), and the same frame filled 3 frames
apart differs by 0.69 luma levels on average, 0.6 % of gap pixels by more than 24: the speckle (no history: 0).

Now (`vrhist.comp`, with the history on, no switch of its own):

- **A 2-texel edge**: a far texel with a nearer one within 2 texels does not store this frame's colour.
- **Stable**: a stored texel counts the frames in a row it was the far surface at the point its motion came from
  (word y bits 8-11; the depth keeps 20 bits); a covered texel takes a visible one only once it was background 3
  frames in a row (`STABLE`).
- **Kept beside the step**: an edge texel keeps what was stored there before, one frame older, instead of nothing -
  else a step moving toward a texel wiped it just before covering it (synth-b, band 2: the history's gain fell from 8
  to 4 levels without this).

| spot1 still, after 12 frames | covered | speckle (mean) | over 24 levels | changed > 2 |
|---|---|---|---|---|
| 6442688 | 16.7 % | 0.69 | 0.61 % | 6.6 % |
| now, band off | 2.2 % | 0.23 | 0.25 % | 1.9 % |
| now, band 2 | 2.9 % | 0.17 | 0.12 % | 1.6 % |

The cost, in motion (synthetic sets: truth error over all blocks / the last block; CONE-XL):

| set | no history | 6442688's history | now | band 2, no history | band 2 + history |
|---|---|---|---|---|---|
| synth-b (walk, 12 frames) | 32.72 / 33.90 | 19.89 / 18.95 | 25.55 / 22.16 | 35.98 / 38.97 | 27.76 / 24.37 |
| synth-c (sway, 16 frames) | 33.15 / 23.62 | 17.38 / 11.50 | 23.40 / 16.14 | 36.97 / 25.95 | 25.82 / 16.20 |

The stability needs 3 frames before a revealed background can be used, and the 2-texel edge drops the 2 texels next
to the step; the synthetic sets have exact edges and no jitter, so they show only that cost. In the last block it is
3 (synth-b) to 5 (synth-c) levels of the 12-15 the history gains. Worth it for a fill that no longer speckles when
nothing moves.

The walking captures (walk1, walk5, show3: 6-11 render px a frame of motion difference across depth steps; walk2, walk4
partly; walk3 none) have parallax, but 3 frames are too few for this history: block 0 starts it from nothing and the
stability needs 3 frames before anything counts. Replaying block 0 more times first does not stand in for the frames
before (its motion points into a frame the replay does not have). They are fine for the band's scores (above).

### Cost

- **SPIR-V**: `vrstereo.comp` 28799 -> 30201 words (+4.9 %, the band);
  `vrhist.comp` 4773 -> 5630. The band's loads are nearest-texel (`dmap_near`), not `disparity()`: with edge guide on
  that is 4 + 5 reads and a copy of its code each call. The eye pass compiles in our own arena since the heap ran out
  (vr.inc vr_stereo_init), not the game's.
- **The band** (lavapipe, show4, 3 runs each way): the eye pair 2094 ms off, 2108 ms with band 2: +0.7 %, inside the
  runs' own spread (+-20 ms). On the console's ~2.9 ms of eye pass a block, a few hundredths of a ms; off, nothing (one
  shift of a push constant).
- **The history pass**: +22 % on lavapipe (110 -> 136 ms; 4 more depth reads a texel for the 2-texel edge, 1 motion
  and 1 history read for the stability). The console measured +0.45 ms a block for the history (marks stage 0.50 ->
  0.92 ms, 2026-12-08) against the 0.1-0.15 estimated; if the pass is most of that, ~+0.1 ms more.
- **Cheaper history** (not done): the pass's cost is its ~20 depth reads (2 loads each: `dep` and `stabz`) a texel
  over the whole render (1.68 M texels at PSSR 45 %). At half size (864 x 486) that is a quarter: ~0.1 ms instead of
  ~0.4. The prototype's half size let edge colour in with a 1-texel edge; a half-size texel is 2 render texels, so its
  1-texel edge is now's 2-texel one. Needs the eye pass's 4 history taps at half the resolution and a re-score of
  synth-b / synth-c.

### On the console

- `/data/vivr/ps5-fg-vr-fill-band` (live): absent = off, the eye images as before; empty = 2; `1` .. `3` that width.
  Menu: VR 3D & head > Gap band (OFF / 1 PX / 2 PX / 3 PX). Stick turns moved to More head & ride for it.
- VR log (`/data/vivr/ps5-vr.txt`): `fill band: 2 eye px beside depth steps filled with the gap` / `fill band: off` on
  each change.
- A capture (`vrcap`) has the band in its `eye_geom` (bits 30-31): `replay.py run` replays it as taken.
- The history's changes are on with the history (no switch of their own): the log's `history: on, ... covered X %`
  should now stay near 0-3 % standing still.

## Gap AA and Gap rows (2026-12-08)

The tester: the gap fills and the Gap band show stair steps along the gap's boundary, small ones (1-3 eye px) and big
ones (~50 eye rows tall) along slanted edges, where every fill changes at each step.

**Why the big steps.** A nearly upright edge moves one depth texel sideways every ~22 texel rows (spot5's fence: runs
of 22-23 rows, the same in the dilated depth `dil.bin` and the steadied depth `stabz.bin`, so it is the render's texel
grid, not the steadying's). Each eye row finds its gap from that grid on its own (`disparity()` / `dmap_near` are the
nearest texel's), so the gap's ends jump 2-3 eye px (a texel through lens matching 1.3) every 20-50 eye rows. The small
steps are the same grid on edges at a steeper slant.

**What went in** (a separate pass, `vrgapaa.comp` / `vrgapaa.inc`, after each pair's phases 1 and 3):

- The eye pass marks every gap pixel (`gap_mark`: one bit a pixel in the land buffer's tail, 1.9 MB at 2592x2920,
  only while either switch is on: `pc.eye_geom` bits 28-29, the guard now in bits 20-27).
- The pass, a thread per mask word: each run of gap pixels along a row gets its two ends moved to the tent-weighted
  mean of the matching ends (a start or an end within 4 px) in the rows around: +-3 rows (Gap AA alone) or +-24, every
  2nd (Gap rows), at most 4 px. Gap AA draws a pixel a moved end crosses by coverage (the fill's colour and the real
  picture's), else each pixel goes to the side its centre is on. A pixel that changes side takes the nearest pixel of
  that side along its row. A second dispatch clears the marks.
- No races: a run's thread reads and writes only its own row within 4 px of its ends, and leaves an end alone where
  another run's end is within 8 px. The replay's probe run (the same pair twice) gave the same words.
- Not done: the fill's middle still changes where its end jumped (the mirror's columns follow the found edge); only the
  boundary is smoothed.

Replay (mirror + band 2; spot5, show2, spot1): with both off the eye images are 8daa024's word for word (spot1, spot5,
show2: blur, mirror, cone-xl + band 2). Pixels changed: Gap AA 0.17-0.31 %, Gap rows 0.16-0.25 %, both 0.31-0.50 %.
Crops (`/tmp/gapaa/`, not committed): `spot5-L-rows.png` (hole mask, off, rows, both: the fence's 28-row steps
become a slanted line), `spot5-L-aa.png`, `show2-L-aa.png` (palm trunk: the 1-3 px steps gone), `show2-L-rows.png`.

Cost: `vrstereo.comp` 30201 -> 30644 SPIR-V words (+1.5 %, the mark); `vrgapaa.comp` 5564 words, compiled at the first
switch-on in our arena. Lavapipe: the pair 2090 ms -> 2220-2280 ms with the pass (+6-9 %, most of it the run threads'
mask reads). Not measured on the console; if it scales like the eye pass (~2.9 ms a block) that is ~0.2 ms a block:
read the VR log's `block:` times with the switches on and off. Off: one bool a pair, no dispatch.

Switches `ps5-fg-vr-fill-aa`, `ps5-fg-vr-fill-rows` (live; menu VR 3D & head > More > Gap AA / Gap rows; History, the history fill, is there too and Tilt stereo moved to VR picture); the VR log
says `fill aa: Gap AA on, Gap rows off - each end placed from +-3 eye rows, drawn by coverage` on each change.
`replay.py run ... --set gapaa=1|2|3`.
