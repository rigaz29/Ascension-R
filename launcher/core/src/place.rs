//! Where the program, its settings and the game are (main.cpp's rules and launcher.cpp's defaults).

use crate::game::{link_target, title_of};
use crate::options::Options;
use crate::settings::Settings;
use std::env::var_os;
use std::path::{Path, PathBuf};

/// What the port's own headers say, so that it is said once.
fn define(header: &'static str, name: &str) -> Option<&'static str> {
    let rest = header.lines().find_map(|l| l.strip_prefix("#define ")?.strip_prefix(name)?.strip_prefix(' '))?;
    Some(rest.trim().split("  ").next()?.trim().trim_matches('"'))
}
const VERSION_H: &str = include_str!("../../../port/version.h");
pub fn version() -> &'static str {
    define(VERSION_H, "AR_VERSION").unwrap_or_default()
}
/// Which changed defaults a settings file has been through.
pub fn defaults_form() -> &'static str {
    define(VERSION_H, "GOWA_DEFAULTS_FORM").unwrap_or_default()
}
pub fn module_abi() -> i64 {
    define(include_str!("../../../port/game_module.h"), "GAME_MODULE_ABI").and_then(|v| v.parse().ok()).unwrap_or(-1)
}
/// The first line of <cache>.dxil.prebuilt.done.
pub fn shaders_for() -> String {
    let d = define(VERSION_H, "AR_SHADERS_FOR").unwrap_or_default();
    d.replace("\" AR_VERSION \"", version())
}

fn set(name: &str) -> Option<PathBuf> {
    var_os(name).filter(|v| !v.is_empty()).map(PathBuf::from)
}

/// RecompLauncher installs each release itself.
pub fn under_recomplauncher() -> bool {
    set("RECOMPLAUNCHER").is_some()
}

/// The settings file of the program in this folder.
pub fn settings_path(program: &Path) -> PathBuf {
    const NAME: &str = "ascension-r.ini";
    if let Some(d) = set("RECOMPLAUNCHER_DATA") {
        return d.join(NAME);
    }
    let here = program.join(NAME);
    if [NAME, "gowa.ini", "portable.txt"].iter().any(|n| program.join(n).exists()) {
        // The name before the rename: copied once, and the old file is left as it is.
        if !here.exists() {
            let _ = std::fs::copy(program.join("gowa.ini"), &here);
        }
        return here;
    }
    set("LOCALAPPDATA").map_or(here, |l| l.join("Ascension-R").join(NAME))
}

/// A folder portable.txt marks, with none of the program's files yet, and files elsewhere: Ascension-R.exe asks whether
/// to copy them, before anything is written here.
pub fn portable_asks(program: &Path) -> bool {
    let has = |n: &str| program.join(n).exists();
    has("portable.txt")
        && !["ascension-r.ini", "gamedata", "game-code", "GOWA.elf"].iter().any(|n| has(n))
        && set("LOCALAPPDATA").is_some_and(|l| l.join("Ascension-R\\ascension-r.ini").exists())
}

/// A path as the settings write it, with Windows' slashes.
pub fn path(v: &str) -> PathBuf {
    v.replace('/', "\\").into()
}

/// The settings file's folder.
pub fn data_dir(s: &Settings) -> PathBuf {
    let p = path(&s.path().to_string_lossy());
    p.parent().filter(|d| !d.as_os_str().is_empty()).unwrap_or(Path::new(".")).to_owned()
}

/// The settings file, with the port's defaults under it and what a new version or place changes.
pub fn load(file: &Path, options: &Options) -> std::io::Result<Settings> {
    let mut s = Settings::load(file)?;
    let dir = data_dir(&s);
    s.set_default("system", "esc_quits", "off");
    s.set_default("system", "save_backups", "5");
    for k in &options.keyboard {
        s.set_default("keyboard", &k.key, &k.default);
    }
    let cache = if set("RECOMPLAUNCHER_DATA").is_some() { dir.join("cache") } else { dir.clone() };
    s.set_default("graphics", "shader_cache", &cache.join("d3d12_shader_cache.bin").to_string_lossy());

    // Form 1: graphics.driver_warm, vertex up to 0.7.0, is all.
    if file.exists() && s.get("launcher", "defaults").and_then(|v| v.parse::<i64>().ok()).unwrap_or(0) < 1 {
        if s.get("graphics", "driver_warm").is_some_and(|v| v.eq_ignore_ascii_case("vertex")) {
            s.set("graphics", "driver_warm", "all");
        }
        s.set("launcher", "defaults", defaults_form());
    }
    // The settings' folder moved: what the launcher makes beside them is taken from there.
    for (key, tail) in [("elf", "\\GOWA.elf"), ("vfs", "\\vfs"), ("hdd0", "\\gamedata\\dev_hdd0")] {
        let Some(was) = s.get("paths", key).filter(|v| !v.is_empty()).map(|v| path(&v)) else { continue };
        let now = dir.join(&tail[1..]);
        if !was.exists() && was.to_string_lossy().to_lowercase().ends_with(&tail.to_lowercase()) && now.exists() {
            s.set("paths", key, &now.to_string_lossy());
        }
    }
    Ok(s)
}

/// The two links to the game: `<vfs>\PS3_GAME`, and `<hdd0>\game\<id>`, a disc's update.
pub struct Links {
    pub game: PathBuf,
    pub update: PathBuf,
    pub hdd0: PathBuf,
}

pub fn links(s: &Settings) -> Links {
    let of = |key, own: &str| {
        let v = s.get("paths", key).filter(|v| !v.is_empty());
        v.map_or_else(|| data_dir(s).join(own), |v| path(&v))
    };
    let (game, hdd0) = (of("vfs", "vfs").join("PS3_GAME"), of("hdd0", "gamedata\\dev_hdd0"));
    Links { update: hdd0.join("game").join(title_of(&game).id), game, hdd0 }
}

/// Where a link leads; a real folder, or none, is itself.
pub fn leads(link: &Path) -> PathBuf {
    link_target(link).unwrap_or_else(|| link.into())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_headers_are_read() {
        assert!(version().split('.').count() == 3 && version().starts_with(|c: char| c.is_ascii_digit()), "{}", version());
        assert_eq!(shaders_for(), format!("Ascension-R {} shaders 1", version()));
        assert!(module_abi() >= 25);
        assert_eq!(defaults_form(), "1");
    }
}
