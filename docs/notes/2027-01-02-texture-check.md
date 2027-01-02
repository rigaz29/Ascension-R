# F9 also compares the textures in use (2027-01-02)

Issue #131, second reporter, the one of #9 (0.7.6, RX 7900 XT, Ryzen 7 5700X3D, US disc): single textures are wrong, on
the video the big gate of the Rage of Ares tutorial in Cyrene. Near it is noise, further off a piece of another picture,
and F9, which reads every texture again from the game's memory, does not mend it. So the bytes are most likely wrong in
the game's memory. It is not seen here, and the log did not say anything about the textures themselves.

## Tried here

Their save (the US save renamed for the EU disc in a test build), their pad recording from the level's load on and their
settings, RX 6700 XT:

- The gate is right. Also with textures trimmed after 40 frames (`GOWA_TEXTURE_AGE=40`).
- A streamed texture that grows (func_003A0000): the top levels come from the disc, the small ones are copied by the RSX
  out of the old block. 149 of 149 that could be looked at were right.
- With each copy held back by 2 to 4 ms the probe called 5 to 10 wrong. It was the probe: it read a source whose own copy
  was still to be made. Dumped, their small levels were the picture of their top ones.
- The report's repeated "a trim of 0x140000 bytes from a block of 0x15560" did not come here. Nothing ties it to the gate.

The cause is open.

## What F9 does now

Beside reading the textures again, for the next 300 frames (`tex_check_bind`, rsx_d3d12_backend.c) each DXT texture a
draw binds has its levels compared (`rsx_tex_check.h`): a block has the mean colour of the four it covers in the level
above. From the first level the draw may use on, as the ones above may not be loaded. One that does not match is looked at
again 20 frames later and then named, with the level, its rows of blocks and their address. At most 16 MB a frame.

Under it the port says which block of the pool that address is in and how its bytes came there (`gowa_vram_tell`,
vram_guard.cpp): the last 16,384 allocations, moves, growths and trims are kept, and a move is followed back to where it
read from, with what was allocated over that place meanwhile. That is the mistake 0.7.5 had
(2026-12-31-pool-moves-under-writes.md).

    [tex-check] 0xCF596C80 128x128 format 0x86, 7 levels, used from level 0.00: level 1 (64x64, at 0xCF598C80) is not
                the picture of level 0: 16 of its 16 rows of blocks, 0 to 15, 0xCF598C80 to 0xCF599480, mean difference 57
    [vram]   pool 0xBCCDC80 in block 86 0x715C2CA0: offset 0xBCCBC80, size 0x2AB0; ...
    [vram]   3.05 s ago, pass 3099: moved 0xBA2FA00, size 0x387900 from 0xB92F000

If nothing is wrong it says so: "296 textures in use compared, 0 of them wrong". Then a broken picture is the card's side.

## Checked

- The arena and the start of a new game, F9 three times in each: 290 to 2,736 textures, none called wrong.
- Every third copy left out on purpose (a test build): broken pictures much like those of #9, and 28 lines in one run.
- One false alarm while the limits were set: a 64x256 texture with one row of four blocks of its own in a small level.
  Less than 16 blocks are passed over since.
- The longest frame around an F9 in the new game: 79 to 148 ms, against 61 and 65 ms before the change, one run each.
- `libs/video/tests/test_rsx_tex_check.c` in the fork.

Not compared: textures that are not DXT, cubes and volumes, and a texture wrong in every level alike.
