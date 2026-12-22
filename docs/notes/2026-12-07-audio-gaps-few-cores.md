# The sound cutting out in fights on CPUs with few cores

**Correction, 2026-12-22:** the gap counter used here left out every gap longer than 4 blocks, which most were. See
`2026-12-22-audio-ring-dry.md`.

Reports: #35, #50, #54, #55, #56 (and #9's newer one): the sound cuts out in heavy fights, mostly on four-core or
older CPUs (i7-4790, Ryzen 5 4600H). Here, on an i5-12400F (6 cores, 12 threads), the parasites' fight replay
(build/probes/fight.pad on its start saves) never had a gap.

## A smaller CPU on this one

`build/audio/fight_run.py` holds the process to some logical processors from its start (affinity) and counts the
audio's gaps: blocks read all zero inside sound, which the title had not filled in time and which play as silence.
One run each, gap blocks over the fight (t = 60-115 s):

| logical processors | gap blocks |
|---|---|
| all 12 | 0 |
| 4 cores, 8 threads | 0 |
| 4 cores, 4 threads | 23, then 5 |
| 3 cores, 3 threads | 23 |
| 2 cores, 4 threads | 15 |

## What the audio's work was doing at each gap

Normal logs counted no gaps at all (only `AUDIO_RATE=1` did). Now every log does: at a gap's first silent block,
what the title's audio workload (SPURS workload 7, `AUDIO_SPU_WID`) is doing: a worker runs it, it is asked for and
no worker has it, or nothing asks for it (the PPU side that kicks it is late). An `[audio]` line every 5 s with any,
and the problem report's session summary shows the totals.

At 4 cores, 4 threads, most gaps came while a worker was running the audio's work, for 30-57 ms (a run takes about
1 ms). Its worker and the game's audio threads at the highest priority instead of above normal changed nothing
(3 runs each: 22 gaps, 46 blocks against 22, 38).

## The cause: the lock-line lock spun on Windows

Every SPU atomic and every PPU store into a reserved line takes a lock-line stripe (about 750,000 times a second,
one in five held). On Windows it was a spinlock that yielded every 4096 pauses and never slept. With more busy
threads than cores its owner is preempted while holding it, and the waiters keep the cores it needs: the audio's
worker sat in one run for tens of milliseconds, and a higher priority only spun harder. The pthread path already
parked after ~20 us.

Now the Windows path parks too: some 2,000 pauses, then `WaitOnAddress` until the stripe is released; the release
wakes a sleeper only when one has said it waits. `SPU_LL_PARK=0` keeps the old spin.

| 4 cores, 4 threads, 3 runs each | gaps | gap blocks | at a run of 30+ ms |
|---|---|---|---|
| spin | 14 | 30 | 9 (35-57 ms) |
| park | 3 | 6 | 0 |

The whole CPU, the fight, 2 runs each: park 44.66 flips/s, spin 44.49 (noise).

Left: a few gaps where the audio's work waits for a worker, or the PPU side is late. Players' logs will now say
which.
