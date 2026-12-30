//! The Ascension-R launcher in Rust: experimental, beside the one in Ascension-R.exe (port/launcher.cpp), which does what
//! this one does not yet.
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod gpu;
mod machine;
mod play;
mod sheets;
mod theme;
mod widgets;
mod window;

use egui::{self, Align2, CentralPanel, Color32, Id, Key, Panel, Rect, ScrollArea, Sense, Ui, pos2, vec2};
use launcher_core::i18n::{Texts, put};
use launcher_core::options::{Kind, Opt, Options};
use launcher_core::ready::{Code, Level, Machine, Ready, online_notes, summary, view_height};
use launcher_core::{game, online, place, settings::Settings};
use machine::News;
use sheets::Sheet;
use std::path::PathBuf;
use std::process::Command;
use std::sync::mpsc::{Receiver, Sender};
use theme::*;
use windows::Win32::System::LibraryLoader::{LOAD_LIBRARY_SEARCH_SYSTEM32, SetDefaultDllDirectories};
use windows::Win32::UI::WindowsAndMessaging::AllowSetForegroundWindow;

/// The pages, by options.json's tabs, their names and what is on them.
const PAGES: [(&str, &str, &str); 8] = [
    ("play", "Play", ""),
    ("graphics", "Graphics", "How the picture is scaled, smoothed and filtered."),
    ("display", "Display", "The window, its pace and the frame rate display."),
    ("controls", "Controls", "Controller and keyboard."),
    ("patches", "Game patches", "Switches that change what the game draws, for speed."),
    ("cheats", "Cheats", "For an easier fight. The game reads these when it starts; multiplayer turns them off until the next start."),
    ("online", "Multiplayer", "Play with other players: found by the game itself, or through a host."),
    ("system", "System", "The game's folder, language, saves and this window."),
];

/// The page a tab's settings are on: the mods' and the trophies' few on System, until those have pages here.
fn page_of(tab: &str) -> Option<usize> {
    let tab = if tab == "mods" || tab == "trophies" { "system" } else { tab };
    PAGES.iter().position(|p| p.0 == tab)
}

struct Launcher {
    /// Ascension-R.exe's folder.
    program: PathBuf,
    /// --settings: a file other than the one Ascension-R.exe finds itself.
    given: Option<PathBuf>,
    settings: Settings,
    options: Options,
    texts: Texts,
    machine: Machine,
    /// The game's files, once they were looked at.
    ready: Option<Ready>,
    news: Option<(Receiver<News>, Sender<String>)>,
    /// Play was pressed before they were.
    play_soon: bool,
    lan: Option<String>,
    page: usize,
    sheet: Sheet,
    /// The setting a search leads to, and the one it led to with when.
    jump: Option<(String, String)>,
    found: Option<(Id, f64)>,
    /// What is said at the foot, whether it is bad news, and until when.
    toast: Option<(String, bool, f64)>,
    done: bool,
    /// When the page shown was opened, in egui's time.
    since: f64,
    /// Whether the page scrolled in this frame.
    moved: bool,
    /// ARL_FRAMES: a file for the time between frames and the work in each, in milliseconds.
    frames: Option<(PathBuf, String)>,
}

/// A row's words: its name and the lines under it. Where its control goes, or None when the row is out of sight.
fn row(ui: &mut Ui, first: bool, name: &str, lines: &[(&str, Color32)], control: f32) -> Rect {
    let width = ui.available_width();
    let name = ui.painter().layout_no_wrap(name.into(), bold(15.5), TEXT);
    let room = width - 40.0 - if control > 0.0 { control + 32.0 } else { 0.0 };
    let lines: Vec<_> = lines.iter().map(|(s, c)| ui.painter().layout((*s).into(), regular(14.0), *c, room)).collect();
    let tall = name.size().y + lines.iter().map(|l| l.size().y + 4.0).sum::<f32>();
    let (rect, _) = ui.allocate_exact_size(vec2(width, (tall + 30.0).max(64.0)), Sense::hover());
    if ui.is_rect_visible(rect) {
        if !first {
            ui.painter().hline(rect.left() + 20.0..=rect.right() - 20.0, rect.top(), egui::Stroke::new(1.0, LINE));
        }
        let mut at = pos2(rect.left() + 20.0, rect.center().y - tall / 2.0);
        for g in std::iter::once(name).chain(lines) {
            let tall = g.size().y + 4.0;
            ui.painter().galley(at, g, TEXT);
            at.y += tall;
        }
    }
    rect
}

