//! The fake engine's W7 commands, part two: punch and record options, the metronome's options,
//! record sources, MIDI arming, retrospective and sampler capture, freeze and bounce, tempo/key detection, stem separation and video. Answers in the real
//! engine's shapes and words (probed on `0.4.0-alpha.8823`, `~/.cache/zene-tmp/rune-w7/p2.out`):
//! the options read back with no arguments and are journalled with them (the metronome's too);
//! an empty punch range is refused; Punch Out with nothing armed is refused; arming and the
//! captures are not journalled; stem separation has no model (offline: nothing is downloaded) and
//! a test puts a fake job in place; video files must exist and `video.window_show` needs the
//! engine's window. `transport.punch_here` gets the play head from the fake's clock as
//! `_position`. A fixture: the real-engine tests are the evidence.

use serde_json::{Value, json};

use super::project::{FProject, Reply};

#[derive(Clone, Debug, PartialEq)]
pub struct FRec {
    /// (begin, end, armed); end 0: no region.
    pub punch: (i64, i64, bool),
    pub count_in: i64,
    pub pre_roll: i64,
    pub mode: String,
    pub metro: Value,
    pub routes: Vec<Value>,
    pub retro: bool,
    pub retro_frames: i64,
    pub midi_retro: bool,
    pub midi_armed: Vec<String>,
    pub frozen: Vec<(String, i64, i64)>,
    pub frozen_bus: Vec<String>,
    pub key: Option<(String, String)>,
    /// Stem jobs a test put in place: `{job_id, state, progress}`.
    pub stem_jobs: Vec<Value>,
    pub video: Vec<Value>,
    pub next_video: i64,
}

impl Default for FRec {
    fn default() -> FRec {
        FRec { punch: (0, 0, false), count_in: 0, pre_roll: 0, mode: "overdub".into(), metro: json!({"accent": true, "level": 1.0, "record_only": false, "sound": "classic"}), routes: Vec::new(), retro: false, retro_frames: 0, midi_retro: false,
            midi_armed: Vec::new(), frozen: Vec::new(), frozen_bus: Vec::new(), key: None, stem_jobs: Vec::new(), video: Vec::new(), next_video: 1 }
    }
}

/// Not journalled (measured): arming, captures, reads that write files.
pub const NOT_JOURNALLED: &[&str] = &["track.set_midi_arm", "record.retro_capture_arm", "midi.retro_capture_arm", "record.retro_capture_to_take", "bounce.in_place", "stem.job_cancel", "video.render_frames", "record.sampler_capture_stop"];

fn bad(m: impl Into<String>) -> (&'static str, String) {
    ("invalid_args", m.into())
}
fn refused(m: impl Into<String>) -> (&'static str, String) {
    ("refused", m.into())
}

fn punch_json(r: &FRec, pos: i64) -> Value {
    json!({"position_ticks": pos, "punch_active": r.punch.2 && pos >= r.punch.0 && pos < r.punch.1, "punch_armed": r.punch.2, "punch_enabled": r.punch.2, "punch_begin": r.punch.0, "punch_end": r.punch.1})
}

fn options_json(r: &FRec) -> Value {
    let label = match r.mode.as_str() { "replace" => "Replace", "keep_history" => "Keep History", _ => "Overdub" };
    json!({"count_in_bars": r.count_in, "pre_roll_bars": r.pre_roll, "mode": r.mode, "mode_label": label, "modes": ["overdub", "replace", "keep_history"], "mode_scope": format!("{label}: what a pass keeps")})
}

fn retro_json(r: &FRec) -> Value {
    json!({"armed": r.retro, "capacity_frames": 1_048_576, "capacity_seconds": 23.777, "retained_frames": r.retro_frames, "window_seconds": r.retro_frames as f64 / 44_100.0, "sample_rate": 44_100, "overwritten_frames": 0})
}

fn video_json(r: &FRec) -> Value {
    json!({"attached": !r.video.is_empty(), "available": true, "clip_count": r.video.len(), "clips": r.video})
}

pub fn track_fields(p: &FProject, t: &str) -> Value {
    match p.w7.rec.frozen.iter().find(|f| f.0 == t) {
        Some((_, a, b)) => json!({"frozen": true, "frozen_audio": format!("/fake/bounces/{t}-frozen.wav"), "frozen_audio_ready": true, "frozen_start_ticks": a, "frozen_end_ticks": b, "frozen_muted_clips": 0}),
        None => json!({"frozen": false, "frozen_audio": "", "frozen_audio_ready": false, "frozen_start_ticks": 0, "frozen_end_ticks": 0, "frozen_muted_clips": 0}),
    }
}

pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let r = &p.w7.rec;
    let empty = a.as_object().is_none_or(|o| o.is_empty());
    Some(Ok(match cmd {
        "transport.punch_get_state" => punch_json(r, a["_position"].as_i64().unwrap_or(0)),
        "transport.record_options" if empty => options_json(r),
        "transport.metronome_options" if empty => r.metro.clone(),
        "record.retro_capture_status" => retro_json(r),
        "midi.retro_capture_status" => json!({"armed": r.midi_retro, "capacity_events": 8192, "events_buffered": 0, "seconds_span": 0, "ticks_span": 0, "client": "fake"}),
        "record.midi_capture_status" => json!({"armed_tracks": r.midi_armed.iter().map(|t| json!({"track": t, "capturing": false, "events": 0, "dropped_events": 0})).collect::<Vec<_>>(), "capacity_events": 4096, "pending": false, "recording": false, "loop_recording": false}),
        "record.sampler_capture_status" => json!({"state": "idle", "frames": 0, "seconds": 0, "target_seconds": 0, "track": "", "max_seconds": 30}),
        "meter.input" => json!({"clipped": false, "peak_left_db": -120, "peak_right_db": -120}),
        "video.get_state" => video_json(r),
        "stem.get_state" => json!({"available": false, "backend": "fake", "error": "Model file not found: /fake/models/stems/htdemucs-fp16.onnx (set LMMS_STEM_MODEL or drop the model into the model directory)", "model_present": false, "qualities": ["fast", "standard", "high"], "jobs": {"known": r.stem_jobs.len()}}),
        "stem.model_get_state" => json!({"present": false, "dir": "/fake/models/stems", "download_allowed": false, "download_reason": "offline mode (LMMS_STEM_OFFLINE is set): nothing is fetched", "spec": {"name": "htdemucs-fp16", "size_bytes": 165_612_636, "license": "MIT", "model_card_url": "https://huggingface.co/StemSplitio/htdemucs-onnx"}}),
        "stem.job_status" => json!({"count": r.stem_jobs.len(), "jobs": r.stem_jobs, "running": r.stem_jobs.iter().filter(|j| j["state"] == "running").count()}),
        "detect.get_state" => json!({"key": match &r.key { Some((t, s)) => json!({"present": true, "tonic": t, "scale": s}), None => json!({"present": false}) }}),
        "detect.analyze" => json!({"path": a["path"], "tempo": {"bpm": 120.0}, "key": {"tonic": "A", "scale": "minor"}}),
        _ => return None,
    }))
}

fn track_name(p: &FProject, t: &str) -> Result<String, (&'static str, String)> {
    p.tracks.iter().find(|x| x.id == t).map(|x| x.name.clone()).ok_or(("not_found", format!("no track '{t}'")))
}

pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let end = p.clips.iter().map(|c| c.start + c.length).max().unwrap_or(0).max(1).saturating_add(191) / 192 * 192;
    let snap = p.clone();
    let r = &mut p.w7.rec;
    let pos = a["_position"].as_i64().unwrap_or(0);
    let track = a["track"].as_str().unwrap_or("");
    let out: Reply = match cmd {
        "transport.punch_set" => {
            let (b, e) = (a["start"].as_i64().unwrap_or(0), a["end"].as_i64().unwrap_or(0));
            if e <= b {
                return Some(Err(bad("'end' must be past 'start': an empty punch region captures nothing, so it is refused rather than armed")));
            }
            r.punch = (b, e, a["enabled"].as_bool().unwrap_or(true));
            Ok(punch_json(r, pos))
        }
        "transport.punch_here" if a["edge"] == "in" => {
            r.punch = (pos, end, true);
            Ok(punch_json(r, pos))
        }
        "transport.punch_here" if !r.punch.2 => Err(refused("no punch region is armed")),
        "transport.punch_here" => {
            r.punch = if pos > r.punch.0 { (r.punch.0, pos, true) } else { (0, 0, false) };
            Ok(punch_json(r, pos))
        }
        "transport.punch_clear" if r.punch.1 == 0 => Err(refused("there is no punch region to clear")),
        "transport.punch_clear" => {
            r.punch = (0, 0, false);
            Ok(punch_json(r, pos))
        }
        "transport.record_options" => {
            for (k, max) in [("count_in_bars", 4), ("pre_roll_bars", 8)] {
                if let Some(v) = a[k].as_i64().filter(|v| *v > max) {
                    return Some(Err(bad(format!("{k}: {v} is above the maximum {max}"))));
                }
            }
            r.count_in = a["count_in_bars"].as_i64().unwrap_or(r.count_in);
            r.pre_roll = a["pre_roll_bars"].as_i64().unwrap_or(r.pre_roll);
            r.mode = a["mode"].as_str().map_or(r.mode.clone(), String::from);
            Ok(options_json(r))
        }
        "transport.metronome_options" => {
            for k in ["level", "sound", "accent", "record_only"] {
                if !a[k].is_null() {
                    r.metro[k] = a[k].clone();
                }
            }
            Ok(r.metro.clone())
        }
        "record.route_source" => {
            r.routes.push(a.clone());
            Ok(json!({"route": a["route"], "side": a["side"].as_str().unwrap_or("left"), "source": a["source"].as_str().unwrap_or("input")}))
        }
        "track.set_midi_arm" => {
            let on = a["armed"].as_bool().unwrap_or(false);
            let had = r.midi_armed.contains(&track.to_string());
            r.midi_armed.retain(|t| t != track);
            if on {
                r.midi_armed.push(track.into());
            }
            Ok(json!({"armed": on, "capturing": false, "changed": had != on, "track": track}))
        }
        "record.retro_capture_arm" => {
            r.retro = a["armed"].as_bool().unwrap_or(!r.retro);
            Ok(retro_json(r))
        }
        "midi.retro_capture_arm" => {
            r.midi_retro = a["armed"].as_bool().unwrap_or(!r.midi_retro);
            Ok(json!({"armed": r.midi_retro, "changed": true}))
        }
        "record.retro_capture_to_take" if r.retro_frames == 0 => Err(refused("the retained window holds no frames: nothing was captured while the capture was armed")),
        "record.retro_capture_to_take" => Ok(json!({"file": a["file"], "frames": r.retro_frames, "sample_rate": 44_100})),
        "midi.retro_capture_to_clip" => Err(("not_found", "the capture window is empty: nothing has been recorded. Arm the capture with midi.retro_capture_arm and play".into())),
        "record.midi_capture_commit" => Err(("not_found", "no captured MIDI is waiting".into())),
        "record.sampler_capture" => Err(refused(format!("track {track} carries no instrument: load AudioFileProcessor or SlicerT first"))),
        _ => return freeze_etc(p, &snap, cmd, a),
    };
    Some(out)
}

fn freeze_etc(p: &mut FProject, snap: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let track = a["track"].as_str().unwrap_or("");
    let last = |t: &str| snap.clips.iter().filter(|c| c.track == t).map(|c| c.start + c.length).max();
    let r: Reply = (|| match cmd {
        "freeze.track" | "freeze.region" | "bounce.in_place" | "bounce.land" => {
            let name = track_name(snap, track)?;
            let end = last(track).ok_or(refused("the track has no clips: there is nothing to render"))?;
            let (b, e) = if cmd == "freeze.region" { (a["start"].as_i64().unwrap_or(0), a["end"].as_i64().unwrap_or(0)) } else { (0, end) };
            match cmd {
                "bounce.in_place" => Ok(json!({"path": a["out"].as_str().unwrap_or("/fake/bounces/b.wav"), "frames": ((e - b) as f64 * super::w7::fpt(snap)) as i64, "end_ticks": e, "sample_rate": 44_100})),
                "bounce.land" => {
                    let id = p.add_track("sample", &format!("{name} (bounce)"));
                    Ok(json!({"landed_track": id, "end_ticks": e, "sample_rate": 44_100}))
                }
                _ => {
                    p.w7.rec.frozen.retain(|f| f.0 != track);
                    p.w7.rec.frozen.push((track.into(), b, e));
                    Ok(json!({"track": track, "frozen": true, "start_ticks": b, "end_ticks": e, "audio_ready": true}))
                }
            }
        }
        "freeze.unfreeze" => {
            if !p.w7.rec.frozen.iter().any(|f| f.0 == track) {
                return Err(refused(format!("{track} is not frozen")));
            }
            p.w7.rec.frozen.retain(|f| f.0 != track);
            Ok(json!({"track": track, "frozen": false}))
        }
        "freeze.tracks" => {
            let ts: Vec<String> = a["tracks"].as_array().map(|v| v.iter().filter_map(|x| x.as_str().map(String::from)).collect()).unwrap_or_default();
            if let Some(t) = ts.iter().find(|t| last(t).is_none()) {
                return Err(refused(format!("{t}: the track has no clips: there is nothing to render; no track was frozen")));
            }
            for t in &ts {
                p.w7.rec.frozen.push((t.clone(), 0, last(t).unwrap_or(0)));
            }
            Ok(json!({"task": 1, "tracks": ts}))
        }
        "detect.apply" => Err(refused(format!("no tempo was found in `{}`", a["path"].as_str().unwrap_or("")))),
        "stem.job_start" => Err(refused("Model file not found: /fake/models/stems/htdemucs-fp16.onnx")),
        "stem.job_cancel" | "stem.tracks_create" => stem(p, cmd, a),
        _ => video(p, cmd, a).unwrap_or_else(|| Err(("not_found", String::new()))),
    })();
    if matches!(&r, Err((k, m)) if *k == "not_found" && m.is_empty()) {
        return None;
    }
    Some(r)
}

