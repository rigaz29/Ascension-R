//! What the game's folder holds: port/game_find.cpp's checks, read only, and the two links that lead to it.
//!
//! The port is made from one release at 1.12, so another version, another GOWA.elf and a folder that lacks files are
//! told apart. The lists of the game's files are port/*.inc, the same the launcher in C++ has in it.

use crate::i18n::{Texts, put};
use std::fs::{self, File};
use std::io::{self, Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};
use windows::Win32::Foundation::HANDLE;
use windows::Win32::Security::Cryptography::*;
use windows::Win32::System::IO::DeviceIoControl;
use windows::Win32::System::Ioctl::FSCTL_SET_REPARSE_POINT;

const APP_VER: &str = "01.12";
const ELF_SHA256: &str = "4bf75c897b82d1beb25514cbadaff3d03e1b0c7bf849fa5d289be4f9183462b5";
/// How much of a file's start and end its hash is of.
const ENDS: u64 = 64 * 1024;
const FILMS: [&str; 2] = ["USRDIR/EXTRASCIN1.PSARC", "USRDIR/EXTRASCIN2.PSARC"];

/// A release the port knows (port/game_title.h).
pub struct Title {
    pub id: &'static str,
    /// A disc: its base game in the disc's PS3_GAME, its update to 1.12 in dev_hdd0\game\<id>.
    pub disc: bool,
    /// Its save folders' prefix: <saves>-PROFDATA-<n>.
    pub saves: &'static str,
}
pub const TITLES: [Title; 4] = [
    Title { id: "NPUA80918", disc: false, saves: "BCUS98232" },
    Title { id: "BCES01741", disc: true, saves: "BCES01741" },
    Title { id: "BCUS98232", disc: true, saves: "BCUS98232" },
    Title { id: "BCAS25016", disc: true, saves: "BCAS25016" },
];

pub fn title(id: &str) -> Option<&'static Title> {
    TITLES.iter().find(|t| t.id == id)
}

/// The title a folder's PARAM.SFO names, else the first.
pub fn title_of(dir: &Path) -> &'static Title {
    read_info(dir).and_then(|g| title(&g.title_id)).unwrap_or(&TITLES[0])
}

/// "NPUA80918, BCES01741, BCUS98232 or BCAS25016"
pub fn titles_text() -> String {
    let ids: Vec<&str> = TITLES.iter().map(|t| t.id).collect();
    format!("{} or {}", ids[..ids.len() - 1].join(", "), ids[ids.len() - 1])
}

/// What a folder holds, worst to best.
#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Debug, Default)]
pub enum State {
    #[default]
    None,
    OtherTitle,
    /// This release, but some of its files are not there, or not as 1.12 has them.
    Incomplete,
    /// GOWA.SELF not decrypted yet.
    NoElf,
    OtherBuild,
    Ok,
}

/// What a disc lacks.
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default)]
pub enum Lack {
    #[default]
    Whole,
    Update,
    Disc,
    /// The disc only as an ISO.
    Iso,
    /// A dump that was never decrypted.
    Encrypted,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Film {
    Ok,
    Missing,
    Broken,
    Cut,
}

#[derive(Clone, Default, Debug)]
pub struct Info {
    /// The folder holding PARAM.SFO and USRDIR; a disc's PS3_GAME.
    pub dir: PathBuf,
    /// A disc's update; empty for a digital release.
    pub update: PathBuf,
    pub iso: PathBuf,
    pub title_id: String,
    /// For a disc, its update's.
    pub app_ver: String,
    category: String,
    pub state: State,
    pub other_version: bool,
    pub disc: bool,
    pub lack: Lack,
    pub files: usize,
    pub missing: usize,
    pub wrong: usize,
    /// How many of those two are the base game's.
    base_bad: usize,
    pub bytes_missing: u64,
    pub first_missing: String,
    pub first_wrong: String,
    wrong_size: u64,
    wrong_want: u64,
    /// The behind-the-scenes films that are not as they should be: the game plays without them.
    pub films_bad: usize,
    film: String,
    film_state: Option<Film>,
    film_size: u64,
    film_want: u64,
    /// Archives with another table of contents than the game's own: a mod or a repack.
    pub changed: usize,
    first_changed: String,
}

struct GameFile {
    path: String,
    size: u64,
    ends: String,
}
struct Table {
    name: String,
    asian: u64,
    us: u64,
    asian2: u64,
}

/// The lists of the game's files.
pub struct Lists {
    files: Vec<(&'static str, Vec<GameFile>)>,
    tables: Vec<Table>,
}

/// The rows of a .inc file: { "name", 1234ull, "hash" },
fn rows(text: &str) -> impl Iterator<Item = Vec<String>> {
    text.lines().filter_map(|l| {
        let l = l.trim().strip_prefix('{')?.split('}').next()?;
        Some(l.split(',').map(|v| v.trim().trim_matches('"').to_owned()).collect())
    })
}

fn number(v: Option<&String>) -> u64 {
    v.map_or(0, |v| v.trim_end_matches(|c: char| c.is_ascii_alphabetic()).parse().unwrap_or(0))
}

impl Lists {
    pub fn new(digital: &str, eu: &str, tables: &str) -> Self {
        let files = |t: &str| rows(t).map(|r| GameFile { size: number(r.get(1)), ends: r[2].clone(), path: r[0].clone() }).collect();
        Self {
            files: vec![("NPUA80918", files(digital)), ("BCES01741", files(eu))],
            tables: rows(tables)
                .map(|r| Table { asian: number(r.get(1)), us: number(r.get(2)), asian2: number(r.get(3)), name: r[0].clone() })
                .collect(),
        }
    }

