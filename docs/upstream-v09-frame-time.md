# Upstream ps5-mvfg since v0.8: what could buy back GPU frame time for the PS VR2 mod

> Desk research, 2026-12-04, against upstream main `acffb49` (not released; v0.9 test builds). Candidate 1 has since been measured on the console (section 1, "Console results"); the rest are numbers from upstream's commits and PRs or from our own earlier measurements, with estimates marked [INFERENCE].

Range: `v0.8` (`d7a103e`) .. `main` (`acffb49`), 117 commits (GitHub compare API: "ahead_by": 117). Sources are the GitHub commit `.patch` pages, the PR pages (#164, #157, #178, #182, #138, #124), raw files on `main`, and our worktree `~/code/ps5-vi-vr-wt` (branch `merge-v0.8`). Anything not backed by a source is marked **[INFERENCE]**.

## Verdict (ranked)

| # | Candidate | Expected VR saving | Confidence | Merge cost |
|---|---|---|---|---|
| 1 | **PSSR at reduced scale** (`pssr-35` + `ps5-preset` + early snapshot, #164) | Game: render work at 34 % of 1296p's pixels, minus PSSR's ~2 ms and a 4K post chain **[INFERENCE]**; likely lands near our 720p rung with a sharper picture. Ours: generator render-size passes 4.29 → ~1.46 ms (≈ −2.8 ms) **[INFERENCE, linear in pixels]** | Low: no source isolates the game's saving; flat 40→120 numbers only | Cost test: none (keep-pssr + XML). Quality: moderate (early-snapshot port, 2 patches, classic pass 0) |
| 2 | **Live render size through the game's device reset** (#157 + fixes) | Live drop 1296p → 1080p/720p in heavy scenes. Our club ladder: GPU wait 7.0 → 6.3 / 5.1 ms median; the 1440p-type cliff (25 ms, 28 catch-ups/s) avoided | Medium (base PS5 only; haze bug; 0.6–1.3 s hitch per switch) | High (new 1173-line `upscale_live.inc`, `mvview.inc`, menu) |
| 3 | **1260p VR rung** instead of 1296p (upstream's BALANCED 1260P) | −5.5 % render pixels, ~0.1–0.3 ms **[INFERENCE]**; avoids the 1296p motion corruption seen on base PS5 | High that it works, low saving | Trivial (`make_xml.py` row + `gp_vr_res`) |
| 4 | Early snapshot as a **GPU timestamp point inside the game's stream** | Measurement only: splits the game's GPU time before / after the upscaler, as VR-DESIGN.md:456-459 asked for | Medium (works only while PSSR is live) | Comes with #1 |
| 5 | Shader-compiler arena `f4c1f5f` (+ `cbcc693`) | 0 ms; start-up memory robustness with our extra VR pipelines | High | Trivial (`heap.cpp` +18, same structure as ours) |
| – | Sharper resolve, cost switches, UI masks, FSR3 (#153/#182), Anti-Lag (#178), GAME TAA L3+R3 fixes, #166-168 | None for VR GPU time (details below) | – | – |

Side findings, not frame time but important:
- **(a) Base PS5 VR at exactly 1080p - done in c94 (`res-1116`, the base-PS5 VR default; untested on a base PS5).** Our default for a base PS5 was `res-1080` = 1920x1080 (`native/one/patches.inc` `gp_vr_res`). Upstream measured that at exactly 1920x1080 the game puts its 1080p HUD target on the motion vectors' memory whenever the HUD is up: "base PS5 captures: 23-25 % garbage with the HUD, 0 % without; the '1080p (ZiZc3)' XML does the same. 1116p: 0 %" (commit `b873742`; `docs/fsr3.md` line 156 on main). The VR generator reads that motion with no passthrough: a base-PS5 tester's photo (a car's dash, HUD up) shows the blocks. The early snapshot does not cover it (it needs PSSR live).
- **(b) `+0xe7c5590` is not a game global; it is our own published inputs (checked 2026-12-04).** Upstream's `upscale_live.inc` (`e05b9d7`) says "The game keeps both in a global at eboot +0xe7c5590". The eboot's program headers (`~/opt/g6/eboot-01.002.001.elf`) say otherwise: the last writable segment (VA `0xa3f0000`, memsz `0x43d54e8`) ends at `0xe7c54e8`, and the next one (`0xe7c54f0`) has no permissions. `0xe7c5500..` is the unused tail of that last page, which `mvview.inc` fills with `struct mv_pub` (magic, seq, calls, cuts, upscaler, `in[22]`), so `+0x90` is `in[13]`, the upscaler apply's inputs as the module copies them each frame. Upstream reads its own copy there, which is why it found the texture objects. No conflict with our writes.
- **(c) Upstream main flips the PSSR default on a Pro.** `gp_keep_pssr()` returns true unless `/data/ps5-fg-nopssr` exists (`native/one/patches.inc` lines 56-64 on main). A blind merge would make VR launches keep PSSR.
- **(d) Module size limit.** `3331774`: "the module grew to 0x2038000 bytes, past its 32 MiB pre-reserved region: it loaded late without its pool and module_start failed". This matters when pulling upstream's large new files (`dcbprobe.inc` +1327, `upscale_live.inc` +1173, `thunt.inc` +549) into our larger module. We hit it with c92 (0x2014000: VR started flat, ~590 MiB gone); `build-m3b3c.sh` now fails such a build (c93).
- **(e) The VR-DESIGN "PS5 preset" result is odd [INFERENCE].** VR-DESIGN.md:383-384 records "catch-up seconds 2% at 1296p … with VI-Patch's PS5 preset off (39% with it on)". But our `make_xml.py:24-26` says `pssr-off` already makes the cached "is Pro" byte `0xe0e7650` read 0, and that is the byte the preset's 22 lines redirect. With `pssr-off` the preset should change nothing, so that 39 % probably came from something else. Re-measure before using it against PSSR.
- **(f) LSFG Guard at a sub-1440p flat launch.** Our `lsfg_guard_record` snapshots at `FG_RW x FG_RH` (`mvfg.inc:1203-1231`). Upstream `325adf5` (arctco) fixed exactly this: "read the motion and depth as 2560x1440 and the Guard's player outline came out ~1.3x too large". Flat only; VR never loads LSFG.

---

## 1. PSSR 35 % (#164: bsk193; merged onto #157 in `ce2244f`)

### What it is (sources)

| Commit | What |
|---|---|
| `e037bcb` | "PSSR 35 %: render size 1344x756 (was 2560x1440), scale 3840/1344; no generated frames when the game's motion / depth size is not this build's". `MVFG_RW/RH 1344x756`, `S = 3840/RW`; `mvfg.inc` refuses any other descriptor size. |
| `f18e795` | "Early snapshot: the motion + depth copy runs in the game's command stream right before PSSR (hooks on libScePsml_mfsr2's size query and command write); the end-of-frame pass 0 only sets the tag". Adds `native/patch/poke.c`. |
| `179e14f` | "One ELF for the PSSR 35 % setup": built-in patches `pssr-35` and `ps5-preset`, on by default on a Pro where PSSR is live (`make_xml.py`, `game_patches.h`, `PPSA38500.xml`, `patches.inc`). |
| `27096be` | Capture staging at the PSSR size: "the motion buffers shrink from 118 MiB to 32 MiB". |
| `325adf5` | (arctco) LSFG Guard snapshot at the render size (side finding (f)). |
| `ce2244f` | "Merge #164 … onto #157": the early snapshot now uses the live render size (`fg_render_size`), bsk's "this build is for 1344x756" refusal is gone, and "PSSR is still kept by default on a Pro whose copy has it (with pssr-35 and ps5-preset)". "Not yet run on a console." |

**The patches (`179e14f`, `make_xml.py`):**
- `pssr_35 = [(0x066e6bc5, "4181f870080000751a81f9", "b83333b33ec5f96ec0eb37")]`.
  - The function at eboot `0x62e6b90` "picks PSSR's render size (4K output, quality mode 3: 2240x1260; else output x a table's factor)".
  - The 4K special case becomes `mov eax, 0.35f; vmovd xmm0, eax; jmp`, giving 1344x756 at 4K.
  - PR: "25 % crashes on 11.60's PSSR; 35 / 42 / 50 / 58 % run."
- `ps5_preset`: "22 places that read the game's 'is this a Pro' byte (eboot 0xe0e7650) read a zero instead - the game loads the base console's graphics configuration".
- XML note: "PS5 Pro with PSSR: PSSR renders 1344x756 and upscales to 4K."

**The early snapshot** (`f18e795`; on main `native/m3b3/mvfg.inc` ~1652-1806 @ `acffb49`):
- "The game's PSSR wrapper (eboot+0x43875a0) asks libScePsml_mfsr2 how many words its dispatch needs (import ZLL31lzzxr4, GOT eboot+0xa3eb360) … has the library write them there (import lrJwpLjKXRc, GOT eboot+0xa3eb368)."
- `es_size_hook` adds our block's word count; `es_write_hook` copies our block to the start of the span and hands the library the rest.
- The block is pass 0 alone, built by the worker for frame f+2 when frame f is published (`es_build` in `worker_frame`).
- `ES_RING 8`, `ES_MAX_WORDS 4096`; it uses `g_label+192` as its marker.
- A block not ready in time means "that frame's tag does not match and it is shown without generated frames".
- While early snapshots arrive, the chain's pass 0 only sets tag flags (`pc.stale` bit 2, an 8x8 dispatch). Live switch: `/data/ps5-fg-noearlysnap`.
- Size: since `ce2244f` the live render size from the descriptor, so 1344x756 under `pssr-35`.
- Why it exists: "With that preset the game reuses the motion image after PSSR, which showed as grain over the whole picture" (PR #164).
- Cost: "No measurable cost" (PR #164).
- Log lines:
  - `early snapshot: hooked the PSSR library's size query (…) and command write (…); RELRO back rc N`
  - `early snapshot: first block built (frame N, W words)`
  - `early snapshot: running in the game's stream before PSSR (first frame N; built B, missed M)`
  - `early snapshot: not hooked (…)`

**Ported (c93, `mvfg.inc` + `loop_label_inline.inc`):** the classic (VR) generator only; gen92 and upstream's generator
keep their end-of-frame pass 0. Cause found on the console with PSSR 35 % and the preset off: the dynamic minimap (and
cars) make the game reuse the motion image after PSSR, and our end-of-frame copy read garbage that looked plausible
(sanitizing NaN / long vectors in pass 0, c91, did not help). The owner's headset A/B: squares gone with the early
snapshot, back without it. The slots are on the heap: as a 128 KiB static array they pushed the module past its
pre-allocated 32 MiB region and VR started flat (c92); `build-m3b3c.sh` now fails a build whose module does not fit.

**Measured (PR #164, PS5 Pro 11.60, 120 Hz, 40→120, SDR, flat):**
- "Standing still: 40.0 real / 120 shown, about 10 ms spare per real frame."
- "City drive with the preset: average 39.6 real; 10 % of samples below 115 shown (worst 105). The city is CPU-bound there."
- Earlier, in `8d1bc02`: "r18 left 0.1 ms of a 25 ms frame spare where the creator's main left 5.8".
- [INFERENCE] These do not isolate the game's PSSR saving. Between the 0.1 ms and 10 ms readings bsk also cut the generator from fixed 2560x1440 passes to 1344x756 (`e037bcb`), so part of the gain is the generator's own size.
- The upstream owner adopted it as the Pro default: "the owner's PS5 Pro 13.00 with PSSR kept at 35 % (bsk's default on a Pro now)" (PR #138 comment).

**PSSR's own cost:** "PSSR requires around 2 milliseconds on the PS5 Pro for rendering to 4K" (Digital Foundry via [heise](https://www.heise.de/en/news/Playstation-5-AI-upscaling-QSSR-comes-to-the-standard-console-11473697.html)). It is GPU time, competing with Hmd2's reprojection.

**Known issues (PR #164):**
- Ghosting near the money.
- World markers step at the real rate.
- Car shadow ghosting.
- "Kernel panics at game launch with the payload waiting were seen several times … cause unknown".
- Untested: HDR, 13.00 (at the time), base PS5.

### Does it fit our VR path?
- **Generation: yes.** `mvfg_classic` takes the live size from the motion descriptor and accepts 640..2560 × 360..1440 (`native/m3b3/mvfg.inc:1104-1129`). Upstream says that under PSSR at reduced scale the motion and depth are "at the render size, in render pixels: used as they are" (`fg_render_size`, main ~1462-1491).
- **Stereo: works, quality drops.** `vr.inc:2771-2778` uses `pc.rw/rh = g_fg_round.rw/rh`, so depth is 1344x756: 2.86 4K pixels per depth texel against 1.67 at 1296p. VR-DESIGN.md:389-392 already traces wire and twig shimmer to "lines thinner than a render texel"; expect more of it, and coarser disocclusion edges **[INFERENCE]**.
- **The upscaler inputs our VR uses** (near plane `+0x40` with its frame tag, vertical FOV `+0x48`; `mvfg.inc:1074-1083`) would come from the PSSR apply hook, which we already have (`mvview.inc:22-31`, `178-210`). Upstream says the PSSR apply gets "the same inputs" (#36 / #73, README). Verify the logged near/vfov under PSSR.
- **Without `ps5-preset` the game runs the Pro tier.** Our own measurement: "Pro mode whole: the game's frame 15-17 ms late" (VR-DESIGN.md:470-478). So the preset is needed. With the preset the motion image is reused after PSSR, so our end-of-frame pass 0 (`mvfg.inc:1162`) reads noise and the early snapshot must be ported. Whether depth is also reused is not stated.
- **Memory.** With PSSR live our loader turns GPU memory −1 GiB on by itself (`patches.inc:42-56, 328`; "PSSR's ~1 GiB sits below the game's GPU block … 24 MiB left"). VR eye buffers are capped "between 523 and 573 MiB" (VR-DESIGN.md:320-328). Pro mode already needed a further 256 MiB shrink "to leave room for the headset" (README.md:140). Expect an eye-scale step-down or a further shrink **[INFERENCE]**.
- **Post chain at 4K [INFERENCE].** PSSR outputs 4K ("upscales to 4K"), and the game's post chain runs at the upscaler's output (#157: "post-chain scale … 3840x2160: post effects and HUD at 4K"; base PS5 at 4K output "about 30 fps").
- **Picture [INFERENCE].** The headset samples the 4K picture: "GTA's 4K picture holds ~21 [px/deg] … its 1296p rendering ~12.6" (VR-DESIGN.md:352). A PSSR 4K picture from 756p may hold more than 1296p TAA, but a 2.86× per-axis upscale is aggressive.
- **Hmd2 judder.** At 720p the frozen-pair doubling was gone ("720p → none", VR-DESIGN.md:377). A 720p-class render under PSSR may do the same if PSSR and the 4K post chain don't add the load back **[INFERENCE]**.
- **Where the saving would show [INFERENCE].** At 1296p the club is CPU-bound ("the GPU waits for the game's CPU", VR-DESIGN.md:450-459). So PSSR 35 % would help in GPU-bound stretches (glass tower, club bad stretch: GPU wait 25-30 ms), not the median.

### Estimate against 1296p without PSSR [INFERENCE]
- Ours: snap+prep+scatter+pyramids 4.29 ms × 0.34 ≈ 1.46 ms, saving ≈ 2.8 ms a block. The stereo mark phase shrinks a little; resolves (4K) and the eye warp stay the same.
- Game: render-size passes at 0.34×, plus PSSR ≈ 2 ms, plus post at 2.25× the pixels (4K vs 1440p). The same render cost class as our 720p rung, which our club ladder shows at 5.1 ms GPU wait median against 7.0 at 1296p, 0 catch-ups (VR-DESIGN.md:445-449). The net against 720p TAA is probably negative (PSSR + 4K post); the gain is picture quality.
- Other scales: 50 % gives 1920x1080 depth (better stereo) but likely costs more than 1296p TAA once PSSR and the 4K post chain are added **[INFERENCE]**.

### Test plan
- **E0 baseline:** the club, same spot, 1296p, current VR set, 90-120 s. Read in `/data/ps5-vr.txt`:
  - `timing: flipped …`
  - `hmd2 catch-ups …`
  - `block: our GPU work after the game's frame …`
  - `stages (GPU clock, ms a block …): snap … prep … scatter … pyramids … resolves … | eye pairs: marks … warp …`
  - `game: our block started … ms after the hand-in …`
  - Optionally the game's "GPU" f32 at `[*0x0E7F1F50 + 0x38]`, read-only with the owner's OK (VR-DESIGN.md:450-453).
- **E1 cost only, no code:**
  - Setup: create `/data/ps5-fg-keep-pssr`. Put a player XML in `/data/ps5-fg-patches/` with upstream's two entries (copy the `PSSR scale 35 %` and `PS5 preset on PS5 Pro with PSSR` metadata from upstream `patches/PPSA38500.xml`), switch both on under Game patches > Your XML patches. The sites are outside `UP_KEEP` (`user_patches.inc:58-75`).
  - Expect in the loader log:
    - `PSSR: /data/ps5-fg-keep-pssr is there - keeping PSSR (experimental)`
    - `PSSR: the game's own check is in place - PSSR stays on`; if it says the copy took PSSR out, stop: PSSR can't run on that copy.
    - GPU memory −1 GiB switched on automatically.
    - The XML lines applied.
  - Expect in the worker log: `mvview: … (PSSR, …)`, `mvview: PSSR apply hooked`, `live: mvfg generator the VR one (mvfg_classic.comp) (render 1344x756)`.
  - Generated frames will be grainy (motion reuse); judge cost only. Compare against E0 and against a `/data/ps5-fg-vr-res` = 720 run in the same spot.
- **E1b:** the same without `ps5-preset`, to confirm it is required (expect the Pro tier to be much slower).
- **E2 quality (after the port below):** toggle `/data/ps5-fg-noearlysnap` live; grain should come back when it is off. Watch the `missed` count. Have the owner judge wires, twigs and near-object edges against 1296p.
- **Pass:** catch-ups/s and GPU wait at least as good as 1080p, and the owner calls it sharper than 1296p.
- **Abort:** black screen (memory), an eye-scale step-down, or launch panics (PR #164's known issue).

### Console results (2026-12-04, PS5 Pro 13.60, c81, the club, same spot, `~/gta6-catalog/bench.py`)
E1 = `/data/ps5-fg-keep-pssr` + upstream's two entries as a player XML (`/data/ps5-fg-patches/pssr35-test.xml`, ids
`462c2272` PSSR scale 35 %, `65379d28` PS5 preset), no code change. Loader: "PSSR: the game's own check is in place -
PSSR stays on", GPU memory -1 GiB on by itself, TileHeap 5212 -> 4700 MiB, both entries applied; worker:
`mvview: PSSR apply hooked`, `live: mvfg generator the VR one (mvfg_classic.comp) (render 1344x756)`. No crash, no
black screen.

| | E0: 1296p, PSSR off | E1: PSSR 35 % + PS5 preset |
|---|---|---|
| headset flips/s (min) | 90.95 (88) | 91.02 (90) |
| Hmd2 catch-ups/s | 0.01 | 0.00 |
| GPU wait mean / p95 | 8.09 / 11.9 ms | 6.11 / 8.0 ms |
| our block mean / max | 6.17 / 8.54 ms | 4.82 / 6.30 ms |
| game frame still on the GPU at our block | 43.5 % | 22 % |
| warp mean | 2.71 ms | 2.90 ms |
| eye images | 1.35 (stepped down: 252 MiB free) | 1.40 (1076 MiB free) |

- The owner: "image looks much sharper", "performance running around the city seems much better overall, way less
  stutter in normal gameplay"; but "edges look pretty jaggy".
- Memory is better, not worse: the keep-PSSR TileHeap shrink leaves 1076 MiB before the eye buffer (E0: 252).
- No grain reported from motion/depth read after PSSR (no early snapshot): the port is not needed for that so far.
- **HUD in view with PSSR:** the built-in UI-layer descriptor (`0xfbdfda0000`) is the PSSR-off setup's; a stale
  `/data/ps5-fg-uidesc.txt` holding it made the HUD copies draw other memory ("a ton of colored pixels where the UI
  blocks go", after the radio wheel). `/data/ps5-fg-dcbdump` + `dcb_probe_decode.py` on this setup: the layer is
  `0xfbe75a0000` (pass 732, blended onto the display in pass 733), words
  `fbe75a00 c3800000 021bc3bf 91b00fac 00000000 00700000 006b0000 00fbe958` (only the address and the last word
  differ from the PSSR-off one).
- Jaggy edges, likely cause [INFERENCE]: the stereo pass takes each 4K pixel's disparity from the nearest depth texel
  (`vrstereo.comp` `texel_at`); at 1344x756 a texel covers 2.86 x 2.86 4K pixels (1296p: 1.67), so outlines step on
  that grid. Or PSSR's own output from 756p. A/B: `/data/ps5-fg-vr-ipd` = 0 (flat) live at a jaggy edge.

### Follow-up (2026-12-04, c82/c83)
- **Jaggies are the stereo pass's.** `/data/ps5-fg-vr-ipd` = 0 (flat) at a jaggy edge: "jaggies gone". c82
  `vrstereo.comp` `disparity()` now picks, at a depth edge, the texel whose colour is nearest the pixel's (bilinear
  where the 4 texels agree within 0.5). At 1296p the owner calls it "slightly better, not significant"; at 756p the
  texels are coarser, so it should matter more there [INFERENCE] (untested: see memory).
- **Its cost** (1296p, the club, standing still, rounds ON/OFF/ON/OFF of 25 s each, no headset message up while
  measuring): warp 3.58 ms a block on (3.55, 3.61) vs 3.01 off (2.99, 3.02); our block 7.14 vs 6.60 ms; flips 91.1
  vs 91.0, no catch-ups either way. Every `disparity()` call reads 4 depth texels instead of 1, and the warp calls it
  up to ~12 times an eye pixel. So `/data/ps5-fg-vr-edge-guide` (`1` on, `0` off) defaults to on only where a depth
  texel spans more than 2 4K pixels (PSSR 35 %: 2.86, 720p: 3; 1296p: 1.67, 1080p: 2.0 stay off).
- **Map fade.** The map fades in under the old 0.6 alpha cut, so the HUD copies showed for about 1 s; c82 cuts at
  0.05. Confirmed: no flash.
- **Built in (c83).** VR resolution `35` applies `pssr-35` + `ps5-preset`, keeps PSSR and picks the PSSR-35 UI layer
  (`0xfbe75a0000`).
- **Memory regression.** After E1, no PSSR launch has started VR: 118 MiB free before the eye buffer (58 without the
  PS5 preset: the Pro tier), with c83's built-in route, with E1's exact switches on c83, and after a full console
  restart. Our allocations are unchanged (`/data/ps5-devmem.txt`). One PSSR launch also crashed while our module
  loaded (`last step marker: '7'`).
- **Where it goes** (ps5debug-NG memory maps, in the world; `~/opt/g6/pssr35/maps-*.json`). The game's own blocks,
  PSSR 35 % vs 1296p: `0x1000000000` 1207 vs 1198, `0x104…` 3116 vs 2691, `0x10f…/0x110…` 998 vs 475,
  `0x111…/0x114…` 1043 vs 1043 MiB: +957 MiB, there from the game's first seconds (before our module), so sized at
  startup, as pro mode's (+1.1 GiB, `checks.inc`). Plus `SceMfsr2` (PSSR) 134 MiB. The TileHeap's budget sites
  compare a use counter at `0xe55d3a0` (with flag byte `0xe55d398`; sites `movabs 0x185c00000` at VA `0xc7a3df`,
  `0x148f3b5`, `0x8480de2`, `0x84811d5`, `0x85443a2`, `0x8b032ea`, ...; the XML's addresses are these + 0x400000):
  3200 MiB used at 1296p, 3178 at PSSR 35 % (`~/opt/g6/pssr35/budget-*.json`). The game's settings block
  (`0xc00..0xe00`) is the same as the night before. So c85 shrinks the TileHeap a further 640 MiB with PSSR kept
  (`PSSR_SHRINK_DEFAULT_MIB`, `/data/ps5-fg-pssr-shrink`), as pro mode does.
- **c85 on the console.** TileHeap 5212 -> 4060 MiB, 732 MiB free before the eye buffer, eye scale 1.35 (523 MiB),
  Hmd2 reprojection up, the PSSR-35 HUD layer mapped; the owner: picture and HUD right. TileHeap use 2447 MiB, 3336
  at most in the first minutes. One save load crashed the game: its own abort (`int 0x41` at VA `0xc94e9c`, a pool
  free whose pointer is outside the pool, called from a loop freeing 0x170-byte entries), while ps5debug-NG read the
  TileHeap counter every 2 s. The same setup without reads: three save loads, no crash. [INFERENCE: the reads, not
  the smaller heap; one crash, not proven.]

### Follow-up (2026-12-04, c86/c87): edge matching, PSSR scales, live switching
- **Edge matching at PSSR 35 %** (the beach club at dusk, ON/OFF/ON/OFF rounds of 25 s, no headset message up while
  measuring): warp 3.75 vs 3.06 ms, GPU wait 6.06 vs 5.49; the owner: edges not better, still jaggy. So it is off by
  default everywhere (`/data/ps5-fg-vr-edge-guide` = 1 turns it on); the jaggies come from elsewhere in the stereo
  pass (phase 0's per-texel landing marks are the next suspect [INFERENCE]).
- **PSSR 40 / 45 / 50 %** (c86): the same site with another float (`0x3ecccccd`, `0x3ee66666`, `0x3f000000`).
  50 % at the same spot: GPU wait 7.11 ms, block 5.69, warp 2.96, flips 90.97, no catch-ups; 1690 MiB free before the
  eye buffer (35 %: 732; why more at 50 % is open), eye scale 1.40. The owner: "looks better at 50 %".
- **Live switching** (c87): the site jumps to a 49-byte stub at VA `0x8f6bd00` that loads the scale from `.bss`
  `0xe7c5fb4` (0: its constant, the launch's) and copies `0xe7c5fb0` into it only while the game's reset runs
  (`0xe3bdd41`), as upstream's `upscale_live.inc` applies its mode; `vr.inc` `vr_pssr_live_poll` writes the wanted
  scale and sets `0xe3bdd40` (the game's setter `0x852f9a0` does the same; renderer up `0xe38418c`, upscaler kind
  `0xb3d2158` = 5). Console: 50 -> 35 -> 50 %, each on the first reset request, no crash, the owner: both switches
  fine.

### Merge cost
- **E1:** none.
- **E2 (early snapshot only, hand-ported):**
  - `mvfg.inc`: the ~150-line `es_*` block, plus our `mvfg_record` pass-0 call (`fg_run(…classic, 0…)`, `mvfg.inc:1162`) taking the tag-only path.
  - `mvfg_classic.comp:72-87`: add the `pc.stale` bit 2 tag-only branch, ~10 lines, then regenerate `mvfg_classic_spv.h`.
  - `loop_label_inline.inc`: 3 hunks. `es_install` after `g_chain_marker` (ours :1452), `es_build(seq+2)` after the chain build in `worker_frame` (ours ~:1697), `g_es_next_frame = n+1` after the `g_flip_seq` store in `flip_hook` (ours :1931). `g_label+192` is free (VR uses `+0x1000`, `vr.inc:3511`).
  - `user_patches.inc`: add the GOT slots `0xa3eb360/368` to `UP_KEEP`.
- **Built-in patches:** `make_xml.py` (2 lists + 2 rows + ids; our table has diverged, so hand-merge) and regenerate `game_patches.h`/`PPSA38500.xml` from the eboot (AGENTS.md: generated, never hand-edited). In `patches.inc`, a VR-only switch; do **not** take upstream's default-on `gp_keep_pssr`.
- Not needed: upstream `mvfg.comp`/`mvfg_spv.h` (we run `mvfg_classic` in VR), `lsfg_test.cpp`.

## 2. Live render size (#157: ljk1291; fixes `10a0f20`, `cf0c1ad`, `01983f2`/#183, `e05b9d7`, `acffb49`)
- **What it does.** `upscale_live.inc` hooks "slot 10 of the game's fallback upscaler (its scale function, 0x62eadc0)" and sets the game's reset-pending byte `0xe3bdd40`. The game then "re-sizes its frame, re-initialises its upscaler … and re-creates its targets at a safe point of its own".
  - Modes: render 1/2 (1080) or 1/3 (720), output 1440 or 4K. "Never a render above the launch render." Hook order: "the original runs first, then the APPLIED mode … lowers the render scale".
  - This is what VR-DESIGN.md:497-499 said was missing: "its bytes written live changed only the upscale, not the cost … A real switch would have to resize GTA's render targets."
- **Numbers.** "35 game resets in all … each 0.6-1.3 s, none failed" (base PS5 13.60 only; "untested on a PS5 Pro"). "4K output costs GPU time (about 30 fps real on a base PS5)."
- **Problems.**
  - hadobedo: "after some switches, the distance goes hazy/blurry and stays that way until a restart"; "~18 resets in one session froze the game once".
  - The UI layer moves on a reset (#183).
  - The L3+R3 effect (below) breaks at a lower live render.
- **VR fit [INFERENCE].** It's a manual (or slow, with hysteresis) step down from 1296p to 1080p/720p for heavy scenes, and a way to A/B sizes without relaunching.
  - Our `res-1296` patch rewrites the body of the same function (`0x066eadc0`, `make_xml.py:93-98`). Since the hook calls the original first, they should compose, and boot scale 0.6 leaves 1080/720 available.
  - Our generator side already follows the live size, so take only `upscale_live.inc` + `mvview.inc` + the menu rows.
  - A 0.6-1.3 s reset hitch in the headset (Hmd2 re-shows the last pair) rules out frequent automatic switching.
- **Test.** `/data/ps5-fg-upscaler-taa`, then `/data/ps5-fg-render-1080` or `-720` live in the club.
  - Worker log: `upscale: game reset requested #N …`, `mvfg: render size WxH`.
  - VR log: `live: mvfg generator … (render WxH)`, catch-ups before and after.
  - Watch for haze, and the hitch in the headset.
- **Merge cost:** high. `upscale_live.inc` is new (+1173 lines, including the L3+R3 work); `mvview.inc` (+182/−22 since v0.8 in all); `menu.inc`/`menu_draw.h` (Upscaling page) conflict with our VR pages.

## 3. 1260p rung
- Source: `719c69a` (arctco): "Change BALANCED profile from 2304x1296 (36/60) to 2240x1260 (35/60, 0x3f155785): 1296p hit permanent motion_tex transient-heap aliasing (1,889/1,889 mv_corrupt on Base PS5); 1260p verified 0/1,529 mv_corrupt."
- 2240x1260 is also the Pro's stock PSSR internal size (`make_xml.py` comment in `179e14f`).
- Our Pro VR at 1296p shows no such report, but our classic generator has no corruption counter **[INFERENCE: check]**.
- Saving: −5.5 % render pixels **[INFERENCE: ~0.1-0.3 ms]**.
- Merge: one `render(0.5833)` row in `make_xml.py`, `gp_vr_res` accepting 1260, a menu VR row.
- Test: A/B 1296 against 1260 with `/data/ps5-fg-vr-res`; same log lines as §1 E0.

## 4. Other changes since v0.8 (no VR GPU saving)
- **Cost switches** (`8d1bc02`, `b896a45`, `18e71e2`, `385f86f`, bsk):
  - Live leave-outs for upstream MOTION's pass 8 (hole motion check), the pass 5 border fill, and the resolve's extras (`-test-nop8`, `-nofill`, `-floor`, `-stage2`/`-stage3`, `-novis`). Still on main (`mvfg.inc` ~1419-1424).
  - The only number is the comment "r18 left 0.1 ms of a 25 ms frame spare where the creator's main left 5.8"; no per-switch results were committed.
  - They don't apply to `mvfg_classic`. Our `blk_stage` GPU stamps already measure more finely.
- **Sharper resolve** (`90ce8ec`, `d28eacf`, `421df46`): one sample from the nearer real frame with a smoothstep-pulled read (`/data/ps5-fg-blend2` restores the blend). No cost numbers. Upstream's resolve only; our VR resolves cost 0.39 ms in all.
- **Shader-compiler arena** (`f4c1f5f`, `cbcc693`; `e5eb03b` reverted by `75828cd`; `8eaf60d` log):
  - "34086 requests [to the game's heap] … Now … 0 requests on the Pro."
  - LSFG's 76 compiles moved into the arena after "a base PS5 11.60 tester … out-of-memory error on every first launch".
  - Our `heap.cpp:410-481` is v0.8's, so `f4c1f5f` should merge cleanly. `cbcc693` matters for flat only (LSFG isn't loaded in VR).
- **Anti-Lag** (#178, `antilag.inc`): a pre-input pacer, "pad(i) → gpu(i+1) latency: 95.2 → 83.7 ms p50", "Frame interval 34.8 → 35.4 ms p50", "4 GPU bubbles across 1,217 sleeps" (base PS5, FSR3, 30→60). It sleeps ~14.1 ms p50 before the input read. In VR the club is CPU-bound and `VR_GAME_PHASE_US` paces the game, so this would likely cost frames **[INFERENCE]**. No GPU saving.
- **UI masks** (#138, #163, #183): an extra full-4K mask pass per block (reads the 3840x2160 RGBA8 UI layer). No cost figure in the sources; it's a cost, not a saving. The UI layer may later serve a head-locked HUD layer (VR-DESIGN.md research notes).
- **FSR3** (#153, #182): "FSR3 costs the same as on main, relative to MOTION (the chain's GPU time ~0.77 of MOTION's on both)" (Pro 13.00, PSSR off, owner's comment on #182). Not usable for VR stereo (no per-time depth).
  - Older #128 ideas (already in our tree, not new since v0.8): 720p scatter ("4x fewer atomics") and an LDS pyramid ("16 dispatches -> 4"). `docs/fsr3.md` on main notes that ps5vk "emits CS_PARTIAL_FLUSH + L1 cache invalidation … after every vkCmdDispatch".
  - Possible trims for our scatter (2.97 ms) and pyramids (0.69 ms) **[INFERENCE]**.
- **GAME TAA L3+R3** (`e05b9d7`, `acffb49`): "The full-screen effect L3+R3 starts" draws its own scene into a render-size pair, and its tonemap, blur and composite sample an output-size pair.
  - At a live lower render: tile garbage, fixed by re-pointing descriptors; then "720 garbage 9.6 % -> none" by mapping own memory `MAP_FIXED` (`/data/ps5-fg-nofxown`).
  - Only needed with #157.
  - Our 1296p launch has render ≠ output from boot; check L3+R3 once in a 1296p launch **[INFERENCE]**.
  - Side finding (b): its `+0xe7c5590` "global" is the module's own `mv_pub.in[13]`.
- **#124, #166-168, presets, cleanup:** pool decided at run time, refresh checks (these overlap our own fixes, AGENTS.md), live frame step. No GPU effect.

### Outside upstream: ViceTuner's "Dynamic Resolution Scaling" (HSgod, v2.0.0, 2026-12-04; checked the same day)
- **What it is** (`src/gtavi-unlockfps.c:552-588`, `src/vt/vt_bridge.c:142-153, 303-323`, GPL-3.0): `TAA2U::Update`
  (`0x62eadc0`, our `res-*` site; its context bytes match our eboot 01.002.001) made to load its scale from a float at
  `0xa3eda20`, which the daemon lowers or raises in 2 % steps against a target frame rate (floor 45 %, at most 15
  points under the launch scale, "within the boot VRAM ceiling"). Render targets are never re-made.
- **Why it is not a frame-time candidate [INFERENCE, strong]:** writing that function's scale live "changed only the
  upscale, not the cost" (our own test, VR-DESIGN.md:497). Upstream's `upscale_live.inc` explains why: slot 10 runs on
  ~22 size queries a second with its outputs kept in locals, while the render size (`0xd6fabb0`) and the targets are
  set only at boot or in the game's device reset. That is why #157 goes through the reset. ViceTuner shows no
  measurement for DRS (it came in the one v2.0.0 squash commit; no PRs or issues).
- **Frame generation:** nothing to follow (the motion and depth stay at the launch size). If a live scale ever did
  shrink the rendering, the generator and the stereo pass would need the used fraction of the images as a UV scale.
- ViceTuner does not run alongside this mod: the same `TAA2U::Update` site, code caves where VI-Patch's are, and
  its own frame generation in the game.

## 5. Merge matrix (our files that conflict)

| Candidate | mvfg.inc | mvfg.comp | loop_label_inline.inc | lsfg_test.cpp | menu.inc | patches.inc | make_xml.py | other |
|---|---|---|---|---|---|---|---|---|
| PSSR cost test (E1) | – | – | – | – | – | – | – | XML file on console |
| PSSR + early snapshot (E2) | hand-port `es_*`, pass-0 call | – (`mvfg_classic.comp` instead) | 3 small hunks | – | optional VR row | VR-only switch | 2 lists + rows, regenerate | `user_patches.inc` `UP_KEEP` |
| #157 live size | skip (ours has classic) | skip | – | – | Upscaling page vs VR pages | – | – | new `upscale_live.inc`, `mvview.inc` |
| 1260p rung | – | – | – | – | VR row | `gp_vr_res` | 1 row | – |
| `f4c1f5f` arena | – | – | – | – | – | – | – | `heap.cpp` +18 |
| Full v0.9 merge | +1200/−122 vs VR | +1613/−170 vs VR head/stab | +414/−69 | +157/−58 | +333/−53 | +157/−6 (PSSR default) | +48/−1 | wait for the v0.9 release (AGENTS.md) |

Checks once code lands (main agent): `run_user_patches_test.sh` (patch counts), `check_spv_headers.sh` (`mvfg_classic_spv.h`), then the module and payload builds per AGENTS.md.

## Sources
- PRs: [#164](https://github.com/Swordpdf/ps5-mvfg/pull/164), [#157](https://github.com/Swordpdf/ps5-mvfg/pull/157), [#178](https://github.com/Swordpdf/ps5-mvfg/pull/178), [#182](https://github.com/Swordpdf/ps5-mvfg/pull/182), [#138](https://github.com/Swordpdf/ps5-mvfg/pull/138), [#124](https://github.com/Swordpdf/ps5-mvfg/pull/124).
- Commit patches: `e037bcb`, `f18e795`, `179e14f`, `8d1bc02`, `385f86f`, `f4c1f5f`, `325adf5` (github.com/Swordpdf/ps5-mvfg/commit/<sha>.patch); messages from the commits API.
- `compare/v0.8...main` file stats.
- Main @ `acffb49`: `native/m3b3/mvfg.inc`, `native/m3b3/upscale_live.inc`, `native/one/patches.inc`, `README.md`, `docs/fsr3.md`.
- Ours: `AGENTS.md`, `VR-DESIGN.md`, `native/m3b3/{mvfg.inc,vr.inc,mvview.inc,mvfg_classic.comp,loop_label_inline.inc,heap.cpp}`, `native/one/{patches.inc,user_patches.inc}`, `patches/make_xml.py`, `README.md`.
- PSSR cost: [heise](https://www.heise.de/en/news/Playstation-5-AI-upscaling-QSSR-comes-to-the-standard-console-11473697.html).
