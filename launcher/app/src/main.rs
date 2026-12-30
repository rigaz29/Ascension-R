//! The Ascension-R launcher in Rust: experimental, beside the one in Ascension-R.exe (port/launcher.cpp).
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod gpu;
mod theme;
mod widgets;
mod window;

use egui::{self, Align2, CentralPanel, Id, Panel, Rect, ScrollArea, Sense, Ui, pos2, vec2};
use launcher_core::{i18n::Texts, options::{Kind, Options}, settings::Settings};
use std::path::PathBuf;
use theme::*;
use windows::Win32::System::LibraryLoader::{LOAD_LIBRARY_SEARCH_SYSTEM32, SetDefaultDllDirectories};

/// The pages, by options.json's tabs, and their names.
const PAGES: [(&str, &str); 7] = [
    ("graphics", "Graphics"), ("display", "Display"), ("controls", "Controls"), ("patches", "Game patches"),
    ("cheats", "Cheats"), ("online", "Multiplayer"), ("system", "System"),
];

struct Launcher {
    settings: Settings,
    options: Options,
    texts: Texts,
    page: usize,
    /// When the page shown was opened, in egui's time.
    since: f64,
    /// Whether the page scrolled in this frame.
    moved: bool,
    /// ARL_FRAMES: a file for the time between frames and the work in each, in milliseconds.
    frames: Option<(PathBuf, String)>,
}

impl Launcher {
    fn new(settings: Settings) -> Self {
        let mut options = Options::default();
        options.read(&settings);
        let texts = Texts::new(options.find("launcher", "language").map_or("en", |o| &o.cur));
        let frames = std::env::var_os("ARL_FRAMES").map(|p| (p.into(), String::new()));
        Self { settings, options, texts, page: 0, since: -1.0, moved: false, frames }
    }

    fn sidebar(&mut self, ui: &mut Ui) {
        let area = ui.max_rect();
        ui.painter().text(area.min + vec2(22.0, 24.0), Align2::LEFT_TOP, "ASCENSION-R", bold(21.0), GOLD);
        ui.painter().text(area.min + vec2(22.0, 50.0), Align2::LEFT_TOP, "Rust, experimental", regular(13.0), MUTED);
        let row = |i: f32| Rect::from_min_size(area.min + vec2(12.0, 88.0 + i * 44.0), vec2(area.width() - 24.0, 40.0));
        let at = ui.ctx().animate_value_with_time(Id::unique("page"), self.page as f32, SLIDE);
        let plate = row(at);
        ui.painter().rect_filled(plate, 8, CARD_HI);
        ui.painter().rect_filled(Rect::from_min_size(plate.min + vec2(0.0, 11.0), vec2(3.0, 18.0)), 2, GOLD);
        for (i, (tab, name)) in PAGES.iter().enumerate() {
            if widgets::nav(ui, row(i as f32), Id::unique(tab), self.texts.t(name), i == self.page) && i != self.page {
                self.open(i, ui);
            }
        }
    }

    fn open(&mut self, page: usize, ui: &Ui) {
        self.page = page;
        self.since = ui.input(|i| i.time);
    }

    /// One setting: its name and what it does on the left, its control on the right.
    fn row(ui: &mut Ui, texts: &Texts, o: &mut launcher_core::options::Opt, first: bool) {
        let id = Id::unique((&o.section, &o.key));
        let width = ui.available_width();
        let short: Option<Vec<&str>> = o.short.as_ref().map(|s| s.iter().map(|n| texts.t(n)).collect());
        let control = match (&o.kind, &short) {
            (Kind::Switch, _) => widgets::SWITCH.x,
            (Kind::Choice, Some(s)) => widgets::choices_width(ui, s),
            _ => 300.0,
        };
        let text = width - control - 72.0;
        let label = ui.painter().layout_no_wrap(texts.t(&o.label).into(), bold(15.5), TEXT);
        let desc = o.desc.as_ref().map(|d| ui.painter().layout(texts.t(d).into(), regular(14.0), MUTED, text));
        let tall = label.size().y + desc.as_ref().map_or(0.0, |d| d.size().y + 4.0);
        let (rect, _) = ui.allocate_exact_size(vec2(width, (tall + 30.0).max(64.0)), Sense::hover());
        if !ui.is_rect_visible(rect) {
            return;
        }
        if !first {
            ui.painter().hline(rect.left() + 20.0..=rect.right() - 20.0, rect.top(), egui::Stroke::new(1.0, LINE));
        }
        let mut at = pos2(rect.left() + 20.0, rect.center().y - tall / 2.0);
        ui.painter().galley(at, label.clone(), TEXT);
        if let Some(d) = desc {
            at.y += label.size().y + 4.0;
            ui.painter().galley(at, d, MUTED);
        }
        let (right, middle) = (rect.right() - 20.0, rect.center().y);
        let box_ = Rect::from_min_size(pos2(right - 300.0, middle - 17.0), vec2(300.0, 34.0));
        match (&o.kind, short) {
            (Kind::Switch, _) => {
                let on = o.on();
                if widgets::switch(ui, pos2(right - widgets::SWITCH.x, middle - widgets::SWITCH.y / 2.0), id, on) {
                    o.switch(!on);
                }
            }
            (Kind::Choice, Some(names)) => {
                if let Some(i) = widgets::choices(ui, right, middle, id, &names, o.index()) {
                    o.cur = o.values[i].clone();
                }
            }
            (Kind::Choice, None) => {
                let names: Vec<&str> = o.names.iter().map(|n| texts.t(n)).collect();
                let shown = o.index().map_or(o.cur.as_str(), |i| names[i]);
                if let Some(i) = widgets::list(ui, box_, id, &names, shown, o.index()) {
                    o.cur = o.values[i].clone();
                }
            }
            (Kind::Text, _) => {
                ui.painter().rect_filled(box_, 8, CONTROL);
                ui.put(box_.shrink2(vec2(10.0, 4.0)), egui::TextEdit::singleline(&mut o.cur).frame(egui::Frame::NONE).char_limit(o.max));
            }
        }
    }

