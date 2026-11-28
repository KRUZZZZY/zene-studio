//! An edit a front end asks the engine for: the command it sends, the parts of the store it
//! touches (scopes), how it shows while it is pending (its overlay effect), and, for an absolute
//! set, the key its own `project_changed` echo will carry.
//!
//! Every id here is an engine id. Objects the front end creates carry a `local` number until the
//! engine's reply names them; until then they show with the id `~<local>`.

use serde_json::{Value, json};

use super::Scope;
use super::model::{ClipExtra, EClip, ELoop, ENote, EProject, ETrack};

#[derive(Clone, Debug, PartialEq)]
pub struct NoteData {
    pub position: i64,
    pub length: i64,
    pub key: i64,
    pub velocity: i64,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct NoteEdit {
    pub note: String,
    pub position: Option<i64>,
    pub length: Option<i64>,
    pub key: Option<i64>,
    pub velocity: Option<i64>,
}

#[derive(Clone, Debug, PartialEq)]
pub enum Change {
    /// Whole BPM: `transport.set_tempo` takes an integer.
    Tempo { bpm: i64 },
    /// The arrangement loop, all three fields at once (`transport.loop_set`), engine ticks.
    Loop { enabled: bool, start: i64, end: i64 },
    TrackName { track: String, name: String },
    TrackMute { track: String, muted: bool },
    TrackSolo { track: String, soloed: bool },
    ChannelName { channel: String, name: String },
    ChannelVolume { channel: String, volume: f64 },
    ChannelPan { channel: String, pan: f64 },
    /// Mute or solo of a channel that no single track speaks for (a bus, the master).
    ChannelMute { channel: String, muted: bool },
    ChannelSolo { channel: String, soloed: bool },
    TrackAdd { local: u32, kind: String, name: String, instrument: Option<String> },
    TrackRemove { track: String },
    /// A MIDI clip; its notes follow in a `NoteAdd` once the engine has named the clip.
    ClipAdd { local: u32, track: String, start: i64, length: i64, name: String, notes: Vec<(u32, NoteData)>, muted: bool },
    /// An audio clip from a file; resized to `length` once the engine has named it.
    ClipImport { local: u32, track: String, start: i64, length: i64, path: String, muted: bool },
    ClipMove { clip: String, track: String, start: i64 },
    ClipResize { clip: String, track: String, length: i64 },
    /// Cut the head: start moves, the end stays (the source offset moves with it).
    ClipTrim { clip: String, track: String, start: i64 },
    ClipDelete { clip: String, track: String },
    ClipGain { clip: String, gain_db: f64 },
    ClipMute { clip: String, muted: bool },
    NoteAdd { clip: String, notes: Vec<(u32, NoteData)> },
    NoteEdit { clip: String, edits: Vec<NoteEdit> },
    NoteRemove { clip: String, notes: Vec<String> },
}

/// What a front end's own absolute-set command looks like when the engine echoes it as an event.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Echo {
    pub cmd: &'static str,
    pub target: String,
}

pub fn local_id(local: u32) -> String {
    format!("~{local}")
}

fn note_json(n: &NoteData) -> Value {
    json!({"key": n.key, "position": n.position, "length": n.length.max(1), "velocity": n.velocity})
}

