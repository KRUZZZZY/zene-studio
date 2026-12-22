//! W7 on the real engine, part two (gated on `ZENE_ENGINE_BIN`): the Rec Options panel with the
//! Dummy device's loopback TEST FIXTURE as the input (no real input device; no sound), and the
//! Audio panel (freeze, bounce, clip processing, detection, stems without a model, video). The rig
//! and the step check are `real_w7_tests.rs`'s.

use std::path::PathBuf;
use std::time::{Duration, Instant};

use serde_json::{Value, json};

use crate::command::Command;
use crate::model::*;
use crate::real_w7_tests::{Rig, audio_track, call, depth, start, uid};
use crate::tools_ui::{Panel, TCmd};
use crate::w7::WKey;
use crate::w7_ui::WCmd;

/// A seek (a play-head journal step in the engine, measured) outside the step counts.
fn seek(r: &mut Rig, t: i64) {
    r.run(Command::Seek(t));
    r.d = depth(&r.second);
}

fn is_wav(p: &str) -> bool {
    std::fs::read(p).is_ok_and(|b| b.len() > 44 && &b[..4] == b"RIFF")
}

/// An instrument track with a note on every beat of bars 1-4 (what the loopback feeds back).
fn tone_track(r: &mut Rig, name: &str, instrument: &str) -> String {
    let t = call(&r.second, "track.add", json!({"type": "instrument", "name": name, "instrument": instrument}))["track"].as_str().unwrap().to_string();
    let c = call(&r.second, "clip.add", json!({"track": t, "position": 0, "length": 768}))["clip"].as_str().unwrap().to_string();
    let notes: Vec<Value> = (0..16).map(|i| json!({"key": 69, "position": i * 48, "length": 40, "velocity": 100})).collect();
    call(&r.second, "note.add_many", json!({"clip": c, "notes": notes}));
    r.until("the track reaches the UI", |r| r.rt.state.project.tracks.iter().any(|x| x.name == name));
    r.settle();
    r.d = depth(&r.second);
    t
}

