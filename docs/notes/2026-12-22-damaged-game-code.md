# The launcher closes at Play and no game opens: a damaged ascension_game.dll (#93)

A 0.4.5 Kit: the game's code was built, Play closed the launcher, and nothing followed, every time. The report had no
crash, no log of a failed start, and a `build.log` that ended at 200 of 214 files compiled.

## What it was

The log's last 404 bytes were zeros, about what the last lines of a finished build take. Windows keeps a file's new size
and name before its contents are on the disk, so a PC that stops right after a build has files with zeros where nothing
was written yet. The DLL is written in the same seconds. That the PC stopped is read from this alone, and the player's
DLL is not in the report.

The rest reproduces. Of four copies of the DLL with parts zeroed, three were not loaded (errors 193 and 998), and the
program ended without a word. `ascension_game.ini`, a few hundred bytes, still named the right version, so the launcher
took the code for built and never built it again. The fourth, with zeros in its middle, loaded.

## What changed

- **The build** (`gowa.py`, `put_on_disk`): the DLL is on the disk itself before it takes its name, and the .ini, with the
  DLL's size and SHA-256, after it.
- **Play** (`game_module_check`): size, SHA-256, and whether Windows loads it. The hash takes 0.04 s here. A damaged DLL is
  built again at once, with a toast. One that is whole and still not loaded is named in the ready check with Windows's
  error: building it again would make the same file. With the launcher switched off, either opens it.
- **A DLL that fails after that** gets a message box.
- **Session logs**: `[start] playing` when the launcher is done, `[start] not started: ...` with the reason. A log with
  either and no game in it is kept apart from those of the launcher alone (the two newest), goes into a report beside the
  played sessions, and has the next launcher offer one. A crash of the launcher itself is now called one.
- The launcher's lines were still in the program's buffer when an error was written to the same log, so the error landed in
  the middle of another line. They go out first now.

## Tested

With the Kit's program and a folder of its own: a whole DLL, with and without a hash in its .ini, plays; one cut short,
zeroed at the end or in the middle is built again (the middle one to its end, 4 minutes, and the game opened); one that matches its hash and does not load is named. Reports from
made-up logs, 0.4.5's among them. `tests/test_kit_on_disk.py`.
