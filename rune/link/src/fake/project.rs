//! The fake engine's project: tracks, mixer channels, clips, notes, tempo and an undo journal,
//! with the commands the store and the UI use, answered in the real engine's shapes (measured on
//! the engine 2026-11-28; see `store/model.rs`). Ids come from one counter like the engine's
//! (`trk-1`, `clip-7`, `note-12`); channels count on their own (`ch-0` is the master).
//!
//! Where the link depends on an engine quirk, the fake copies it: `transport.set_tempo` does not
//! set `modified`; `transport.set_tempo` takes whole BPM. It is a fixture, not a model of the
//! engine: the real-engine tests are the evidence.

use std::path::{Path, PathBuf};

use serde_json::{Value, json};

#[derive(Clone, Debug, PartialEq)]
pub struct FTrack {
    pub id: String,
    pub name: String,
    pub kind: String,
    pub channel: Option<String>,
    pub muted: bool,
    pub soloed: bool,
    /// The track's own mute (`muted_own`) and whether another's solo silences it (`muted_by_solo`).
    pub muted_own: bool,
    pub by_solo: bool,
}

#[derive(Clone, Debug, PartialEq)]
pub struct FChannel {
    pub id: String,
    pub name: String,
    pub master: bool,
    pub volume: f64,
    pub pan: f64,
    pub muted: bool,
    pub soloed: bool,
}

#[derive(Clone, Debug, PartialEq)]
pub struct FClip {
    pub id: String,
    pub track: String,
    pub start: i64,
    pub length: i64,
    pub name: String,
    pub kind: String,
    /// Ticks into the source (the report's `start_offset`).
    pub offset: i64,
    pub muted: bool,
    pub gain_db: f64,
    /// An audio clip's file.
    pub path: Option<String>,
}

#[derive(Clone, Debug, PartialEq)]
pub struct FNote {
    pub id: String,
    pub clip: String,
    pub position: i64,
    pub length: i64,
    pub key: i64,
    pub velocity: i64,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FProject {
    pub file: Option<PathBuf>,
    pub modified: bool,
    pub tempo: i64,
    pub tracks: Vec<FTrack>,
    pub channels: Vec<FChannel>,
    pub clips: Vec<FClip>,
    pub notes: Vec<FNote>,
    /// The arrangement loop `[loop_start, loop_end)` in ticks and whether it is on (project state:
    /// journalled and saved, as in the engine). Playback state lives in the fake's transport clock.
    pub loop_enabled: bool,
    pub loop_start: i64,
    pub loop_end: i64,
    /// The arranger's modes (`arrangement.modes`): session settings, not saved.
    pub overlap: String,
    pub ripple: String,
    /// The content library `browser.*`, `clip.import_file` and `sample.peaks` serve (not project
    /// state: it is here so the edits that read it can).
    pub library: Vec<super::library::LibEntry>,
    /// Device chains by target (`trk-<n>` or `ch-<n>`), Q050-511.
    pub chains: std::collections::HashMap<String, Vec<super::mixer::FDevice>>,
    /// Each instrument track's instrument with its parameters (`dsp.get_state`'s `instrument`, id
    /// `inst`), Q050-515. A test puts one there ([`super::mixer::instrument`]).
    pub instruments: std::collections::HashMap<String, super::mixer::FDevice>,
    /// Content this front end has no model for (Q050-512): saved and loaded untouched, never
    /// edited, so a test can prove a client's save keeps what it cannot show.
    pub opaque: Value,
    /// Recorded takes by clip id (Q050-514): (frames, silent). Project state, journalled with the
    /// rest (an undo of the `clip.set_record` step takes the take back out); not saved by this fake.
    pub takes: std::collections::BTreeMap<String, (i64, bool)>,
    /// Audio clips armed for the next recording pass (`clip.set_record`).
    pub armed_clips: Vec<String>,
    /// Sends, returns, groups and device tools (W3, `desk.rs`): journalled with the project.
    pub desk: super::desk::FDesk,
    /// W2: markers, sections, locations, tempo map, clip and track flags, range, automation.
    pub arr: super::arrange::FArrange,
    /// W4: note properties, scale, key names, lanes, chords, grooves, tuning, the launcher (`tools.rs`).
    pub tools: super::tools::FTools,
    /// W5: settings, metadata, alternatives, the reference project (`projects.rs`).
    pub w5: super::projects::FW5,
    /// W6: the engine's configuration (`prefs.rs`): journalled, never saved in the project, kept
    /// across `project.new` and `project.open` as the engine keeps its configuration file.
    pub prefs: super::prefs::FPrefs,
    /// W10: collections, plug-in organisation and kept roles (`browse.rs`): journalled like `prefs`.
    pub browse: super::browse::FBrowse,
    /// W7: take lanes, warp maps, sample bakes, punch and record options, freeze, video (`w7.rs`).
    pub w7: super::w7::FW7,
    /// W11 (wave 3): options, organisation, the release, meter reference, hardware I/O, surround (`w11.rs`).
    pub w11: super::w11::FW11,
    /// W12: live code, theme roles, launcher bindings, ramps and switches, MPE, folders, Link, clock (`studio.rs`).
    pub w12: super::studio::FStudio,
    /// W16 (wave 4): the project notes (`w16.rs`).
    pub w16: super::w16::FW16,
    /// W13 (wave 4): folder routing, summary-clip selection, track versions, pattern tracks (`w13.rs`).
    pub w13: super::w13::FW13,
    /// W13: clip gain envelopes, pre-fades, snap points and the arranger's view preferences (`w13_clip.rs`).
    pub w13c: super::w13_clip::FW13Clip,
    /// W17 (wave 5): track knobs, song controllers, frozen buses (`w17.rs`).
    pub w17: super::w17::FW17,
    /// W20 (wave 5): stored shortcut keys, front ends' layouts (`w20.rs`).
    pub w20: super::w20::FW20,
    next: u64,
    next_ch: u64,
}

pub type Reply = Result<Value, (&'static str, String)>;

fn arg_str<'a>(a: &'a Value, k: &str) -> Result<&'a str, (&'static str, String)> {
    a[k].as_str().ok_or(("invalid_args", format!("'{k}' is required")))
}

