//! The engine's project as the engine describes it: engine ids (`trk-9`, `ch-1`, `clip-14`,
//! `note-16`), engine ticks (48 per beat) and linear gain. A front end converts at its view edge.
//!
//! Replies are read defensively: a missing field reads as a default, a reply of the wrong shape
//! is an `Err` the store counts as malformed (and keeps what it had).

use std::collections::HashMap;
use std::time::Duration;

use serde_json::{Value, json};

use crate::conn::Connection;

/// The engine's tick resolution: ticks per quarter-note beat.
pub const ENGINE_TPB: i64 = 48;
/// `clip.list` page size the store asks for: the engine's maximum (its default is 500). The
/// command has no offset, so a track with more clips than this cannot be read completely (an
/// engine gap; the store counts such reads as truncated).
pub const CLIP_LIST_LIMIT: i64 = 10_000;

#[derive(Clone, Debug, Default, PartialEq)]
pub struct ETrack {
    pub id: String,
    pub name: String,
    /// The engine's `type`: `instrument`, `sample`, `pattern`, `automation`, or another it adds later.
    pub kind: String,
    /// The mixer channel it feeds; `None` for types without one (pattern, automation).
    pub channel: Option<String>,
    /// The engine's effective mute: the track's own mute, or another track's solo silencing it.
    pub muted: bool,
    pub soloed: bool,
    pub instrument: String,
    pub index: i64,
    /// Muted because another track is soloed (the engine's `muted_by_solo`, Q050-511).
    pub muted_by_solo: bool,
    /// The track's own mute, apart from any solo (`muted_own`); `None` from an engine that does not
    /// report it (then `muted` is all there is).
    pub muted_own: Option<bool>,
    /// W2: the arranger's view flags and the header's look, as `track.overview` reports them: hidden
    /// (`visible: false`; it still plays), the folder it is in (`trk-<n>`, empty at the root), its
    /// colour (`#rrggbb`, empty for none) and icon name.
    pub hidden: bool,
    pub folder: String,
    pub color: String,
    pub icon: String,
}

impl ETrack {
    /// The user's own mute: what a mute button shows (a track silenced by another's solo is not
    /// "muted" by its own button).
    pub fn own_mute(&self) -> bool {
        self.muted_own.unwrap_or(self.muted && !self.muted_by_solo)
    }
}

/// One send of a channel (`mixer.get_state`'s `sends`): where, how much, before or after the fader.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct ESend {
    pub to: String,
    pub amount: f64,
    pub pre_fader: bool,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct EChannel {
    pub id: String,
    pub name: String,
    pub index: i64,
    pub is_master: bool,
    pub is_bus: bool,
    /// Linear gain, 0..2.
    pub volume: f64,
    /// -1..1.
    pub pan: f64,
    pub muted: bool,
    pub soloed: bool,
    /// Send targets (channel ids), in the engine's order.
    pub sends: Vec<String>,
    /// The same sends with their amounts and taps.
    pub routes: Vec<ESend>,
}

/// One parameter of a device (`dsp.get_state`), in the engine's own range.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct EParam {
    pub index: i64,
    pub name: String,
    pub value: f64,
    pub min: f64,
    pub max: f64,
    pub step: f64,
    /// `number`, `boolean`, `enum`, ...
    pub kind: String,
    pub read_only: bool,
}

/// A device instance in a chain (`dsp.get_state`): `fx-<n>`, its plug-in and whether it processes.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct EDevice {
    pub id: String,
    /// The plug-in's key (`amplifier`).
    pub plugin: String,
    /// Its readable name (`Amplifier`).
    pub name: String,
    /// Not bypassed.
    pub enabled: bool,
    pub params: Vec<EParam>,
}

#[derive(Clone, Debug, PartialEq)]
pub struct EClip {
    pub id: String,
    pub track: String,
    /// Engine ticks.
    pub start: i64,
    pub length: i64,
    /// `midi`, `audio`, or another kind the engine reports.
    pub kind: String,
    pub name: String,
}

#[derive(Clone, Debug, PartialEq)]
pub struct ENote {
    pub id: String,
    /// Engine ticks from the clip's start.
    pub position: i64,
    pub length: i64,
    pub key: i64,
    /// 0..200, 100 the default.
    pub velocity: i64,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct ETransport {
    pub tempo: f64,
    pub playing: bool,
    pub position: i64,
}

/// The arrangement loop (`transport.loop_get`): `[start, end)` in engine ticks, and whether the
/// transport plays round it. `known` is false until the engine answered (an engine without
/// `transport.loop_get` never does, and the front end says so instead of drawing a made-up loop).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct ELoop {
    pub enabled: bool,
    pub start: i64,
    pub end: i64,
    pub known: bool,
}

