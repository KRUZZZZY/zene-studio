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

use serde_json::Value;

use super::Scope;
use super::model::{ELoop, EProject};

#[derive(Clone, Debug, PartialEq)]
pub enum SetField {
    Tempo(f64),
    Loop(ELoop),
    TrackName(String, String),
    TrackMute(String, bool),
    ChannelName(String, String),
    ChannelVolume(String, f64),
    ChannelPan(String, f64),
}

impl SetField {
    pub fn scope(&self) -> Scope {
        match self {
            SetField::Tempo(_) => Scope::Transport,
            SetField::Loop(_) => Scope::Loop,
            SetField::TrackName(..) | SetField::TrackMute(..) => Scope::Tracks,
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
        }
    }
}

#[derive(Clone, Debug, PartialEq)]
pub enum Effect {
    Ignore,
    Full(String),
    Dirty(Vec<Scope>),
    Set(SetField),
}

/// Groups whose state the store does not hold (plug-in parameters, automation, view state, ...):
/// their events change nothing shown from the store. Streams of them (a knob turned in another
/// client) must not cause rereads.
const IGNORED_GROUPS: &[&str] = &[
    "app", "automation", "browser", "chord", "clock", "collab", "controller", "crash", "device", "dsp", "export", "feedback", "groove",
    "key_names", "link", "livecode", "location", "marker", "meter", "midi", "modulator", "mts", "oop", "osc", "patcher", "pdc",
    "plugin", "port", "rack", "remote", "render", "safestart", "scale", "script", "section", "selection", "settings", "shortcuts",
    "surface", "task", "telemetry", "theme", "tuner", "video", "view", "wasm", "window", "workflow",
];

/// Commands that replace or rewrite the project as a whole.
const FULL_COMMANDS: &[&str] = &[
    "project.open", "project.new", "project.new_document", "project.switch", "project.import", "project.merge", "project.restore_revision",
    "project.alternative_switch", "project.paste_tracks", "project.import_tracks", "project.copy_tracks", "revisions.restore",
    "control.undo", "control.redo", "control.history_jump",
];

/// Clip commands that change geometry, gain or mute but never the notes inside.
const CLIP_GEOMETRY: &[&str] = &["clip.move", "clip.resize", "clip.trim", "clip.slip", "clip.set_mute", "clip.set_gain", "clip.set_fade", "clip.fade_curve", "clip.set_locked"];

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
        "track.rename" => return set(str_arg(args, "track").zip(args["name"].as_str()).map(|(t, n)| SetField::TrackName(t.into(), n.into()))),
        "track.set_mute" => return set(str_arg(args, "track").zip(args["muted"].as_bool()).map(|(t, m)| SetField::TrackMute(t.into(), m))),
        "mixer.rename_channel" => return set(str_arg(args, "channel").zip(args["name"].as_str()).map(|(c, n)| SetField::ChannelName(c.into(), n.into()))),
        "mixer.set_volume" => return set(str_arg(args, "channel").zip(args["volume"].as_f64()).map(|(c, v)| SetField::ChannelVolume(c.into(), v.clamp(0.0, 2.0)))),
        "mixer.set_pan" => return set(str_arg(args, "channel").zip(args["pan"].as_f64()).map(|(c, v)| SetField::ChannelPan(c.into(), v.clamp(-1.0, 1.0)))),
        _ => {}
    }
    match group {
        "project" => Effect::Dirty(vec![Scope::Project]),
        "transport" => Effect::Dirty(vec![Scope::Transport]),
        // Adding, removing or rerouting tracks can make or take channels; solo rewrites other tracks' mutes.
        "track" | "bus" | "vca" | "freeze" => Effect::Dirty(vec![Scope::Tracks, Scope::Mixer]),
        "mixer" | "chain" => Effect::Dirty(vec![Scope::Mixer, Scope::Tracks]),
        "clip" => Effect::Dirty(clip_scopes(cmd, args, p)),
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
