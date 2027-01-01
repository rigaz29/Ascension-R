# Upload buffers that grow: half a gigabyte less memory

## What was there
The D3D12 backend writes what changes per frame (vertexes, indexes, constants) to upload heaps: system memory, all of
it resident from the moment it is made. They were made at start at the largest size any batch had ever needed, and some
at a good deal more, 812 MB together. What the game uses of them, the most in any batch:

| | size before | cavern, FOV 140% | first level's fight | Hecatonchires' arena |
|---|---|---|---|---|
| vertexes, each of 2 halves | 96 MB | 21 MB | 27 MB | 38 MB |
| indexes, each of 2 halves | 32 MB | 6 MB | 10 MB | 14 MB |
| kept vertexes (`rsx_kept.h`) | 256 MB | 72 MB | 228 MB | 86 MB |
| kept indexes | 128 MB | 29 MB | 92 MB | 39 MB |
| vertex constants, slots of each half | 8192 | 206 | 466 | 479 |
| pixel constants, each of 2 halves | 16 MB | 1 MB | 2 MB | 3 MB |

Most of the kept part is blocks the game has let go: 20-54 MB of it is drawn in any two seconds of the fight.

## What it does now
- **Vertexes and indexes** start at 2 x 48 MB + 64 MB kept and 2 x 24 MB + 32 MB kept. When a batch takes two thirds of
  a half, or the kept part fills with blocks that are still drawn (three eighths of it), a larger pair is made on a
  thread of its own, the kept bytes copied there, and it takes the old pair's place at a batch's end. When the kept part
  fills with blocks nobody draws, the new pair is the same size and empty. Before, it started over in place, with its
  draws through the halves until the GPU was done with it; that is left for when no new pair can be had.
- **Constants** start at 1024 slots and 4 MB a half, and double between two draws of a batch.
- The largest sizes are the ones of before. `D3D12_UPLOAD_GROW=0` has them from the start; `D3D12_UPLOAD_GROW=n` starts
  with an nth of the new ones, to try the growing. The log has a line for each new buffer.

## Measured
RX 6700 XT, 16 GB, the PS3's own settings, the arena, the process's working set:

| | before | now |
|---|---|---|
| menu (29 s) | 3966 MB | 3420 MB |
| level loaded (70 s) | 4114 MB | 3557 MB |
| fight (85 s) | 4190 MB | 3585 MB |

Of both, about 1.5 GB is the AMD driver's shader cache. A new pair costs its own size on top until the driver lets the
old one go, some ten seconds.

- First level's fight, uncapped, old/new/new/old, mean of 81-122 s: 60.0, 60.3, 59.7, 55.5 fps.
- Made in 60-460 ms beside the game, 0-3 ms at the swap. In the arena no frame went over 45 ms during two of three;
  the third came with new enemies, whose frames were at 48-53 ms, 100 before it began.
- `D3D12_UPLOAD_GROW=12` under the debug layer, "Next frame beside the GPU" on: nine pairs, six constant buffers, no error.

## What is not covered
A batch that outgrows its half before the larger pair is there loses draws, or sends them through the CPU, as one past
the old size did: that takes a jump from under two thirds to over the whole of 48 MB (24 of indexes) within a few
frames. None of the three scenes does it. The cutscene after the last boss (#84, over 4 M indexes, 16 MB) fits the start.