fn not_found(what: &str, id: &str) -> (&'static str, String) {
    ("not_found", format!("no {what} '{id}'"))
}

impl FProject {
    /// A project of instrument tracks, each on a mixer channel of its own, and the master.
    pub fn with_tracks(names: &[String], tempo: i64) -> FProject {
        // The engine's default loop: the first bar, off.
        let mut p = FProject { tempo, next: 1, next_ch: 1, loop_end: 192, overlap: "trim".into(), ripple: "off".into(), library: super::library::default_library(), w5: super::projects::FW5::fresh(), ..Default::default() };
        p.arr.sig = (4, 4);
        p.channels.push(FChannel { id: "ch-0".into(), name: "Master".into(), master: true, volume: 1.0, pan: 0.0, muted: false, soloed: false });
        for n in names {
            p.add_track("instrument", n);
        }
        p
    }

    /// The next id from the engine's one counter (`clip-7`, `note-8`, `trk-9`).
    pub fn next_id(&mut self, prefix: &str) -> String {
        self.id(prefix)
    }

    fn id(&mut self, prefix: &str) -> String {
        let n = self.next;
        self.next += 1;
        format!("{prefix}-{n}")
    }

    pub(super) fn add_channel(&mut self, name: &str) -> String {
        let id = format!("ch-{}", self.next_ch);
        self.next_ch += 1;
        self.channels.push(FChannel { id: id.clone(), name: name.into(), master: false, volume: 1.0, pan: 0.0, muted: false, soloed: false });
        id
    }

    /// An audio clip playing `path` (a file the fake does not read), as `clip.consolidate` leaves one.
    pub fn add_audio_clip(&mut self, track: &str, start: i64, length: i64, path: &str) -> String {
        let id = self.id("clip");
        self.clips.push(FClip { id: id.clone(), track: track.into(), start, length: length.max(1), name: String::new(), kind: "audio".into(), offset: 0, muted: false, gain_db: 0.0, path: Some(path.into()) });
        id
    }

    pub fn add_track(&mut self, kind: &str, name: &str) -> String {
        let id = self.id("trk");
        let channel = matches!(kind, "instrument" | "sample").then(|| self.add_channel(name));
        self.tracks.push(FTrack { id: id.clone(), name: name.into(), kind: kind.into(), channel, muted: false, soloed: false, muted_own: false, by_solo: false });
        id
    }