impl Launcher {
    fn new(program: PathBuf, given: Option<PathBuf>) -> std::io::Result<Self> {
        let mut options = Options::default();
        let file = given.clone().unwrap_or_else(|| place::settings_path(&program));
        let settings = place::load(&file, &options)?;
        options.read(&settings);
        // NVIDIA's frame generation is turned off in the game (main.cpp).
        if let Some(o) = options.find_mut("graphics", "frame_generation").filter(|o| o.cur.eq_ignore_ascii_case("dlss")) {
            o.cur = "off".into();
        }
        let texts = Self::texts(&options);
        let frames = std::env::var_os("ARL_FRAMES").map(|p| (p.into(), String::new()));
        Ok(Self {
            program, given, settings, options, texts, frames, machine: Machine::default(), ready: None, news: None, play_soon: false,
            lan: None, page: 0, sheet: Sheet::None, jump: None, found: None, toast: None, done: false, since: -1.0, moved: false,
        })
    }

    fn texts(o: &Options) -> Texts {
        Texts::new(o.find("launcher", "language").map_or("auto", |o| &o.cur))
    }

    fn choice(&self, section: &str, key: &str) -> &str {
        self.options.find(section, key).map_or("", |o| &o.cur)
    }

    /// Starts looking at the game and the PC, and takes in what was seen.
    fn listen(&mut self, ui: &Ui) {
        if self.news.is_none() {
            let api = self.choice("input", "api").to_owned();
            self.news = Some(machine::look(ui.ctx(), self.settings.clone(), self.program.clone(), api));
        }
        while let Some(n) = self.news.as_ref().and_then(|n| n.0.try_recv().ok()) {
            match n {
                News::Gpus(g) => self.machine.gpus = g,
                News::Pads(n, name) => self.machine.pads = (n, name),
                News::Ready(r) => {
                    if let Some(e) = &r.elf {
                        self.settings.set("paths", "elf", e);
                    }
                    self.ready = Some(*r);
                    if std::mem::take(&mut self.play_soon) {
                        self.play();
                    }
                }
            }
        }
    }

    // --- what the buttons do -------------------------------------------------------------------------------------

    fn say(&mut self, text: &str, bad: bool) {
        self.toast = Some((self.texts.t(text).to_owned(), bad, -1.0));
    }

    fn save(&mut self) -> bool {
        self.options.write(&mut self.settings);
        self.settings.set("launcher", "defaults", place::defaults_form());
        let done = std::fs::create_dir_all(place::data_dir(&self.settings)).and_then(|_| self.settings.save());
        if let Err(e) = &done {
            eprintln!("{}: {e}", self.settings.path().display());
            let text = put(self.texts.t("Could not write %s."), &[self.settings.path().display().to_string()]);
            self.say(&text, true);
        }
        done.is_ok()
    }