impl Change {
    pub fn command(&self) -> (&'static str, Value) {
        use Change::*;
        match self {
            Tempo { bpm } => ("transport.set_tempo", json!({"bpm": bpm})),
            Loop { enabled, start, end } => ("transport.loop_set", json!({"enabled": enabled, "start_ticks": start, "end_ticks": end})),
            TrackName { track, name } => ("track.rename", json!({"track": track, "name": name})),
            TrackMute { track, muted } => ("track.set_mute", json!({"track": track, "muted": muted})),
            TrackSolo { track, soloed } => ("track.set_solo", json!({"track": track, "solo": soloed})),
            ChannelName { channel, name } => ("mixer.rename_channel", json!({"channel": channel, "name": name})),
            ChannelVolume { channel, volume } => ("mixer.set_volume", json!({"channel": channel, "volume": volume})),
            ChannelPan { channel, pan } => ("mixer.set_pan", json!({"channel": channel, "pan": pan})),
            ChannelMute { channel, muted } => ("mixer.set_many", json!({"channels": [channel], "muted": muted})),
            ChannelSolo { channel, soloed } => ("mixer.set_many", json!({"channels": [channel], "soloed": soloed})),
            TrackAdd { kind, name, instrument, .. } => {
                let mut a = json!({"type": kind, "name": name});
                if let Some(i) = instrument {
                    a["instrument"] = json!(i);
                }
                ("track.add", a)
            }
            TrackRemove { track } => ("track.remove", json!({"track": track})),
            ClipAdd { track, start, length, name, .. } => ("clip.add", json!({"track": track, "position": start, "length": (*length).max(1), "name": name})),
            ClipImport { track, start, path, .. } => ("clip.import_file", json!({"path": path, "track": track, "position": start, "loop_mode": "keep_unstretched"})),
            ClipMove { clip, start, .. } => ("clip.move", json!({"clip": clip, "position": start})),
            ClipResize { clip, length, .. } => ("clip.resize", json!({"clip": clip, "length": (*length).max(1)})),
            ClipTrim { clip, start, .. } => ("clip.trim", json!({"clip": clip, "start": start})),
            ClipDelete { clip, .. } => ("clip.delete", json!({"clip": clip})),
            ClipGain { clip, gain_db } => ("clip.set_gain", json!({"clip": clip, "gain_db": gain_db})),
            ClipMute { clip, muted } => ("clip.set_mute", json!({"clip": clip, "muted": muted})),
            NoteAdd { clip, notes } if notes.len() == 1 => {
                let mut a = note_json(&notes[0].1);
                a["clip"] = json!(clip);
                ("note.add", a)
            }
            NoteAdd { clip, notes } => ("note.add_many", json!({"clip": clip, "notes": notes.iter().map(|n| note_json(&n.1)).collect::<Vec<_>>()})),
            NoteEdit { clip, edits } => {
                let list: Vec<Value> = edits
                    .iter()
                    .map(|e| {
                        let mut v = json!({"note": e.note});
                        if let Some(p) = e.position { v["position"] = json!(p); }
                        if let Some(l) = e.length { v["length"] = json!(l.max(1)); }
                        if let Some(k) = e.key { v["key"] = json!(k); }
                        if let Some(vel) = e.velocity { v["velocity"] = json!(vel); }
                        v
                    })
                    .collect();
                ("note.edit", json!({"clip": clip, "edits": list}))
            }
            NoteRemove { clip, notes } if notes.len() == 1 => ("note.remove", json!({"clip": clip, "note": notes[0]})),
            NoteRemove { clip, notes } => ("note.remove_many", json!({"clip": clip, "notes": notes})),
        }
    }

    /// The parts of the store a reread must cover before this edit's overlay can retire.
    pub fn scopes(&self) -> Vec<Scope> {
        use Change::*;
        match self {
            Tempo { .. } => vec![Scope::Transport],
            Loop { .. } => vec![Scope::Loop],
            TrackName { .. } | TrackMute { .. } | TrackSolo { .. } | TrackRemove { .. } => vec![Scope::Tracks],
            TrackAdd { .. } => vec![Scope::Tracks, Scope::Mixer],
            ChannelName { .. } | ChannelVolume { .. } | ChannelPan { .. } | ChannelMute { .. } | ChannelSolo { .. } => vec![Scope::Mixer],
            ClipAdd { track, .. } | ClipImport { track, .. } | ClipMove { track, .. } | ClipResize { track, .. } | ClipTrim { track, .. } | ClipDelete { track, .. } => vec![Scope::Clips(track.clone())],
            // Gain and mute are never reported back: nothing to reread; the overlay folds on its reply.
            ClipGain { .. } | ClipMute { .. } => Vec::new(),
            NoteAdd { clip, .. } | NoteEdit { clip, .. } | NoteRemove { clip, .. } => vec![Scope::Notes(clip.clone())],
        }
    }

    /// For absolute sets: the (command, target) its event will carry.
    pub fn echo(&self) -> Option<Echo> {
        use Change::*;
        let e = |cmd: &'static str, target: &str| Some(Echo { cmd, target: target.to_string() });
        match self {
            Tempo { .. } => e("transport.set_tempo", ""),
            Loop { .. } => e("transport.loop_set", ""),
            TrackName { track, .. } => e("track.rename", track),
            TrackMute { track, .. } => e("track.set_mute", track),
            ChannelName { channel, .. } => e("mixer.rename_channel", channel),
            ChannelVolume { channel, .. } => e("mixer.set_volume", channel),
            ChannelPan { channel, .. } => e("mixer.set_pan", channel),
            _ => None,
        }
    }

