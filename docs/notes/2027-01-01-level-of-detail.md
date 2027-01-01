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

The whole copies of 372 textures (139 MB as DDS) as a mod, switched on and off in one run with Kratos standing still, 1440p inside:

| | sharpness (mean step between pixels) |
|---|---|
| level's start, after 25 s | 8.10 -> 8.39, 8.13 -> 8.45, 8.16 -> 8.43 |
| after the fight | 6.13 -> 6.45, 6.23 -> 6.55, 6.19 -> 6.50 |

3 to 5%, hard to see: what is far gets crisper, what is near is whole already. The title picks well. The first seconds after a load
should gain more, but the pictures there do not settle it: the scene moved between them. 4K was not tried.

Two ways, neither built: the backend given the whole copy from the player's own archives for each small one (no budget, no wait), or the
constant at `0x9B1DC8` changed (bound by the budget, and by the pool that has run full before).
