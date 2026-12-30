# A launcher in Rust, stage 0

An experiment on the branch `rust-launcher`: the launcher as a program of its own, beside `Ascension-R.exe`, whose own
launcher (`port/launcher.cpp`) stays the one that is used. It holds nothing but the settings pages so far; it does not
start the game yet.

## What is there

- `launcher/core`: the settings file, the options and the translations, with no window in it.
  `settings.rs` reads and writes the file byte for byte as `ps3_settings.c` does; `tests/test_rust_launcher.py` feeds
  both the same made-up files and compares every value and the saved bytes.
- `launcher/options.json`: the options, written by `scripts/launcher_options.py` from the tables in `port/launcher.cpp`,
  so that both launchers have one list. 83 settings and 5 game patches. The test fails when it is out of date.
- `port/lang/*.po` is used as it is.
- `launcher/app`: the window. egui for the pages, winit for the window, and `gpu.rs`, about 300 lines, which draws
  egui's triangles with Direct3D 11.

## Which renderer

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

## Not tried

NVIDIA and Intel, 60 Hz, Windows 10, Wine and Proton (the old launcher stays there), other display scales, a screen
reader, a lost device.