/// What `clip.list` leaves out of a clip (Q050-521's `clip.get_state`; `arrangement.get_state` carries
/// the same entry for every clip in one read): its mute, gain, source offset and, for an audio clip,
/// its file. `known` is false until one of those reads (or a reply that states the field) answered.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct EClipState {
    pub muted: bool,
    pub gain_db: f64,
    /// Engine ticks into the source (`changes` states' `start_offset`, `clip.get_state`'s `offset`).
    pub offset: i64,
    /// The audio file (absolute); `None` for a MIDI clip or audio held in the project.
    pub path: Option<String>,
    pub known: bool,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct EProject {
    pub file: Option<String>,
    pub transport: ETransport,
    pub loop_region: ELoop,
    /// In the engine's order.
    pub tracks: Vec<ETrack>,
    /// In the engine's order.
    pub channels: Vec<EChannel>,
    /// Ordered by track id, start, then id.
    pub clips: Vec<EClip>,
    /// Per clip id, ordered by position, key, then id.
    pub notes: HashMap<String, Vec<ENote>>,
    /// Per clip id: what `clip.list` does not report.
    pub clip_states: HashMap<String, EClipState>,
    /// Device chains by target (a track `trk-<n>` or a mixer channel `ch-<n>`), in chain order. A
    /// target that is not here has no devices; `chains_known` is false until the first read.
    pub chains: HashMap<String, Vec<EDevice>>,
    pub chains_known: bool,
    /// Each instrument track's instrument (`dsp.get_state`'s `instrument`, id `inst`) with its
    /// parameters (Q050-515), read with the chains. A track that is not here has none (or it has not
    /// been read yet).
    pub instruments: HashMap<String, EDevice>,
}

impl EProject {
    pub fn track(&self, id: &str) -> Option<&ETrack> {
        self.tracks.iter().find(|t| t.id == id)
    }
    pub fn track_mut(&mut self, id: &str) -> Option<&mut ETrack> {
        self.tracks.iter_mut().find(|t| t.id == id)
    }
    pub fn channel(&self, id: &str) -> Option<&EChannel> {
        self.channels.iter().find(|c| c.id == id)
    }
    pub fn channel_mut(&mut self, id: &str) -> Option<&mut EChannel> {
        self.channels.iter_mut().find(|c| c.id == id)
    }
    pub fn clip(&self, id: &str) -> Option<&EClip> {
        self.clips.iter().find(|c| c.id == id)
    }
    pub fn clip_mut(&mut self, id: &str) -> Option<&mut EClip> {
        self.clips.iter_mut().find(|c| c.id == id)
    }
    pub fn notes_of(&self, clip: &str) -> &[ENote] {
        self.notes.get(clip).map_or(&[], |v| v.as_slice())
    }
    pub fn note_count(&self) -> usize {
        self.notes.values().map(Vec::len).sum()
    }
    pub fn clips_of<'a>(&'a self, track: &'a str) -> impl Iterator<Item = &'a EClip> + 'a {
        self.clips.iter().filter(move |c| c.track == track)
    }

    /// Replace every clip of `track` with `clips`; notes of clips that are gone are dropped.
    /// Returns the ids that are new.
    pub fn set_clips_of(&mut self, track: &str, clips: Vec<EClip>) -> Vec<String> {
        let old: Vec<String> = self.clips_of(track).map(|c| c.id.clone()).collect();
        let new_ids: Vec<String> = clips.iter().map(|c| c.id.clone()).collect();
        for gone in old.iter().filter(|id| !new_ids.contains(id)) {
            self.notes.remove(gone);
            self.clip_states.remove(gone);
        }
        self.clips.retain(|c| c.track != track);
        self.clips.extend(clips);
        self.sort_clips();
        new_ids.into_iter().filter(|id| !old.contains(id)).collect()
    }

    /// Replace the track list; clips (and their notes) of tracks that are gone are dropped.
    /// Returns the ids that are new.
    pub fn set_tracks(&mut self, tracks: Vec<ETrack>) -> Vec<String> {
        let old: Vec<String> = self.tracks.iter().map(|t| t.id.clone()).collect();
        let keep: Vec<String> = tracks.iter().map(|t| t.id.clone()).collect();
        let gone: Vec<String> = self.clips.iter().filter(|c| !keep.contains(&c.track)).map(|c| c.id.clone()).collect();
        for id in &gone {
            self.notes.remove(id);
            self.clip_states.remove(id);
        }
        self.clips.retain(|c| keep.contains(&c.track));
        self.tracks = tracks;
        keep.into_iter().filter(|id| !old.contains(id)).collect()
    }

    pub fn upsert_clip(&mut self, clip: EClip) {
        match self.clip_mut(&clip.id) {
            Some(c) => *c = clip,
            None => self.clips.push(clip),
        }
        self.sort_clips();
    }

    pub fn remove_clip(&mut self, id: &str) {
        self.clips.retain(|c| c.id != id);
        self.notes.remove(id);
        self.clip_states.remove(id);
    }

    pub fn sort_clips(&mut self) {
        self.clips.sort_by(|a, b| (&a.track, a.start, id_order(&a.id)).cmp(&(&b.track, b.start, id_order(&b.id))));
    }

    pub fn sort_notes(notes: &mut [ENote]) {
        notes.sort_by(|a, b| (a.position, a.key, id_order(&a.id)).cmp(&(b.position, b.key, id_order(&b.id))));
    }

    /// Read the whole project with blocking calls (tests, `reconcile`, diagnostics; never the UI frame).
    pub fn read_blocking(conn: &Connection, timeout: Duration) -> Result<EProject, String> {
        let call = |cmd: &str, args: Value| conn.call(cmd, args, timeout).map_err(|e| format!("{cmd}: {e}"));
        let mut p = EProject { file: parse_file(&call("project.get_state", json!({}))?), ..Default::default() };
        p.transport = parse_transport(&call("transport.get_state", json!({}))?)?;
        // An engine without the loop commands (before Q050-521) still reads.
        p.loop_region = call("transport.loop_get", json!({})).ok().and_then(|v| parse_loop(&v).ok()).unwrap_or_default();
        p.tracks = parse_tracks(&call("track.overview", json!({}))?)?;
        p.channels = parse_channels(&call("mixer.get_state", json!({}))?)?;
        for t in p.tracks.clone() {
            let clips = parse_clips(&t.id, &call("clip.list", json!({"track": t.id, "limit": CLIP_LIST_LIMIT}))?)?;
            for c in clips.iter().filter(|c| c.kind == "midi") {
                let notes = parse_notes(&call("note.list", json!({"clip": c.id}))?)?;
                p.notes.insert(c.id.clone(), notes);
            }
            p.set_clips_of(&t.id, clips);
        }
        Ok(p)
    }
}

