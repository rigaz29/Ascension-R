# Late audio blocks: waiting for them, and the audio worker in MMCSS

**Correction, 2026-12-22:** the gap counter used here left out every gap longer than 4 blocks, which most were. See
`2026-12-22-audio-ring-dry.md`.

Asked for in #85: a higher priority for the audio's work and a larger ring when the CPU is busy. The mixing thread
already runs at TIME_CRITICAL in MMCSS "Pro Audio" (`cellAudio.c`), and the title's audio workload (SPURS workload
7) already has a worker of its own at above-normal priority (Steady audio, `SPURS_LANE=7:5`,
`SPURS_BOOST_WID=7`). A gap is a block the title had not filled when the mixer took it; the device queue alone only
covers the mixer being late, not the title.

## What changed

- **A late block is waited for** (`AUDIO_LATE_WAIT`, on by default). When the block before had sound and the one
  due is all zero, the mixer waits for it in 0.5 ms steps while the device queue keeps more than the engine's period
  and a millisecond. The clock then takes the next block at once, so the rate stays the same. The start of a real
  silence costs one wait of a few milliseconds.
- **The queue grows when that is not enough.** A gap, or a wait that used more than half of the queue's room, raises
  the queue a block (5.33 ms), up to `AUDIO_PACE_MAX_MS` (31 by default). 10 s with neither lowers it a block, back to
  15 ms. A fixed 30 ms put impacts audibly behind the picture (#31).
- **The audio worker in MMCSS "Audio"** (`SPURS_BOOST_MMCSS=1`, off by default): the Steady audio lane worker joins
  MMCSS, above every normal thread and below the mixer's "Pro Audio".
- The `[audio]` line (every 5 s with gaps, underruns or waits) now gives the waits, how many blocks came in them,
  the longest wait and the queue.

## Measured

`build/audio/ab.py`, the parasites' fight replay, 2 runs each, interleaved:

| CPU mask | base | late wait | MMCSS |
|---|---|---|---|
| 3 cores, 3 threads | 9 gaps, 13 blocks | 3 gaps, 7 blocks (25 waits, 3 came) | 2 gaps, 2 blocks |
| 2 cores, 4 threads | 1 gap, 3 blocks | 0 | 0 |

Since the lock-line parking (2026-12-07) gaps are rare on this PC even with few cores, so both are within noise
here. The wait costs nothing measurable (it sleeps) and only acts on an empty block after sound, so it is on. MMCSS
changes how Windows schedules a thread at real-time priority on every player's PC with no clear gain here, so it
stays an option until a player's logs show "running" gaps it would fix.
