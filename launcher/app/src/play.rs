//! The Play page: whether the game is ready, the presets and the settings changed most.

use crate::theme::*;
use crate::{Launcher, widgets};
use egui::{self, Align2, Color32, Id, Rect, Stroke, Ui, epaint::Mesh, pos2, vec2};
use launcher_core::ready::Level;

/// A sunset behind the title: a sky, a sun and two ridges.
fn scene(ui: &Ui, r: Rect) {
    let p = ui.painter().with_clip_rect(r);
    let c = Color32::from_rgb;
    let sky = [(0.0, c(0x1B, 0x0E, 0x2E)), (0.45, c(0x4A, 0x1D, 0x55)), (0.8, c(0xB4, 0x4A, 0x5C)), (1.0, c(0xF2, 0x94, 0x50))];
    let mut m = Mesh::default();
    for (i, (at, color)) in sky.into_iter().enumerate() {
        let y = r.top() + r.height() * at;
        m.colored_vertex(pos2(r.left(), y), color);
        m.colored_vertex(pos2(r.right(), y), color);
        if i > 0 {
            let k = i as u32 * 2;
            m.add_triangle(k - 2, k - 1, k);
            m.add_triangle(k - 1, k, k + 1);
        }
    }
    p.add(m);
    let sun = pos2(r.left() + r.width() * 0.76, r.bottom() - 52.0);
    for i in 0..5 {
        p.circle_filled(sun, 34.0 + 13.0 * i as f32, GOLD.gamma_multiply(if i == 0 { 0.95 } else { 0.07 }));
    }
    // Each point: how far along, and how high over the foot.
    let far = [(0.0, 34.0), (0.1, 52.0), (0.2, 38.0), (0.34, 74.0), (0.45, 44.0), (0.58, 60.0), (0.7, 34.0), (0.84, 66.0), (0.93, 40.0), (1.0, 58.0)];
    let near = [(0.0, 26.0), (0.14, 14.0), (0.3, 30.0), (0.48, 12.0), (0.62, 24.0), (0.8, 10.0), (0.92, 28.0), (1.0, 20.0)];
    for (line, color) in [(&far[..], c(0x3A, 0x17, 0x44)), (&near[..], BG)] {
        let mut m = Mesh::default();
        for (i, (x, h)) in line.iter().enumerate() {
            let x = r.left() + r.width() * x;
            m.colored_vertex(pos2(x, r.bottom() - h), color);
            m.colored_vertex(pos2(x, r.bottom()), color);
            if i > 0 {
                let k = i as u32 * 2;
                m.add_triangle(k - 2, k - 1, k);
                m.add_triangle(k - 1, k, k + 1);
            }
        }
        p.add(m);
    }
}

impl Launcher {
    pub fn play_page(&mut self, ui: &mut Ui) {
        let area = ui.max_rect();
        let hero = Rect::from_min_size(area.min, vec2(area.width(), 176.0));
        scene(ui, hero);
        let p = ui.painter();
        p.text(hero.min + vec2(28.0, 34.0), Align2::LEFT_TOP, "ASCENSION-R", bold(40.0), GOLD);
        p.text(hero.min + vec2(29.0, 84.0), Align2::LEFT_TOP, self.texts.t("PS3 code recompiled to x86-64, drawn with Direct3D 12."), regular(15.0), TEXT);
        if let Some(g) = self.ready.as_ref().map(|r| &r.game).filter(|g| !g.title_id.is_empty()) {
            p.text(hero.min + vec2(29.0, 110.0), Align2::LEFT_TOP, format!("{}  \u{b7}  {}", g.title_id, g.version()), bold(14.5), TEXT2);
        }
        let wide = (area.width() - 56.0 - 16.0) / 2.0;
        let card = |x: f32| Rect::from_min_max(pos2(x, hero.bottom() + 16.0), pos2(x + wide, area.bottom() - 16.0));
        self.ready_card(ui, card(area.left() + 28.0));
        self.setup_card(ui, card(area.left() + 44.0 + wide));
    }

    fn card(&self, ui: &Ui, r: Rect, title: &str) {
        ui.painter().rect(r, 10, CARD, Stroke::new(1.0, LINE), egui::StrokeKind::Inside);
        ui.painter().text(r.min + vec2(18.0, 15.0), Align2::LEFT_TOP, self.texts.t(title), bold(14.0), GOLD);
    }