    pub fn track_names(&self) -> Vec<String> {
        self.tracks.iter().map(|t| t.name.clone()).collect()
    }

    pub fn load(path: &Path) -> std::io::Result<FProject> {
        let v = super::load_project(path)?;
        let names: Vec<String> = v["tracks"].as_array().into_iter().flatten().filter_map(|t| t.as_str().map(String::from)).collect();
        let kinds: Vec<String> = v["kinds"].as_array().into_iter().flatten().filter_map(|t| t.as_str().map(String::from)).collect();
        let mut p = FProject::with_tracks(&[], v["tempo"].as_i64().unwrap_or(120));
        for (i, n) in names.iter().enumerate() {
            p.add_track(kinds.get(i).map_or("instrument", String::as_str), n);
        }
        p.opaque = v["opaque"].clone();
        p.w5 = super::projects::FW5::from_json(&v["w5"]);
        p.w20.project_layout = serde_json::from_value(v["layout"].clone()).unwrap_or(None);
        p.w16.shell.project_layout = p.w20.project_layout.is_some();
        if let Some(l) = v.get("loop") {
            p.loop_enabled = l["enabled"].as_bool().unwrap_or(false);
            p.loop_start = l["start_ticks"].as_i64().unwrap_or(0);
            p.loop_end = l["end_ticks"].as_i64().unwrap_or(192);
        }
        p.file = Some(path.to_path_buf());
        Ok(p)
    }

    pub fn save(&mut self, path: &Path) -> std::io::Result<()> {
        let kinds: Vec<&str> = self.tracks.iter().map(|t| t.kind.as_str()).collect();
        std::fs::write(path, json!({"tracks": self.track_names(), "kinds": kinds, "tempo": self.tempo, "loop": self.loop_json(), "opaque": self.opaque, "w5": self.w5.to_json(), "layout": self.w20.project_layout.as_ref().filter(|_| self.w16.shell.project_layout)}).to_string())?;
        self.file = Some(path.to_path_buf());
        self.modified = false;
        Ok(())
    }

    pub fn loop_json(&self) -> Value {
        json!({"enabled": self.loop_enabled, "start_ticks": self.loop_start, "end_ticks": self.loop_end})
    }

    /// Whether some unmuted track has a note sounding at `tick` (the fake's notion of "audible"),
    /// and on which channels.
    pub fn sounding_channels(&self, tick: f64) -> Vec<String> {
        let mut out = Vec::new();
        for t in self.tracks.iter().filter(|t| !t.muted) {
            let on = self.clips.iter().filter(|c| c.track == t.id).any(|c| {
                self.notes.iter().filter(|n| n.clip == c.id).any(|n| {
                    let (a, b) = ((c.start + n.position) as f64, (c.start + n.position + n.length).min(c.start + c.length) as f64);
                    a <= tick && tick < b
                })
            });
            if let (true, Some(ch)) = (on, &t.channel) {
                out.push(ch.clone());
            }
        }
        out
    }

    /// The end of the last clip, in ticks.
    pub fn song_end(&self) -> i64 {
        self.clips.iter().map(|c| c.start + c.length).max().unwrap_or(0)
    }

    pub(super) fn track_json(&self, t: &FTrack, i: usize) -> Value {
        let mut v = json!({"id": t.id, "name": t.name, "type": t.kind, "channel": t.channel.clone().unwrap_or_default(), "muted": t.muted, "soloed": t.soloed, "muted_own": t.muted_own, "muted_by_solo": t.by_solo,
               "instrument": if t.kind == "instrument" { "tripleoscillator" } else { "" }, "index": i, "clip_count": self.clips.iter().filter(|c| c.track == t.id).count()});
        if let (Some(o), Value::Object(x)) = (v.as_object_mut(), super::w7_rec::track_fields(self, &t.id)) {
            o.extend(x);
        }
        if let (Some(o), Value::Object(x)) = (v.as_object_mut(), super::arrange::track_fields(self, &t.id)) {
            o.extend(x);
        }
        v
    }

