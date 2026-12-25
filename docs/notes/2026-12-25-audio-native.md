# The audio mixer's hot routines as native code (2026-12-25)

Issues #83 and #103: on an i7-4790 and a Ryzen 5 4600H laptop the audio's SPU work (SPURS workload 7) takes up to 85%
of a core, or more than one, in the big fights, and what comes late is silence. It is one job after the other on one
SPU, so more threads do not help. The [core of its own](2026-12-24-audio-own-core.md) keeps others off it; this makes
the work itself cheaper.

## What the work is

80 of its jobs from the parasites' fight, captured with their local stores and replayed (`SPU_JOB_REPLAY`, a
`--jobcap` build), sampled at random intervals: about 84% is the title's own code as lifted, 8% transfers, under 2% the
check that a loaded module is the lifted one. The larger shares given in the earlier note for the last two came from a
sampler that met the jobs mostly at their start.

Four job modules do it. `5bc2fdee17f4` and `c5a3bed2f4a5` decode MP3 (Huffman, dequantisation, transform, the synthesis
window), `3105a33a1cbe` is the mixer: resamplers, volumes, biquad filters, envelopes and a compressor, the reverb's
Hadamard transform. No function was above 13%.

## Change

`native/spu_audio_mp3.c` and `native/spu_audio_mix.c`: 15 routines written by hand for 25 lifted functions, hooked by
`scripts/spu_native_hooks.json`. The two decoders have the same routines at other addresses.

| routine | where | |
|---|---|---|
| synthesis window | `5bc2:15400`, `c5a3:11B00` | -12% of all the audio work by itself |
| Huffman, plain and escape | `5bc2:13A00/13C80`, `c5a3:10B00/10D80` | |
| dequantisation | `5bc2:14000`, `c5a3:10780` | |
| 4-tap resampler | `5bc2:14380`, `c5a3:11100`, `3105:19D00` | |
| mix with a volume ramp | `5bc2:14D80`, `c5a3:11600`, `3105:19280` | |
| four channels to frames and back | `3105:1EF80/1F080`, `5bc2:1A000/1A100` | |
| volume, biquad, nearest resampler | `3105:1A680/1A200/1A080` | |
| envelopes, compressor, Hadamard | `3105:04F30/050D0/05268/19780` | |

The results are the lifted code's bit for bit. The SPU's arithmetic is the host's toward zero as long as nothing leaves
the float range, and the lifted code tests that at every operation. Here a call clears MXCSR's sticky flags, computes
into a buffer, and reads the flags and the results' exponents once at the end. On an overflow, an invalid operation, an
operand of exponent 255, or a layout the routine does not know, it has stored nothing and the lifted function does the
call.

`GOWA_AUDIO_NATIVE=0` leaves everything to the lifted code. `GOWA_EDGE_VERIFY=1` runs both on every call and compares
the local store and the registers the ABI keeps.

One thing differs in the local store: the biquad's lifted loop sends its first pass to a scratch block (`0x23A90`) that
nothing reads. The native one leaves it alone.

## Measured

The replay (80 jobs, best of 300 runs each, i5-12400F): 4,601 -> 3,066 us, -33%. With the options of an AVX-only Kit
(`port/kit/avx_only.h`, five more stand-ins): 5,354 -> 3,809 us, -29%. What the jobs send to memory and their registers
are the same in all 80.

`GOWA_EDGE_VERIFY=1`: 2.5 million calls in the replay and 4.6 million in a run of the fight in the game, none different.
The routines leave a few calls to the lifted code: most of the mixes, which are at volume 0 and return at once, 9-18% of
the plain Huffman blocks. `c5a3bed2f4a5` runs in neither; its functions and their constants were compared with
`5bc2fdee17f4`'s and are the same.

The fight in the game on 4 cores / 8 threads with the audio's work slowed further, as in the earlier note, in the order
old, new, new, old at +100% and one pair at +200%:

| | before | now |
|---|---|---|
| +100%: gaps | 29, 55 | 4, 5 |
| +100%: silent blocks | 33, 66 | 5, 6 |
| +100%: worst 5 s | 86%, 88% of a core | 75%, 81% |
| +200%: gaps | 541 | 207 |
| +200%: silent blocks | 1,347 | 336 |

The frame rate held its cap in all of them.

## Tried and dropped

- Registers of whole loops in C locals (a lifter option): 12-22% off some loops, but 3% slower in all.
- No-alias annotations on the lifted functions: no change.

## Not done

- The transform (`5bc2:E8A8`, `F11C`, `F464`, `14280`): some 10% of what is left, straight-line float code whose order of
  operations has to be kept.
- A real i7-4790 or 4600H.
