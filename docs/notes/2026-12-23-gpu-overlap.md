# The next frame recorded beside the GPU: `graphics.gpu_overlap` (2026-12-23)

The render thread waited ~14 ms of a ~21 ms frame for the GPU ([2026-12-22](2026-12-22-walker-and-gpu-wait.md)):
`rf_open` let the GPU run all it was given before a batch was recorded. With `graphics.gpu_overlap = on`
(`RSX_GPU_OVERLAP=1`) a batch is recorded while the GPU runs the one before. Off by default.

## What it takes (`rsx_d3d12_backend.c`, `s_ovl`)

- `move_to_next_frame` waits for the batch before the one just submitted, so the walk writes into upload halves
  (`vp_parity`) no batch reads, with two swap chain buffers or three.
- The draws' view windows have a half per parity: 262,144 more descriptors, 524,000 in all, under the million every
  D3D12 GPU takes.
- Textures, their heap blocks, targets and staging buffers are let go once the batch being recorded has run (`dead_add`).
- ZPASS counts, main-memory surfaces and the overlay's GPU times are read per batch, when its fence has passed.
- The legacy atlas and vertex buffer have one copy: they wait for the GPU as before.
- Off with frame generation (its swap chain reads the frame's depth and motion on its own time), render thread mode 1,
  and the debug switches that count on the wait.

## Measured

i5-12400F, RX 6700 XT, the parasites' fight replay, Unlocked, VSync off, 1280x720, mean flips/s over t=60-110 s, in
the order on, off, off, on:

| | flips/s |
|---|---|
| on | 55.71, 55.69 |
| off | 45.03, 48.22 |

At 2x the resolution (one run each): 54.71 on, 44.17 off.

The cinematic of issue #88 (Sparta) at 2x with FSR's upscaler: the same on and off over most of it, 26-67 flips/s; the
GPU alone is the limit there.

## Checked

- The fight and the Sparta cinematic: pictures as without it, no yellow Kratos in 90 shots of the cinematic. No hang in
  about 18 minutes of play in all.
- The D3D12 debug layer reported nothing, also with the texture cache at 128 MB. That says little about textures let go
  too early: with a build that let them go at once, 8,192 of them, it reported nothing either. For those there is the
  order in the code, and the pictures.

Not checked: NVIDIA and Intel GPUs, the input lag, the rest of the game.