    fn clip_json(c: &FClip) -> Value {
        json!({"clip": c.id, "kind": c.kind, "length": c.length, "name": c.name, "start": c.start, "track": c.track})
    }

    fn note_json(n: &FNote) -> Value {
        json!({"note": n.note_id(), "key": n.key, "position": n.position, "length": n.length, "velocity": n.velocity})
    }

    fn track_mut(&mut self, id: &str) -> Result<&mut FTrack, (&'static str, String)> {
        self.tracks.iter_mut().find(|t| t.id == id).ok_or_else(|| not_found("track", id))
    }
    fn channel_mut(&mut self, id: &str) -> Result<&mut FChannel, (&'static str, String)> {
        self.channels.iter_mut().find(|c| c.id == id).ok_or_else(|| not_found("channel", id))
    }
    fn clip_mut(&mut self, id: &str) -> Result<&mut FClip, (&'static str, String)> {
        self.clips.iter_mut().find(|c| c.id == id).ok_or_else(|| not_found("clip", id))
    }

    fn new_note(&mut self, clip: &str, n: &Value) -> FNote {
        FNote { id: self.id("note"), clip: clip.into(), position: n["position"].as_i64().unwrap_or(0), length: n["length"].as_i64().unwrap_or(12).max(1), key: n["key"].as_i64().unwrap_or(60), velocity: n["velocity"].as_i64().unwrap_or(100) }
    }

    /// Answer a read-only command, or `None` if `cmd` is not one.
    pub fn read(&self, cmd: &str, args: &Value) -> Option<Reply> {
        // W17: a device of a rack's parallel chain.
        if let Some(r) = super::racks::read_in_chain(self, cmd, args) {
            return Some(r);
        }
        if let Some(r) = super::w20::read(self, cmd, args) {
            return Some(r);
        }
        if let Some(r) = super::w17::read(self, cmd, args) {
            return Some(r);
        }
        if let Some(r) = super::w16::read(self, cmd, args) {
            return Some(r);
        }
        if let Some(r) = super::w11::read(self, cmd, args) {
            return Some(r);
        }
        if let Some(r) = super::prefs::read(self, cmd, args) {
            return Some(r);
        }
        if let Some(r) = super::browse::read(self, cmd, args) {
            return Some(r);
        }
        if let Some(r) = super::arrange::read(self, cmd, args) {
            return Some(r);
        }
        if let Some(r) = super::tools::read(self, cmd, args) {
            return Some(r);
        }
        if let Some(r) = super::mixer::read(self, cmd, args) {
            return Some(r);
        }
        if let Some(r) = super::desk::read(self, cmd, args) {
            return Some(r);
        }
        if let Some(r) = super::w7::read(self, cmd, args) {
            return Some(r);
        }
        if let Some(r) = super::studio::read(self, cmd, args) {
            return Some(r);
        }
        Some(Ok(match cmd {
            "project.get_state" => json!({"file": self.file.as_ref().map(|f| f.display().to_string()).unwrap_or_default(), "modified": self.modified, "tempo": self.tempo, "track_count": self.tracks.len()}),
            "transport.loop_get" => self.loop_json(),
            "track.overview" | "track.list" => json!({"count": self.tracks.len(), "tracks": self.tracks.iter().enumerate().map(|(i, t)| self.track_json(t, i)).collect::<Vec<_>>()}),
            "mixer.get_state" => {
                let ch: Vec<Value> = self.channels.iter().enumerate().map(|(i, c)| {
                    let sends = super::desk::sends_json(self, &c.id);
                    json!({"id": c.id, "index": i, "name": c.name, "is_master": c.master, "is_bus": super::desk::is_bus(self, &c.id), "volume": c.volume, "pan": c.pan, "muted": c.muted, "soloed": c.soloed, "sends": sends})
                }).collect();
                json!({"channels": ch, "count": ch.len()})
            }
            "mixer.strip_get" => json!({"meters": {"rms_left": 0.0, "rms_right": 0.0}}),
            "clip.list" => {
                // As the engine: 'limit' is 1..10000 (no offset).
                if args["limit"].as_i64().is_some_and(|l| !(1..=10_000).contains(&l)) {
                    return Some(Err(("invalid_args", format!("limit: {} is above the maximum 10000", args["limit"]))));
                }
                // Every clip, a 'track''s, or those whose name holds 'name' (any case), as the engine (W11).
                let t = args["track"].as_str().unwrap_or("");
                if !t.is_empty() && !self.tracks.iter().any(|x| x.id == t) {
                    return Some(Err(not_found("track", t)));
                }
                let name = args["name"].as_str().unwrap_or("").to_lowercase();
                let clips: Vec<Value> = self.clips.iter().filter(|c| (t.is_empty() || c.track == t) && c.name.to_lowercase().contains(&name)).map(FProject::clip_json).collect();
                json!({"count": clips.len(), "clips": clips})
            }
            "note.list" => {
                let c = args["clip"].as_str().unwrap_or("");
                if !self.clips.iter().any(|x| x.id == c) {
                    return Some(Err(not_found("clip", c)));
                }
                let mut notes: Vec<&FNote> = self.notes.iter().filter(|n| n.clip == c).collect();
                notes.sort_by_key(|n| (n.position, n.key));
                json!({"clip": c, "count": notes.len(), "notes": notes.into_iter().map(FProject::note_json).collect::<Vec<_>>()})
            }
            "arrangement.modes" if args.as_object().is_none_or(|o| o.is_empty()) => json!({"overlap": self.overlap, "ripple": self.ripple}),
            "arrangement.get_state" => {
                let clips: Vec<Value> = self.clips.iter().map(|c| super::clips::clip_state(self, c)).collect();
                json!({"clips": clips, "clip_count": self.clips.len(), "track_count": self.tracks.len(), "tracks": self.tracks.iter().map(|t| json!({"id": t.id, "name": t.name})).collect::<Vec<_>>()})
            }
            "clip.get_state" => {
                let id = args["clip"].as_str().unwrap_or("");
                match self.clips.iter().find(|c| c.id == id) {
                    Some(c) => super::clips::clip_state(self, c),
                    None => return Some(Err(not_found("clip", id))),
                }
            }
            _ => return None,
        }))
    }

