# ps5-vi-vr

PS VR2 output for [ps5-mvfg](https://github.com/Swordpdf/ps5-mvfg): the game (PPSA38500, version 01.002.001) in
the headset, in stereo 3D, at 90 Hz, on a jailbroken PS5 Pro.

This repository is ps5-mvfg v0.8 plus a series of VR commits. Frame generation, the in-game menu, the patches and
everything else on a TV work as upstream describes ([upstream README](https://github.com/Swordpdf/ps5-mvfg#readme)).
The VR part is experimental and has been tested on one console. Expect rough edges. While the headset is on, the VR
generator runs in place of upstream's FSR3 and LSFG generators (the eye images need its depth).

## Disclaimer

- **Unofficial.** ps5-vi-vr is an unofficial fan project. It is not affiliated with, endorsed by or sponsored by
  Rockstar Games, Take-Two Interactive, Sony Interactive Entertainment, or any of their subsidiaries or associated
  entities. Grand Theft Auto, Grand Theft Auto VI, PlayStation, PS5 and PS VR2 are trademarks of their owners, and all
  rights to the game and its content belong to them. This repository ships no game files or assets: its patches are
  short byte changes, checked against the original bytes, made in memory to your own copy of the game.
- **At your own risk.** Running it needs a jailbroken console and patches the game while it runs. That can crash the
  game, corrupt saves, cause software or hardware faults, or affect your warranty or account. The software is provided
  "as is", without warranty of any kind (GPL-3.0, sections 15 and 16 of [LICENSE](LICENSE)). The authors and
  contributors are not responsible or liable for any damage, data loss or other consequence to anyone's console, saves
  or account from using it. You run it at your own risk, and you are responsible for following the laws and terms of
  service that apply to you.
- **Other patches.** The repository ships only the patches listed in this README. Patches from other authors that you
  add through the PS Patch System are yours to install and are not part of this mod.
- **In the game.** Until you accept it, the in-game menu opens on a short version of this disclaimer (Cross on "I
  understand - continue" writes `/data/vivr/ps5-fg-disclaimer-ok`; delete that file to see it again).

## How it works

- **Frame rate.** The game is held at 30 fps. The motion-vector frame generator makes the two frames between each pair
  of real ones, which gives 90 frames a second for the headset.
- **Stereo 3D.** Each frame is turned into a left and a right eye image from the game's depth (a depth-based
  reprojection of the one rendered view). The minimap and compass are held flat at screen depth. The game's prompts,
  markers and subtitles sit in front of whatever is beside them, so an object's edges do not cover their text (menu:
  VR picture > UI in front).
- **HUD in view.** The game's HUD sits at the picture's edges, past what the lenses show with the wide first-person
  view. The minimap, bars, money, notifications and phone are drawn again nearer the middle, flat, from the game's own
  UI layer (menu: VR picture > HUD in view, NEAR / MID / EDGE / OFF).
- **Output.** The eye images go to the headset through the system's own PS VR2 library (`libSceHmd2`), the way a VR
  title drives it. The headset's reprojection keeps head turns smooth between frames.
- **Head tracking (optional).** Your head can turn the game's camera.

[VR-DESIGN.md](VR-DESIGN.md) has the design, the console measurements behind each choice, and what was tried and
dropped.

Working on it with an AI coding agent? Point it at [AGENTS.md](AGENTS.md): the repo map, safety rules for the console,
the build, and a symptom-by-symptom debugging guide.

## Requirements

- A PS5 on firmware 13.60. The headset library's offsets are 13.60's. Other firmware will not work. Tested on a PS5
  Pro only. On a base PS5 HUD in view stays off until you find its UI layer with `ps5-fg-dcbdump` (below); a lower
  `ps5-fg-vr-eye-scale` (e.g. `1.2`) and draw distance 75% are good starting points there.
- A jailbreak with kstuff, and an ELF loader (elfldr on port 9021, or a payload manager).
- The game at version 01.002.001, with its own eboot. This needs ps5-mvfg's native 13.60 recipe
  ([Swordpdf/ps5-mvfg#26](https://github.com/Swordpdf/ps5-mvfg/pull/26)), which this repository carries.
- A PS VR2, connected and set up.
- Optional: your own `Lossless.dll` from Lossless Scaling 3.2.2.0 (7,521,280 bytes) in `/data/vivr/ps5-lsfg/`, only for
  the menu's LSFG generator on the TV. VR and the default motion-vector generator need none, and when the game starts
  in VR (headset connected) LSFG is not loaded at all (a faster start). It is never included here, the same as
  upstream's tester builds.

## Install

Since this version everything this mod keeps on the console lives in `/data/vivr/`. The first time the auto launcher
runs it moves an older install's `/data/ps5-fg-*` files and logs into that folder; nothing else in `/data` is touched.
To uninstall, delete `/data/vivr/`.

1. **Mark the game as a PS VR2 app (once).** With the game closed, send `vr-enable.elf` to your ELF loader. It sets
   the "PS VR2 supported" bit in the system's app database (`/system_data/priv/mms/appinfo.db`, attribute3 `0x400`)
   through a SQLite transaction. It backs the database up first, to `/data/vivr/ps5-vi-vr/`.
   - A notification says whether the change worked, and the log is `/data/vivr/ps5-vi-vr/vr-enable.txt`.
   - Without this bit the headset library refuses the game (`sceHmd2Initialize` returns `0x8a72001f`). A system
     database refresh can undo the bit; it was lost once after a kstuff reinstall. If the VR log says *the game is NOT
     a PS VR2 app*, send `vr-enable.elf` again.
2. **Send `ps5-vi-vr-auto.elf`** once per console boot (or put it in your payload manager's autoload). It stays
   resident and arms every game launch. Its log is `/data/vivr/ps5-fg-auto.txt`. Nothing else needs copying: the
   switch files are written by the menu, and every setting has a default.
3. **Switch VR on in the menu.** Start the game, open the menu (hold the touchpad for 0.6 s, or L1 + R1 + touchpad;
   the first time it opens on the disclaimer: Cross accepts it), go to Game patches > VR headset and press Cross for
   ON. Then close the game.
4. **Start the game with the headset on.** Frame generation loads when you reach the game world, and the headset
   switches to the game. For head tracking, open the menu in the headset and set VR 3D & head > Head turns camera ON.

Or by hand, instead of step 3: create the file `/data/vivr/ps5-fg-vr` containing `auto` (the picture at the game's
field of view; an empty file gives a fixed size), and for head tracking an empty file `/data/vivr/ps5-fg-vr-head`
(only its presence counts). The menu writes the same two files.

The VR patches, the VR render resolution included, need no XML: the payload applies them itself at a VR launch (see
[VR patches](#vr-patches)). Your own XML patches go in `/data/vivr/ps5-fg-patches/` and are switched on in the menu's
Game patches > Your XML patches. That page also lists the PS Patch System's own file: entries switched on there show
**ON - PS PATCH** (read-only, live each time the menu opens; change them in the PS Patch System, which writes them),
the rest can be switched on here.

## VR patches

At a **VR launch** (the game started with `/data/vivr/ps5-fg-vr` there and the PS VR2 connected over USB), the payload
applies a set of game patches recommended for the headset. Start the game without the headset and none of them go in:
the game plays as usual. Your own selections are left alone: a patch you switched on yourself stays on at every launch,
and a VR patch with an entry switched on in the PS Patch System at the same place is left to that entry. The payload's
log (`/data/vivr/ps5-fg-loader.txt`) has a `launch:` line saying VR or flat and why, and lists the VR patches it applied.

In the headset, the menu's **VR graphics** page (Preset, Upscaler, Render resolution, Pro settings, draw distance,
Volumetrics, GPU headroom, Reset to defaults) and **VR settings** page (what this launch was, First person, Prone, Bike
eye height, Clear picture, Exposure, Heat haze) set the VR set's groups to AUTO (on at a VR launch; Volumetrics' LOW and
GPU headroom: off on a PS5 Pro, on on a base PS5) or OFF, from the next launch; Volumetrics (NORMAL / LOW) and GPU
headroom also have ON. Without the headset, Game patches > VR settings has the same rows, VR graphics behind its own
row. OFF writes `/data/vivr/ps5-fg-patch-<id>-off` for each patch of the group, ON `/data/vivr/ps5-fg-patch-<id>-on`;
`/data/vivr/ps5-fg-patch-<id>` switches one on at every launch.

| Row | Patches (ids) | Author |
|---|---|---|
| Upscaler + Render resolution | **Upscaler** (PS5 Pro; a change applies at the next launch): TAA (the game's own) or PSSR; the **Render resolution** row below it lists that upscaler's sizes. TAA: AUTO (1116p on a base PS5: at exactly 1080p the game puts its HUD target on the motion vectors' memory while the HUD is up, which shows as blocks in the generated frames; on a PS5 Pro AUTO is PSSR 45 %, and picking TAA there starts at 1296P), 1440P (the game's own), 1368P, 1344P, 1296P, 1116P, 1080P, 720P; at the next launch. PSSR: 35% / 40% / 45% / 52% (PS5 Pro; **45 % is a Pro's default**: no head-turn hitches there, where 52 % had them, `docs/vr-tests.md`. PSSR kept, 3840x2160 times the scale rendered (35 %: 1344x756, 52 %: 1984x1116, 31/60 - not exactly 1080p, as the base PS5's 1116p) and upscaled by PSSR to 4K, with the base PS5's graphics preset, which leaves out the Pro's ray-traced shadows and lighting: with the game's own Pro preset the beach club ran the game's GPU work into ours nearly every frame (the Preset + Pro settings row below puts the Pro's back). In a PSSR launch the row switches **live** (through the game's own renderer reset, a short hitch), never above the scale the game was launched with (the row's help says which apply now): launch at 52 % to try them all. From the first live switch on, the game's heat haze is off until the next launch (Heat haze row). At the beach club 35 % cost 5.5 ms GPU wait a block, 50 % (the former top rung, 1080p) 7.1 ms (1296p in the club: 8.1). 35 %: sharper than 1296p but flatter light effects and jaggy 3D edges. HUD in view at every PSSR value, live switches included (the game's UI layer has one address a scale; off for the switch's ~2 s). **Known issue: a live switch can leave garbage in the picture**, on the TV too: for a moment (rainbow specks on shiny surfaces, a blue smog), or until the next switch (red/green blocks on car chrome and trim after 52 % → 40 %). Switch back to the value you launched at, or restart at the value you want: fresh launches are clean. Vehicles have been reported to feel too fast with PSSR; measured on the console, the game ran at real speed each time (30 frames a second at its fixed 1/30 s step, `TODO.md`). PSSR makes the game take ~1 GiB more memory, so the game's GPU heap is shrunk a further 640 MiB for the headset: `ps5-fg-pssr-shrink`): both rows are `/data/vivr/ps5-fg-vr-res` (`1440`, `1368`, ..., `35`, `40`, `45`, `52`; a saved `50` is read as `52`; absent = AUTO: PSSR 45 % on a PS5 Pro, TAA 1116p on a base PS5). At a VR launch it replaces your Graphics > Render resolution, which stays the one of a flat launch | ZiZc3 / HSgod's resolution patch; 1116p: upstream `b873742`; PSSR 35 %: upstream #164 (bsk193; NBT, Criminal, HSgod, ZiZc3, EizoVoid, leomars32012-cyber), PS5 preset Criminal, Raul (VI-Patch); live switching after upstream #157 (ljk1291) |
| Preset + Pro settings | **Preset** (PS5 Pro, the VR graphics page's first row): **PERFORMANCE** = PSSR 35 % on the base PS5's preset, **BALANCED** (the default) = PSSR 45 % on it, both with RT detail LOW, **QUALITY** = PSSR 52 % with the game's own Pro preset; CUSTOM when the rows below match none. **Pro settings** (with PSSR): **Pro graphics tier** ON = the game's own Pro preset (`/data/vivr/ps5-fg-vr-pro-tier`: GI, ray-traced local shadows and the rest, no PS5 preset); **RT sun shadows** OFF / LOW / PRO (`/data/vivr/ps5-fg-vr-rt-sun` `1` / `2`: tier 1, the PS5 Pro look, ~3 ms of GPU time a frame at the club; tier 2, the Pro's, ~10 ms, with its 1536 sun shadow map); **RT detail** LOW / BASE / PRO (`/data/vivr/ps5-fg-vr-bvh` absent / `2` / `3`: BVH quality 0, the PS5 preset's 2, the Pro's 3). One tier read in the game picks all of the Pro's settings together, so each row patches its setting's readers (`rt-sun`, `rt-sun-pro`, `bvh-pro` on the PS5 preset; `rt-sun-off`, `bvh-base` under the Pro tier; `bvh-low` for LOW under either); a row changed by itself makes the preset CUSTOM and changes only that setting. The Pro's other differences (GI, local RT shadows, ...) have no row of their own: they come with the tier. BVH is always the RT detail row's: GPU headroom's `bvh-low` switches don't decide it; RT sun PRO or the Pro tier wins over `shadows-1280`. Reset to defaults: BALANCED, draw distance FULL, heat haze and GPU headroom AUTO | nayr; the BVH and sun shadow map sites from HSgod's ps5-fpsunlocker-gta6 |
| Heat haze | the game's heat-wave distortion, **live**: AUTO = on until the first live PSSR switch, then off until the next launch (a switch can leave it drawn over everything beyond ~30 m until a restart); OFF; ON (for anyone it goes wrong for). `/data/vivr/ps5-fg-vr-haze` (absent = AUTO, `1` = OFF, `2` = ON); the patch that lets it switch (`haze-live`) is in at every VR launch | nayr |
| First person | First person toggle, R3 + D-pad right (`fp-toggle`); First person FOV, VR 70 (`fp-fov-vr`) | ZiZc3 |
| Clear picture | no vignette (`vignette-off`), no dark edges (`darkedges-off`), no depth of field (`dof-off`), no motion blur at all (`noblur-full`), no black wipe and blur when the phone comes out or the first-person camera otherwise cuts (`blink-off`: the game's 400 ms transition effect is never started) | ZiZc3; dark edges OverkillLabs3; blink nayr |
| Exposure | bright and dark scenes adjust in ~0.2 s instead of ~1.5 s (`exposure-fast`); crouching no longer applies the game's stealth exposure (`SPOTMETER_stealth`: darker by day, brighter at night) (`stealth-expo-off`) | nayr |
| Prone | stand still and double-tap Circle to lie down, again to get up (`prone`) | nayr |
| Volumetrics | **LOW** = volumetric fog, clouds and light shafts at their lowest quality (`vol-low`); **NORMAL** = the game's own (`/data/vivr/ps5-fg-patch-vol-low-off`). AUTO: LOW at a base PS5's VR launch, NORMAL on a PS5 Pro | from HSgod's ps5-fpsunlocker-gta6 |
| GPU headroom | no ray-traced shadows (`rtshadows-off`), low BVH (`bvh-low`; not with PSSR on a PS5 Pro, where the Preset's BVH row decides: BALANCED keeps 2), shadow maps 1280 (`shadows-1280`), half-size reflections (`reflections-half`). AUTO: in at a base PS5's VR launch, **out on a PS5 Pro**: no measurable effect there, at a quiet spot or at the beach club, since the PS5 preset already leaves out most of what they cut (`docs/vr-tests.md`); ON puts them in on a Pro too. One of them can be left out by removing its switch (`/data/vivr/ps5-fg-patch-reflections-half-on` for full-size reflections under ON): the row (and First person, Clear picture, Exposure the same way) then shows **MIXED** and keeps the switches until a value is picked | from HSgod's ps5-fpsunlocker-gta6 |

### VR graphics: what each console and preset gets

The defaults at a VR launch (a flat launch keeps the game's own Graphics menu). Nested settings have no row of their
own: they come with the row above them.

| Setting | Base PS5 | Pro PERFORMANCE | Pro BALANCED (default) | Pro QUALITY |
|---|---|---|---|---|
| **Preset** | no presets | PERFORMANCE | BALANCED | QUALITY |
| ↳ the game's own graphics preset (nested) | the base PS5's | PS5 preset (`ps5-preset`) | PS5 preset | the game's Pro preset |
| **Upscaler** | TAA (no PSSR) | PSSR | PSSR | PSSR |
| **Render resolution** | AUTO = 1116p | 35 % (1344×756) | 45 % (1728×972) | 52 % (1984×1116) |
| **Pro settings** ↳ Pro graphics tier (nested) | - | OFF | OFF | ON |
| ↳ RT sun shadows (nested) | none | OFF | OFF | PRO (tier 2) |
| ↳ RT detail = BVH quality (nested) | 0 (GPU headroom's `bvh-low`) | LOW (0) | LOW (0) | PRO (3) |
| ↳ GI, ray-traced local shadows (nested, come with the tier) | off | off | off | on |
| ↳ sun shadow map (nested) | 1280 (GPU headroom) | 2048 | 2048 | 1536 (the Pro's) |
| **Draw distance** | FULL | FULL | FULL | FULL |
| **Volumetrics** | AUTO = LOW | AUTO = NORMAL | AUTO = NORMAL | AUTO = NORMAL |
| **GPU headroom** | AUTO = in | AUTO = out | AUTO = out | AUTO = out |
| ↳ no RT shadows (nested) | in | out | out | out |
| ↳ low BVH (nested) | in (BVH 0) | RT detail's | RT detail's | RT detail's |
| ↳ shadow maps 1280 (nested) | in | out | out | out (the tier's own map wins) |
| ↳ half-size reflections (nested) | in (128) | out (256) | out (256) | out |
| **Heat haze** | AUTO | AUTO | AUTO | AUTO |
| **Clear picture** ↳ no vignette, no dark edges, no depth of field, motion blur fully off, no camera-cut blink (nested) | all in | all in | all in | all in |
| **Exposure** ↳ eyes adapt in 0.2 s, no stealth exposure (nested) | both in | both in | both in | both in |

- A preset sets five rows: Upscaler, the PSSR scale, Pro graphics tier, RT sun shadows, RT detail. PERFORMANCE and
  BALANCED differ only in render resolution; QUALITY patches nothing and leaves the game on its own Pro preset at 52 %.
  Changing one of the five makes the Preset row **CUSTOM**. Draw distance, Volumetrics, GPU headroom and Heat haze keep
  their own values under every preset.
- With PSSR on a Pro, BVH is the RT detail row's whatever GPU headroom says (`bvh-low` follows GPU headroom only with TAA
  or on a base PS5).
- The game's Pro tier sets nine fields together; RT sun shadows, the sun shadow map, BVH, GI and RT local shadows are
  the known ones. [INFERENCE] QUALITY's reflection map and volumetrics are the game's own levels (not read).
- Measured: RT sun PRO (tier 2) ~10-12.6 ms of GPU time a frame at the beach club; tier 1 with 75 % draw distance
  ~3.3 ms; the GPU headroom group no measurable difference on a Pro. BVH 3, full-size reflections and the 1280 sun map
  on their own: not measured.

Without the headset plugged in, the game launches flat: frame generation and the menu's pages are the TV's, as with VR
off, and VR leaves the headset libraries alone until the loader sees a PS VR2 on USB (`/data/vivr/ps5-fg-vr-hmd`), so the
system's "you need PlayStation VR2" screen stays away. Plugging the headset in after the game started still starts VR,
but the VR patches (and the VR render resolution) only go in at launch. Turn the PS Patch System's resolution entries
off: they write the same place after us and win. Leave its **120 Hz forced** setting off too (its Settings,
`apply_120hz_videoout`): it puts the TV at 120 Hz from the game's launch, and until frame generation holds the game
(about 10 s after the world loads) the game runs 60 frames a second, twice its speed. Frame generation switches the TV
to 120 Hz itself once it holds the game (the menu's 120 Hz row); at a VR launch the TV keeps its own refresh.

## Settings

Each setting is a file in `/data/vivr/` containing one value. "Live" means it takes effect while you play; the rest are read
when frame generation loads.

| File | Value | Default | Live |
|---|---|---|---|
| `ps5-fg-vr` | `auto` (the window matches the game's field of view), or a number (a fixed half-width tangent). Delete the file to turn VR off. | — | yes |
| `ps5-fg-vr-ipd` | eye baseline in mm (`0` = flat image) | 63 | yes |
| `ps5-fg-vr-head` | present = your head turns the game's camera (menu: VR 3D & head > Head turns camera) | off | yes |
| `ps5-fg-vr-head-aim` | how aiming follows your head (with head tracking on). Absent (or `7`) = SMOOTH, the default: the picture turns late, as with `0` (less lag, and the game's camera does not bump into your body or a car's interior); the game's camera frame turns after the picture is drawn from it (the sound follows your head), and the camera matrix the shots come from turns only while L2 or R2 is held and 0.5 s after (turned always, your first-person body leans with your head). `0` = OFF: your head turns only the picture (aiming and the sound stay the game camera's). `2` (or empty) = AIM: the camera system's own frame turns, so aiming, shots and the crosshair follow; `6` = GUN: your head turns the game's own look input, so the first-person gun turns too and the stick still works. `6` (GUN) acts as `2` (AIM) while you sit in a vehicle, and is back on foot. Works with the First person FOV patches. Experimental | SMOOTH | yes |
| `ps5-fg-vr-head-aim-3p` | the aim mode in third person (menu: VR aim > Aim in 3rd person). Absent = as `ps5-fg-vr-head-aim`; `0` = off (your head turns only the picture: plain head tracking); `2` = AIM; `6` = GUN; `7` = SMOOTH. Follows the view as you switch (R3 + D-pad Right) | absent | yes |
| `ps5-fg-vr-hud-off` | present = the HUD is not drawn again in view (menu: HUD in view OFF) | absent | yes |
| `ps5-fg-vr-hud-pull` | how far in the HUD is drawn: the outer edges at this share of the view to the nose side, `0.3` .. `0.95` (menu NEAR `0.55`, MID `0.7`, EDGE `0.85`) | 0.55 | yes |
| `ps5-fg-vr-edge-guide` | `1` = depth outlines follow the picture's own colour edges instead of the render's pixel grid. Costs about 0.6 ms of GPU time a frame for little: "slightly better" at 1296p, no better at PSSR 35 % | off | yes |
| `ps5-fg-vr-ui-depth-off` | present = the game's prompts, markers and subtitles take the depth of whatever is under them, as before (menu: VR picture > UI in front OFF). By default, where the UI layer covers the picture (and 16 4K px around it, so a prompt moves as one piece) it sits in front of the nearest surface that could slide over it in either eye, so an object's edges and the gap filled beside them no longer cover a prompt's text. The crosshair at the middle keeps its target's depth. Needs the UI layer (`ps5-fg-uidesc.txt` or a built-in descriptor) | absent (on) | yes |
| `ps5-fg-vr-ui-depth-show` | present = what the game draws into its UI layer is tinted green in the headset: a check that a prompt is in the UI layer (one that is not stays at the depth under it) | absent | yes |
| `ps5-fg-uidesc.txt` | the game's UI layer's image descriptor, 8 hex words. Built in for a PS5 Pro with the launcher's PSSR off or a VR resolution PSSR 35 / 40 / 45 / 52 % (one a scale, live switches included); anywhere else find it with `ps5-fg-dcbdump` (below). The file overrides the built-in one at the launch | built in | at HUD in view ON |
| `ps5-fg-dcbdump` | create it in game: a one-shot dump of one frame's GPU commands to `/data/vivr/ps5-dcb.bin` / `.txt` (one hitch). `python3 native/tools/dcb_probe_decode.py ps5-dcb.bin ps5-dcb.txt` names the pass that draws into the display buffer from a 3840x2160 fmt 56 layer: that layer is the UI's | absent | yes |
| `ps5-fg-vr-menu-scale` | the window's size while a pause menu, the map, the L1 loadout or the radio shows, 0.3 .. 1 (`1` = no change) | 0.6 | yes |
| `ps5-fg-vr-gaze` | present = eye tracking on: a green ring where you look and a `gaze:` line a second in the VR log | off | yes |
| `ps5-fg-vr-gaze-dx`, `ps5-fg-vr-gaze-dy` | degrees added to where the eye tracker says you look (right +, up +), -15 .. 15. Menu (up and down): More head & ride > Gaze height | 0 | yes |
| `ps5-fg-vr-haze` | the game's heat haze: absent = AUTO (on until the first live PSSR switch, then off until the next launch), `1` = off, `2` = on. Menu: VR settings > Heat haze | AUTO | yes |
| `ps5-fg-vr-foveate` | degrees around where you look that the eye images are drawn at full quality (a further 4° blends); outside them they are drawn cheaper (bilinear, unsharpened, one warp per 2x2 pixels). Turns eye tracking on (not with `ps5-fg-vr-foveate-fixed`); with no eyes tracked the circle stays in the middle of the view, so it needs no calibration to save GPU time. Off costs ~1.3 ms a frame and can make head turns hitch. `0` = off. The menu offers 5, 10, 15, 20 | 10 | yes |
| `ps5-fg-vr-foveate-fixed` | present = the full-quality circle stays in the middle of the view and the headset's eye tracking is off (the gaze ring too). Menu: VR eyes > Foveation type STATIONARY (EYE TRACKED = absent) | absent | yes |
| `ps5-fg-vr-foveate-show` | present = the cheaper periphery is tinted red, to check that the sharp circle follows your eyes | off | yes |
| `ps5-fg-vr-aim-zoom` | aiming down the sights in first person: absent or `0` = no zoom: the view stays as it was drawn just before L2, so neither the picture nor the window changes; `1` = the game's view narrows to the Aim field of view while the window keeps its size, the picture zoomed in it (81° / 60° = x1.35), and through the ~1 s the view takes to widen again after. The game's own aim zoom (about 21°) is not used; scopes stay the game's. Menu: VR aim > Aim zoom | `0` | yes |
| `ps5-fg-vr-move-head` | with aim mode 6 (GUN): present = on foot you run where you look; absent = you run where your body faces (the left stick is turned back by the head's yaw) | off | yes |
| `ps5-fg-vr-pitch-hold-off` | present = the game's own levelling of the view's pitch (while running) is left alone. By default, with aim OFF or mode 6 (GUN), it is taken back each frame, so the view stays where your head points; this also cancels weapon recoil's kick to the view. With head tracking on, the game's camera auto-centre is off in every aim mode, except for 2 s after you sit down in a vehicle (the vehicle's camera centres, then where your head points is straight ahead) | absent (hold on) | yes |
| `ps5-fg-vr-pitch-hold` | the share of the levelling taken back, `0.1` .. `1` | 1 | yes |
| `ps5-fg-vr-comfort-3p` | present = third person where the game moves you itself. Cars, helicopters and planes: once the game starts getting you in (the walk, the unlock or break-in, Square's steal and the climb), third person until you are seated, then first person; an entry that ends without a seat goes back to first person. Triangle for anything else (a shop door, nothing near) leaves the view alone. Triangle in the seat: first person for `ps5-fg-vr-car-exit-delay` (1 s), then the rest of the exit in third person, then first person 2 s after you are on foot (getting thrown out too). Switching by hand while driving or flying is left alone. On foot, when the game turns the camera itself (a hijack, a fight, a locked animation), the view switches to third person and back to first after 2.5 s of calm: the camera's turn less what your head and stick asked for, over the file's text in degrees per second (empty = `150`); not while flying, not while L2 is held or for 1 s after (the game turns the camera to whoever L2 locks onto, an NPC to talk to or a gun's aim assist), and not while the phone comes out, is up, or for 1 s after (the game levels the camera as it comes up). Needs the built-in first person. Experimental | off | yes |
| `ps5-fg-vr-car-exit-delay` | with `ps5-fg-vr-comfort-3p`: getting out of a vehicle (Triangle in the seat), the view stays first person this many seconds before third person shows the rest of the exit, `0` .. `4`. On foot before then: the whole exit in first person | 1 | yes |
| `ps5-fg-vr-min-fov` | the least field of view outside first person, in degrees tall: third person (about 49°) and cut scenes (28–45°) are drawn at least this wide, so they fill more of the headset, things still at their true size. `0` = the game's own. First person's aim field of view, aim zoom and scopes are left alone; third person's aim zoom is lost. In first person on foot, while you are not aiming, the view never narrows below the widest it has been (whatever this file says): taking the phone out used to drop it from your field of view setting to the game's base one. Needs head tracking. Menu: VR 3D & head > Wide 3rd person | 70 | yes |
| `ps5-fg-vr-turn` | how the camera's own turns reach the generated frames. `1` (first person): the whole turn of the drawn camera between two real frames (stick, head, comfort) is taken out of the motion, and each generated frame is turned to its point in between, so a stick turn no longer smears; the window's edges stay put and a thin strip at the trailing edge takes the window's edge pixels. `2` = every view (a third-person camera also moves as it orbits: that part is still interpolated, so the character can smear a little); `0` = off (the stick's turn interpolated by its motion vectors, as before). Turns over 29° between two real frames are left to the motion. Needs head tracking. The VR log's `turn:` line counts it. Menu: VR 3D & head > Stick turns (FRAMEGEN / ROTATE / ROTATE ALL) | 1 | yes |
| `ps5-fg-vr-bike-raise` | cm the first-person camera is raised on a motorbike, scooter or bicycle, where GTA's sits low (`0` = off, `-30` .. `80`). Needs head tracking. The VR log's `vehicle:` line names each vehicle's class and model when you get in. Menu: VR settings > Bike eye height; the wheel's + / − adjust it for one ride | 20 | yes |
| `ps5-fg-vr-car-raise` | the same in cars, vans and boats (not aircraft): cm up, or down when negative, `-30` .. `40`. Menu: VR settings > Car eye height; the wheel's + / − adjust it for one ride | 0 | yes |
| `ps5-fg-vr-6dof` | present = GTA's camera also moves with your head (lean, crouch, step), from where it was at the last recentre (L1+R1+Triangle), as far as you move. Its text scales the movement, `0.1` .. `3` (empty = `1`, true size). Needs `ps5-fg-vr-head-aim` other than `0` (the camera moves where it is turned) | off | yes |
| `ps5-fg-vr-6dof-phone` | while the phone is out (first person on foot; the game narrows its field of view then): `1` = the head's move goes to the drawn view alone instead of where the game publishes its camera, so the phone GTA holds before that camera stays in your hand as you lean; `2` = the drawn view and the camera's copies, in the camera function. `0` = as everywhere else (the phone follows your head); `3` / `4` = `1` / `2` all the time (tests). Known: with `1`, NPCs' hair near you drifts off their heads while you lean with the phone out. The VR log's `6dof:` lines show the switches | `1` | yes |
| `ps5-fg-vr-phone-back` | cm the view eases back while the phone is out, so the phone sits farther from your eyes (with `ps5-fg-vr-6dof-phone` `1` or `2`). `0` .. `30`; `0` = off. Menu: VR aim > Phone distance | `5` | yes |
| `ps5-fg-vr-idle-hold` | standing still in first person, the camera's position is held (the game moves it with the character's idle animation, ~1.5 cm, which sways the world in the headset); walking, driving or a move farther than the radius lets it follow. The text is the radius in metres, `0` .. `0.1` (`0` = off) | `0.02` | yes |
| `ps5-fg-noearlysnap` | turns off the early snapshot: the motion + depth copy that runs in the game's command stream right before PSSR (with PSSR at a reduced scale the game reuses that memory after PSSR, which shows as transparent squares in generated frames, e.g. with the dynamic minimap open or in a car). For tests only | absent | yes |
| `ps5-fg-vr-tilt-off` | present = the 3D stays level when you tilt your head (by default the eyes' baseline follows the tilt) | off | yes |
| `ps5-fg-vr-fp-start-off` | present = no first person at the start. By default, with VR on, the game is switched to first person once (R3 + D-pad right pressed for you) when it is on foot in third person and running for 3 s; switching back by hand stays. Menu: VR 3D & head > More head & ride > First-person start | on | yes |
| `ps5-fg-vr-aim-eye` | the aiming eye: while L2 is held in first person, that eye sees the game's picture as drawn (no 3D shift) and the other eye takes all of the depth, so a gun's sights and red dots line up with the target, as when you shoot with your dominant eye. Absent = right; `left`; `both` = off (each eye half the shift, as before). The VR log's `aim eye:` lines show it. Menu: VR aim > Aiming eye | right | yes |
| `ps5-fg-vr-aim-back` | cm the camera eases back along the view while L2 is held in first person: GTA puts the sights a few cm from the camera, at your face in the headset; further back the gun sits naturally in front of you. `0` = off, up to `40`. Menu: VR aim > Aim pull-back | 15 | yes |
| `ps5-fg-vr-scope-off` | present = a scope shows at true size (small). By default, while aiming in first person with the game's view narrower than 15° (a scope: the First person FOV patch leaves those as the game has them) the picture goes flat and the scope's view is magnified to 0.8 of the usual window. The VR log's `scope:` lines show it. Menu: VR aim > Scope view | absent (on) | yes |
| `ps5-fg-vr-aim-fov` | with Aim zoom on, degrees tall the game's view narrows to while aiming down the sights in first person (GTA's own: about 21°): the zoom is the window / this; `70` = hardly any. Scopes (under 15°) stay the game's. Menu: VR aim > Aim field of view | 60 | yes |
| `ps5-fg-patch-<id>-off` | present = that VR patch is not applied at a VR launch (ids: [VR patches](#vr-patches)); the menu's Graphics and VR settings pages write them. Without VR, `ps5-fg-patch-<id>` switches one on | on at a VR launch | no (next launch) |
| `ps5-fg-vr-eye-scale` | eye image size, 1.0 .. 1.5, read at the game's start (a menu change shows from the next start). Higher is sharper and costs GPU time and memory; a scale that does not fit steps down by 0.05 to the largest that does (1.40, 2688x3024 per eye, fit with and without Pro mode on 2026-12-10) | 1.40 | no |
| `ps5-fg-vr-sharp` | sharpening, 0 .. 1 | 1.0 | yes |
| `ps5-fg-vr-gamma` | headset brightness lift, 1 .. 2.5 | 1 | yes |
| `ps5-fg-vr-warp` | lens matching | 1.3 | yes |
| `ps5-fg-vr-edge-fade` | fade the window's edge to black over this many degrees | 3 | yes |
| `ps5-fg-vr-hz` | `120` = the headset's 120 Hz mode (the game at 40 fps: over the GPU budget in busy places). On no menu page | 90 Hz | no (next VR start) |
| `ps5-fg-vr-8bit` | present = 8-bit eye images instead of 10-bit | 10-bit | no |
| `ps5-fg-vr-gen92` | present = upstream's frame generator in VR (more GPU time; for comparisons) | the VR generator | yes |
| `ps5-fg-vr-timing` | present = per-stage GPU timings, the headset's flip timing and its catch-ups in the VR log, measured only while present (2026-12-05: no measuring work by default) | off | yes |
| `ps5-fg-patch-pro-mode` | present (PS5 Pro) = the game keeps Pro mode (its Pro quality settings and memory) and only PSSR is taken out, instead of the default "PSSR off", which makes the whole game run as a base PS5. Pro mode takes ~1.1 GiB more memory, so the game's GPU heap is shrunk by a further 256 MiB (a number of MiB in the file, 16 .. 1024, sets it) to leave room for the headset. Experimental | off | no (next launch) |
| `ps5-fg-pssr-shrink` | with PSSR kept (the VR resolution PSSR 35 %, or `ps5-fg-keep-pssr`): how many MiB further the game's GPU heap is shrunk, `0` .. `1024`. PSSR makes the game take ~1 GiB more memory elsewhere, so without this the headset gets none; the heap's own use measured ~3.2 GiB of its 4700 MiB | 640 | no (next launch) |
| `ps5-fg-patch-lod-75`, `ps5-fg-patch-lod-50` | present = draw distance 75% or 50% (the game's LOD scale: less CPU and GPU time, simpler far models; 50% shows pop-in). The menu's Game patches > Graphics page: Draw distance | full | no (next launch) |
| `ps5-fg-patch-res-1296`, `ps5-fg-patch-res-1080`, `ps5-fg-patch-res-720` | present = the game renders at 2304x1296, 1920x1080 or 1280x720 instead of its 1440p (ZiZc3 and HSgod's resolution patch, built in). One at a time; turn the PS Patch System's resolution entries off, as they write the same place after us and win. A base PS5 gets 1080p when none is there; `ps5-fg-patch-res-1440` keeps the game's 1440p there. The menu's Game patches > Graphics page: Render resolution | 1440p (base PS5: 1080p) | no (next launch) |
| `ps5-fg-patch-rt-sun` | present (PS5 Pro) = the "PS5 Pro look": ray-traced sun shadows (the Pro preset's, one tier lower) on the base preset. In VR at a busy club the game ran ~3 ms over its frame with it and draw distance 75% (no Pro look: 0–6 ms; the Pro tier: ~13 ms). Not with `ps5-fg-patch-pro-mode`. The menu's Game patches > Graphics page (on a Pro): PS5 Pro look. A flat launch's: a VR launch has the VR graphics page's RT sun shadows (`ps5-fg-vr-rt-sun`) instead. Experimental | off | no (next launch) |
| `ps5-fg-vr-pro-tier` | present (PS5 Pro, a VR launch with PSSR) = the game's own Pro graphics preset instead of the base PS5's (VR graphics > Pro settings: Pro graphics tier; QUALITY) | off (the PS5 preset) | no (next launch) |
| `ps5-fg-vr-rt-sun` | `1` = ray-traced sun shadows at tier 1, `2` = at the Pro's tier 2 with its sun shadow map (PS5 Pro, a VR launch with PSSR; VR graphics > Pro settings: RT sun shadows) | off | no (next launch) |
| `ps5-fg-vr-bvh` | BVH quality `2` (the PS5 preset's) or `3` (the Pro's) (PS5 Pro, a VR launch with PSSR; VR graphics > Pro settings: RT detail) | 0 (LOW, `bvh-low`) | no (next launch) |
| `ps5-fg-disclaimer-ok` | present = the disclaimer was accepted in the menu: the menu no longer opens on it and the launcher's notice stops. Delete it to see the disclaimer again | absent | yes |
| `ps5-fg-fly-tasks` | present = a diagnostic: logs the player's active tasks to `ps5-worker.txt` (`fly tasks:` lines) standing and flying, to find the task behind the flailing animation while flying. Only while the file is there | off | yes |

The headset gets 2 generated frames per real one at 90 Hz whatever the TV's refresh: on a 60 Hz TV the game is still held to 30 fps (the TV shows the game's own frames while VR runs).

## Pad

- **Menu:** holding the touchpad for 0.6 s, or L1 + R1 + touchpad as upstream, opens and shuts the in-game menu
  (holding the touchpad needs no L1, which draws your gun). The game never sees a touchpad press that opens the menu;
  a short tap reaches it when you let go (the map opens then). In VR it shows in the headset as a panel in front
  of you, with a green **VR** mark in its header. Its main page has the **VR picture** page (dark-area lift, HDR white,
  edge fade, eye resolution, HUD in view, UI in front), the **VR 3D & head** page (3D strength, nearest depth, gaps, screen size,
  Wide 3rd person, Stick turns, head tracking, and **More head & ride**: head in generated frames, First-person start,
  Run direction, Tilt stereo), the **VR eyes** page (foveation, its type: eye tracked or stationary, the gaze ring and its height), the **VR aim** page
  (aim follows head: AIM = mode 2, GUN = mode 6, aim zoom, aim field of view, the aiming eye, aim pull-back, phone
  distance and scope view), **VR settings**
  (what this launch was, First person, Prone, Bike eye height, Car eye height, Clear picture, Exposure, Heat haze), **VR graphics**
  (Preset, Upscaler and Render resolution for VR, Pro settings, draw distance, Volumetrics, GPU headroom, Reset to
  defaults) and **Peripherals** (Wheel rumble, Wheel spring, Wheel dead zone, Force push to start, Windows (unstable); without the headset it is on the Game
  patches page). They write the files above. Preset, Mode and Tuning are hidden in VR: their 40 -> 120 frame rate and
  generator settings are not for the headset; so is the Game patches page for now (its files still work).
  Sharpening (HIGH), filtering (SHARP), lens matching (1.3), the head dead zone (off) and the headset refresh (90 Hz)
  are on no page; their files still work. VR on / off is on the Game patches page without the headset only (Cross
  only, so a stray left / right never turns it off): it is the switch the launcher reads, so OFF makes the next launch
  flat too.
- **Spawn vehicles** (main page): helicopters, planes, cars and motorcycles (a row each), made next to you by the
  game's own cheat spawner. Left / right picks one, Cross makes it; the one made before stays. Each spawn writes a
  `spawn:` line to `/data/vivr/ps5-worker.txt`. Use it in free roam (a vehicle made during a mission may break it). A
  spawned vehicle can hang in the air until something touches it.
- **Fly like Superman** (Spawn vehicles page, off at every start): the left stick flies where you look (look up to
  climb), the right stick turns you, R1 rises, L1 sinks, a click of L3 switches fast (3×) on and off; let go and you
  hover. While flying the game does not see the left stick, the right stick's left / right, L1, R1 or L3. Not in a
  vehicle. **ON** moves you through the game's physics: it
  collides, lifts you clear of the ground when you climb from standing, and holds your height when you let go; in the
  air the game plays its falling animation (camera locked), or **its skydive pose when you carry a parachute**.
  **NO CLIP** freezes you and moves you itself: no physics, through walls and the ground. You
  cannot be hurt while flying and until you have landed after switching it off (the game's invincibility and fall
  protection), and the game's high-fall ragdoll (the flailing) is kept out over the same time; being hit, shot or run
  over still ragdolls you. It needs the `script-tick` game patch, on at every launch (`/data/vivr/ps5-fg-patch-script-tick-off`
  turns it off). Experimental: `fly:` lines in `/data/vivr/ps5-worker.txt`.
- **Answers:** L1 + R1 + ✕ = yes, L1 + R1 + ◯ = no. This answers questions shown in the headset; the answers go to
  `/data/vivr/ps5-fg-vr-answers.txt`. Both combinations are hidden from the game.
- **Recenter:** L1 + R1 + △, or holding Options for 0.6 s, makes the way you face now straight ahead (head tracking),
  with a short "View recentred" note in the headset. Hidden from the game too. With VR on, the game sees Options only
  when you let go before 0.6 s (a tap still pauses, a fraction of a second later).

## Peripherals

Both are plugged in by USB, their PS button pressed once and your user picked; the DualSense keeps working alongside.
They can be connected together (two USB ports; which slot the console gives the second one is read each start,
`ps5-hotas.txt` lists each): the flight stick flies aircraft, the wheel drives the rest. While one is connected the
menu shows **HOTAS DETECTED** / **WHEEL DETECTED** at the top right (both: **HOTAS AND WHEEL**), with the USB product
name under it.

### Flight stick

A PS4 / PS5 flight stick (tested: Thrustmaster T.Flight Hotas 4) flies helicopters and planes; GTA itself does not
support one. In an aircraft: the stick = the left stick (pitch and roll; GTA's invert setting applies), the twist = yaw
(□ / ○), the throttle lever = a plane's throttle (R2; fully back is idle) or a helicopter's climb / descend (forward /
back of the middle, the middle hovers), the rocker to the left = a plane's brake (L2), the trigger = shoot (R1), the
hat = looking around (right stick); its other buttons are passed on. Pressing the stick down (L3) recenters the VR
view, as L1 + R1 + △, anywhere (in an aircraft the game does not get that L3). Outside an aircraft it does nothing
else. `/data/vivr/ps5-fg-hotas-off` switches it off; `/data/vivr/ps5-fg-hotas` logs its data to
`/data/vivr/ps5-hotas.txt` while the file is there.

### Driving wheel

A PS4 / PS5 steering wheel (written for and tested with the Logitech G29, PlayStation version, its switch on **PS4**,
with its power brick; a G923 should work the same, untested), read on the flight stick's port. It drives cars,
bikes and boats (not aircraft). On foot GTA sees none of it and the wheel goes limp (no spring, no rumble); only the
rows marked *anywhere* below work there.

![Logitech G29 controls in the mod](docs/g29-controls.svg)

| Wheel | Does | When |
|---|---|---|
| Wheel | Steers (the left stick's left / right) | in a vehicle |
| Accelerator pedal | Accelerate (R2) | in a vehicle |
| Brake pedal | Brake / reverse (L2) | in a vehicle |
| Clutch pedal, shifter | Nothing | |
| ✕ | Handbrake (GTA's ✕) | in a vehicle |
| ○ | Headlights tap / duck hold (GTA's ○) | in a vehicle |
| □ | Door kick (GTA's □) | in a vehicle |
| △ | Get out (GTA's △) | in a vehicle |
| D-pad left / right | Turn signals; hold left = radio and vehicle menu, hold right = partner menu (GTA's) | in a vehicle |
| D-pad down | Objective and vehicle info (fuel, engine); hold = Quick Navigation (GTA's) | in a vehicle |
| **D-pad up** | **Recentre the VR view** (GTA does not see it: GTA's phone / hold to talk to locals stay on the DualSense) | anywhere |
| **R3** | **Headlights** (a ○ tap; GTA's R3 - tap to yell, hold to look behind - is not on the wheel) | in a vehicle |
| **L3** | **Windows** all down / up, with GTA's own roll (the car menu's); the headset shows which. **Off by default, unstable:** the game crashed twice after a windows-down, cause not found; Peripherals > Windows (unstable) turns it on | in a vehicle |
| **Red dial press** | **Horn**, or nitrous in a car that has it (GTA's L3, about 0.35 s a press) | in a vehicle |
| **Red dial turn** | **Rumble strength** up / down: OFF, 10, 20, 30, 50, 75, 100 % | anywhere |
| **+ / −** | **Eye height for this ride** up / down by 2 cm, in first person, from the menu's Car / Bike eye height; the headset shows the height. Nothing is saved: getting out goes back to the menu's height | in a vehicle |
| **Right / left paddle** | **Radio station** next / previous, directly (no radio strip; the radio must be on); the headset shows "Radio: NAME" for 2 s from `/data/vivr/ps5-radio-names.txt` (lines `KEY name`, KEY the station's text key in hex as `ps5-wheel.txt` logs it, or `#N name` for place N on the radio wheel; GTA's own text is not readable), "station N" for a station in neither | in a vehicle |
| **R2 button** | **Engine** off / on: GTA's own engine switch (its SET_VEHICLE_ENGINE_ON), on with the starter; the headset shows which. With **Force push to start** (Peripherals, default ON) an engine off by R2 stays off until R2 - the accelerator (pedal and DualSense R2) is kept from the game meanwhile, as GTA would start the engine on it; OFF: the gas starts it again | in a vehicle |
| L2 button | Nothing (the pedals are L2 / R2) | |
| Options | Pause (GTA's) | in a vehicle |
| PS | The console's | |

A change of rumble or spring (dial or menu) shows on the RPM lights for 2 s (one light per 20 %). The paddles and L1 / R1: GTA
never gets the paddles as L1 / R1 (in a car those draw the sidearm and shoot); the module writes the station into the
car radio's request entry, which GTA retunes to, only with the radio on and the station playing found in the radio
strip's list (each click's result: `ps5-wheel.txt`).

Settings (menu: Peripherals; files in `/data/vivr/`, all live):

| Row | File | Values |
|---|---|---|
| Wheel rumble | `ps5-fg-wheel-rumble` | %, `0` = off, default `30`: GTA's controller haptics (road, crashes) as a buzz on the wheel's motor |
| Wheel spring | `ps5-fg-wheel-spring` | %, `0` = off, at most `100`, default `20` (lighter than the stiff spring a G29 powers up with; it comes in steps: 10 % = level 0, 20 % = 1, 25 % = 2, 35 % = 3) |
| Wheel dead zone | `ps5-fg-wheel-deadzone` | %, default `0`: where the smallest turn starts on the stick, to get small turns past GTA's own stick dead zone |
| Force push to start | `ps5-fg-wheel-push-start-off` | present = OFF; default ON: an engine turned off with the R2 button stays off until R2 (the accelerator is held back) |
| Windows (unstable) | `ps5-fg-wheel-windows` | present = ON; default OFF: L3 rolls the windows down / up (the game crashed twice after a windows-down) |
| (no row) | `ps5-fg-wheel-range` | degrees lock to lock for full steering, 90 .. 1080, default `360` |

Each pedal calibrates itself: press it fully once after connecting. GTA sends no force feedback, so the launcher
drives the spring and the rumble over USB itself (log `/data/vivr/ps5-wheel-usb.txt`). If you push the DualSense's
left stick past about 30 % while the wheel is connected, the pad's own steering wins (the hotwiring minigame).
`/data/vivr/ps5-fg-wheel-off` switches the wheel off; `/data/vivr/ps5-fg-wheel` logs its data to
`/data/vivr/ps5-wheel.txt` (each paddle's and L3's result too); `/data/vivr/ps5-fg-radio-log` logs the radio's state
to `/data/vivr/ps5-radio.txt`.

## Logs

| File | Contents |
|---|---|
| `/data/vivr/ps5-vr.txt` | the VR output: headset start, pose tracking, timings (this launch; the one before is `/data/vivr/ps5-vr-prev.txt`) |
| `/data/vivr/ps5-worker.txt` | the frame generator |
| `/data/vivr/ps5-fg-events.txt` | the frame pacing's anomalies (missed or late generated frames, pauses), at most 4000 lines; past the first seconds' loading nothing while all is well (this launch; the one before is `/data/vivr/ps5-fg-events-prev.txt`) |
| `/data/vivr/ps5-fg-loader.txt` | the loader: game checks, memory, module load |
| `/data/vivr/ps5-fg-auto.txt` | the auto launcher |
| `/data/vivr/ps5-hotas.txt` | the flight stick: found / connected, its USB devices and name, the vehicle class on each change |
| `/data/vivr/ps5-wheel.txt` | the driving wheel: connected, its full rotation; with `ps5-fg-wheel`, every change of its data (also for any other special-port device that is not a flight stick) |
| `/data/vivr/ps5-wheel-usb.txt` | the driving wheel's centring spring and rumble (the launcher): the wheel found on USB, its switch position, each strength set, every 10 s while GTA sends haptics the packets, the loudest and the commands sent |
| `/data/vivr/ps5-fg-vr-room/` | not a log: a copy of the PS VR2 room setup (`/system_data/priv/vrtracker2/nobackup`: the tracker's map and boundary), refreshed by the loader at each start when it changed. Nothing writes it back yet |

## Known issues

- **GPU budget.** At the game's own 1440p, busy places (the club, dense downtown) go over it: the headset then gets
  fewer new frames and judders (club: 54 flips/s, 28 catch-ups/s). 1296p gives 91 flips/s and no catch-ups in the
  same place, with the GPU wait at 7 ms instead of 25; `1080p` and `720p` leave even more room. The VR render
  resolution's default (Graphics > Render resolution in the headset) is PSSR 45 % on a PS5 Pro, 1116p on a base PS5.
- **HDR: turn it off for VR** (PS5 Settings > Screen and Video > Video Output > HDR). The headset can't show HDR (its
  compositor is fixed SDR), and with HDR on the game hands over packed 10-bit frames that the eye pass unpacks by
  hand: the picture loses the sharper Catmull-Rom filter (plain bilinear instead), the HUD's original copies at the
  lenses' rim are no longer hidden, and the pass costs more GPU time. The eye images stay 10-bit with the game in SDR.
  For dark scenes raise the game's own brightness or the headset menu's Dark-area lift. The setting is the console's
  own, so turn HDR back on for flat play on the TV.
- **Frame-rate patches.** Leave `40 FPS` and `60 FPS` off in VR. VR holds the game at an even 30 frames a second on
  the headset's 90 Hz (3 refreshes each), which the stock game's fixed 1/30 s step matches exactly; a frame-rate patch
  makes the game time its world by its own measured frame time instead, which jitters against that cadence. The
  loader's automatic "Locked 40 FPS" (120 Hz forced with no frame-rate patch, e.g. by the AUTO preset) is left out at
  a VR launch.
- **Stick turns.** Turning with the right stick smears more than turning your head.
- **Rain.** Falling rain looks flat and large in the headset: the game draws its rain streaks without depth, so the
  3D picture puts each drop at the depth of whatever is behind it (a wall, the sky), where its on-screen size reads as
  huge. A VR patch that leaves out the falling streaks (wet surfaces and sound kept) is the planned fix (`TODO.md`).
- **HUD.** Only the minimap and compass are held flat where the game draws them. The rest of the game's UI there
  (prompts, markers, subtitles) sits just in front of the nearest surface beside it (UI in front), so its depth
  changes with the scene. The copies drawn in view (HUD in view) are flat.
- **Menus and wheels.** While GTA is paused (its clock stopped, or no new 3D frame), or its menu flag is up (the L1
  loadout, the radio, the pause menu), the picture goes flat (no depth), smaller (`ps5-fg-vr-menu-scale`) and stays
  where you were looking, so the menu reads and does not follow your head. The HUD copies in view are off meanwhile.
- **Console crash after closing the game (fixed).** The loader used to write the PS VR2 gate's bytes back into
  `SceSysAvControl` as the game closed, while that service switched the headset and TV output back; the console went
  down 10-25 s later and the PS VR2 room setup was lost each time. The gate now stays open until the next reboot; three
  game exits since (2026-12-04, VR and flat) left the console up with no kernel panic.
- **Headset off at launch.** The PS VR2 shows up on USB only while it is switched on: started with it off (or
  unplugged), the game launches flat (`launch: flat` in the loader log). Switch the headset on first, then start the
  game; switching it on mid-game starts VR without the VR patches.

## Uninstall

- **VR off:** delete `/data/vivr/ps5-fg-vr`. Frame generation on the TV keeps working.
- **Clear the PS VR2 bit:** create `/data/vivr/ps5-vi-vr/vr-disable`, then send `vr-enable.elf` again. To roll back
  completely, restore the backup it made in `/data/vivr/ps5-vi-vr/`.
- **Remove everything:** delete `/data/vivr/`.

## Building

1. Build as upstream's [BUILD.md](BUILD.md) describes. VR is built by default with `G6_MVFG=1`.
2. For a build without `Lossless.dll` inside, build the payload with `TESTER=1`.
3. Wrap the payload in the auto launcher:

   ```
   PAYLOAD=native/one/ps5-fg-tester.elf OUT=ps5-vi-vr-auto.elf bash native/auto/build.sh
   ```

4. `vr-enable.elf`: `PS5_PAYLOAD_SDK=… bash native/vr-enable/build.sh`. It fetches SQLite 3.54.1 and checks its SHA3-256
   before building.

## License and credits

- **License:** GPL-3.0-or-later, as ps5-mvfg ([LICENSE](LICENSE)).
- **Frame generation, loader and menu:** Swordpdf and the ps5-mvfg contributors.
- **PS VR2 usage:** follows the GPL-3.0 projects HLA-PSVR2 and Ghost-VR (see VR-DESIGN.md).
- **Vehicle spawn, fly:** the game's spawner, streaming, local player and player vehicle addresses from Kuroosh's
  [vice-mod-menu-ps5](https://github.com/Kuroosh/vice-mod-menu-ps5) (checked against 01.002.001 here); the model
  hashes are computed from the names. Fly's engine calls (the entity transform method, the physics lock, the collider
  velocity, the fall-protection flag) as found by voidgrain's [vice-suite](https://github.com/voidgrain/vice-suite)
  for 01.002.001; no code taken.
- **UI layer (HUD in view):** found with the command-buffer probe of idarius' ps5-mvfg PR #138.
- **Game patches:** ZiZc3 (VI-Patch: first person, vignette, depth of field, motion blur, skip intro), OverkillLabs3 (no
  dark edges), HSgod (ps5-fpsunlocker-gta6, GPL-3.0: the GPU headroom sites), as published in their PS Patch System
  XML; author credit per patch in [`patches/PPSA38500.xml`](patches/PPSA38500.xml).
- **SQLite:** public domain.
- **Lossless Scaling's `Lossless.dll`:** not included.
