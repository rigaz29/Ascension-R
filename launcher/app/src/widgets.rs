//! What the pages are made of: buttons, switches, choices side by side.

use crate::theme::*;
use egui::{self, Align2, Color32, CursorIcon, Id, Pos2, Rect, Response, Sense, Stroke, Ui, Vec2, pos2, vec2};

fn hand(r: Response) -> Response {
    r.on_hover_cursor(CursorIcon::PointingHand)
}

/// Whether the mouse is on it, eased.
fn lit(ui: &Ui, r: &Response) -> f32 {
    ui.ctx().animate_bool_with_time(r.id.with("lit"), r.hovered(), QUICK)
}

pub fn button(ui: &mut Ui, rect: Rect, id: Id, text: &str, gold: bool) -> Response {
    let r = hand(ui.interact(rect, id, Sense::click()));
    let h = lit(ui, &r);
    let (face, ink) = if gold { (mix(GOLD, GOLD_HI, h), INK) } else { (mix(CONTROL, CONTROL_HI, h), TEXT) };
    let rect = if r.is_pointer_button_down_on() { rect.shrink(1.0) } else { rect };
    ui.painter().rect_filled(rect, 7, face);
    ui.painter().text(rect.center(), Align2::CENTER_CENTER, text, bold(if gold { 18.0 } else { 15.0 }), ink);
    r
}

pub const SWITCH: Vec2 = vec2(46.0, 26.0);

pub fn switch(ui: &mut Ui, at: Pos2, id: Id, on: bool) -> bool {
    let rect = Rect::from_min_size(at, SWITCH);
    let r = hand(ui.interact(rect.expand(4.0), id, Sense::click()));
    let (t, h) = (ui.ctx().animate_bool_with_time(id, on, QUICK), lit(ui, &r));
    let p = ui.painter();
    p.rect_filled(rect, 13, mix(mix(CONTROL, CONTROL_HI, h), GOLD, t));
    let x = egui::lerp(rect.left() + 13.0..=rect.right() - 13.0, t);
    p.circle_filled(pos2(x, rect.center().y), 8.0 + h, mix(MUTED, INK, t));
    r.clicked()
}

const CHOICE_H: f32 = 34.0;

/// How wide `choices` is for these names: every one as wide as the widest.
pub fn choices_width(ui: &Ui, names: &[&str]) -> f32 {
    let widest = names.iter().map(|n| ui.painter().layout_no_wrap((*n).into(), bold(14.5), TEXT).size().x).fold(0.0, f32::max);
    (widest + 26.0).max(56.0) * names.len() as f32 + 6.0
}

/// Side by side, the chosen one under a gold plate that slides. Which was clicked.
pub fn choices(ui: &mut Ui, right: f32, middle: f32, id: Id, names: &[&str], chosen: Option<usize>) -> Option<usize> {
    let width = choices_width(ui, names);
    let track = Rect::from_min_size(pos2(right - width, middle - CHOICE_H / 2.0), vec2(width, CHOICE_H));
    ui.painter().rect_filled(track, 8, CONTROL);
    let w = (width - 6.0) / names.len() as f32;
    let cell = |x: f32| Rect::from_min_size(track.min + vec2(3.0 + x * w, 3.0), vec2(w, CHOICE_H - 6.0));
    let at = chosen.map(|c| ui.ctx().animate_value_with_time(id.with("plate"), c as f32, QUICK));
    if let Some(x) = at {
        ui.painter().rect_filled(cell(x), 6, GOLD);
    }
    let mut clicked = None;
    for (i, n) in names.iter().enumerate() {
        let r = hand(ui.interact(cell(i as f32), id.with(i), Sense::click()));
        let under = at.map_or(0.0, |x| (1.0 - (x - i as f32).abs()).max(0.0));
        let color = mix(mix(MUTED, TEXT, lit(ui, &r)), INK, under);
        ui.painter().text(cell(i as f32).center(), Align2::CENTER_CENTER, n, bold(14.5), color);
        if r.clicked() {
            clicked = Some(i);
        }
    }
    clicked
}

/// A list that opens. Which was picked.
pub fn list(ui: &mut Ui, rect: Rect, id: Id, names: &[&str], shown: &str, chosen: Option<usize>) -> Option<usize> {
    let r = hand(ui.interact(rect, id, Sense::click()));
    let h = lit(ui, &r);
    let p = ui.painter();
    p.rect_filled(rect, 8, mix(CONTROL, CONTROL_HI, h));
    p.with_clip_rect(rect.shrink2(vec2(12.0, 0.0)).intersect(ui.clip_rect())).text(rect.left_center() + vec2(12.0, 0.0), Align2::LEFT_CENTER, shown, regular(15.0), TEXT);
    let c = rect.right_center() - vec2(18.0, 0.0);
    p.line(vec![c + vec2(-5.0, -2.5), c + vec2(0.0, 2.5), c + vec2(5.0, -2.5)], Stroke::new(1.6, GOLD));
    let mut picked = None;
    egui::Popup::menu(&r).width(rect.width()).show(|ui| {
        egui::ScrollArea::vertical().max_height(300.0).show(ui, |ui| {
            for (i, n) in names.iter().enumerate() {
                let (row, _) = ui.allocate_exact_size(vec2(ui.available_width(), 30.0), Sense::hover());
                let r = hand(ui.interact(row, id.with(("item", i)), Sense::click()));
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
    let r = hand(ui.interact(rect, id, Sense::click()));
    let h = lit(ui, &r);
    let t = ui.ctx().animate_bool_with_time(id, on, SLIDE);
    if h > 0.0 && !on {
        ui.painter().rect_filled(rect, 8, CARD.gamma_multiply(h));
    }
    ui.painter().text(rect.left_center() + vec2(18.0, 0.0), Align2::LEFT_CENTER, text, if on { bold(15.5) } else { regular(15.5) }, mix(mix(MUTED, TEXT2, h), Color32::WHITE, t));
    r.clicked()
}
