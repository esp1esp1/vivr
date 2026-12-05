# Game patches: how they were found

A record of what each game patch changes in the game, what proved it, and what was tried and ruled out, so that the
next patch near the same code can start from here. The bytes themselves live in `patches/make_xml.py`; its comments
stay short and point to this file.

Game: GTA VI PPSA38500, app 01.002.001. Addresses are runtime addresses, with the eboot loaded at 0x400000, as in
`make_xml.py`; the ELF's virtual address is 0x400000 lower. Pointers into the heap (0x10xxxxxxxx) change at every
launch. Claims marked [INFERENCE] are not proven.

## Adding an entry

When a patch goes into `make_xml.py`, add a section here with:

- **Symptom:** the owner's own words (and a slow-motion description if there is one).
- **Evidence:** what was read live or found in the code, how often it held (for example 4 of 4 events, 0 of 87
  baseline samples), and what it rules out.
- **Patch:** sites, bytes, any cave in the text padding, and the risk (what else the change touches).
- **Ruled out:** each dead end, with the evidence that closed it.
- **Status:** tested on the console or not, and the loader line that shows it applied.

Add addresses that other work can reuse to [What the game holds where](#what-the-game-holds-where).

## blink-off: no camera-cut blink (c111u)

**Symptom.** Owner, 2026-12-06: taking the phone out in first person "blacks out for a second". In slow motion: "a
black swipe down from top left to bottom right in a couple frames, then fades in with a brief blur effect and
exposure settles". In plain GTA the same blink covers the switch from third to first person when the phone comes out.

**Evidence** (light ps5debug reads around phone raises, 2026-12-06):

- **The raise is a camera cut.** The rendered camera frame's flags byte, 0xdc26a14, read 0x44 for one frame about
  0.35 s into a raise and 0 otherwise. With about 5 samples a second it showed in 2 of 5 raises. 85 places in the
  game test it with `& 0xc`; GTA V's camera frame had cut-position and cut-orientation bits in that position
  [INFERENCE].
- **An animated post effect plays on every raise.** The AnimPostFX manager's active list has three heads in its
  page (0xdc26bd8, 0xdc26ce0, 0xdc26df8). When idle, each points into that page (0xdc26be0 and 0xdc26ad0) or at one
  idle node. From 0.4 to 0.6 s into a raise they pointed at an instance node from the manager's pool (one launch:
  0x101a017310). The node's first qword points at entry 600 of the effect array, and the manager's hash map gives
  that entry the hash **0xb3bb5c45** (3 layers). This held in 4 of 4 raises and in 0 of 87 baseline samples.
- **Seven places play it.** Five calls to the play function: 0x2077df3, 0x32cdf96 (its default hash, replaced by a
  nonzero `[rax + 0x8c]`), 0x436f271, 0x5fa42b2 and 0x8280124. Two tail jumps: 0x7eced91 and 0x7ecee63. 0x436f271
  and 0x5fa42b2 look up an entity by handle, test bit 0x40 of `[entity + 0x572]` (the player [INFERENCE]), then play
  it with flags 0x11 and 400 ms. Which of the seven the phone takes is not known.

**Patch** (`make_xml.py` `blink_off`, id `blink-off`, VR set, menu VR patches > Clear picture):

- 0x16fc140, the play function's first 6 bytes (`push rbp; mov rbp, rsp; push r15`), becomes `jmp 0x9369f00; nop`.
- At 0x9369f00, 20 bytes in the text padding: `cmp edi, 0xb3bb5c45; je ret`, then the three moved instructions and
  `jmp 0x16fc146`, then `ret`.
- **Play returns nothing.** Its own early out returns with rax holding the stack canary, so no caller uses rax.
- **The cave's place.** 0x9369f00 was in the largest free stretch of the console's live padding (0x9369b7d..0x936a000).
  The loader counts the lines of patches it writes at launch as taken, so its moving frame-generation pieces keep
  off it (`native/one/cave_layout.h`).
- **Risk.** No path plays this effect any more: every first-person camera cut that uses it loses the wipe and the
  blur. The exposure still settles after the cut. The post-FX code tests the same cut flags (0x68bbcb9) and zeroes
  the float at 0xc30f0c0 on a cut; that is where eye adaptation restarts [INFERENCE].

**Ruled out:**

- **The phone's view-mode switch events** (c111l `phone-blink-off`, removed in c111q). The immediates "phonecamera"
  (joaat 0xf1f1044c) at 0x4fbe6e1 and "phoneselfie" (0xbb035e8a) at 0x4fbe6f4 were zeroed: the loader applied them,
  and the blink stayed. That block is the view-mode controller's `cameramodechange`, sent only when the on-foot view
  word changes between first and third person, which never happens in first-person VR. Live, its event word
  (0xe0d90f0) kept the first-person event through three raises, and the view word stayed 2.