    /// A title's files; None for one with no list.
    fn of(&self, id: &str) -> Option<&[GameFile]> {
        self.files.iter().find(|f| f.0 == id).map(|f| &f.1[..])
    }
}

impl Default for Lists {
    fn default() -> Self {
        Self::new(
            include_str!("../../../port/game_files.inc"),
            include_str!("../../../port/game_files_bces01741.inc"),
            include_str!("../../../port/archive_tables.inc"),
        )
    }
}

fn hash(parts: impl Iterator<Item = io::Result<Vec<u8>>>) -> io::Result<String> {
    let bad = |_| io::Error::other("no SHA-256");
    unsafe {
        let mut h = BCRYPT_HASH_HANDLE::default();
        BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &mut h, None, None, 0).ok().map_err(bad)?;
        let mut sum = [0u8; 32];
        let run = || {
            for p in parts {
                BCryptHashData(h, &p?, 0).ok().map_err(bad)?;
            }
            BCryptFinishHash(h, &mut sum, 0).ok().map_err(bad)
        };
        let done = run();
        let _ = BCryptDestroyHash(h);
        done?;
        Ok(sum.iter().map(|b| format!("{b:02x}")).collect())
    }
}

pub fn file_sha256(path: &Path) -> io::Result<String> {
    let mut f = File::open(path)?;
    hash(std::iter::from_fn(|| {
        let mut b = Vec::with_capacity(1 << 20);
        match f.by_ref().take(1 << 20).read_to_end(&mut b) {
            Ok(0) => None,
            Ok(_) => Some(Ok(b)),
            Err(e) => Some(Err(e)),
        }
    }))
}

/// Whether a file is the GOWA.elf the port was made from.
pub fn elf_ok(path: &Path) -> bool {
    file_sha256(path).is_ok_and(|h| h == ELF_SHA256)
}

/// The SHA-256 of a file's first and last 64 KiB, one after the other.
fn ends_sha256(path: &Path, size: u64) -> io::Result<String> {
    let mut f = File::open(path)?;
    let part = size.min(ENDS);
    let mut b = vec![0; 2 * part as usize];
    f.read_exact(&mut b[..part as usize])?;
    f.seek(SeekFrom::Start(size - part))?;
    f.read_exact(&mut b[part as usize..])?;
    hash(std::iter::once(Ok(b)))
}

fn file_size(path: &Path) -> Option<u64> {
    fs::metadata(path).ok().filter(|m| m.is_file()).map(|m| m.len())
}

/// A file of the game's folder by its path in its list.
fn at(dir: &Path, rel: &str) -> PathBuf {
    dir.join(rel.replace('/', "\\"))
}

/// A folder without the slash at its end, a drive's root keeping it.
fn folder(p: &Path) -> PathBuf {
    let s = p.to_string_lossy();
    let mut s = s.as_ref();
    while s.len() > 3 && s.ends_with(['\\', '/']) {
        s = &s[..s.len() - 1];
    }
    if s.len() == p.as_os_str().len() { p.to_owned() } else { s.into() }
}

/// TITLE_ID, APP_VER and CATEGORY out of a folder's PARAM.SFO. All of it checked against the file's size.
pub fn read_info(dir: &Path) -> Option<Info> {
    let mut g = Info { dir: folder(dir), ..Default::default() };
    let mut d = Vec::new();
    File::open(g.dir.join("PARAM.SFO")).ok()?.take(65536).read_to_end(&mut d).ok()?;
    let u16_at = |i: usize| u16::from_le_bytes([d[i], d[i + 1]]) as usize;
    let u32_at = |i: usize| u32::from_le_bytes([d[i], d[i + 1], d[i + 2], d[i + 3]]) as usize;
    if d.len() < 20 || !d.starts_with(b"\0PSF") {
        return None;
    }
    let (keys, data, count) = (u32_at(8), u32_at(12), u32_at(16));
    if keys >= d.len() || data >= d.len() || count > 256 || 20 + count * 16 > d.len() {
        return None;
    }
    let text = |b: &[u8], most: usize| {
        let b = &b[..b.len().min(most)];
        String::from_utf8_lossy(b.split(|&c| c == 0).next().unwrap_or_default()).into_owned()
    };
    let mut found = false;
    for e in (0..count).map(|i| 20 + i * 16) {
        let (ko, len, vo) = (keys + u16_at(e), u32_at(e + 4), data + u32_at(e + 12));
        if ko >= d.len() || vo >= d.len() || len > d.len() - vo || !d[ko..].contains(&0) {
            continue;
        }
        let v = &d[vo..vo + len];
        match text(&d[ko..], usize::MAX).as_str() {
            "TITLE_ID" => {
                g.title_id = text(v, 15);
                found = true;
            }
            "APP_VER" => g.app_ver = text(v, 15),
            "CATEGORY" => g.category = text(v, 3),
            _ => {}
        }
    }
    found.then_some(g)
}

/// Where a PSARC's last file ends by its table of contents, the size of a whole one, and the bytes up to that table's
/// end. None: not an archive, or one cut within its table.
fn psarc_end(path: &Path) -> Option<(u64, u64)> {
    let be = |b: &[u8]| b.iter().fold(0u64, |v, &c| v << 8 | c as u64);
    let mut f = File::open(path).ok()?;
    let mut h = [0; 32];
    f.read_exact(&mut h).ok()?;
    let (toc, entry, n, block) = (be(&h[12..16]), be(&h[16..20]), be(&h[20..24]), be(&h[24..28]));
    if !h.starts_with(b"PSAR") || toc <= 32 || toc > 16 << 20 || !(30..=256).contains(&entry) || n == 0 || block == 0
        || n * entry > toc - 32
    {
        return None;
    }
    let mut t = vec![0; toc as usize - 32];
    f.read_exact(&mut t).ok()?;
    let (entries, sizes) = t.split_at((n * entry) as usize);
    let width = if block <= 65536 { 2 } else if block <= 16777216 { 3 } else { 4 };
    let sizes: Vec<u64> = sizes.chunks_exact(width).map(be).collect();
    let mut end = toc;
    for e in entries.chunks_exact(entry as usize) {
        let (mut b, mut left, mut to) = (be(&e[16..20]) as usize, be(&e[20..25]), be(&e[25..30]));
        while left > 0 {
            let (whole, packed) = (left.min(block), *sizes.get(b)?);
            to += if packed > 0 { packed } else { whole };   // 0: a block stored as it is
            left -= whole;
            b += 1;
        }
        end = end.max(to);
    }
    Some((end, toc))
}

fn film_of(rel: &str) -> Option<usize> {
    FILMS.iter().position(|f| f.eq_ignore_ascii_case(rel))
}

/// Whether a file comes with one of the game's updates.
fn of_update(rel: &str) -> bool {
    let up = rel.replace('\\', "/").to_ascii_uppercase();
    up.starts_with("USRDIR/TPPS") || up == "USRDIR/PATCHES"
}

fn name(rel: &str) -> &str {
    rel.rsplit('/').next().unwrap_or(rel)
}

fn is_archive(path: &Path) -> bool {
    let mut b = [0; 4];
    File::open(path).and_then(|mut f| f.read_exact(&mut b)).is_ok() && b == *b"PSAR"
}

/// The checks, and what they saw on the way: the RPCS3 folders, discs and updates that pair a disc with its update.
#[derive(Default)]
pub struct Finder {
    pub lists: Lists,
    rpcs3: Vec<PathBuf>,
    discs: Vec<(String, PathBuf)>,
    updates: Vec<(String, PathBuf)>,
}

fn same_path(a: &Path, b: &Path) -> bool {
    let s = |p: &Path| folder(p).to_string_lossy().replace('/', "\\").to_lowercase();
    s(a) == s(b)
}

fn add_path(v: &mut Vec<PathBuf>, p: PathBuf) {
    if !v.iter().any(|x| same_path(x, &p)) {
        v.push(p);
    }
}

fn has_rpcs3(dir: &Path) -> bool {
    dir.join("rpcs3.exe").is_file()
}

fn is_disc_of(dir: &Path, id: &str) -> bool {
    read_info(dir).is_some_and(|g| g.title_id == id && g.category == "DG")
}

/// The update, not the game's data beside it, which has the same title and no executable.
fn is_update_of(dir: &Path, id: &str) -> bool {
    read_info(dir).is_some_and(|g| g.title_id == id && g.category == "GD")
        && ["GOWA.SELF", "GOWA.elf"].iter().any(|f| dir.join("USRDIR").join(f).is_file())
}

/// Where RPCS3's games.yml says a title's disc is.
fn games_yml(root: &Path, id: &str) -> Option<PathBuf> {
    ["config\\games.yml", "games.yml"].iter().find_map(|w| {
        let mut d = Vec::new();
        File::open(root.join(w)).ok()?.take(1 << 20).read_to_end(&mut d).ok()?;
        String::from_utf8_lossy(&d).lines().find_map(|l| {
            let v = l.trim_start_matches([' ', '\t']).strip_prefix(id)?.strip_prefix(':')?.trim_matches([' ', '\t', '\r']);
            let quoted = |q: char| v.len() >= 2 && v.starts_with(q) && v.ends_with(q);
            let v = if quoted('"') || quoted('\'') { &v[1..v.len() - 1] } else { v };
            (!v.is_empty()).then(|| folder(Path::new(&v.replace('/', "\\"))))
        })
    })
}

impl Finder {
    /// The RPCS3 folders known, in the usual places and beside a folder or up to four above it.
    fn rpcs3_roots(&self, beside: Option<&Path>) -> Vec<PathBuf> {
        let mut out = self.rpcs3.clone();
        for v in ["LOCALAPPDATA", "APPDATA", "USERPROFILE"] {
            if let Some(p) = std::env::var_os(v).map(|e| Path::new(&e).join("rpcs3")).filter(|p| has_rpcs3(p)) {
                add_path(&mut out, p);
            }
        }
        for up in beside.iter().flat_map(|b| b.ancestors().skip(1).take(4)) {
            if has_rpcs3(up) {
                add_path(&mut out, up.into());
            }
            for d in fs::read_dir(up).into_iter().flatten().flatten() {
                if !d.file_name().to_string_lossy().starts_with('.') && has_rpcs3(&d.path()) {
                    add_path(&mut out, d.path());
                }
            }
        }
        out
    }

