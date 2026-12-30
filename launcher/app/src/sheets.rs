//! What opens over the pages: the keyboard's keys, and the search for a setting.

use crate::theme::*;
use crate::window::{caught, catch};
use crate::{Launcher, PAGES, widgets};
use egui::{self, Align2, Id, Key, Modal, Rect, Sense, Ui, pos2, vec2};
use launcher_core::keys;

#[derive(Default)]
pub enum Sheet {
    #[default]
    None,
    /// The keyboard's bindings while they are edited, and the one that waits for a key.
    Keys(Vec<String>, Option<usize>),
    /// What was typed, and the result the arrows are on.
    Search(String, usize),
}

/// A place a search leads to: a page, and the setting there.
struct Found {
    page: usize,
    at: Option<(String, String)>,
    label: String,
}

impl Launcher {
    pub fn open_keys(&mut self) {
        let of = |k: &launcher_core::options::Key| self.settings.get("keyboard", &k.key).unwrap_or(k.default.clone());
        self.sheet = Sheet::Keys(self.options.keyboard.iter().map(of).collect(), None);
    }

    pub fn sheets(&mut self, ui: &mut Ui) {
        let frame = egui::Frame::new().fill(CARD_HI).stroke(egui::Stroke::new(1.0, CONTROL_HI)).corner_radius(12);
        let modal = |name| Modal::new(Id::unique(name)).backdrop_color(BG.gamma_multiply(0.75)).frame(frame);
        let keep = match std::mem::take(&mut self.sheet) {
            Sheet::None => return,
            Sheet::Keys(keys, wait) => modal("keys").show(ui.ctx(), |ui| self.keys(ui, keys, wait)).inner,
            Sheet::Search(text, at) => {
                let area = Modal::default_area(Id::unique("search")).anchor(Align2::CENTER_TOP, vec2(0.0, 96.0));
                let r = modal("search").area(area).show(ui.ctx(), |ui| self.search(ui, text, at));
                if r.backdrop_response.clicked() { Sheet::None } else { r.inner }
            }
        };
        self.sheet = keep;
    }

    fn keys(&mut self, ui: &mut Ui, mut keys: Vec<String>, mut wait: Option<usize>) -> Sheet {
        let rows = keys.len().div_ceil(2);
        let size = vec2(860.0, 118.0 + rows as f32 * 34.0 + 68.0);
        let (area, _) = ui.allocate_exact_size(size, Sense::hover());
        let t = &self.texts;
        ui.painter().text(area.min + vec2(28.0, 22.0), Align2::LEFT_TOP, t.t("KEYBOARD KEYS"), bold(20.0), GOLD);
        let help = "Click an action, then press a key or a mouse button. Backspace clears it, Esc gives up. Edit ascension-r.ini \
                    to give an action more than one key.";
        let help = ui.painter().layout(t.t(help).into(), regular(14.0), MUTED, size.x - 56.0);
        ui.painter().galley(area.min + vec2(28.0, 54.0), help, MUTED);
        // A key pressed while a binding waits for one.
        if let Some(i) = wait && let Some(vk) = caught() {
            const BACK: u8 = 0x08;
            const ESCAPE: u8 = 0x1B;
            const DELETE: u8 = 0x2E;
            match vk {
                ESCAPE => wait = None,
                BACK | DELETE => {
                    keys[i].clear();
                    wait = None;
                }
                _ => match keys::name(vk) {
                    Some(n) => {
                        keys[i] = n;
                        wait = None;
                    }
                    None => catch(true),   // the game has no name for it: the next one
                },
            }
        }
        let column = (size.x - 56.0 - 28.0) / 2.0;
        for (i, k) in self.options.keyboard.iter().enumerate() {
            let at = area.min + vec2(28.0 + (i % 2) as f32 * (column + 28.0), 104.0 + (i / 2) as f32 * 34.0);
            ui.painter().text(at + vec2(0.0, 15.0), Align2::LEFT_CENTER, t.t(&k.label), regular(15.0), TEXT);
            let r = Rect::from_min_size(at + vec2(column - 210.0, 0.0), vec2(210.0, 30.0));
            let (text, color) = if wait == Some(i) {
                (t.t("Press a key or button"), GOLD)
            } else if keys[i].is_empty() {
                (t.t("(none)"), MUTED)
            } else {
                (keys[i].as_str(), TEXT)
            };
            if widgets::field(ui, r, Id::unique(("key", i)), text, color, wait == Some(i)).clicked() {
                wait = Some(i);
                catch(true);
            }
        }
        let y = area.bottom() - 58.0;
        let mut x = area.right() - 28.0;
        let mut button = |ui: &mut Ui, name: &str, gold| {
            let w = (widgets::text_width(ui, t.t(name), bold(15.0)) + 40.0).max(96.0);
            let r = Rect::from_min_size(pos2(x - w, y), vec2(w, 38.0));
            x -= w + 10.0;
            widgets::button(ui, r, Id::unique(name), t.t(name), gold).clicked()
        };
        let key = |k| wait.is_none() && ui.input(|i| i.key_pressed(k));
        let (enter, escape) = (key(Key::Enter), key(Key::Escape));
        let ok = button(ui, "OK", true) || enter;
        let cancel = button(ui, "CANCEL", false) || escape;
        if button(ui, "DEFAULTS", false) {
            keys = self.options.keyboard.iter().map(|k| k.default.clone()).collect();
        }
        if ok {
            for (k, v) in self.options.keyboard.iter().zip(&keys) {
                self.settings.set("keyboard", &k.key, v);
            }
        }
        if ok || cancel {
            catch(false);
            return Sheet::None;
        }
        Sheet::Keys(keys, wait)
    }

