//! The render question's remaining options (wave 3, W11), from the Qt export dialog
//! (`ExportProjectDialog.cpp`): the channels (stereo, or surround: one WAV channel per speaker of a
//! surround master, `render.render`'s `channels`), the song without its extra bar ("Export as loop
//! (remove extra bar)": the span from the start to the last clip's end, rendered exactly) and an
//! exact span (Range > Render Range: the range's own ticks, `start_ticks`/`end_ticks`, no rounding
//! to bars). What the engine does not offer is not faked: `render.render` takes no sample rate, bit
//! depth, stereo mode, compression level, bit rate or loop-repeat count (the first three come from a
//! render preset, the question's preset row; the others have no argument anywhere), and the
//! question says so.

use crate::export::{ExportCmd, ExportDialog, RangeChoice, engine_ticks};
use crate::model::*;
use crate::state::App;

/// What the render question cannot ask, because the engine's `render.render` has no argument for it.
pub const NOT_OFFERED: &str = "Sample rate, bit depth and stereo mode come from the render preset; the engine's render takes no compression level, bit rate or loop-repeat count (no argument carries them)";

/// The exact span of a Span or SongExact range, in engine ticks.
pub fn exact(d: &ExportDialog, p: &Project) -> Result<Option<(i64, i64)>, String> {
    match d.range {
        RangeChoice::Span => match d.span {
            Some((a, b)) if b > a => Ok(Some((a, b))),
            _ => Err("No span to render (set a range, then Range > Render Range...)".into()),
        },
        _ => {
            let end = p.clips.iter().map(|c| engine_ticks(c.start + c.len)).max().unwrap_or(0);
            if end <= 0 { Err("The song is empty: nothing to render".into()) } else { Ok(Some((0, end))) }
        }
    }
}

impl App {
    pub fn run_export_more(&mut self, c: ExportCmd) {
        if let ExportCmd::Channels(ch) = &c {
            if ch != "stereo" && ch != "surround" {
                return self.status = format!("Channels: \"{ch}\" is not stereo or surround");
            }
        }
        let Some(d) = &mut self.export.dialog else { return };
        match c {
            ExportCmd::Channels(ch) => {
                d.channels = ch;
                d.problem = None;
            }
            ExportCmd::Span(a, b) => {
                d.range = RangeChoice::Span;
                d.span = Some((a, b));
                d.problem = None;
            }
            _ => {}
        }
    }
}