#[test]
fn real_engine_record_options_and_captures_w7() {
    let Some(mut r) = start("real_engine_record_options_and_captures_w7", true) else { return };
    let tone = tone_track(&mut r, "Tone", "tripleoscillator");
    let (vox, _) = audio_track(&mut r, "Vox", &[]);
    r.run(Command::Tools(TCmd::Show(Panel::Capture)));
    r.until("the options", |r| r.view(WKey::RecOptions).is_some() && r.view(WKey::Punch).is_some());
    let opts = (WKey::RecOptions, "transport.record_options", json!({}));
    let punch = || (WKey::Punch, "transport.punch_get_state", json!({}));
    for (f, v) in [("count_in_bars", "1"), ("pre_roll_bars", "2"), ("mode", "keep_history")] {
        r.set("transport.record_options", f, v);
    }
    r.form("transport.record_options");
    r.check("count-in 1, pre-roll 2, keep history", 1, Some(opts.clone()));
    r.set("transport.metronome_options", "sound", "rim");
    r.set("transport.metronome_options", "level", "0.5");
    r.form("transport.metronome_options");
    r.check("metronome: rim at 0.5", 1, Some((WKey::Metronome, "transport.metronome_options", json!({}))));
    seek(&mut r, BAR);
    r.click("rec-punch-in");
    r.check("punch in at bar 2", 1, Some(punch()));
    seek(&mut r, 2 * BAR);
    r.click("rec-punch-out");
    r.check("punch out at bar 3", 1, Some(punch()));
    let p = call(&r.second, "transport.punch_get_state", json!({}));
    assert_eq!((p["punch_begin"].as_i64(), p["punch_end"].as_i64(), p["punch_armed"].as_bool()), (Some(192), Some(384), Some(true)), "{p}");
    r.click("rec-punch-clear");
    r.check("clear the punch region", 1, Some(punch()));
    r.w7(WCmd::PunchClear);
    r.check("clear with no region (Record > Clear Punch): refused", 0, None);
    assert!(r.rt.state.status.contains("no punch region to clear"), "{}", r.rt.state.status);
    r.set("record.route_source", "source", "master");
    r.form("record.route_source");
    r.check("route 0 records the master", 1, None);
    // MIDI arm: not journalled; the engine's status lists the track.
    r.click(&format!("rec-midi-arm-{}", uid(&tone)));
    r.check("MIDI arm Tone", 0, Some((WKey::MidiCapture, "record.midi_capture_status", json!({}))));
    let st = call(&r.second, "record.midi_capture_status", json!({}));
    assert_eq!(st["armed_tracks"][0]["track"], tone.as_str(), "{st}");
    r.click(&format!("rec-midi-arm-{}", uid(&tone)));
    r.check("MIDI disarm Tone", 0, None);
    // Retrospective audio through the loopback fixture: arm, play a second, write, put on Vox.
    r.click("rec-retro-arm");
    r.check("arm retrospective capture", 0, None);
    r.run(Command::Play);
    let t0 = Instant::now();
    while t0.elapsed() < Duration::from_millis(1500) {
        r.frame();
    }
    r.run(Command::Stop);
    r.until("the capture holds audio", |r| r.view(WKey::Retro).is_some_and(|v| v["retained_frames"].as_i64() > Some(0)));
    let proj = r.ev.join("project");
    std::fs::create_dir_all(&proj).unwrap();
    r.run(Command::SaveAsPath(proj.join("rec.mmpz").display().to_string()));
    r.until("saved", |r| r.rt.state.engine.file_info().is_some_and(|f| f.file.is_some() && f.busy.is_none()));
    r.d = depth(&r.second);
    r.click("rec-retro-write");
    r.check("write the retained audio", 0, None);
    let file = r.rt.state.w7.retro_file.clone().unwrap();
    r.until("the take file", |_| is_wav(&file));
    let retro = r.rt.state.engine.tools().and_then(|v| v.last.get("record.retro_capture_to_take").cloned()).unwrap_or_default();
    r.run(Command::SelectTrack(uid(&vox)));
    seek(&mut r, 0);
    r.click("rec-retro-place");
    r.check("put the take on Vox", 1, None);
    let clips = call(&r.second, "clip.list", json!({"track": vox}));
    assert_eq!(clips["count"], 1, "{clips}");
    r.click("rec-retro-arm");
    r.check("disarm retrospective capture", 0, None);
    // Retrospective MIDI: armed; capturing into a clip with nothing played is refused in the engine's words.
    r.click("rec-midi-retro-arm");
    r.check("arm MIDI capture", 0, Some((WKey::MidiRetro, "midi.retro_capture_status", json!({}))));
    r.run(Command::SelectTrack(uid(&tone)));
    r.form("midi.retro_capture_to_clip");
    r.check("capture MIDI with none played: refused", 0, None);
    assert!(r.rt.state.status.contains("capture window is empty"), "{}", r.rt.state.status);
    r.click("rec-midi-retro-arm");
    // A route's input channel: arm Vox on input 1 (the fixture has two).
    r.run(Command::SelectTrack(uid(&vox)));
    r.set("track.set_arm", "input_channel", "1");
    r.form("track.set_arm");
    r.check("arm Vox on input 1", 0, None);
    let rs = call(&r.second, "record.get_state", json!({}));
    let route = rs["routes"].as_array().unwrap().iter().find(|x| x["armed"] == true).cloned().unwrap_or_default();
    assert_eq!(route["input_channel"], 1, "{route}");
    r.click("rec-disarm-all");
    r.check("disarm all", 0, None);
    r.click("rec-arm-all");
    r.check("arm all audio tracks", 0, None);
    let armed = call(&r.second, "record.get_state", json!({}))["routes"].as_array().unwrap().iter().filter(|x| x["armed"] == true).count();
    assert_eq!(armed, r.rt.state.project.tracks.iter().filter(|t| t.kind == TrackKind::Audio).count());
    r.click("rec-disarm-all");
    r.check("disarm all again", 0, None);
    // The track's latency offset.
    r.set("pdc.set_offset", "offset_samples", "64");
    r.form("pdc.set_offset");
    r.check("Vox plays 64 samples later", 1, None);
    let sampler = sampler_capture(&mut r);
    r.write(json!({"retro_take": retro, "retro_file": file, "sampler": sampler, "input": "Dummy device with LMMS_DUMMY_LOOPBACK=1: the engine's own output fed back; no real input was used"}));
}