/// Order ids by their number where they have one (`clip-9` before `clip-10`), then by text.
pub fn id_order(id: &str) -> (u64, &str) {
    (id_number(id).map_or(u64::MAX, u64::from), id)
}

/// The number at the end of an engine id (`trk-9` -> 9); `None` if it has none.
pub fn id_number(id: &str) -> Option<u32> {
    id.rsplit('-').next().and_then(|n| n.parse().ok())
}

fn s(v: &Value, k: &str) -> String {
    v[k].as_str().unwrap_or("").to_string()
}

fn array<'a>(v: &'a Value, key: &str, what: &str) -> Result<&'a Vec<Value>, String> {
    v[key].as_array().ok_or_else(|| format!("{what}: the reply has no '{key}' list: {}", crate::proto::clip(&v.to_string())))
}

pub fn parse_file(v: &Value) -> Option<String> {
    v["file"].as_str().filter(|f| !f.is_empty()).map(String::from)
}

pub fn parse_transport(v: &Value) -> Result<ETransport, String> {
    if !v.is_object() {
        return Err(format!("transport.get_state: not an object: {v}"));
    }
    Ok(ETransport { tempo: v["tempo"].as_f64().unwrap_or(120.0), playing: v["playing"].as_bool().unwrap_or(false), position: v["position_ticks"].as_i64().unwrap_or(0) })
}

pub fn parse_loop(v: &Value) -> Result<ELoop, String> {
    let (Some(start), Some(end)) = (v["start_ticks"].as_i64(), v["end_ticks"].as_i64()) else {
        return Err(format!("transport.loop_get: no start_ticks/end_ticks: {v}"));
    };
    Ok(ELoop { enabled: v["enabled"].as_bool().unwrap_or(false), start, end, known: true })
}

