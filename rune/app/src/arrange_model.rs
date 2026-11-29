//! W2, the arrangement complete: what the engine says about markers, sections, memory locations,
//! saved selections, the tempo map and time signature, the arranger's modes, the time range, the
//! selected clips' edit facts (fades, transpose, polarity), folders and the automation of the
//! selected track, plus the edits the UI asks for (`ArrOp`) and the engine requests they become.
//! Pure data and rules: the engine side is `zene_arrange.rs`, the views `arrange_ui.rs`.
//!
//! Units: positions in an `ArrOp` are UI ticks (480 a beat); the requests are in engine ticks (48).
//! Enumerations (track types, overlap and ripple modes, automation modes, curves and shapes, fade
//! shapes, split points) are the engine's, read from its `control.commands_list` schemas.

use std::collections::HashMap;

use serde_json::{Value, json};
use zene_link::store::Scope;

use crate::model::{ClipId, TrackId};

/// Why the demo has none of this.
pub const NO_ENGINE: &str = "This needs the engine (start with --engine-bin): markers, sections, locations, the tempo map, folders, clip fades and automation are the engine's, and the demo's simulation has none";

/// The engine ticks of one UI tick count (`zene_view::TICK_SCALE`).
const SCALE: i64 = 10;

/// The canonical colours `track.set_color` is sent (the dark theme's track palette, in its order):
/// a colour another client set shows as the nearest of these, its exact value in the inspector.
pub const TRACK_HEX: [&str; 8] = ["#d9523f", "#e0a030", "#7fa650", "#3fa7a0", "#6a8fe0", "#a873c4", "#d86a8e", "#c08457"];

