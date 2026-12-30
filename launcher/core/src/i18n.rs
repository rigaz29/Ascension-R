//! The launcher's languages: port/lang's .po files, the same the launcher in C++ has in it (port/i18n.cpp).

use std::collections::HashMap;

/// Each language's code and its own name, English first.
pub const LANGS: [(&str, &str); 8] = [
    ("en", "English"),
    ("id", "Bahasa Indonesia"),
    ("zh-s", "\u{7B80}\u{4F53}\u{4E2D}\u{6587}"),
    ("zh-t", "\u{7E41}\u{9AD4}\u{4E2D}\u{6587}"),
    ("ru", "\u{420}\u{443}\u{441}\u{441}\u{43A}\u{438}\u{439}"),
    ("es", "Espa\u{F1}ol"),
    ("pt-br", "Portugu\u{EA}s (Brasil)"),
    ("de", "Deutsch"),
];

fn po(code: &str) -> &'static str {
    match code {
        "id" => include_str!("../../../port/lang/id.po"),
        "zh-s" => include_str!("../../../port/lang/zh-s.po"),
        "zh-t" => include_str!("../../../port/lang/zh-t.po"),
        "ru" => include_str!("../../../port/lang/ru.po"),
        "es" => include_str!("../../../port/lang/es.po"),
        "pt-br" => include_str!("../../../port/lang/pt-br.po"),
        "de" => include_str!("../../../port/lang/de.po"),
        _ => "",
    }
}

/// The texts only this launcher has (launcher/lang).
fn own_po(code: &str) -> &'static str {
    match code {
        "id" => include_str!("../../lang/id.po"),
        "zh-s" => include_str!("../../lang/zh-s.po"),
        "zh-t" => include_str!("../../lang/zh-t.po"),
        "ru" => include_str!("../../lang/ru.po"),
        "es" => include_str!("../../lang/es.po"),
        "pt-br" => include_str!("../../lang/pt-br.po"),
        "de" => include_str!("../../lang/de.po"),
        _ => "",
    }
}

/// The language Windows is in, by its code here.
pub fn windows_language() -> &'static str {
    let l = unsafe { windows::Win32::Globalization::GetUserDefaultUILanguage() };
    match (l & 0x3FF, l >> 10) {
        (0x21, _) => "id",
        (0x04, 2 | 4) => "zh-s",
        (0x04, _) => "zh-t",
        (0x19, _) => "ru",
        (0x0A, _) => "es",
        (0x16, _) => "pt-br",
        (0x07, _) => "de",
        _ => "en",
    }
}

/// A text of the catalog with its places filled in, one after the other, whatever their C format says; the numbers come
/// written out. "%%" is one %.
pub fn put(text: &str, args: &[String]) -> String {
    let (mut out, mut args, mut rest) = (String::with_capacity(text.len() + 32), args.iter(), text);
    while let Some(i) = rest.find('%') {
        out.push_str(&rest[..i]);
        rest = &rest[i + 1..];
        if let Some(r) = rest.strip_prefix('%') {
            out.push('%');
            rest = r;
            continue;
        }
        let end = rest.find(|c: char| !(c.is_ascii_digit() || ".-+lhzI".contains(c))).unwrap_or(rest.len());
        rest = rest.get(end + 1..).unwrap_or("");
        out.push_str(args.next().map_or("", String::as_str));
    }
    out + rest
}

/// What is between a .po string's quotes, unescaped, added to `out`.
fn unquote(line: &str, out: &mut String) {
    let mut it = line.split_once('"').map_or("", |l| l.1).chars();
    while let Some(c) = it.next() {
        match c {
            '"' => return,
            '\\' => match it.next() {
                Some('n') => out.push('\n'),
                Some('t') => out.push('\t'),
                Some(c) => out.push(c),
                None => out.push('\\'),
            },
            c => out.push(c),
        }
    }
}

#[derive(Default)]
pub struct Texts {
    code: &'static str,
    map: HashMap<String, String>,
}