    /// Ascension-R.exe with these settings: the game, or its launcher. This window closes after it.
    fn start(&mut self, launcher: bool) {
        let exe = self.program.join("Ascension-R.exe");
        if !exe.is_file() {
            return self.say("Ascension-R.exe is not beside this launcher", true);
        }
        let mut c = Command::new(&exe);
        c.current_dir(&self.program);
        if let Some(f) = &self.given {
            c.arg("--settings").arg(std::path::absolute(f).unwrap_or(f.clone()));
        }
        c.args(["--set", if launcher { "launcher.show=on" } else { "launcher.show=off" }]);
        match c.spawn() {
            Ok(child) => {
                // The window in front may hand that place on: to the game's.
                let _ = unsafe { AllowSetForegroundWindow(child.id()) };
                self.done = true;
            }
            Err(e) => {
                let text = put(self.texts.t("Could not start the game: %s"), &[e.to_string()]);
                self.say(&text, true);
            }
        }
    }

    /// The launcher in Ascension-R.exe, for what is not here yet.
    fn open_full(&mut self) {
        if self.save() {
            self.start(true);
        }
    }

    fn play(&mut self) {
        let Some(r) = &self.ready else {
            self.play_soon = true;
            return self.say("Looking for the game\u{2026}", false);
        };
        if !r.elf_ok {
            let needed = r.needed();
            self.show("system");
            return self.say(needed, true);
        }
        match r.code(&self.options) {
            Code::Here => {}
            Code::NoKit => return self.say("No Kit folder to build the game's code with", true),
            _ => return self.open_full(),   // which says what it lacks, and builds it
        }
        // The second link leads where the game was found: one left to an RPCS3 since moved had the game start without its
        // update (issue #86).
        if r.game.state >= game::State::NoElf {
            let to = if r.game.disc { &r.game.update } else { &r.game.dir };
            let link = place::links(&self.settings).update;
            if !to.as_os_str().is_empty() && let Err((what, at)) = game::link(&link, to) {
                eprintln!("{what}: {}", at.display());
                return self.say("The game's folder could not be set", true);
            }
        }
        if !self.save() {
            return;
        }
        if let Some(p) = online::problem(&self.options, &self.program) {
            self.show("online");
            return self.say(p, true);
        }
        self.start(false);
    }

    fn show(&mut self, tab: &str) {
        self.page = page_of(tab).unwrap_or(0);
        self.since = -1.0;
    }

    fn open(&mut self, page: usize, ui: &Ui) {
        self.page = page;
        self.since = ui.input(|i| i.time);
    }

    // --- the window ----------------------------------------------------------------------------------------------

    fn sidebar(&mut self, ui: &mut Ui) {
        let area = ui.max_rect();
        ui.painter().text(area.min + vec2(22.0, 24.0), Align2::LEFT_TOP, "ASCENSION-R", bold(21.0), GOLD);
        let version = format!("{} \u{b7} {}", place::version(), self.texts.t("Rust, experimental"));
        ui.painter().text(area.min + vec2(22.0, 50.0), Align2::LEFT_TOP, version, regular(13.0), MUTED);
        let row = |i: f32| Rect::from_min_size(area.min + vec2(12.0, 88.0 + i * 44.0), vec2(area.width() - 24.0, 40.0));
        let at = ui.ctx().animate_value_with_time(Id::unique("page"), self.page as f32, SLIDE);
        let plate = row(at);
        ui.painter().rect_filled(plate, 8, CARD_HI);
        ui.painter().rect_filled(Rect::from_min_size(plate.min + vec2(0.0, 11.0), vec2(3.0, 18.0)), 2, GOLD);
        for (i, (tab, name, _)) in PAGES.iter().enumerate() {
            if widgets::nav(ui, row(i as f32), Id::unique(tab), self.texts.t(name), i == self.page) && i != self.page {
                self.open(i, ui);
            }
        }
        let foot = |i: f32| Rect::from_min_size(area.left_bottom() + vec2(16.0, -52.0 - i * 44.0), vec2(area.width() - 32.0, 36.0));
        let find = widgets::field(ui, foot(1.0), Id::unique("find"), self.texts.t("Search settings"), MUTED, false);
        if find.on_hover_text("Ctrl+K").clicked() {
            self.sheet = Sheet::Search(String::new(), 0);
        }
        if widgets::field(ui, foot(0.0), Id::unique("full"), self.texts.t("The full launcher"), TEXT2, false).clicked() {
            self.open_full();
        }
    }