    fn find_update(&self, id: &str, disc: &Path, given: Option<&Path>) -> Option<PathBuf> {
        if let Some(g) = given.filter(|g| is_update_of(g, id)) {
            return Some(folder(g));
        }
        let of_rpcs3 = self.rpcs3_roots(Some(disc)).into_iter().map(|r| r.join("dev_hdd0\\game").join(id));
        let seen = self.updates.iter().filter(|u| u.0 == id).map(|u| u.1.clone());
        let found: Vec<PathBuf> = of_rpcs3.chain(seen).filter(|u| is_update_of(u, id)).collect();
        found.iter().find(|u| read_info(u).is_some_and(|g| g.app_ver == APP_VER)).or(found.first()).cloned()
    }

    fn find_disc(&self, id: &str, update: &Path, iso: &mut PathBuf) -> Option<PathBuf> {
        let mut roots: Vec<PathBuf> = update.ancestors().nth(3).map(Path::to_owned).into_iter().collect();
        roots.extend(self.rpcs3_roots(None));
        for v in roots.iter().filter_map(|r| games_yml(r, id)) {
            if v.extension().is_some_and(|e| e.eq_ignore_ascii_case("iso")) {
                if v.is_file() {
                    *iso = v;
                }
                continue;
            }
            if let Some(d) = [v.join("PS3_GAME"), v].into_iter().find(|d| is_disc_of(d, id)) {
                return Some(d);
            }
        }
        self.discs.iter().filter(|d| d.0 == id).map(|d| d.1.clone()).find(|d| is_disc_of(d, id))
    }

