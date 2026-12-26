# RecompLauncher: one data folder, and the settings since November (2026-12-26)

RecompLauncher's guide (docs/DEVELOPERS.md in elripalda/RecompLauncher) has since asked that a recomp write only in its
own folder: `{data}`, which is `recompdata` there, passed as `RECOMPLAUNCHER_DATA`. `recomplauncher.json` named
`%LOCALAPPDATA%\Ascension-R` for the settings, the saves and the logs, which its Developer tab shows as an error.

## What changed

- **Where files go.** `default_settings_path`: with `RECOMPLAUNCHER_DATA` set, the settings are there, before
  `portable.txt` or a settings file beside the exe. Everything else follows the settings' folder as before (saves, logs,
  mods, `game-code`, the links to the game, `online`); the shader cache goes in its `cache`, which RecompLauncher's save
  copies leave out. Started without RecompLauncher, nothing is different.
- **A moved folder.** The launcher writes `[paths]` elf, vfs and hdd0 whole, so after RecompLauncher moves a game to
  another library they named the old place, and the saves went on there. `moved_paths` takes one that is gone, and is
  what the launcher makes beside the settings, from beside them.
- **The session's log.** RecompLauncher takes stdout into a file of its own, and `session_log` left redirected output
  alone, so a session played from there had no log for Report a problem. Now it has one, and RecompLauncher's crash
  screen shows it (the newest log of `folders.logs`).
- **No update check** with `RECOMPLAUNCHER` set, nor its row in the System tab: RecompLauncher installs each release.
- **Exit code 20** for a file of the game missing. It was 3, which abort() also ends with.
- **The file**: 26 more settings, 120 fps, 144 fps, Unlocked and DLSS among the choices, a Multiplayer group, Open Mods
  Folder. `tests/test_recomplauncher.py` holds it to `s_opt`: keys, defaults and values the same, and a new setting is
  either in it or in the test's list of those left to our own launcher. The online ID and a host's address are, as the
  format has no text field.

## For players who have it already

Their files stay in `%LOCALAPPDATA%\Ascension-R`, and the first start after the update is a first start: the game's
folder, the code, the shaders. The guide rules out copying them over or naming the old place. Saves come back from
RecompLauncher's own copies: it puts a copy's folder N into folder N of today, so `saves` keeps two entries in the old
order. The second was `%LOCALAPPDATA%`'s and is where the game saves now. The first was a portable copy's; its saves come
back into `savedata-portable`, to be moved by hand.

## Checked

- The build started as RecompLauncher starts it (its arguments and variables, stdout into a file), its data folder named
  `rl é [x]\recompdata`, `[paths]` naming a folder that is gone: the game played, and the settings, the log, the shader
  cache and the game's own cache were in the data folder; nothing in `%LOCALAPPDATA%\Ascension-R` or `build\logs` changed.
- The launcher's window the same way: no `update_check.txt`. With `RECOMPLAUNCHER` left out it was there, and the output
  went to the file as before.
- From RecompLauncher's source (60f481b): Uninstall takes a link away without what it leads to. Moving a game to another
  *drive* copies file by file on Windows and stops at a link to a folder, with the game left where it was; on the same
  drive it renames. Not tried in RecompLauncher itself, and neither is putting an old copy of the saves back.
- Not done: Easy Setup (`inputs` and `prepare`).
