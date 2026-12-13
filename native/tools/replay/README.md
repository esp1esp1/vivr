# VR stereo replay

Runs VIVR's eye pass (`native/m3b3/vrstereo.comp`) on a PC, on real frames captured on the console, so a change to
how the gaps beside near objects are filled (or anything else in the pass) can be looked at and scored without a
headset session per try. Built on upstream's replay tool (Swordpdf/ps5-mvfg PR #215, `replay_mvfg.cpp`); the
capture and the stereo replay are this repo's.

- `replay.py`: capture, build, run, check.
- `replay_vrstereo.cpp`: the host. It runs the module's own SPIR-V (`build.sh` checks it word for word against
  `vrstereo_spv.h` and `mvfg_classic_spv.h`) on lavapipe.
- `synth.py`: a synthetic set with the true eye images, to score fills against the truth.
- `score.py`: several `vrstereo.comp` variants side by side, scored inside the holes.

## Setup (PC)

- Docker. The first `replay.py build` makes the image `vivr-replay` (`Dockerfile`: `mvfg-build:latest` plus
  lavapipe).
- Python 3 with numpy and Pillow (`/usr/bin/python3` on Ubuntu has both through apt).
- `native/tools/local.json`: `"host"` (the console's IP) and `"ftp_port"` (the console's FTP server, default 2120).
  Only `capture` uses the console.

Sets live in `native/m3b3/runs/vr-<name>/` (gitignored). The build lives in `native/tools/replay/build/`.

## Capture (on the console, with the tester)

Needs a build with `vrcap.inc` (this branch), the game running in VR with the headset on, and VR eye pairs running.

1. Stand where the gaps show. Good scenes:
   - a pole, a lamp post or a sign post about 1 m away, with a far background behind it;
   - inside a car: the frame, the wheel and the seats against the street;
   - foliage, branches or a fence against the sky or a far wall;
   - walking slowly past parked cars or posts. Motion gives the flicker score two frames to compare.
2. Hold still or keep walking; the capture takes 3 consecutive real frames (about 0.1 s).
3. On the PC: `python3 -I native/tools/replay/replay.py capture <name>`. It creates `/data/vivr/ps5-fg-vr-capture`,
   waits for `vrcap: saved` in `/data/vivr/ps5-vr.txt` (up to 90 s), deletes the switch, downloads
   `/data/vivr/ps5-vrcap-*` and prepares the set.

What it costs:

- **Off** (no switch, the default): one cached switch check per worker poll (0.5 s) and one atomic load per real eye
  pair.
- **On**: about 286 MB of GPU-visible memory while armed (3 x 66.8 MB + 86 MB at PSSR 45 % on a Pro, eye scale
  1.40). It is freed after the save, once the last recorded frame has run on the GPU. The arm allocates it in the
  worker's poll (the `vrcap: armed` line gives the time), then one extra copy dispatch per frame for 3 frames. The
  ~286 MB write to `/data/vivr` runs on the writer thread, not in the game's frame (`vrcap: saved ... in N ms`).
- It needs the writer thread (`mvview: writer thread ... create 0` in `ps5-worker.txt`); without it the arm refuses.
- A switch left from an earlier session (a crash, a stopped `capture`) is deleted when frame generation loads.
- Give up: if no 3 consecutive frames ran in 30 s, the VR log says `vrcap: no 3 real frames in a row` and nothing is
  saved.
- The arm logs each buffer's mapping and protection (`vrcap: buffer 0 at ...`); it refuses memory the CPU cannot read
  or the GPU cannot write. The CPU never writes the buffers (vrcap.inc, the header: that store crashed the game).
- Bisecting a crash: `capture <name> --parts <words>` writes the words into the switch and only reports the log lines.
  `nodispatch` arms and records with no copy; `frame`, `depth`, `snap`, `eye` (comma-separated) copy only those.

For `check` (below) to match the console closely, capture with the UI out of the way:
`/data/vivr/ps5-fg-vr-hud-off` and `/data/vivr/ps5-fg-vr-ui-depth-off`, no banner, menu closed. The UI layer is not
captured.

The capture files stay in `/data/vivr/` (`ps5-vrcap-0..2.bin`, `ps5-vrcap-eye.bin`, `ps5-vrcap-index.txt`, and
`ps5-vrcap-hist.bin`). The next capture overwrites them; delete them when done.

