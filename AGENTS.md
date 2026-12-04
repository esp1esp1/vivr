# AGENTS.md - working on ps5-vi-vr with a coding agent

For AI coding agents (and people) helping someone install, operate, debug or change this mod. Read this first, then
[README.md](README.md) (install, settings, logs), [BUILD.md](BUILD.md) (toolchains) and [VR-DESIGN.md](VR-DESIGN.md)
(why things are the way they are, with the console measurements behind them).

## What this is

A payload for a **jailbroken PS5 on firmware 13.60** (tested on a PS5 Pro) that adds frame generation (from
[Swordpdf/ps5-mvfg](https://github.com/Swordpdf/ps5-mvfg)) and **PS VR2 output** to the game PPSA38500 **v01.002.001**.
Every game address and every system-library offset in the code is for that game version and that firmware. Other
versions need new addresses: never "try" this on another version.

Runtime pieces, in the order they run:

1. `ps5-vi-vr-auto.elf` (`native/auto/`): resident auto-launcher, sent once per boot. It arms the loader for every game
   launch and logs to `/data/ps5-fg-auto.txt`.
2. The loader (`native/one/ps5fg.c` + `*.inc`): catches the launch, decides **VR or flat** (`launch:` line), applies
   the built-in game patches (`native/one/patches.inc`, generated table `game_patches.h`), injects the module, patches
   the PS VR2 output gate in `SceSysAvControl` when VR starts, writes whether a PS VR2 is on USB to
   `/data/ps5-fg-vr-hmd`, and backs up the PS VR2 room setup. Log `/data/ps5-fg-loader.txt` (the previous session's
   is `-prev`).
3. The module inside the game (`native/m3b3/`): frame generation (`mvfg.inc`, `loop_label_inline.inc`), the VR thread
   (`vr.inc`: Hmd2 init, stereo eye images, head tracking, timing), the in-game menu (`menu.inc`, `menu_draw.h`).
   Logs `/data/ps5-worker.txt` and `/data/ps5-vr.txt` (VR; appended across launches, can be 100+ MB: read its tail).
4. `vr-enable.elf` (`native/vr-enable/`): one-time tool that marks the game as a PS VR2 app in the system's app
   database. Without it Hmd2 refuses the game with `0x8a72001f`.

Settings are files in `/data` (`ps5-fg-*`, table in README "Settings"); the menu writes the same files.

## Safety rules (the console is someone's real machine)

- **Ask the owner before any write outside `/data`.** In particular never write `/system_data/priv/**` by hand: the
  app database (`mms/appinfo.db`) is changed only through `vr-enable.elf`, which backs it up first; the PS VR2 room
  setup (`vrtracker2/`) is only copied (to `/data/ps5-fg-vr-room/`), never written back without the owner's OK.
- **Game memory:** read-only inspection is fine when the owner agrees. Don't write to the running game's memory and
  don't call functions in it with a debugger (`PROC_CALL`): addresses of system libraries differ per process and a
  stale one crashes the game. Game changes belong in `patches/make_xml.py` (applied at launch by the loader).
- **Don't kill the game or the payloads while the game runs**, and after the game closes wait ~20 s before killing or
  replacing payloads: the console tears down the headset and TV output for a while after the process is gone, and a
  payload killed a second after exit crashed the console. A newly sent `ps5-vi-vr-auto.elf` replaces the old one by
  itself when the game is closed.
- **The output gate stays patched until reboot.** Writing `SceSysAvControl`'s bytes back while the game closed was the
  likely cause of crashes 10-25 s after exit. Don't reintroduce a write-back.
- **No Hmd2 call without a headset.** In a game marked as a PS VR2 app, calling the headset library with no PS VR2
  connected brings up the system's "you need PlayStation VR2" screen. The VR thread waits for the loader's
  `/data/ps5-fg-vr-hmd` = `1`; keep that gate in front of any new Hmd2 use.
- **Never commit or ship `Lossless.dll`** (paid, third-party). Builds without it use `TESTER=1`.
- Don't run unknown third-party binaries on the console for the owner; read their source instead.

## Build

Follow [BUILD.md](BUILD.md) ("Building on macOS (Apple silicon)" has a tested environment). The full chain, from the
repo root, with the BUILD.md environment exported:

```bash
(bash native/m3b3/setup.sh && bash native/m3b3/build-lsfg.sh) > build-module.log 2>&1 &&
(bash native/m3b3/build-m3b3c.sh && VARIANT=120 bash native/one/build.sh &&
 TESTER=1 VARIANT=120 bash native/one/build.sh &&
 PAYLOAD=native/one/ps5-fg-tester.elf OUT=ps5-vi-vr-auto.elf bash native/auto/build.sh) > build-payload.log 2>&1
```

- Output: `native/auto/ps5-vi-vr-auto.elf`. The build scripts stage intermediates in `/tmp` (recreated each build);
  keep the toolchains, the PS5_Vulkan checkout (`NAT`) and the Vulkan headers somewhere persistent - macOS empties
  `/tmp` and a vanished `NAT` fails the module link with "cannot find linker script .../ps5-pie.ld".
- The module build prints hundreds of warnings from third-party code; compare the count with the previous build rather
  than expecting zero.
- Builds are not byte-reproducible: two builds of one commit have different checksums.
- **Game patches** are generated, never hand-edited: change `patches/make_xml.py`, then
  `python3 patches/make_xml.py <decrypted eboot of 01.002.001> patches/PPSA38500.xml native/one/game_patches.h` and
  `bash native/one/tests/run_user_patches_test.sh`. Commit the regenerated `patches/PPSA38500.xml` and
  `native/one/game_patches.h` with the script change. The same goes for `native/m3b3/vrstereo_spv.h` (from
  `vrstereo.comp`).
- Host tests: `native/one/tests/run_*.sh`.

## Install and operate

README "Install" is the procedure: `vr-enable.elf` once → `/data/ps5-fg-vr` containing `auto` → send
`ps5-vi-vr-auto.elf` each boot (or autoload it) → start the game with the headset connected. Payloads go to the
console's ELF loader, typically `nc -w 3 <PS5_IP> 9021 < file.elf`, or through a payload manager.

- **VR launch vs flat launch:** VR needs `/data/ps5-fg-vr` AND a PS VR2 on USB when the game starts. Without the headset
  the game launches flat: TV frame generation and the normal menu, no VR patches. Plugging the headset in mid-game
  starts VR, but the VR patches only go in at launch.
- **In-game menu:** hold the touchpad 0.6 s (or L1 + R1 + touchpad). In VR it shows in the headset.
- **Talking to the player in the headset** (useful for guided tests): write text to `/data/ps5-fg-vr-say` (`|` = new
  line) and it shows in the headset for 8 s; the player answers L1 + R1 + ✕ (yes) / L1 + R1 + ◯ (no), logged with a
  unix time in `/data/ps5-fg-vr-answers.txt`.

## Reaching the console from the computer

You need file access to `/data` (FTP from the owner's jailbreak setup, or a file-manager app's API such as PS5Upload's
local API: list a folder, read a byte range of a file, write, delete, list and kill processes, drain the kernel log).
Use whatever the owner has; ask, don't install new console software on your own. Useful habits:

- Read big logs by their tail (`/data/ps5-vr.txt`); read `ps5-fg-loader-prev.txt` for a game that just closed (the
  loader log is rotated when the next launch is armed).
- Keep a kernel-log capture running while testing exits (poll it every second into a file: each read only returns new
  lines). Look near the exit time for `panic`, `SYSTEM_XO_VIOLATION`, `SceSysAvControl`.
- Optional live memory reads: [ps5debug-NG](https://github.com/Pharaoh2k/ps5debug-NG) on port 744
  (`PROC_LIST`, `PROC_MAPS`, `PROC_READ`; protocol in its `PROTOCOL.md`). Read-only, and only with the owner's OK.
  Addresses: runtime = the eboot ELF's virtual address + `0x400000` (no ASLR on this eboot; the XML uses runtime
  addresses too); the eboot's text VA 0 is at file offset `0x4000`.

## Debugging guide (symptom → where to look)

| Symptom | Look at | Meaning / fix |
|---|---|---|
| Nothing happens at launch | `/data/ps5-fg-auto.txt` | Each cycle logs armed / game started / loaded / closed. No "armed": the launcher isn't running (send it again) |
| Frame generation doesn't load | loader log, `module loader returned N` and the line before it | 0 = fine; 4 = module start-up failed (see `module_start`); 5 = the game can't write `/data`; 6 = timeout |
| Launch went flat though VR was wanted | loader `launch:` and `headset:` lines | `no PS VR2 is connected`: the headset was off or unplugged when the game started (it scans `/dev/ugen*` for Sony 054c:0cde) |
| "You need PlayStation VR2" screen | VR log near the start | Something called Hmd2 with no headset; the VR thread must stay behind `vr_hmd_present()` |
| VR doesn't start | `/data/ps5-vr.txt`: `init 0x… open 0x…` | `sceHmd2Initialize 0x8a72001f` = the PS VR2 app bit is missing (send `vr-enable.elf` again: a database refresh can undo it); `open` < 0 = no headset; `EnableVrMode` failure = the output gate (loader line `PSVR2 gate (SceSysAvControl) patched`) |
| Judder / doubled images in VR | VR log `timing:` (flips should be ~90 per second at 90 Hz), `hmd2 catch-ups`, `block:` GPU times | GPU over budget: lower the VR render resolution (VR patches page; 1296p default on a Pro) or draw distance |
| A patch seems not applied | loader `game patches:` lines, `code area:` lines | The PS Patch System can own the same site (its entry wins or ours is skipped; the line says which) |
| Console crash after closing the game | kernel log capture around the exit; `/data/ps5-fg-loader-prev.txt` | Report the timing (seconds after exit) and the last lines; check nothing writes system processes at exit |
| Menu shows VR pages on the TV | `/data/ps5-fg-vr-hmd` | Should be `0` without a headset; an old loader doesn't write it |

Log lines are written as sentences on purpose: grep them for the quoted text above.

## Changing code

- Firmware/game facts in comments carry where they came from (e.g. "console 2026-12-04, read live"). Keep that habit
  when you add a measured constant; VR-DESIGN.md is the long form.
- `native/one/*.inc` are included into `ps5fg.c` (the loader); `native/m3b3/*.inc` into the module. Build flags:
  `G6_MVFG=1` (VR built in), `TESTER=1` (no `Lossless.dll`), `VARIANT=120`.
- Test changes on the console with the owner: deploy with the game closed, then ask for one specific action per step
  and read the matching log line, rather than asking whether "it works".
- Upstream is Swordpdf/ps5-mvfg; keep VR-only changes out of upstream-facing branches unless the owner wants them sent.
