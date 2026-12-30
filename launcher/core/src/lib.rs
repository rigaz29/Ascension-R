//! What the launcher knows and does, without its window: the settings file, the settings it offers, the languages, the
//! game's folder and whether the game is ready to play.
//!
//! The game and the launcher in C++ (port/launcher.cpp) read and write the same files, so what is here gives the same
//! results as theirs. tests/test_rust_launcher.py puts both to the same work and compares.

pub mod game;
pub mod i18n;
pub mod keys;
pub mod online;
pub mod options;
pub mod place;
pub mod ready;
pub mod settings;
