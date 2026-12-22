# Audio: a late block cost a whole turn of the ring

#95: sound that distorts and cuts out in fights, on two laptops (i7-10750H, Ryzen AI 7 445). A report from the second
counted 0 gaps in its fights, with up to 475 of 937 blocks per 5 s late.

## What happened

The title's port is a ring of 8 blocks of 5.33 ms, and it normally writes 5-7 blocks ahead of the mixer. When the mixer
caught up with it, by a millisecond or by thirty, the mixer passed over the block due and published the next read index.
That index is then the title's own write position, which the title takes for a full ring: it wrote nothing until the
index had gone on. What came out was mostly 8 blocks of silence (43 ms) each time, with a click at both ends.

`AUDIO_GAP_MAX` was 4: longer runs of silent blocks were taken for silence the title meant, so these gaps were not
counted. **The gap counts in the notes and reports before this one are too low**, "0 gaps" included
(`2026-12-07-audio-gaps-few-cores.md`, `2026-12-15-audio-late-blocks.md`). It is 10 now.

## The change (`AUDIO_HOLD=16`, set by the port; ps3recomp's default stays 0)

- The read index is not published past the last block written, so the title always sees room and writes.
- A block still missing after the wait holds the ring. The first block held is the last one backwards, fading out; the
  others are silent; the sound fades back in over 64 frames.
- When the title starts again a few blocks ahead, the ones it left out are skipped.
- After 16 blocks (85 ms) the ring goes on as before, for a title that has stopped writing.
- A block read is cleared to -0.0 instead of 0, to tell "not written" from silence the title wrote.

`libs/audio/tests/test_audio_hold.c` in ps3recomp covers these without a device.

## Measured

The parasites' fight replay, from the recorded output. The game is limited to 3 logical processors from 78 s on: limited
from its start, the replay loses its place while loading and the fight never happens. This is
an i5-12400F, not one of the laptops.

| Run | Silences | Silence in all | Longest | Clicks |
|---|---|---|---|---|
| 3 processors, before | 72 / 79 | 4,310 / 4,624 ms | 85 / 85 ms | 88 / 96 |
| 3 processors, after | 4 / 5 / 13 | 38 / 80 / 214 ms | 16 / 43 / 32 ms | 0 / 0 / 0 |
| 4 processors from the start, before | 7 | 315 ms | 85 ms | 8 |
| 4 processors from the start, after | 4 | 91 ms | 53 ms | 0 |
| all 12, before | 0 | 0 | - | 0 |
| all 12, after | 0 | 0 | - | 0 |

One figure for each run; the third after the change, and the one on all 12, are of the finished build. With 4
processors from the start the replay lost its place in the run after, so those two rows do not compare the same scene.

Ruled out on the way: blocks read half written (0 of 179 late ones grew afterwards), samples over 1.0 (none), notify
events dropped (none).

## Not known

Why the title's audio is late that often on those laptops. At most gaps its SPU work had not been asked for yet, so the
delay is on the PPU side. This change makes lateness cost what it lasts; it does not make the title earlier.
