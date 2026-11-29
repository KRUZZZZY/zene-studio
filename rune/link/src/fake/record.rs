//! The fake engine's recorder (Q050-514): the audio device and its capture state, record routes
//! armed per track (`track.set_arm`), input monitoring (`track.set_monitor`), input meters, the
//! clip record path (`clip.set_record` + `transport.record`, the take landing in the clip when the
//! transport stops) and the interrupted-capture offers (`record.recovery_*`).
//!
//! It copies what the link depends on from the real engine (measured 2026-11-29 on
//! `0.4.0-alpha.8823`, see rune/README.md): a track past the 64th has no route and is refused with
//! the reason; a take file that cannot be opened is refused at arm time; the device and the input
//! pair apply at the next start (`restart_required`); a take lands only when the transport stops,
//! with no event; the take is project state, so the journal step `clip.set_record` takes it back out
//! on undo and puts it back on redo (here: [`FProject::takes`] is part of every journal snapshot).
//! The take's audio is a level, not samples: delivering input lands a take at -6 dBFS, no input a
//! silent one. A fixture, not a model of the engine.

use std::time::Instant;

use serde_json::{Value, json};

use super::project::{FProject, Reply};

/// The engine prepares this many record routes (`MultiTrackRecorder::MaxRoutes`).
pub const ROUTES: usize = 64;
pub const RATE: i64 = 44_100;
pub const DUMMY: &str = "Dummy (no sound output)";

/// What the capture side of the device does (set by a test).
#[derive(Clone, Debug, PartialEq)]
pub struct InputSim {
    /// `record.input_get_state`'s `capture_capable` / `capture_open` / `capture_reason`.
    pub capable: bool,
    pub open: bool,
    pub reason: String,
    /// Frames arrive (a real device, or the Dummy device's loopback fixture).
    pub delivering: bool,
}

impl Default for InputSim {
    /// The Dummy device as the engine reports it: no capture path, nothing staged.
    fn default() -> Self {
        InputSim { capable: false, open: false, reason: String::new(), delivering: false }
    }
}

#[derive(Clone, Debug)]
struct Route {
    track: String,
    channel: i64,
    file: String,
    since: Instant,
}

pub struct Recorder {
    pub device: String,
    pub configured: String,
    pub input: InputSim,
    pair: (i64, i64),
    routes: Vec<Option<Route>>,
    monitor: std::collections::HashMap<String, String>,
    /// While `transport.record` runs: when it started and the clips armed for the pass.
    recording: Option<(Instant, Vec<String>)>,
    /// Takes written per track id (for unique default file names, as the engine's `-1`, `-2`).
    files: std::collections::HashMap<String, u32>,
    /// `track.set_arm` refuses: the take file cannot be opened (a full or read-only disk).
    pub refuse_files: bool,
    /// What `record.recovery_get_state` reports (set by a test: an earlier process died mid-take).
    pub offers: Vec<Value>,
    pub placed: Vec<String>,
    pub discarded: Vec<String>,
    /// Seconds of recording `record.remaining` reports.
    pub remaining: f64,
}

impl Default for Recorder {
    fn default() -> Self {
        Recorder { device: DUMMY.into(), configured: DUMMY.into(), input: InputSim::default(), pair: (0, 1), routes: vec![None; ROUTES], monitor: Default::default(), recording: None, files: Default::default(), refuse_files: false, offers: Vec::new(), placed: Vec::new(), discarded: Vec::new(), remaining: 3600.0 * 9.0 }
    }
}

/// What a recorder command did beyond its reply: the event to emit, and whether it is a journal step.
pub struct Done {
    pub reply: Reply,
    pub event: Option<(String, Value)>,
    pub journal: bool,
}

fn ok(v: Value) -> Done {
    Done { reply: Ok(v), event: None, journal: false }
}

fn err(kind: &'static str, m: String) -> Done {
    Done { reply: Err((kind, m)), event: None, journal: false }
}