fn stem(p: &mut FProject, cmd: &str, a: &Value) -> Reply {
    let id = a["job_id"].as_i64().unwrap_or(0);
    let i = p.w7.rec.stem_jobs.iter().position(|j| j["job_id"] == id).ok_or(("not_found", format!("no stem job with id {id} was issued by this instance")))?;
    if cmd == "stem.job_cancel" {
        p.w7.rec.stem_jobs[i]["state"] = json!("cancelled");
        return Ok(p.w7.rec.stem_jobs[i].clone());
    }
    if p.w7.rec.stem_jobs[i]["state"] != "completed" {
        return Err(refused(format!("stem job {id} is not completed")));
    }
    let name = a["name"].as_str().unwrap_or("Stems").to_string();
    let tracks: Vec<String> = ["drums", "bass", "other", "vocals"].iter().map(|s| p.add_track("sample", &format!("{name} - {s}"))).collect();
    Ok(json!({"job_id": id, "tracks": tracks}))
}

fn video(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let r = &mut p.w7.rec;
    let none = || ("not_found", "no video is attached to the project (video.attach)".to_string());
    Some((|| match cmd {
        "video.clip_add" | "video.attach" => {
            let path = a["path"].as_str().unwrap_or("");
            if !std::path::Path::new(path).is_file() {
                return Err(("not_found", format!("no file '{path}'")));
            }
            if cmd == "video.attach" {
                r.video.clear();
            }
            let id = format!("video-{}", r.next_video);
            r.next_video += 1;
            let off = a["offset"].as_i64().unwrap_or(0);
            // W13: `end`, the picture's size and `has_audio` as the engine answers them (2 s are 192 ticks at 120).
            r.video.push(json!({"id": id, "path": path, "exists": true, "offset": off, "end": off + 192, "offset_seconds": off as f64 / 96.0, "fps": 25.0, "duration": 2.0, "width": 64, "height": 48, "has_audio": true}));
            Ok(json!({"clip": id, "clip_count": r.video.len()}))
        }
        "video.clip_remove" | "video.set_offset" => {
            let id = a["clip"].as_str().unwrap_or("");
            let i = r.video.iter().position(|v| v["id"] == id).ok_or(("not_found", format!("no video clip '{id}'")))?;
            if cmd == "video.clip_remove" {
                r.video.remove(i);
            } else {
                let off = a["offset"].as_i64().unwrap_or(0);
                if off < 0 {
                    return Err(("invalid_args", format!("offset: {off} is below the minimum 0")));
                }
                r.video[i]["offset"] = json!(off);
                r.video[i]["end"] = json!(off + 192);
                r.video[i]["offset_seconds"] = json!(off as f64 / 96.0);
            }
            Ok(video_json(r))
        }
        "video.detach" if r.video.is_empty() => Err(none()),
        "video.detach" => {
            r.video.clear();
            Ok(video_json(r))
        }
        "video.extract_audio" if r.video.is_empty() => Err(none()),
        "video.window_show" => Err(("requires", "command 'video.window_show' requires an interface: this instance has no main window".into())),
        "video.render_frames" => Ok(json!({"count": 0, "frames": [], "fps": 25})),
        _ => Err(("not_found", String::new())),
    })())
}
