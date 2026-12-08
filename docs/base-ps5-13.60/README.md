# Base PS5 on firmware 13.60 — frame generation results

Tested on a base PS5 (Fat, not a Pro) running firmware **13.60** (`0x13600007`) with game build `PPSA38500` `01.002.001`
(EUR). The console's backport leaves the PSSR availability check alone (`86817823e4ec3798`), and the console runs
OnionHEN without PS Patch System XMLs loaded.

With both patches (`PSSR off` + `GPU memory -1 GiB`) applied at launch via `pssroff.elf` and `baseps5.elf` (v0.2
module with the `13.60` firmware row from `main`), the game launches and runs frame generation at 60 Hz (`30 → 60`).

## Results

All rates are the module's own telemetry (`/data/ps5-lsfg-run.txt`); display output was not measured separately.

| Build | Output | Length | Game fps | Generated fps | Generated frames | Notes |
| --- | --- | ---: | ---: | ---: | ---: | --- |
| `baseps5.elf` (v0.2 module + `13.60` loader) | 60 Hz (LSFG) | 428.5 s | 30.0 | 30.0 | 12,835 | 12,840 flips, 0 build_fails, 0 marker/guard/label timeouts, 0 fallbacks |

## Key observations on Base PS5 (13.60)

1. **Without `GPU memory -1 GiB`:**
   - With `NBUF=4`: `game alloc #0: 6236 MiB (0x185c00000) -> rc 0x80020023; then largest free run 6126 MiB` (short by 110 MiB).
   - With `NBUF=2`: `game alloc #0: 6236 MiB (0x185c00000) -> rc 0x80020023; then largest free run 6190 MiB` (32 MiB per buffer, still short by 46 MiB).
2. **With `GPU memory -1 GiB` (all 10 sites patched to `0x145c00000` / `5212 MiB`):**
   - `game alloc #0: 5212 MiB (0x145c00000) type 1 in [0, 0x309600000) -> rc 0 phys 0x18a800000; then largest free run 914 MiB at 0x2d0400000 (rc 0)`.
3. **Without PS Patch System (OnionHEN):**
   - Adding the 10 `GPU memory -1 GiB` writes to `native/patch/pssroff.c` (alongside `eboot+0x8f67550 -> 31 c0 c3`) allows Base PS5 consoles without XML patch support to apply both patches at launch cleanly (`10/10` sites verified).
4. **Firmware row (`13.60`):**
   - `v0.2` prebuilt `baseps5.elf` did not yet include the `13.60` row in `fw_profiles.h`; rebuilding the loader from `main` (which includes PR #21's `13.60` row) with `MODULE_FROM=baseps5.elf` works out of the box.

## VR on the late recipe: base PS5s, and Pros off 13.60's native recipe (issues #3, #5, #6, 2026-12-07/08)

Releases up to v0.2.2 were one build with the flip hook's 1.25 GiB device-memory pool. On a base PS5 that pool took
most of what the game's 5212 MiB block leaves (`SetFlip-hook ... sf_pool_rc 0 ... pool_base 0x20a000000`), and every
VR launch died during the module's start-up (`module: game gone`, `last step marker: '7'`; SIGILL at rip 0 on screen):
13.00 (#5), 13.42 (#5), 13.60 (#3). A tester's base PS5 on 10.40 built with `SF_POOL_BYTES=0` loaded fine (#6).
v0.2.3 left the pool out on a base PS5 only; a PS5 Pro on 13.40 (#3, the generic recipe, PSSR 45 % kept) then died
the same way: 1020 MiB free after the game's 5212 MiB block, a ~910 MiB late pool, the game gone after step 7. The
late pool keeps 80 MiB for the game and nothing for VR; only 13.60's native recipe (a Pro with the game's own eboot)
places its pool early and shrinks the TileHeap, so only it had VR's memory.

Since v0.2.4, on every recipe but the native one:

- **No late pool on a base PS5 or at a VR launch** (`patches.inc` `one_no_pool`, `m3b3c.c`): the module loader logs
  `module:   no device-memory pool for the flip hook (a base PS5)` or `(a VR launch: ...)`; the driver maps its own
  memory. A base PS5 never picks 13.60's native (Pro) recipe. Flat launches on a Pro keep the pool.
- **The TileHeap as the native recipe has it at a VR launch** (the game check, `checks.inc`): 4700 MiB, 4060 with
  PSSR kept. With 5212 MiB, #6 measured 32 MiB free when the VR thread makes the eye images - stereo failed at every
  scale and the reprojection buffer with `0x80020023`; at 4700 MiB 544 MiB: eye images at scale 1.10 (2112x2376),
  90 Hz, 8283 frames, no pose failures. Loader line: `game check: VR launch: TileHeap 5212 -> 4700 MiB` (or `-> 4060
  MiB (PSSR kept; ...)`).
