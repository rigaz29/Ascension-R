# Are there shadow casters to leave out? (2027-01-01)

Shadows are dear where many characters fight, and the plan was to leave out the casters nobody sees. Measured first,
with temporary probes (an occlusion and a pipeline statistics query around every draw into a shadow map, the setting
switched every 1.25 s in one run and the turns paired, the main thread's stack sampled). Nothing was changed.

## What shadows cost

| scene | all shadows off |
|---|---|
| the first level's fight | +31% ±5 |
| the arena, four enemies | +9% ±2 |
| swimming after the Grotto, ~91 fps | +1% ±6 |

In the fight a frame goes from 24.0 to 19.3 ms. The main thread's own work is the same with and without them. It
waits less: 3.4 ms less at the frame's end for the SPU jobs (the SPUs have ~16 ms less of EDGE's work a frame), and
the 1.8 ms it waits inside the shadow pass (`func_00380524`) are gone.

## What the draws are

About 325 draws and 0.5 M indexes a frame go into the shadow maps, in the fight and in the arena.

| | fight | arena |
|---|---|---|
| outside the map | 1% | 1% |
| inside, no pixel written | 4-5% | 10-14% |
| 1 to 16 pixels | 11-15% | 29-31% |

- **The title culls well.** What is not in a light's view is not there.
- **The SPU cannot tell.** A position-only job carries the main camera's matrices; the light's are in the vertex
  program alone. What is small in the map can only be left out on the main thread, in `func_00380524`'s 19 KB.
- **No work is done twice.** 7% of the position-only jobs have the same inputs as another of the same frame, and their
  results are kept already (`spu_edge_memo.c`). Such a job costs 15 us, from its start to the next one's.

## The three maps

`fxNewShadows` writes 6 x 5 floats at `0x982F08` every frame, which `func_00380524` copies to its stack (+0x7A8, by
`func_00376A88`). The second five are the depth each map covers: 5, 20 and 100 from the camera on, then 0, 0. They grow
as the lens narrows. 0 ends the list: a map whose depth is made 0 after the copy (at `0x382738`) is not made.

| maps left out | fight | arena |
|---|---|---|
| the farthest | +3% ±5 | +8% ±4 |
| the two farthest | +16% ±5 | |

So leaving out the casters of 16 pixels or fewer, a part of those maps, would bring a few percent at most, for a change
in the heart of the shadow pass. Not done. A shadow distance setting would be easy by the hook above, and costs the
shadows from 5 or 25 on. How that looks was not judged.

## On the way: motion blur

With the title's motion blur on, the fight has ~146 skinned velocity jobs a frame at 65 us each, 8.6 ms of SPU time, four
times what a position-only job takes: the one kind of job still done whole on the SPU
([the note on velocity jobs](2026-11-11-edge-velocity.md)). Motion blur off altogether: +6% ±1.3.