    /// What a folder holds. A disc's PS3_GAME is paired with its update, the one given or one found, and an update with
    /// its disc.
    pub fn probe(&mut self, dir: &Path, update: Option<&Path>) -> Info {
        let Some(mut g) = read_info(dir) else {
            return Info { dir: folder(dir), ..Default::default() };
        };
        g.state = match title(&g.title_id) {
            None => State::OtherTitle,
            Some(t) if t.disc => self.probe_disc(&mut g, update),
            Some(_) => self.probe_digital(&mut g),
        };
        g
    }

    fn probe_digital(&self, g: &mut Info) -> State {
        let usr = g.dir.join("USRDIR");
        let elf = usr.join("GOWA.elf");
        if !elf.is_file() && !usr.join("GOWA.SELF").is_file() {
            return State::None;   // the game's data folder
        }
        if g.app_ver != APP_VER {
            g.other_version = true;
            return State::OtherBuild;
        }
        self.whole(g, &elf)
    }

    fn whole(&self, g: &mut Info, elf: &Path) -> State {
        if !self.check_files(g) {
            State::Incomplete
        } else if !elf.is_file() {
            State::NoElf
        } else if elf_ok(elf) {
            State::Ok
        } else {
            State::OtherBuild
        }
    }

    fn probe_disc(&mut self, g: &mut Info, given: Option<&Path>) -> State {
        let id = g.title_id.clone();
        g.disc = true;
        let seen = |v: &mut Vec<(String, PathBuf)>, p: &Path| {
            if !v.iter().any(|x| x.0 == id && same_path(&x.1, p)) {
                v.push((id.clone(), p.into()));
            }
        };
        let disc = match g.category.as_str() {
            "DG" => {
                seen(&mut self.discs, &g.dir);
                g.update = self.find_update(&id, &g.dir, given).unwrap_or_default();
                Some(g.dir.clone())
            }
            "GD" => {
                if !is_update_of(&g.dir, &id) {
                    return State::None;
                }
                g.update = g.dir.clone();
                seen(&mut self.updates, &g.dir);
                if let Some(root) = g.dir.ancestors().nth(3).filter(|r| has_rpcs3(r)) {
                    add_path(&mut self.rpcs3, root.into());
                }
                self.find_disc(&id, &g.update, &mut g.iso)
            }
            _ => return State::OtherTitle,
        };
        let Some(disc) = disc else {
            g.lack = if g.iso.as_os_str().is_empty() { Lack::Disc } else { Lack::Iso };
            return State::Incomplete;
        };
        g.dir = disc;
        let first = g.dir.join("USRDIR\\GAME.PSARC");
        if file_size(&first).is_some_and(|s| s >= 4) && !is_archive(&first) {
            g.lack = Lack::Encrypted;
            return State::Incomplete;
        }
        if g.update.as_os_str().is_empty() {
            g.lack = Lack::Update;
            return State::Incomplete;
        }
        if let Some(u) = read_info(&g.update) {
            g.app_ver = u.app_ver;
        }
        if g.app_ver != APP_VER {
            g.other_version = true;
            return State::OtherBuild;
        }
        let elf = g.update.join("USRDIR\\GOWA.elf");
        self.whole(g, &elf)
    }

