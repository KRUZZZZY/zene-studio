//! The view edge (Q050-507): the engine's project, as `zene_link::store` holds it (engine ids,
//! 48 ticks a beat, linear gain), turned into the UI's model (`model::Project`: 480 ticks a beat,
//! decibels, numeric ids), and the maps back from UI ids to engine ids for the edits.
//!
//! - **Ids.** A UI id is the engine id's number (`trk-9` -> 9, `clip-14` -> 14, `note-16` -> 16;
//!   the engine numbers every object from one counter). Mixer channels that are strips of their own
//!   get `CH_BASE + n`. Objects the UI made and the engine has not named yet keep their local id
//!   (at least `LOCAL_BASE`), shown by the store as `~<local>`. So the selection, which is UI state
//!   (the engine has none without its Qt window), stays on the same objects across every resync.
//! - **Strips are the engine's mixer channels.** A track has a fader of its own only when it alone
//!   feeds a channel that is not the master; the master, buses, and channels several tracks share
//!   are strips of their own. Nothing is created to give a track a strip.
//! - **Every engine track type is shown**; pattern, automation and unknown types are read-only.

use std::collections::HashMap;

use zene_link::store::model::{EProject, id_number};

use crate::model::*;

/// UI ticks per engine tick (480 / 48).
pub const TICK_SCALE: i64 = 10;
/// Strips that are mixer channels without a single track get ids above this.
pub const CH_BASE: u32 = 5_000_000;
/// Ids the UI invents for new objects start here, clear of anything the engine assigns.
pub const LOCAL_BASE: u32 = 10_000_000;

pub fn to_engine(ticks: i64) -> i64 {
    (ticks as f64 / TICK_SCALE as f64).round() as i64
}
pub fn to_ui(ticks: i64) -> i64 {
    ticks * TICK_SCALE
}
pub fn db_to_gain(db: f32) -> f64 {
    if db <= -60.0 { 0.0 } else { (10f64.powf(db as f64 / 20.0)).clamp(0.0, 2.0) }
}
pub fn gain_to_db(g: f64) -> f32 {
    if g <= 0.001 { -60.0 } else { (20.0 * g.log10()).clamp(-60.0, 6.0) as f32 }
}
/// UI velocity 1..127 to the engine's 0..200 (100 the default).
pub fn vel_to_engine(v: u8) -> i64 {
    (v as f64 * 100.0 / 127.0).round() as i64
}
pub fn vel_from_engine(v: i64) -> u8 {
    ((v as f64 * 127.0 / 100.0).round() as i64).clamp(1, 127) as u8
}

/// The UI id of an engine object id (`~N`, a not-yet-named local object, keeps N).
pub fn ui_id(eid: &str) -> u32 {
    match eid.strip_prefix('~') {
        Some(n) => n.parse().unwrap_or(0),
        None => id_number(eid).unwrap_or(0),
    }
}

/// From UI ids back to engine ids, for the edits. Built with every projection.
#[derive(Clone, Debug, Default)]
pub struct ViewMaps {
    pub tracks: HashMap<TrackId, String>,
    /// The mixer channel a UI strip controls: a track's own channel, or a bus/master strip's.
    pub channels: HashMap<TrackId, String>,
    pub clips: HashMap<ClipId, (String, String)>,
    pub notes: HashMap<NoteId, String>,
}

impl ViewMaps {
    pub fn track(&self, id: TrackId) -> Option<&str> {
        self.tracks.get(&id).map(String::as_str)
    }
    pub fn channel(&self, id: TrackId) -> Option<&str> {
        self.channels.get(&id).map(String::as_str)
    }
    /// (clip id, its track id).
    pub fn clip(&self, id: ClipId) -> Option<(&str, &str)> {
        self.clips.get(&id).map(|(c, t)| (c.as_str(), t.as_str()))
    }
    pub fn note(&self, id: NoteId) -> Option<&str> {
        self.notes.get(&id).map(String::as_str)
    }
}

pub fn track_kind(t: &str) -> TrackKind {
    match t {
        "instrument" => TrackKind::Instrument,
        "sample" => TrackKind::Audio,
        "pattern" => TrackKind::Pattern,
        "automation" => TrackKind::Automation,
        _ => TrackKind::Other,
    }
}

/// No synthesised overview for an engine clip: its waveform is the engine's (`zene_wave`), drawn
/// from the engine's peaks or as a placeholder until they come.
pub fn no_peaks() -> Peaks {
    Peaks(Vec::<f32>::new().into())
}

