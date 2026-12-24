# A core of its own for the audio's SPU work (2026-12-24)

Issue #83: on an i7-4790 (4 cores, 8 threads) 0.5.0 sounds much better, but its reports still count many short
silences: 17,200 gaps, 20,005 blocks, in some 35 minutes of chapter 1, up to half of the blocks in the worst 5 s. At 99%
of them the audio's SPU work (workload 7) was running, up to 74 ms late. The device never ran dry.

## Cause

The title mixes its audio in one SPU job after the other, on one SPU (maximum contention 1), so it cannot be spread over
more threads. In the parasites' fight it takes 30-48% of a core on an i5-12400F. Steady audio gives it a host thread of
its own at above-normal priority, but that keeps other threads off its logical processor only: the core's second one is
as busy as the rest, and the two share the core.

Reproduced with the fight's replay, the process kept to 4 cores / 8 threads through CPU sets from 78 s on, and workload 7
made to take twice its time (`SPURS_WID_SLOW=7:100`) for the slower CPU. One run each unless noted:

| | gaps | silent blocks | flips/s at the end |
|---|---|---|---|
| 8 threads, workload 7 at its own speed | 0 | 0 | |
| twice its time, before | 173-215 (3 runs) | 250-333 | 29-31 |
| twice its time, the core's second thread kept free | 201-210 (2 runs) | 256-293 | no clear change |
| twice its time, a core for the audio alone | 0-26 (2 runs) | 0-28 | 27 |

## Change

`SPURS_LANE_CORE` (fork, `libs/spurs/cellSpurs.c`; the port sets 1): from the third gap in 2 s with the audio's work
running, its worker gets one core (`SetThreadSelectedCpuSets`) and the rest of the process the others
(`SetProcessDefaultCpuSets`). 120 s without such a gap (`SPURS_LANE_CORE_HOLD`) gives it back. `0`: never, `2`: from the
start. It takes 4 cores or more with two threads each; elsewhere nothing changes. It needs Steady audio on.

The same fight: 250 silent blocks without it, 4 and 3 with it (2 runs). A PC whose audio is on time never gets there and
loses nothing. While it is on, the frame rate is some 6-8% lower on 4 cores.

The log says `[audio] the audio's SPU work has a core to itself (2 of 8 threads)`, and `shares its core again` after.

## Which of the two it is (issue #103)

A Ryzen 5 4600H laptop on 0.5.0 (#103, "shrill sounds") has the same gaps, worse: 98% of them with the audio's work
running, up to 694 of 937 blocks silent in 5 s. A core of its own helps when the work shares one, not when the work is
more than a core does: with workload 7 slowed by 150-200% on all 12 threads here it ran 90-97% of the time, and hundreds
of blocks were lost with that core as without. The log could not tell the two apart. The `[audio]` line now ends its 5 s
with, for example, `its SPU work ran 97% of the time (CPU 97%), 7.5 ms a block of 5.3, on a core of its own`, and its
totals, which a problem report shows, with the heaviest 5 s:

- ran much more than its CPU: other threads take the processor;
- both near 100%: more than the core does, by itself or because the core's other thread is busy. On a core of its own,
  by itself;
- the time a block is the time run over the blocks that came, so lost blocks raise it.

At its own speed here: 8% and 0.4 ms in the calm of the fight's replay.

## Not done

- A real i7-4790: the slower CPU is imitated here, and how much slower the audio's work runs there is not known.
- The work itself is as dear as before. Its samples are spread over some 400 lifted functions, none above 5%. The
  largest cost of ours is loading its two job modules again and again: about 7% goes to comparing their code with what
  was lifted, and about 9% to copying (all transfers).
