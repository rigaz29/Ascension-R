# Button icons of the device in use (2026-12-23)

## Goal

The game shows PlayStation buttons only. Since 0.3.0 an optional mod put A, B, X, Y and View in place of five of its
pictures; the shoulder buttons, the sticks, Start and the quick time events stayed PlayStation's (issues #21, #58,
#60). Wanted: every button picture, for Xbox's, Nintendo's and the keyboard, following what is played with while the
game runs, without a mod.

## What the game draws

A scan of every archive (disc and updates to 1.12) for textures of button art: 33 textures, in `R_UI`, `R_UI_SP`,
`R_PERM`, `SHELL`, `R_UI_MP` and `R_UI_LOBBYNEW`, the same ids in all of them. They are listed in
`port/button_icons.cpp`: the face buttons in colour, in gold (a full meter) and dark (an empty one), the shoulder
buttons and stick presses in white and in orange (quick time events), Select, Start, the sticks, the D-pad, the
controller of the controls screen, and a strip of four stones for the timed quick time events. The buttons in texts
(`[SquareButton]` and the like) are drawn with the same textures.

**The stones.** One mesh (`csbuttons`, `MG_5D246DDE` in `R_UI`) maps to the strip's first cell, and an animation moves
the texture by a quarter for each button. The game places the prompt by the button's place on the controller and turns it
with that: Circle as it is, Triangle a quarter to the left (its picture lies on its side in the texture), Cross a
quarter to the right, Square mirrored. Letters have to be drawn against that. A first guess of one quarter turn for all four gave a
lying X; the four were then seen one by one in the game with letters that show a mirroring (F, L, J, Space). The chapter 1
fight asks for Square alone, so for the test the name of the prompt it looks up was changed in the game's memory.

## How it works

- `port/button_icons.cpp` draws the three sets at start with GDI+, on a thread of its own (about 0.1 s), at twice the
  game's size. No picture file is in the tree. The keyboard's come from the player's own `[keyboard]` keys, the first of
  each line, so they cannot be made ahead.
- `cellPad.c` (fork) keeps `ps3_pad_kind()`: Xbox, PlayStation, Nintendo or keyboard, by the last *new* press or stick
  push past half its way. What is held does not count, so a drifting stick does not take the icons from the keyboard.
  XInput's controllers are Xbox ones; SDL3 says what the others are.
- The texture hooks (fork, `rsx_tex_replace.h`) got two more. `state(id)`: a number for the answer a texture has now; the
  backend keeps it with the slot and asks for the picture again when it changes, looking only after
  `rsx_tex_pictures_ready()`. `size(w, h)`: with no mod and no dump, only textures of the icons' five sizes are named
  (hashed) at all, so the default costs nothing on the others.
- A mod's picture of a button wins. The old mod Xbox button icons is skipped, by its name and author: left in a player's mods
  folder it would keep A, B, X and Y whatever is played with.

## Kept as the game's

- The sticks and the D-pad on every controller: there is no maker's letter on them. One D-pad picture is turned for all
  four directions, so with the keyboard it can only be right as an arrow key; on other keys (1 to 4 by default) it stays the
  D-pad.
- The outline of the controller on the controls screen: only its four letters change.

## Verification

- In the game, `GOWA_BUTTON_ICONS=cycle` (each set for 4 s): title, profiles, options, pause, items, controls screen,
  tutorial texts, and the stones in chapter 1's fight. Each set changed in place on the screen it was on.
- `tests/test_textures.py`: the sets by setting and by device, sizes, a mod's picture over an icon, the old mod left out;
  the fork's `test_pad_kind.c` for the device in use.
- **Not tested:** a real DualShock, DualSense or Switch controller (SDL's type was given by the test); the multiplayer
  screens, whose textures have the same ids; the gold, dark and orange ones in the game.
