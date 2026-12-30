//! Colours, fonts and egui's own widgets in them.

use egui::{self, Color32, FontData, FontDefinitions, FontFamily, FontId, Stroke, epaint::text::VariationCoords};
use std::sync::Arc;

pub const BG: Color32 = Color32::from_rgb(0x12, 0x0A, 0x1C);
pub const SIDE: Color32 = Color32::from_rgb(0x17, 0x0D, 0x24);
pub const CARD: Color32 = Color32::from_rgb(0x1C, 0x10, 0x29);
pub const CARD_HI: Color32 = Color32::from_rgb(0x27, 0x18, 0x39);
pub const CONTROL: Color32 = Color32::from_rgb(0x2B, 0x1B, 0x3F);
pub const CONTROL_HI: Color32 = Color32::from_rgb(0x38, 0x24, 0x52);
pub const LINE: Color32 = Color32::from_rgb(0x2C, 0x1A, 0x40);
pub const TEXT: Color32 = Color32::from_rgb(0xF8, 0xE6, 0xBC);
pub const TEXT2: Color32 = Color32::from_rgb(0xE8, 0xD2, 0xA8);
pub const MUTED: Color32 = Color32::from_rgb(0xBF, 0xAA, 0xCC);
pub const GOLD: Color32 = Color32::from_rgb(0xFF, 0xCC, 0x6A);
pub const GOLD_HI: Color32 = Color32::from_rgb(0xFF, 0xDC, 0x96);
pub const GOOD: Color32 = Color32::from_rgb(0x7D, 0xF0, 0xA0);
pub const WARN: Color32 = Color32::from_rgb(0xFF, 0xB2, 0x7A);
pub const BAD: Color32 = Color32::from_rgb(0xFF, 0x6B, 0x7A);
pub const INK: Color32 = Color32::from_rgb(0x1A, 0x0F, 0x28);

/// How long what moves takes, in seconds.
pub const QUICK: f32 = 0.12;
pub const SLIDE: f32 = 0.18;

pub fn regular(size: f32) -> FontId {
    FontId::new(size, FontFamily::Proportional)
}
pub fn bold(size: f32) -> FontId {
    FontId::new(size, FontFamily::Name("bold".into()))
}

/// Between two colours.
pub fn mix(a: Color32, b: Color32, t: f32) -> Color32 {
    a.lerp_to_gamma(b, t)
}

/// Windows' Bahnschrift, as the launcher in C++ has it; Segoe UI where it is missing. The letters neither has come from
/// Windows' other fonts, read when one is needed (egui's system_fonts).
pub fn fonts(ctx: &egui::Context) {
    let mut f = FontDefinitions::empty();
    let dir = std::env::var_os("WINDIR").map(std::path::PathBuf::from).unwrap_or("C:\\Windows".into()).join("Fonts");
    let found = [("bahnschrift.ttf", "bahnschrift.ttf"), ("segoeui.ttf", "seguisb.ttf"), ("arial.ttf", "arialbd.ttf")]
        .iter()
        .find_map(|(r, b)| Some((std::fs::read(dir.join(r)).ok()?, std::fs::read(dir.join(b)).ok()?)));
    let Some((regular, bold)) = found else {
        ctx.set_fonts(FontDefinitions::default());
        return;
    };
    // Both sit a little high in their lines, which shows in a button.
    let mut light = FontData::from_owned(regular);
    light.tweak.y_offset_factor = 0.09;
    let mut heavy = FontData::from_owned(bold);
    heavy.tweak.y_offset_factor = 0.09;
    heavy.tweak.coords = VariationCoords::new([("wght", 600.0)]);
    f.font_data.insert("regular".into(), Arc::new(light));
    f.font_data.insert("bold".into(), Arc::new(heavy));
    f.families.insert(FontFamily::Proportional, vec!["regular".into()]);
    f.families.insert(FontFamily::Monospace, vec!["regular".into()]);
    f.families.insert(FontFamily::Name("bold".into()), vec!["bold".into()]);
    ctx.set_fonts(f);
}

pub fn style(ctx: &egui::Context) {
    ctx.set_theme(egui::Theme::Dark);
    ctx.all_styles_mut(|s| {
        let v = &mut s.visuals;
        v.panel_fill = BG;
        v.window_fill = CARD_HI;
        v.window_stroke = Stroke::new(1.0, CONTROL_HI);
        v.override_text_color = Some(TEXT);
        v.selection.bg_fill = GOLD.gamma_multiply(0.35);
        v.extreme_bg_color = BG;
        s.animation_time = QUICK;
        s.interaction.selectable_labels = false;
        s.spacing.scroll.bar_width = 8.0;
        for t in s.text_styles.values_mut() {
            *t = regular(15.0);
        }
    });
}
