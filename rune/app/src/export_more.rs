//! The render question's remaining options (wave 3, W11), from the Qt export dialog
//! (`ExportProjectDialog.cpp`): the channels (stereo, or surround: one WAV channel per speaker of a
//! surround master, `render.render`'s `channels`), the song without its extra bar ("Export as loop
//! (remove extra bar)": the span from the start to the last clip's end, rendered exactly) and an
//! exact span (Range > Render Range: the range's own ticks, `start_ticks`/`end_ticks`, no rounding
//! to bars). What the engine does not offer is not faked: `render.render` takes no sample rate, bit
//! depth or stereo mode (they come from a render preset, the question's preset row), and the question
//! says so.
//!
//! W19: the bit rate of an MP3 or Ogg, a FLAC's compression level (over the preset's, from what
//! `export.get_settings` publishes) and how many times the range plays (of a whole song: its loop
//! section). An engine that publishes no encoder settings has no such rows, and the question says so.

use crate::export::{ExportCmd, ExportDialog, RangeChoice, RenderInfo, engine_ticks};
use crate::model::*;
use crate::state::App;

/// What the render question cannot ask, because the engine's `render.render` has no argument for it.
pub fn not_offered(info: Option<&RenderInfo>) -> String {
    let mut s = "Sample rate, bit depth and stereo mode come from the render preset".to_string();
    if info.is_some_and(|i| i.settings.is_some() && i.encoders.is_none()) {
        s.push_str("; this engine's render takes no compression level or bit rate (it publishes none)");
    }
    s
}

/// The formats with a bit rate, as the engine has them.
pub fn has_bit_rate(format: &str) -> bool {
    matches!(format, "mp3" | "ogg")
}

/// ", 192 kbit/s, FLAC level 5" of what is set.
pub fn encoder_words(bit_rate: Option<i64>, level: Option<i64>) -> String {
    bit_rate.map_or(String::new(), |b| format!(", {b} kbit/s")) + &level.map_or(String::new(), |l| format!(", FLAC level {l}"))
}

/// A script's encoder setting: a number, or `-` for the settings' own.
pub fn setting(text: &str) -> Result<Option<i64>, String> {
    if text.is_empty() || text == "-" { Ok(None) } else { text.parse().map(Some).map_err(|_| format!("\"{text}\" is not a whole number")) }
}

/// The typed repeats.
pub fn repeats(d: &ExportDialog) -> Result<i64, String> {
    let text = d.repeats.text.trim();
    text.parse::<i64>().ok().filter(|n| *n >= 1).ok_or_else(|| format!("Repeats: \"{text}\" is not a whole number of 1 or more"))
}

/// The length to expect with the range (of a whole song: its loop section) played `n` times; unknown for a song whose loop section is.
pub fn repeated(d: &ExportDialog, p: &Project, n: i64, once: Option<(f64, String)>) -> Option<(f64, String)> {
    let (secs, how) = once?;
    if n <= 1 {
        return Some((secs, how));
    }
    if d.range != RangeChoice::Song {
        return Some((secs * n as f64, format!("{n} times {how}")));
    }
    let l = p.loop_region.filter(|l| l.end > l.start)?;
    let more = engine_ticks(l.end - l.start) as f64 * 60.0 / f64::from(p.tempo) / 48.0 * (n - 1) as f64;
    Some((secs + more, format!("{how}, its loop section {n} times")))
}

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
            ExportCmd::BitRate(b) => d.bit_rate = b,
            ExportCmd::Compression(l) => d.compression = l,
            ExportCmd::Repeats(n) => {
                d.repeats = rune::TextEdit::new(n);
                d.problem = None;
            }
            _ => {}
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn an_encoder_setting_goes_with_its_format_only_and_repeats_lengthen_the_file() {
        let mut d = ExportDialog::new("mp3", None, "Song");
        (d.bit_rate, d.compression, d.repeats) = (Some(320), Some(8), rune::TextEdit::new("3"));
        d.range = RangeChoice::Bars;
        let p = crate::demo::project();
        let args = |d: &ExportDialog| crate::export::request(d, &p).unwrap().args();
        let a = args(&d);
        assert_eq!((&a["bit_rate"], &a["loop_repeats"]), (&320.into(), &3.into()));
        assert!(a.get("compression_level").is_none());
        let long = crate::export::request(&d, &p).unwrap().expected.unwrap().0;
        d.repeats = rune::TextEdit::new("1");
        let once = crate::export::request(&d, &p).unwrap().expected.unwrap().0;
        assert!((long - 3.0 * once).abs() < 1e-9 && once > 0.0);
        d.set_format("flac");
        let a = args(&d);
        assert!(a["compression_level"] == 8 && a.get("bit_rate").is_none() && a.get("loop_repeats").is_none());
        d.set_format("wav");
        assert!(args(&d).get("compression_level").is_none());
        d.repeats = rune::TextEdit::new("none");
        assert!(crate::export::request(&d, &p).unwrap_err().contains("whole number"));
        assert_eq!((setting("-"), setting("192")), (Ok(None), Ok(Some(192))));
        assert!(setting("loud").is_err());
    }
}
