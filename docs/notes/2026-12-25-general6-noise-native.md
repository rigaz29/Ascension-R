# General6's noise as native code (2026-12-25)

Issue #100: The Grotto's cavern runs at 31-38 fps on a Ryzen 5 5600X with an RTX 5060, and lighter graphics settings
do not change it. The same input replayed here (i5-12400F, RX 6700 XT, the reporter's settings) gives 28-37 at any
field of view and either set of graphics: the SPU work on the CPU is the limit. The six workers are ~93% full there.

## The noise

[The note of 2026-11-20](2026-11-20-grotto-general6.md) found General6 (SPURS workload 2) dear in this level: its
job computes a sky or fog table from four octaves of noise, and here, unlike in the first levels, the noise's scale is
not zero. 82% of General6 was that routine, run as lifted code.

It is Perlin's improved noise in three dimensions, four points a call: the permutation at LS `0x8680`, sixteen
gradients at `0x8580` with words 0, 1 and -1. `native/spu_g6_noise.c` now does it for the four points and the cell's
eight corners together, with the lifted code's operations in their order (toward zero, denormals to zero, the
fused ones fused), so the result is the same bit for bit. The gradients' products need no multiplication. A coordinate
at 2^31 or past it goes to the lifted routine. Zero arguments return 0 at once, as before.

`GOWA_G6_NOISE=0` turns it off; `GOWA_G6_NOISE=2` or `GOWA_EDGE_VERIFY=1` runs both and compares.

## Checked

- Alone against the lifted routine, 2,000,000 random calls of eight kinds (whole numbers and their neighbours, random
  bits, tiny and large values, zeros): none different, 15% left to the lifted code (random bits past 2^31).
- The same with an AVX-only Kit's options, 1,000,000 calls: none different.
- In the game, the Grotto: 550,000 calls, none different, none left to the lifted code.

## Measured

A call, alone: 340 -> 32 ns (AVX only: 65 ns).

The reporter's input from the checkpoint to the cavern, flips a second, two runs a side in the order new, old, old, new:

| seconds into the run | where | before | now | |
|---|---|---|---|---|
| 60-75 | the rooms after the checkpoint | 76.3, 68.5 | 94.3, 95.3 | +31% |
| 76-88 | | 78.4, 83.1 | 114.6, 104.7 | +36% |
| 88-100 | | 63.5, 74.4 | 75.5, 73.9 | +8% |
| 100-110 | on the way into the cavern | 41.8, 28.8 | 62.7, 61.8 | +76% |
| 110-118 | | 32.5, 36.5 | 37.6, 36.9 | +8% |
| 118-136 | the cavern | 31.0, 29.2 | 35.8, 33.8 | +16% |

A run plays the input by time, so the two sides are not at the same spot to the second; the first and last rows
stand still or nearly so. General6 on the way in: 196-264% of a core -> 52-143%.

The hall of the Trial of Archimedes (chapter 28), standing still, two runs a side in turns, with "Next frame beside the
GPU": 36.3 and 34.8 -> 41.3 and 39.2 flips a second, +13%. With the noise left out completely it was +14%.
General6 there: 104-108% of a core -> 39-44%.

## Which levels have it

The noise belongs to the game's layered fog. Its settings are `SCR_LayeredFog` records (276 bytes) in the levels' WADs,
the scale in the three floats at `+0xE4`: the menu's record, `shellTSFog`, holds the 9.9, 5.1, 1.5 seen at run time.
All 134 records of the disc and its updates, by the scale:

| | WADs with a fog | with the noise on in one or more |
|---|---|---|
| the story's levels | 48 | 29 |
| multiplayer | 15 | 9 |
| the menu, the upgrade screen | 2 | 2 |

By archive: FURY 5 of 8, CYN 8 of 12, HECA 5 of 11, PHI (Delphi) 2 of 2, CRTN (the Grotto is its CYNUW) 5 of 9, HRTN 2
of 4, LAN 2 of 2. The first level's (HECA100SKY) are all off. A WAD can hold fogs of both kinds, and the game picks one
by place, so this says where the noise can run, not for how long. Only the Grotto and the Trial of Archimedes were
measured.

## What is left in the cavern

The workers are still full. EDGE takes 3 x 90% of a core, RenderJobs 97%, General6 52%, the four RenJobSets about 100%
together, and no function is above 3% of the samples.

## Tried and dropped

- More SPURS workers than the PS3 has SPUs (each as a second worker of an SPU number, for another workload): the game
  stopped. Two fixed extra lanes for General6 and RenderJobs: no gain.