pub fn parse_tracks(v: &Value) -> Result<Vec<ETrack>, String> {
    let mut out = Vec::new();
    for (i, t) in array(v, "tracks", "track.overview")?.iter().enumerate() {
        let id = s(t, "id");
        if id.is_empty() {
            return Err(format!("track.overview: a track without an id: {t}"));
        }
        out.push(ETrack {
            id,
            name: s(t, "name"),
            kind: s(t, "type"),
            channel: t["channel"].as_str().filter(|c| !c.is_empty()).map(String::from),
            muted: t["muted"].as_bool().unwrap_or(false),
            soloed: t["soloed"].as_bool().unwrap_or(false),
            instrument: s(t, "instrument"),
            index: t["index"].as_i64().unwrap_or(i as i64),
            muted_by_solo: t["muted_by_solo"].as_bool().unwrap_or(false),
            muted_own: t["muted_own"].as_bool(),
            hidden: t["visible"].as_bool() == Some(false),
            folder: s(t, "folder"),
            color: s(t, "color"),
            icon: s(t, "icon"),
        });
    }
    out.sort_by_key(|t| t.index);
    Ok(out)
}

pub fn parse_channels(v: &Value) -> Result<Vec<EChannel>, String> {
    let mut out = Vec::new();
    for (i, c) in array(v, "channels", "mixer.get_state")?.iter().enumerate() {
        let id = s(c, "id");
        if id.is_empty() {
            return Err(format!("mixer.get_state: a channel without an id: {c}"));
        }
        out.push(EChannel {
            id,
            name: s(c, "name"),
            index: c["index"].as_i64().unwrap_or(i as i64),
            is_master: c["is_master"].as_bool().unwrap_or(false),
            is_bus: c["is_bus"].as_bool().unwrap_or(false),
            volume: c["volume"].as_f64().unwrap_or(1.0),
            pan: c["pan"].as_f64().unwrap_or(0.0),
            muted: c["muted"].as_bool().unwrap_or(false),
            soloed: c["soloed"].as_bool().unwrap_or(false),
            sends: c["sends"].as_array().into_iter().flatten().filter_map(|s| s["to"].as_str().map(String::from)).collect(),
            routes: c["sends"].as_array().into_iter().flatten().filter_map(|s| Some(ESend { to: s["to"].as_str()?.to_string(), amount: s["amount"].as_f64().unwrap_or(1.0), pre_fader: s["pre_fader"].as_bool().unwrap_or(false) })).collect(),
        });
    }
    out.sort_by_key(|c| c.index);
    Ok(out)
}

/// `dsp.get_state`'s chains: (target, devices in chain order). An instrument's own entry (`inst`) is
/// not a device of the chain and is left out.
pub fn parse_chains(v: &Value) -> Result<Vec<(String, Vec<EDevice>)>, String> {
    let mut out = Vec::new();
    for c in array(v, "chains", "dsp.get_state")? {
        let target = c["id"].as_str().or(c["target"].as_str()).unwrap_or("").to_string();
        if target.is_empty() {
            return Err(format!("dsp.get_state: a chain without a target: {}", crate::proto::clip(&c.to_string())));
        }
        let mut devices: Vec<(i64, EDevice)> = Vec::new();
        for (i, d) in c["devices"].as_array().into_iter().flatten().enumerate() {
            let Some(id) = d["id"].as_str().filter(|x| !x.is_empty()) else { continue };
            let params = d["parameters"].as_array().into_iter().flatten().map(|p| EParam {
                index: p["index"].as_i64().unwrap_or(0),
                name: s(p, "name"),
                value: p["value"].as_f64().unwrap_or(0.0),
                min: p["min"].as_f64().unwrap_or(0.0),
                max: p["max"].as_f64().unwrap_or(1.0),
                step: p["step"].as_f64().unwrap_or(0.0),
                kind: s(p, "type"),
                read_only: p["read_only"].as_bool().unwrap_or(false),
            }).collect();
            let name = d["display_name"].as_str().filter(|n| !n.is_empty()).unwrap_or(d["plugin"].as_str().unwrap_or(id)).to_string();
            devices.push((d["index"].as_i64().unwrap_or(i as i64), EDevice { id: id.to_string(), plugin: s(d, "plugin"), name, enabled: d["enabled"].as_bool().unwrap_or(true), params }));
        }
        devices.sort_by_key(|d| d.0);
        out.push((target, devices.into_iter().map(|d| d.1).collect()));
    }
    Ok(out)
}