    /// The same for what a player would pick: the game's folder, the one holding PS3_GAME, an RPCS3 folder, its
    /// dev_hdd0, its game folder, or USRDIR. The best of them.
    pub fn locate(&mut self, path: &Path) -> Info {
        let mut base = folder(path);
        if base.file_name().is_some_and(|n| n.eq_ignore_ascii_case("USRDIR")) {
            base.pop();
        }
        let mut under = vec![base.clone(), base.join("PS3_GAME")];
        for t in &TITLES {
            under.extend(["", "game", "dev_hdd0\\game"].map(|d| base.join(d).join(t.id)));
        }
        let mut best = Info::default();
        for p in under {
            let g = self.probe(&p, None);
            if g.rank() > best.rank() {
                best = g;
            }
            if best.state == State::Ok {
                break;
            }
        }
        best
    }

    fn film(&self, dir: &Path, id: &str, k: usize) -> (Film, u64, u64) {
        let list = self.lists.of(id);
        let own = list.and_then(|l| l.iter().find(|f| film_of(&f.path) == Some(k)));
        if list.is_some() && own.is_none() {
            return (Film::Ok, 0, 0);
        }
        let want = own.map_or(0, |f| f.size);
        let p = at(dir, FILMS[k]);
        let Some(size) = file_size(&p) else { return (Film::Missing, 0, want) };
        let Some((end, _)) = psarc_end(&p) else { return (Film::Broken, size, want) };
        match own {
            None => (if size < end { Film::Cut } else { Film::Ok }, size, end),
            Some(f) if size == f.size && ends_sha256(&p, size).is_ok_and(|h| h == f.ends) => (Film::Ok, size, want),
            Some(_) => (Film::Cut, size, want),
        }
    }

