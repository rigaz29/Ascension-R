//! The names [keyboard] has for the keys (ps3recomp's cellPad.c), by Windows' virtual-key codes.

const NAMES: [(&str, u8); 63] = [
    ("Up", 0x26), ("Down", 0x28), ("Left", 0x25), ("Right", 0x27), ("Enter", 0x0D), ("Tab", 0x09), ("Space", 0x20),
    ("Backspace", 0x08), ("Escape", 0x1B), ("Shift", 0x10), ("LShift", 0xA0), ("RShift", 0xA1), ("Ctrl", 0x11),
    ("LCtrl", 0xA2), ("RCtrl", 0xA3), ("Insert", 0x2D), ("Delete", 0x2E), ("Home", 0x24), ("End", 0x23), ("PageUp", 0x21),
    ("PageDown", 0x22), ("F1", 0x70), ("F2", 0x71), ("F3", 0x72), ("F4", 0x73), ("F5", 0x74), ("F6", 0x75), ("F7", 0x76),
    ("F8", 0x77), ("F9", 0x78), ("F10", 0x79), ("F12", 0x7B), ("Num0", 0x60), ("Num1", 0x61), ("Num2", 0x62),
    ("Num3", 0x63), ("Num4", 0x64), ("Num5", 0x65), ("Num6", 0x66), ("Num7", 0x67), ("Num8", 0x68), ("Num9", 0x69),
    ("NumPlus", 0x6B), ("NumMinus", 0x6D), ("NumMultiply", 0x6A), ("NumDivide", 0x6F), ("NumDot", 0x6E), ("Comma", 0xBC),
    ("Period", 0xBE), ("Minus", 0xBD), ("Equals", 0xBB), ("Semicolon", 0xBA), ("Slash", 0xBF), ("Grave", 0xC0),
    ("LBracket", 0xDB), ("Backslash", 0xDC), ("RBracket", 0xDD), ("Quote", 0xDE), ("MouseLeft", 0x01), ("MouseRight", 0x02),
    ("MouseMiddle", 0x04), ("Mouse4", 0x05), ("Mouse5", 0x06),
];

/// A key's name; None for one the game does not take (F11 and Alt among them).
pub fn name(vk: u8) -> Option<String> {
    if vk.is_ascii_uppercase() || vk.is_ascii_digit() {
        return Some((vk as char).into());
    }
    NAMES.iter().find(|n| n.1 == vk).map(|n| n.0.into())
}