impl Recorder {
    pub fn recording(&self) -> bool {
        self.recording.is_some()
    }
    /// The route armed for `track`, if any.
    pub fn armed(&self, track: &str) -> Option<usize> {
        self.routes.iter().position(|r| r.as_ref().is_some_and(|r| r.track == track))
    }
    pub fn monitor_of(&self, p: &FProject, track: &str) -> String {
        self.monitor.get(track).cloned().unwrap_or_else(|| default_monitor(p, track).into())
    }

    fn input_json(&self) -> Value {
        let staged = if self.input.delivering { 256 } else { 0 };
        json!({"capture_capable": self.input.capable, "capture_open": self.input.open, "capture_reason": self.input.reason,
            "capture_channels": if self.input.open { 2 } else { 0 }, "capture_rate": if self.input.open { RATE } else { 0 }, "capture_device": if self.input.open { "hw:0" } else { "" },
            "capture_frames": 0, "bus_frames": staged, "input_frames_staged": staged, "input_frames_dropped": 0, "wide_frames_staged": 0, "wide_frames": 0, "wide_channels": 0,
            "configured": {"channels": 2, "device": "", "left": self.pair.0, "right": self.pair.1}, "recordable_channels": 2, "route_capacity": ROUTES, "max_channels": 128})
    }

    fn route_json(&self, i: usize) -> Value {
        match &self.routes[i] {
            Some(r) => {
                // As the engine: a route counts the frames the input path staged (none without input).
                let frames = if self.input.delivering { (r.since.elapsed().as_secs_f64() * RATE as f64) as i64 } else { 0 };
                json!({"route": i, "armed": true, "file": r.file, "journal": format!("{}.rec-journal", r.file), "input_channel": r.channel, "input_channel_capacity": 2,
                    "frames_pushed": frames, "frames_recorded": frames, "frames_journalled": frames, "overflow_frames": 0, "write_errors": 0})
            }
            None => json!({"route": i, "armed": false, "file": "", "journal": "", "input_channel": i.min(1), "input_channel_capacity": 2, "frames_pushed": 0, "frames_recorded": 0, "frames_journalled": 0, "overflow_frames": 0, "write_errors": 0}),
        }
    }