    /// Carry out an edit. `Ok(None)` when `cmd` is not an edit this fake knows.
    pub fn edit(&mut self, cmd: &str, a: &Value) -> Result<Option<Value>, (&'static str, String)> {
        // W17: a device of a rack's parallel chain, as one of the channel's own.
        if let Some(r) = super::racks::in_chain(self, cmd, a) {
            return r.map(Some);
        }
        // W20: shortcut keys and front ends' layouts (no project content of the tracks changes).
        if let Some(r) = super::w20::edit(self, cmd, a) {
            return r.map(Some);
        }
        // W17: track knobs, song controllers, Pattern Editor tracks, bus freeze.
        if let Some(r) = super::w17::edit(self, cmd, a) {
            let r = r?;
            self.modified |= !super::w17::noop(cmd, &r) && cmd != "track.param_get";
            return Ok(Some(r));
        }
        // W16: the project notes (modified only when they change).
        if let Some(r) = super::w16::edit(self, cmd, a) {
            let r = r?;
            self.modified |= r["changed"] == true;
            return Ok(Some(r));
        }
        // W5 first: `project.settings` holds the time signature W2 also sets (one storage, `arr.sig`).
        if let Some(r) = super::projects_edit::edit(self, cmd, a) {
            let r = r?;
            self.modified = true;
            return Ok(Some(r));
        }
        if let Some(r) = super::w11::edit(self, cmd, a) {
            let r = r?;
            if is_edit(cmd) && !super::w11::PREFERENCES.contains(&cmd) {
                self.modified = true;
            }
            return Ok(Some(r));
        }
        // W12: preferences and session state; `automation.switches` marks the project itself.
        if let Some(r) = super::studio::edit(self, cmd, a) {
            return r.map(Some);
        }
        // W6: preferences are one undo step each but leave `modified` alone, as the engine.
        if let Some(r) = super::prefs::edit(self, cmd, a) {
            return r.map(Some);
        }
        // W10: browser tags, collections and plug-in organisation are configuration too.
        if let Some(r) = super::browse::edit(self, cmd, a) {
            return r.map(Some);
        }
        // W13: folder routing and summary clips, versions, pattern tracks; clip envelopes and view preferences.
        if let Some(r) = super::w13::edit(self, cmd, a).or_else(|| super::w13_clip::edit(self, cmd, a)) {
            let r = r?;
            if is_edit(cmd) && !super::w13_clip::PREFERENCES.contains(&cmd) {
                self.modified = true;
            }
            return Ok(Some(r));
        }
        if let Some(r) = super::arrange::edit(self, cmd, a) {
            let r = r?;
            if is_edit(cmd) && cmd != "arrangement.modes" {
                self.modified = true;
            }
            return Ok(Some(r));
        }
        if let Some(r) = super::tools::edit(self, cmd, a) {
            let r = r?;
            if !super::tools::NOT_JOURNALLED.contains(&cmd) && !super::tools::noop(cmd, &r) {
                self.modified = true;
            }
            return Ok(Some(r));
        }
        let lib = std::mem::take(&mut self.library);
        let done = super::clips::edit(self, cmd, a, &lib);
        self.library = lib;
        if let Some(r) = done {
            let r = r?;
            if cmd != "arrangement.modes" {
                self.modified = true;
            }
            return Ok(Some(r));
        }
        if let Some(r) = super::desk::edit(self, cmd, a) {
            let r = r?;
            // W9: a chain's wiring is session state (measured: no step, the project stays unmodified).
            if !matches!(cmd, "patcher.set_wiring" | "plugin.record") {
                self.modified = true;
            }
            return Ok(Some(r));
        }
        if let Some(r) = super::w7::edit(self, cmd, a) {
            let r = r?;
            if is_edit(cmd) {
                self.modified = true;
            }
            return Ok(Some(r));
        }
        if let Some(r) = super::mixer::edit(self, cmd, a) {
            let r = r?;
            if cmd != "mixer.clear_clips" {
                self.modified = true;
            }
            return Ok(Some(r));
        }
        // As the real engine: the tempo and the session's overlap mode leave `modified` alone.
        let modifies = !matches!(cmd, "transport.set_tempo" | "arrangement.modes");
        let r = match cmd {
            "track.add" => {
                let kind = a["type"].as_str().unwrap_or("instrument");
                if let Some(i) = a["instrument"].as_str() {
                    let known = super::library::plugins()["devices"].as_array().unwrap().iter().any(|d| d["name"] == i && d["loadable"] == true);
                    if !known {
                        return Err(("not_found", format!("track.add: no loadable instrument plug-in '{i}'")));
                    }
                }
                let id = self.add_track(kind, a["name"].as_str().unwrap_or("Track"));
                let t = self.tracks.last().unwrap();
                json!({"id": id, "track": id, "channel": t.channel.clone().unwrap_or_default(), "name": t.name, "type": t.kind})
            }
            "track.remove" => {
                let t = arg_str(a, "track")?.to_string();
                self.track_mut(&t)?;
                self.tracks.retain(|x| x.id != t);
                let gone: Vec<String> = self.clips.iter().filter(|c| c.track == t).map(|c| c.id.clone()).collect();
                self.clips.retain(|c| c.track != t);
                self.notes.retain(|n| !gone.contains(&n.clip));
                json!({"removed": t})
            }
            "track.rename" => {
                let name = arg_str(a, "name")?.to_string();
                self.track_mut(arg_str(a, "track")?)?.name = name.clone();
                json!({"track": a["track"], "name": name})
            }
            "mixer.add_channel" => json!({"channel": self.add_channel("Channel"), "index": self.channels.len() - 1}),
            "mixer.rename_channel" => {
                let name = arg_str(a, "name")?.to_string();
                self.channel_mut(arg_str(a, "channel")?)?.name = name.clone();
                json!({"channel": a["channel"], "name": name})
            }
            "mixer.set_volume" => {
                let v = a["volume"].as_f64().ok_or(("invalid_args", "'volume' is required".to_string()))?.clamp(0.0, 2.0);
                self.channel_mut(arg_str(a, "channel")?)?.volume = v;
                json!({"channel": a["channel"], "volume": v})
            }
            "mixer.set_pan" => {
                let v = a["pan"].as_f64().ok_or(("invalid_args", "'pan' is required".to_string()))?.clamp(-1.0, 1.0);
                self.channel_mut(arg_str(a, "channel")?)?.pan = v;
                json!({"channel": a["channel"], "pan": v})
            }
            "mixer.set_many" => {
                for ch in a["channels"].as_array().into_iter().flatten().filter_map(|c| c.as_str()) {
                    let c = self.channel_mut(ch)?;
                    if let Some(m) = a["muted"].as_bool() { c.muted = m; }
                    if let Some(s) = a["soloed"].as_bool() { c.soloed = s; }
                }
                json!({"ok": true})
            }
            "transport.set_tempo" => {
                // As the real engine: the tempo changes, `modified` stays as it was. Whole BPM only.
                let bpm = a["bpm"].as_i64().ok_or(("invalid_args", "'bpm' must be an integer".to_string()))?;
                self.tempo = bpm.clamp(10, 999);
                json!({"tempo": self.tempo})
            }
            "clip.add" => {
                let t = arg_str(a, "track")?.to_string();
                if !self.tracks.iter().any(|x| x.id == t) {
                    return Err(not_found("track", &t));
                }
                let id = self.id("clip");
                // As the engine: a clip added on a sample track is an (empty) audio clip.
                let kind = if self.tracks.iter().any(|x| x.id == t && x.kind == "sample") { "audio" } else { "midi" };
                let c = FClip { id: id.clone(), track: t, start: a["position"].as_i64().unwrap_or(0), length: a["length"].as_i64().unwrap_or(192).max(1), name: a["name"].as_str().unwrap_or("").into(), kind: kind.into(), offset: 0, muted: false, gain_db: 0.0, path: None };
                let mut r = FProject::clip_json(&c);
                r["id"] = json!(id);
                r["position"] = json!(c.start);
                r["gain_db"] = json!(0);
                r["muted"] = json!(false);
                self.clips.push(c);
                r
            }
            "note.add" => {
                let c = arg_str(a, "clip")?.to_string();
                self.clip_mut(&c)?;
                check_note_fields(a, "")?;
                let n = self.new_note(&c, a);
                let id = n.note_id();
                self.notes.push(n);
                json!({"clip": c, "id": id, "note": id})
            }
            "note.add_many" => {
                let c = arg_str(a, "clip")?.to_string();
                self.clip_mut(&c)?;
                for (i, n) in a["notes"].as_array().into_iter().flatten().enumerate() {
                    check_note_fields(n, &format!("notes[{i}]."))?;
                }
                let mut ids = Vec::new();
                for n in a["notes"].as_array().into_iter().flatten() {
                    let n = self.new_note(&c, n);
                    ids.push(n.note_id());
                    self.notes.push(n);
                }
                json!({"clip": c, "added": ids.len(), "notes": ids})
            }
            "note.edit" => {
                // As the engine: the whole batch is checked first (a value out of range refuses it,
                // never clamped); a batch that changes nothing answers `edited: 0` and is neither
                // journalled nor announced (the caller sees `edited`).
                let c = arg_str(a, "clip")?.to_string();
                self.clip_mut(&c)?;
                let edits: Vec<Value> = a["edits"].as_array().cloned().unwrap_or_default();
                for (i, e) in edits.iter().enumerate() {
                    let id = e["note"].as_str().unwrap_or("");
                    if !self.notes.iter().any(|n| n.clip == c && n.id == id) {
                        return Err(not_found("note", id));
                    }
                    check_note_fields(e, &format!("edits[{i}]."))?;
                }
                let before = self.notes.clone();
                let mut edited = Vec::new();
                for e in &edits {
                    let id = e["note"].as_str().unwrap_or("");
                    let n = self.notes.iter_mut().find(|n| n.clip == c && n.id == id).ok_or_else(|| not_found("note", id))?;
                    if let Some(v) = e["position"].as_i64() { n.position = v; }
                    if let Some(v) = e["length"].as_i64() { n.length = v.max(1); }
                    if let Some(v) = e["key"].as_i64() { n.key = v; }
                    if let Some(v) = e["velocity"].as_i64() { n.velocity = v; }
                    edited.push(id.to_string());
                }
                if self.notes == before {
                    return Ok(Some(json!({"clip": c, "edited": 0, "notes": []})));
                }
                json!({"clip": c, "edited": edited.len(), "notes": edited})
            }
            "note.remove" | "note.remove_many" => {
                let c = arg_str(a, "clip")?.to_string();
                let ids: Vec<String> = match a["note"].as_str() {
                    Some(n) => vec![n.to_string()],
                    None => a["notes"].as_array().into_iter().flatten().filter_map(|v| v.as_str().map(String::from)).collect(),
                };
                self.notes.retain(|n| !(n.clip == c && ids.contains(&n.id)));
                json!({"clip": c, "removed": ids.len()})
            }
            "arrangement.modes" => {
                if let Some(o) = a["overlap"].as_str() { self.overlap = o.to_string(); }
                if let Some(r) = a["ripple"].as_str() { self.ripple = r.to_string(); }
                json!({"overlap": self.overlap, "ripple": self.ripple})
            }
            "browser.load" => {
                let path = arg_str(a, "path")?.to_string();
                if !path.ends_with(".xpf") {
                    return Err(("refused", format!("browser.load: {path}: only presets load onto a new instrument track here")));
                }
                let name = std::path::Path::new(&path).file_stem().map(|s| s.to_string_lossy().into_owned()).unwrap_or_default();
                let id = self.add_track("instrument", &name);
                let ch = self.tracks.last().and_then(|t| t.channel.clone()).unwrap_or_default();
                json!({"track": id, "id": id, "name": name, "type": "instrument", "channel": ch, "path": path})
            }
            "transport.loop_set" => {
                // As the engine: validated before anything is written, never swapped.
                if a.get("enabled").is_none() && a.get("start_ticks").is_none() && a.get("end_ticks").is_none() {
                    return Err(("invalid_args", "give at least one of enabled, start_ticks, end_ticks".into()));
                }
                let start = a["start_ticks"].as_i64().unwrap_or(self.loop_start);
                let end = a["end_ticks"].as_i64().unwrap_or(self.loop_end);
                if start < 0 || end > 1_919_808 {
                    return Err(("invalid_args", format!("the loop [{start}, {end}) is outside the timeline")));
                }
                if end <= start {
                    return Err(("invalid_args", format!("'end_ticks' ({end}) must be past 'start_ticks' ({start}): an empty or inverted loop is refused rather than swapped")));
                }
                self.loop_start = start;
                self.loop_end = end;
                if let Some(e) = a["enabled"].as_bool() { self.loop_enabled = e; }
                self.loop_json()
            }
            _ => return Ok(None),
        };
        if modifies {
            self.modified = true;
        }
        Ok(Some(r))
    }
}

