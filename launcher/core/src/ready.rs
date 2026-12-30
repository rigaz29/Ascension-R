//! Whether the game is ready to play, and what the Play page and the notes under the settings say (launcher.cpp's ready
//! check). Reads only: what is missing is seen to by the launcher in Ascension-R.exe.

use crate::game::{self, Finder, Info, State};
use crate::i18n::{Texts, put};
use crate::options::{Opt, Options};
use crate::settings::Settings;
use crate::place;
use std::fs;
use std::io::Read;
use std::path::{Path, PathBuf};

/// The game's own code, which the Kit builds on this PC (port/game_module_host.c).
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default)]
pub enum Code {
    #[default]
    Here,
    NotBuilt,
    OtherVersion,
    NoKit,
    /// Built, but without Optimise for this PC.
    NotOptimised,
    /// Built for AVX2, which this CPU does not have.
    OtherCpu,
}

/// The pixel shaders built ahead of play.
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default)]
pub enum Shaders {
    #[default]
    None,
    Some,
    All,
}

/// What the files say; read on a thread of its own.
#[derive(Default, Clone)]
pub struct Ready {
    pub game: Info,
    pub elf: Option<String>,
    pub elf_ok: bool,
    /// Something is where the link to the game should be.
    pub set: bool,
    pub code: Code,
    optimised: bool,
    /// A build that stopped left its work.
    partly: bool,
    pub profiles: usize,
    pub shaders: Shaders,
    /// The AMD FSR upscalers the last sessions used: what was asked for, and the version it was.
    pub fsr: Vec<(String, String)>,
    /// ANR FG's files are here, and what they call themselves.
    pub anr: Option<String>,
    pub dlss: bool,
}

/// What this PC has.
#[derive(Default, Clone)]
pub struct Machine {
    /// The graphics cards: the fast one, and the one that saves power where that is another.
    pub gpus: Vec<Gpu>,
    /// How many controllers, and the first one's name.
    pub pads: (usize, String),
}
#[derive(Clone, PartialEq, Eq, Debug)]
pub struct Gpu {
    pub name: String,
    pub vendor: u32,
}
pub const NVIDIA: u32 = 0x10DE;
pub const AMD: u32 = 0x1002;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Level {
    Ok,
    Info,
    Warn,
    Bad,
}

pub struct Line {
    pub level: Level,
    pub text: String,
    /// A button after it, for what the full launcher does.
    pub act: Option<&'static str>,
}
fn line(level: Level, text: impl Into<String>) -> Line {
    Line { level, text: text.into(), act: None }
}

fn first_line(p: &Path) -> String {
    let text = fs::read(p).unwrap_or_default();
    String::from_utf8_lossy(text.split(|&c| c == b'\n').next().unwrap_or_default()).trim_end_matches('\r').to_owned()
}

fn ini_line(text: &str, key: &str) -> Option<String> {
    text.lines().filter_map(|l| l.strip_prefix(key)?.strip_prefix(" = ")).next_back().map(str::to_owned)
}

/// game_module_state, but for a program with neither a Kit nor a DLL: the game's code is in it (a build of one's own).
/// Whether the DLL is damaged the program sees itself at its start.
fn code(program: &Path, data: &Path, avx2: bool) -> (Code, bool) {
    if program.join("ascension_game.dll").exists() {
        return (Code::Here, true);
    }
    let kit = first_line(&program.join("kit\\kit-id.txt"));
    let built = data.join("game-code");
    if !built.join("ascension_game.dll").exists() {
        return (if kit.is_empty() { Code::Here } else { Code::NotBuilt }, true);
    }
    let said = fs::read(built.join("ascension_game.ini")).ok();
    let text = String::from_utf8_lossy(said.as_deref().unwrap_or_default()).into_owned();
    let optimised = ini_line(&text, "pgo").is_some_and(|v| !v.starts_with("off"));
    let abi = ini_line(&text, "abi").and_then(|v| v.trim().parse().ok()).unwrap_or(-1i64) == place::module_abi();
    let for_avx2 = ini_line(&text, "cpu").is_none_or(|v| v != "avx");
    let state = if for_avx2 && !avx2 {
        if kit.is_empty() { Code::NoKit } else { Code::OtherCpu }
    } else if kit.is_empty() {
        if abi || said.is_none() { Code::Here } else { Code::NoKit }
    } else if abi && ini_line(&text, "kit").is_some_and(|k| k == kit) {
        Code::Here
    } else {
        Code::OtherVersion
    };
    (state, optimised)
}

