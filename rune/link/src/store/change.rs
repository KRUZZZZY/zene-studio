//! An edit a front end asks the engine for: the command it sends, the parts of the store it
//! touches (scopes), how it shows while it is pending (its overlay effect), and, for an absolute
//! set, the key its own `project_changed` echo will carry.
//!
//! Every id here is an engine id. Objects the front end creates carry a `local` number until the
//! engine's reply names them; until then they show with the id `~<local>`.
//!
//! **Structural edits** (clip add, import, move, resize, trim, split, duplicate, delete, and the
//! journal's undo and redo) are answered with the engine's `changes` report (Q050-520,
//! [`super::report`]): the store applies it to its base and retires the overlay at the reply, with
//! no reread. Their overlay is only the optimistic picture for the frames until the reply.

use serde_json::{Value, json};

use super::Scope;
use super::model::{EChannel, EClip, EDevice, ELoop, ENote, EProject, ETrack};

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
    /// `instrument` is a plug-in name `track.add` loads (`tripleoscillator`).
    TrackAdd { local: u32, kind: String, name: String, instrument: Option<String> },
    TrackRemove { track: String },
    /// A preset file (`.xpf`) or an audio file opened in the instrument that takes it, on a new
    /// instrument track (`browser.load`, one undo step).
    PresetLoad { local: u32, path: String, name: String },
    /// A MIDI clip; its notes follow in a `NoteAdd` once the engine has named the clip.
    ClipAdd { local: u32, track: String, start: i64, length: i64, name: String, notes: Vec<(u32, NoteData)>, muted: bool },
    /// A clip made of a file (`clip.import_file`): an audio file becomes an audio clip on a sample
    /// track, a Standard MIDI File a MIDI clip on an instrument track. Without `track` the engine
    /// makes a new track of the right kind (one undo step). Its length is the file's.
    ClipImport { local: u32, track: Option<String>, start: i64, path: String, kind: String },
    /// `to`: another track of the same type (`clip.move {track}`, Q050-521: the clip keeps its id).
    ClipMove { clip: String, track: String, to: Option<String>, start: i64 },
    ClipResize { clip: String, track: String, length: i64 },
    /// Cut the head: start moves, the end stays (the source offset moves with it).
    ClipTrim { clip: String, track: String, start: i64 },
    /// `clip.split {clip, position}`: the left part keeps the id, the right part is new (`local`).
    ClipSplit { local: u32, clip: String, track: String, at: i64 },
    /// `clip.duplicate {clip, position}`: a copy on the same track (notes included), named `local`.
    ClipDuplicate { local: u32, clip: String, track: String, start: i64 },
    ClipDelete { clip: String, track: String },
    ClipRename { clip: String, name: String },
    ClipGain { clip: String, gain_db: f64 },
    ClipMute { clip: String, muted: bool },
    /// `clip.set_record` (Q050-514): an audio clip armed to take the input on the next recording pass;
    /// the take replaces the clip's audio when the transport stops. One journal step, whose undo takes
    /// the recorded audio back out of the clip (and whose redo puts it back). Sent by the recording
    /// link itself; here so a UI step can name it and its undo can reread the clip.
    ClipRecord { clip: String, track: String, record: bool },
    /// `clip.consolidate {track, start, end}` (Q050-514): the clips of a sample-track region become
    /// one clip playing a WAV file the engine writes (`out`, sent by the recording link beside it).
    /// A recorded take is kept this way, as a file, rather than only in the session's memory.
    ClipConsolidate { track: String, start: i64, end: i64 },
    NoteAdd { clip: String, notes: Vec<(u32, NoteData)> },
    NoteEdit { clip: String, edits: Vec<NoteEdit> },
    NoteRemove { clip: String, notes: Vec<String> },
    // ---- the mixer and devices (Q050-511) ----
    /// `mixer.add_channel`: a new channel, named `local` until the engine answers.
    ChannelAdd { local: u32 },
    /// `mixer.remove_channel` (the engine refuses the master; its tracks go to the master).
    ChannelRemove { channel: String },
    /// `track.set_mixer_channel`: the track feeds `channel` (the master is a channel too).
    TrackChannel { track: String, channel: String },
    /// A channel of its own for a track: `mixer.add_channel`, then (a follow-up once the engine has
    /// named it) `track.set_mixer_channel`. Two engine undo steps, one UI step.
    OwnChannel { local: u32, track: String },
    /// `plugin.load {target, device}`: `device` is the catalogue's `dev-<n>`; `name` shows until
    /// the reply names the instance (`local`).
    PluginLoad { local: u32, target: String, device: String, name: String },
    PluginUnload { target: String, plugin: String },
    PluginBypass { target: String, plugin: String, bypass: bool },
    /// `plugin.move`: to slot `position` (0 first) of its own chain.
    PluginMove { target: String, plugin: String, position: usize },
    /// `plugin.param_set` by index, in the engine's own range (it refuses a value outside it).
    ParamSet { target: String, plugin: String, index: i64, value: f64 },
    /// The engine's journal. `hints`: the edits the front end expects the step to unwind or replay
    /// (what it sent for that step), so the store knows what to reread beyond the clips the reply's
    /// `changes` report already states; empty means unknown (a full resync follows).
    Undo { hints: Vec<Change> },
    Redo { hints: Vec<Change> },
    /// Any engine command a front end builds whole and sends as an edit, with no optimistic picture
    /// (the engine computes the result): the one generic store edit of wave 1 (W2's arrangement
    /// edits, W4's note transforms, harmony and launcher cells). `report`: the engine answers with a
    /// `changes` report, applied from the reply. Otherwise its `scopes` are reread at the reply and
    /// the reply is kept for the front end (`take_command_replies`); commands whose state the store
    /// does not hold have no scopes (their front end rereads its own views on the event). A command
    /// the store did not send (the generic form's, on a connection of its own) is reconciled by
    /// `ProjectStore::reconcile_command` from the events' table (`events::classify`).
    Op { cmd: &'static str, args: Value, report: bool, scopes: Vec<Scope> },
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
            PresetLoad { path, .. } => ("browser.load", json!({"path": path})),
            ClipAdd { track, start, length, name, .. } => ("clip.add", json!({"track": track, "position": start, "length": (*length).max(1), "name": name})),
            ClipImport { track, start, path, .. } => {
                let mut a = json!({"path": path, "position": start, "loop_mode": "keep_unstretched"});
                if let Some(t) = track {
                    a["track"] = json!(t);
                }
                ("clip.import_file", a)
            }
            ClipMove { clip, start, to, .. } => match to {
                Some(t) => ("clip.move", json!({"clip": clip, "position": start, "track": t})),
                None => ("clip.move", json!({"clip": clip, "position": start})),
            },
            ClipResize { clip, length, .. } => ("clip.resize", json!({"clip": clip, "length": (*length).max(1)})),
            ClipTrim { clip, start, .. } => ("clip.trim", json!({"clip": clip, "start": start})),
            ClipSplit { clip, at, .. } => ("clip.split", json!({"clip": clip, "position": at})),
            ClipDuplicate { clip, start, .. } => ("clip.duplicate", json!({"clip": clip, "position": start})),
            ClipDelete { clip, .. } => ("clip.delete", json!({"clip": clip})),
            ClipRename { clip, name } => ("clip.rename", json!({"clip": clip, "name": name})),
            ClipGain { clip, gain_db } => ("clip.set_gain", json!({"clip": clip, "gain_db": gain_db})),
            ClipMute { clip, muted } => ("clip.set_mute", json!({"clip": clip, "muted": muted})),
            ClipRecord { clip, record, .. } => ("clip.set_record", json!({"clip": clip, "record": record})),
            ClipConsolidate { track, start, end } => ("clip.consolidate", json!({"track": track, "start": start, "end": end})),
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
            ChannelAdd { .. } | OwnChannel { .. } => ("mixer.add_channel", json!({})),
            ChannelRemove { channel } => ("mixer.remove_channel", json!({"channel": channel})),
            TrackChannel { track, channel } => ("track.set_mixer_channel", json!({"track": track, "channel": channel})),
            PluginLoad { target, device, .. } => ("plugin.load", json!({"target": target, "device": device})),
            PluginUnload { target, plugin } => ("plugin.unload", json!({"target": target, "plugin": plugin})),
            PluginBypass { target, plugin, bypass } => ("plugin.bypass", json!({"target": target, "plugin": plugin, "bypass": bypass})),
            PluginMove { target, plugin, position } => ("plugin.move", json!({"target": target, "plugin": plugin, "position": position})),
            ParamSet { target, plugin, index, value } => ("plugin.param_set", json!({"target": target, "plugin": plugin, "index": index, "value": value})),
            Undo { .. } => ("control.undo", json!({})),
            Redo { .. } => ("control.redo", json!({})),
            Op { cmd, args, .. } => (*cmd, args.clone()),
        }
    }

    /// A note edit: applied from its reply, with no reread (`ProjectStore::note_reply`).
    pub fn is_note(&self) -> bool {
        matches!(self, Change::NoteAdd { .. } | Change::NoteEdit { .. } | Change::NoteRemove { .. })
    }

    /// Answered with a `changes` report (Q050-520): applied from the reply, never reread.
    pub fn structural(&self) -> bool {
        use Change::*;
        matches!(self, ClipAdd { .. } | ClipImport { .. } | ClipMove { .. } | ClipResize { .. } | ClipTrim { .. } | ClipSplit { .. } | ClipDuplicate { .. } | ClipDelete { .. } | Undo { .. } | Redo { .. } | Op { report: true, .. })
    }

    /// The parts of the store a reread must cover before this edit's overlay can retire. A
    /// structural edit names them too: they are reread only when its reply carries no report.
    pub fn scopes(&self) -> Vec<Scope> {
        use Change::*;
        match self {
            Tempo { .. } => vec![Scope::Transport],
            Loop { .. } => vec![Scope::Loop],
            TrackName { .. } | TrackMute { .. } | TrackSolo { .. } | TrackRemove { .. } => vec![Scope::Tracks],
            TrackAdd { .. } | PresetLoad { .. } => vec![Scope::Tracks, Scope::Mixer],
            // Channel solo rewrites other channels' mutes (measured): the whole mixer is reread.
            ChannelName { .. } | ChannelVolume { .. } | ChannelPan { .. } | ChannelMute { .. } | ChannelSolo { .. } | ChannelAdd { .. } => vec![Scope::Mixer],
            ChannelRemove { .. } | TrackChannel { .. } | OwnChannel { .. } => vec![Scope::Tracks, Scope::Mixer],
            PluginLoad { target, .. } | PluginUnload { target, .. } | PluginBypass { target, .. } | PluginMove { target, .. } | ParamSet { target, .. } => vec![Scope::Devices(Some(target.clone()))],
            ClipImport { track: None, .. } => vec![Scope::Tracks, Scope::Mixer],
            ClipImport { track: Some(track), .. } => vec![Scope::Clips(track.clone())],
            ClipMove { track, to: Some(to), .. } if to != track => vec![Scope::Clips(track.clone()), Scope::Clips(to.clone())],
            ClipAdd { track, .. } | ClipMove { track, .. } | ClipResize { track, .. } | ClipTrim { track, .. } | ClipSplit { track, .. } | ClipDuplicate { track, .. } | ClipDelete { track, .. } => vec![Scope::Clips(track.clone())],
            // Answered with the applied value: the reply is all anyone needs; the overlay folds on it.
            ClipGain { .. } | ClipMute { .. } | ClipRename { .. } => Vec::new(),
            // The take's audio is not in any list the store reads: the clip's track is reread.
            ClipRecord { track, .. } | ClipConsolidate { track, .. } => vec![Scope::Clips(track.clone())],
            NoteAdd { clip, .. } | NoteEdit { clip, .. } | NoteRemove { clip, .. } => vec![Scope::Notes(clip.clone())],
            // What an undo or redo touched beyond its report is decided at its reply (`after_journal`).
            Undo { .. } | Redo { .. } => Vec::new(),
            Op { scopes, .. } => scopes.clone(),
        }
    }

    /// What its own `project_changed` event will look like: (command, the argument that tells it
    /// apart). The store skips the report of an event it already applied from the reply.
    pub fn event_key(&self) -> (&'static str, String) {
        use Change::*;
        let (cmd, args) = self.command();
        let key = match self {
            ClipImport { path, .. } => path.clone(),
            ClipAdd { track, start, .. } => format!("{track}@{start}"),
            Undo { .. } | Redo { .. } => String::new(),
            _ => args["clip"].as_str().or(args["track"].as_str()).unwrap_or("").to_string(),
        };
        (cmd, key)
    }

    /// A clip this edit creates, described before the engine says more: (kind, name). Used for
    /// ids its report names as created, so no `clip.get_state` is needed for them.
    pub fn describe_created(&self, p: &EProject, id: &str, reply: &Value) -> Option<(String, String)> {
        use Change::*;
        let mine = |keys: &[&str]| keys.iter().any(|k| reply[*k].as_str() == Some(id));
        match self {
            ClipAdd { name, .. } if mine(&["id", "clip"]) => Some(("midi".into(), name.clone())),
            ClipSplit { clip, .. } if mine(&["right"]) => p.clip(clip).map(|c| (c.kind.clone(), c.name.clone())),
            ClipDuplicate { clip, .. } if mine(&["clip", "id"]) => p.clip(clip).map(|c| (c.kind.clone(), c.name.clone())),
            _ => None,
        }
    }

    /// Whether a modified MIDI clip's notes may have changed (a split or trim cuts them; a move or
    /// resize keeps them; an undo or redo may do anything).
    pub fn cuts_content(&self) -> bool {
        matches!(self, Change::ClipSplit { .. } | Change::ClipTrim { .. } | Change::Undo { .. } | Change::Redo { .. } | Change::Op { report: true, .. })
    }

    /// For absolute sets: the (command, target) its event will carry.
    pub fn echo(&self) -> Option<Echo> {
        use Change::*;
        let e = |cmd: &'static str, target: &str| Some(Echo { cmd, target: target.to_string() });
        match self {
            Tempo { .. } => e("transport.set_tempo", ""),
            Loop { .. } => e("transport.loop_set", ""),
            TrackName { track, .. } => e("track.rename", track),
            ChannelName { channel, .. } => e("mixer.rename_channel", channel),
            ChannelVolume { channel, .. } => e("mixer.set_volume", channel),
            ChannelPan { channel, .. } => e("mixer.set_pan", channel),
            ClipMute { clip, .. } => e("clip.set_mute", clip),
            ClipRename { clip, .. } => e("clip.rename", clip),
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
                if let Some(t) = p.track_mut(track) {
                    t.muted = *muted || t.muted_by_solo;
                    if t.muted_own.is_some() { t.muted_own = Some(*muted); }
                }
            }
            TrackSolo { track, soloed } => {
                // The engine's track solo is exclusive and answers every track's mute and solo
                // (`tracks`); until then the picture is the exclusive one.
                let listed = reply.and_then(|r| r["tracks"].as_array()).cloned().unwrap_or_default();
                if listed.is_empty() {
                    for t in p.tracks.iter_mut() {
                        if &t.id == track {
                            t.soloed = *soloed;
                        } else if *soloed && t.soloed {
                            t.soloed = false;
                        }
                    }
                } else {
                    for e in &listed {
                        let Some(t) = e["id"].as_str().and_then(|id| p.track_mut(id)) else { continue };
                        t.soloed = e["soloed"].as_bool().unwrap_or(t.soloed);
                        t.muted = e["muted"].as_bool().unwrap_or(t.muted);
                    }
                }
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
                    p.tracks.push(ETrack { id, name: name.clone(), kind: kind.clone(), channel, muted: false, soloed: false, instrument: instrument.clone().unwrap_or_default(), index, ..Default::default() });
                }
            }
            PresetLoad { local, name, .. } => {
                let id = created_id(reply, &["track", "id"]).unwrap_or_else(|| local_id(*local));
                if p.track(&id).is_none() {
                    let index = p.tracks.iter().map(|t| t.index + 1).max().unwrap_or(0);
                    p.tracks.push(ETrack { id, name: name.clone(), kind: "instrument".into(), channel: None, muted: false, soloed: false, instrument: String::new(), index, ..Default::default() });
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
                    p.clip_states.entry(id).or_default().muted = true;
                }
            }
            ClipImport { local, track, start, path, kind } => {
                // Until the engine answers, the clip shows on its track as a one-bar placeholder.
                if let Some(track) = track {
                    let id = created_id(reply, &["clip", "id"]).unwrap_or_else(|| local_id(*local));
                    let length = reply.and_then(|r| r["length"].as_i64()).unwrap_or(4 * super::model::ENGINE_TPB);
                    p.upsert_clip(EClip { id, track: track.clone(), start: *start, length: length.max(1), kind: kind.clone(), name: file_stem(path) });
                }
            }
            ClipMove { clip, start, to, .. } => {
                if let Some(c) = p.clip_mut(clip) {
                    c.start = *start;
                    if let Some(t) = to { c.track = t.clone(); }
                }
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
            ClipSplit { local, clip, at, .. } => {
                let Some(c) = p.clip(clip).filter(|c| c.start < *at && *at < c.start + c.length).cloned() else { return };
                let right = created_id(reply, &["right"]).unwrap_or_else(|| local_id(*local));
                if let Some(h) = p.clip_mut(clip) { h.length = at - c.start; }
                p.upsert_clip(EClip { id: right, start: *at, length: c.start + c.length - at, ..c });
            }
            ClipDuplicate { local, clip, start, .. } => {
                let Some(c) = p.clip(clip).cloned() else { return };
                let id = created_id(reply, &["clip", "id"]).unwrap_or_else(|| local_id(*local));
                p.upsert_clip(EClip { id, start: *start, ..c });
            }
            ClipDelete { clip, .. } => p.remove_clip(clip),
            ClipRename { clip, name } => {
                if let Some(c) = p.clip_mut(clip) { c.name = reply.and_then(|r| r["name"].as_str()).unwrap_or(name).to_string(); }
            }
            ClipGain { clip, gain_db } => p.clip_states.entry(clip.clone()).or_default().gain_db = num("gain_db").unwrap_or(*gain_db),
            ClipMute { clip, muted } => p.clip_states.entry(clip.clone()).or_default().muted = reply.and_then(|r| r["muted"].as_bool()).unwrap_or(*muted),
            // Nothing the store models changes until the take lands (when the transport stops).
            ClipRecord { .. } | ClipConsolidate { .. } => {}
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
            ChannelAdd { local } => {
                let id = created_id(reply, &["channel"]).unwrap_or_else(|| local_id(*local));
                add_channel(p, id);
            }
            OwnChannel { local, track } => {
                let id = created_id(reply, &["channel"]).unwrap_or_else(|| local_id(*local));
                add_channel(p, id.clone());
                if let Some(t) = p.track_mut(track) { t.channel = Some(id); }
            }
            ChannelRemove { channel } => {
                let master = p.channels.iter().find(|c| c.is_master).map(|c| c.id.clone());
                p.channels.retain(|c| &c.id != channel);
                for t in p.tracks.iter_mut().filter(|t| t.channel.as_deref() == Some(channel.as_str())) {
                    t.channel = master.clone();
                }
                p.chains.remove(channel);
            }
            TrackChannel { track, channel } => {
                if let Some(t) = p.track_mut(track) { t.channel = Some(channel.clone()); }
            }
            PluginLoad { local, target, device, name } => {
                let id = created_id(reply, &["id"]).unwrap_or_else(|| local_id(*local));
                let chain = p.chains.entry(target.clone()).or_default();
                if !chain.iter().any(|d| d.id == id) {
                    let name = reply.and_then(|r| r["display_name"].as_str()).unwrap_or(name).to_string();
                    let plugin = reply.and_then(|r| r["plugin"].as_str()).unwrap_or(device).to_string();
                    let at = reply.and_then(|r| r["index"].as_f64()).map_or(chain.len(), |i| (i as usize).min(chain.len()));
                    chain.insert(at, EDevice { id, plugin, name, enabled: true, params: Vec::new() });
                }
            }
            PluginUnload { target, plugin } => {
                if let Some(c) = p.chains.get_mut(target) { c.retain(|d| &d.id != plugin); }
            }
            PluginBypass { target, plugin, bypass } => {
                let enabled = reply.and_then(|r| r["enabled"].as_bool()).unwrap_or(!*bypass);
                if let Some(d) = p.chains.get_mut(target).and_then(|c| c.iter_mut().find(|d| &d.id == plugin)) { d.enabled = enabled; }
            }
            PluginMove { target, plugin, position } => {
                if let Some(c) = p.chains.get_mut(target) {
                    if let Some(i) = c.iter().position(|d| &d.id == plugin) {
                        let d = c.remove(i);
                        let at = (*position).min(c.len());
                        c.insert(at, d);
                    }
                }
            }
            ParamSet { target, plugin, index, value } => {
                let v = reply.and_then(|r| r["parameter"]["value"].as_f64()).unwrap_or(*value);
                let device = if plugin == "inst" { p.instruments.get_mut(target) } else { p.chains.get_mut(target).and_then(|c| c.iter_mut().find(|d| &d.id == plugin)) };
                if let Some(x) = device.and_then(|d| d.params.iter_mut().find(|x| x.index == *index)) { x.value = v; }
            }
            Undo { .. } | Redo { .. } | Op { .. } => {}
        }
    }

    /// Objects this edit creates: (local number, engine id from the reply).
    pub fn created(&self, reply: &Value) -> Vec<(u32, String)> {
        use Change::*;
        let one = |local: u32, keys: &[&str]| created_id(Some(reply), keys).map(|id| vec![(local, id)]).unwrap_or_default();
        match self {
            TrackAdd { local, .. } => one(*local, &["id", "track"]),
            PresetLoad { local, .. } => one(*local, &["track", "id"]),
            ClipAdd { local, .. } => one(*local, &["id", "clip"]),
            ClipImport { local, .. } => one(*local, &["clip", "id"]),
            ClipSplit { local, .. } => one(*local, &["right"]),
            ClipDuplicate { local, .. } => one(*local, &["clip", "id"]),
            ChannelAdd { local } | OwnChannel { local, .. } => one(*local, &["channel"]),
            PluginLoad { local, .. } => one(*local, &["id"]),
            NoteAdd { notes, .. } => {
                let ids = note_ids(reply);
                if ids.len() == notes.len() { notes.iter().map(|n| n.0).zip(ids).collect() } else { Vec::new() }
            }
            _ => Vec::new(),
        }
    }

    /// Edits that must follow once the engine has named what this one created (the notes of a
    /// new MIDI clip, its mute). Takes them out of `self`.
    pub fn follow_ups(&mut self, reply: &Value) -> Vec<Change> {
        let mut out = Vec::new();
        if let Change::OwnChannel { track, .. } = self {
            if let Some(ch) = created_id(Some(reply), &["channel"]) {
                out.push(Change::TrackChannel { track: track.clone(), channel: ch });
            }
        }
        if let Change::ClipAdd { notes, muted, .. } = self {
            if let Some(id) = created_id(Some(reply), &["id", "clip"]) {
                if !notes.is_empty() {
                    out.push(Change::NoteAdd { clip: id.clone(), notes: std::mem::take(notes) });
                }
                if *muted {
                    out.push(Change::ClipMute { clip: id, muted: true });
                }
            }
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

/// A channel the engine has just made (or will make): after the others, before nothing.
fn add_channel(p: &mut EProject, id: String) {
    if p.channel(&id).is_some() {
        return;
    }
    let master = p.channels.iter().find(|c| c.is_master).map(|c| c.id.clone());
    let index = p.channels.iter().map(|c| c.index + 1).max().unwrap_or(0);
    let n = p.channels.iter().filter(|c| !c.is_master).count() + 1;
    p.channels.push(EChannel { id, name: format!("Channel {n}"), index, volume: 1.0, sends: master.iter().cloned().collect(), ..Default::default() });
}