    /// One setting: its name and what it does on the left, its control on the right.
    fn setting(ui: &mut Ui, texts: &Texts, o: &mut Opt, first: bool, desc: Option<&str>, warn: Option<&str>) -> Rect {
        let id = Id::unique((&o.section, &o.key));
        let room = ui.available_width() - 40.0 - 200.0;
        let control = match o.kind {
            Kind::Switch => widgets::SWITCH.x,
            Kind::Choice => widgets::choice_width(ui, room, o, texts),
            Kind::Text => widgets::LIST_W,
        };
        let lines: Vec<_> = desc.map(|d| (d, MUTED)).into_iter().chain(warn.map(|w| (w, WARN))).collect();
        let name = texts.t(&o.label).to_owned();
        let rect = row(ui, first, &name, &lines, control);
        if !ui.is_rect_visible(rect) {
            return rect;
        }
        let (right, middle) = (rect.right() - 20.0, rect.center().y);
        match o.kind {
            Kind::Switch => {
                let on = o.on();
                if widgets::switch(ui, pos2(right - widgets::SWITCH.x, middle - widgets::SWITCH.y / 2.0), id, on, &name) {
                    o.switch(!on);
                }
            }
            Kind::Choice => widgets::choice(ui, right, middle, room, id, o, texts),
            Kind::Text => {
                let rect = Rect::from_min_size(pos2(right - widgets::LIST_W, middle - 17.0), vec2(widgets::LIST_W, 34.0));
                ui.painter().rect_filled(rect, 8, CONTROL);
                let hint = egui::RichText::new(online::example(&o.key)).color(MUTED.gamma_multiply(0.6));
                let edit = egui::TextEdit::singleline(&mut o.cur).id(id).font(regular(15.0)).hint_text(hint)
                    .frame(egui::Frame::NONE).char_limit(o.max).align(Align2::LEFT_CENTER);
                let r = ui.place(rect.shrink2(vec2(12.0, 4.0)), edit);
                if r.changed() {
                    let key = o.key.clone();
                    o.cur.retain(|c| online::text_char(&key, c));
                }
                let bad = !o.cur.is_empty() && !online::text_ok(&o.key, &o.cur);
                if bad || r.has_focus() {
                    let edge = egui::Stroke::new(1.5, if bad { BAD } else { GOLD });
                    ui.painter().rect_stroke(rect, 8, edge, egui::StrokeKind::Inside);
                }
            }
        }
        rect
    }

    fn page(&mut self, ui: &mut Ui) {
        let (tab, name, about) = PAGES[self.page];
        let age = (ui.input(|i| i.time) - self.since) as f32 / SLIDE;
        let seen = if age >= 1.0 { 1.0 } else { ui.ctx().request_repaint(); 1.0 - (1.0 - age.max(0.0)).powi(3) };
        ui.multiply_opacity(seen);
        if self.page == 0 {
            return self.play_page(ui);
        }
        let area = ui.max_rect();
        ui.painter().text(area.min + vec2(28.0, 24.0), Align2::LEFT_TOP, self.texts.t(name), bold(25.0), TEXT);
        let about = ui.painter().layout(self.texts.t(about).into(), regular(14.0), MUTED, area.width() - 56.0);
        let head = 58.0 + about.size().y + 16.0;
        ui.painter().galley(area.min + vec2(28.0, 58.0), about, MUTED);
        let view = Rect::from_min_max(area.min + vec2(28.0, head + 10.0 * (1.0 - seen)), area.max - vec2(12.0, 0.0));
        ui.scope_builder(egui::UiBuilder::new().max_rect(view), |ui| {
            ScrollArea::vertical().id_salt(tab).auto_shrink(false).show(ui, |ui| {
                ui.set_width(view.width() - 16.0);
                ui.spacing_mut().item_spacing = vec2(0.0, 0.0);
                let back = ui.painter().add(egui::Shape::Noop);
                let top = ui.cursor().min;
                self.rows(ui);
                let all = Rect::from_min_max(top, pos2(top.x + ui.available_width(), ui.cursor().min.y));
                ui.painter().set(back, egui::epaint::RectShape::new(all, 10, CARD, egui::Stroke::new(1.0, LINE), egui::StrokeKind::Inside));
                ui.add_space(20.0);
            });
        });
    }

