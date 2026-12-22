//! What a `project_changed` event means for the store.
//!
//! Events name the command and its arguments, not the resulting state (measured on the engine,
//! 2026-11-28: `{"event":"project_changed","command":"clip.move","args":{...},"kind":"edit",
//! "seq":11,"session":...,"source":"command"}`). So an event either sets one field whose new value
//! its arguments state completely (a rename, a mute, a fader, a pan, the tempo: applied directly),
//! or marks part of the store dirty for a reread (structural edits, whose side effects only a
//! reread shows), or asks for a full resync (undo, redo, a replaced project, changes from the Qt
//! interface's journal, and anything this table does not know). Groups whose state the store does
//! not hold are ignored.
//!
//! Since Q050-520 a structural clip edit's event carries the engine's `changes` report: it is
//! applied as it stands ([`Effect::Changes`]), with no reread; a report cut to ids
//! (`states_omitted`) rereads exactly the tracks those clips are on, one cut to counts the
//! command's own tracks.

use serde_json::Value;

use super::Scope;
use super::model::{ELoop, EProject};
use super::report::{self, Found, Report};

#[derive(Clone, Debug, PartialEq)]
pub enum SetField {
    Tempo(f64),
    Loop(ELoop),
    TrackName(String, String),
    TrackMute(String, bool),
    ChannelName(String, String),
    ChannelVolume(String, f64),
    ChannelPan(String, f64),
    ClipMute(String, bool),
    ClipName(String, String),
}

impl SetField {
    pub fn scope(&self) -> Scope {
        match self {
            SetField::Tempo(_) => Scope::Transport,
            SetField::Loop(_) => Scope::Loop,
            SetField::TrackName(..) | SetField::TrackMute(..) => Scope::Tracks,
            SetField::ClipMute(c, _) => Scope::ClipState(c.clone()),
            SetField::ClipName(c, _) => Scope::ClipState(c.clone()),
            _ => Scope::Mixer,
        }
    }
    /// The (command, target) pair an echo of the front end's own edit carries.
    pub fn echo_key(&self) -> (&'static str, &str) {
        match self {
            SetField::Tempo(_) => ("transport.set_tempo", ""),
            SetField::Loop(_) => ("transport.loop_set", ""),
            SetField::TrackName(t, _) => ("track.rename", t),
            SetField::TrackMute(t, _) => ("track.set_mute", t),
            SetField::ChannelName(c, _) => ("mixer.rename_channel", c),
            SetField::ChannelVolume(c, _) => ("mixer.set_volume", c),
            SetField::ChannelPan(c, _) => ("mixer.set_pan", c),
            SetField::ClipMute(c, _) => ("clip.set_mute", c),
            SetField::ClipName(c, _) => ("clip.rename", c),
        }
    }
    pub fn apply(&self, p: &mut EProject) {
        match self {
            SetField::Tempo(b) => p.transport.tempo = *b,
            SetField::Loop(l) => p.loop_region = l.clone(),
            SetField::TrackName(t, n) => {
                if let Some(t) = p.track_mut(t) { t.name = n.clone(); }
            }
            SetField::TrackMute(t, m) => {
                if let Some(t) = p.track_mut(t) { t.muted = *m; }
            }
            SetField::ChannelName(c, n) => {
                if let Some(c) = p.channel_mut(c) { c.name = n.clone(); }
            }
            SetField::ChannelVolume(c, v) => {
                if let Some(c) = p.channel_mut(c) { c.volume = *v; }
            }
            SetField::ChannelPan(c, v) => {
                if let Some(c) = p.channel_mut(c) { c.pan = *v; }
            }
            SetField::ClipMute(c, m) => {
                if p.clip(c).is_some() { p.clip_states.entry(c.clone()).or_default().muted = *m; }
            }
            SetField::ClipName(c, n) => {
                if let Some(c) = p.clip_mut(c) { c.name = n.clone(); }
            }
        }
    }
}

#[derive(Clone, Debug, PartialEq)]
pub enum Effect {
    Ignore,
    Full(String),
    Dirty(Vec<Scope>),
    Set(SetField),
    /// A structural edit's full report: applied as it stands. `cmd` and `key` are its
    /// [`Change::event_key`](super::Change::event_key), to recognise the front end's own echo.
    Changes { report: Report, cmd: String, key: String },
}