    /// Whether the folder has the game's files as 1.12 has them, and what it lacks. Their sizes first, and their ends
    /// only when every one is there at its size.
    fn check_files(&self, g: &mut Info) -> bool {
        for (k, film) in FILMS.iter().enumerate() {
            let (s, size, want) = self.film(&g.dir, &g.title_id, k);
            if s == Film::Ok {
                continue;
            }
            g.films_bad += 1;
            if g.films_bad == 1 {
                (g.film, g.film_state, g.film_size, g.film_want) = (film.to_string(), Some(s), size, want);
            }
        }
        let update = g.disc.then(|| g.update.clone());
        let Some(list) = self.lists.of(&g.title_id) else {
            let disc = self.check_archives(&g.dir.clone(), false, g);
            return update.is_none_or(|u| self.check_archives(&u, true, g)) && disc;
        };
        g.files = list.len();
        let place = |f: &GameFile| at(update.as_deref().filter(|_| of_update(&f.path)).unwrap_or(&g.dir), &f.path);
        let places: Vec<(PathBuf, &GameFile)> = list.iter().filter(|f| film_of(&f.path).is_none()).map(|f| (place(f), f)).collect();
        for (p, f) in &places {
            match file_size(p) {
                None => {
                    g.missing += 1;
                    g.bytes_missing += f.size;
                    g.base_bad += !of_update(&f.path) as usize;
                    if g.first_missing.is_empty() {
                        g.first_missing = f.path.clone();
                    }
                }
                Some(size) if size != f.size => g.wrong_file(&f.path, !of_update(&f.path), size, f.size),
                _ => {}
            }
        }
        if g.missing > 0 || g.wrong > 0 {
            return false;
        }
        for (p, f) in &places {
            if ends_sha256(p, f.size).ok().as_ref() != Some(&f.ends) {
                g.wrong_file(&f.path, !of_update(&f.path), f.size, f.size);
            }
        }
        g.wrong == 0
    }

    /// For a title with no list: every archive begins as one does and holds all its table of contents says. One with
    /// another table than the game's own is only noted.
    fn check_archives(&self, dir: &Path, update: bool, g: &mut Info) -> bool {
        let mut ok = true;
        for e in fs::read_dir(dir.join("USRDIR")).into_iter().flatten().flatten() {
            let file = e.file_name().to_string_lossy().into_owned();
            let rel = format!("USRDIR/{file}");
            let p = e.path();
            if !file.to_ascii_uppercase().ends_with(".PSARC") || film_of(&rel).is_some() || p.is_dir() {
                continue;
            }
            let size = file_size(&p).unwrap_or(0);
            let end = if is_archive(&p) { psarc_end(&p) } else { None };
            match end {
                Some((end, table)) if size >= end => {
                    if !self.own_table(&g.title_id, &rel, update, table) {
                        g.changed += 1;
                        if g.changed == 1 {
                            g.first_changed = rel;
                        }
                    }
                }
                _ => {
                    g.wrong_file(&rel, !update, size, end.map_or(0, |e| e.0));
                    ok = false;
                }
            }
        }
        ok
    }

    fn own_table(&self, id: &str, rel: &str, update: bool, table: u64) -> bool {
        let us = id == "BCUS98232";
        if (!us && id != "BCAS25016") || of_update(rel) != update {
            return true;
        }
        self.lists.tables.iter().find(|t| t.name.eq_ignore_ascii_case(name(rel))).is_none_or(|t| {
            table == if us { t.us } else { t.asian } || (!us && t.asian2 != 0 && table == t.asian2)
        })
    }
}

impl Info {
    fn wrong_file(&mut self, rel: &str, base: bool, size: u64, want: u64) {
        if self.first_wrong.is_empty() {
            (self.first_wrong, self.wrong_size, self.wrong_want) = (rel.into(), size, want);
        }
        self.wrong += 1;
        self.base_bad += base as usize;
    }

