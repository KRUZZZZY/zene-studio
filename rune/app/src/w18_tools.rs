//! W18: the note tools that reach beyond the open clip, and the range commands that needed more than
//! a sent request.
//!
//! - **Selected clips** (`TCmd::Across`, a switch above the note tools): while it is on, a note tool
//!   runs once through `note.across` on every MIDI clip selected in the timeline and on the open one,
//!   one undo step for them all. Which tools can do that is the engine's own list: it refuses another
//!   one, naming the list, and nothing runs on the open clip alone.
//! - **Move Notes to Track** and **Split Clip by Pitch** make clips and tracks: the parts of the
//!   project they touch are named here, so the store reads them again.
//! - **Consolidate Range** says what the engine did on each track: a track it refused is in the
//!   answer (`refused`), not an error, and a range without audio changes nothing and is no undo step.
//! - **Range from Engine** takes the range another client set (`range.get`; the engine sends no event
//!   for `range.set`, measured, so the View view reads it on a timer while it is shown).

use serde_json::{Value, json};
use zene_link::store::Scope;

use crate::arrange_model::Range;
use crate::model::*;
use crate::state::*;
use crate::tool_table::{Target, Tool};
use crate::tools::{ToolAsk, ToolEdit, ToolKey};

/// UI ticks in an engine tick.
const TS: i64 = 10;

/// The tracks a note can be moved to, as a choice shows them: `Bass (trk-10)`.
pub fn note_tracks(s: &App) -> Vec<String> {
    let own = s.pr_geometry().and_then(|g| s.project.clip(g.0)).map(|c| c.track);
    s.project.tracks.iter().filter(|t| t.kind == TrackKind::Instrument && Some(t.id) != own)
        .filter_map(|t| Some(format!("{} ({})", t.name, s.engine_track_id(t.id)?))).collect()
}

/// The engine id in such a choice; anything else is sent as it was typed.
fn chosen(v: &str) -> &str {
    v.rsplit_once('(').and_then(|(_, id)| id.strip_suffix(')')).unwrap_or(v)
}

/// The clips a note tool runs on while `Selected clips` is on: the open one and the selected MIDI clips.
pub fn across_clips(s: &App) -> Vec<ClipId> {
    let mut v: Vec<ClipId> = s.pr_geometry().map(|g| g.0).into_iter().collect();
    v.extend(s.sel.clips().iter().copied().filter(|c| s.project.clip(*c).is_some_and(Clip::is_midi)));
    let mut seen = std::collections::HashSet::new();
    v.retain(|c| seen.insert(*c));
    v
}

/// The last word on a form's request: what W18's commands need beside their fields.
pub fn complete(s: &App, tl: &Tool, e: &mut ToolEdit) -> Result<(), String> {
    match tl.cmd {
        "note.move_to_track" => {
            let t = e.args["track"].as_str().map(|v| chosen(v).to_string()).ok_or("Move Notes to Track: choose the track first")?;
            e.scopes.push(Scope::Clips(t.clone()));
            e.args["track"] = json!(t);
        }
        "note.split_by_pitch" => e.scopes.extend([Scope::Tracks, Scope::Mixer]),
        "automation.add_trim" | "automation.write_to_end" => e.scopes.push(Scope::Tracks),
        _ => {}
    }
    let note_tool = tl.target == Target::Clip && matches!(tl.cmd.split('.').next(), Some("note" | "groove" | "scale"));
    if !(s.tools.across && note_tool && tl.journal) {
        return Ok(());
    }
    let clips = across_clips(s);
    if clips.len() < 2 {
        return Err("Selected clips is on: select the other MIDI clips in the timeline first".into());
    }
    let ids = clips.iter().map(|c| s.engine_clip_id(*c).ok_or("a selected clip is not named by the engine yet; try again in a moment")).collect::<Result<Vec<_>, _>>()?;
    let mut args = std::mem::take(&mut e.args);
    if let Some(o) = args.as_object_mut() {
        o.remove("scope");
    }
    *e = ToolEdit {
        cmd: "note.across",
        scopes: ids.iter().map(|c| Scope::Notes(c.clone())).collect(),
        args: json!({"command": tl.cmd, "args": args, "clips": ids}),
        refresh: clips.iter().flat_map(|c| [ToolKey::NoteRows(*c), ToolKey::Scale(Some(*c))]).chain(std::mem::take(&mut e.refresh)).collect(),
        ..Default::default()
    };
    Ok(())
}