/// `dsp.get_state`'s instruments (Q050-515): (track, its instrument) for every chain the reply covers,
/// `None` for a track that carries none. The instrument is not a device of the chain; its id is
/// `inst` (what `plugin.param_set` and `plugin.editor_open` take).
pub fn parse_instruments(v: &Value) -> Vec<(String, Option<EDevice>)> {
    v["chains"].as_array().into_iter().flatten().filter_map(|c| {
        let target = c["id"].as_str().or(c["target"].as_str()).filter(|t| !t.is_empty())?.to_string();
        let i = &c["instrument"];
        let device = i.is_object().then(|| EDevice {
            id: i["id"].as_str().unwrap_or("inst").to_string(),
            plugin: s(i, "plugin"),
            name: i["display_name"].as_str().filter(|n| !n.is_empty()).unwrap_or(i["plugin"].as_str().unwrap_or("instrument")).to_string(),
            enabled: true,
            params: params_of(i),
        });
        Some((target, device))
    }).collect()
}

fn params_of(d: &Value) -> Vec<EParam> {
    d["parameters"].as_array().into_iter().flatten().map(|p| EParam {
        index: p["index"].as_i64().unwrap_or(0),
        name: s(p, "name"),
        value: p["value"].as_f64().unwrap_or(0.0),
        min: p["min"].as_f64().unwrap_or(0.0),
        max: p["max"].as_f64().unwrap_or(1.0),
        step: p["step"].as_f64().unwrap_or(0.0),
        kind: s(p, "type"),
        read_only: p["read_only"].as_bool().unwrap_or(false),
    }).collect()
}

pub fn parse_clips(track: &str, v: &Value) -> Result<Vec<EClip>, String> {
    let mut out = Vec::new();
    for c in array(v, "clips", "clip.list")? {
        let id = c["clip"].as_str().or(c["id"].as_str()).unwrap_or("").to_string();
        if id.is_empty() {
            return Err(format!("clip.list: a clip without an id: {c}"));
        }
        out.push(EClip {
            id,
            track: c["track"].as_str().unwrap_or(track).to_string(),
            start: c["start"].as_i64().or(c["position"].as_i64()).unwrap_or(0),
            length: c["length"].as_i64().unwrap_or(0),
            kind: s(c, "kind"),
            name: s(c, "name"),
        });
    }
    Ok(out)
}

/// One clip's state from a `clip.get_state` reply or an `arrangement.get_state` clip entry.
pub fn parse_clip_state(c: &Value) -> Option<(String, EClipState)> {
    let id = c["clip"].as_str().or(c["id"].as_str()).filter(|s| !s.is_empty())?.to_string();
    let path = c["path"].as_str().filter(|p| !p.is_empty()).map(String::from);
    Some((id, EClipState { muted: c["muted"].as_bool().unwrap_or(false), gain_db: c["gain_db"].as_f64().unwrap_or(0.0), offset: c["offset"].as_i64().unwrap_or(0), path, known: true }))
}

/// Every clip's state from `arrangement.get_state` (`clips`, each `control::clipState`).
pub fn parse_clip_states(v: &Value) -> Result<Vec<(String, EClipState)>, String> {
    Ok(array(v, "clips", "arrangement.get_state")?.iter().filter_map(parse_clip_state).collect())
}

/// What `note.list` says of a note beyond its place and loudness, for drawing it (W18).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct NoteMark {
    /// The syllable it is sung with (`note.lyrics`); empty: none.
    pub lyric: String,
    pub slide: bool,
    pub muted: bool,
}

/// The notes of a `note.list` answer that have a mark, by note id (most clips: none).
pub fn parse_marks(v: &Value) -> std::collections::HashMap<String, NoteMark> {
    let on = |x: &Value| *x == true || x.as_i64() == Some(1);
    v["notes"].as_array().into_iter().flatten().filter_map(|n| {
        let m = NoteMark { lyric: n["lyric"].as_str().unwrap_or("").to_string(), slide: on(&n["slide"]), muted: on(&n["muted"]) };
        (m != NoteMark::default()).then(|| Some((n["note"].as_str().or(n["id"].as_str())?.to_string(), m)))?
    }).collect()
}

pub fn parse_notes(v: &Value) -> Result<Vec<ENote>, String> {
    let mut out = Vec::new();
    for n in array(v, "notes", "note.list")? {
        let id = n["note"].as_str().or(n["id"].as_str()).unwrap_or("").to_string();
        if id.is_empty() {
            return Err(format!("note.list: a note without an id: {n}"));
        }
        out.push(ENote {
            id,
            position: n["position"].as_i64().unwrap_or(0),
            length: n["length"].as_i64().unwrap_or(1),
            key: n["key"].as_i64().unwrap_or(60),
            velocity: n["velocity"].as_i64().unwrap_or(100),
        });
    }
    EProject::sort_notes(&mut out);
    Ok(out)
}