    /// How far along a copy is, to choose between two.
    fn rank(&self) -> u32 {
        match self.state {
            State::Ok => 6,
            State::NoElf => 5,
            State::OtherBuild if !self.other_version => 4,
            State::OtherBuild => 3,
            State::Incomplete => 2,
            State::OtherTitle => 1,
            State::None => 0,
        }
    }

    /// 1.12, from the 01.12 of PARAM.SFO.
    pub fn version(&self) -> &str {
        self.app_ver.strip_prefix('0').unwrap_or(&self.app_ver)
    }

    /// What an incomplete one is about, and what to install again.
    pub fn files_text(&self, t: &Texts) -> String {
        let shown = |p: &Path| p.to_string_lossy().into_owned();
        if self.disc && self.lack != Lack::Whole {
            let (text, arg): (_, Vec<String>) = match self.lack {
                Lack::Update => ("The disc (%hs) without its update to 1.12: install the updates 1.04 to 1.12 in RPCS3 \
                                  (File, Install Packages, in that order), then Auto detect", vec![self.title_id.clone()]),
                Lack::Disc => ("The update of %hs is in %ls, but not its disc: Browse to the disc's folder (the one holding \
                                PS3_GAME)", vec![self.title_id.clone(), shown(&self.update)]),
                Lack::Iso => ("RPCS3 has the disc as an ISO, %ls: open it (Mount), copy all of it into a folder, and Browse \
                               to that folder", vec![shown(&self.iso)]),
                _ => ("The disc's files in %ls are encrypted: a dump never decrypted. A decrypted copy is needed",
                      vec![shown(&self.dir)]),
            };
            return put(t.t(text), &arg);
        }
        let size = |b: u64| match b {
            1_000_000_000.. => put(t.t("%.1f GB"), &[format!("{:.1}", b as f64 / 1e9)]),
            1_000_000.. => put(t.t("%.0f MB"), &[format!("{:.0}", b as f64 / 1e6)]),
            _ => put(t.t("%llu bytes"), &[b.to_string()]),
        };
        let (missing, wrong) = (name(&self.first_missing).to_owned(), name(&self.first_wrong).to_owned());
        let say = |text: &str, args: &[String]| put(t.t(text), args);
        if self.base_bad == 0 && self.missing > 0 {
            let one = "Not every update is installed: %d file missing, %hs first. Install 1.04 to 1.12, in order";
            let more = "Not every update is installed: %d files missing, %hs first. Install 1.04 to 1.12, in order";
            say(if self.missing == 1 { one } else { more }, &[self.missing.to_string(), missing])
        } else if self.base_bad == 0 {
            let one = "Not every update is installed: %d file differs, %hs first. Install 1.04 to 1.12, in order";
            let more = "Not every update is installed: %d files differ, %hs first. Install 1.04 to 1.12, in order";
            say(if self.wrong == 1 { one } else { more }, &[self.wrong.to_string(), wrong])
        } else if self.missing > 0 {
            let disc = "Not the whole disc: %d of the game's %d files missing (%ls), %hs first. Copy all of the disc again";
            let digital = "Not the whole game: %d of its %d files missing (%ls), %hs first. Install the game again";
            let args = [self.missing.to_string(), self.files.to_string(), size(self.bytes_missing), missing];
            say(if self.disc { disc } else { digital }, &args)
        } else if self.wrong_want != 0 && self.wrong_want != self.wrong_size {
            let disc = "Files not as the disc has them: %d, %hs first (%llu bytes, not %llu). Copy the disc again";
            let digital = "Files not as 1.12 has them: %d, %hs first (%llu bytes, not %llu). Install the game again";
            let args = [self.wrong.to_string(), wrong, self.wrong_size.to_string(), self.wrong_want.to_string()];
            say(if self.disc { disc } else { digital }, &args)
        } else {
            let text = match (self.disc, self.wrong == 1) {
                (true, true) => "%d of the disc's files is not as the disc has it, %hs first. Copy all of the disc again",
                (true, false) => "%d of the disc's files are not as the disc has them, %hs first. Copy all of the disc again",
                (false, true) => "%d of the game's files is not as version 1.12 has it, %hs first. Install the game again",
                (false, false) => "%d of the game's files are not as version 1.12 has them, %hs first. Install the game again",
            };
            say(text, &[self.wrong.to_string(), wrong])
        }
    }

