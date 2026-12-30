//! What the launcher knows and does, without its window: the settings file, the settings it offers and the languages.
//!
//! The game and the launcher in C++ (port/launcher.cpp) read and write the same files, so what is here gives the same
//! results as theirs. tests/test_rust_launcher.py puts both to the same work and compares.

pub mod i18n;
pub mod options;
pub mod settings;
