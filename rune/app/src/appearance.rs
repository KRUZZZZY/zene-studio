//! The high-contrast theme (wave 2, W6; Q050-516 left it open): a third token table beside
//! `theme::DARK` and `theme::LIGHT`, chosen in Preferences > Appearance. Pure black and white with
//! a yellow accent and strong hairlines; every text and control pair is at least WCAG AAA 7:1
//! (tested below and in `prefs_tests.rs`).

use std::sync::LazyLock;

use rune::Color;

use crate::theme::{Theme, rgb};

pub static HIGH_CONTRAST: LazyLock<Theme> = LazyLock::new(|| Theme {
    dark: true,
    bg: rgb(0x000000),
    panel: rgb(0x000000),
    bar: rgb(0x0a0a0a),
    control: rgb(0x1a1a1a),
    control_hover: rgb(0x333333),
    line: rgb(0xffffff),
    grid_bar: rgb(0xb0b0b0),
    grid_beat: rgb(0x5a5a5a),
    text: rgb(0xffffff),
    text_dim: rgb(0xf0f0f0),
    text_faint: rgb(0xe0e0e0),
    accent: rgb(0xffe100),
    on_accent: rgb(0x000000),
    select: rgb(0x00ffff),
    mute: rgb(0x7fd4ff),
    solo: rgb(0xffe100),
    meter: rgb(0x5cff5c),
    meter_hot: rgb(0xff6a6a),
    scrim: Color { r: 0.0, g: 0.0, b: 0.0, a: 0.7 },
    tracks: [rgb(0xff7a6a), rgb(0xffc04a), rgb(0x9adf6a), rgb(0x4ae0d6), rgb(0x8fb0ff), rgb(0xd6a0ff), rgb(0xff8fbf), rgb(0xe0a878)],
});

#[cfg(test)]
mod tests {
    use super::*;
    use crate::theme::contrast;

    #[test]
    fn high_contrast_text_and_controls_reach_seven_to_one() {
        let t = *HIGH_CONTRAST;
        for (name, fg, bg) in [("text", t.text, t.bg), ("dim text", t.text_dim, t.panel), ("faint text", t.text_faint, t.bar), ("text on controls", t.text, t.control), ("text on hover", t.text, t.control_hover), ("accent", t.accent, t.bg), ("on accent", t.on_accent, t.accent)] {
            let c = contrast(fg, bg);
            assert!(c >= 7.0, "{name}: {c:.2}:1");
        }
        for (i, c) in t.tracks.iter().enumerate() {
            assert!(contrast(*c, t.bg) >= 4.5, "track colour {i}");
        }
        assert!(contrast(t.line, t.bg) >= 3.0 && contrast(t.select, t.bg) >= 3.0, "hairlines and the selection outline are non-text contrast");
    }
}
