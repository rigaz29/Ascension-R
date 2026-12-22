# What holds the fight back past 60: the RSX walk, and the wait for the GPU (2026-12-22)

i5-12400F (6 cores, 12 threads), RX 6700 XT, the parasites' fight replay, frame rate cap Unlocked, VSync off, 1280x720
window, the render thread on (mode 2). Mean flips/s over t=60-110 s, one number a run.

| Run | flips/s |
|---|---|
| as it is | 47.74, 47.60, 48.22 |
| the main thread's own work +25% (`GOWA_MAIN_SLOW`) | 47.31, 46.15 |
| the frame clock's own work +25% (`RSX_SLOW`) | 42.53, 45.96 |
| render thread off | 46.92 |
| shadows and effects at the game's size, no AO, no SMAA: less for the GPU | 50.38, 49.98 |

The RSX walk (frame clock) has come to hold the frame more than the main thread, the other way round from 2026-11-18.

## Tried, neither kept

- **Threads on cores of their own** (CPU sets, set from outside): the walk alone on a core 46.33, 46.99; the walk and
  the main thread on one each 44.16; the main thread sharing its core 46.07. All below the runs without. Six cores have
  none to spare for the six SPU workers.
- **Direct jumps in `rsx_process_method`** for every register group instead of its chain of tests, and `gcm_3d_method`
  done after the five methods it answers itself: the walk's CPU 11.6 -> 10.8 ms a flip, the rate 47.50, 48.61, 47.35
  against 45.92, 47.99 and the three above. Not above the spread.

## What the threads wait for

Sampled (`PS3_SAMPLE_THREAD="frame clock,rsx render"`, `symbolize --callers`):

- "rsx render" is 40% of the time in `wait_for_gpu`, all of it `rf_open`'s drain: ~14 ms of a ~21 ms frame
  (`PERF=1`). A batch is recorded only once the GPU has run the one before.
- "frame clock" is 24% of the time in `rt_render`, waiting for the render thread to have presented, and 12% in
  `d3d12_copy_write_observed`, waiting for the render thread's lock.

So the CPU's D3D12 work and the GPU take turns. That is the performance plan's 1.4, left on 2026-10-31 because the drain
was not on the frame's path then. The upload halves (`vp_parity`), the allocators, the texture ring, ZPASS and the
main-memory surfaces are already kept per frame. What `rf_open` does behind the drain and is not:
`rf_release_dead`, `vp_tex_release_staging`, `vpass_check_read`, and whatever is written in place.