/// The engine's note ranges (`note.edit`'s schema): out of range is refused, never clamped.
fn check_note_fields(e: &Value, at: &str) -> Result<(), (&'static str, String)> {
    for (k, lo, hi) in [("key", 0, 127), ("velocity", 0, 200), ("position", 0, 1_919_808), ("length", 1, 1_919_808)] {
        if let Some(v) = e.get(k).filter(|v| !v.is_null()) {
            if !v.as_i64().is_some_and(|v| (lo..=hi).contains(&v)) {
                return Err(("invalid_args", format!("{at}{k} must be a whole number in [{lo}, {hi}]")));
            }
        }
    }
    Ok(())
}

impl FNote {
    pub fn note_id(&self) -> String {
        self.id.clone()
    }
}

/// Commands that change the project and so are journalled and announced.
pub fn is_edit(cmd: &str) -> bool {
    !matches!(cmd, "arrangement.modes" | "mixer.clear_clips" | "patcher.set_wiring" | "plugin.record") && !super::arrange::NOT_JOURNALLED.contains(&cmd) && !super::tools::NOT_JOURNALLED.contains(&cmd)
        && !super::w7::NOT_JOURNALLED.contains(&cmd) && !super::w7_rec::NOT_JOURNALLED.contains(&cmd)
        && !super::w11::NOT_JOURNALLED.contains(&cmd)
        && !super::w13::NOT_JOURNALLED.contains(&cmd) && !super::w13_clip::NOT_JOURNALLED.contains(&cmd)
        && !super::w16_shell::NOT_JOURNALLED.contains(&cmd)
        && !super::w16_browser::NOT_JOURNALLED.contains(&cmd)
        && !super::w16_session::NOT_JOURNALLED.contains(&cmd)
}
