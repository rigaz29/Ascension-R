# How long a finished frame waits for the display (2026-12-24)

Measured, nothing changed. The backend has two swap-chain buffers, `Present(1, 0)` with VSync, and no limit of its own on
the frames waiting for the display.

## How

A trial swap chain with `FRAME_LATENCY_WAITABLE_OBJECT` and a thread that waits on it: each release is Windows taking a
frame from the queue, so the time from the start of its `Present` to there is what the queue adds. (`GetFrameStatistics`
gives nothing for a window that DWM composes.) Such a swap chain does not hold `Present` back, so its queue can be longer
than the shipped one's; the shipped one was compared by the time from the submission to the GPU's fence, as the GPU
waits for a buffer that is still queued. "One frame" is the trial with the render thread held until its frame is taken.
A replayed fight in a window on a 120 Hz display, RX 6700 XT; 60 Hz is a sync interval of 2 there. Medians.

| | trial, 3 frames | one frame |
|---|---|---|
| 60 fps at 120 Hz | 4 to 7 ms, 19 for one stretch of 5 s | 3 to 11 ms |
| 60 fps at 60 Hz | 10 to 32 ms, drifting | 10 to 14 ms |
| Unlocked, 120 fps at 120 Hz | 29 ms | 6 ms |

The shipped swap chain at 120 fps: `Present` blocks 4 ms and the GPU gets its buffer 10 ms after the submission (the
trial: 0 and 14), so its queue is some 4 to 8 ms shorter than the trial's 29. At 60 Hz it is held as the trial is: 15 to
21 ms to the fence, 0 with one frame.

## What it says

- 60 fps on a display of 120 Hz or more has nothing to win.
- 60 fps on a 60 Hz display wins 0 to one refresh (17 ms), by where the title's beat stands against the display's.
- As many frames a second as the display shows wins about two refreshes: some 15 ms at 120 Hz.
- Holding the render thread, which also drains the title's command stream, is not the way to do it: all three
  long runs with it had a stretch of 5 s at 51 to 53 fps, none without it. The wait has to go where the drain goes on.

Not measured: the whole way from the controller to the picture, borderless fullscreen (which DWM may not compose),
other GPUs.