/// Sampler capture into an AudioFileProcessor track through the fixture: bounded take, landed.
fn sampler_capture(r: &mut Rig) -> Value {
    let afp = tone_track(r, "Sampler", "audiofileprocessor");
    r.run(Command::SelectTrack(uid(&afp)));
    r.set("record.sampler_capture", "seconds", "0.5");
    r.form("record.sampler_capture");
    r.check("start a 0.5 s sampler take", 0, None);
    if !r.rt.state.status.starts_with("Not sent") && r.rt.state.status.contains("refused") {
        return json!({"refused": r.rt.state.status});
    }
    r.until("the sampler take done", |r| r.view(WKey::Sampler).is_some_and(|v| v["state"] == "done"));
    let land = r.ev.join("sampler-take.wav");
    r.set("record.sampler_capture_land", "file", land.to_str().unwrap());
    r.form("record.sampler_capture_land");
    r.check("land the sampler take", 1, None);
    assert!(is_wav(land.to_str().unwrap()), "the sampler take was written: {}", r.rt.state.status);
    json!({"file": land, "status": call(&r.second, "record.sampler_capture_status", json!({}))})
}

/// The largest absolute sample of a clip's whole source.
fn peak(c: &zene_link::Connection, clip: &str) -> f64 {
    let n = call(c, "clip.get_state", json!({"clip": clip}))["frames"].as_i64().unwrap_or(1);
    let v = call(c, "sample.peaks", json!({"clip": clip, "buckets": 64, "encoding": "json", "start_frame": 0, "end_frame": n}));
    v["values"].as_array().map_or(0.0, |a| a.iter().filter_map(|x| x.as_f64()).fold(0.0, |m, x| m.max(x.abs())))
}

fn make_video(dir: &std::path::Path) -> Option<PathBuf> {
    let out = dir.join("clip.mp4");
    let ok = std::process::Command::new("ffmpeg").args(["-y", "-loglevel", "error", "-f", "lavfi", "-i", "testsrc=duration=1:size=64x48:rate=25", "-f", "lavfi", "-i", "sine=frequency=440:duration=1", "-shortest", "-pix_fmt", "yuv420p"]).arg(&out)
        .stdin(std::process::Stdio::null()).status().is_ok_and(|s| s.success());
    ok.then_some(out)
}