    /// One command, or `None` when it is not the recorder's. `playing` is the transport clock's state.
    pub fn handle(&mut self, p: &mut FProject, cmd: &str, a: &Value) -> Option<Done> {
        Some(match cmd {
            "audio.device_list" => {
                let names = [DUMMY, "ALSA (Advanced Linux Sound Architecture)", "JACK (JACK Audio Connection Kit)", "PulseAudio"];
                let devices: Vec<Value> = names.iter().map(|n| json!({"name": n, "current": *n == self.device, "configured": *n == self.configured})).collect();
                ok(json!({"current": self.device, "configured": self.configured, "requested": self.device, "fallback": false, "failure_reason": "", "start_failed": false, "count": devices.len(), "devices": devices}))
            }
            "audio.device_set" => {
                let d = a["device"].as_str().unwrap_or("").to_string();
                let previous = std::mem::replace(&mut self.configured, d.clone());
                ok(json!({"applied": "next_start", "device": d, "previous": previous, "live_switch": false, "restart_required": true}))
            }
            "record.input_get_state" => ok(self.input_json()),
            "record.input_set" => {
                let prev = self.pair;
                let l = a["left"].as_i64().unwrap_or(prev.0);
                let r = a["right"].as_i64().unwrap_or(prev.1);
                if !(0..2).contains(&l) || !(0..2).contains(&r) {
                    return Some(err("invalid_args", format!("record.input_set: the pair {l}/{r} is outside the 2 input channels")));
                }
                self.pair = (l, r);
                Done { reply: Ok(json!({"left": l, "right": r, "channels": 2, "restart_required": true, "previous": {"left": prev.0, "right": prev.1, "channels": 2}})), event: Some((cmd.into(), a.clone())), journal: true }
            }
            "record.get_state" => {
                let routes: Vec<Value> = (0..ROUTES).map(|i| self.route_json(i)).collect();
                ok(json!({"route_count": ROUTES, "input_channel_capacity": 2, "latency_frames": 512, "routes": routes, "input": self.input_json(), "total_overflow_frames": 0,
                    "clip_takes": {"clips": [], "dropped_frames": 0, "padded_frames": 0, "queue_overflows": 0, "unprepared_takes": 0, "deferred_clip_starts": 0}}))
            }
            "record.remaining" => {
                let armed = self.routes.iter().filter(|r| r.is_some()).count();
                ok(json!({"seconds": self.remaining, "free_bytes": (self.remaining * 132_300.0) as i64, "directory": "/fake/takes", "armed_routes": armed}))
            }
            "meter.inputs" => {
                let (peak, db) = if self.input.delivering { (0.5, -6.02) } else { (0.0, -120.0) };
                let armed: Vec<Value> = self.routes.iter().enumerate().filter_map(|(i, r)| r.as_ref().map(|r| {
                    let name = p.tracks.iter().find(|t| t.id == r.track).map(|t| t.name.clone()).unwrap_or_default();
                    json!({"route": i, "track": r.track, "track_name": name, "input_channel": r.channel, "peak": peak, "peak_db": db, "clipped": false})
                })).collect();
                let n = if self.input.delivering { 2 } else { 0 };
                let channels: Vec<Value> = (0..n).map(|c| json!({"input_channel": c, "peak": peak, "peak_db": db, "clipped": false})).collect();
                ok(json!({"armed": armed, "channel_count": n, "channels": channels}))
            }
            "track.set_arm" => self.arm(p, a),
            "track.set_monitor" => {
                let t = a["track"].as_str().unwrap_or("").to_string();
                let mode = a["mode"].as_str().unwrap_or("").to_string();
                if !p.tracks.iter().any(|x| x.id == t) {
                    return Some(err("not_found", format!("no track {t}")));
                }
                if !["off", "auto", "in"].contains(&mode.as_str()) {
                    return Some(err("invalid_args", format!("mode: {mode} is not off, auto or in")));
                }
                let previous = self.monitor_of(p, &t);
                self.monitor.insert(t.clone(), mode.clone());
                Done { reply: Ok(json!({"track": t, "mode": mode, "previous": previous, "changed": previous != mode})), event: Some((cmd.into(), a.clone())), journal: true }
            }
            "clip.set_record" => {
                let c = a["clip"].as_str().unwrap_or("").to_string();
                let on = a["record"].as_bool().unwrap_or(false);
                let Some(clip) = p.clips.iter().find(|x| x.id == c) else { return Some(err("not_found", format!("no clip '{c}'"))) };
                if clip.kind != "audio" {
                    return Some(err("refused", format!("clip.set_record: '{c}' is a MIDI clip; notes are recorded in the piano roll")));
                }
                let before = p.armed_clips.contains(&c);
                if on { if !before { p.armed_clips.push(c.clone()); } } else { p.armed_clips.retain(|x| *x != c); }
                Done { reply: Ok(json!({"clip": c, "record": on, "record_before": before, "song_recording": self.recording()})), event: Some((cmd.into(), a.clone())), journal: true }
            }
            "clip.consolidate" => {
                // As the engine, for a region holding exactly one clip with a take (what the link
                // sends): that clip is replaced by a new one playing a file; the take moves with it.
                let t = a["track"].as_str().unwrap_or("").to_string();
                let (s0, e0) = (a["start"].as_i64().unwrap_or(0), a["end"].as_i64().unwrap_or(0));
                let inside: Vec<String> = p.clips.iter().filter(|c| c.track == t && c.start < e0 && c.start + c.length > s0).map(|c| c.id.clone()).collect();
                if inside.len() != 1 || p.clips.iter().any(|c| inside.contains(&c.id) && (c.start < s0 || c.start + c.length > e0)) {
                    return Some(err("refused", format!("clip.consolidate: the region [{s0}, {e0}) on {t} must hold whole clips (this fake: exactly one)")));
                }
                let old = inside[0].clone();
                let out = a["out"].as_str().map(String::from).unwrap_or_else(|| format!("/fake/takes/{t}-{s0}-{e0}.wav"));
                let take = p.takes.remove(&old);
                let id = p.add_audio_clip(&t, s0, e0 - s0, &out);
                p.clips.retain(|c| c.id != old);
                if let Some(tk) = take {
                    p.takes.insert(id.clone(), tk);
                }
                let frames = take.map_or(0, |t| t.0);
                Done { reply: Ok(json!({"clip": id, "consolidated": [old], "path": out, "frames": frames, "sample_rate": RATE, "start": s0, "end": e0, "track": t})), event: Some((cmd.into(), a.clone())), journal: true }
            }
            "record.recovery_get_state" => ok(json!({"count": self.offers.len(), "takes": self.offers, "dir": "/fake/takes", "scanned_for": ".rec-journal", "bound": "a crash loses at most 8506 frames"})),
            "record.recovery_place" => {
                let take = a["take"].as_str().unwrap_or("").to_string();
                let Some(i) = self.offers.iter().position(|o| o["take"] == take.as_str()) else { return Some(err("not_found", format!("no interrupted capture at {take}"))) };
                let o = self.offers.remove(i);
                let id = p.add_track("sample", &format!("Recovered: {}", std::path::Path::new(&take).file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default()));
                self.placed.push(take.clone());
                let mut r = o.clone();
                r["placed"] = json!(true);
                r["placed_track"] = json!(id);
                r["audio_untouched"] = json!(true);
                Done { reply: Ok(r), event: Some((cmd.into(), a.clone())), journal: true }
            }
            "record.recovery_discard" => {
                let take = a["take"].as_str().unwrap_or("").to_string();
                self.offers.retain(|o| o["take"] != take.as_str());
                self.discarded.push(take.clone());
                Done { reply: Ok(json!({"take": take, "removed": true, "audio_kept": true})), event: Some((cmd.into(), a.clone())), journal: false }
            }
            _ => return None,
        })
    }

