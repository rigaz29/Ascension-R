//! What the pages are made of: buttons, switches, choices side by side.

use crate::theme::*;
use egui::{self, Align2, Color32, CursorIcon, FontId, Id, Pos2, Rect, Response, Sense, Stroke, Ui, Vec2, WidgetInfo, Role, pos2, vec2};
use launcher_core::i18n::Texts;
use launcher_core::options::Opt;
use launcher_core::ready::Level;

fn hand(r: Response) -> Response {
    r.on_hover_cursor(CursorIcon::PointingHand)
}

/// Something to click, with its name for a screen reader, and an edge while the keyboard is on it.
fn click(ui: &mut Ui, rect: Rect, id: Id, kind: Role, name: &str, chosen: Option<bool>) -> Response {
    let r = hand(ui.interact(rect, id, Sense::click()));
    r.widget_info(|| match chosen {
        Some(on) => WidgetInfo::selected(kind, true, on, name),
        None => WidgetInfo::labeled(kind, true, name),
    });
    if r.has_focus() {
        ui.painter().rect_stroke(rect.expand(2.0), 9, Stroke::new(1.5, GOLD), egui::StrokeKind::Outside);
    }
    r
}

/// Whether the mouse is on it, eased.
fn lit(ui: &Ui, r: &Response) -> f32 {
    ui.ctx().animate_bool_with_time(r.id.with("lit"), r.hovered(), QUICK)
}

pub fn text_width(ui: &Ui, s: &str, font: FontId) -> f32 {
    ui.painter().layout_no_wrap(s.into(), font, TEXT).size().x
}

/// A line of text cut to its room, whole under the mouse.
pub fn cut_text(ui: &mut Ui, rect: Rect, s: &str, font: FontId, color: Color32) {
    let mut job = egui::text::LayoutJob::single_section(s.into(), egui::TextFormat::simple(font, color));
    job.wrap = egui::text::TextWrapping::truncate_at_width(rect.width());
    let g = ui.painter().layout_job(job);
    let cut = g.elided;
    let y = rect.center().y - g.size().y / 2.0;
    ui.painter().galley(pos2(rect.left(), y), g, color);
    if cut {
        ui.interact(rect, Id::unique(("cut", rect.min.x as i32, rect.min.y as i32)), Sense::hover()).on_hover_text(s);
    }
}

fn face(ui: &mut Ui, rect: Rect, id: Id, text: &str, gold: bool, size: f32) -> Response {
    let r = click(ui, rect, id, Role::Button, text, None);
    let h = lit(ui, &r);
    let (face, ink) = if gold { (mix(GOLD, GOLD_HI, h), INK) } else { (mix(CONTROL, CONTROL_HI, h), TEXT) };
    let rect = if r.is_pointer_button_down_on() { rect.shrink(1.0) } else { rect };
    ui.painter().rect_filled(rect, 7, face);
    ui.painter().text(rect.center(), Align2::CENTER_CENTER, text, bold(size), ink);
    r
}

pub fn button(ui: &mut Ui, rect: Rect, id: Id, text: &str, gold: bool) -> Response {
    face(ui, rect, id, text, gold, if gold { 18.0 } else { 15.0 })
}
pub fn small_button(ui: &mut Ui, rect: Rect, id: Id, text: &str) -> Response {
    face(ui, rect, id, text, false, 14.0)
}

pub const SWITCH: Vec2 = vec2(46.0, 26.0);

pub fn switch(ui: &mut Ui, at: Pos2, id: Id, on: bool, name: &str) -> bool {
    let rect = Rect::from_min_size(at, SWITCH);
    let r = click(ui, rect, id, Role::CheckBox, name, Some(on));
    let (t, h) = (ui.ctx().animate_bool_with_time(id, on, QUICK), lit(ui, &r));
    let p = ui.painter();
    p.rect_filled(rect, 13, mix(mix(CONTROL, CONTROL_HI, h), GOLD, t));
    let x = egui::lerp(rect.left() + 13.0..=rect.right() - 13.0, t);
    p.circle_filled(pos2(x, rect.center().y), 8.0 + h, mix(MUTED, INK, t));
    r.clicked()
}

const CHOICE_H: f32 = 34.0;
pub const LIST_W: f32 = 300.0;