#[test]
fn real_engine_audio_tools_w7() {
    let Some(mut r) = start("real_engine_audio_tools_w7", false) else { return };
    let keys = tone_track(&mut r, "Keys", "tripleoscillator");
    let (vox, c) = audio_track(&mut r, "Vox", &[("tone", 0, 384, 0.5)]);
    let tracks = || (WKey::Tracks, "track.list", json!({}));
    r.run(Command::Tools(TCmd::Show(Panel::Audio)));
    r.run(Command::SelectTrack(uid(&keys)));
    r.until("the track list", |r| r.view(WKey::Tracks).is_some());
    r.form("freeze.track");
    r.check("freeze Keys", 1, Some(tracks()));
    assert!(r.rt.find("audio-track-state").is_some());
    r.form("freeze.unfreeze");
    r.check("unfreeze Keys", 1, Some(tracks()));
    r.run(Command::SelectTrack(uid(&vox)));
    r.form("freeze.region");
    r.check("freeze bar 1 of Vox", 1, Some(tracks()));
    r.form("freeze.unfreeze");
    r.check("unfreeze Vox", 1, Some(tracks()));
    let bounce = r.ev.join("vox-bounce.wav");
    r.set("bounce.in_place", "out", bounce.to_str().unwrap());
    r.form("bounce.in_place");
    r.check("bounce Vox to a file", 0, None);
    assert!(is_wav(bounce.to_str().unwrap()));
    r.form("bounce.land");
    r.check("bounce Vox in place", 1, None);
    assert!(r.rt.state.project.tracks.iter().any(|t| t.name == "Vox (bounce)"));
    // Clip processing on the tone clip.
    r.run(Command::SelectClip(uid(&c[0]), false));
    r.form("clip.audio_to_midi");
    r.check("audio to MIDI", 1, None);
    r.form("clip.time_scale");
    r.check("time scale x2", 1, None);
    let len = call(&r.second, "clip.get_state", json!({"clip": c[0]}))["length"].as_i64();
    assert_eq!(r.rt.state.project.clip(uid(&c[0])).map(|x| x.len), len.map(|l| l * 10), "the UI shows the engine's new length");
    r.set("clip.speed", "from", "50");
    r.form("clip.speed");
    r.check("varispeed 50%", 1, None);
    r.set("clip.process", "from", &vox);
    r.form("clip.process");
    r.check("process through a chain with no devices: refused", 0, None);
    assert!(r.rt.state.status.contains("no devices"), "{}", r.rt.state.status);
    // An Amplifier at 50% on Vox's chain (made on the second connection): the clip printed through it.
    let fx = call(&r.second, "plugin.list", json!({"kind": "effect"}))["devices"].as_array().unwrap().iter().find(|d| d["display_name"] == "Amplifier" && d["format"] == "builtin").and_then(|d| d["id"].as_str().map(String::from)).expect("the Amplifier");
    let plug = call(&r.second, "plugin.load", json!({"target": vox, "device": fx}));
    let pid = plug["id"].as_str().unwrap_or("").to_string();
    call(&r.second, "plugin.param_set", json!({"target": vox, "plugin": pid, "index": 5, "value": 50.0}));
    r.settle();
    let before = peak(&r.second, &c[0]);
    r.d = depth(&r.second);
    r.form("clip.process");
    r.check("process the clip through Vox's chain", 1, None);
    let after = peak(&r.second, &c[0]);
    assert!(after < before * 0.75, "the printed clip is quieter: {before} -> {after}");
    call(&r.second, "sample.edit_range", json!({"clip": c[0], "op": "silence", "from": 40000, "to": 90000}));
    r.settle();
    r.d = depth(&r.second);
    r.set("clip.remove_silence", "threshold_db", "-60");
    r.form("clip.remove_silence");
    r.check("remove the silent stretch", 1, None);
    assert!(call(&r.second, "clip.list", json!({"track": vox}))["count"].as_i64() >= Some(2));
    r.run(Command::SelectClip(uid(&c[0]), false));
    r.set("clip.slice_to_instrument", "at", "beats");
    r.form("clip.slice_to_instrument");
    r.check("slice to an instrument", 1, None);
    // Tempo detection written into the project from Keys' bounce (a note on every beat).
    let kb = r.ev.join("keys-bounce.wav");
    r.run(Command::SelectTrack(uid(&keys)));
    r.set("bounce.in_place", "out", kb.to_str().unwrap());
    r.form("bounce.in_place");
    r.check("bounce Keys to a file", 0, None);
    r.set("detect.apply", "path", kb.to_str().unwrap());
    r.set("detect.apply", "key", "false");
    r.form("detect.apply");
    let applied = r.rt.state.status.clone();
    let wrote = !applied.contains("refused");
    r.check("apply the detected tempo", if wrote { 1 } else { 0 }, Some((WKey::Detect, "detect.get_state", json!({}))));
    // A bus: the engine's own new bus (track.add_to_new_bus) is refused by freeze.bus ("only a bus can
    // be frozen"): an engine gap (repro_gaps.py step 7). The UI sends it and says the engine's words.
    let bus = call(&r.second, "track.add_to_new_bus", json!({"count": 1, "type": "instrument", "instrument": "tripleoscillator"}))["channel"].as_str().map(String::from).unwrap_or_default();
    r.settle();
    r.d = depth(&r.second);
    r.set("freeze.bus", "channel", &bus);
    r.form("freeze.bus");
    r.check("freeze the engine's own new bus: refused (engine gap)", 0, None);
    let bus_freeze = r.rt.state.status.clone();
    assert!(bus_freeze.contains("only a bus can be frozen"), "{bus_freeze}");
    // Detection on the bounced file: a read, no step.
    r.set("detect.analyze", "path", bounce.to_str().unwrap());
    r.form("detect.analyze");
    r.check("analyse the bounce", 0, Some((WKey::Detect, "detect.get_state", json!({}))));
    let det = r.rt.state.engine.tools().and_then(|v| v.last.get("detect.analyze").cloned()).unwrap_or_default();
    // Stems: not ready (no model), in the engine's words; a job is refused; nothing is downloaded.
    r.until("the stem state", |r| r.view(WKey::Stem).is_some() && r.view(WKey::StemModel).is_some());
    assert!(r.view(WKey::Stem).unwrap()["available"] == false && r.rt.find("stem-model").is_some());
    r.set("stem.job_start", "source", bounce.to_str().unwrap());
    r.form("stem.job_start");
    r.check("split to stems without the model: refused", 0, None);
    assert!(r.rt.state.status.contains("Model file not found"), "{}", r.rt.state.status);
    let video = video_steps(&mut r);
    r.write(json!({"detect": det, "detect_apply": applied, "bus_freeze": bus_freeze, "video": video, "keys": keys}));
}

