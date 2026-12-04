# TODO

## Make scoped weapons work in VR

Built, not yet tried on the console with a scope (2026-12-11): the First person FOV patch's call goes through a wrapper
(`make_xml.py` `fov_vr70`, 0x936bc00). While aiming in first person (the payload writes the Aim field of view to
0xebc5fbc) it raises the game's field of view to that, except under 15° (taken for a scope), which the headset shows
flat and magnified (`vr.inc` `VR_SCOPE_FOV_DEG`, `ps5-fg-vr-scope-off`). Measured live: GTA's first-person aiming
zooms to 21.1° (view state 2) or 50.8° (view state 0); the view state reads 0 while aiming as in third person, so the
payload takes the view from before L2 was pressed.

To do:

- On the console: a scoped weapon in first person - the `scope:` log line (the game's field of view), magnified, flat.
  If a scope's value is over 15° it is taken for iron sights (raised to the Aim field of view): move the threshold.
- Check the scope's overlay (the 2D ring and reticle on the HUD layer) in the headset.
- The shot that "snaps down a few degrees" on firing (owner 2026-12-11, SMOOTH aim): the aim mode flipped to third
  person's while aiming (the view state 0) until this build - recheck.

## Fly like Superman (hidden from the menu)

The Spawn vehicles page no longer shows the **Fly like Superman** row (`IT_FLY`, `menu_draw.h`). The code stays in
`native/m3b3/menu.inc` (`fly_step`, the `FLY_VA_*` addresses) and is off at every start, so without the row it never
runs. To bring it back, add `IT_FLY` to the `SPAWN[]` page list in `menu_draw.h` `md_build_pages`.

Why it is hidden:

- After about a second of flying the left stick locks: the game puts the player into its fall state and keeps the
  falling animation running while we hold the position.
- Holding the player with the game's freeze function, called from the pad-read thread, crashed the game at once (c34,
  reverted). Per ScriptHook VI that function (`0x6B721A0`) is probably not `FREEZE_ENTITY_POSITION` at all; theirs is
  at `0x6B641E0`.

What revisiting needs:

- A read-only memory pass while hovering, to find the fall state the game sets, so it can be cleared or held.
- Any engine call that touches physics registration must run on a game script thread, not on the pad-read thread.
  The wildlife-spawning research (a hook inside `PLAYER_PED_ID`, as the Leonida menu does) would provide such a place.