## Start history

A replay used to start from nothing at the capture's first block: no history fill built up over many frames, no
steadied depth from the block before, the outer fill's colours from the pair's own. Since 2026-12-13 the capture
(`vrcap.inc vrcap_hist`, on with the switch's `all` or the word `hist`) also copies, just before the history fill's
pass of the block that starts the capture, what that block's passes read from the blocks before it:

- **`ps5-vrcap-hist.bin`** (40.3 MB at 1728x972, PSSR 45 % on a Pro; the plain capture 326.6 MB instead of 286.2):
  64 header words (`[0]` the block's seq, `[1..2]` the render size, `[3]` the parts, `[16..31]` the history fill's
  state words), the outer fill's 256 words, the depth steadying's history PASS 1 read (render size, rg32f, with
  parts bit 64), the history fill's history (render width x 2 x height, rg32ui, with parts bit 32; the fill's part
  only while its pass runs and does not start again that block). The index's first line has `hist <parts>` (0: not
  saved) and `hist_flags` (the history pass's calm hold 128 / stored guess 8). At most 8 copies are made an arm (the
  blocks that might start the capture); a capture whose first block is not the last one copied is saved without it.
- **`prepare`** checks the header against the first block and writes `start.txt`, `start.outer`, `start.stabhist`,
  `start.hist`, `start.hstate` beside `in/`. An older capture has none of them and replays as before.
- **`run`** and **`check`**, with the history fill on (`--console`, `check`) or `--prep`, replay the real blocks from
  the first one up to the selected one: the first from the console's start, each next one from the last one's replay
  (its `<out>.hist`, `.hstate`, `.stabhist`). The steadied depth with `--prep` should then match the captured one
  (not yet seen on a console capture). The outer colours are the ones before the block's first pair (a generated one in a plain
  capture), so they are not applied by themselves: `run --outer native/m3b3/runs/vr-<name>/start.outer`.
  `check` prints a line when the console's history pass settings differ from this replay's (`REPLAY_CALM`,
  `REPLAY_SPRITE`).
- **score.py** starts block 0's history fill from `start.hist` when present.
- **`selftest-start <name>`** checks the round trip with no console: block A replayed from nothing with the history
  fill and `--prep`, its outputs packed as the console saves `ps5-vrcap-hist.bin` and prepared back, then block A+1
  from that start against block A+1 from A's replay: every output word for word (`PASS`), and how far a start from
  nothing differs. It needs two consecutive real blocks with snapshots (a plain capture).

## Generated pairs

Two of the three eye pairs the headset shows are made from generated frames. `capture --gen` takes ONE block
instead of 3 real frames: the block's generated pairs (t = 1/3 and 2/3 at 30 fps), then its real pair, each with
what its eye pass read and the eye texture the console drew. Added 2026-12-10 for the ghost edge beside thin bright
bars while strafing; **not run on a console yet**.

```bash
R=native/tools/replay
python3 -I $R/replay.py capture <name> --gen        # makes /data/vivr/ps5-fg-vrcap-gen, then the capture switch
python3 -I $R/replay.py check <name>                # every pair replayed as on the console, against its eye texture
python3 -I $R/replay.py pairs <name> --console --crop x0,y0,w,h   # PNGs per pair, the strip sheet, the bar numbers
python3 -I $R/synth.py gencap gc-cap gc33 gc66      # the PC side's round trip on synthetic sets (see synth.py)
```

- **What a generated pair's slot holds** (`vrcap.inc`, the header): the generator's output image (where a real
  pair's slot has the 4K frame), the generator's level 0 at the pair's time (motion, depth, valid: `g_fg_lvl[g][0]`,
  where a real pair has the dilated depth), the steadied depth, the pair's push constants (`tg` = its t, its
  fovea box, its turned window), and its eye texture. No snapshot. The copy shader (`vrcap.comp`) is unchanged.
- **On the console**: `ps5-vrcap-0.bin`, `-1.bin` (generated), `-2.bin` (real), `ps5-vrcap-eye-0.bin`, `-eye-1.bin`,
  `ps5-vrcap-eye.bin`, `ps5-vrcap-index.txt` (`gen 1` in its first line, `gen <g>` per pair). 3 x 66.8 MB +
  3 x 86 MB = 458 MB at PSSR 45 % on a Pro, eye scale 1.40.
