//! The settings file put to the work a script says, for tests/test_rust_launcher.py, which has ps3_settings.c do the
//! same. Lines of fields with a tab between: load, get and set, save.
use launcher_core::settings::Settings;
use std::io::{BufRead, Write};
use std::path::{Path, PathBuf};

fn main() {
    let mut s = Settings::default();
    let mut out = std::io::BufWriter::new(std::io::stdout().lock());
    for line in std::io::stdin().lock().lines() {
        let line = line.unwrap();
        let f: Vec<&str> = line.split('\t').collect();
        match f[0] {
            "load" => s = Settings::load(&PathBuf::from(f[1])).unwrap(),
            "get" => writeln!(out, "{}", s.get(f[1], f[2]).unwrap_or("(none)".into())).unwrap(),
            "set" => s.set(f[1], f[2], f[3]),
            "save" => {
                assert_eq!(s.path(), Path::new(f[1]));
                s.save().unwrap();
            }
            _ => panic!("{line}"),
        }
    }
}