    fn page(&mut self, ui: &mut Ui) {
        let (tab, name) = PAGES[self.page];
        let age = (ui.input(|i| i.time) - self.since) as f32 / SLIDE;
        let seen = if age >= 1.0 { 1.0 } else { ui.ctx().request_repaint(); 1.0 - (1.0 - age.max(0.0)).powi(3) };
        ui.multiply_opacity(seen);
        let area = ui.max_rect();
        ui.painter().text(area.min + vec2(28.0, 26.0), Align2::LEFT_TOP, self.texts.t(name), bold(25.0), TEXT);
        let view = Rect::from_min_max(area.min + vec2(28.0, 74.0 + 10.0 * (1.0 - seen)), area.max - vec2(12.0, 0.0));
        ui.scope_builder(egui::UiBuilder::new().max_rect(view), |ui| {
            ScrollArea::vertical().id_salt(tab).auto_shrink(false).show(ui, |ui| {
                ui.set_width(view.width() - 16.0);
                ui.spacing_mut().item_spacing = vec2(0.0, 0.0);
                let back = ui.painter().add(egui::Shape::Noop);
                let top = ui.cursor().min;
                let mut first = true;
                for o in self.options.all.iter_mut().filter(|o| o.tab == tab) {
                    Self::row(ui, &self.texts, o, first);
                    first = false;
                }
                let all = Rect::from_min_max(top, pos2(top.x + ui.available_width(), ui.cursor().min.y));
                ui.painter().set(back, egui::epaint::RectShape::new(all, 10, CARD, egui::Stroke::new(1.0, LINE), egui::StrokeKind::Inside));
                ui.add_space(20.0);
            });
        });
    }

    fn footer(&mut self, ui: &mut Ui) {
        let area = ui.max_rect();
        ui.painter().hline(area.x_range(), area.top(), egui::Stroke::new(1.0, LINE));
        let preset = self.options.preset().map_or("Custom setup", |i| &self.options.presets[i].name);
        ui.painter().text(area.left_center() + vec2(28.0, 0.0), Align2::LEFT_CENTER, self.texts.t(preset), bold(17.0), GOLD);
        let save = Rect::from_center_size(area.right_center() - vec2(28.0 + 60.0, 0.0), vec2(120.0, 42.0));
        if widgets::button(ui, save, Id::unique("save"), self.texts.t("SAVE"), true).clicked() {
            self.options.write(&mut self.settings);
            if let Err(e) = self.settings.save() {
                eprintln!("{}: {e}", self.settings.path().display());
            }
        }
    }
}

impl window::App for Launcher {
    fn dress(&mut self, ctx: &egui::Context) {
        fonts(ctx);
        style(ctx);
    }

    fn ui(&mut self, ui: &mut Ui) {
        self.moved = ui.input(|i| i.smooth_scroll_delta().y != 0.0);
        let plain = |fill| egui::Frame::new().fill(fill);
        Panel::left("side").exact_size(212.0).resizable(false).show_separator_line(false).frame(plain(SIDE)).show(ui, |ui| self.sidebar(ui));
        Panel::bottom("foot").exact_size(74.0).resizable(false).show_separator_line(false).frame(plain(BG)).show(ui, |ui| self.footer(ui));
        CentralPanel::default().frame(plain(BG)).show(ui, |ui| self.page(ui));
        if ui.input(|i| i.key_pressed(egui::Key::PageDown)) {
            self.open((self.page + 1) % PAGES.len(), ui);
        }
    }

    fn shown(&mut self, since: f32, work: f32) {
        if let Some((_, log)) = &mut self.frames {
            log.push_str(&format!("{since:.3} {work:.3} {}\n", self.moved as u8));
        }
    }

    fn end(&mut self) {
        if let Some((path, log)) = &self.frames {
            let _ = std::fs::write(path, log);
        }
    }
}

fn main() -> Result<(), Box<dyn std::error::Error>> {
    // Windows' own DLLs, not a graphics mod's in the game's folder (see build.rs).
    unsafe { SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32)? };
    let mut args = std::env::args_os().skip(1);
    let mut path = PathBuf::from("ascension-r.ini");
    while let Some(a) = args.next() {
        if a == "--settings" && let Some(p) = args.next() {
            path = p.into();
        }
    }
    let settings = Settings::load(&path)?;
    let window = egui::ViewportBuilder::default().with_title("Ascension-R").with_inner_size([1120.0, 720.0]).with_resizable(false);
    window::run(window, Launcher::new(settings))
}