    fn rows(&mut self, ui: &mut Ui) {
        let tab = PAGES[self.page].0;
        let mut first = true;
        if tab == "system" {
            self.system_rows(ui);
            first = false;
        }
        let screen = ui.input(|i| i.viewport().monitor_size).unwrap_or(vec2(1920.0, 1080.0)) * ui.pixels_per_point();
        let view = view_height(&self.options, (screen.x, screen.y), ui.pixels_per_point());
        let was = [("launcher", "language"), ("input", "api")].map(|(s, k)| self.choice(s, k).to_owned());
        for i in 0..self.options.all.len() {
            let o = &self.options.all[i];
            if page_of(&o.tab) != Some(self.page) || !self.machine.shows(o) {
                continue;
            }
            let desc = self.machine.desc(o, &self.texts);
            let warn = self.ready.as_ref().and_then(|r| r.warning(o, &self.options, &self.machine, view, &self.texts));
            let o = &mut self.options.all[i];
            let rect = Self::setting(ui, &self.texts, o, first, desc.as_deref(), warn.as_deref());
            let at = (o.section.clone(), o.key.clone());
            self.led_here(ui, rect, at);
            first = false;
        }
        if self.choice("launcher", "language") != was[0] {
            self.texts = Self::texts(&self.options);
        }
        if self.choice("input", "api") != was[1] && let Some((_, api)) = &self.news {
            let _ = api.send(self.choice("input", "api").into());
        }
        match tab {
            "controls" => {
                let edit = self.texts.t("Edit keys\u{2026}");
                let w = widgets::text_width(ui, edit, bold(14.0)) + 40.0;
                let desc = self.texts.t("Which key or mouse button plays each PS3 button.");
                let r = row(ui, false, self.texts.t("Keyboard keys"), &[(desc, MUTED)], w);
                let b = Rect::from_min_size(pos2(r.right() - 20.0 - w, r.center().y - 17.0), vec2(w, 34.0));
                let open = widgets::small_button(ui, b, Id::unique("edit keys"), edit).clicked();
                self.led_here(ui, r, ("keyboard".into(), String::new()));
                if open {
                    self.open_keys();
                }
            }
            "patches" => self.note(ui, "Off: drawn as on the PS3. The game reads these when it starts."),
            "online" => {
                if self.lan.is_none() && self.choice("online", "mode").eq_ignore_ascii_case("host") {
                    self.lan = Some(online::lan());
                }
                for n in online_notes(&self.options, self.lan.as_deref().unwrap_or(""), &self.texts) {
                    self.note(ui, &n);
                }
            }
            _ => {}
        }
    }

    /// A search ends at this row: scrolled to, and lit for a moment.
    fn led_here(&mut self, ui: &Ui, rect: Rect, at: (String, String)) {
        let now = ui.input(|i| i.time);
        let id = Id::unique(("lit", &at));
        if self.jump.as_ref() == Some(&at) {
            self.jump = None;
            self.found = Some((id, now));
            ui.scroll_to_rect(rect.expand2(vec2(0.0, 40.0)), Some(egui::Align::Center));
        }
        if let Some((f, since)) = self.found && f == id {
            let left = 1.0 - ((now - since) as f32 / 1.6);
            if left <= 0.0 {
                self.found = None;
            } else {
                ui.painter().rect_stroke(rect.shrink(4.0), 8, egui::Stroke::new(2.0, GOLD.gamma_multiply(left.min(0.5) * 2.0)), egui::StrokeKind::Inside);
                ui.ctx().request_repaint();
            }
        }
    }