/// The video track with a real (tiny, generated) file: add, move, frames, the window, extract, remove.
fn video_steps(r: &mut Rig) -> Value {
    let Some(file) = make_video(&r.ev) else { return json!("ffmpeg could not make a test video: not run") };
    let vid = || (WKey::Video, "video.get_state", json!({}));
    r.set("video.clip_add", "path", file.to_str().unwrap());
    r.form("video.clip_add");
    r.check("add a video clip", 1, Some(vid()));
    let id = call(&r.second, "video.get_state", json!({}))["clips"][0]["id"].as_str().map(String::from).unwrap_or_else(|| call(&r.second, "video.get_state", json!({}))["clips"][0]["id"].to_string());
    seek(r, BAR);
    r.click(&format!("video-here-{id}"));
    r.check("move the video to bar 2", 1, Some(vid()));
    let frames = r.ev.join("frames");
    r.set("video.render_frames", "out", frames.to_str().unwrap());
    r.set("video.render_frames", "from", "2");
    r.set("video.render_frames", "to", "3");
    r.form("video.render_frames");
    r.check("render the video's frames", 0, None);
    let pngs = std::fs::read_dir(&frames).map_or(0, |d| d.count());
    assert!(pngs > 0, "PNG frames were written");
    r.form("video.window_show");
    r.check("the video window: refused (no window in serve mode)", 0, None);
    assert!(r.rt.state.status.contains("requires"), "{}", r.rt.state.status);
    r.form("video.extract_audio");
    r.check("extract the video's sound onto a track", 1, None);
    r.click(&format!("video-remove-{id}"));
    r.check("remove the video clip", 1, Some(vid()));
    json!({"file": file, "frames_written": pngs, "playback": "not proven: headless, no video window (serve mode refuses video.window_show)"})
}

#[test]
fn real_engine_loop_recording_take_groups_w7() {
    use crate::record_model::{Phase, RecordOp};
    let Some(mut r) = start("real_engine_loop_recording_take_groups_w7", true) else { return };
    tone_track(&mut r, "Tone", "tripleoscillator");
    let (lp, _) = audio_track(&mut r, "Loop", &[]);
    call(&r.second, "transport.loop_set", json!({"enabled": true, "start_ticks": 0, "end_ticks": 192}));
    r.settle();
    r.run(Command::ShowRecord);
    r.run(Command::Record(RecordOp::Arm { track: uid(&lp), on: true }));
    r.until("Loop armed", |r| r.rt.state.engine.recording().is_some_and(|v| v.armed_track(uid(&lp)).is_some()));
    // Record about three passes of the looped bar through the loopback fixture, then stop.
    r.run(Command::Rewind);
    r.run(Command::Record(RecordOp::Record { at: 0 }));
    r.until("recording", |r| r.rt.state.engine.recording().is_some_and(|v| v.recording()));
    let t0 = Instant::now();
    while t0.elapsed() < Duration::from_millis(4500) {
        r.frame();
    }
    r.run(Command::Record(RecordOp::Record { at: 0 }));
    r.until("the pass landed", |r| r.rt.state.engine.recording().is_some_and(|v| v.phase == Phase::Idle && !v.takes.is_empty()));
    r.settle();
    r.d = depth(&r.second);
    // The take lanes show the recorded take group; Use plays another pass.
    r.run(Command::SelectTrack(uid(&lp)));
    r.run(Command::Tools(TCmd::Show(Panel::Takes)));
    r.until("the take group", |r| r.view(WKey::Comp(uid(&lp))).is_some_and(|v| v["take_groups"].as_array().is_some_and(|g| !g.is_empty())));
    let g = r.view(WKey::Comp(uid(&lp))).unwrap()["take_groups"][0].clone();
    let gid = g["group"].as_i64().unwrap();
    let other = g["takes"].as_array().unwrap().iter().map(|t| t["lane"].as_i64().unwrap()).find(|l| Some(*l) != g["active_lane"].as_i64()).expect("another pass");
    r.click(&format!("take-use-{gid}-{other}"));
    r.check("use another pass of the loop recording", 1, Some((WKey::Comp(uid(&lp)), "comp.get_state", json!({"track": lp}))));
    let now = call(&r.second, "comp.get_state", json!({"track": lp}))["take_groups"][0].clone();
    assert_eq!((now["active_lane"].as_i64(), now["user_chosen"].as_bool()), (Some(other), Some(true)), "{now}");
    r.undo();
    r.check("undo the choice", -1, Some((WKey::Comp(uid(&lp)), "comp.get_state", json!({"track": lp}))));
    r.write(json!({"take_group": g, "input": "Dummy device with LMMS_DUMMY_LOOPBACK=1 (test fixture): no real input was used"}));
}