    /// Show this edit on `p`. `reply` is the engine's answer once it came (ids of created objects,
    /// normalised values); `None` while the command is in flight.
    pub fn apply(&self, p: &mut EProject, reply: Option<&Value>) {
        use Change::*;
        let num = |k: &str| reply.and_then(|r| r[k].as_f64());
        match self {
            Tempo { bpm } => p.transport.tempo = num("tempo").unwrap_or(*bpm as f64),
            Loop { enabled, start, end } => {
                // The reply states the loop as the engine now has it.
                let int = |k: &str| reply.and_then(|r| r[k].as_i64());
                p.loop_region = ELoop { enabled: reply.and_then(|r| r["enabled"].as_bool()).unwrap_or(*enabled), start: int("start_ticks").unwrap_or(*start), end: int("end_ticks").unwrap_or(*end), known: true };
            }
            TrackName { track, name } => {
                if let Some(t) = p.track_mut(track) { t.name = name.clone(); }
            }
            TrackMute { track, muted } => {
                if let Some(t) = p.track_mut(track) { t.muted = *muted; }
            }
            TrackSolo { track, soloed } => {
                if let Some(t) = p.track_mut(track) { t.soloed = *soloed; }
            }
            ChannelName { channel, name } => {
                if let Some(c) = p.channel_mut(channel) { c.name = name.clone(); }
            }
            ChannelVolume { channel, volume } => {
                let v = num("volume").unwrap_or(*volume);
                if let Some(c) = p.channel_mut(channel) { c.volume = v; }
            }
            ChannelPan { channel, pan } => {
                let v = num("pan").unwrap_or(*pan);
                if let Some(c) = p.channel_mut(channel) { c.pan = v; }
            }
            ChannelMute { channel, muted } => {
                if let Some(c) = p.channel_mut(channel) { c.muted = *muted; }
            }
            ChannelSolo { channel, soloed } => {
                if let Some(c) = p.channel_mut(channel) { c.soloed = *soloed; }
            }
            TrackAdd { local, kind, name, instrument } => {
                let id = created_id(reply, &["id", "track"]).unwrap_or_else(|| local_id(*local));
                if p.track(&id).is_none() {
                    let index = p.tracks.iter().map(|t| t.index + 1).max().unwrap_or(0);
                    let channel = reply.and_then(|r| r["channel"].as_str()).filter(|c| !c.is_empty()).map(String::from);
                    p.tracks.push(ETrack { id, name: name.clone(), kind: kind.clone(), channel, muted: false, soloed: false, instrument: instrument.clone().unwrap_or_default(), index });
                }
            }
            TrackRemove { track } => {
                let keep: Vec<ETrack> = p.tracks.iter().filter(|t| &t.id != track).cloned().collect();
                p.set_tracks(keep);
            }
            ClipAdd { local, track, start, length, name, notes, muted } => {
                let id = created_id(reply, &["id", "clip"]).unwrap_or_else(|| local_id(*local));
                p.upsert_clip(EClip { id: id.clone(), track: track.clone(), start: *start, length: (*length).max(1), kind: "midi".into(), name: name.clone() });
                if !notes.is_empty() {
                    let list = p.notes.entry(id.clone()).or_default();
                    for (l, n) in notes {
                        upsert_note(list, ENote { id: local_id(*l), position: n.position, length: n.length.max(1), key: n.key, velocity: n.velocity });
                    }
                    EProject::sort_notes(list);
                }
                if *muted {
                    p.extras.entry(id).or_default().muted = Some(true);
                }
            }
            ClipImport { local, track, start, length, path, muted } => {
                let id = created_id(reply, &["clip", "id"]).unwrap_or_else(|| local_id(*local));
                p.upsert_clip(EClip { id: id.clone(), track: track.clone(), start: *start, length: (*length).max(1), kind: "audio".into(), name: file_stem(path) });
                let x = p.extras.entry(id).or_default();
                x.source = Some(path.clone());
                if *muted {
                    x.muted = Some(true);
                }
            }
            ClipMove { clip, start, .. } => {
                if let Some(c) = p.clip_mut(clip) { c.start = *start; }
                p.sort_clips();
            }
            ClipResize { clip, length, .. } => {
                if let Some(c) = p.clip_mut(clip) { c.length = (*length).max(1); }
            }
            ClipTrim { clip, start, .. } => {
                if let Some(c) = p.clip_mut(clip) {
                    let end = c.start + c.length;
                    c.start = (*start).min(end - 1);
                    c.length = end - c.start;
                }
                p.sort_clips();
            }
            ClipDelete { clip, .. } => p.remove_clip(clip),
            ClipGain { clip, gain_db } => p.extras.entry(clip.clone()).or_insert_with(ClipExtra::default).gain_db = Some(*gain_db),
            ClipMute { clip, muted } => p.extras.entry(clip.clone()).or_insert_with(ClipExtra::default).muted = Some(*muted),
            NoteAdd { clip, notes } => {
                if p.clip(clip).is_none() {
                    return;
                }
                let ids = reply.map(note_ids).unwrap_or_default();
                let list = p.notes.entry(clip.clone()).or_default();
                for (i, (l, n)) in notes.iter().enumerate() {
                    let id = ids.get(i).cloned().filter(|_| ids.len() == notes.len()).unwrap_or_else(|| local_id(*l));
                    upsert_note(list, ENote { id, position: n.position, length: n.length.max(1), key: n.key, velocity: n.velocity });
                }
                EProject::sort_notes(list);
            }
            NoteEdit { clip, edits } => {
                if let Some(list) = p.notes.get_mut(clip) {
                    for e in edits {
                        if let Some(n) = list.iter_mut().find(|n| n.id == e.note) {
                            if let Some(v) = e.position { n.position = v; }
                            if let Some(v) = e.length { n.length = v.max(1); }
                            if let Some(v) = e.key { n.key = v; }
                            if let Some(v) = e.velocity { n.velocity = v; }
                        }
                    }
                    EProject::sort_notes(list);
                }
            }
            NoteRemove { clip, notes } => {
                if let Some(list) = p.notes.get_mut(clip) {
                    list.retain(|n| !notes.contains(&n.id));
                }
            }
        }
    }