    /// The settings that have what was typed: in their names first, then in what is said about them. English counts in
    /// every language.
    fn find(&self, text: &str) -> Vec<Found> {
        let words: Vec<String> = text.split_whitespace().map(str::to_lowercase).collect();
        let t = &self.texts;
        let in_all = |s: &str| {
            let s = s.to_lowercase();
            words.iter().all(|w| s.contains(w))
        };
        let mut out: Vec<(u8, Found)> = Vec::new();
        let mut add = |page: usize, at: Option<(&str, &str)>, label: &str, desc: &str| {
            let both = |s: &str| format!("{} {s} {}", t.t(s), t.t(PAGES[page].1));
            let rank = if words.is_empty() { u8::from(at.is_some()) } else if in_all(&both(label)) {
                u8::from(!words.first().is_some_and(|w| t.t(label).to_lowercase().starts_with(w)))
            } else if in_all(&format!("{} {}", both(label), both(desc))) { 2 } else { return };
            let at = at.map(|(s, k)| (s.to_owned(), k.to_owned()));
            out.push((rank, Found { page, at, label: t.t(label).into() }));
        };
        for (i, (_, name, _)) in PAGES.iter().enumerate() {
            add(i, None, name, "");
        }
        for o in self.options.all.iter().filter(|o| self.machine.shows(o)) {
            if let Some(page) = crate::page_of(&o.tab) {
                add(page, Some((&o.section, &o.key)), &o.label, o.desc.as_deref().unwrap_or(""));
            }
        }
        if let Some(page) = crate::page_of("controls") {
            add(page, Some(("keyboard", "")), "Keyboard keys", "Which key or mouse button plays each PS3 button.");
        }
        out.sort_by_key(|f| f.0);
        out.into_iter().map(|f| f.1).collect()
    }

    fn search(&mut self, ui: &mut Ui, mut text: String, mut at: usize) -> Sheet {
        const ROW: f32 = 38.0;
        const SHOWN: usize = 9;
        let (up, down, enter, escape) = ui.input_mut(|i| {
            let none = egui::Modifiers::NONE;
            (i.consume_key(none, Key::ArrowUp), i.consume_key(none, Key::ArrowDown), i.key_pressed(Key::Enter), i.key_pressed(Key::Escape))
        });
        let found = self.find(&text);
        if down {
            at += 1;
        }
        at = at.min(found.len().saturating_sub(1)).saturating_sub(up as usize);
        let first = at.saturating_sub(SHOWN - 1);
        let shown = found.len().clamp(1, SHOWN);
        let (area, _) = ui.allocate_exact_size(vec2(620.0, 70.0 + shown as f32 * ROW + 12.0), Sense::hover());
        let input = Rect::from_min_size(area.min + vec2(20.0, 16.0), vec2(580.0, 38.0));
        ui.painter().rect_filled(input, 8, CONTROL);
        let hint = egui::RichText::new(self.texts.t("Search settings")).color(MUTED);
        let edit = egui::TextEdit::singleline(&mut text).id(Id::unique("search text")).font(regular(17.0)).hint_text(hint)
            .frame(egui::Frame::NONE).align(Align2::LEFT_CENTER);
        let r = ui.place(input.shrink2(vec2(14.0, 4.0)), edit);
        r.request_focus();
        if r.changed() {
            at = 0;
        }
        let mut picked = enter.then_some(at);
        if found.is_empty() {
            ui.painter().text(area.min + vec2(34.0, 70.0 + ROW / 2.0), Align2::LEFT_CENTER, self.texts.t("Nothing found"), regular(15.0), MUTED);
        }
        for (i, f) in found.iter().enumerate().skip(first).take(SHOWN) {
            let row = Rect::from_min_size(area.min + vec2(20.0, 66.0 + (i - first) as f32 * ROW), vec2(580.0, ROW - 2.0));
            if widgets::result(ui, row, Id::unique(("found", i)), &f.label, self.texts.t(PAGES[f.page].1), i == at && !r.changed()) {
                picked = Some(i);
            }
        }
        if let Some(f) = picked.and_then(|i| found.into_iter().nth(i)) {
            self.open(f.page, ui);
            self.jump = f.at;
            return Sheet::None;
        }
        if escape { Sheet::None } else { Sheet::Search(text, at) }
    }
}
