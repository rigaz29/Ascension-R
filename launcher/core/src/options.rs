//! The settings the launcher offers: options.json, which scripts/launcher_options.py makes from port/launcher.cpp.

use crate::settings::Settings;
use serde::Deserialize;

#[derive(Deserialize, Clone, Copy, PartialEq, Eq, Debug)]
#[serde(rename_all = "lowercase")]
pub enum Kind {
    /// values\[0\] is off, values\[1\] on.
    Switch,
    Choice,
    /// Typed into, `max` characters at most.
    Text,
}

#[derive(Deserialize, Debug)]
pub struct Opt {
    pub tab: String,
    pub section: String,
    pub key: String,
    pub default: String,
    pub label: String,
    pub kind: Kind,
    #[serde(default)]
    pub values: Vec<String>,
    #[serde(default)]
    pub names: Vec<String>,
    /// Short names: shown as buttons side by side, else as a list.
    pub short: Option<Vec<String>>,
    pub desc: Option<String>,
    #[serde(default)]
    pub max: usize,
    /// The value shown, as it is written.
    #[serde(skip)]
    pub cur: String,
}

#[derive(Deserialize)]
struct Patch {
    id: String,
    name: String,
    default: bool,
    desc: String,
}

#[derive(Deserialize)]
pub struct Key {
    pub key: String,
    pub label: String,
    pub default: String,
}

#[derive(Deserialize)]
pub struct Preset {
    pub name: String,
    pub desc: String,
    /// The game patches it switches on; it switches the others off.
    pub patches: Vec<String>,
    pub set: Vec<[String; 3]>,
}

#[derive(Deserialize)]
struct File {
    options: Vec<Opt>,
    patches: Vec<Patch>,
    keyboard: Vec<Key>,
    presets: Vec<Preset>,
}

/// Every setting (the game patches among them, on the tab "patches"), the keyboard's keys and the presets.
pub struct Options {
    pub all: Vec<Opt>,
    pub keyboard: Vec<Key>,
    pub presets: Vec<Preset>,
}

impl Opt {
    pub fn index(&self) -> Option<usize> {
        self.values.iter().position(|v| v.eq_ignore_ascii_case(&self.cur))
    }

    /// A switch on: also what a hand wrote as 1, true or yes, so that it is not shown off and then saved so.
    pub fn on(&self) -> bool {
        let is = |v: &str| self.cur.eq_ignore_ascii_case(v);
        self.kind == Kind::Switch
            && (is(&self.values[1]) || (self.values[1] == "on" && (is("1") || is("true") || is("yes"))))
    }

    /// The value's name in a list, in English; the value itself where the file has one of its own.
    pub fn name(&self) -> &str {
        self.index().and_then(|i| self.names.get(i)).unwrap_or(&self.cur)
    }

    pub fn short_name(&self) -> &str {
        let short = self.short.as_ref().and_then(|s| s.get(self.index()?));
        short.map_or_else(|| self.name(), String::as_str)
    }

    pub fn switch(&mut self, on: bool) {
        self.cur = self.values[on as usize].clone();
    }
}

impl Default for Options {
    fn default() -> Self {
        let f: File = serde_json::from_str(include_str!("../../options.json")).expect("options.json is checked by a test");
        let mut all = f.options;
        all.extend(f.patches.into_iter().map(|p| Opt {
            tab: "patches".into(),
            section: "patches".into(),
            key: p.id,
            default: if p.default { "on" } else { "off" }.into(),
            label: p.name,
            kind: Kind::Switch,
            values: vec!["off".into(), "on".into()],
            names: Vec::new(),
            short: None,
            desc: Some(p.desc).filter(|d| !d.is_empty()),
            max: 0,
            cur: String::new(),
        }));
        for o in &mut all {
            o.cur = o.default.clone();
        }
        Self { all, keyboard: f.keyboard, presets: f.presets }
    }
}

impl Options {
    pub fn read(&mut self, s: &Settings) {
        for o in &mut self.all {
            o.cur = s.get(&o.section, &o.key).unwrap_or_else(|| o.default.clone());
        }
    }

    pub fn write(&self, s: &mut Settings) {
        for o in &self.all {
            s.set(&o.section, &o.key, &o.cur);
        }
    }

    pub fn find(&self, section: &str, key: &str) -> Option<&Opt> {
        self.all.iter().find(|o| o.section == section && o.key == key)
    }

    pub fn find_mut(&mut self, section: &str, key: &str) -> Option<&mut Opt> {
        self.all.iter_mut().find(|o| o.section == section && o.key == key)
    }

    /// The preset the patches and the settings match.
    pub fn preset(&self) -> Option<usize> {
        self.presets.iter().position(|p| {
            self.all.iter().filter(|o| o.section == "patches").all(|o| o.on() == p.patches.contains(&o.key))
                && p.set.iter().all(|[s, k, v]| self.find(s, k).is_none_or(|o| o.cur.eq_ignore_ascii_case(v)))
        })
    }

    /// Every choice as at first; what was typed in stays.
    pub fn defaults(&mut self) {
        for o in self.all.iter_mut().filter(|o| o.kind != Kind::Text) {
            o.cur = o.default.clone();
        }
    }

    pub fn apply(&mut self, preset: usize) {
        let p = &self.presets[preset];
        for o in &mut self.all {
            if o.section == "patches" {
                o.switch(p.patches.contains(&o.key));
            } else if let Some([_, _, v]) = p.set.iter().find(|[s, k, _]| *s == o.section && *k == o.key) {
                o.cur = v.clone();
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_first_start_shows_the_first_preset() {
        assert_eq!(Options::default().preset(), Some(0));
    }

    #[test]
    fn each_preset_is_known_again() {
        let mut o = Options::default();
        for i in (0..o.presets.len()).rev() {
            o.apply(i);
            assert_eq!(o.preset(), Some(i), "{}", o.presets[i].name);
        }
        o.find_mut("graphics", "scaling").unwrap().cur = "sharp".into();
        assert_eq!(o.preset(), None);
    }

    #[test]
    fn every_default_is_a_choice() {
        for o in Options::default().all.iter().filter(|o| o.kind != Kind::Text) {
            assert!(o.index().is_some(), "{}.{} = {}", o.section, o.key, o.cur);
        }
    }

    #[test]
    fn a_switch_takes_what_the_game_takes() {
        let mut o = Options::default();
        for (key, v, on) in [("vsync", "YES", true), ("vsync", "0", false), ("async_shaders", "2", true), ("async_shaders", "1", false)] {
            let o = o.all.iter_mut().find(|o| o.key == key).unwrap();
            o.cur = v.into();
            assert_eq!(o.on(), on, "{key} = {v}");
        }
    }
}