/// What a W18 command's answer says, in words.
pub fn said(cmd: &str, v: &Value) -> Option<String> {
    let list = |k: &str| v[k].as_array().cloned().unwrap_or_default();
    Some(match cmd {
        "note.across" => format!("{} ran on {} clips as one step", v["command"].as_str().unwrap_or("The tool"), v["edited"]),
        "note.move_to_track" => format!("{} notes moved into a new clip on that track", v["moved"]),
        "note.split_by_pitch" => format!("Split into {} tracks, one per key; the clip itself is kept", list("tracks").len()),
        "automation.write_to_end" => format!("{} holds {} to the song's end; {} later points removed", v["parameter"].as_str().unwrap_or("The parameter"), v["value"], v["removed"]),
        "automation.add_trim" => format!("A trim lane for {} is under the track", v["parameter"].as_str().unwrap_or("the parameter")),
        "range.consolidate" => {
            let refused: Vec<String> = list("refused").iter().filter_map(|r| r["detail"].as_str().map(String::from)).collect();
            match (list("consolidated").len(), refused.is_empty()) {
                (0, true) => "No audio clip lies in the range: there is nothing to consolidate".into(),
                (n, true) => format!("Consolidated {n} track(s) into one clip each"),
                (0, false) => format!("Not consolidated: {}", refused.join("; ")),
                (n, false) => format!("Consolidated {n} track(s); refused: {}", refused.join("; ")),
            }
        }
        _ => return None,
    })
}

/// The engine's own range (`range.get`), if one is set.
pub fn engine_range(v: &Value) -> Option<Range> {
    if v["active"] != true {
        return None;
    }
    let tracks = if v["all_tracks"] == true { Vec::new() } else { v["tracks"].as_array().into_iter().flatten().filter_map(|t| t.as_str().map(crate::zene_view::ui_id)).collect() };
    Some(Range { start: v["start"].as_i64()? * TS, end: v["end"].as_i64()? * TS, tracks })
}

impl App {
    /// Range > Consolidate: `range.set` (no undo step), then the one step.
    pub fn consolidate_range(&mut self, r: &Range) {
        if r.end <= r.start {
            self.status = "The range is empty: set one first".into();
            return;
        }
        let on: Vec<TrackId> = if r.tracks.is_empty() { self.project.tracks.iter().map(|t| t.id).collect() } else { r.tracks.clone() };
        let Some(ids) = on.iter().map(|t| self.engine_track_id(*t)).collect::<Option<Vec<_>>>() else {
            self.status = "A track in the range is not named by the engine yet; try again in a moment".into();
            return;
        };
        let mut set = json!({"start": r.start / TS, "end": r.end / TS});
        if !r.tracks.is_empty() {
            set["tracks"] = json!(ids);
        }
        if let Err(e) = self.engine.tool(ToolAsk::Do { cmd: "range.set", args: set, refresh: vec![] }) {
            self.status = format!("Not sent: {e}");
            return;
        }
        let edit = ToolEdit { cmd: "range.consolidate", args: json!({}), scopes: ids.into_iter().map(Scope::Clips).chain([Scope::ClipStates]).collect(), ..Default::default() };
        self.run_tool(crate::tools_ui::TCmd::Ask(ToolAsk::Edit(edit), Some("Consolidate Range")));
    }

    /// Range > Range from Engine: the range another client set becomes the one the Range menu works on.
    pub fn take_engine_range(&mut self) {
        let got = self.engine.desk().and_then(|d| d.get("range.get", &json!({}))).and_then(engine_range);
        self.status = match got {
            Some(r) => {
                let s = format!("The range is the engine's: beats {} to {}", crate::arr13::beats(r.start / TS), crate::arr13::beats(r.end / TS));
                self.arr.range = Some(r);
                s
            }
            None => "The engine has no range set".into(),
        };
    }
}