    fn note(&self, ui: &mut Ui, text: &str) {
        let width = ui.available_width();
        let g = ui.painter().layout(self.texts.t(text).into(), regular(14.0), MUTED, width - 66.0);
        let (r, _) = ui.allocate_exact_size(vec2(width, g.size().y + 22.0), Sense::hover());
        ui.painter().hline(r.left() + 20.0..=r.right() - 20.0, r.top(), egui::Stroke::new(1.0, LINE));
        widgets::sign(ui, r.min + vec2(28.0, 20.0), Level::Info);
        ui.painter().galley(r.min + vec2(46.0, 11.0), g, MUTED);
    }

    fn system_rows(&mut self, ui: &mut Ui) {
        let t = &self.texts;
        let (folder, (level, status)) = match &self.ready {
            Some(r) => (r.folder(t), r.status(t)),
            None => (String::new(), (Level::Info, t.t("Looking for the game\u{2026}").into())),
        };
        let lines = [(folder.as_str(), TEXT2), (status.as_str(), widgets::level_color(level))];
        row(ui, true, t.t("Game folder"), &lines[folder.is_empty() as usize..], 0.0);
        let open = t.t("Open the full launcher");
        let w = widgets::text_width(ui, open, bold(14.0)) + 40.0;
        let desc = t.t("Finding and decrypting the game, building its code and the shaders, mods, trophies, saves, updates and \
                        reports are in the full launcher for now. Your settings are saved, and this window closes.");
        let r = row(ui, false, t.t("The full launcher"), &[(desc, MUTED)], w);
        let b = Rect::from_min_size(pos2(r.right() - 20.0 - w, r.center().y - 17.0), vec2(w, 34.0));
        if widgets::small_button(ui, b, Id::unique("full launcher"), open).clicked() {
            self.open_full();
        }
    }

    fn footer(&mut self, ui: &mut Ui) {
        let area = ui.max_rect();
        ui.painter().hline(area.x_range(), area.top(), egui::Stroke::new(1.0, LINE));
        let mut x = area.right() - 28.0;
        let mut button = |ui: &mut Ui, name: &str, gold: bool, least: f32| {
            let text = self.texts.t(name);
            let w = (widgets::text_width(ui, text, bold(if gold { 18.0 } else { 15.0 })) + 36.0).max(least);
            let r = Rect::from_center_size(pos2(x - w / 2.0, area.center().y), vec2(w, 44.0));
            x -= w + 10.0;
            widgets::button(ui, r, Id::unique(name), text, gold).clicked()
        };
        let play = button(ui, "PLAY", true, 170.0);
        let quit = button(ui, "QUIT", false, 80.0);
        let save = button(ui, "SAVE", false, 80.0);
        let defaults = button(ui, "DEFAULTS", false, 80.0);
        let left = Rect::from_min_max(area.min + vec2(28.0, 0.0), pos2(x - 10.0, area.bottom()));
        let now = ui.input(|i| i.time);
        if let Some((text, bad, until)) = &mut self.toast {
            if *until < 0.0 {
                *until = now + if *bad { 6.0 } else { 2.5 };
            }
            if now < *until {
                ui.ctx().request_repaint_after_secs((*until - now) as f32);
                let level = if *bad { Level::Bad } else { Level::Ok };
                let g = ui.painter().layout(text.clone(), bold(15.0), if *bad { BAD } else { TEXT }, left.width() - 28.0);
                widgets::sign(ui, left.left_center() + vec2(8.0, 0.0), level);
                ui.painter().galley(pos2(left.left() + 28.0, left.center().y - g.size().y / 2.0), g, TEXT);
            } else {
                self.toast = None;
            }
        }
        if self.toast.is_none() {
            let name = match self.options.preset() {
                Some(i) => put(self.texts.t("%ls preset"), &[self.texts.t(&self.options.presets[i].name).into()]),
                None => self.texts.t("Custom setup").into(),
            };
            let line = |y: f32| Rect::from_center_size(pos2(left.center().x, left.center().y + y), vec2(left.width(), 20.0));
            widgets::cut_text(ui, line(-11.0), &name, bold(16.0), GOLD);
            widgets::cut_text(ui, line(11.0), &summary(&self.options, &self.texts), regular(13.5), MUTED);
        }
        if defaults {
            self.options.defaults();
            self.texts = Self::texts(&self.options);
            self.say("Defaults back: Save or Play keeps them", false);
        }
        if save {
            self.save_said();
        }
        if quit {
            self.done = true;
        }
        if play {
            self.play();
        }
    }