/// AVX2 and FMA3, as cpu_check.c asks for them.
fn has_avx2() -> bool {
    let as_if = std::env::var("GOWA_CPU").unwrap_or_default().to_ascii_lowercase();
    as_if != "avx" && as_if != "none" && is_x86_feature_detected!("avx2") && is_x86_feature_detected!("fma")
}

/// rsx_d3d12_prebuilt_current's header: its form's name, its size, the texts' form, the compile flags, the compiler.
const PREBUILT: [u8; 24] = *b"GWFPBLD2\x20\0\0\0\x02\0\0\0\0\0\0\0\x01\0\0\0";

fn shaders(cache: &str) -> Shaders {
    if cache.is_empty() || cache.eq_ignore_ascii_case("off") {
        return Shaders::None;
    }
    let beside = |tail: &str| place::path(&format!("{cache}{tail}"));
    let mut head = [0; 32];
    let whole = fs::File::open(beside(".dxil.prebuilt")).and_then(|mut f| f.read_exact(&mut head)).is_ok();
    if !whole || head[..24] != PREBUILT {
        return Shaders::None;
    }
    let done = fs::read(beside(".dxil.prebuilt.done")).unwrap_or_default();
    let all = done.split_inclusive(|&c| c == b'\n').next() == Some(format!("{}\n", place::shaders_for()).as_bytes());
    if all { Shaders::All } else { Shaders::Some }
}

/// What the last sessions' logs say of AMD FSR: "[fsr3] upscaler: 4.1.2", and ", as asked (3.1)" after a pinned one.
fn fsr_seen(logs: &Path) -> Vec<(String, String)> {
    let mut names: Vec<PathBuf> = fs::read_dir(logs).into_iter().flatten().flatten().map(|e| e.path()).collect();
    names.retain(|p| {
        let n = p.file_name().unwrap_or_default().to_string_lossy();
        n.starts_with("session-") && n.ends_with(".log")
    });
    names.sort();
    names.iter().rev().take(5).filter_map(|p| {
        // The line comes with the first scene.
        let mut log = Vec::new();
        fs::File::open(p).ok()?.take(2 << 20).read_to_end(&mut log).ok()?;
        fsr_of(&String::from_utf8_lossy(&log))
    }).collect()
}
fn fsr_of(log: &str) -> Option<(String, String)> {
    let l = log.split_once("[fsr3] upscaler: ")?.1.lines().next()?.trim_end();
    Some(l.split_once(", as asked (").map_or((String::new(), l.into()), |(v, asked)| {
        (asked.split(')').next().unwrap_or_default().into(), v.into())
    }))
}

pub fn check(s: &Settings, program: &Path) -> Ready {
    let (links, data) = (place::links(s), place::data_dir(s));
    let mut r = Ready { set: links.game.exists(), ..Default::default() };
    r.game = Finder::default().probe(&place::leads(&links.game), Some(&place::leads(&links.update)));
    let there = |p: &Path| p.is_file();
    let mut elf = s.get("paths", "elf").filter(|e| !e.is_empty());
    if r.game.state == State::NoElf {
        // Decrypted by the launcher: the game's folder is only read.
        let own = data.join("GOWA.elf");
        if game::elf_ok(&own) {
            r.game.state = State::Ok;
            elf = Some(own.to_string_lossy().into());
        }
    }
    if r.game.state == State::Ok && !elf.as_ref().is_some_and(|e| there(&place::path(e))) {
        let (own, update) = (links.game.join("USRDIR\\GOWA.elf"), links.update.join("USRDIR\\GOWA.elf"));
        elf = Some(if !there(&own) && there(&update) { update } else { own }.to_string_lossy().into());
    }
    // No game there, or not the whole of it: nothing is played from it, whatever was decrypted before. (The launcher in
    // Ascension-R.exe has only the second, and starts the game with nothing to read.)
    r.elf_ok = elf.as_ref().is_some_and(|e| there(&place::path(e))) && r.game.state >= State::NoElf;
    r.elf = elf;
    (r.code, r.optimised) = code(program, &data, has_avx2());
    r.partly = data.join("game-code\\work").exists();
    let title = game::title(&r.game.title_id).unwrap_or_else(|| game::title_of(&links.game));
    let prefix = format!("{}-PROFDATA-", title.saves).to_lowercase();
    r.profiles = fs::read_dir(links.hdd0.join("home\\00000001\\savedata")).into_iter().flatten().flatten()
        .filter(|e| e.path().is_dir() && e.file_name().to_string_lossy().to_lowercase().starts_with(&prefix))
        .count();
    r.shaders = shaders(&s.get("graphics", "shader_cache").unwrap_or_default());
    r.fsr = fsr_seen(&data.join("logs"));
    let anr = program.join(place::path(&s.get("graphics", "anr_dll").unwrap_or("anr\\nvngx_dlssg.dll".into())));
    r.anr = anr.is_file().then(|| first_line(&anr.with_file_name("ascension-r-anr.txt")).trim_end().into());
    r.dlss = ["dlss", ""].iter().any(|d| program.join(d).join("nvngx_dlss.dll").exists());
    r
}

