//! W13 (wave 4): the Arrangement panel's views beside the W2/W8 panel, in one place so the shared
//! files carry one line each. **Folder** (`arr13_folder.rs`: the Qt Folder menu, `TrackFolderMenu.cpp`,
//! and the folder row's summary clips), **Track** (`arr13_track.rs`: versions, the MIDI input
//! transform's fields, tracks on a new bus, take lanes and the group comp), **Pattern**
//! (`arr13_pattern.rs`: the Pattern Editor's own tracks), **Clip** (`arr13_clip.rs`: the drawn gain
//! envelope, pre-fades, snap point, link groups, loop source, controller lanes to and from
//! automation, beat mapping), **Video** (`arr13_video.rs`: the drawn video lane) and **View**
//! (`arr13_view.rs`: ruler lanes, navigator, modifier tools, the time range, the MIDI panic).
//!
//! Every value shown is the engine's own read through the desk link (`zene_desk`: read while the
//! view is shown, asked again after each edit and on the engine's events); every edit is one engine
//! command (`DeskCmd::Act`) and one engine undo step where the engine makes one; a refusal is said in
//! the engine's words. Nothing is kept here but what is being typed and a drag in progress.

use rune::{El, TextEdit, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::DeskCmd;
use crate::desk_ui::{column, note, views};
use crate::state::*;
use crate::theme::*;

/// The chooser's slot in the desk's choices and the views, in its order ("panel" is the W2/W8 panel).
pub const SLOT: &str = "arr-view";
pub const VIEWS: &[(&str, &str)] = &[("panel", "Panel"), ("folder", "Folder"), ("track", "Track"), ("pattern", "Pattern"), ("clip", "Clip"), ("video", "Video"), ("view", "View")];
/// Engine ticks a beat (the engine's 192 a 4/4 bar).
pub const BEAT: i64 = 48;

/// What the views keep: typing, and a drag while it is out.
#[derive(Default)]
pub struct Ui {
    pub bus_name: TextEdit,
    pub bus_count: TextEdit,
    pub track_name: TextEdit,
    pub version: TextEdit,
    pub pat_name: TextEdit,
    pub pat_instrument: TextEdit,
    pub lane: TextEdit,
    pub param: TextEdit,
    pub video_path: TextEdit,
    /// A summary clip being dragged: (its key, the pointer's travel in points).
    pub span_drag: Option<(String, f32)>,
    /// An envelope point being dragged: (index, tick, dB).
    pub env_drag: Option<(usize, i64, f64)>,
    /// The envelope point the keys move.
    pub env_sel: usize,
    /// A video clip being dragged: (its id, the pointer's travel in points).
    pub video_drag: Option<(String, f32)>,
}

#[derive(Clone, Debug, PartialEq)]
pub enum Cmd {
    /// Show the Arrangement panel on one of `VIEWS`.
    View(&'static str),
    /// The MIDI panic (`transport.panic`): every sounding note stops.
    Panic,
    /// Clear the time range: Rune's own and the engine's (`range.clear`).
    ClearRange,
    /// W18: take the engine's time range (`range.get`).
    TakeRange,
}

pub fn shown(s: &App) -> &'static str {
    let v = s.desk.choice(SLOT).unwrap_or("panel");
    VIEWS.iter().find(|x| x.0 == v).map_or("panel", |x| x.0)
}

/// Whether the video lane is on screen.
pub fn video_shows(s: &App) -> bool {
    s.show_dock && s.dock_tab == crate::state::DockTab::Arrange && shown(s) == "video"
}

/// The reads of the shown view (none on the W2/W8 panel).
pub fn wants(s: &App) -> Vec<(String, Value)> {
    match shown(s) {
        "folder" => crate::arr13_folder::wants(s),
        "track" => crate::arr13_track::wants(s),
        // W17: and the steps of the pattern shown on each of the editor's tracks.
        "pattern" => [vec![read("pattern.get_state", json!({}))], crate::pattern_devices::step_wants(s)].concat(),
        "clip" => crate::arr13_clip::wants(s),
        "video" => vec![read("video.get_state", json!({}))],
        "view" => crate::arr13_view::wants(),
        _ => Vec::new(),
    }
}

/// The chooser, first in the Arrangement panel's row.
pub fn chooser(s: &App, t: &Theme) -> El {
    views(t, SLOT, shown(s), VIEWS)
}

/// The shown W13 view (`None`: the W2/W8 panel).
pub fn view(s: &App, t: &Theme) -> Option<El> {
    let v = shown(s);
    if v == "panel" {
        return None;
    }
    // The columns keep their widths; a narrow window scrolls the row sideways (focus scrolls with it).
    let r0 = row().key(format!("a13-{v}")).grow(1.0).min_w(0.0).h_full().gap(1.0).scroll_x();
    let Some(d) = s.engine.desk() else {
        return Some(r0.child(column(t, "a13-none", "Arrangement", None).child(note(t, crate::desk::NO_DESK))));
    };
    Some(match v {
        "folder" => crate::arr13_folder::view(s, t, d, r0),
        "track" => crate::arr13_track::view(s, t, d, r0),
        "pattern" => crate::arr13_pattern::view(s, t, d, r0),
        "clip" => crate::arr13_clip::view(s, t, d, r0),
        "video" => crate::arr13_video::view(s, t, d, r0),
        _ => crate::arr13_view::view(s, t, d, r0),
    })
}

impl App {
    pub fn run_w13(&mut self, c: Cmd) {
        match c {
            // Shown, never toggled away (a view's menu item always shows it).
            Cmd::View(v) => {
                self.show_dock = true;
                self.dock_tab = DockTab::Arrange;
                self.desk.choose(SLOT, v);
            }
            Cmd::ClearRange => {
                self.arr.range = None;
                self.run(crate::desk_ui::act("range.clear", json!({}), "Clear Range"));
            }
            Cmd::TakeRange => self.take_engine_range(),
            Cmd::Panic => self.run(crate::desk_ui::act("transport.panic", json!({}), "MIDI Panic")),
        }
    }
}

pub fn read(cmd: &str, args: Value) -> (String, Value) {
    (cmd.to_string(), args)
}

/// The engine id of a UI track.
pub fn trk(id: crate::model::TrackId) -> String {
    format!("trk-{id}")
}

/// The selected clip's engine id and whether it is an audio clip.
pub fn sel_clip(s: &App) -> Option<(String, bool, i64)> {
    let c = s.sel.clips().first().and_then(|id| s.project.clip(*id))?;
    let audio = matches!(c.kind, crate::model::ClipKind::Audio { .. });
    Some((format!("clip-{}", c.id), audio, c.len / 10))
}

/// Engine ticks as beats, for reading: `96` is "2", `100` is "2.08".
pub fn beats(t: i64) -> String {
    let b = t as f64 / BEAT as f64;
    if (b - b.round()).abs() < 1e-9 { format!("{b:.0}") } else { format!("{b:.2}") }
}

/// Typed beats as engine ticks, or why not (the text is kept, nothing is sent).
pub fn ticks(text: &str, what: &str) -> Result<i64, String> {
    match text.trim().parse::<f64>() {
        Ok(b) if b.is_finite() => Ok((b * BEAT as f64).round() as i64),
        _ => Err(format!("\"{}\" is not {what} in beats (like 1 or -0.5): nothing was sent", text.trim())),
    }
}

/// A typed whole number, or why not.
pub fn whole(text: &str, what: &str) -> Result<i64, String> {
    text.trim().parse::<i64>().map_err(|_| format!("\"{}\" is not {what} (a whole number): nothing was sent", text.trim()))
}

/// A status sentence instead of a command (a control that cannot act says why).
pub fn say(text: impl Into<String>) -> Command {
    Command::Desk(DeskCmd::Say(text.into()))
}

/// A read's answer or, while it is out or refused, a column saying which.
pub fn answer<'a>(d: &'a crate::desk::DeskView, t: &Theme, cmd: &str, args: &Value, key: &str, title: &str) -> Result<&'a Value, El> {
    d.get(cmd, args).ok_or_else(|| {
        let why = d.failure(cmd, args).map_or(format!("Reading {title}..."), |w| format!("The engine: {w}"));
        column(t, key, title, Some(300.0)).child(note(t, why))
    })
}

