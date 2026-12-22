//! The render question's channel choice (wave 3, W11; the rules are `export_more.rs`) and its
//! encoder settings (W19).

use rune::{El, row};

use crate::command::Command;
use crate::export::{Encoders, ExportCmd, ExportDialog};
use crate::theme::*;
use crate::ui::{button, label, on_cmd};

pub const CHANNEL_WORDS: &str = "Surround writes one WAV channel per speaker of a surround master (5.1, 7.1, quad or LCR); on a stereo master the engine refuses it and says why. Stereo folds a surround master with the ITU-R BS.775 downmix.";

/// Stereo or Surround, as two exclusive choices.
pub fn channels(t: &Theme, d: &ExportDialog) -> El {
    let mut r = row().gap(6.0).role("radiogroup").label("Channels");
    for (v, name) in [("stereo", "Stereo"), ("surround", "Surround (WAV)")] {
        let on = d.channels == v;
        let b = button(t).key(format!("render-channels-{v}")).h(26.0).px(10.0).label(name.to_string()).checked(on);
        let b = if on { b.fill(t.accent).child(label(name, T_LABEL, t.on_accent)) } else { b.border(1.0, t.line).child(label(name, T_LABEL, t.text)) };
        r = r.child(on_cmd(b, Command::Export(ExportCmd::Channels(v.into()))));
    }
    r
}

/// The encoder setting of a format that has one: as the settings have it, or this file's own.
pub fn encoder(t: &Theme, d: &ExportDialog, e: Option<&Encoders>) -> Option<El> {
    let e = e?;
    let (name, unit, key, own, set, all): (_, _, _, _, _, Vec<i64>) = match d.format.as_str() {
        "flac" => ("Compression level (0 fastest, higher smaller)", "", "render-level", d.compression, e.level, (0..=e.level_max).collect()),
        f if crate::export_more::has_bit_rate(f) => ("Bit rate in kbit/s", " kbit/s", "render-bit-rate", d.bit_rate, e.bit_rate, e.bit_rates.clone()),
        _ => return None,
    };
    let cmd = |v: Option<i64>| Command::Export(if d.format == "flac" { ExportCmd::Compression(v) } else { ExportCmd::BitRate(v) });
    let mut r = row().gap(4.0).flex_wrap().role("radiogroup").label(name);
    let mut choice = |key: String, words: String, what: String, on: bool, v: Option<i64>| {
        let b = button(t).key(key).h(26.0).px(8.0).label(what).checked(on);
        let b = if on { b.fill(t.accent).child(label(words, T_LABEL, t.on_accent)) } else { b.border(1.0, t.line).child(label(words, T_LABEL, t.text)) };
        r = std::mem::replace(&mut r, row()).child(on_cmd(b, cmd(v)));
    };
    choice(format!("{key}-set"), format!("As set ({set}{unit})"), format!("{name}: as the preset or the engine sets it, {set}"), own.is_none(), None);
    for v in all {
        choice(format!("{key}-{v}"), v.to_string(), format!("{name}: {v}"), own == Some(v), Some(v));
    }
    Some(r)
}
