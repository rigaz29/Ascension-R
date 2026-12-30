//! The settings file, ascension-r.ini, as ps3recomp's runtime/settings/ps3_settings.c reads and writes it.
//!
//! It is kept as its lines, so that writing it back keeps the player's comments and the keys nobody here knows. Bytes,
//! not text: a line that is not UTF-8 goes back as it came.

use std::io;
use std::path::{Path, PathBuf};

#[derive(Default, Clone)]
pub struct Settings {
    path: PathBuf,
    lines: Vec<Vec<u8>>,
    /// The port's own defaults, under the file.
    defaults: Vec<(String, String, String)>,
}

/// C's isspace.
fn space(c: u8) -> bool {
    matches!(c, b' ' | b'\t' | b'\n' | 0x0b | 0x0c | b'\r')
}

fn trim(line: &[u8], mut b: usize, mut e: usize) -> (usize, usize) {
    while b < e && space(line[b]) {
        b += 1;
    }
    while e > b && space(line[e - 1]) {
        e -= 1;
    }
    (b, e)
}

enum Line {
    Other,
    /// A header, and where its name is.
    Section(usize, usize),
    /// Where the key and the value are.
    Key((usize, usize), (usize, usize)),
}

fn parse(line: &[u8]) -> Line {
    let (b, e) = trim(line, 0, line.len());
    if b == e || line[b] == b';' || line[b] == b'#' {
        return Line::Other;
    }
    if line[b] == b'[' {
        return match line[b..e].iter().position(|&c| c == b']') {
            Some(n) => {
                let (sb, se) = trim(line, b + 1, b + n);
                Line::Section(sb, se)
            }
            None => Line::Other,
        };
    }
    let Some(eq) = line[b..e].iter().position(|&c| c == b'=').map(|n| b + n) else {
        return Line::Other;
    };
    let key = trim(line, b, eq);
    if key.0 >= key.1 {
        return Line::Other;
    }
    let (v, mut w) = trim(line, eq + 1, e);
    if v < w
        && line[v] == b'"'
        && let Some(q) = line[v + 1..w].iter().position(|&c| c == b'"')
    {
        return Line::Key(key, (v + 1, v + 1 + q));
    }
    // A comment starts at ; or # after a space, or as the whole value.
    for p in v..w {
        if (line[p] == b';' || line[p] == b'#') && (p == v || space(line[p - 1])) {
            w = p;
            break;
        }
    }
    Line::Key(key, trim(line, v, w))
}

fn needs_quotes(v: &str) -> bool {
    let b = v.as_bytes();
    match (b.first(), b.last()) {
        (Some(&first), Some(&last)) => space(first) || space(last) || b.iter().any(|c| b";#\"".contains(c)),
        _ => false,
    }
}

impl Settings {
    /// The file's lines. No file is no fault: the defaults hold, and saving makes it.
    pub fn load(path: &Path) -> io::Result<Self> {
        let data = match std::fs::read(path) {
            Ok(d) => d,
            Err(e) if e.kind() == io::ErrorKind::NotFound => Vec::new(),
            Err(e) => return Err(e),
        };
        Ok(Self { path: path.to_owned(), lines: split(&data), defaults: Vec::new() })
    }

    pub fn path(&self) -> &Path {
        &self.path
    }

    /// A default of the port: the file wins over it, the caller's own does not.
    pub fn set_default(&mut self, section: &str, key: &str, value: &str) {
        self.defaults.push((section.into(), key.into(), value.into()));
    }

    /// The key's line, and the last line of its section.
    fn find(&self, section: &str, key: &str) -> (Option<usize>, Option<usize>) {
        let (mut inside, mut found, mut last) = (false, None, None);
        for (i, line) in self.lines.iter().enumerate() {
            match parse(line) {
                Line::Section(b, e) => {
                    inside = line[b..e].eq_ignore_ascii_case(section.as_bytes());
                    if inside {
                        last = Some(i);
                    }
                }
                Line::Key((b, e), _) if inside => {
                    last = Some(i);
                    if found.is_none() && line[b..e].eq_ignore_ascii_case(key.as_bytes()) {
                        found = Some(i);
                    }
                }
                _ => {}
            }
        }
        (found, last)
    }

