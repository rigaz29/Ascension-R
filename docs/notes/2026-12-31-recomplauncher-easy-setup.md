# RecompLauncher's Easy Setup (2026-12-31, issue #135)

RecompLauncher's setup screen asks for the player's copy and gets the game ready, so that Play goes straight into it.
`recomplauncher.json` had the start and the settings; the first set-up was left to Ascension-R's own launcher
([2026-11-15](2026-11-15-recomplauncher.md), "Not done: Level 3"). The issue asks for `game` and `start`: `start` was
there, and `game` is deprecated in their format, for `inputs`.

## `Ascension-R.exe --setup`

`port/launcher_setup.inc`, part of launcher.cpp: the launcher's own functions with no window.

    --setup [--game=<folder>] [--update=<folder>] [--rpcs3=<folder>] [--rap=<file>] [--fetch-rpcs3]

1. The folder is looked at as Browse does, and linked (`game_use`). A disc's update is looked for in the RPCS3 given and
   in the usual places, or taken from `--update`.
2. `GOWA.SELF` is decrypted when there is no `GOWA.elf` yet (`prepare_thread`), with the RPCS3 given, the one the update
   is in, or, with `--fetch-rpcs3`, one downloaded for it and removed again.
3. The game's code is built when it is not there, damaged, or another version's (`kit-build`). Never with Optimise for
   this PC: its training run plays the game in a window.

It prints `progress <0 to 1> <text>`, and at the end `Ready to play`, or `Already built` when nothing was left to do. The
number does not move while it only checks: RecompLauncher runs the step after every release and opens its window once the
number has moved. What fails is the last line. `wrong-input <id> <why>` when it is one of the player's files. The exit
code is 0 or 1. Without `--game` it works on the folder set before.

The settings file is `{data}/ascension-r.ini` (`RECOMPLAUNCHER_DATA`), as when the game starts.

## In recomplauncher.json

- `inputs`: the game's folder (checked by its title ID), and optional ones for the update, RPCS3's folder and the
  digital release's `.rap`.
- `prepare`: the step, one argument for each file, as those not given are left out. `done` is the game's DLL.
- No `keeps_copy`: the game plays from the player's folder, and with it RecompLauncher would offer to delete that.
- An `.iso` is not taken: the program reads a disc from its folder.

## The decryption without a console

The first full run stopped at the decryption. Since the console window went (issue #122, after 0.7.6), the program has
no console when it is opened from Explorer. RPCS3's `--decrypt` shares the console of the program that starts it; with
none it opens its own and waits there for the keys, and never reads its standard input. That is what Wine does too, so
the keys are typed there in both cases now (`run_typed`). No release had this fault.

## Checked

With the EU disc's folder, the 0.7.6 Kit and the new program, started as RecompLauncher starts the step (its variables, no
console, the output in a pipe), on a Ryzen 5 4600H:

- From nothing to `Ready to play`: 3 min 9 s, the update found without being named. Run again: `Already built`, 0.1 s.
- Ended with its process tree after 60 s: no compiler or RPCS3 left running, and the next run finished in 2 min 7 s.
- Play after it: the game's own window, with no launcher before it.
- `GOWA.elf` taken away: decrypted again in 0.9 s, nothing built. A damaged DLL: built again (stopped after 6 s).
- Refused with a reason: a folder without the game, one that is not the update, one that is no RPCS3, and no RPCS3 to
  decrypt with.
- The decryption with the program started without a console, with one of its own and sharing a script's, each with
  RPCS3 0.0.44 and an older one: under 1.2 s each. The new test fails on the code before.
- `recomplauncher.json` against their schema of this day.

Not tried: RecompLauncher itself, Linux (Proton), the digital release, the US and Asian discs, and the download of RPCS3
from this step (the launcher's own, unchanged).
