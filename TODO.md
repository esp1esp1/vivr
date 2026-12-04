# TODO

## Make scoped weapons work in VR

Weapons with a scope (sniper rifles and other scoped guns) are not usable in the headset yet. To do: find out what
the scope view does in VR (the zoomed scope camera, its overlay, aiming with head tracking) and make aiming through
it work.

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