/// The palette index nearest to an engine colour (`#rrggbb`); `None` for none or a malformed one.
pub fn palette_index(hex: &str) -> Option<usize> {
    let rgb = |h: &str| -> Option<(i64, i64, i64)> {
        let h = h.strip_prefix('#')?;
        if h.len() != 6 {
            return None;
        }
        let n = i64::from_str_radix(h, 16).ok()?;
        Some((n >> 16, (n >> 8) & 255, n & 255))
    };
    let c = rgb(hex)?;
    (0..8).min_by_key(|i| {
        let p = rgb(TRACK_HEX[*i]).unwrap_or((0, 0, 0));
        (p.0 - c.0).pow(2) + (p.1 - c.1).pow(2) + (p.2 - c.2).pow(2)
    })
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Marker {
    pub id: String,
    /// UI ticks.
    pub tick: i64,
    pub name: String,
    pub color: String,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Section {
    pub id: String,
    pub start: i64,
    pub end: i64,
    pub name: String,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Location {
    pub name: String,
    pub tick: i64,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct SavedSelection {
    pub name: String,
    /// Engine clip ids.
    pub clips: Vec<String>,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct TempoEvent {
    pub tick: i64,
    pub bpm: Option<i64>,
    pub sig: Option<(i64, i64)>,
    pub ramp: bool,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct TempoMap {
    pub known: bool,
    pub active: bool,
    pub events: Vec<TempoEvent>,
    pub max: i64,
    /// The time signature at the play head, as the map answers it ("3/4").
    pub sig_here: String,
}

/// A clip's edit facts from `clip.get_state` (UI ticks).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct ClipFacts {
    pub fade_in: i64,
    pub fade_out: i64,
    pub fade_in_shape: String,
    pub fade_out_shape: String,
    pub transpose: i64,
    pub inverted: bool,
    pub offset: i64,
    pub kind: String,
    /// The last lock this UI set and the engine confirmed (the engine reports no lock state: `None`
    /// means not known here).
    pub locked: Option<bool>,
    pub looped: Option<i64>,
}

/// One automatable parameter of the inspected track (`automation.get_state`).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct AutoParam {
    pub id: String,
    pub name: String,
    pub min: f64,
    pub max: f64,
    pub value: f64,
    pub mode: String,
    pub automated: bool,
    /// (UI ticks, value in the parameter's own unit).
    pub points: Vec<(i64, f64)>,
    pub progression: String,
}

/// The time range (`range.set`), UI ticks; `tracks` (UI ids) empty means every track.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Range {
    pub start: i64,
    pub end: i64,
    pub tracks: Vec<TrackId>,
}

/// The engine's enumerations this UI offers, from its schemas.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Enums {
    pub known: bool,
    pub track_types: Vec<String>,
    pub overlap: Vec<String>,
    pub ripple: Vec<String>,
    pub auto_modes: Vec<String>,
    pub curves: Vec<String>,
    pub shapes: Vec<String>,
    pub split_at: Vec<String>,
    pub fade_shapes: Vec<String>,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct ArrangeView {
    pub version: u64,
    pub markers: Vec<Marker>,
    pub sections: Vec<Section>,
    pub locations: Vec<Location>,
    pub selections: Vec<SavedSelection>,
    pub tempo: TempoMap,
    pub sig: Option<(i64, i64)>,
    pub modes: Value,
    pub clips: HashMap<String, ClipFacts>,
    /// The track whose automation is shown, and its parameters.
    pub automation: Option<(String, Vec<AutoParam>)>,
    /// Folder track id -> collapsed.
    pub folders: HashMap<String, bool>,
    pub locked_tracks: HashMap<String, bool>,
    pub enums: Enums,
    /// W8: every drawn automation lane of the project (`auto_lanes`).
    pub lanes: crate::auto_lanes::Lanes,
    /// W8: the engine's answers the arrangement extras show (`arrange_extra.rs`), by read:
    /// `vis_sets`, `spacers`, `vca`, `input_transform`, `articulations` (the inspected track's).
    pub extra: HashMap<&'static str, Value>,
    /// W8: the shown audio clips' transients (UI ticks from the clip's start), while `show_transients` is on.
    pub transients: HashMap<String, Vec<i64>>,
}

impl ArrangeView {
    /// The marker after (`dir` 1) or before (-1) `tick`, for Next/Previous Marker.
    pub fn marker_from(&self, tick: i64, dir: i32) -> Option<&Marker> {
        if dir > 0 { self.markers.iter().filter(|m| m.tick > tick).min_by_key(|m| m.tick) } else { self.markers.iter().filter(|m| m.tick < tick).max_by_key(|m| m.tick) }
    }
}

fn s(v: &Value, k: &str) -> String {
    v[k].as_str().unwrap_or("").to_string()
}
fn ui(v: &Value, k: &str) -> i64 {
    v[k].as_i64().unwrap_or(0) * SCALE
}
fn list<'a>(v: &'a Value, k: &str) -> impl Iterator<Item = &'a Value> {
    v[k].as_array().into_iter().flatten()
}

pub fn parse_markers(v: &Value) -> Vec<Marker> {
    let mut out: Vec<Marker> = list(v, "markers").map(|m| Marker { id: s(m, "marker"), tick: ui(m, "tick"), name: s(m, "name"), color: s(m, "color") }).collect();
    out.sort_by_key(|m| m.tick);
    out
}
pub fn parse_sections(v: &Value) -> Vec<Section> {
    list(v, "sections").map(|m| Section { id: s(m, "section"), start: ui(m, "start"), end: ui(m, "end"), name: s(m, "name") }).collect()
}
pub fn parse_locations(v: &Value) -> Vec<Location> {
    list(v, "locations").map(|m| Location { name: s(m, "name"), tick: ui(m, "tick") }).collect()
}
pub fn parse_selections(v: &Value) -> Vec<SavedSelection> {
    list(v, "selections").map(|m| SavedSelection { name: s(m, "name"), clips: list(m, "clips").filter_map(|c| c.as_str().map(String::from)).collect() }).collect()
}
pub fn parse_tempo(v: &Value) -> TempoMap {
    let events = list(v, "events")
        .map(|e| TempoEvent {
            tick: ui(e, "tick"),
            bpm: e["has_tempo"].as_bool().unwrap_or(false).then(|| e["bpm"].as_i64().unwrap_or(0)),
            sig: e["has_time_signature"].as_bool().unwrap_or(false).then(|| (e["numerator"].as_i64().unwrap_or(4), e["denominator"].as_i64().unwrap_or(4))),
            ramp: e["ramp"].as_bool().unwrap_or(false),
        })
        .collect();
    TempoMap { known: true, active: v["active"].as_bool().unwrap_or(false), events, max: v["max_events"].as_i64().unwrap_or(0), sig_here: s(v, "timesig_at_position") }
}
pub fn parse_clip(v: &Value) -> ClipFacts {
    ClipFacts {
        fade_in: ui(v, "fade_in"),
        fade_out: ui(v, "fade_out"),
        fade_in_shape: s(v, "fade_in_shape"),
        fade_out_shape: s(v, "fade_out_shape"),
        transpose: v["transpose"].as_i64().unwrap_or(0),
        inverted: v["inverted"].as_bool().unwrap_or(false),
        offset: ui(v, "offset"),
        kind: s(v, "kind"),
        locked: None,
        looped: None,
    }
}
pub fn parse_automation(v: &Value) -> Vec<AutoParam> {
    let t = list(v, "tracks").next().cloned().unwrap_or(Value::Null);
    list(&t, "parameters")
        .map(|p| AutoParam {
            id: s(p, "id"),
            name: s(p, "name"),
            min: p["min"].as_f64().unwrap_or(0.0),
            max: p["max"].as_f64().unwrap_or(1.0),
            value: p["value"].as_f64().unwrap_or(0.0),
            mode: s(p, "mode"),
            automated: p["automated"].as_bool().unwrap_or(false),
            points: list(&p["automation"], "points").map(|x| (ui(x, "ticks"), x["value"].as_f64().unwrap_or(0.0))).collect(),
            progression: s(&p["automation"], "progression"),
        })
        .collect()
}

/// The enumerations this UI offers, from `control.commands_list`.
pub fn parse_enums(v: &Value) -> Enums {
    let find = |id: &str| list(v, "commands").find(|c| c["id"] == id).cloned().unwrap_or(Value::Null);
    let en = |id: &str, arg: &str| -> Vec<String> { list(&find(id)["args_schema"]["properties"][arg], "enum").filter_map(|x| x.as_str().map(String::from)).collect() };
    // The fade shapes are named only in clip.set_fade's description: "(linear, exponential, ...)".
    let desc = find("clip.set_fade")["description"].as_str().unwrap_or("").to_string();
    let fade_shapes = desc
        .split_once("shape each (")
        .and_then(|(_, r)| r.split_once(')'))
        .map(|(l, _)| l.split(',').map(|x| x.trim().to_string()).filter(|x| !x.is_empty()).collect())
        .unwrap_or_default();
    Enums {
        known: true,
        track_types: en("track.add", "type"),
        overlap: en("arrangement.modes", "overlap"),
        ripple: en("arrangement.modes", "ripple"),
        auto_modes: en("automation.mode_set", "mode"),
        curves: en("automation.set_curve", "curve"),
        shapes: en("automation.draw_shape", "shape"),
        split_at: en("clip.split_at", "at"),
        fade_shapes,
    }
}

/// An arrangement edit or request the UI asks for (UI ids, UI ticks).
#[derive(Clone, Debug, PartialEq)]
pub enum ArrOp {
    Fade { clip: ClipId, fade_in: Option<i64>, fade_out: Option<i64>, in_shape: Option<String>, out_shape: Option<String> },
    Slip { clip: ClipId, offset: i64 },
    /// Move the start edge (the end stays), and optionally the end in the same step.
    Trim { clip: ClipId, start: i64, end: Option<i64> },
    Repeat { clip: ClipId, count: i64 },
    TimeScale { clip: ClipId, factor: f64 },
    Transpose { clip: ClipId, semitones: i64 },
    LockClip { clip: ClipId, on: bool },
    Loop { clip: ClipId, length: i64 },
    Polarity { clip: ClipId, on: bool },
    Join { clips: Vec<ClipId> },
    Consolidate { track: TrackId, start: i64, end: i64 },
    Crossfade { out: ClipId, inc: ClipId },
    SplitAt { clip: ClipId, at: String },
    Quantize { clips: Vec<ClipId>, grid: i64 },
    Reverse { clip: ClipId },
    /// Link `clips` to `clip` (they share its notes, name and colour); unlink one.
    Link { clip: ClipId, clips: Vec<ClipId> },
    Unlink { clip: ClipId },
    /// A sample clip's formants held while it is transposed (Rubber Band).
    Formants { clip: ClipId, keep: bool },
    /// Arm an audio clip to take the input on the next recording pass.
    RecordInto { clip: ClipId, on: bool },
    AddTrack { kind: String, name: String },
    RemoveTrack { track: TrackId },
    MoveTrack { track: TrackId, index: i64 },
    Color { track: TrackId, color: String },
    Icon { track: TrackId, icon: String },
    LockTrack { track: TrackId, on: bool },
    Visible { track: TrackId, on: bool },
    ShowAll,
    Folder { track: TrackId, folder: Option<TrackId> },
    Collapse { folder: TrackId, on: bool },
    Pin { folder: TrackId, on: bool },
    MarkerAdd { tick: i64, name: String },
    MarkerRemove { id: String },
    MarkerSet { id: String, name: Option<String>, tick: Option<i64> },
    SectionAdd { start: i64, end: i64, name: String },
    SectionRemove { id: String },
    SectionRename { id: String, name: String },
    LocationSave { name: String, tick: i64 },
    LocationRemove { name: String },
    SelectionSave { name: String, clips: Vec<ClipId> },
    SelectionRemove { name: String },
    /// A range operation (`split`, `delete`, `delete_ripple`, `crop`, `insert_time`, `duplicate`,
    /// `paste`, `fade`, `consolidate`) on `range`; `range.set` goes first.
    Range { op: String, range: Range, at: Option<i64> },
    TempoAdd { tick: i64, bpm: Option<i64>, sig: Option<(i64, i64)> },
    TempoRemove { tick: i64 },
    TempoClear,
    TempoActive { on: bool },
    TimeSig { num: i64, den: i64 },
    LaneAdd { track: TrackId, param: String },
    PointAdd { track: TrackId, param: String, tick: i64, value: f64 },
    PointMove { track: TrackId, param: String, tick: i64, to: i64, value: Option<f64> },
    PointRemove { track: TrackId, param: String, tick: i64 },
    Curve { track: TrackId, param: String, tick: i64, curve: String },
    Shape { track: TrackId, param: String, start: i64, end: i64, shape: String, cycles: i64 },
    AutoClear { track: TrackId, param: String },
    /// W8: a point's curve bent (-1..1; the point's curve becomes `bend`).
    Bend { track: TrackId, param: String, tick: i64, bend: f64 },
    /// W8: a shape drawn between two values (the Draw tool's sweep on a lane).
    ShapeIn { track: TrackId, param: String, start: i64, end: i64, shape: String, cycles: i64, min: f64, max: f64 },
    /// W8: the points between `start` and `end` scaled in value about the range's middle and in time
    /// about `start` (a flip is a scale of -1), or thinned (`tolerance`).
    Transform { track: TrackId, param: String, start: i64, end: i64, value_scale: f64, time_scale: f64 },
    Thin { track: TrackId, param: String, tolerance: f64 },
    /// W8: a tempo-map event set at `tick` with its ramp (moved from `from`: removed there first).
    TempoSet { from: i64, tick: i64, bpm: Option<i64>, sig: Option<(i64, i64)>, ramp: bool },
    /// W8: the tempo map imported from / exported to a Standard MIDI File.
    SmfImport { path: String },
    SmfExport { path: String },
    /// W8: any other engine request of the arrangement extras: `tracks`/`clips` name the arguments
    /// that are UI ids (mapped to the engine's); `edit` false sends it beside the store.
    Raw { cmd: &'static str, args: Value, tracks: Vec<(&'static str, TrackId)>, clips: Vec<(&'static str, ClipId)>, label: &'static str, edit: bool, scopes: Vec<Scope> },
    /// W8: fold or unfold a track's automation lanes under it (one undo step).
    LanesCollapse { track: TrackId, on: bool },
    // ---- not journalled: interface or session state, or a move of the play head ----
    AutoMode { track: TrackId, param: String, mode: String },
    Modes { key: String, value: Value },
    MarkerJump { id: Option<String>, dir: Option<i32> },
    LocationRecall { name: String },
    SelectionApply { name: String },
    NextTransient { dir: i32 },
}

/// An engine request: the command, its arguments, whether the reply carries a `changes` report,
/// the store scopes to reread, whether it is a journalled edit, and its undo name.
#[derive(Clone, Debug, PartialEq)]
pub struct Req {
    pub cmd: &'static str,
    pub args: Value,
    pub report: bool,
    pub scopes: Vec<Scope>,
    pub edit: bool,
    pub label: &'static str,
}

fn edit(cmd: &'static str, args: Value, label: &'static str) -> Req {
    Req { cmd, args, report: false, scopes: Vec::new(), edit: true, label }
}
fn reported(cmd: &'static str, args: Value, label: &'static str) -> Req {
    Req { report: true, ..edit(cmd, args, label) }
}
fn tracks(cmd: &'static str, args: Value, label: &'static str) -> Req {
    Req { scopes: vec![Scope::Tracks], ..edit(cmd, args, label) }
}
fn plain(cmd: &'static str, args: Value) -> Req {
    Req { edit: false, ..edit(cmd, args, "") }
}
fn e(t: i64) -> i64 {
    (t / SCALE).max(0)
}

/// What an `ArrOp` sends. `clip` and `track` name UI objects in the engine's ids (an `Err` says why
/// one cannot be named yet); nothing is sent when this fails.
pub fn request(op: &ArrOp, clip: &dyn Fn(ClipId) -> Result<String, String>, track: &dyn Fn(TrackId) -> Result<String, String>) -> Result<Vec<Req>, String> {
    use ArrOp::*;
    let one = |r: Req| Ok(vec![r]);
    match op {
        Fade { clip: c, fade_in, fade_out, in_shape, out_shape } => {
            let mut a = json!({"clip": clip(*c)?});
            if let Some(v) = fade_in { a["fade_in"] = json!(e(*v)); }
            if let Some(v) = fade_out { a["fade_out"] = json!(e(*v)); }
            if let Some(v) = in_shape { a["fade_in_shape"] = json!(v); }
            if let Some(v) = out_shape { a["fade_out_shape"] = json!(v); }
            one(edit("clip.set_fade", a, "Clip Fades"))
        }
        Slip { clip: c, offset } => one(reported("clip.slip", json!({"clip": clip(*c)?, "offset": offset / SCALE}), "Slip Clip")),
        Trim { clip: c, start, end } => {
            let mut a = json!({"clip": clip(*c)?, "start": e(*start)});
            if let Some(v) = end { a["end"] = json!(e(*v)); }
            one(reported("clip.trim", a, "Trim Clip"))
        }
        Repeat { clip: c, count } => one(reported("clip.repeat", json!({"clip": clip(*c)?, "count": count}), "Repeat Clip")),
        TimeScale { clip: c, factor } => one(reported("clip.time_scale", json!({"clip": clip(*c)?, "factor": factor}), "Time-Scale Clip")),
        Transpose { clip: c, semitones } => one(edit("clip.set_transpose", json!({"clip": clip(*c)?, "semitones": semitones}), "Transpose Clip")),
        LockClip { clip: c, on } => one(edit("clip.set_locked", json!({"clip": clip(*c)?, "locked": on}), if *on { "Lock Clip" } else { "Unlock Clip" })),
        Loop { clip: c, length } => one(edit("clip.set_loop", json!({"clip": clip(*c)?, "length": e(*length)}), "Loop Clip")),
        Polarity { clip: c, on } => one(edit("clip.set_polarity", json!({"clip": clip(*c)?, "inverted": on}), "Invert Polarity")),
        Join { clips } => one(reported("clip.join", json!({"clips": clips.iter().map(|c| clip(*c)).collect::<Result<Vec<_>, _>>()?}), "Join Clips")),
        Consolidate { track: t, start, end } => one(reported("clip.consolidate", json!({"track": track(*t)?, "start": e(*start), "end": e(*end)}), "Consolidate Clips")),
        Crossfade { out, inc } => one(reported("clip.crossfade", json!({"out": clip(*out)?, "in": clip(*inc)?}), "Crossfade Clips")),
        SplitAt { clip: c, at } => one(reported("clip.split_at", json!({"clip": clip(*c)?, "at": at}), "Split Clip")),
        Quantize { clips, grid } => one(reported("clip.quantize", json!({"clips": clips.iter().map(|c| clip(*c)).collect::<Result<Vec<_>, _>>()?, "grid": e(*grid).max(1)}), "Quantise Clips")),
        Reverse { clip: c } => {
            let id = clip(*c)?;
            one(Req { scopes: vec![Scope::ClipState(id.clone())], ..edit("sample.reverse", json!({"clip": id}), "Reverse Clip") })
        }
        AddTrack { kind, name } => one(Req { scopes: vec![Scope::Tracks, Scope::Mixer], ..edit("track.add", json!({"type": kind, "name": name}), "Add Track") }),
        RemoveTrack { track: t } => one(Req { scopes: vec![Scope::Tracks, Scope::Mixer], ..edit("track.remove", json!({"track": track(*t)?}), "Remove Track") }),
        Link { clip: c, clips } => {
            // The members adopt the source's notes and name (measured): theirs are read again.
            let members = clips.iter().map(|x| clip(*x)).collect::<Result<Vec<_>, _>>()?;
            let mut scopes: Vec<Scope> = members.iter().map(|m| Scope::Notes(m.clone())).collect();
            scopes.push(Scope::ClipStates);
            one(Req { scopes, ..edit("clip.link_create", json!({"clip": clip(*c)?, "clips": members}), "Link Clips") })
        }
        Unlink { clip: c } => one(edit("clip.link_remove", json!({"clip": clip(*c)?}), "Unlink Clip")),
        Formants { clip: c, keep } => one(edit("clip.set_formant", json!({"clip": clip(*c)?, "keep": keep}), "Keep Formants")),
        RecordInto { clip: c, on } => {
            let id = clip(*c)?;
            one(Req { scopes: vec![Scope::ClipState(id.clone())], ..edit("clip.set_record", json!({"clip": id, "record": on}), if *on { "Record into Clip" } else { "Stop Recording into Clip" }) })
        }
        MoveTrack { track: t, index } => one(tracks("track.move", json!({"track": track(*t)?, "index": index}), "Move Track")),
        Color { track: t, color } => one(tracks("track.set_color", json!({"track": track(*t)?, "color": color}), "Track Colour")),
        Icon { track: t, icon } => one(tracks("track.set_icon", json!({"track": track(*t)?, "icon": icon}), "Track Icon")),
        LockTrack { track: t, on } => one(tracks("track.set_locked", json!({"track": track(*t)?, "locked": on}), if *on { "Lock Track" } else { "Unlock Track" })),
        Visible { track: t, on } => one(tracks("track.set_visible", json!({"track": track(*t)?, "visible": on}), if *on { "Show Track" } else { "Hide Track" })),
        ShowAll => one(tracks("track.visibility_show_all", json!({}), "Show All Tracks")),
        Folder { track: t, folder } => one(tracks("track.set_folder", json!({"track": track(*t)?, "folder": folder.map(track).transpose()?.unwrap_or_default()}), "Move to Folder")),
        Collapse { folder, on } => one(tracks("track.folder_set_collapsed", json!({"track": track(*folder)?, "collapsed": on}), if *on { "Collapse Folder" } else { "Expand Folder" })),
        Pin { folder, on } => one(tracks("track.set_pinned", json!({"track": track(*folder)?, "pinned": on}), if *on { "Pin Folder" } else { "Unpin Folder" })),
        MarkerAdd { tick, name } => one(edit("marker.add", json!({"tick": e(*tick), "name": name}), "Add Marker")),
        MarkerRemove { id } => one(edit("marker.remove", json!({"marker": id}), "Remove Marker")),
        MarkerSet { id, name, tick } => {
            let mut a = json!({"marker": id});
            if let Some(n) = name { a["name"] = json!(n); }
            if let Some(t) = tick { a["tick"] = json!(e(*t)); }
            one(edit("marker.set", a, "Edit Marker"))
        }
        SectionAdd { start, end, name } => one(edit("section.add", json!({"start": e(*start), "end": e(*end), "name": name}), "Add Section")),
        SectionRemove { id } => one(edit("section.remove", json!({"section": id}), "Remove Section")),
        SectionRename { id, name } => one(edit("section.set", json!({"section": id, "name": name}), "Rename Section")),
        LocationSave { name, tick } => one(edit("location.save", json!({"name": name, "tick": e(*tick)}), "Save Location")),
        LocationRemove { name } => one(edit("location.remove", json!({"name": name}), "Remove Location")),
        SelectionSave { name, clips } => one(edit("selection.save", json!({"name": name, "clips": clips.iter().map(|c| clip(*c)).collect::<Result<Vec<_>, _>>()?}), "Save Selection")),
        SelectionRemove { name } => one(edit("selection.remove", json!({"name": name}), "Remove Selection")),
        Range { op, range, at } => range_request(op, range, *at, track),
        TempoAdd { tick, bpm, sig } => {
            let mut a = json!({"tick": e(*tick)});
            if let Some(b) = bpm { a["bpm"] = json!(b); }
            if let Some((n, d)) = sig { a["numerator"] = json!(n); a["denominator"] = json!(d); }
            one(Req { scopes: vec![Scope::Transport], ..edit("transport.tempo_map_add", a, "Add Tempo Change") })
        }
        TempoRemove { tick } => one(Req { scopes: vec![Scope::Transport], ..edit("transport.tempo_map_remove", json!({"tick": e(*tick)}), "Remove Tempo Change") }),
        TempoClear => one(Req { scopes: vec![Scope::Transport], ..edit("transport.tempo_map_clear", json!({}), "Clear Tempo Map") }),
        TempoActive { on } => one(Req { scopes: vec![Scope::Transport], ..edit("transport.tempo_map_set_active", json!({"active": on}), if *on { "Tempo Map On" } else { "Tempo Map Off" }) }),
        TimeSig { num, den } => one(edit("project.settings", json!({"numerator": num, "denominator": den}), "Time Signature")),
        LaneAdd { track: t, param } => one(tracks("automation.lane_add", json!({"track": track(*t)?, "parameter": param}), "Add Automation Lane")),
        PointAdd { track: t, param, tick, value } => one(edit("automation.add_point", json!({"track": track(*t)?, "parameter": param, "ticks": e(*tick), "value": value}), "Add Automation Point")),
        PointMove { track: t, param, tick, to, value } => {
            let mut a = json!({"track": track(*t)?, "parameter": param, "ticks": e(*tick), "new_ticks": e(*to)});
            if let Some(v) = value { a["new_value"] = json!(v); }
            one(edit("automation.move_point", a, "Move Automation Point"))
        }
        PointRemove { track: t, param, tick } => one(edit("automation.remove_point", json!({"track": track(*t)?, "parameter": param, "ticks": e(*tick)}), "Remove Automation Point")),
        Curve { track: t, param, tick, curve } => one(edit("automation.set_curve", json!({"track": track(*t)?, "parameter": param, "ticks": e(*tick), "curve": curve}), "Automation Curve")),
        Shape { track: t, param, start, end, shape, cycles } => one(edit("automation.draw_shape", json!({"track": track(*t)?, "parameter": param, "start": e(*start), "end": e(*end), "shape": shape, "cycles": cycles}), "Draw Automation Shape")),
        AutoClear { track: t, param } => one(edit("automation.clear", json!({"track": track(*t)?, "parameter": param}), "Clear Automation")),
        Bend { track: t, param, tick, bend } => one(edit("automation.set_curve", json!({"track": track(*t)?, "parameter": param, "ticks": e(*tick), "curve": "bend", "bend": bend}), "Automation Curve")),
        ShapeIn { track: t, param, start, end, shape, cycles, min, max } => one(edit("automation.draw_shape", json!({"track": track(*t)?, "parameter": param, "start": e(*start), "end": e(*end), "shape": shape, "cycles": cycles, "min": min, "max": max}), "Draw Automation Shape")),
        Transform { track: t, param, start, end, value_scale, time_scale } => {
            let mut a = json!({"track": track(*t)?, "parameter": param, "start": e(*start), "end": e(*end), "value_scale": value_scale, "time_scale": time_scale});
            if *time_scale < 0.0 { a["time_offset"] = json!(e(*end) - e(*start)); }
            one(edit("automation.transform", a, if *time_scale < 0.0 { "Flip Automation Horizontally" } else { "Flip Automation Vertically" }))
        }
        Thin { track: t, param, tolerance } => one(edit("automation.thin", json!({"track": track(*t)?, "parameter": param, "tolerance": tolerance}), "Thin Automation")),
        TempoSet { from, tick, bpm, sig, ramp } => {
            let mut a = json!({"tick": e(*tick), "ramp": ramp});
            if let Some(b) = bpm { a["bpm"] = json!(b); }
            if let Some((n, d)) = sig { a["numerator"] = json!(n); a["denominator"] = json!(d); }
            let add = Req { scopes: vec![Scope::Transport], ..edit("transport.tempo_map_add", a, "Edit Tempo Change") };
            if from == tick { return one(add); }
            Ok(vec![Req { scopes: vec![Scope::Transport], ..edit("transport.tempo_map_remove", json!({"tick": e(*from)}), "Move Tempo Change") }, Req { label: "Move Tempo Change", ..add }])
        }
        SmfImport { path } => one(Req { scopes: vec![Scope::Transport], ..edit("interchange.smf_import", json!({"path": path}), "Import Tempo Map") }),
        SmfExport { path } => one(plain("interchange.smf_export", json!({"path": path, "overwrite": true}))),
        Raw { cmd, args, tracks: ts, clips: cs, label, edit: is_edit, scopes } => {
            let mut a = args.clone();
            for (k, t) in ts { a[*k] = json!(track(*t)?); }
            for (k, c) in cs { a[*k] = json!(clip(*c)?); }
            crate::arrange_extra::gather_tracks(&mut a);
            one(Req { cmd, args: a, report: false, scopes: scopes.clone(), edit: *is_edit, label })
        }
        LanesCollapse { track: t, on } => one(tracks("automation.lanes_set_collapsed", json!({"track": track(*t)?, "collapsed": on}), if *on { "Fold Automation Lanes" } else { "Unfold Automation Lanes" })),
        AutoMode { track: t, param, mode } => one(plain("automation.mode_set", json!({"track": track(*t)?, "parameter": param, "mode": mode}))),
        Modes { key, value } => {
            let mut a = serde_json::Map::new();
            a.insert(key.clone(), value.clone());
            one(plain("arrangement.modes", Value::Object(a)))
        }
        MarkerJump { id, dir } => {
            let mut a = json!({});
            if let Some(i) = id { a["marker"] = json!(i); }
            if let Some(d) = dir { a["direction"] = json!(if *d > 0 { "next" } else { "previous" }); }
            one(plain("marker.jump", a))
        }
        LocationRecall { name } => one(plain("location.recall", json!({"name": name}))),
        SelectionApply { name } => one(plain("selection.apply", json!({"name": name}))),
        NextTransient { dir } => one(plain("arrangement.next_transient", json!({"direction": if *dir > 0 { "next" } else { "previous" }}))),
    }
}

/// `range.set` (interface state, not journalled), then the operation (one undo step).
fn range_request(op: &str, r: &Range, at: Option<i64>, track: &dyn Fn(TrackId) -> Result<String, String>) -> Result<Vec<Req>, String> {
    if r.end <= r.start {
        return Err("the range is empty: drag across the ruler with Shift held (or set it from the loop) first".into());
    }
    let mut set = json!({"start": e(r.start), "end": e(r.end)});
    if !r.tracks.is_empty() {
        set["tracks"] = json!(r.tracks.iter().map(|t| track(*t)).collect::<Result<Vec<_>, _>>()?);
    }
    let (cmd, args, label): (&'static str, Value, &'static str) = match op {
        "split" => ("range.split", json!({}), "Split Range"),
        "delete" => ("range.delete", json!({}), "Delete Range"),
        "delete_ripple" => ("range.delete", json!({"ripple": true}), "Delete Time"),
        "crop" => ("range.crop", json!({}), "Crop to Range"),
        "insert_time" => ("range.insert_time", json!({}), "Insert Time"),
        "duplicate" => ("range.duplicate", json!({}), "Duplicate Range"),
        "copy" => return Ok(vec![plain("range.set", set), plain("range.copy", json!({}))]),
        "paste" => ("range.paste", json!({"position": e(at.unwrap_or(r.start))}), "Paste Range"),
        "fade" => ("range.fade", json!({}), "Fade Range"),
        "consolidate" => ("range.consolidate", json!({}), "Consolidate Range"),
        o => return Err(format!("no range operation '{o}'")),
    };
    Ok(vec![plain("range.set", set), reported(cmd, args, label)])
}

/// The reads a `project_changed` event of `cmd` makes stale (`Want` names).
pub fn stale_by(cmd: &str) -> &'static [Want] {
    match cmd.split('.').next().unwrap_or("") {
        _ if cmd.starts_with("transport.tempo_map") || cmd == "interchange.smf_import" => &[Want::Tempo],
        "marker" => &[Want::Markers],
        "section" => &[Want::Sections],
        "location" => &[Want::Locations],
        "selection" => &[Want::Selections],
        "automation" => &[Want::Automation, Want::Lanes],
        "clip" | "sample" | "range" => &[Want::Clips, Want::Transients],
        "track" => &[Want::Folders, Want::Automation, Want::Lanes, Want::Extra],
        "vca" => &[Want::Extra],
        "project" => &[Want::Settings, Want::Tempo],
        "control" => &[Want::Markers, Want::Sections, Want::Locations, Want::Selections, Want::Tempo, Want::Settings, Want::Clips, Want::Automation, Want::Folders, Want::Lanes, Want::Extra],
        _ => &[],
    }
}