    /// Objects this edit creates: (local number, engine id from the reply).
    pub fn created(&self, reply: &Value) -> Vec<(u32, String)> {
        use Change::*;
        match self {
            TrackAdd { local, .. } => created_id(Some(reply), &["id", "track"]).map(|id| vec![(*local, id)]).unwrap_or_default(),
            ClipAdd { local, .. } => created_id(Some(reply), &["id", "clip"]).map(|id| vec![(*local, id)]).unwrap_or_default(),
            ClipImport { local, .. } => created_id(Some(reply), &["clip", "id"]).map(|id| vec![(*local, id)]).unwrap_or_default(),
            NoteAdd { notes, .. } => {
                let ids = note_ids(reply);
                if ids.len() == notes.len() { notes.iter().map(|n| n.0).zip(ids).collect() } else { Vec::new() }
            }
            _ => Vec::new(),
        }
    }

    /// Clip facts the engine will never report back (the file an audio clip came from, its mute),
    /// to keep in the store's base once the engine accepted the edit that set them.
    pub fn extras(&self, reply: &Value) -> Option<(String, ClipExtra)> {
        use Change::*;
        match self {
            ClipImport { path, muted, .. } => created_id(Some(reply), &["clip", "id"]).map(|id| (id, ClipExtra { source: Some(path.clone()), muted: muted.then_some(true), gain_db: None })),
            ClipAdd { muted: true, .. } => created_id(Some(reply), &["id", "clip"]).map(|id| (id, ClipExtra { muted: Some(true), ..Default::default() })),
            _ => None,
        }
    }

    /// Edits that must follow once the engine has named what this one created (the notes of a
    /// new MIDI clip, the length and mute of a new clip). Takes them out of `self`.
    pub fn follow_ups(&mut self, reply: &Value) -> Vec<Change> {
        use Change::*;
        let mut out = Vec::new();
        match self {
            ClipAdd { track, notes, muted, .. } => {
                if let Some(id) = created_id(Some(reply), &["id", "clip"]) {
                    if !notes.is_empty() {
                        out.push(NoteAdd { clip: id.clone(), notes: std::mem::take(notes) });
                    }
                    if *muted {
                        out.push(ClipMute { clip: id, muted: true });
                    }
                    let _ = track;
                }
            }
            ClipImport { track, length, muted, .. } => {
                if let Some(id) = created_id(Some(reply), &["clip", "id"]) {
                    out.push(ClipResize { clip: id.clone(), track: track.clone(), length: *length });
                    if *muted {
                        out.push(ClipMute { clip: id, muted: true });
                    }
                }
            }
            _ => {}
        }
        out
    }
}

fn created_id(reply: Option<&Value>, keys: &[&str]) -> Option<String> {
    let r = reply?;
    keys.iter().find_map(|k| r[*k].as_str()).filter(|s| !s.is_empty()).map(String::from)
}

/// Note ids in a `note.add` (`id`/`note`) or `note.add_many` (`notes: [ids]`) reply.
fn note_ids(r: &Value) -> Vec<String> {
    if let Some(id) = r["id"].as_str().or(r["note"].as_str()) {
        return vec![id.to_string()];
    }
    r["notes"].as_array().into_iter().flatten().filter_map(|v| v.as_str().map(String::from).or_else(|| v["note"].as_str().map(String::from)).or_else(|| v["id"].as_str().map(String::from))).collect()
}

fn upsert_note(list: &mut Vec<ENote>, n: ENote) {
    match list.iter_mut().find(|x| x.id == n.id) {
        Some(x) => *x = n,
        None => list.push(n),
    }
}

fn file_stem(path: &str) -> String {
    std::path::Path::new(path).file_stem().map(|s| s.to_string_lossy().into_owned()).unwrap_or_default()
}