    /// The file's value, else the port's default.
    pub fn get(&self, section: &str, key: &str) -> Option<String> {
        if let Some(i) = self.find(section, key).0
            && let Line::Key(_, (b, e)) = parse(&self.lines[i])
        {
            return Some(String::from_utf8_lossy(&self.lines[i][b..e]).into_owned());
        }
        let same = |d: &&(String, String, String)| d.0.eq_ignore_ascii_case(section) && d.1.eq_ignore_ascii_case(key);
        self.defaults.iter().rev().find(same).map(|d| d.2.clone())
    }

    /// Changes the value in its line, keeping the key as the file spells it and a comment after the value; else adds a
    /// line at the end of its section, and the section when there is none.
    pub fn set(&mut self, section: &str, key: &str, value: &str) {
        let q = if needs_quotes(value) { "\"" } else { "" };
        let (at, last) = self.find(section, key);
        if let Some(i) = at
            && let Line::Key((kb, ke), (_, ve)) = parse(&self.lines[i])
        {
            let old = &self.lines[i];
            let mut tail = ve;
            if old.get(tail) == Some(&b'"') {
                tail += 1;
            }
            while tail < old.len() && space(old[tail]) {
                tail += 1;
            }
            let mut line = old[kb..ke].to_vec();
            line.extend_from_slice(format!(" = {q}{value}{q}").as_bytes());
            if tail < old.len() {
                line.push(b' ');
                line.extend_from_slice(&old[tail..]);
            }
            self.lines[i] = line;
            return;
        }
        let line = format!("{key} = {q}{value}{q}").into_bytes();
        if let Some(l) = last {
            self.lines.insert(l + 1, line);
            return;
        }
        if self.lines.last().is_some_and(|l| !l.is_empty()) {
            self.lines.push(Vec::new());
        }
        self.lines.push(format!("[{section}]").into_bytes());
        self.lines.push(line);
    }

    /// The file as it is written: each line with Windows' ending.
    pub fn bytes(&self) -> Vec<u8> {
        let mut out = Vec::with_capacity(self.lines.iter().map(|l| l.len() + 2).sum());
        for l in &self.lines {
            out.extend_from_slice(l);
            out.extend_from_slice(if cfg!(windows) { b"\r\n" } else { b"\n" });
        }
        out
    }

    /// Writes the file: beside it first, then in its place, so that a full disk or a power cut leaves the old one.
    pub fn save(&self) -> io::Result<()> {
        let mut name = self.path.file_name().unwrap_or_default().to_owned();
        name.push(".new");
        let new = self.path.with_file_name(name);
        std::fs::write(&new, self.bytes())?;
        std::fs::rename(&new, &self.path).inspect_err(|_| {
            let _ = std::fs::remove_file(&new);
        })
    }
}

fn split(data: &[u8]) -> Vec<Vec<u8>> {
    let mut lines: Vec<Vec<u8>> = data.split(|&c| c == b'\n').map(<[u8]>::to_vec).collect();
    if lines.last().is_some_and(Vec::is_empty) {
        lines.pop();
    }
    for l in &mut lines {
        while l.last() == Some(&b'\r') {
            l.pop();
        }
    }
    lines
}

#[cfg(test)]
mod tests {
    use super::*;

    fn of(text: &str) -> Settings {
        Settings { lines: split(text.as_bytes()), ..Default::default() }
    }
    fn text(s: &Settings) -> String {
        String::from_utf8(s.bytes()).unwrap().replace("\r\n", "\n")
    }

    #[test]
    fn keeps_what_it_does_not_know() {
        let mut s = of("; mine\n[Display]\nVSync = on ; tearing\nother=1\n\n[x]\ny = \"a;b\"\n");
        s.set("display", "vsync", "off");
        s.set("display", "mode", "borderless");
        s.set("new", "path", "C:\\a #1");
        assert_eq!(
            text(&s),
            "; mine\n[Display]\nVSync = off ; tearing\nother=1\nmode = borderless\n\n[x]\ny = \"a;b\"\n\n[new]\npath = \"C:\\a #1\"\n"
        );
        assert_eq!(s.get("X", "Y").as_deref(), Some("a;b"));
        assert_eq!(s.get("new", "path").as_deref(), Some("C:\\a #1"));
    }

    #[test]
    fn the_file_wins_over_a_default() {
        let mut s = of("[a]\nb = 1\n");
        s.set_default("a", "b", "2");
        s.set_default("a", "c", "3");
        assert_eq!(s.get("a", "b").as_deref(), Some("1"));
        assert_eq!(s.get("a", "c").as_deref(), Some("3"));
        assert_eq!(s.get("a", "d"), None);
    }
}
