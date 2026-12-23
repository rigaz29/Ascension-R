# A language the game does not have

2026-12-23. A mod can add a language to the game's own, instead of putting its lines over the English: `text\id.tsv`
with a first line `# language: Bahasa Indonesia` ([MODDING.md](../MODDING.md)). `modpack.py` makes the rest.

## The game's list

`func_003C4084` reads `/WAD/PS3_BE/LANGS_<title>.TXT` at the start, from the archives and so from the newest update that
has it. The EU disc's:

```
2 fr FRENCH
...
18 en-gb GB_ENGLISH
19 tr TURKISH
20 el GREEK
-bootSelect
-extraVRAM
```

- The number is the PS3's (`CELL_SYSUTIL_LANG_*`; 20 and 21 are the game's own), under 100. The code is free text: it
  goes into the names `R_LANG_<code>.WAD`, `R_LANG_<code>_MP.WAD` and `/MOTD/MOTD_<code>.TXT`. The last word is the
  folder of the voices.
- The language at the first start is the system's, when the list has its number; else a near one (1 for 18 and back, 3
  for 21, 7 for 17), else English. Later it is the save's (`SYSDATA`), whatever the system's. A save whose number has
  left the list, the mod being off, gets English again.
- The text languages go to the Game Text row and the voices to the Speech row, but for 6, 9, 10, 11 and 18, which the
  code keeps out of the second. 11 is the only one of them no release has, so the first added language takes it, and
  Speech stays as it was. More take 12 to 15, which show in Speech as one more English.
- `-subtitlesOn` has the subtitles on at a first start (the Asian disc has it, the EU's has not). A save keeps its own.

## What the pack makes

- `R_LANG_<code>.WAD` and `_MP`: the game's English (EN-GB, else EN) as its newest update makes it, with the mod's lines.
  Whole files, not `.PATCH`: there is no older one under them. A line not translated stays English.
- The name on the Game Text row is entry 15286 + the number, from the table of the language shown. 11 to 15 have none, so
  it is put in, and the counts in the table's first line with it (entries, subtitle cues, other `[[..]]`, lines).
- `MOTD_<code>.TXT`, the English one. Without it Latest News shows what the language before it had. At a first start
  the game takes the news before it reads the list, by a table of its own (11 `zh`, 12 `fi`, 13 `sv`, 14 `da`, 15 `no`),
  so the same goes in under that code too, unless the release has that language.
- The line in every `LANGS_<title>.TXT`, with the English voices, and `-subtitlesOn`.

The port gives the number for `system.language` by the code (`id`), by `mod` (the launcher's "The one a mod adds"), or
by Windows' own language with `auto` (`cellSysutil_add_language`).

## Tested

EU disc 1.12, a new player and an old save: the Game Text row, Latest News, the opening film's subtitles and the first
scene. Not tested: the US and Asian releases, multiplayer, two added languages at once.