fn is(o: &Options, section: &str, key: &str, value: &str) -> bool {
    o.find(section, key).is_some_and(|o| o.cur.eq_ignore_ascii_case(value))
}
fn on(o: &Options, section: &str, key: &str) -> bool {
    o.find(section, key).is_some_and(Opt::on)
}

impl Ready {
    pub fn code(&self, o: &Options) -> Code {
        let wanted = self.code == Code::Here && !self.optimised && on(o, "launcher", "optimise");
        if wanted { Code::NotOptimised } else { self.code }
    }

    /// The game's line of the ready check.
    fn game_line(&self, o: &Options, t: &Texts) -> Line {
        let g = &self.game;
        if self.elf_ok && self.code(o) != Code::Here {
            let (level, text) = match self.code(o) {
                Code::NotBuilt if self.partly => (Level::Warn, "The game's code is partly built"),
                Code::NotBuilt => (Level::Warn, "The game's code is not built yet"),
                Code::OtherVersion => (Level::Warn, "The game's code is from another version"),
                Code::NotOptimised => (Level::Warn, "The game's code is built without Optimise for this PC"),
                Code::OtherCpu => (Level::Warn, "The game's code is built for another CPU"),
                _ => (Level::Bad, "No Kit folder to build the game's code with"),
            };
            return Line { act: (level == Level::Warn).then_some("Build"), ..line(level, t.t(text)) };
        }
        if !self.elf_ok {
            let text = match g.state {
                State::NoElf => "Not decrypted yet (System tab)",
                State::Incomplete if g.missing > 0 => "Game files missing (System tab)",
                State::Incomplete => "Wrong game files (System tab)",
                State::OtherBuild if g.other_version => "Not version 1.12 (System tab)",
                _ => "Game not found",
            };
            return Line { act: Some("Find game"), ..line(Level::Bad, t.t(text)) };
        }
        if g.state == State::OtherBuild {
            let other = if g.other_version { "Game found, but not version 1.12" } else { "Game found, but another GOWA.elf" };
            line(Level::Warn, t.t(other))
        } else if g.changed > 0 {
            line(Level::Warn, t.t("A game file was changed (System tab)"))
        } else if g.films_bad > 0 {
            line(Level::Warn, t.t("Game found, without its extra films (System tab)"))
        } else {
            let id = if g.title_id.is_empty() { "GOWA.elf" } else { &g.title_id };
            line(Level::Ok, put(t.t("Game found: %ls %ls"), &[id.into(), g.version().into()]))
        }
    }

    /// What the game's folder holds, under its row on the System page.
    pub fn status(&self, t: &Texts) -> (Level, String) {
        let g = &self.game;
        let of = |text: &str| put(t.t(text), &[g.title_id.clone(), g.version().into()]);
        match g.state {
            State::Ok if g.changed > 0 => (Level::Warn, g.changed_text(t)),
            State::Ok if g.films_bad > 0 => (Level::Warn, g.films_text(t)),
            State::Ok => (Level::Ok, of("God of War: Ascension \u{b7} %ls \u{b7} %ls")),
            State::OtherBuild if g.other_version => {
                (Level::Bad, of("That is %ls %ls. This port runs version 1.12: install the game's update first"))
            }
            State::OtherBuild => {
                (Level::Warn, of("%ls %ls, but not the GOWA.elf this port was made from: it may not run"))
            }
            State::Incomplete => (Level::Bad, g.files_text(t)),
            State::NoElf => (Level::Bad, t.t(if g.disc {
                "The update's GOWA.SELF is encrypted: RPCS3 can decrypt it, or choose your own GOWA.elf"
            } else {
                "GOWA.SELF is encrypted: this needs RPCS3 and the license file (.rap), or your own GOWA.elf"
            }).into()),
            State::OtherTitle => {
                let args = [g.title_id.clone(), g.version().into(), game::titles_text()];
                (Level::Bad, put(t.t("That is %ls %ls. This port runs %ls 1.12"), &args))
            }
            State::None => (Level::Bad, t.t("No game there. Auto detect looks on every disk, or Browse to its folder").into()),
        }
    }

