# The picture was darker at a render scale of 1.5 or 2

## Symptom
Asked: is the port darker than RPCS3? At the game's own 720p it is not. Above it, it depended on the render scale.
First level, the still view at the gate, mean brightness of the picture (0-255) and the exposure measure the game
reads (1x1 at IO 0xB20000, mean of the last 12 s):

| Render scale | before: picture | before: measure | now: picture | now: measure |
|---|---|---|---|---|
| 1 (720p) | 70-71 | 0.101 | 70-71 | 0.098 |
| 1.5 (1080p) | 61-62 | 0.132 | 70-71 | 0.098 |
| 2 (1440p) | 53-54 | 0.174 | 70 | 0.099 |
| 3 (4K) | 70-71 | - | 70-71 | 0.099 |
| 4 | - | - | 70 | 0.099 |

RPCS3 (Vulkan, 720p): 63.6. The Balanced preset draws at 1.5x; Ultra at the window's size, 1.5x for 1080p and 2x for 1440p.

## Root cause
The game measures its exposure down a chain of targets that ends in one pixel, a 1x1 surface in main memory the PPU
reads. `current_rt_off` takes a surface clip under 16 pixels as not sane and hands on 0x0, and `off_rt_get` makes a
0x0 target the window's size. So the 1x1 surface was a 1280x720 target, and as one of the display's size it was drawn
larger with the render scale.

The last pass takes 20 point samples of an 8x9 grid, at offsets from the centre of its one pixel, on texel edges. At
2x that pixel was 2x2, with centres at 0.25 and 0.75; the read-back took one of those, whose samples were on other
texels. At 1.5x the same, less far off. 3x has a pixel on the centre and was right, which is why it went unseen.

## Fix
Fork, `main_small_dims`: a main-memory surface under 16 pixels is made at its own size. Nothing changes at 1x; above
it a target of the display's size is no longer made for one pixel (33 MB at 4K).

With it, `--set` takes any number of options: past 32 they were dropped without a word, which had hidden some of the
test settings.

## Not settled
At equal settings the port is 11% brighter than RPCS3 in this view, and equal in chapter 30. With `RSX_Y16_EDGE=0` the
port gives 62, near RPCS3: the same texel edges, rounded another way
([2026-12-26-rpcs3-picture-comparison.md](2026-12-26-rpcs3-picture-comparison.md)). Which one a PS3 takes is not known.
