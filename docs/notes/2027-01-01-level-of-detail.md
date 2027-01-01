# Level of detail: it is the textures (2027-01-01)

Goes on from [the search of 2026-11-25](2026-11-25-lod-search.md), which found no distances. Read from the disc's archives, the code, and
a counter in the D3D12 backend (not kept) that named every texture drawn in windows of 4 s.

## Models have one mesh each

- 4,672 meshes in 424 WADs, and one version of each: the last number of every `MG_` name is 0, and the number before it tells sets of
  materials apart. Six meshes have two entries, all for their materials.
- A model (`MDL_`) names one mesh. Its table of `+0x1C` x `+0x20` x `+0x24` entries is of materials (`sw00`, `sw10`, `sw20`).
- `+0x50`, 20000 in nearly every model, looked like a draw distance. No code was found that compares it with one.

So there is no finer mesh to keep for longer. The triangles the title drops as too thin for 720p are kept already: the SPU's culling is
left out since phase 2b (`edge_cull_left_out`, `native/spu_edge_cull.c`), and with it, by the code, the test that the patch Disable
mesh trimming switches off. That switch should change nothing any more; not measured.

## Textures have two

- A level's WAD holds a texture from level 2 down, a quarter as wide and high; the whole one is in the `.TS` stream
  ([copies](2026-11-19-texture-copies.md)). It is drawn small until the whole one is in.
- `func_0037816C` works out the level a texture needs from log2 of its distance, a number of the camera's (`[0x9B2278]`, from
  `func_003A13D4`) and a constant (`[0x9B1DC8]` = 2), and marks it as wanted. `func_003A0780` has the whole ones loaded, one at a time by
  a priority, while the streamed textures' budget lasts (114 MB in the first level).

Textures known to have two copies, drawn in 4 s:

| | at the start | 30-40 s later |
|---|---|---|
| first level, the fight | 245 of 334 small | 125-190 of 315-355 |
| chapter 20 | 131-177 of 143-202 | 82-98 of 150-164 |

## What the small ones cost to the eye

Two runs with Kratos left standing where the first level starts, 4K inside, one with the whole versions in place of the small ones.
Sharpness is the mean step between neighbouring pixels; at half size it leaves out what may be only coarse sampling.

| after the level appears | sharpness, whole against small | at half size |
|---|---|---|
| 1.6 s | +75% | +47% |
| 4.6 s | +73% | +45% |
| 8 s | +71% | +44% |
| 12 s | +13% | +5% |
| 18 s | +4% | +2% |
| 24 s | +1% | +1% |

So it is the first ten seconds or so of a level that are blurred, and plainly: the floor, the carvings, the clothes. Later the title has
loaded what is near, and picks well. (The first version of this note had 3 to 5% from a still scene after the fight. Those pictures
had no levels below the first, so a part of that was coarse sampling.)

## Full-size textures at once

`graphics.whole_textures`, off by default. `scripts/texture_streams.py` lists, for each small version, its id, the whole one's and where
both parts of the chain are (3,584 textures of 223 files, from the European disc). When the backend asks for a picture for a small
version, the textures layer's threads read the blocks it is in from the disc's archives, check both parts by their ids and hand it over
as the blocks it is, with its full chain (`port/whole_textures.cpp`). All 3,584 read back right, 3.8 ms each. The title's own memory and
its loading are not touched: when it has the whole one itself, that is drawn.

The first level at 1080p inside, one run each: 55.2 flips a second without, 57.8 with, so no loss beyond what two runs differ by, and
320 MB more memory at the peak. The cavern after the Grotto was played with it too.

Other releases: a texture whose place or bytes differ is left as the title has it. Only the European disc was here to try.
