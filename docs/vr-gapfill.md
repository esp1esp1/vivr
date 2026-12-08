# VR gap fills on the replay (2026-12-08)

The gaps ("halos") beside near objects: one eye sees background the game frame never rendered, and the eye pass
(`native/m3b3/vrstereo.comp`, the `hole != 0.0` branch) has to make something up. Today it has two fills: BLUR (the
default, `flags` bit 3 clear: a 16-point patch 2..14 eye px into the far surface, +-12 4K rows) and MIRROR (bit 3,
`ps5-fg-vr-fill-mirror`: the far surface reflected about the edge by `hole_d`). The tester plays with MIRROR. This
note tries other fills on the PC replay (`native/tools/replay/README.md`) and scores them. Nothing here changes the
module: the variants are replay-only.

## How to run it again

```bash
R=native/tools/replay
/usr/bin/python3 -I $R/variants/make.py /tmp/gapfill/comp            # every variants/*.glsl -> /tmp/gapfill/comp/<name>.comp
/usr/bin/python3 -I $R/score.py /tmp/gapfill/all mirror=tree:8 blur=tree:0:8 cone-xl=/tmp/gapfill/comp/cone-xl.comp ...
/usr/bin/python3 -I $R/variants/compare.py /tmp/gapfill/all mirror blur cone-xl ... -- blur mirror cone-xl
```

- `variants/make.py` puts a snippet (`variants/<name>.glsl`) in place of the tree's two fill branches, and
  `variants/helpers.glsl` in front of `main()`. A variant then ignores flags bit 3.
- **Blur needs `tree:0:8`**: the captures were taken with MIRROR on (flags bit 3 set), so `blur=tree` replays the
  mirror. (The first run here made that mistake; the blur rows below are from a second run with the bit cleared.)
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

Selecting them on the console (not wired): `flags` has no free bit (bits 0-7 are taken, 8-31 are lift, lens matching
and edge fade), but `pc.phase` bits 8-15 are unused in the eye phases (`vr.inc` `vr_pair_phase`: the phase number,
bits 4-7 and the tag in 16-31). A switch file `/data/vivr/ps5-fg-vr-fill-soft` (read next to `VR_FILL_MIRROR_FLAG` in
`vr.inc`) could set phase bit 8, and vrstereo.comp take the cone branch when bit 8 is set (bit 3 deciding mirror /
blur otherwise), or the menu's Gaps row become BLUR / MIRROR / SOFT. Bit 9 for grade-mb if both go to the headset.

Foveation: the periphery's 2x2 blocks (phase 3) already run the fill once per four pixels, so a 9-point fill costs
about 2.25 points per periphery pixel there; using the 1-point MIRROR outside the fovea is the cheap option if the
cost shows up. The replay ran with foveation off, so these scores are the fovea's.