    /// What is wrong with the films; "" when nothing is.
    pub fn films_text(&self, t: &Texts) -> String {
        let f = name(&self.film).to_owned();
        let (size, want) = (self.film_size.to_string(), self.film_want.to_string());
        match self.film_state {
            None => String::new(),
            Some(Film::Missing) => put(t.t("Playable, but no behind-the-scenes films: %hs is missing"), &[f]),
            Some(_) if self.film_want != 0 && self.film_want != self.film_size => {
                put(t.t("Playable, but no behind-the-scenes films: %hs has %llu bytes, not %llu"), &[f, size, want])
            }
            Some(_) => put(t.t("Playable, but no behind-the-scenes films: %hs is broken (%llu bytes)"), &[f, size]),
        }
    }

    pub fn changed_text(&self, t: &Texts) -> String {
        if self.changed == 0 {
            return String::new();
        }
        let text = "%hs is not the game's own (a mod or a repack): if something is wrong in the game, put the original back";
        put(t.t(text), &[name(&self.first_changed).to_owned()])
    }
}

/// The folder a link points at, kept even if that is gone.
pub fn link_target(link: &Path) -> Option<PathBuf> {
    let to = fs::read_link(link).ok()?;
    let s = to.to_str()?;
    Some(s.strip_prefix(r"\\?\").or(s.strip_prefix(r"\??\")).unwrap_or(s).into())
}

/// Makes link a directory junction to target. One already there is replaced, and what it led to is not touched; a real
/// folder with files in it stays. The error: a text of the catalog, and the path it is about.
pub fn link(link: &Path, target: &Path) -> Result<(), (&'static str, PathBuf)> {
    if same_path(link, target) || link_target(link).is_some_and(|now| same_path(&now, target)) {
        return Ok(());
    }
    let bad = |what| (what, link.to_owned());
    if let Ok(m) = fs::symlink_metadata(link) {
        if fs::read_link(link).is_err() {
            if m.is_file() {
                return Err(bad("A file is in the way"));
            }
            if fs::read_dir(link).is_ok_and(|mut d| d.next().is_some()) {
                return Err(bad("A real folder with files is in the way"));
            }
        }
        // A link, or an empty folder: remove_dir takes the link itself, never what it leads to.
        fs::remove_dir(link).map_err(|_| bad("Cannot replace the link"))?;
    }
    let full = std::path::absolute(target).map_err(|_| ("Not a folder", target.to_owned()))?;
    let full = folder(&full);
    if full.to_string_lossy().starts_with(r"\\") {
        return Err(("A link cannot lead to a network folder", full));
    }
    fs::create_dir_all(link).map_err(|_| bad("Cannot make the link"))?;
    set_junction(link, &full).map_err(|_| {
        let _ = fs::remove_dir(link);
        bad("Cannot make the link")
    })
}

fn set_junction(link: &Path, target: &Path) -> io::Result<()> {
    use std::os::windows::{ffi::OsStrExt, fs::OpenOptionsExt, io::AsRawHandle};
    const OPEN_LINK_ITSELF: u32 = 0x0200_0000 | 0x0020_0000;   // FILE_FLAG_BACKUP_SEMANTICS, _OPEN_REPARSE_POINT
    let print: Vec<u16> = target.as_os_str().encode_wide().collect();
    let sub: Vec<u16> = r"\??\".encode_utf16().chain(print.iter().copied()).collect();
    let (s, p) = (sub.len() as u16 * 2, print.len() as u16 * 2);
    // REPARSE_DATA_BUFFER for a mount point: the tag, the bytes after these 8, and where the two names are.
    let head = [0x0003, 0xA000, 8 + s + 2 + p + 2, 0, 0, s, s + 2, p];
    let data: Vec<u8> = head.iter().chain(&sub).chain(&[0]).chain(&print).chain(&[0]).flat_map(|w| w.to_le_bytes()).collect();
    let f = fs::OpenOptions::new().write(true).share_mode(0).custom_flags(OPEN_LINK_ITSELF).open(link)?;
    let mut got = 0;
    unsafe {
        DeviceIoControl(HANDLE(f.as_raw_handle()), FSCTL_SET_REPARSE_POINT, Some(data.as_ptr().cast()), data.len() as u32,
                        None, 0, Some(&mut got), None)?;
    }
    Ok(())
}