    fn arm(&mut self, p: &FProject, a: &Value) -> Done {
        let t = a["track"].as_str().unwrap_or("").to_string();
        let on = a["armed"].as_bool().unwrap_or(false);
        let Some(index) = p.tracks.iter().position(|x| x.id == t) else { return err("not_found", format!("no track {t}")) };
        if index >= ROUTES {
            return err("refused", format!("this track is at position {index} in the song and the engine prepared {ROUTES} record route(s) (MultiTrackRecorder::MaxRoutes, fixed at start): a track past the last route has nowhere to record to"));
        }
        let before = self.routes[index].clone();
        if !on {
            self.routes[index] = None;
            let (file, frames) = before.as_ref().map_or((String::new(), 0), |r| (r.file.clone(), (r.since.elapsed().as_secs_f64() * RATE as f64) as i64));
            return Done { reply: Ok(json!({"track": t, "route": index, "armed": false, "armed_before": before.is_some(), "file": file, "frames_recorded": frames, "frames_pushed": frames, "journal": ""})), event: Some(("track.set_arm".into(), a.clone())), journal: false };
        }
        if let Some(r) = before {
            return ok(json!({"track": t, "route": index, "armed": true, "armed_before": true, "file": r.file, "input_channel": r.channel, "frames_recorded": 0}));
        }
        let n = self.files.entry(t.clone()).or_default();
        let file = if *n == 0 { format!("/fake/takes/zene-take-{t}.wav") } else { format!("/fake/takes/zene-take-{t}-{n}.wav") };
        if self.refuse_files {
            return err("refused", format!("route {index} could not be armed: the take file {file} could not be opened for writing"));
        }
        *n += 1;
        let channel = a["input_channel"].as_i64().unwrap_or(index.min(1) as i64);
        if !(0..2).contains(&channel) {
            return err("invalid_args", format!("input_channel {channel} is outside [0, 2)"));
        }
        self.routes[index] = Some(Route { track: t.clone(), channel, file: file.clone(), since: Instant::now() });
        Done { reply: Ok(json!({"track": t, "route": index, "armed": true, "file": file, "journal": format!("{file}.rec-journal"), "input_channel": channel, "input_channel_capacity": 2, "sample_rate": RATE, "frames_recorded": 0, "frames_pushed": 0})), event: Some(("track.set_arm".into(), a.clone())), journal: false }
    }

