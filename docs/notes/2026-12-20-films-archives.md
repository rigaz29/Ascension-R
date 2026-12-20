# EXTRASCIN1 and EXTRASCIN2: playing without the behind-the-scenes films (2026-12-20)

#25, #61, #74 and #89 are all one of these two archives missing or broken. EXTRASCIN2.PSARC is the disc's one file over
4 GB (9,360,605,068 bytes on BCES01741): a FAT32 drive cuts it short, a split copy leaves it in .66600 parts. The
launcher refused the game for it.

## What is in them

Only fourteen behind-the-scenes films, a picture (`/CINEMATICS/BTS_*.M2V`) and a sound
(`/SOUNDS/STREAMS/CINEMATICS/BTS_*.XVAG`) each: two in EXTRASCIN1, twelve in EXTRASCIN2. Read from the two archives'
tables of contents.

## What the game does with a broken one

The game opens both at its start. EU disc, EXTRASCIN2 changed in a copy made of links, before this change:

| EXTRASCIN2 | the game |
|---|---|
| 0 bytes | ends by itself after about 7 s |
| a later part of it (no PSAR head) | ends by itself after about 7 s |
| not there | the port's "its folder has no ..." message |
| its first 64 MB (head and table whole) | starts |
| the disc's own TPPS.PSARC (121 bytes, one file of 0 bytes) in its place | starts |

## What changed

- `game_film_state` looks at the two on their own: missing, no archive, or not whole. A title with a list is held to
  its size and hash; one without (the US and Asian discs) to where the archive's own table says its last file ends, so a
  cut copy is seen there too.
- They no longer count as the game's missing or wrong files: the launcher lets the game be decrypted, built and played,
  and says so in yellow with the file's size and the right one. Auto detect still prefers a copy with whole ones.
- At the game's start `game_films_stand_in` writes an empty archive (115 bytes, one file of 0 bytes) for each bad one
  into `films` beside the settings, and that folder goes last in `PS3_MODS_DIRS`. The game's own folder is not touched.
  Once the file is whole again the stand-in is deleted.
- Other files not at their size are told with both sizes, in the launcher and the problem report.

## Checked

- EXTRASCIN2 at 0 bytes, a later part of it, and missing: the game starts with the stand-in. With it missing also the
  opening film, the main menu, Options, the profiles and two profiles' menus.
- The whole disc: no stand-in, and one left from before is deleted.
- The launcher's texts in the eight languages and both styles, the problem report's lines, `tests/test_game_find.py`.

Not checked: what the game does when one of the films is chosen. Neither profile here has finished the game, and their
menus do not offer the films.
