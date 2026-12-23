# The photo camera, and when the player is playing (2026-12-23)

Asked for in #79. **Photo camera** in the launcher's Graphics tab (`graphics.photo_camera`, off; `GOWA_PHOTO_CAMERA=1`)
stops the world in play and hands the pad to a camera that flies. On the way, the field of view setting turned out to
do nothing in many rooms, which is fixed with it.

## When the player is playing

Until now play was when the title's camera controller (`func_00314780`) had run in the last 0.15 s (note 2026-11-25). A
sampler of the camera's state object and of Kratos, twice a second, says otherwise:

| | the camera's state | the controller | Kratos `+0x254` |
|---|---|---|---|
| title menu | `AnimatedState` | not run | there is no Kratos |
| new game's opening, in-engine | `DynamicState`, then `CombatState` | not run | `0x009BC3C4` |
| Heca, the first corridor | `DynamicState` | ~40 a second | 0 |
| Heca, past the first door | `AnimatedState` | not run | 0 |
| the hallway of chapter 2 | `AnimatedState` | not run | 0 |
| chapter 12, before the Fury | `DynamicState` | ~40 a second | 0 |

A room can have a camera of its own on rails, and there the controller does nothing while the player walks about: the
field of view stayed the game's. What tells a cinematic is Kratos: `+0x254` of the creature points at a list's head
(`0x009BC3C4`) while something else than the player drives him. `gowa_in_play` (`port/ultrawide.cpp`) is: there is a
Kratos, and that word is 0 or the controller ran just now. The field of view eases in and out by it.

## The camera

`func_003B0F60` works a camera out: it copies its place from its lens into the world matrix (`+0x150`, rows right, up,
back and position) and the inverse into the view (`+0x10`), then makes the rest of them: the frustum, what is culled,
what the shadows are fitted to. `gowa_photo_place` at `0x003B11BC` writes both in between, for the cameras that share the
play camera's lens, so everything after follows. Earlier than that (`0x003B05A4`, where the field of view is) it is
written over. The angle is multiplied there for the zoom.

## The world stopped

`func_002D0258` works out the frame's step once a frame (`0x009424A4`, seconds) and multiplies it by the title's time
scale (`0x0083B474`) and by the scale of each of four time groups (`0x0083B478`) into their steps (`0x009424AC`).
`gowa_photo_step` at `0x002D055C`, between the two, puts 0 in the time scale each frame while the camera is out, and the
title's own back after.

Tried first: a frame's step of a microsecond. The world stops as well, but the picture breaks up into dark noise, moving
or not: some effects go by the frame's own step.

## The pad

`ps3_pad_set_filter` (runtime, `cellPad.c`) shows each report of the first pad to the port before the title has it; when
the port keeps it, the title gets a pad at rest, as it does under a system dialog. What is still held on the way out is
kept until it is let go, so Circle does not end in an evade.

## Not in the menus

The pause and items menus stop the world by another way: `0x0097602C` is 1 behind them, the only plain word of the
title's data that is 1 there and 0 in play and that half a hundred functions look at. The camera does not start while it
is set, or goes back.

## Checked

- Heca's first corridor and the hallway of chapter 2: in, forward, nearer, sideways and turned, zoom, roll, down, out.
  While it is out the four time groups' steps are 0, two pictures 0.6 s apart are the same, and Kratos stays where he
  is; after it he walks as before.
- R3 held in the items menu and in the new game's opening: nothing happens, the menu and the cinematic go on.
- The field of view at 130%: 1.30 in the hallway, where it did nothing before, and 1.00 in the opening.

## Not checked

- F8 (the runs hold R3 through the test pad), the Aegaeon fight, frame rates past 60 and frame generation.
- Sound does not stop with the world.
- No collision: the camera goes into walls and characters, and a camera like it for playing, behind Kratos, needs that
  first.