- **Memory**: the plain capture's 286 MB plus two eye buffers (2 x 86 MB = 172 MB, 164 MiB), allocated when the
  capture is armed with the switch present, freed after the save. If the two cannot be had, the VR log says so and the
  capture goes on without the generated pairs' eye textures (`check` then has only the real pair; `pairs` still
  replays all three).
- **Frame cost** (an estimate, not measured): the block taken runs three copy dispatches (about 150 MB each) where
  the plain capture's heaviest block runs one, so expect one long block - a visible hitch of a few frames - at the
  moment of the capture. Nothing else changes: no allocation and no CPU copy in the frame loop.
- **A block without generated pairs** is not taken (`ps5-fg-hidegens`, a frozen picture, VR pairs off): after 30 s
  the VR log says `vrcap: no block with generated pairs and its real pair that ran`.
- **In the set**: `in/0`, `in/1` (generated: `gen.words`, `gendil.bin`, `stabz.bin`, `console-eye.words`, and links to
  the real pair's frame, depth and snapshot), `in/2` (real), `frame-<k>.png` (the generated images and the real frame),
  `console-<k>-L.png` / `-R.png` (`console-L.png` / `-R.png` for the real pair).
- **`check`** differs from the console where it drew UI and, with the History fill on and no start history
  (above), in the gaps the history filled (the replay's history starts from nothing at the captured block).
- **`pairs`** takes `run`'s settings. Without `--console` the gap fill is reset to the blur and the band / edges /
  history are off, as in `run`. `--set fill=N`, `--set edges=N`, `--set band=N`, `--set thin=1` change one field of
  the captured words (with `--console`: the console's picture with only that changed).

### The thin-bar capture (tester steps)

1. A build with `ps5-fg-vrcap-gen` support, the game in VR. Settings as they are when the ghost edge shows; for a
   clean comparison no banner, the menu closed (`ps5-fg-vr-hud-off` and `ps5-fg-vr-ui-depth-off` help `check`).
2. Stand so the white hoop railing is in front of a darker background, 1 to 3 m away, near the centre of the view.
3. Start strafing (left stick fully sideways, no head turn, no camera turn) and keep strafing: say "go" once the
   ghost edge shows.
4. On "go" the PC runs `python3 -I $R/replay.py capture rail-gen-1 --gen`. Keep strafing until the picture hitches
   once (the capture; within about 2 s), then 2 s more. The fetch takes a few minutes (458 MB over FTP).
5. Repeat once strafing the other way (`rail-gen-2`), and once standing still (`rail-gen-still`) as the reference.
6. The files stay in `/data/vivr/` (`ps5-vrcap-*`, 458 MB): delete them when done.

### The analysis

1. `replay.py check rail-gen-1`: the three pairs should match the console outside UI and history-filled gaps. If a
   generated pair does not, the capture is wrong (see "Not verified" below) and the console's own eye images
   (`console-<k>-L.png`) are still good evidence.
2. Find the railing in `console-2-L.png` (the real pair, 2688x3024 at eye scale 1.40) and pick a crop round one bar,
   about 96x64 eye px, wide enough for the bar's place in all three pairs and both eyes.
3. `replay.py pairs rail-gen-1 --console --crop x0,y0,w,h` writes `out/pairs-strip-L.png`, `-R.png` (columns: gen
   t=1/3, gen t=2/3, real; rows: the console's eye image, the replay, the replay with its gap pixels red) and
   `out/pairs-bar.txt`, a line per pair, eye and source:
   - **bar x**, width: where the bar is in the crop. In a strafe it should move by equal steps from pair to pair; a
     generated pair whose bar is doubled, wider or off the line is the generator's doing (look at `frame-0.png`,
     `frame-1.png`: the generated images themselves, before our eye pass).
   - **pale beside it** (left / right): the share of pixels within 12 px of the bar that are between the
     background's and the bar's level - the ghost. Compare the generated pairs with the real pair and with the
     standing-still capture. Pale in `frame-<k>.png` already = the generator (or the game's frame); pale only in the
     eye images = our eye pass.
   - **gaps**: where the replay's gap mask sits against the bar (left / right of it, on it, its centre's distance).
     In the real pair the gap sits on the side the eye's offset uncovers. A gap that lies ON the bar or on the pale
     pixels in a generated pair, or on the other side, means the generated pair's depth (level 0 at t) does not line
     up with the generated image there: the fill, band and edges then smear the bar.
4. Split it: the same command with `--set band=0 --set edges=0` (`--tag noband`), `--set fill=0` (`--tag blur`),
   `--set thin=1`, and without `--console` (the plain blur, no band, no edges, no history). The pale share that stays
   with all gap handling off is in the generated image; what goes away is ours.
5. The depth itself: `in/0/gendil.bin` is the generated pair's level 0 (rw x rh x 4 half floats: motion x, y, depth,
   valid), `in/2/dil.bin` the real pair's. A bar whose depth column is wider than, or beside, its picture in
   `frame-0.png` (scaled by 3840 / rw) is the mismatch the gap mask shows.

Levels: lo = the crop's median luma (the background), hi = its 99.5th percentile (the bar); a bar pixel is over
lo + 0.6 (hi - lo), a pale one between lo + 0.2 (hi - lo) and that. A textured background inside the crop spoils
them: keep the crop tight, and trust the sheet over the numbers.

### Not verified

Nothing of this ran on a console. Checked on the PC only: the module builds, and `synth.py gencap` (a synthetic
generated-pairs capture written in the file layout `vrcap_save` writes, prepared and replayed) gives the same eye
words for all three pairs. Open until a console capture: that the generator's output view and level 0 read through
`vrcap.comp` as the real frame and the dilated depth do (same formats, other images), the HDR output image's words,
the memory (458 MB armed) on a Pro and a base PS5, the hitch's length, and whether level 0 at the pair's time is still
intact when the copy runs (it is recorded right after the pair's eye pass, before the generator's next round).

## Run

```bash
R=native/tools/replay
python3 -I $R/replay.py list
python3 -I $R/replay.py run <name>                       # the last block: out/base-2-L.png, -R.png, -holes.png
python3 -I $R/replay.py run <name> --block all --tag mirror --flags 8
python3 -I $R/replay.py run <name> --comp /path/to/vrstereo.comp --tag mine
python3 -I $R/replay.py run <name> --crop 900,1200,600,400
python3 -I $R/replay.py check <name>                     # the console's own eye texture against the replay
```

How a run is set up:

- **Push constants**: the capture's, with what is not captured taken out:
  - the UI layer, HUD boxes, the banner and the panel (`flags` bits 1 and 6, `phase0` bit 6, `phase1` bits 4 and 7,
    `stab` bit 1);
  - the console's gap fill: back to the default blur (`flags` bit 3 mirror, `phase1` bits 8-14 fill and edges), so
    `--flags`, `--set phase1=...` and score.py's variant bits pick the fill whatever the capture had;
  - Gap AA and Gap rows off (`eye_geom` bits 27-28; `--set gapaa=1` / `2` / `3` puts Gap AA, Gap rows or both on, and
    the replay runs `vrgapaa.comp` after each pair as the module does);
  - the head pose is fixed: rotation identity, no head roll and no aiming eye (`stab` bits 2-7 and 16-31);
  - foveation is off (fovea word 0).
- **Options**:
  - `--console` keeps all of them as captured;
  - `--fovea console|hex`, `--flags` / `--not` (hex OR / clear);
  - `--set field=value` for any push constant (`replay.VR_FIELDS`), `phase0`, `phase1`, `fovea`, `hud`, or
    `prep.<field>`.
- **Phases**: one pair runs as on the console: 2 (clear), 0 (marks, disparity map), 1 (eye pair), 3 (periphery).
  Bindings are as `vr_record_pair` sets them; overlay, panel, hands and UI images are empty.
- **Depth**: by default the replay uses the VR generator's dilated depth and steadied depth as captured, bit for
  bit. `--prep` makes them instead with the generator's PASS 1 (`mvfg_classic.comp`, the module's SPIR-V) from the
  captured snapshot, and prints how many words match the capture:
  - the dilated depth matches 100 % (it uses no history);
  - the steadied depth differs where the console's history held a depth step (the replay has no history), unless
    the capture has its start history ("Start history" above). Synthetic sets always use `--prep`.
- **Hole mask** (`-holes.png`, red): the eye pixels that took the hole branch. The replay runs a second copy of the
  pass with one side write (`build.sh` "probe"; its eye texture is checked word for word against the module's).
- **Speed**: about 6 to 7 s per block. Runs are deterministic: byte-identical across runs and lavapipe thread counts.
- **Pass times**: the host prints `history: ... pass N ms` and `gap aa: N ms` (lavapipe: compare variants with each
  other only). lavapipe compiles a pipeline at its first dispatch, so with `REPLAY_WARM=1` in the environment each timed
  pass runs once before (into scratch: the outputs stay the same) and the times are the runs' alone. A pass's
  workgroup size is read from its SPIR-V, so a variant may tile otherwise.
- **The outer fill over time**: every run writes `<out>.outer` (the fill's colours after the pair, 256 words);
  `run --outer <file>` (a file inside the repository) starts the pair from an earlier one's, so the easing runs as on
  the console. Without it the pair starts from its own colours.
- `--stereo` is accepted and changes nothing: every run is stereo.

`check` replays the last block (every pair of a generated-pairs capture) with the console's push constants and
compares it with the eye texture the console drew. On a synthetic-made capture it gave 99.97 % of words equal. Expect differences where the console drew UI.

## Score gap fills

```bash
python3 -I $R/score.py /tmp/vrscore base=tree mirror=tree:8 mine=/path/to/vrstereo.comp [-- <set> ...]
```

- **Variants**: each is `name=<vrstereo.comp | tree>[:<flags OR hex>[:<flags clear hex>[:<phase1 OR hex>[:<band>]]]]`;
  phase1 bits 8-10 pick a trial fill, 11-14 the gap edges' width (bit 15 is HDR's) (these replace the capture's: captures since
  2026-12-08 have a fill and edges set), `band` the gap band's width (0-7 eye px, `eye_geom` bits 29-31;
  `docs/vr-gapfill.md`).
- **Sets**: every prepared set (or those named after `--`), every block, every variant.
- **Mask**: the first variant's hole mask, so put one whose source has the probe's anchors first.
- **Output**: `scores.csv`, plus `sheet-<set>.png` with the densest 384 px of holes, per variant, left eye then right
  eye.

Columns (luma levels 0..255, means over blocks):

| Column | What |
|---|---|
| `holes` | the share of eye pixels in the mask (%) |
| `diff`, `diff24` | the mean difference from the first variant inside the mask; the share over 24 levels |
| `flicker`, `flicker24` | the change of each hole pixel against the previous frame's eye image at the same background point. Motion-compensated with the game's motion 8 eye px into the far surface. Only pixels that are holes in both frames and whose far surface the previous frame also saw |
| `floor` | the same change in the 4K frames themselves at those points: the game's own change (lighting, TAA) |
| `pairs` | how many pixels `flicker` counted per frame pair |
| `seam_bg`, `seam_obj` | the luma jump between a gap's end pixel and the real pixel beside it along the row, at the background's end and the near object's |
| `edge_bg`, `edge_obj` | the same jump one pixel further out, in the real picture |
| `truth`, `truth24` | synthetic sets: the error against the true eye images inside the mask |
| `line_bg`, `line_obj`, `line_ref` | a line along the gap's ends: the strongest 1-2 px ridge (a pixel brighter or darker than both beside it, by the smaller step) among the gap's last pixel and the 4 real ones past it, at the background's end and the object's; `line_ref` the same 8 px further out, in the real picture |
| `flicker_end` | `flicker` of the 3 real pixels past each end of the mask (where a band fills, and the line is) |
| `flicker_last`, `truth_last` | the same for the last frame pair / block only (a history fill has no history in block 0) |

On a synthetic set:

- a `(truth)` row scores the true images as a variant;
- flicker counts only the mask pixels that truly are holes.

On `synth-a` (2026-12-08), flicker was blur 20.6, mirror 28.1 and truth 5.3 (floor 0.2). Truth was 36.7 for blur
and 34.0 for mirror.

Fill variants (`variants/`: `make.py` swaps a snippet in for the fill, `compare.py` labels the sheets) and their scores
on the captures: `docs/vr-gapfill.md`. The captures were taken with MIRROR on; since `4ac4dec` the replay clears it,
so `tree` is the blur (`tree:0:8` also works). Scores made before `4ac4dec` replayed the capture's mirror for `tree`.

The gap band (`ps5-fg-vr-fill-band`, `docs/vr-gapfill.md` "Gap band") is in the push constants' `eye_geom` bits
29-31 (bits 20-26 the guard band, 27-28 Gap AA / Gap rows): a capture keeps the band it was taken with
(`replay.py run --set eye_geom=...` changes it). Every capture so far has bits 27-31 clear (taken with the band off),
so captures made before the band moved from bits 30-31 replay the same.

The history fill (`ps5-fg-vr-fill-history`, the module's `vrhist.comp`; docs/vr-gapfill.md "History fill"): a variant
with phase1-or bit 2 (`tree:0:0:104` = CONE-XL + history) is replayed with `vrhist.comp` run before each block's eye
pass, as `vrhist_record` runs it, block 0 from nothing and each next block from the last one's history (`push.txt`
`hist`, `<out>.hist` + `.hstate`); the host prints the share of the sampled hole pixels it covered, as the VR log's
`history:` line. `replay.py run` clears phase1 bits 2 and 3 unless `--console`. The probe's hole marks are binding 13
(11 and 12 are the history's).

The HUD trials (`ps5-fg-vr-hud-rows`, `-hud-fill`, `-hud-lock`; TODO.md "HUD fixes on trial") need a UI layer: `run <name>
--console --ui layer.png` (the capture's HUD bits kept), then `--set seq=<seq | 0x40000000>` (rows), `| 0x80000000`
(fill; a capture does not hold these two bits) and `--set stab=<stab | 0x8000>` (lock). A turned generated pair:
`--set phase1=<phase1 | 0x10> --set tg=0.3333 --set rot0=.. rot2=.. rot6=.. rot8=..` (a yaw of the turn's share) with
`--ui layer.png:frame-ui.png`, the second the UI the generated frame holds (the fixed HUD at t of its opacity plus
A's copy a turn aside, or with the generator's fix the layer itself). The generator's resolve is not replayed.

## Compare two variants (A / B videos)

`compare.py <set> --a <variant> --b <variant> [--name N] [--eye L|R] [--crop x,y,w,h] [--zoom N] [--seconds 10]`
replays every block of a set with two of `score.py`'s variants (without the name: `tree`, `tree:8`,
`tree:0:0:104`, another branch's `vrstereo.comp`...) and writes, in `<set>/out/cmp-<name>/`:

- `A.mp4`, `B.mp4`: one eye, lossless H.265, the blocks played forward and back so the loop has no jump;
- `sbs.mp4` (A | B at half size) and `diff.mp4` (|A - B| x 8) for any player;
- `change.png`: per variant, how much each pixel changes from block to block (camera motion not taken out: read it
  as A against B);
- `<name>.compare.json`: the project file of the slider viewer in [apex-compute/ANR](https://github.com/apex-compute/ANR)
  (`renderer --compare --project FILE`). That viewer is an external, optional tool with no licence: build it yourself,
  never copy its code or ship its binaries here. It needs a real GPU; with Intel's driver (Mesa, 2026-12-11) its
  pictures came out colour-negative, with NVIDIA's they are right
  (`VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/nvidia_icd.json`);
- `provenance.json`: both variants, the shaders' and every input file's sha256.

Needs `ffmpeg` on the PC. A full-eye compare of a 3-block capture takes about a minute and 250 MB; `--crop` with
`--zoom` keeps it small. `REPLAY_GPU=1` runs the replays on the PC's NVIDIA GPU (docker `--gpus all`, NVIDIA's
container toolkit): faster, but not bit for bit lavapipe's pictures, so never compare a GPU replay with a lavapipe
one, and keep lavapipe for identity checks.

## Synthetic set

```bash
python3 -I $R/synth.py make synth-a       # a wall at 40 m, a pole at 1.2 m, a box, twigs; 3 frames, camera 5 cm/frame
python3 -I $R/synth.py make synth-b --frames 12 --step 0.01            # a slow walk, 12 frames
python3 -I $R/synth.py make synth-c --frames 16 --step 0.02 --sway 10  # swaying left and right, 16 frames
python3 -I $R/replay.py run synth-a --block all --tag base
python3 -I $R/synth.py score synth-a base # holes / true holes / rest against the truth
```

Outside the holes the replayed eyes match the truth within 0.4 levels on average (0.2 % of pixels over 24, at
edges).

`--gen T` (0 < T < 1) makes every block after the first a generated pair at t = T, from an ideal generator: the frame
(`gen.words`) is drawn from the camera between the last frame's and this one's, with its motion and depth
(`gendil.bin`); `replay_vrstereo` takes them in place of the real pair's after the history pass, as the console's
generated pairs do, with `tg` = T. The truth is drawn from the same in-between camera. The history still advances
from the real frames. Used for `ps5-fg-vr-fill-next` (`docs/vr-gapfill.md`, "Fill from the next frame").

```bash
python3 -I $R/synth.py make synth-wg33 --frames 8 --step 0.047 --gen 0.333333  # walking pace, pairs at t 1/3
```

`synth.py gencap <new set> <--gen set> [<--gen set at another t>]` writes block 1 of one or two `--gen` sets of the
same walk as a generated-pairs capture's files ("Generated pairs"), prepares them and runs `check`: every pair must
come back with the same eye words (exit 1 otherwise).

```bash
python3 -I $R/synth.py make gc33 --frames 2 --step 0.047 --gen 0.333333
python3 -I $R/synth.py make gc66 --frames 2 --step 0.047 --gen 0.666667
python3 -I $R/synth.py gencap gc-cap gc33 gc66
```

The fovea box (`ps5-fg-vr-fovea-box`, vrstereo.comp "THE FOVEA BOX", `native/m3b3/vrfovbox.h`): with
`REPLAY_FBOX=auto` the host sizes the box from the block's fovea word as the module does and dispatches phase 1 over
it; `REPLAY_FBOX=4x4` forces half sizes (32 eye px each). `REPLAY_POISON=1` starts the eye texture at 0x5a5a5a5a and
prints `undrawn: N eye pixels` (words still so in the eye images; the bands keep it, so not for identity runs). Use
`--fovea console`: without it foveation is off and the box changes nothing. With `REPLAY_WARM=1` and neither the
history nor Gap AA on, the pair runs once untimed first, so `pair: N ms` is the warm pair's.

## The generator's replay

`replay_gen` (built by `replay.py build`) runs the VR generator itself (`mvfg_classic.comp` passes 1 to 6, the
module's SPIR-V) on two real frames in a row of a set (an ordinary 3-frame capture, not `--gen`: that holds no frame
A) and writes the two generated frames and level 0. Under a second a block on lavapipe.

```bash
docker run --rm --user $(id -u):$(id -g) -v $PWD:/work -w /work vivr-replay native/tools/replay/build/replay_gen \
  native/m3b3/runs/vr-<name>/in/0 native/m3b3/runs/vr-<name>/in/1 native/tools/replay/build <out prefix> 1728 972 \
  hud_mask=10     # hex: 1 HUD boxes (with hud=<tags word>), 4 HEAD (with q_ab, q_prev, tan), 10 soft edges, 20 still around
```

It writes `<out>.gen0` / `.gen1` (3840x2160 words, t0 / t1), `.lvl0` / `.lvl1` (level 0, rw x rh half4), `.keys0` /
`.keys1` (0 = a hole) and `.dil`. Checked against the console (vr-genstrafe-1210, a `--gen` capture, its B as both
frames): level 0's motion differs by more than 0.5 px in 0.01 % of texels (t0, t1 and the head turn were passed as
decimals). The resolve is not checked against the console: no capture holds A, B and the generated frames.

## Left out

- **The game's UI layer, the banner, the menu panel and the hands** are not captured. Runs draw no UI. `check`
  differs where the console drew any.
- **Generated (in-between) frames' eye pairs**: only with `capture --gen` ("Generated pairs" above), and then one
  block. A third generated pair of a block (a game frame slower than 30 fps: `mvfg_record_extra`) is not taken.
  score.py reads a set's blocks as frames in a row, so it is not for a generated-pairs set.
- **The steadied depth's history**: `--prep` starts without it (see Run) unless the capture has its start
  history. The captured depth is exact.
- **Upstream's flat replays** (`replay_mvfg.cpp`'s MOTION / FSR3 paths) were not brought over. VIVR's generator
  shaders differ from upstream's, and this tool is for the eye pass.
- **Lens matching**: `flicker` assumes flags bits 16-23 = 0, the default.