/// The views the arrangement link keeps, each one read.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Want {
    Markers,
    Sections,
    Locations,
    Selections,
    Tempo,
    Settings,
    Modes,
    Clips,
    Automation,
    Folders,
    Enums,
    /// W8: every automation lane (`automation.get_state {automated_only: true}`).
    Lanes,
    /// W8: the arrangement extras' reads (`arrange_extra::READS`).
    Extra,
    /// W8: `clip.transients` of the shown audio clips (while the engine's show_transients is on).
    Transients,
}

#[cfg(test)]
mod tests {
    use super::*;

    fn ids() -> (impl Fn(ClipId) -> Result<String, String>, impl Fn(TrackId) -> Result<String, String>) {
        (|c| Ok(format!("clip-{c}")), |t| if t == 0 { Err("not named yet".into()) } else { Ok(format!("trk-{t}")) })
    }

    #[test]
    fn ops_become_the_engines_requests_in_engine_ticks() {
        let (c, t) = ids();
        let r = request(&ArrOp::Trim { clip: 4, start: 960, end: Some(4800) }, &c, &t).unwrap();
        assert_eq!((r[0].cmd, r[0].args.clone(), r[0].report), ("clip.trim", json!({"clip": "clip-4", "start": 96, "end": 480}), true));
        let r = request(&ArrOp::Range { op: "delete_ripple".into(), range: Range { start: 0, end: 1920, tracks: vec![] }, at: None }, &c, &t).unwrap();
        assert_eq!(r.iter().map(|x| (x.cmd, x.edit)).collect::<Vec<_>>(), vec![("range.set", false), ("range.delete", true)]);
        assert_eq!(r[1].args, json!({"ripple": true}));
        assert!(request(&ArrOp::Color { track: 0, color: "#ffffff".into() }, &c, &t).is_err(), "an unnamed track sends nothing");
        let r = request(&ArrOp::MarkerJump { id: None, dir: Some(-1) }, &c, &t).unwrap();
        assert_eq!((r[0].args.clone(), r[0].edit), (json!({"direction": "previous"}), false));
    }

    #[test]
    fn colours_map_to_the_nearest_palette_entry_and_enums_come_from_the_schema() {
        assert_eq!(palette_index("#d9523f"), Some(0));
        assert_eq!(palette_index("#3fa8a1"), Some(3));
        assert_eq!(palette_index(""), None);
        let v = json!({"commands": [
            {"id": "track.add", "args_schema": {"properties": {"type": {"enum": ["instrument", "sample"]}}}},
            {"id": "clip.set_fade", "description": "with a shape each (linear, s_curve). An omitted"}]});
        let en = parse_enums(&v);
        assert_eq!(en.track_types, vec!["instrument", "sample"]);
        assert_eq!(en.fade_shapes, vec!["linear", "s_curve"]);
    }
}
