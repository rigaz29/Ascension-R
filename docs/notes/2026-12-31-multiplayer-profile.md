# Where the multiplayer profile is, and that it is kept

No server has a player's experience, unlocks or gear. The game keeps them in two of PSN's per-player slots (TUS), and
here a slot is a file on the player's own PC: `online\np_tus\NPWR00802_00\<Online ID>\slot1.tus` (the profile) and
`slot2.tus` (the match statistics: games, games left early, skill). A community node sees neither.

- **After a match.** Two games on this PC played a whole Bout of Honour: the results page said 1115 and 500 XP, and both
  slot 1 files had those numbers in `scores`, with the level, the experience of each piece of gear and the kills. In a log
  from #122 the slot grew from 8222 to 10590 bytes over an evening, and the next session began with what the last one had
  written.
- **"saving stats failed, IsIdle:0"** still comes after every match. It is another service of the game's; slot 2 is
  written all the same, a moment later, and the skill in it moves.
- **Leaving early.** The game writes slot 2 with one more `QuitCount` before a match and takes it back at the end. A player
  who does nothing is removed, and then nobody gets anything for that match.
- **Written beside, then put in place** (`tus_close` in `sceNpTus.c`). A slot used to be overwritten where it was: a crash
  or a power cut at that moment left half a file, and the game began a new profile.
- **Export zip and Import zip** in the launcher have the profiles too, under `multiplayer/`. Import takes them from anywhere
  in a zip, a hand-made zip of `np_tus` too: a folder named like the title's, in it one named like an Online ID, with
  slots that have the right head. The profile is replaced as a whole, after the backup of what was there, and not while
  another Ascension-R of the same settings is online. An older launcher leaves them out of such a zip and takes the saves.
- A profile is its Online ID's. The launcher says whose it is when the settings have another one.

Export and import were tried with ten made-up cases (into nothing, over an older one, profiles alone, damaged slots, the
same one twice, a file in use, a zip without any). Not tried: the settings on another drive than the saves.