/// The typed fields of the W13 views (`DeskCmd::Submit`): the one command a field names.
pub fn field_act(parts: &[&str], text: &str) -> Result<(&'static str, Value, &'static str), String> {
    let arg = |i: usize| parts.get(i).copied().unwrap_or("").to_string();
    let num = |i: usize| parts.get(i).and_then(|x| x.parse::<i64>().ok()).unwrap_or(0);
    let span = || json!([{"folder": arg(1), "start": num(2), "end": num(3)}]);
    Ok(match parts[0] {
        "f13-move" => ("track.folder_move", json!({"folder": arg(1), "delta": ticks(text, "a move")?}), "Move Folder Clips"),
        "f13-span-move" => ("track.folder_span_move", json!({"spans": span(), "delta": ticks(text, "a move")?}), "Move Summary Clip"),
        "f13-span-end" => ("track.folder_span_resize", json!({"spans": span(), "edge": "end", "delta": ticks(text, "an edge move")?}), "Resize Summary Clip"),
        "f13-span-start" => ("track.folder_span_resize", json!({"spans": span(), "edge": "start", "delta": ticks(text, "an edge move")?}), "Resize Summary Clip"),
        "t13-it" => {
            let v = if arg(2).starts_with("key_") { i64::from(crate::roll_edit::parse_pitch(text)?) } else { whole(text, "a value")? };
            ("track.input_transform_set", json!({"track": arg(1), arg(2): v}), "MIDI Input Transform")
        }
        "c13-pre-in" => ("clip.pre_fade", json!({"clip": arg(1), "fade_in": ticks(text, "a pre-fade")?}), "Pre-Fade In"),
        "c13-pre-out" => ("clip.pre_fade", json!({"clip": arg(1), "fade_out": ticks(text, "a pre-fade")?}), "Pre-Fade Out"),
        "c13-snap" => ("clip.set_snap_point", json!({"clip": arg(1), "ticks": ticks(text, "a snap point")?}), "Snap Point"),
        "c13-beats" => ("transport.tempo_map_from_clip", json!({"clip": arg(1), "beats": whole(text, "the beats a hit")?}), "Tempo Map From Audio"),
        "v13-offset" => ("video.set_offset", json!({"clip": arg(1), "offset": ticks(text, "a position")?}), "Move Video Clip"),
        // Wave-4 integration: not an Arrangement field, so W15's typed device and mixer values (`w15_fields.rs`;
        // the desk splits a key at its colons, so joining gives the key back).
        _ => return crate::w15_fields::field_act(&parts.join(":"), text),
    })
}

#[cfg(test)]
mod tests {
    use super::{beats, field_act, ticks};

    #[test]
    fn typed_beats_become_engine_ticks_or_are_refused_and_fields_name_one_command() {
        assert_eq!((ticks("1", "x"), ticks("-0.5", "x"), ticks(" 2.25 ", "x")), (Ok(48), Ok(-24), Ok(108)));
        assert!(ticks("two", "a move").unwrap_err().contains("not a move in beats"));
        assert_eq!((beats(96), beats(100)), ("2".to_string(), "2.08".to_string()));
        let (c, a, _) = field_act(&["f13-span-end", "trk-9", "0", "768"], "-1").unwrap();
        assert_eq!((c, a["delta"].as_i64(), a["edge"].as_str(), a["spans"][0]["end"].as_i64()), ("track.folder_span_resize", Some(-48), Some("end"), Some(768)));
        let (c, a, _) = field_act(&["t13-it", "trk-2", "key_low"], "C3").unwrap();
        assert_eq!((c, a["key_low"].as_i64().is_some()), ("track.input_transform_set", true));
        assert!(field_act(&["t13-it", "trk-2", "channel"], "x").is_err());
        assert!(field_act(&["nope"], "1").is_err());
    }
}
