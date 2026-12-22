# The driver's compile of each shader: a cheaper vertex fetch, and its cache filled before play (2026-12-22)

The precompile screen builds DXIL. The GPU's driver compiles that once more the first time a pipeline has the program,
and until it is done the draw is left out (`async_shaders` 2): an object that turns up a moment late on a first visit.
[The study of 2026-11-18](2026-11-18-driver-cache-warm-study.md) put filling the driver's cache at 12 minutes for the
vertex programs and 20 for all. It was measured again here, with a small program that makes pipelines from the store's
DXIL and with the driver's files for it deleted before each run. RX 6700 XT, AMD's driver 32.0.21045.35002, i5-12400F
(six cores, twelve threads).

## What the study had wrong

It took six and eight threads as proof that the driver compiles one program at a time, and never ran one thread. 36
vertex programs that fetch their own attributes, and 96 pixel programs:

| threads | vertex, each | pixel, each |
| --- | --- | --- |
| 1 | 578 ms | 47 ms |
| 2 | 365 ms | |
| 4 | 237 ms | |
| 6 | 203 ms | 11 ms |
| 8 | 182 ms | |
| 12 | 187 ms | 8 ms |

They do run side by side. The vertex programs gain only three times from it.

Its other findings stand, with one more: **the root signature is in the driver's key**. The same programs with a root
signature of the same parameters in another order were compiled again in full. The input layout is not.

## The vertex fetch was the cost

The same vertex programs with their attributes as inputs (the other of the two texts, for draws through the input
assembler) took some 30 ms of a core each, not 580. So it was the text that reads the guest's vertex bytes
(`vp_fetch`): for each component a switch over the formats with its loads inside, called from a loop that wrote `v[]`
by a changing index. 48 programs from the archives, each text through DXC and then the driver on eight threads:

| the fetch | driver, each | DXIL |
| --- | --- | --- |
| as it was | 178.8 ms | 11.2 KB |
| as it was, a call for each input instead of the loop | 44.4 ms | 30.3 KB |
| new, in the loop | 35.4 ms | 8.6 KB |
| **new, a call for each input** | **11.8 ms** | 14.0 KB |

The new one loads the attribute's dwords once (five loads, none past its last dword), shifts them into place, converts
them every way and picks one. DXC takes the same time as before.

Both fetches were run side by side in a compute shader, over random bytes with zeros, denormals, infinities and NaNs
put in, every type, one to four components (and none), every alignment, odd strides: 50,331,648 fetches, no bit
different, on the GPU and on WARP.

The text's form is in the store's pipeline records (`VP_TEXT_FORM`), so the old pipelines and programs leave the cache
at the next pack.

## The cache filled before play

`--warm-driver` (`graphics.driver_warm`: `off`, `vertex`, `all`) makes a pipeline of each program with a small partner
and the game's root signature, and lets it go. On the precompile's screen, after the two builds:

| | programs | time | the driver's cache |
| --- | --- | --- | --- |
| `vertex` (the default) | 7,272 | 37 s | 270 MB |
| `all` | 54,006 | 341 s | 2.2 GB |
| again | | 1 s, `all` 7 s | |

`<cache>.warmed` names the version, the GPU and its driver; another of any of them does it again. The process is asked
to end when the player presses Enter or Start, not killed: the driver writes its cache behind the creates.

## In the game

The parasites' fight replay (`build/probes/fight.pad`, 125 s) on a cache with every program and no pipeline, as after a
precompile on a PC that has not played. "Waiting" counts the draws left out until their pipeline was there:

| | pipelines | the driver, each | draws waiting |
| --- | --- | --- | --- |
| 0.4.6, the driver's cache empty | 340 | 451 ms | 519,897 |
| the new fetch, the driver's cache empty | 326 | 127 ms | 117,769 |
| `vertex` | 325 | 65 ms | 55,507 |
| `all`, each pixel program for one target | 332 | 14 ms | 5,690 |
| `all` | 335 | 4 ms | 859 |

One run each. What `all` still leaves is the pipelines themselves, some 4 ms each with both programs in the driver's
cache; 754 of the 859 draws waited as the level began, for 166 of them.

## Two render targets, or none

A pixel program's code in the driver depends on the number of render targets of the pipeline too. 1,018 of the 8,533
pipelines in a much played cache have two and 84 none, and made for one target those were compiled in play as before.
The outputs do not say which: a program's text exports every colour register it writes, and most use the second's
(h4, or r2) as a temp. The code does. A compiler leaves no dead write, so if part of what was last written to that
register is never read again, it is there to be exported (`rsx_fp_color_exports`). Against that cache's 7,310 pixel
programs, 36 of them not in the archives:

| | drawn with two targets | only with one, or none |
| --- | --- | --- |
| found to export a second colour | 895 | 56 |
| not | 1 | 6,322 |

So the 5,690 texts of the archives found to (of 39,598) are made for two targets as well as for one, and the 1,401 with
one output for none too, as the depth-only passes draw some of them.

The new fetch also runs faster: eight attributes of the game's formats, fetched in a compute shader, 11.1 to 13.1
billion a second before and 15.3 to 22.9 after (three runs each, in turn).

Without DXC (`shader_compiler = fxc`) the new text takes D3DCompile 266 ms a program on four threads, the old one 218
(12 programs), and gives the same bits in the same comparison.

After an update from 0.4.6 the pipelines a player's cache holds go (9,128 of 9,674 here), as their text is another, and
are made again as the game draws them.

## Not known

NVIDIA's and Intel's drivers: only this AMD GPU was here. What their caches key on, how long a first fill takes and how
much disk it needs can all differ. If it fails there, the game starts all the same and it is not tried again until the
version, the GPU or its driver changes.
