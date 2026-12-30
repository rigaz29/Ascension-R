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
    /// The language of a launcher.language value; one that is not here is English.
    pub fn new(code: &str) -> Self {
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
        for line in po(code).lines() {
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
    fn another_language_is_english() {
        let t = Texts::new("xx");
        assert_eq!((t.code(), t.t("Play")), ("en", "Play"));
    }
}