- **The camManager's switch fade.** Its behaviour word 0xe0d9134 (0, "fade" 0x6e9c2bb6, stop 0xcd2c2f6a) stayed 0.
  No word in 0xe0d0000..0xe0e8000 moved during a raise and came back (3 raises, about 10 samples a second).
- **GTA V's first-person push-in, "CamPushInNeutral"** (joaat 0x15b714f1; c111s `pushin-off`, removed in c111t). The
  first-person camera stops it (0x6b5debc) and plays it (0x6b5ded7) when bit 0x20 of `[camera + 0x348]` is set.
  Skipping the play changed nothing: the hash is not among GTA VI's 642 registered effects.
- **Our VR window.** The VR log showed no paused or menu window during any raise.
- **Blink-like names.** joaat of blink, eyeblink, phoneblink, fp_blink, camtransition and about 60 others is not in
  the effect hash map. The effect's real name is not known.

**Status:** untested on the console when committed. At launch the loader logs
`game patches: No camera-cut blink (2 sites): applied`.

## What the game holds where

Learned while finding the patches above; runtime addresses, 01.002.001.

| Address | What | Notes |
|---|---|---|
| 0xdc269c0 | first-person field of view, degrees tall (float) | 81 at the owner's setting; the phone eases it to 70 over ~0.5 s; aiming takes it to the aim float; vehicles at least 74.3; sprinting up to 88 |
| 0xdc26a14 | the rendered camera frame's flags | bits 0x4 / 0x8 tested as `& 0xc` at 85 sites (camera cut); 0x44 for a frame on a phone raise |
| 0xebc7ff8 | pointer to the view controller | `[ptr + 0x98]`: 2 first person, 0 third person, and 0 while aiming down the sights |
| 0xebc5fbc / 0xebc5fc0 / 0xebc5fc4 | the First person FOV patch's words: aim float, aim zoom, unzoomed field of view | `vr.inc` `VR_VA_FOV_AIM` and its neighbours |
| 0xb30a4a8 | GTA's phone state byte | 3 while the phone is up; 1 for a few seconds after a put-away; also 3 in some menus and wheels with the view at 81, so pair it with the view at 70 |
| 0xdc26a88 | AnimPostFX: pointer to the effect array | 0x282 entries of 0x30 bytes. `+0` points to a 336-byte object per effect, in one contiguous pool; `+8` u32 is the layer count. The (hash, index) pairs of the hash map follow the entries |
| 0xdc26a90 | AnimPostFX: entry count | 0x282 (642) |
| 0xdc26bd8, 0xdc26ce0, 0xdc26df8 | AnimPostFX: active list heads | point at a pool instance node while an effect plays; the node's first qword is its effect's entry |
| 0xdc26ac8 | AnimPostFX: a u32 counter | thought to count play and stop commands; it did not move during phone raises or aiming, so it is no use as a trigger |
| 0x16fc140 / 0x16ff130 | AnimPostFX play / stop | play: edi = effect hash, esi = flags (0x11, 2), edx = duration in ms, ecx = 0, xmm0 = a float. 104 call sites, most with the hash from data |
| 0x583150 | called after `cmp [reg], <effect hash>` | a check that an effect is playing [INFERENCE] |
| 0xe0d9134 | camManager switch behaviour | 0 / "fade" 0x6e9c2bb6 / 0xcd2c2f6a; tested at 0x146db41 and 0xb9a301 |

**Telling events apart in a live trace.** Use the field-of-view global and the phone byte:

- **A phone raise** eases 81 → 70 over ~0.5 s, and the byte goes 3 at its end.
- **An L2 release** jumps straight to 70 and widens back over ~0.8 s.
- **Sitting in a vehicle** holds 74.3.
- **Walking** dips about a degree.

## How the findings were made

- **Read lightly.** Large reads stall the game: 68 MB sweeps froze it and switched the VR window to paused.
  - **Poll a few bytes** about 30 times a second (the field of view, the phone byte).
  - **Read bigger blocks only around the event:** for 3 s after an onset, plus a baseline every 2–3 s.
  - **Save after each event**, so a run can be analysed while it continues.
- **A transient diff.** For each event, take the words that changed between the sample before it and the samples
  during it, and that were back afterwards. Drop words that also change between baseline samples, and keep what
  holds in every event. One-frame flags need a faster rate or several events.
- **Follow pointers back to tables.** A word that moves is often a list head. Read the node, and match its pointers
  against known arrays: the node above pointed into the effect array, and the effect's hash came from the manager's
  own hash map.
- **In the code.** Find the call sites of a function (`e8` rel32 to it), the RIP-relative references to a global,
  and the immediates of a hash, then disassemble around each one. Names are joaat hashes: test names against
  immediates and registered tables, and expect GTA V's names to be missing.
- **Text padding for caves.** Map the live padding (0x9369300..0x936c000) before choosing a cave: on this console
  the loader's own pieces already fill 0x9369300..0x9369b7d.
