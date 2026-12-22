# The shaders still compiled in play after both builds (2026-12-22)

With every vertex shader and pixel shader of the archives built ahead, "Compiling shaders" still showed now and then.
A session from cleared shaders, of the first levels, with frame generation on: its cache's journal has 423 new sources,
402 of them taken from the file built ahead and 21 compiled as they were drawn. Each was traced by its text's key.

| | what | why it was not there |
| --- | --- | --- |
| 7 | vertex programs with branches | the scan passed over them |
| 3 | vertex shaders of frame generation | made from the game's by the renderer, never built ahead |
| 5 | pixel shaders that compare depth | the build made only the text without the comparison |
| 1 | pixel shader, a copy of a picture | the program is in the game's ELF, not in the archives |
| 5 | the renderer's own, 57 to 511 characters | not the game's |

**Vertex programs with branches.** The word at +0x10 of a program's header was read as its offset. It is two: the
offset in the low half, and in the high half that of a table right behind the program, which only those with branches
have. With it the word is far too large for an offset, so all 69 of them were skipped. In the table are the branches to
fix up when the program is loaded elsewhere than slot 0; in the files they count from the program's start, as the
precompile takes them. The texts of the seven are the same as a draw's, byte for byte.

**Frame generation** draws what moves again, for its motion vectors, with a vertex shader made from the program's
(`vp_motion_text`). 239 programs read last frame's camera (c335) and can be drawn so. The precompile makes those too.

**Depth comparison** follows from the format of the texture bound, which the files do not say. The shadow maps are on
unit 5, and the five programs met read units 0 and 5 alone, unit 5 by TEX into x. Ten programs of the archives are like
that, and are now built both ways. Others may compare depth too in scenes not played here.

**The ELF** holds two programs behind a `CGB` header. The vertex one is in the archives as well.

**Ultrawide.** The text that takes the 2D's edges out to the screen's had the screen's width compiled in, so with
`display.ultrawide` on no vertex shader built ahead was the session's. The width now comes with the draw, and the text
is the same for every screen. The vertex shaders' texts change with that (`VP_TEXT_FORM` 2): the first start builds
them again, and reads the archives again for the programs with branches.

## After

The build: 3,522 vertex programs (3,453 before), 7,284 vertex shaders, 61 s on six cores with the archives' list there;
11 pixel shaders more. The fight replay (110 s) on a cache as after the builds, without a pipeline, the driver's cache
filled (`driver_warm = all`), one run each:

| | the game's shaders compiled in play | the renderer's own | draws left out waiting |
| --- | --- | --- | --- |
| frame generation on | 0 | 3 | 25 |
| ultrawide, 1720x720 | 0 | 2 | 0 |

The replay before the change compiled 12 in 125 s. It is one level: what the rest of the game draws beyond the builds
is not known. So the log now names each shader the builds did not have, the first 32 of each kind:

    [d3d12] pixel shader not built ahead: program 95182b2259d2fcdf, 12 instructions, control 0x0, depth compared on 0x20, signed none
    [d3d12] vertex shader not built ahead: program 0x0C1BCE7C, 162 instructions

"Compiling shaders" also shows while the graphics driver compiles a pixel shader for its first use, which
`driver_warm = vertex`, the default, leaves to play. `all` does those before it.