    pub fn folder(&self, t: &Texts) -> String {
        let shown = |p: &Path| p.to_string_lossy().into_owned();
        if !self.set {
            t.t("Not set").into()
        } else if self.game.update.as_os_str().is_empty() || !self.game.disc {
            shown(&self.game.dir)
        } else {
            put(t.t("%ls  \u{b7}  update: %ls"), &[shown(&self.game.dir), shown(&self.game.update)])
        }
    }

    /// Why Play cannot start the game; nothing where it can, or where the full launcher sees to it.
    pub fn needed(&self) -> &'static str {
        match self.game.state {
            State::Incomplete => "Not the whole game: see the System tab",
            State::OtherBuild if self.game.other_version => "Not version 1.12: see the System tab",
            _ => "Set the game's folder first",
        }
    }

    pub fn lines(&self, o: &Options, m: &Machine, t: &Texts) -> Vec<Line> {
        let mut out = vec![self.game_line(o, t)];
        out.push(match self.profiles {
            0 => line(Level::Warn, t.t("No saves yet: a new game makes one")),
            1 => line(Level::Ok, put(t.t("Saves: %d profile"), &["1".into()])),
            n => line(Level::Ok, put(t.t("Saves: %d profiles"), &[n.to_string()])),
        });
        out.push(match m.chosen(o) {
            Some(g) => line(Level::Ok, put(t.t("Graphics: %ls"), &[g.name.clone()])),
            None => line(Level::Bad, put(t.t("Graphics: %ls"), &[t.t("no Direct3D adapter found").into()])),
        });
        let patches = || o.all.iter().filter(|o| o.section == "patches");
        let counts = [patches().filter(|o| o.on()).count(), patches().count()].map(|n| n.to_string());
        out.push(line(Level::Ok, put(t.t("Game patches: %d of %d on"), &counts)));
        let (pads, name) = &m.pads;
        out.push(match pads {
            _ if is(o, "input", "device", "keyboard") => line(Level::Info, t.t("Keyboard and mouse (Controls tab)")),
            0 if is(o, "input", "device", "pad") => {
                line(Level::Warn, t.t("No controller found (Controls: controller only)"))
            }
            0 => line(Level::Info, t.t("No controller: keyboard and mouse")),
            1 => line(Level::Ok, put(t.t("Controller: %ls"), std::slice::from_ref(name))),
            n => line(Level::Ok, put(t.t("Controller: %ls, and %d more"), &[name.clone(), (n - 1).to_string()])),
        });
        let build = |text: &str| Line { act: Some("Build"), ..line(Level::Info, t.t(text)) };
        out.push(match self.shaders {
            _ if !on(o, "graphics", "shader_prebuild") => line(Level::Info, t.t("Pixel shaders compiled as you play")),
            Shaders::All => line(Level::Ok, t.t("Pixel shaders built ahead")),
            Shaders::Some => build("Pixel shaders partly built"),
            Shaders::None => build("Pixel shaders not built yet"),
        });
        out.push(self.scaling_line(o, m, t));
        out
    }

    /// The files a choice needs and has not: the text that says so, and the button that gets them.
    fn missing(&self, o: &Options, m: &Machine, key: &str) -> Option<(&'static str, Option<&'static str>)> {
        if key == "frame_generation" && is(o, "graphics", key, "anr") && self.anr.is_none() {
            Some(("ANR FG's files are not here yet", Some("Get ANR")))
        } else if key == "scaling" && is(o, "graphics", key, "dlss") {
            if !m.maybe_rtx(o) {
                Some(("DLSS needs an RTX card: AMD FSR instead", None))
            } else {
                (!self.dlss).then_some(("DLSS's DLL is not here yet", Some("Get DLSS")))
            }
        } else {
            None
        }
    }

    /// A warning under a setting's line.
    pub fn warning(&self, opt: &Opt, o: &Options, m: &Machine, view: f32, t: &Texts) -> Option<String> {
        if opt.section != "graphics" {
            return None;
        }
        if let Some((text, _)) = self.missing(o, m, &opt.key) {
            return Some(t.t(text).into());
        }
        if opt.key != "scaling" || !opt.cur.eq_ignore_ascii_case("dlss") {
            return None;
        }
        // DLSS with nothing to scale up (DLAA) costs frames where most pick it to win some.
        let scale = &o.find("graphics", "render_scale")?.cur;
        let full = view * 0.99;
        let scene = if scale.eq_ignore_ascii_case("native") { view } else { 720.0 * scale.parse::<f32>().unwrap_or(0.0) };
        let lower = [(1440.0, "1440p"), (1080.0, "1080p"), (720.0, "720p")].into_iter().find(|l| l.0 < full)?.1;
        let text = "DLSS makes the picture cleaner here, but the game slower: the internal resolution is not below the \
                    window's (DLAA). For more frames a second set Internal resolution to %ls.";
        (scene >= full).then(|| put(t.t(text), &[lower.into()]))
    }

    /// The scaling; with AMD FSR the version a last session asked as this one asks had.
    fn scaling_line(&self, o: &Options, m: &Machine, t: &Texts) -> Line {
        let missing = |key| self.missing(o, m, key).map(|(text, act)| Line { act, ..line(Level::Warn, t.t(text)) });
        if let Some(l) = missing("frame_generation").or_else(|| missing("scaling")) {
            return l;
        }
        let anr = is(o, "graphics", "frame_generation", "anr");
        let tail = if anr {
            let label = self.anr.as_deref().unwrap_or_default();
            put(t.t(" + ANR FG%hs%hs"), &[if label.is_empty() { "" } else { " " }.into(), label.into()])
        } else if is(o, "graphics", "frame_generation", "on") {
            t.t(" + FSR frames").into()
        } else if m.has(NVIDIA) && o.find("graphics", "reflex").is_some_and(|r| !r.cur.eq_ignore_ascii_case("off")) {
            t.t(" + Reflex").into()
        } else if m.has(AMD) && on(o, "graphics", "anti_lag") {
            t.t(" + Anti-Lag 2").into()
        } else {
            String::new()
        };
        if is(o, "graphics", "scaling", "dlss") {
            return line(Level::Ok, put(t.t("Upscaling: NVIDIA DLSS (beta)%ls"), &[tail]));
        }
        if !is(o, "graphics", "scaling", "fsr3") {
            let name = o.find("graphics", "scaling").map_or("", Opt::name);
            return line(Level::Info, put(t.t("Scaling: %ls%ls"), &[t.t(name).into(), tail]));
        }
        let want = o.find("graphics", "fsr_version").map_or("", |v| if v.cur.eq_ignore_ascii_case("auto") { "" } else { &v.cur });
        let version = self.fsr.iter().find(|f| f.0 == want).map_or(want, |f| &f.1);
        line(Level::Ok, if !version.is_empty() {
            put(t.t("Upscaling: AMD FSR %ls%ls"), &[version.into(), tail])
        } else {
            let tail = if tail.is_empty() { t.t(", the newest the card has").into() } else { tail };
            put(t.t("Upscaling: AMD FSR%ls"), &[tail])
        })
    }
}

