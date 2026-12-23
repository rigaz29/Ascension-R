# Which pixel shaders the game draws with (2026-12-24)

The build of the pixel shaders before play (`2026-11-18-pixel-shader-prebuild-step2.md`) made all 39,609 the game's
files have, some 7 minutes on six cores, while a fight draws with a few hundred. Players asked for less of a wait (#100).

## What the files say

The programs of a level's WAD come in groups of five, a material each, and shader caches of earlier sessions had always
the same three of them:

    0DA1792D_FFFFFFFF   not drawn
    6B924D5D_FFFFFFFF   drawn (depth, shadow: no other version of these)
    71174074_FFFFFFFF   drawn
    0DA1792D_00000000   drawn
    0DA1792D_C0EFD9EB   not drawn

An entry's name is `<material>_<lights>`. `00000000` is the material with no dynamic light, `FFFFFFFF` one for any set
of them, the others one for one set. That meaning is read from the names and the programs' order, not from the engine's
code; the counts below do not depend on it. Against the shader caches of this PC (much play and its
multiplayer, 7,704 of the files' sources drawn):

| Entry | drawn | not |
|---|---|---|
| `00000000` | 6,692 | 5,734 |
| `651291EA` | 652 | 644 |
| a material without a `00000000` | 289 | 451 |
| no such name (the ELF's and the like) | 71 | 85 |
| every other set, the material having a `00000000` | **0** | 24,990 |

Those caches had been in nearly every level of CYN, HECA, HRTN, PHI and TEM that has programs of its own (71 of 78), but
in 3 of FURY's 9, 4 of STAT's 25 and none of LAN's 5. The sets are the same in all of them; only R_WRAITH01 has six
others, three programs each, which are built. The later chapters were then tried from reporters' saves (below).

## What the build does with it

- The scan reads each program's entry name (`FpScan`, `port/precompile.cpp`) and marks those of nine sets
  (`k_undrawn`; a set not in it is built) whose material has a `00000000`; the build
  and the driver's preparation leave them out. `<cache>.fprogs` keeps the mark (its form is 3, so the archives are read
  once more after the update). `GOWA_PREBUILD_UNDRAWN=1` builds them too, last.
- Those seen drawn come first: `port/pixel_shaders_drawn.inc`, the upper halves of their ids. The list only sets the
  order. `scripts/drawn_shaders.py` adds what other caches drew.
- A draw that takes one left out after all compiles it there, as before, and the log says `not built ahead` with its id.

## Measured

Six cores, RX 6700 XT, from empty:

| | before | now |
|---|---|---|
| pixel shaders | 39,609, 309 MB, some 7 minutes | 14,634, 108 MB, 161 s with the archives read (37 s) |
| the driver, `all` | 341 s, 2.2 GB | 158 s, 0.9 GB |

The last one of the list is the 7,717th built, so Enter after half the bar leaves none of them out. The times before are
those of the earlier notes.

Six sessions from the new files, from saves: the hallway of chapter 2, #84's, a boss, a chapter 30 save that opens in
CYN800, and chapters 20 (STAT500, on the statue) and 23 (TINT300). They drew with 855 pixel shaders, all built ahead; 60
of them were not among those seen before, so the rule held on programs it was not made from.

LAN is not proven: the one save from there is of a US disc, and the EU game stops on it (`Error reading level checkpoint
for Lan100`) as play begins.

Splitting the build over several starts was considered (GOW3rehooked, a port of the PS4's God of War III, does a quarter
a start, the ones seen in play first). With two minutes for all of them, and the order, it is not worth the state.

Not known: whether LAN, or some other place never seen here, takes one of the sets left out. The US disc's files were not read; the
rule goes by names, and a program without such a name is built.