    fn ready_card(&mut self, ui: &mut Ui, r: Rect) {
        self.card(ui, r, "READY CHECK");
        let mut y = r.top() + 46.0;
        let mut act = false;
        let Some(ready) = &self.ready else {
            let row = Rect::from_min_size(pos2(r.left() + 18.0, y), vec2(r.width() - 36.0, 26.0));
            widgets::check_line(ui, row, Level::Info, self.texts.t("Looking for the game\u{2026}"));
            return;
        };
        for (i, l) in ready.lines(&self.options, &self.machine, &self.texts).iter().enumerate() {
            let mut row = Rect::from_min_size(pos2(r.left() + 18.0, y), vec2(r.width() - 36.0, 26.0));
            if let Some(name) = l.act {
                let name = self.texts.t(name);
                let w = widgets::text_width(ui, name, bold(14.0)) + 28.0;
                let b = Rect::from_min_max(pos2(row.right() - w, y - 1.0), pos2(row.right(), y + 27.0));
                act |= widgets::small_button(ui, b, Id::unique(("ready", i)), name).clicked();
                row.max.x = b.left() - 10.0;
            }
            widgets::check_line(ui, row, l.level, &l.text);
            y += 32.0;
        }
        let paths = [("GAME FOLDER", ready.folder(&self.texts)), ("SETTINGS FILE", self.settings.path().display().to_string())];
        let mut y = r.bottom() - 90.0;
        ui.painter().hline(r.left() + 18.0..=r.right() - 18.0, y - 8.0, Stroke::new(1.0, LINE));
        for (name, path) in paths {
            ui.painter().text(pos2(r.left() + 18.0, y), Align2::LEFT_TOP, self.texts.t(name), bold(11.5), MUTED);
            let row = Rect::from_min_size(pos2(r.left() + 18.0, y + 15.0), vec2(r.width() - 36.0, 18.0));
            widgets::cut_text(ui, row, &path, regular(13.0), TEXT2);
            y += 41.0;
        }
        if act {
            self.open_full();
        }
    }

    fn setup_card(&mut self, ui: &mut Ui, r: Rect) {
        self.card(ui, r, "YOUR SETUP");
        let (left, right) = (r.left() + 18.0, r.right() - 18.0);
        let now = self.options.preset();
        let names: Vec<&str> = self.options.presets.iter().map(|p| self.texts.t(&p.name)).collect();
        let track = Rect::from_min_size(pos2(left, r.top() + 44.0), vec2(right - left, 40.0));
        let picked = widgets::plates(ui, track, Id::unique("presets"), &names, now);
        let own = "Your own mix of game patches and graphics settings.";
        let desc = self.texts.t(now.map_or(own, |i| &self.options.presets[i].desc)).to_owned();
        let desc = ui.painter().layout(desc, regular(14.0), MUTED, right - left);
        ui.painter().galley(pos2(left, track.bottom() + 10.0), desc, MUTED);
        if let Some(i) = picked {
            self.options.apply(i);
        }
        let mut y = r.top() + 178.0;
        for (section, key, name) in [("display", "mode", ""), ("display", "frame_cap", ""), ("display", "vsync", "VSync"),
                                     ("display", "show_fps", "Frame rate on screen"), ("online", "mode", "Multiplayer")] {
            let Some(o) = self.options.find_mut(section, key) else { continue };
            let name = self.texts.t(if name.is_empty() { &o.label } else { name });
            let end = widgets::text_width(ui, name, regular(15.5)) + 16.0;
            ui.painter().text(pos2(left, y), Align2::LEFT_CENTER, name, regular(15.5), TEXT);
            let id = Id::unique(("quick", section, key));
            match key {
                "vsync" => {
                    let on = o.on();
                    if widgets::switch(ui, pos2(right - widgets::SWITCH.x, y - widgets::SWITCH.y / 2.0), id, on, name) {
                        o.switch(!on);
                    }
                }
                // The switch is for the display over the game; the title bar's is the other choice.
                "show_fps" => {
                    let on = o.cur.eq_ignore_ascii_case("overlay");
                    if widgets::switch(ui, pos2(right - widgets::SWITCH.x, y - widgets::SWITCH.y / 2.0), id, on, name) {
                        o.cur = if on { "title" } else { "overlay" }.into();
                    }
                }
                _ => widgets::choice(ui, right, y, right - left - end, id, o, &self.texts),
            }
            y += 46.0;
        }
    }
}