/// Groups whose state the store does not hold (plug-in parameters, automation, view state, ...):
/// their events change nothing shown from the store. Streams of them (a knob turned in another
/// client) must not cause rereads.
const IGNORED_GROUPS: &[&str] = &[
    // `session`: the clip launcher's grid is not in the store; its front end rereads it (W4).
    "session", "app", "automation", "browser", "chord", "clock", "collab", "controller", "crash", "device", "dsp", "export", "feedback", "groove",
    "key_names", "link", "livecode", "location", "marker", "meter", "midi", "modulator", "mts", "oop", "osc", "patcher", "pdc",
    "port", "rack", "remote", "render", "safestart", "scale", "script", "section", "selection", "settings", "shortcuts",
    // W17: a song controller's knobs and connections are read by its panel.
    "songcontroller", "surface", "task", "telemetry", "theme", "tuner", "video", "view", "wasm", "window", "workflow",
];

/// Commands of groups the store otherwise ignores that rewrite one clip's notes (`clip` argument):
/// another client's groove quantise or chord write must reach the notes shown (W4).
const NOTE_WRITERS: &[&str] = &["groove.apply", "groove.quantize", "scale.snap_notes", "chord.track_write", "chord.progression_generate"];

/// Commands that replace or rewrite the project as a whole.
const FULL_COMMANDS: &[&str] = &[
    "project.open", "project.new", "project.new_document", "project.switch", "project.import", "project.merge", "project.restore_revision",
    "project.alternative_switch", "project.paste_tracks", "project.import_tracks", "project.copy_tracks", "revisions.restore",
    "control.undo", "control.redo", "control.history_jump",
];

/// Clip commands that change geometry, gain or mute but never the notes inside.
const CLIP_GEOMETRY: &[&str] = &["clip.move", "clip.resize", "clip.trim", "clip.slip", "clip.set_mute", "clip.set_gain", "clip.set_fade", "clip.fade_curve", "clip.set_locked"];

/// What a `parameter_moved` event (a MIDI controller moved a parameter) sets in the store: a channel's volume or pan, or the
/// tempo, which has no place in the event but its name (a track's or a device's own has one).
pub fn moved(ev: &Value) -> Option<SetField> {
    if ev["control"] == "Tempo" && ["track", "index"].iter().all(|k| ev[*k].is_null()) {
        return ev["value"].as_f64().map(SetField::Tempo);
    }
    let (c, v) = (ev["track"].as_str().filter(|t| t.starts_with("ch-"))?, ev["value"].as_f64()?);
    match ev["param"].as_str()? {
        "volume" => Some(SetField::ChannelVolume(c.into(), v)),
        "pan" => Some(SetField::ChannelPan(c.into(), v)),
        _ => None,
    }
}

fn str_arg<'a>(args: &'a Value, k: &str) -> Option<&'a str> {
    args[k].as_str().filter(|s| !s.is_empty())
}