impl Machine {
    pub fn has(&self, vendor: u32) -> bool {
        self.gpus.iter().any(|g| g.vendor == vendor)
    }

    /// The card the game will use.
    pub fn chosen(&self, o: &Options) -> Option<&Gpu> {
        let low = is(o, "graphics", "gpu", "integrated");
        self.gpus.get(low as usize).or(self.gpus.first())
    }

    /// One of NVIDIA's RTX cards, which DLSS runs on, or not known.
    fn maybe_rtx(&self, o: &Options) -> bool {
        self.chosen(o).is_none_or(|g| {
            let n = g.name.to_lowercase();
            (n.contains("nvidia") || n.contains("quadro")) && n.contains("rtx")
        })
    }

    /// Whether a setting is one this PC has: Reflex is NVIDIA's, Anti-Lag 2 AMD's, and a choice of cards takes two.
    pub fn shows(&self, o: &Opt) -> bool {
        match o.key.as_str() {
            "reflex" => self.has(NVIDIA),
            "anti_lag" => self.has(AMD),
            "gpu" => self.gpus.len() == 2,
            "update_check" => !place::under_recomplauncher(),
            // How the window of the launcher in C++ looks.
            "style" | "effects" => false,
            _ => true,
        }
    }

    /// The line under a setting, where it is not the same on every PC.
    pub fn desc(&self, o: &Opt, t: &Texts) -> Option<String> {
        match (&o.key[..], &self.gpus[..]) {
            ("gpu", [fast, low]) => {
                let text = "Discrete: %s. Integrated: %s, slower, but it uses less power and makes less heat.";
                Some(put(t.t(text), &[fast.name.clone(), low.name.clone()]))
            }
            _ => o.desc.as_ref().map(|d| t.t(d).into()),
        }
    }
}