    fn save_said(&mut self) {
        if self.save() {
            self.say("Saved", false);
        }
    }

    fn shortcuts(&mut self, ui: &Ui) {
        if !matches!(self.sheet, Sheet::None) {
            return;
        }
        let free = ui.ctx().memory(|m| m.focused()).is_none() && !egui::Popup::is_any_open(ui.ctx());
        let key = |k| ui.input(|i| i.key_pressed(k) && !i.modifiers.any());
        let ctrl = |k| ui.input(|i| i.key_pressed(k) && i.modifiers.command_only());
        let n = PAGES.len();
        if ctrl(Key::K) || ctrl(Key::F) {
            self.sheet = Sheet::Search(String::new(), 0);
        } else if ctrl(Key::S) {
            self.save_said();
        } else if key(Key::PageDown) {
            self.open((self.page + 1) % n, ui);
        } else if key(Key::PageUp) {
            self.open((self.page + n - 1) % n, ui);
        } else if key(Key::Enter) && free {
            self.play();
        }
    }
}

impl window::App for Launcher {
    fn dress(&mut self, ctx: &egui::Context) {
        fonts(ctx);
        style(ctx);
    }

    fn ui(&mut self, ui: &mut Ui) {
        self.listen(ui);
        self.shortcuts(ui);
        self.moved = ui.input(|i| i.smooth_scroll_delta().y != 0.0);
        let plain = |fill| egui::Frame::new().fill(fill);
        Panel::left("side").exact_size(212.0).resizable(false).show_separator_line(false).frame(plain(SIDE)).show(ui, |ui| self.sidebar(ui));
        Panel::bottom("foot").exact_size(74.0).resizable(false).show_separator_line(false).frame(plain(BG)).show(ui, |ui| self.footer(ui));
        CentralPanel::default().frame(plain(BG)).show(ui, |ui| self.page(ui));
        self.sheets(ui);
    }

    fn shown(&mut self, since: f32, work: f32) {
        if let Some((_, log)) = &mut self.frames {
            log.push_str(&format!("{since:.3} {work:.3} {}\n", self.moved as u8));
        }
    }

    fn done(&self) -> bool {
        self.done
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
    let mut program = std::env::current_exe()?.parent().map(PathBuf::from).unwrap_or_default();
    let mut given = None;
    while let Some(a) = args.next() {
        match a.to_str() {
            Some("--settings") => given = args.next().map(PathBuf::from),
            // Ascension-R.exe's folder, where it is not this one.
            Some("--program") => program = args.next().map(PathBuf::from).unwrap_or(program),
            _ => {}
        }
    }
    let mut launcher = Launcher::new(program, given)?;
    if launcher.given.is_none() && place::portable_asks(&launcher.program) {
        launcher.start(true);
        if launcher.done {
            return Ok(());
        }
    }
    let window = egui::ViewportBuilder::default().with_title("Ascension-R").with_inner_size([1120.0, 720.0]).with_resizable(false);
    window::run(window, launcher)
}
