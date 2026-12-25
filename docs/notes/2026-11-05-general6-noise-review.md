# General6's noise: review

Written 2026-11-05, branch `edge`, at port `6bfc470`. The question: General6 (w2) is now the largest
workload after EDGE, and the largest of all in the fight, and it has no native code. Its noise
subroutine is about half of it at the gate. Should that become native code? The measurements below
came from a temporary hook.

**Since then:** option A is in, on by default: `native/spu_g6_noise.c`, `GOWA_G6_NOISE` (0 off, the
default in a replay and a capture; 2 the check). Replay of `logs/jobcap6` in each mode, state compare:
0 differences. The gate with it, two runs: 25.36 flips/s.

**And since then, 2026-11-06:** the pixel loop runs one pass in 16: see [the cells](#the-cells).

**2026-12-25:** option B after all: levels like the Grotto do set the scale, and the noise is
[native code](2026-12-25-general6-noise-native.md) now.

**The result:** no native code is needed. In the levels the game sets the noise's scale to zero, so
every call computes the noise at (0, 0, 0, 0) and gets 0. A test of the four arguments at the
routine's entry is the whole fix, and it is exact.

| temporary hook at `0x4930`, all arguments zero: return 0 | off | on | |
|---|---|---|---|
| the gate, three runs a side | 24.20 (24.38, 24.25, 24.15) | 25.63 (25.63, 25.57, 25.77) | +5.9% |
| the warm fight, two runs a side | 21.20 (21.73, 20.67) | 23.15 (23.35, 22.95) | +9.2% |
| General6, ms of worker time a frame, the gate | 64 | 32 | -50% |
| General6, the same, the fight | 89 | 51 | -43% |
| the SPU workers, the gate | 576% | 537% | |

Audio: no gaps in the four fight runs. All on runs above all off runs, in both scenes.

## What General6 is

Two job modules, two kinds of job.

| | share of General6's samples, gate | fight |
|---|---|---|
| `a67e549fa0ab`, jobs at `0x81E8`: the noise chain (`0x4930`, `0x4AB0`, `0x4E9C`, `0x4F00`) | 49% | 36% |
| the same module, the loop around it (`0x63B4`) | 7% | 5% |
| `1bdd67b54c3b`, jobs at `0xBF60`: `0x5C40`, `0x53E0`, `0xA588`, `0x4ED0`, ... | ~38% | ~50% |
| the runtime | ~6% | ~9% |

Its code is 91-94% lifted. It takes 155% of a core at the gate and 185-196% in the fight, where EDGE
now takes 155%.

## What a noise job does

- **Its output.** One job writes a tile of 128 x 16 pixels, RGBA F16: 16 rows of 1 KB, 16 KB apart. 16
  jobs make a band of 2048 x 16, and three bands, 256 KB apart (`0x72717580`-`0x727D7580`), take
  turns frame by frame. As an image it is a smooth colour gradient, row 0 of a band one colour. It
  looks like a sky or fog table; what reads it was not looked for.
- **Its input.** A 320-byte record at `0x72717410`, read and put back unchanged by every job: a 3x3
  rotation and a position (words 0-15), a drift that moves every frame (words 20-22), a scale (words
  28-30), and colours.
- **Its loop.** Four pixels a group: four calls of `0x4930` (four octaves, four arguments each, a
  pixel a lane) are summed, and each channel is clamp(sum x 0.5 x gain + base), then F16.
- **A call** is ~860 SPU instructions, ~0.9 µs lifted in the game. A job makes ~2,100 calls, and 16
  jobs a frame make ~35,000.

## What the probes found

1. **The output does not change.** Every 1 KB row a job put was compared with what it replaced. The
   gate: 100% the same, for minutes. The fight: 97%.
2. **The input does.** Words 20 and 22 of the record change every frame, in both scenes. In the fight
   the rotation and position change too, ~5 and ~12 times a second. So a key on the record, as for
   EDGE, would miss every frame.
3. **The noise has no effect.** Replay of the 40 General6 jobs in `logs/jobcap6`, with `0x4930`
   returning a constant:
   - 0: no PUT byte different (state mode), and in strict mode only 72-75 bytes of dead stack, all
     registers the same;
   - 0.25, -0.25, 1, 100: all 23 noise jobs differ, 3,840 bytes each.

   So the output does depend on the noise, and the noise it gets is 0.
4. **The noise is 0 because its arguments are.** All 176,640 values in that replay were 0, from
   arguments r3-r6 all zero.
5. **In the game.** `G6_FAST=2` ran the routine and checked it:
   - the gate: 56.7 M of 67.1 M calls had all arguments zero, the fight 81.7 M of 92.3 M;
   - every one of them returned 0;
   - the calls with other arguments all came in the main menu; from the level on, every call is
     zero.
6. **Why.** The record in the menu and in the level:

   | words | the menu | the gate |
   |---|---|---|
   | 28-30, the scale | 9.9, 5.1, 1.5 | 0, 0, 0 |
   | 31 | 0.295 | 0.05 |
   | 32-34 | 1, 0.221, 0.456 | 0.25, 0.1, 0.35 |

   The first level's record (`logs/jobcap6`) has the same zeros; the fight's was not printed, but
   its arguments are zero too. This looks like the game's own data: the level turns the noise off by
   its scale, and the job computes it anyway, so the PS3 would spend the same SPU time. That was not
   compared with the real thing.

## Why the earlier oracle saw less

Performance plan 2.21 made the noise free the same way and saw at most +3%, and wrote a native
routine off. Nothing was full then: EDGE took up what General6 gave back. Now the workers are.

## The options

| | what | gain | work | risk |
|---|---|---|---|---|
| A | a hook at `0x4930`: r3-r6 all zero, return 0 | as measured above | a few lines | low |
| B | the noise as native code | only where the scale is not zero: the main menu so far | days | medium: the float forms, ~860 instructions |
| C | keep the jobs' output, as for EDGE | none over A: the record changes every frame | days | medium |
| D | A, and leave the job's pixel loop out too when the record's other words repeat | up to ~7% of General6 more | days | medium |

**A is the recommendation.** B stays in reserve: a level that sets the scale would bring the cost
back, with nothing lost against today. The game's log could count such calls, to see whether any
level does.

**How A would be checked.**
- Replay: state mode, 0 differences; strict mode, the dead stack only (above).
- A check mode, `G6_FAST=2` as in the probe: the routine runs and its result is compared with 0.
- It is measured, not proved: the routine's code was read only in part. It floors the arguments and
  interpolates values from a table at LS `0x4680`; 138 M calls with zero arguments returned 0, and
  the check mode stays for what the two scenes do not show.
- `0x4930` is a function with its own frame: it returns r3 and restores r80 and up, so leaving it at
  its entry changes only r3.

## The cells

Option D as written was a key on the record's other words. Looking at the tiles first gave something better.

**A tile has 32 different pixels in 2,048.** Every captured row has two: a job's tile is 2 cells of 64 pixels
by 16 rows, and a band 32 cells. A job's arguments say so, in the object at 0x6CE0: the record at LS `0x8F00`,
the tile at `0x9040`, then 64, 32, 16, 2 and the column. A pass of `0x63B4` makes 4 pixels: three channels are
the cell's, in r127, and the fourth comes from a running sum per pixel, in the array at r125, which row 0
clears. The noise's arguments are the pass's position times 16 constants, r109-r124. With those zero, the
sums stay zero and a cell is one colour.

**A key would have missed.** Replay with each word of the record moved four ways, 23 jobs. At scale zero the
tile moves with words 9, 17, 28-34, 56-58 and 60-79, and with no others. Words 9 and 17 follow the camera, so
a key misses at each camera move, ~5-12 times a second in the fight, in each of the three bands.

**So nothing is kept.** At the loop's entry, with r109-r124 zero and the cell's sums zero, the pointers and
the count go to the last pass, and at the exit its 32 bytes go to the passes left out
(`gowa_g6_cell_63b4`, `gowa_g6_cell_6a90`; `GOWA_G6_CELL`, 0 off, 2 the check). Any other record runs the loop
as it was, the main menu's for one.

| checked | |
|---|---|
| the replay, `logs/jobcap6`, on and in the check | 0 differences, state compare |
| 2,300 random records, half with scale zero, on against off | every byte of the local store the same |
| the fight, the check: every pass runs and the cell is compared | 1.57 M cells, 0 wrong |
| the gate, the same | 1.05 M cells, 0 wrong |
| the gate's pictures, on against the check | the same to the eye, mean 63.65 and 63.70 |

| the fight, one run a side, one exe | the check | on |
|---|---|---|
| flips/s | 27.29 | 27.60 |
| General6, ms a flip | 52.3 | 49.3 |
| calls of `0xA588` a flip | 19,600 | 21,100 |
| General6 less 2 µs a call | 12.7 | 6.7 |

- -5.4 ms a flip, against -3 to -4 estimated. It takes noise calls from 1,920 a job to 120.
- The frames: at the 0.17% a millisecond that G gave, +0.9%. The one run a side has +1.1%, on the same level
  with 8% more work in it; one run is no measure of that.
- The replay's noise jobs: 162 µs a job less.
- One of the gate's runs froze at 30 s with the main thread at 100%, before the level: the start hang of
  `ab2-gate` and `nm2`, 7 runs in ~950, on builds without this. The run was repeated.

## What sets the frame after it

With the hook on, each part 25% slower, the gate, two runs each (`logs/edge-ana/g6p`, `lim1`, `lim2`):

| +25% on | flips/s | | with the render thread, mode 2 | |
|---|---|---|---|---|
| nothing | 25.66 | | 25.98 | |
| the main thread | 24.75 | -3.5% | 24.74 | -4.8% |
| EDGE | 24.54 | -4.4% | 24.97 | -3.9% |
| the frame clock thread | 22.16 | -13.6% | 25.56 | -1.6% |
| RenderJobs | 25.68 | 0 | | |
| RenJobSet | 25.78 | 0 | | |
| General6 | 25.63 | 0 | | |

- **The frame clock thread is not the limit yet.** A first reading of this table said it was. It is at
  92% of a core, ~36 ms a flip, so +25% puts it past full: 22.2 flips/s is 1 / (36 ms x 1.25). Taking
  its load away shows the rest: the render thread, mode 2, took the walk from 91% to 53%, and the frame
  rate did not follow (25.34 against 25.48, three runs a side, `logs/edge-ana/rt3`; the same spread).
- **What sets the frame is the chain through the main thread and EDGE:** 25% more of either costs
  4-5%, and 25% more of RenderJobs, RenJobSet or General6 costs nothing. The workers are ~79% busy.
- **The frame clock thread is close behind:** full near 27.7 flips/s, the next wall once the chain
  shortens. Mode 2 is on the fork branch `perf/render-thread-2` for then: the same code on the current
  fork, ten runs at the gate without a hang, off the main line while it gives nothing.
- A frame in the trace (`logs/edge-ana/ft1.ft`, ~37 ms; it slows the run, so its shape only): EDGE
  with runs open ~25 ms, 3.4 wide; RenJobSet ~6 ms and RenderJobs ~8 ms after it, 4-5 wide; General6
  beside the next EDGE list; the main thread ~27 ms of its own work.
- `D3D12_VSYNC=0`: 26.03 against 25.66, near the spread.
- **The fight is different:** the frame clock thread at 62%, the workers at 507% of 600%, the main
  thread at 94%. The main thread sets it there ([the review](2026-11-06-main-thread-review.md)).
- The `0xBF60` jobs are General6's other half, ~24 ms a frame at the gate, ~45 in the fight. Their
  output changes every frame, so nothing can be kept from it. They were not looked at further.