/// The height the game's picture will have: in a window of the size chosen, or on the whole screen. Pixels.
pub fn view_height(o: &Options, screen: (f32, f32), scale: f32) -> f32 {
    let size = o.find("display", "window_size").and_then(|o| {
        let (w, h) = o.cur.split_once('x')?;
        Some((w.trim().parse::<f32>().ok()?, h.trim().parse::<f32>().ok()?)).filter(|s| s.0 >= 320.0 && s.1 >= 180.0)
    });
    let (w, h) = if is(o, "display", "mode", "borderless") { screen } else { size.unwrap_or((1280.0 * scale, 720.0 * scale)) };
    h.min(w * 9.0 / 16.0)
}

/// The notes under the Multiplayer settings.
pub fn online_notes(o: &Options, lan: &str, t: &Texts) -> Vec<String> {
    let mut out = Vec::new();
    if is(o, "online", "mode", "auto") {
        out.push(t.t("Auto finds the other players through the BitTorrent DHT and on this PC's network: anyone who looks for \
                      Ascension-R players there can see this PC's address while the game is open on Auto. Windows may ask to \
                      let Python through: allow it. Who is online now shows in the full launcher.").into());
    }
    if is(o, "online", "mode", "host") {
        let at = if lan.is_empty() { t.t("this PC's address") } else { lan };
        out.push(put(t.t("Players on this PC's network join at %ls. From the internet: forward TCP 10070 and 10012 and TCP and \
                          UDP 36101 to this PC on its router and give them its internet address, or have everyone join one \
                          virtual network (Tailscale, ZeroTier, Radmin VPN) and give its address. Windows may ask to let \
                          Python through: allow it."), &[at.into()]));
    }
    out.push(t.t("The players you play with see your PC's address. Nothing goes to Sony's servers.").into());
    out
}

/// The setup in a line, for the foot of the window.
pub fn summary(o: &Options, t: &Texts) -> String {
    let short = |s, k| o.find(s, k).map_or(String::new(), |o| t.t(o.short_name()).into());
    let cap = o.find("display", "frame_cap").map_or("", |o| &o.cur);
    let high = cap.eq_ignore_ascii_case("unlocked") || cap.parse::<f32>().is_ok_and(|c| c > 60.5);
    let pace = if high {
        short("display", "frame_cap")
    } else if is(o, "graphics", "frame_generation", "on") {
        t.t("frame generation").into()
    } else if is(o, "graphics", "frame_generation", "anr") {
        t.t("ANR FG").into()
    } else if !cap.eq_ignore_ascii_case("off") {
        short("display", "frame_cap")
    } else {
        t.t("no cap").into()
    };
    let aa = t.t(if is(o, "graphics", "antialiasing", "smaa") { "SMAA" } else { "no AA" });
    [short("display", "mode"), short("graphics", "scaling"), aa.into(), pace].join("  \u{b7}  ")
}

#[cfg(test)]
mod tests {
    use super::*;

    fn with(pairs: &[(&str, &str, &str)]) -> Options {
        let mut o = Options::default();
        for (s, k, v) in pairs {
            o.find_mut(s, k).unwrap().cur = v.to_string();
        }
        o
    }
    fn card(name: &str, vendor: u32) -> Machine {
        Machine { gpus: vec![Gpu { name: name.into(), vendor }], pads: (0, String::new()) }
    }