pub fn classify(ev: &Value, p: &EProject) -> Effect {
    let kind = ev["kind"].as_str().unwrap_or("edit");
    let source = ev["source"].as_str().unwrap_or("command");
    let cmd = ev["command"].as_str().unwrap_or("");
    let args = &ev["args"];
    if kind != "edit" {
        return Effect::Full(format!("{kind} event"));
    }
    if source != "command" || cmd.is_empty() {
        return Effect::Full(format!("a {source} change with no command"));
    }
    if FULL_COMMANDS.contains(&cmd) {
        return Effect::Full(cmd.to_string());
    }
    let group = cmd.split('.').next().unwrap_or("");
    if let Some(c) = str_arg(args, "clip").filter(|_| NOTE_WRITERS.contains(&cmd)) {
        return Effect::Dirty(vec![Scope::Notes(c.to_string())]);
    }
    if IGNORED_GROUPS.contains(&group) {
        return Effect::Ignore;
    }
    let set = |f: Option<SetField>| f.map_or(Effect::Dirty(vec![dirty_for_unreadable(cmd)]), Effect::Set);
    match cmd {
        "transport.set_tempo" => return set(args["bpm"].as_f64().map(|b| SetField::Tempo(b.clamp(10.0, 999.0)))),
        // The engine's event carries the arguments: all three state the loop; fewer need a reread.
        "transport.loop_set" => {
            let full = args["enabled"].as_bool().zip(args["start_ticks"].as_i64()).zip(args["end_ticks"].as_i64());
            return match full {
                Some(((enabled, start), end)) => Effect::Set(SetField::Loop(ELoop { enabled, start, end, known: true })),
                None => Effect::Dirty(vec![Scope::Loop]),
            };
        }
        // W13: a controller lane written as automation makes (or fills) an automation track the arguments do not name.
        "clip.controllers_to_automation" => {
            return Effect::Dirty([Scope::Tracks, Scope::Mixer].into_iter().chain(p.tracks.iter().map(|t| Scope::Clips(t.id.clone()))).collect());
        }
        "track.rename" => return set(str_arg(args, "track").zip(args["name"].as_str()).map(|(t, n)| SetField::TrackName(t.into(), n.into()))),
        // A mute on a track another's solo silences does not do what its arguments say (measured,
        // Q050-511: its own mute is not kept), so the track list is reread rather than set.
        "track.set_mute" => return Effect::Dirty(vec![Scope::Tracks]),
        "mixer.rename_channel" => return set(str_arg(args, "channel").zip(args["name"].as_str()).map(|(c, n)| SetField::ChannelName(c.into(), n.into()))),
        "mixer.set_volume" => return set(str_arg(args, "channel").zip(args["volume"].as_f64()).map(|(c, v)| SetField::ChannelVolume(c.into(), v.clamp(0.0, 2.0)))),
        "mixer.set_pan" => return set(str_arg(args, "channel").zip(args["pan"].as_f64()).map(|(c, v)| SetField::ChannelPan(c.into(), v.clamp(-1.0, 1.0)))),
        "clip.set_mute" => {
            if let Some((c, m)) = str_arg(args, "clip").zip(args["muted"].as_bool()) {
                return Effect::Set(SetField::ClipMute(c.into(), m));
            }
        }
        "clip.rename" => {
            if let Some((c, n)) = str_arg(args, "clip").zip(args["name"].as_str()) {
                return Effect::Set(SetField::ClipName(c.into(), n.into()));
            }
        }
        _ => {}
    }
    // A structural edit that says what it changed.
    if matches!(group, "clip" | "range" | "arrangement") {
        match report::parse(ev) {
            Found::Report(r) if !r.states_omitted => {
                let key = match cmd {
                    "clip.import_file" => args["path"].as_str().unwrap_or("").to_string(),
                    "clip.add" => format!("{}@{}", args["track"].as_str().unwrap_or(""), args["position"].as_i64().unwrap_or(0)),
                    _ => str_arg(args, "clip").or(str_arg(args, "track")).unwrap_or("").to_string(),
                };
                return Effect::Changes { report: r, cmd: cmd.to_string(), key };
            }
            Found::Report(r) => {
                // Ids without states: reread the tracks those clips are on (and the command's own).
                let mut scopes: Vec<Scope> = r.tracks(p).into_iter().map(Scope::Clips).collect();
                for s in clip_scopes(cmd, args, p) {
                    if !scopes.contains(&s) {
                        scopes.push(s);
                    }
                }
                return Effect::Dirty(scopes);
            }
            Found::Omitted | Found::Absent => {}
        }
    }
    match group {
        // A device edit names its chain (`target`); plug-in commands without one (scans, paths,
        // editors) change no chain.
        // W9: a Recorder's take put on a new audio track.
        "plugin" if cmd == "plugin.recorder_land" => Effect::Dirty(vec![Scope::Tracks, Scope::Mixer]),
        // W9: a file opened in an instrument names the track after it (measured: the Audio File
        // Processor's track took the sample's name).
        "plugin" if cmd == "plugin.open_file" => Effect::Dirty(str_arg(args, "target").map(|t| Scope::Devices(Some(t.to_string()))).into_iter().chain([Scope::Tracks]).collect()),
        "plugin" => match str_arg(args, "target") {
            Some(t) => Effect::Dirty(vec![Scope::Devices(Some(t.to_string()))]),
            None => Effect::Ignore,
        },
        // W5: the project settings hold the tempo (the transport's) and the master volume (the mixer's).
        "project" if cmd == "project.settings" => Effect::Dirty(vec![Scope::Project, Scope::Transport, Scope::Mixer]),
        "project" => Effect::Dirty(vec![Scope::Project]),
        "transport" => Effect::Dirty(vec![Scope::Transport]),
        // Adding, removing or rerouting tracks can make or take channels; solo rewrites other tracks' mutes.
        // W7: a region freeze cuts and mutes the clips at its edges.
        "freeze" if str_arg(args, "track").is_some() => Effect::Dirty([vec![Scope::Tracks, Scope::Mixer], clip_scopes(cmd, args, p)].concat()),
        // W13: a folder's summary-clip edits and a version switch change clips the arguments do not name.
        "track" if cmd.starts_with("track.folder_span_") || matches!(cmd, "track.folder_move" | "track.version_switch") => {
            Effect::Dirty(p.tracks.iter().map(|t| Scope::Clips(t.id.clone())).chain([Scope::ClipStates]).collect())
        }
        // W13: the Pattern Editor's own tracks are not song tracks; its first track makes the song's first pattern track.
        "pattern" => Effect::Dirty(vec![Scope::Tracks]),
        // W17: a track's own knobs are read by its window.
        "track" if cmd == "track.param_set" => Effect::Ignore,
        "track" | "bus" | "vca" | "freeze" => Effect::Dirty(vec![Scope::Tracks, Scope::Mixer]),
        // W7: take lanes, warp maps and baked sample edits change one track's clips (lane tags,
        // windows, frames); a detection writes the tempo map.
        "comp" | "warp" | "sample" => Effect::Dirty(clip_scopes(cmd, args, p)),
        "detect" => Effect::Dirty(vec![Scope::Transport, Scope::Project]),
        "mixer" => Effect::Dirty(vec![Scope::Mixer, Scope::Tracks]),
        "chain" => Effect::Dirty(vec![Scope::Mixer, Scope::Tracks, Scope::Devices(None)]),
        "clip" => Effect::Dirty(clip_scopes(cmd, args, p)),
        // W18: these three reach other clips and tracks than the one they name.
        "note" if cmd == "note.across" && args["clips"].is_array() && args.get("tracks").is_none() => {
            Effect::Dirty(args["clips"].as_array().into_iter().flatten().filter_map(|c| c.as_str()).map(|c| Scope::Notes(c.to_string())).collect())
        }
        "note" if cmd == "note.move_to_track" => Effect::Dirty(clip_scopes(cmd, args, p)),
        "note" if cmd == "note.split_by_pitch" => Effect::Dirty(vec![Scope::Tracks, Scope::Mixer]),
        "note" => match str_arg(args, "clip") {
            Some(c) => Effect::Dirty(vec![Scope::Notes(c.to_string())]),
            None => Effect::Full(format!("{cmd} without a clip")),
        },
        _ => Effect::Full(format!("{cmd} (not known to the store)")),
    }
}

fn dirty_for_unreadable(cmd: &str) -> Scope {
    match cmd.split('.').next() {
        Some("transport") => Scope::Transport,
        Some("track") => Scope::Tracks,
        _ => Scope::Mixer,
    }
}

fn clip_scopes(cmd: &str, args: &Value, p: &EProject) -> Vec<Scope> {
    let clip = str_arg(args, "clip");
    let track = clip.and_then(|c| p.clip(c)).map(|c| c.track.clone()).or_else(|| str_arg(args, "track").map(String::from));
    let mut out = match track {
        Some(t) => vec![Scope::Clips(t)],
        // A clip the store does not know (yet): every track's clips.
        None => p.tracks.iter().map(|t| Scope::Clips(t.id.clone())).collect(),
    };
    if let Some(c) = clip.filter(|_| !CLIP_GEOMETRY.contains(&cmd)) {
        out.push(Scope::Notes(c.to_string()));
    }
    // A clip moved to another track (a later engine may add `track` to clip.move): both tracks.
    if let Some(t) = str_arg(args, "track") {
        let s = Scope::Clips(t.to_string());
        if !out.contains(&s) {
            out.push(s);
        }
    }
    out
}
