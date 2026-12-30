# A launcher in Rust

An experiment on the branch `rust-launcher`: the launcher as a program of its own, beside `Ascension-R.exe`, whose own
launcher (`port/launcher.cpp`) stays the one that is used. It starts the game and has every setting; what it lacks is
done in the other launcher, which it opens ("The full launcher").

## Stage 0: the settings, and which renderer

- `launcher/core`: the settings file, the options and the translations, with no window in it.
  `settings.rs` reads and writes the file byte for byte as `ps3_settings.c` does; `tests/test_rust_launcher.py` feeds
  both the same made-up files and compares every value and the saved bytes.
- `launcher/options.json`: the options, written by `scripts/launcher_options.py` from the tables in `port/launcher.cpp`,
  so that both launchers have one list. 83 settings and 5 game patches. The test fails when it is out of date.
- `port/lang/*.po` is used as it is.
- `launcher/app`: the window. egui for the pages, winit for the window, and `gpu.rs`, about 300 lines, which draws
  egui's triangles with Direct3D 11.

### Which renderer

egui's framework has two, OpenGL (glow) and wgpu. Both were measured, and neither will do, so a third was written.
Windows 11, RX 6700 XT, 120 Hz, window 1120x720, the same settings file, one launcher after another. Scrolling is 50
wheel notches over 2.5 seconds; the CPU is in cycles, against one core.

| | C++ launcher | glow | wgpu (Direct3D 12) | own Direct3D 11 |
|---|---|---|---|---|
| Until the window is there | 84 ms | 213 ms | 399 ms | 94 ms |
| Working set at the start | 58 MB | 78 MB | 262 MB | 47 MB |
| Private memory at the start | 197 MB | 161 MB | 499 MB | 31 MB |
| CPU with nothing to do | 4.1% | 0.0% | 99.7% | 0.0% |
| CPU while scrolling | 21% | 6% | 48% | 6% |
| Between two frames while scrolling, median | 8.3 ms | 46 ms | 8.3 ms | 8.3 ms |
| The program | in the game's | 6.0 MB | 9.2 MB | 5.1 MB |

- The C++ launcher does more: the moving picture, the ready check, mods, trophies. Its numbers are a guide, not a race,
  and the Rust one's will rise as it gets those.
- The C++ launcher's 8.3 ms is from `2026-12-30-launcher-smooth.md`, not from this run.
- wgpu on Vulkan is at rest with nothing to do, unlike on Direct3D 12. Its memory was not measured.
- Why glow waits 46 ms and wgpu never rests was not looked into.

The swap chain flips, one frame ahead at most, and the frame waits for the screen before it reads the input. When the
graphics device is lost, the device and egui's context are made anew.

## Stage 1: Play

- **Play** runs `Ascension-R.exe --set launcher.show=off`, and the window closes. The full launcher is the same with
  `on`. Nothing in the game changed for it: its own checks at the start still run.
- **The game's folder** (`core/src/game.rs`, `ready.rs`, `place.rs`) is judged as `port/game_find.cpp` and the launcher
  do it. `tests/test_rust_launcher.py` runs the finder's own tests against both and compares the 78 answers. Finding a
  game, decrypting it and building its code are stage 2: until then Play opens the full launcher for them.
- **One difference on purpose**: with a decrypted `GOWA.elf` left and the game's folder gone, the C++ launcher starts a
  game with nothing to read. This one says to set the folder.
- **Keyboard keys**: the sheet of 24 bindings. A key is taken from Windows' messages before winit sees it
  (`window.rs`), so that it has the name the game gives it, left and right Shift and Ctrl apart.
- **Search** (Ctrl+K): every setting by its name or its description, in the language shown or in English.
- **Ready check**, presets, warnings under the settings, notes on the Multiplayer page: the C++ launcher's texts. The
  nine texts of its own are in `launcher/lang`; a test looks that every language has them.

Not as in the full launcher: the picture on the Play page does not move, this PC is not shown to other players while
only this window is open, and the game opens on Windows' main screen, not on the launcher's.

Measured as above, with stage 1 in it, one launcher after the other:

| | C++ launcher | Rust |
|---|---|---|
| Until the window is there | 84 ms | 95 ms |
| Working set at the start / after every page | 65 / 71 MB | 55 / 60 MB |
| Private memory at the start / after every page | 199 / 218 MB | 37 / 44 MB |
| CPU with nothing to do | 4.1% | 0.0% |
| CPU while scrolling | 21% | 7% |

Between two frames while scrolling: median 8.3 ms, 95% within 8.4 ms, the longest of 320 was 30 ms.

Tried: Play to the game's first screen, the full launcher, the refusals (no game, no host's address), saving, the keys,
seven languages.

## Not tried

A real controller, NVIDIA and Intel, 60 Hz, Windows 10, Wine and Proton (the other launcher stays there), other display scales, a screen
reader, a lost device.
