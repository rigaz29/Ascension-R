# Kratos dies in the Sparta house cinematic (2026-12-25)

Issues #101 and #78: at the end of The Fury Citadel the mirror cinematic (`FURY300IGC`) breaks off after some 10 s with
"You are dead". It depends on chance: seen with the frame rate Unlocked and with the 60 fps cap, on the EU disc too.

## Cause

At the scene's start the title puts Kratos, unseen, in a move that holds him where he is: a clip without gravity. The
move before it, opening the door, fades out for 0.2 s of game time. The level he came from is unloaded a few frames
later, and func_000A28C0 has each player let go of it:

- func_002A7F6C(move state, level) drops the animation tracks whose data is the level's, and answers 0 when there were
  any;
- on 0, func_00164984 stops all the player's animations and func_00250EA0 resets the move.

With the door's tracks gone by then the hold stays. When they are still fading (weight 0.6 in the round measured) the
hold is stopped with them. The next frame has the standing move, with gravity, and the floor went with the level: he
slides, then falls out of the world while the scene plays.

The scene's first round after a start mostly survives, as its frames are long. With the title's clock at half speed,
which halves the game time before the unload, nearly every round fell.

## Fix

`port/level_unload.cpp`, a hook on both sides of the call in func_000A28C0: when every track that was fading in is
still there after the level's have been dropped, the new move doesn't need the level, and the answer becomes 1, as with
the blend over. The level's tracks go as before. The log says `[level] a level went while the player ...`.
`GOWA_KEEP_MOVE=0` turns it off.

## Checked

The scene again and again from the door, rounds that end in the fall, EU disc:

| | the title's clock | falls | rounds the fix changed |
|---|---|---|---|
| 60 fps cap, `GOWA_KEEP_MOVE=0` | 0.5 | 2 of 2 | |
| 60 fps cap | 0.5 and 1 | 0 of 6 | 3 |
| Unlocked | 0.5 and 1 | 0 of 6 | 5 |

After a round the fix changed the cinematic went on for the 75 s watched. Not measured: the 30 fps cap, the US disc,
and a round it changes at another level's end.