/// How wide `plates` is for these names: every one as wide as the widest.
fn plates_width(ui: &Ui, names: &[&str]) -> f32 {
    let widest = names.iter().map(|n| text_width(ui, n, bold(14.5))).fold(0.0, f32::max);
    (widest + 26.0).max(56.0) * names.len() as f32 + 6.0
}

/// Side by side, the chosen one under a gold plate that slides. Which was clicked.
pub fn plates(ui: &mut Ui, track: Rect, id: Id, names: &[&str], chosen: Option<usize>) -> Option<usize> {
    ui.painter().rect_filled(track, 8, CONTROL);
    let w = (track.width() - 6.0) / names.len() as f32;
    let cell = |x: f32| Rect::from_min_size(track.min + vec2(3.0 + x * w, 3.0), vec2(w, track.height() - 6.0));
    let at = chosen.map(|c| ui.ctx().animate_value_with_time(id.with("plate"), c as f32, QUICK));
    if let Some(x) = at {
        ui.painter().rect_filled(cell(x), 6, GOLD);
    }
    let mut clicked = None;
    for (i, n) in names.iter().enumerate() {
        let r = click(ui, cell(i as f32), id.with(i), Role::RadioButton, n, Some(chosen == Some(i)));
        let under = at.map_or(0.0, |x| (1.0 - (x - i as f32).abs()).max(0.0));
        let color = mix(mix(MUTED, TEXT, lit(ui, &r)), INK, under);
        ui.painter().text(cell(i as f32).center(), Align2::CENTER_CENTER, n, bold(14.5), color);
        if r.clicked() {
            clicked = Some(i);
        }
    }
    clicked
}

/// How wide a choice's control is, in this much room: side by side where its names are short, else a list.
pub fn choice_width(ui: &Ui, room: f32, o: &Opt, t: &Texts) -> f32 {
    let short: Option<Vec<&str>> = o.short.as_ref().map(|s| s.iter().map(|n| t.t(n)).collect());
    short.map(|s| plates_width(ui, &s)).filter(|w| *w <= room).unwrap_or(LIST_W.min(room))
}

/// A setting with values to pick from, its right side at `right`.
pub fn choice(ui: &mut Ui, right: f32, middle: f32, room: f32, id: Id, o: &mut Opt, t: &Texts) {
    let width = choice_width(ui, room, o, t);
    let rect = Rect::from_min_size(pos2(right - width, middle - CHOICE_H / 2.0), vec2(width, CHOICE_H));
    let short: Option<Vec<&str>> = o.short.as_ref().map(|s| s.iter().map(|n| t.t(n)).collect());
    let picked = match short {
        Some(names) if plates_width(ui, &names) <= room => plates(ui, rect, id, &names, o.index()),
        _ => {
            let names: Vec<&str> = o.names.iter().map(|n| t.t(n)).collect();
            list(ui, rect, id, &names, t.t(o.name()), o.index())
        }
    };
    if let Some(i) = picked {
        o.cur = o.values[i].clone();
    }
}

/// A box with a value in it, to click.
pub fn field(ui: &mut Ui, rect: Rect, id: Id, text: &str, color: Color32, on: bool) -> Response {
    let r = click(ui, rect, id, Role::Button, text, None);
    ui.painter().rect_filled(rect, 7, mix(CONTROL, CONTROL_HI, lit(ui, &r)));
    if on {
        ui.painter().rect_stroke(rect, 7, Stroke::new(1.5, GOLD), egui::StrokeKind::Inside);
    }
    cut_text(ui, rect.shrink2(vec2(12.0, 0.0)), text, regular(15.0), color);
    r
}