impl Texts {
    /// The language of a launcher.language value: "auto" is Windows' own, and one that is not here is English.
    pub fn new(code: &str) -> Self {
        let code = if code.is_empty() || code.eq_ignore_ascii_case("auto") { windows_language() } else { code };
        let code = LANGS.iter().find(|l| l.0.eq_ignore_ascii_case(code)).map_or("en", |l| l.0);
        let mut map = HashMap::new();
        let (mut id, mut text) = (String::new(), String::new());
        let mut in_id = true;
        let mut keep = |id: &mut String, text: &mut String| {
            if !id.is_empty() && !text.is_empty() {
                map.insert(std::mem::take(id), std::mem::take(text));
            }
            id.clear();
            text.clear();
        };
        for line in po(code).lines().chain(own_po(code).lines()) {
            if line.starts_with("msgid ") {
                keep(&mut id, &mut text);
                in_id = true;
                unquote(line, &mut id);
            } else if line.starts_with("msgstr ") {
                in_id = false;
                unquote(line, &mut text);
            } else if line.starts_with('"') {
                unquote(line, if in_id { &mut id } else { &mut text });
            }
        }
        keep(&mut id, &mut text);
        Self { code, map }
    }

    pub fn code(&self) -> &'static str {
        self.code
    }

    /// The translation of an English text, or the English.
    pub fn t<'a>(&'a self, en: &'a str) -> &'a str {
        self.map.get(en).map_or(en, String::as_str)
    }

    pub fn len(&self) -> usize {
        self.map.len()
    }

    pub fn is_empty(&self) -> bool {
        self.map.is_empty()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::options::Options;

    #[test]
    fn every_setting_is_translated() {
        let o = Options::default();
        let catalog = include_str!("../../../port/lang/launcher.pot").replace("\r\n", "\n");
        for (code, _) in &LANGS[1..] {
            let t = Texts::new(code);
            assert!(t.len() > 800, "{code}: {} texts", t.len());
            for text in o.all.iter().flat_map(|o| [Some(&o.label), o.desc.as_ref()]).flatten() {
                // Not in the catalog: HDR and the like, the same in every language.
                let listed = catalog.contains(&format!("msgid \"{}\"\n", text.replace('"', "\\\"")));
                assert!(!listed || t.map.contains_key(text), "{code}: {text}");
            }
        }
    }

    #[test]
    fn its_own_texts_are_in_every_language() {
        let sources = [include_str!("ready.rs"), include_str!("online.rs"), include_str!("../../app/src/main.rs"),
                       include_str!("../../app/src/play.rs"), include_str!("../../app/src/sheets.rs")];
        let english = Texts::new("en");
        assert!(english.map.is_empty());
        let ids = |code| po_ids(own_po(code));
        for (code, _) in &LANGS[1..] {
            assert_eq!(ids(code), ids("id"), "{code}");
        }
        // Each is one a source has: none left behind when a text changes.
        let all = sources.concat().replace("\\\n", "").split_whitespace().collect::<Vec<_>>().join(" ");
        for id in ids("id") {
            assert!(all.contains(&id), "no source has: {id}");
        }
    }

    fn po_ids(po: &str) -> Vec<String> {
        po.lines().filter_map(|l| Some(l.strip_prefix("msgid \"")?.strip_suffix('"')?.to_owned())).collect()
    }

    #[test]
    fn places_are_filled_in_order() {
        let a = |v: &[&str]| v.iter().map(|s| s.to_string()).collect::<Vec<_>>();
        assert_eq!(put("%d of %ls, %.1f GB, 100%%", &a(&["3", "x%d", "1.5"])), "3 of x%d, 1.5 GB, 100%");
        assert_eq!(put("%lld%%", &a(&["7"])), "7%");
        assert_eq!(put("%ls\u{b7}%hs", &a(&["a"])), "a\u{b7}");
    }

    #[test]
    fn another_language_is_english() {
        let t = Texts::new("xx");
        assert_eq!((t.code(), t.t("Play")), ("en", "Play"));
    }
}