    #[test]
    fn a_session_says_its_fsr() {
        let one = |l: &str| fsr_of(&format!("x\n{l}\r\ny")).map(|(a, v)| format!("{a}|{v}"));
        assert_eq!(one("[fsr3] upscaler: 4.1.2").unwrap(), "|4.1.2");
        assert_eq!(one("[fsr3] upscaler: 3.1.6, as asked (3.1)").unwrap(), "3.1|3.1.6");
        assert_eq!(one("nothing"), None);
    }

    #[test]
    fn dlaa_is_warned_about() {
        let (t, rtx) = (Texts::new("en"), card("NVIDIA GeForce RTX 3060", NVIDIA));
        let warn = |scale: &str, m: &Machine, dlss| {
            let o = with(&[("graphics", "scaling", "dlss"), ("graphics", "render_scale", scale)]);
            let r = Ready { dlss, ..Default::default() };
            r.warning(o.find("graphics", "scaling").unwrap(), &o, m, 1080.0, &t).unwrap_or_default()
        };
        assert!(warn("native", &rtx, true).ends_with("Internal resolution to 720p."));
        assert!(warn("1.5", &rtx, true).ends_with("720p."));
        assert_eq!(warn("1", &rtx, true), "");
        assert_eq!(warn("1", &rtx, false), "DLSS's DLL is not here yet");
        assert_eq!(warn("1", &card("AMD Radeon RX 6700 XT", AMD), true), "DLSS needs an RTX card: AMD FSR instead");
    }

    #[test]
    fn the_picture_is_as_high_as_16_by_9_lets_it() {
        let o = with(&[("display", "mode", "borderless")]);
        assert_eq!(view_height(&o, (2560.0, 1600.0), 1.0), 1440.0);
        assert_eq!(view_height(&o, (3440.0, 1440.0), 1.0), 1440.0);
        let o = with(&[("display", "mode", "window"), ("display", "window_size", "1920x1080")]);
        assert_eq!(view_height(&o, (1.0, 1.0), 1.0), 1080.0);
        let o = with(&[("display", "mode", "window"), ("display", "window_size", "")]);
        assert_eq!(view_height(&o, (1.0, 1.0), 1.5), 1080.0);
    }

    #[test]
    fn the_games_code_as_its_ini_says() {
        let dir = std::env::temp_dir().join(format!("arl-code-{}", std::process::id()));
        let (exe, data) = (dir.join("exe"), dir.join("data"));
        fs::create_dir_all(exe.join("kit")).unwrap();
        fs::create_dir_all(data.join("game-code")).unwrap();
        let ini = |text: &str| fs::write(data.join("game-code\\ascension_game.ini"), text).unwrap();
        assert_eq!(code(&exe, &data, true).0, Code::Here);          // no Kit, no DLL: the code is in the program
        fs::write(exe.join("kit\\kit-id.txt"), "abc\r\n").unwrap();
        assert_eq!(code(&exe, &data, true).0, Code::NotBuilt);
        fs::write(data.join("game-code\\ascension_game.dll"), "").unwrap();
        let abi = place::module_abi();
        ini(&format!("abi = {abi}\r\nkit = abc\r\ncpu = avx2\r\npgo = off\r\n"));
        assert_eq!(code(&exe, &data, true), (Code::Here, false));
        assert_eq!(code(&exe, &data, false).0, Code::OtherCpu);
        ini(&format!("abi = {abi}\nkit = abc\ncpu = avx\npgo = on (1)\n"));
        assert_eq!(code(&exe, &data, false), (Code::Here, true));
        ini(&format!("abi = {abi}\nkit = other\n"));
        assert_eq!(code(&exe, &data, true).0, Code::OtherVersion);
        ini("abi = 1\nkit = abc\n");
        assert_eq!(code(&exe, &data, true).0, Code::OtherVersion);
        fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn the_settings_of_another_card_are_left_out() {
        let (o, amd) = (Options::default(), card("AMD Radeon RX 6700 XT", AMD));
        let shown = |k| amd.shows(o.find("graphics", k).unwrap());
        assert_eq!((shown("reflex"), shown("anti_lag"), shown("gpu"), shown("fov")), (false, true, false, true));
    }
}