    /// `transport.record` (the clock was started by the caller).
    pub fn start(&mut self, p: &FProject) {
        self.recording = Some((Instant::now(), p.armed_clips.clone()));
    }

    /// The transport stopped: each clip armed for the pass takes the input (silence without it).
    /// Not journalled and no event, as in the engine.
    pub fn land(&mut self, p: &mut FProject) {
        let Some((since, clips)) = self.recording.take() else { return };
        let frames = ((since.elapsed().as_secs_f64() * RATE as f64) as i64).max(1);
        for c in clips {
            if p.clips.iter().any(|x| x.id == c) {
                p.takes.insert(c.clone(), (frames, !self.input.delivering));
            }
        }
        p.armed_clips.clear();
    }
}

fn default_monitor(p: &FProject, track: &str) -> &'static str {
    match p.tracks.iter().find(|t| t.id == track).map(|t| t.kind.as_str()) {
        Some("sample") => "off",
        _ => "in",
    }
}

/// `clip.get_state` and `sample.peaks` of a clip with a recorded take (`None`: not the recorder's).
pub fn take_reads(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let c = a["clip"].as_str()?;
    let (frames, silent) = *p.takes.get(c)?;
    let clip = p.clips.iter().find(|x| x.id == c)?;
    let fpt = RATE as f64 * 60.0 / (p.tempo.max(1) as f64 * 48.0);
    match cmd {
        "clip.get_state" => {
            let mut v = super::clips::clip_state(p, clip);
            v["frames"] = json!(frames);
            v["sample_rate"] = json!(RATE);
            v["channels"] = json!(2);
            v["path"] = json!(clip.path.clone().unwrap_or_default());
            Some(Ok(v))
        }
        "sample.peaks" => {
            let buckets = a["buckets"].as_i64().unwrap_or(0);
            if !(1..=8192).contains(&buckets) {
                return Some(Err(("invalid_args", format!("buckets: {buckets} is outside 1..8192"))));
            }
            let start = a["start_frame"].as_i64().unwrap_or(0).clamp(0, frames);
            let end = a["end_frame"].as_i64().unwrap_or(frames).clamp(0, frames);
            if end <= start {
                return Some(Err(("invalid_args", format!("the range [{start}, {end}) has no frames"))));
            }
            let level: f32 = if silent { 0.0 } else { 0.5 };
            let n = buckets.min(end - start);
            let vals: Vec<f32> = (0..n).flat_map(|_| [-level, level]).collect();
            let bytes: Vec<u8> = vals.iter().flat_map(|v| v.to_le_bytes()).collect();
            Some(Ok(json!({"format": "f32le", "encoding": "base64", "base64": crate::b64::encode(&bytes), "bytes": bytes.len(), "channels": 1, "channel_order": "mix", "buckets": n, "requested_buckets": buckets,
                "start_frame": start, "end_frame": end, "range_frames": end - start, "frames": frames, "sample_rate": RATE, "clip": c, "path": clip.path.clone().unwrap_or_default(), "source": "clip", "frames_per_tick": fpt,
                "window": {"source_in": 0, "source_out": frames}, "audible": {"source_in": 0, "source_out": frames}, "position_ticks": clip.start, "start_time_offset_ticks": 0, "lead_frames": 0, "reversed": false, "warped": false, "clip_start_frame": 0, "status": "ready"})))
        }
        _ => None,
    }
}

/// `track.list` with each track's monitoring mode, as the engine lists it.
pub fn with_monitor(rec: &Recorder, p: &FProject, mut v: Value) -> Value {
    if let Some(ts) = v["tracks"].as_array_mut() {
        for t in ts {
            let id = t["id"].as_str().unwrap_or("").to_string();
            t["monitor"] = json!(rec.monitor_of(p, &id));
        }
    }
    v
}
