//! The render question's channel choice (wave 3, W11; the rules are `export_more.rs`).

use rune::{El, row};

use crate::command::Command;
use crate::export::{ExportCmd, ExportDialog};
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
