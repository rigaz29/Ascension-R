# The picture against RPCS3, same places and settings

## Symptom
Question: with equal settings, is the port's picture worse than RPCS3's anywhere? Chapter 20's first view
(the start of the Furies fight) was 13-17% darker in every run, 3 of each program.

## Method
The same saves in both programs, 1280x720. RPCS3 0.0.44-20697, OpenGL, its own config folder, "Disable MLAA"
(without a patch it stops at the SPU MLAA job here). The port: no upscaling, antialiasing, sharpening, AO,
deband or HDR; shadows, motion blur and depth of field on. Pictures by each program's own F12, the same
still view compared by mean brightness; the 1x1 luminance read from guest memory every 0.1 s (IO 0xB20000).
One frame of each captured with RenderDoc (`tools/rdoc/rdoc.ps1 chain`).

| Place | port / RPCS3 brightness |
|---|---|
| Chapter 1, Hecatonchires | -2% |
| Chapter 2, hallway | -0.6% |
| Chapter 20, first view | **-14%**, now +0.4% |
| Chapter 23 | +3.7% (wheels in motion) |
| Chapter 30 | +3.3% |
| Bridge to the Furies (#84's save) | +0.5% |

## Hypotheses
- The order of the frame (bloom before or after the MLAA): no. With `GOWA_PATCH_MLAA_PATH_OFF=1` both
  captures list the same passes, bloom included, and the port still measured 0.77 to RPCS3's 0.5.
- The copy's size (`RSX_Y16_EXACT=0`): no, the same 0.79.
- The first four passes of the luminance chain: no, they keep the mean of what they read in both.
- The last pass, 20 point samples of the 8x9 grid: yes.

## Root cause
Every sample is on the edge of two texels in u (1.0, 3.0), and all but the last row in v (1, 3, 5, 7), so
rounding picks the texel. RPCS3 computes the coordinate with one rounding (`fma`), the port's shader with
two: v = 0.5 - 1.5 * 0.111111 is 3.0000001 / 9 in the first and 2.9999998 / 9 in the second, row 3 or row 2.
In chapter 20 the horizon lies between them.

| Rows read, RPCS3's own 8x9 grid | Sum |
|---|---|
| 8, 7, 5, **2**, 0 (the port) | 0.792 |
| 8, 7, 5, **3**, 0 (RPCS3; its 1x1 holds 0.4946) | 0.495 |
| 8, 7, 5, 3, 1 (exact edges, upper texel) | 0.528 |

The port's captured pixel (0.6939) is its own grid with row 2. Section 12 of
[2026-11-01-rendering-accuracy.md](2026-11-01-rendering-accuracy.md) is the same pass, one error earlier.

## Fix
Fork, `y16_edge_scale` (`RSX_Y16_EDGE`, default 1): for a point-sampled Y16_X16 copy the unit's coordinate
scale is a hair above 1 (1/512 texel at the far side), so an edge always gives the upper texel, whatever the
driver does with the last bit. Only this pass is of that kind. The scale is a constant of the draw: no
shader changes, nothing is built again.

Tried and taken back: `mad()` in place of `a * b + c` in every pixel shader. The driver here (RX 6700 XT) does not
fuse it (still 0.8), and it changes every shader's text.

## Verification
- Chapter 20's first view: 1x1 0.80 -> 0.60 (RPCS3 0.47-0.63), picture -14% -> +0.4%.
- Hecatonchires, the hallway, chapter 23 with the fix: the same brightness as before it.
- Not tested: NVIDIA and Intel; a real PS3 (which texel the RSX takes is inferred: RPCS3 and the exact edges
  agree on row 3, not on the last row). Chapter 28: RPCS3 crashed while loading it, no comparison.