/// A list that opens. Which was picked.
fn list(ui: &mut Ui, rect: Rect, id: Id, names: &[&str], shown: &str, chosen: Option<usize>) -> Option<usize> {
    let r = click(ui, rect, id, Role::ComboBox, shown, None);
    ui.painter().rect_filled(rect, 8, mix(CONTROL, CONTROL_HI, lit(ui, &r)));
    cut_text(ui, Rect::from_min_max(rect.min + vec2(12.0, 0.0), rect.max - vec2(34.0, 0.0)), shown, regular(15.0), TEXT);
    let c = rect.right_center() - vec2(18.0, 0.0);
    ui.painter().line(vec![c + vec2(-5.0, -2.5), c + vec2(0.0, 2.5), c + vec2(5.0, -2.5)], Stroke::new(1.6, GOLD));
    let mut picked = None;
    egui::Popup::menu(&r).width(rect.width()).show(|ui| {
        egui::ScrollArea::vertical().max_height(300.0).show(ui, |ui| {
            for (i, n) in names.iter().enumerate() {
                let wide = (text_width(ui, n, regular(15.0)) + 24.0).max(ui.available_width());
                let (row, _) = ui.allocate_exact_size(vec2(wide, 30.0), Sense::hover());
                let r = click(ui, row, id.with(("item", i)), Role::Button, n, Some(chosen == Some(i)));
                ui.painter().rect_filled(row, 5, CONTROL_HI.gamma_multiply(lit(ui, &r)));
                let color = if chosen == Some(i) { GOLD } else { TEXT };
                ui.painter().text(row.left_center() + vec2(10.0, 0.0), Align2::LEFT_CENTER, n, regular(15.0), color);
                if r.clicked() {
                    picked = Some(i);
                    egui::Popup::close_all(ui.ctx());
                }
            }
        });
    });
    picked
}

/// One of the sidebar's names.
pub fn nav(ui: &mut Ui, rect: Rect, id: Id, text: &str, on: bool) -> bool {
    let r = click(ui, rect, id, Role::Button, text, Some(on));
    let h = lit(ui, &r);
    let t = ui.ctx().animate_bool_with_time(id, on, SLIDE);
    if h > 0.0 && !on {
        ui.painter().rect_filled(rect, 8, CARD.gamma_multiply(h));
    }
    ui.painter().text(rect.left_center() + vec2(18.0, 0.0), Align2::LEFT_CENTER, text, if on { bold(15.5) } else { regular(15.5) }, mix(mix(MUTED, TEXT2, h), Color32::WHITE, t));
    r.clicked()
}

/// A row of the search's results.
pub fn result(ui: &mut Ui, rect: Rect, id: Id, name: &str, page: &str, on: bool) -> bool {
    let r = click(ui, rect, id, Role::Button, name, Some(on));
    let h = lit(ui, &r).max(if on { 1.0 } else { 0.0 });
    ui.painter().rect_filled(rect, 6, CONTROL_HI.gamma_multiply(h));
    let w = text_width(ui, page, regular(13.5));
    ui.painter().text(rect.right_center() - vec2(14.0, 0.0), Align2::RIGHT_CENTER, page, regular(13.5), MUTED);
    cut_text(ui, Rect::from_min_max(rect.min + vec2(14.0, 0.0), rect.max - vec2(w + 30.0, 0.0)), name, regular(15.5), TEXT);
    r.clicked()
}

pub fn level_color(l: Level) -> Color32 {
    match l {
        Level::Ok => GOOD,
        Level::Info => MUTED,
        Level::Warn => WARN,
        Level::Bad => BAD,
    }
}

/// A sign for how something is, 16 across.
pub fn sign(ui: &Ui, c: Pos2, l: Level) {
    let (p, s) = (ui.painter(), Stroke::new(1.8, level_color(l)));
    let at = |x: f32, y: f32| c + vec2(x, y);
    match l {
        Level::Ok => _ = p.line(vec![at(-5.5, 0.5), at(-1.5, 4.5), at(6.0, -4.0)], s),
        Level::Bad => {
            p.line_segment([at(-4.5, -4.5), at(4.5, 4.5)], s);
            p.line_segment([at(-4.5, 4.5), at(4.5, -4.5)], s);
        }
        Level::Info => {
            p.circle_stroke(c, 7.0, Stroke::new(1.4, s.color));
            p.line_segment([at(0.0, -0.5), at(0.0, 3.5)], s);
            p.circle_filled(at(0.0, -3.2), 1.1, s.color);
        }
        Level::Warn => {
            p.add(egui::Shape::closed_line(vec![at(0.0, -6.5), at(7.5, 6.0), at(-7.5, 6.0)], Stroke::new(1.4, s.color)));
            p.line_segment([at(0.0, -2.0), at(0.0, 2.0)], s);
            p.circle_filled(at(0.0, 4.2), 1.0, s.color);
        }
    }
}

pub fn check_line(ui: &mut Ui, rect: Rect, l: Level, text: &str) {
    sign(ui, rect.left_center() + vec2(8.0, 0.0), l);
    let color = if matches!(l, Level::Ok | Level::Info) { TEXT } else { level_color(l) };
    cut_text(ui, Rect::from_min_max(rect.min + vec2(26.0, 0.0), rect.max), text, regular(15.0), color);
}