/// The UI model of `v`. `next_id` is the UI's own id counter, kept so a local id is never reused.
pub fn project(v: &EProject, next_id: u32) -> (Project, ViewMaps) {
    let mut maps = ViewMaps::default();
    let master = v.channels.iter().find(|c| c.is_master).map(|c| c.id.clone());
    let mut users: HashMap<&str, usize> = HashMap::new();
    for t in &v.tracks {
        if let Some(c) = &t.channel {
            *users.entry(c.as_str()).or_default() += 1;
        }
    }
    let owned = |ch: &str| Some(ch) != master.as_deref() && users.get(ch).copied() == Some(1) && v.channel(ch).is_some();
    // A channel the engine has not named yet (`~<local>`) keeps its local id, clear of every other.
    let strip_of = |ch: &str| match ch.strip_prefix('~') {
        Some(n) => n.parse().unwrap_or(0),
        None => CH_BASE + id_number(ch).unwrap_or(0),
    };
    // Where a channel sends, as a strip id (`None`: the master).
    let feeds = |ch: &str| v.channel(ch).and_then(|c| c.sends.first()).filter(|to| Some(to.as_str()) != master.as_deref()).map(|to| strip_of(to));

    let mut tracks = Vec::new();
    for t in &v.tracks {
        let id = ui_id(&t.id);
        let own = t.channel.as_deref().filter(|c| owned(c));
        let ch = own.and_then(|c| v.channel(c));
        let output = match (&t.channel, own) {
            (Some(c), Some(_)) => feeds(c),
            (Some(c), None) if Some(c.as_str()) != master.as_deref() => Some(strip_of(c)),
            _ => None,
        };
        tracks.push(Track {
            id,
            name: t.name.clone(),
            kind: track_kind(&t.kind),
            color: crate::arrange_model::palette_index(&t.color).unwrap_or(id as usize % 8),
            volume_db: ch.map_or(0.0, |c| gain_to_db(c.volume)),
            pan: ch.map_or(0.0, |c| c.pan as f32),
            // The track's own mute: one silenced by another's solo shows that apart (Q050-511).
            mute: t.own_mute(),
            solo: t.soloed,
            output,
            source: t.instrument.clone(),
            strip: own.is_some(),
            hidden: t.hidden,
        });
        maps.tracks.insert(id, t.id.clone());
        if let Some(c) = own {
            maps.channels.insert(id, c.to_string());
        }
    }
    // Channels no single track speaks for: buses and shared channels, then the master last.
    for pass_master in [false, true] {
        for c in v.channels.iter().filter(|c| c.is_master == pass_master && !owned(&c.id)) {
            let id = strip_of(&c.id);
            tracks.push(Track {
                id,
                name: c.name.clone(),
                kind: if c.is_master { TrackKind::Master } else { TrackKind::Bus },
                color: 7,
                volume_db: gain_to_db(c.volume),
                pan: c.pan as f32,
                mute: c.muted,
                solo: c.soloed,
                output: if c.is_master { None } else { feeds(&c.id) },
                source: String::new(),
                strip: true,
                hidden: false,
            });
            maps.channels.insert(id, c.id.clone());
        }
    }

    let mut clips = Vec::new();
    for c in &v.clips {
        let id = ui_id(&c.id);
        let len = to_ui(c.length).max(TICK_SCALE);
        let state = v.clip_states.get(&c.id);
        let kind = match c.kind.as_str() {
            "midi" => {
                let notes = v
                    .notes_of(&c.id)
                    .iter()
                    .map(|n| {
                        let nid = ui_id(&n.id);
                        maps.notes.insert(nid, n.id.clone());
                        Note { id: nid, start: to_ui(n.position), len: to_ui(n.length.max(1)), pitch: n.key.clamp(0, 127) as u8, vel: vel_from_engine(n.velocity) }
                    })
                    .collect();
                ClipKind::Midi { notes }
            }
            "audio" => ClipKind::Audio { peaks: no_peaks(), offset: state.map_or(0, |x| to_ui(x.offset)) },
            other => ClipKind::Other { kind: if other.is_empty() { "unknown".into() } else { other.to_string() } },
        };
        clips.push(Clip {
            id,
            track: ui_id(&c.track),
            start: to_ui(c.start),
            len,
            name: c.name.clone(),
            gain_db: state.map_or(0.0, |x| x.gain_db) as f32,
            muted: state.is_some_and(|x| x.muted),
            kind,
        });
        maps.clips.insert(id, (c.id.clone(), c.track.clone()));
    }
    let end = clips.iter().map(|c| c.end()).max().unwrap_or(0);
    let length = ((end + BAR - 1) / BAR * BAR).max(8 * BAR);
    let name = v.file.as_deref().and_then(|f| std::path::Path::new(f).file_stem()).map(|s| s.to_string_lossy().into_owned()).unwrap_or_else(|| "Untitled".into());
    let tempo = v.transport.tempo as f32;
    let l = &v.loop_region;
    let loop_region = l.known.then(|| LoopRegion { enabled: l.enabled, start: l.start * TICK_SCALE, end: l.end * TICK_SCALE });
    (Project { name, tempo, loop_region, tracks, clips, length, next_id: next_id.max(LOCAL_BASE) }, maps)
}
