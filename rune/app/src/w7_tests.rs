//! W7 (recording, takes and audio editing), headless, against the in-process fake engine (which
//! mirrors the real engine's probed replies): the drawn take lanes (a swipe comps one range as one
//! step, a boundary drag moves it, the keyboard comps a marked range, audition is no step), the
//! drawn sample editor (a selection, range edits and bakes as one step each, a refusal kept in the
//! engine's words, warp markers added by double-click, dragged and deleted), the Rec Options panel
//! (record options, punch, MIDI arming, captures, arm all) and the Audio panel (freeze, bounce,
//! stems with a fake job and no model, video), and the accessibility of each. The real engine is
//! `real_w7_tests.rs`.

use std::time::{Duration, Instant};

use serde_json::{Value, json};
use zene_link::fake::project::FProject;

use crate::arrange_tests::on_engine::{Rig, collect};
use crate::command::Command;
use crate::model::*;
use crate::tools::ToolKey;
use crate::tools_ui::{Panel, TCmd};
use crate::w7::WKey;
use crate::w7_ui::WCmd;

/// Vox (audio: two one-bar takes of the same file at bar 1), Keys (instrument), free overlap.
fn song() -> FProject {
    let mut p = FProject::with_tracks(&[], 120);
    p.overlap = "free".into();
    let vox = p.edit("track.add", &json!({"type": "sample", "name": "Vox"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
    p.edit("track.add", &json!({"type": "instrument", "name": "Keys"})).unwrap();
    for _ in 0..2 {
        p.edit("clip.import_file", &json!({"path": "/fake/factory-samples/Kick Loop.wav", "track": vox, "position": 0})).unwrap();
    }
    p.modified = false;
    p
}

fn wait(r: &mut Rig, what: &str, f: impl Fn(&Rig) -> bool) {
    let t0 = Instant::now();
    while !f(r) {
        assert!(t0.elapsed() < Duration::from_secs(10), "timed out waiting for {what}; status {:?}", r.rt.state.status);
        r.frames(1);
    }
}

fn view(r: &Rig, k: WKey) -> Option<Value> {
    r.rt.state.engine.tools().and_then(|v| v.get(&ToolKey::W7(k)).cloned())
}

fn last_req(r: &Rig, cmd: &str) -> Value {
    r.fe.requests().into_iter().rfind(|q| q["cmd"] == cmd).unwrap_or_else(|| panic!("no {cmd} sent"))["args"].clone()
}

/// The newest request of `cmd` with arguments (the options' reads have none).
fn last_set(r: &Rig, cmd: &str) -> Value {
    r.fe.requests().into_iter().rfind(|q| q["cmd"] == cmd && q["args"].as_object().is_some_and(|o| !o.is_empty())).unwrap_or_else(|| panic!("no {cmd} with arguments sent"))["args"].clone()
}

/// A press on a control in a scrolling panel: focused first (which scrolls it into view).
fn press(r: &mut Rig, k: &str) {
    let k2 = k.to_string();
    r.rt.update(move |_, tx| tx.focus(&k2, true));
    r.frames(2);
    r.click(k, false);
}

fn show(r: &mut Rig, p: Panel) {
    r.run(Command::Tools(TCmd::Show(p)));
    r.settle();
}

fn names(r: &Rig, prefix: &[&str]) -> Vec<String> {
    let tree = r.rt.accessibility_json();
    let mut out = Vec::new();
    collect(&tree, &mut out);
    out.iter().filter(|n| n["key"].as_str().is_some_and(|k| prefix.iter().any(|p| k.starts_with(p))) && n["actions"].as_array().is_some_and(|a| a.iter().any(|x| x == "focus")) && n["name"].as_str().unwrap_or("").is_empty())
        .map(|n| n["key"].as_str().unwrap_or("").to_string()).collect()
}

fn takes_rig() -> (Rig, TrackId, ClipId, ClipId) {
    let mut r = Rig::new(song());
    r.settle();
    let vox = r.track("Vox").id;
    let clips: Vec<ClipId> = r.rt.state.project.clips.iter().filter(|c| c.track == vox).map(|c| c.id).collect();
    r.run(Command::SelectTrack(vox));
    show(&mut r, Panel::Takes);
    wait(&mut r, "the comp state", |r| view(r, WKey::Comp(vox)).is_some());
    (r, vox, clips[0], clips[1])
}

#[test]
fn take_lanes_are_drawn_and_a_swipe_comps_one_range_as_one_step() {
    let (mut r, vox, a, b) = takes_rig();
    r.click("takes-add", false);
    r.settle();
    r.click("takes-add", false);
    r.settle();
    wait(&mut r, "two lanes", |r| view(r, WKey::Comp(vox)).is_some_and(|v| v["lane_count"] == 2));
    // Put each take on its lane: select the clip, press the lane's Put.
    for (clip, lane) in [(a, 0), (b, 1)] {
        r.run(Command::SelectClip(clip, false));
        r.settle();
        r.click(&format!("take-assign-{lane}"), false);
        r.settle();
    }
    wait(&mut r, "lane 1 holds b", |r| view(r, WKey::Comp(vox)).is_some_and(|v| v["lanes"][1]["takes"] == json!([format!("clip-{b}")])));
    r.run(Command::SelectTrack(vox));
    r.settle();
    // A swipe along lane 1 over its first half: one comp.select at the release, snapped, one step.
    let (depth, selects) = (r.fe.undo_depth(), r.fe.count("comp.select"));
    let strip = r.rt.presented("take-lane-1").expect("lane 1 is drawn").0;
    let during = {
        let from = (strip[0] + 2.0, strip[1] + strip[3] / 2.0);
        r.drag(from, (strip[2] * 0.12, 0.0), false)
    };
    let _ = during;
    r.settle();
    assert_eq!(r.fe.count("comp.select"), selects + 1, "one comp.select for the swipe");
    let q = last_req(&r, "comp.select");
    assert_eq!(q["lane"], 1);
    assert_eq!(q["track"], format!("trk-{vox}"));
    let (b0, e0) = (q["begin"].as_i64().unwrap(), q["end"].as_i64().unwrap());
    assert!(e0 > b0 && b0 % 12 == 0 && e0 % 12 == 0, "snapped to the grid: {q}");
    assert_eq!(r.fe.undo_depth(), depth + 1, "one engine undo step");
    assert_eq!(r.rt.state.undo.last().map(|s| s.1), Some("Comp Takes"));
    wait(&mut r, "the composite drawn", |r| r.rt.find("comp-seg-0").is_some());
    // Comp the rest from lane 0 by the keyboard: M at the end of the swipe, Right to bar 2, Enter.
    r.rt.update(|_, tx| tx.focus("takes-strip", true));
    r.frames(2);
    r.run(Command::W7(WCmd::LaneRow(-1)));
    r.rt.update(move |s, _| s.w7.cursor = e0);
    r.key(rune::Key::Text("m".into()), rune::Mods::default());
    r.rt.update(|s, _| s.w7.cursor = 192);
    r.key(rune::Key::Enter, rune::Mods::default());
    r.settle();
    let q = last_req(&r, "comp.select");
    assert_eq!((q["lane"].as_i64(), q["begin"].as_i64(), q["end"].as_i64()), (Some(0), Some(e0), Some(192)), "{q}");
    wait(&mut r, "two segments", |r| view(r, WKey::Comp(vox)).is_some_and(|v| v["composite"]["count"] == 2));
    assert!(r.rt.find("takes-cursor").is_some());
    // Drag the boundary between the takes one beat later: comp.move_edge once, at the release.
    let edge = format!("comp-edge-{e0}");
    let h = r.rt.presented(&edge).expect("a boundary handle").0;
    let ppt = (strip[2] / 192.0) as f32;
    r.drag((h[0] + h[2] / 2.0, h[1] + h[3] / 2.0), (48.0 * ppt, 0.0), false);
    r.settle();
    let q = last_req(&r, "comp.move_edge");
    assert_eq!(q["tick"], e0);
    assert_eq!(q["to"], e0 + 48, "{q}");
    assert_eq!(r.rt.state.undo.last().map(|s| s.1), Some("Move Comp Edge"));
    // Record > Next Take Here: the take at the play head cycles (comp.cycle at the play head's tick).
    r.run(Command::Seek(10 * 10));
    r.settle();
    r.run(Command::W7(WCmd::TakeHere("next")));
    r.settle();
    let q = last_req(&r, "comp.cycle");
    assert_eq!((q["tick"].as_i64(), q["direction"].as_str()), (Some(10), Some("next")), "{q}");
    r.run(Command::Undo);
    r.settle();
    // Audition: monitoring state, no undo step.
    let d = r.fe.undo_depth();
    r.click("take-audition-0", false);
    r.settle();
    assert_eq!(last_req(&r, "comp.audition")["lane"], 0);
    assert_eq!(r.fe.undo_depth(), d, "audition makes no undo step");
    wait(&mut r, "audition shown", |r| r.rt.state.engine.tools().and_then(|v| v.last.get("comp.audition")).is_some_and(|x| x["auditioning"] == 0));
    // Undo the edge move: the composite as before.
    r.run(Command::Undo);
    r.settle();
    wait(&mut r, "the edge back", |r| view(r, WKey::Comp(vox)).is_some_and(|v| v["composite"]["segments"][0]["end"] == e0));
    // A refusal keeps the engine's words and leaves no UI step: a lane the track does not have.
    let steps = r.rt.state.undo.len();
    r.run(Command::W7(WCmd::Comp { lane: 7, begin: 0, end: 48 }));
    r.settle();
    assert!(r.rt.state.status.contains("has no take lane 7"), "{}", r.rt.state.status);
    assert_eq!(r.rt.state.undo.len(), steps, "a refused comp leaves no UI step");
    assert!(names(&r, &["take", "comp", "takes"]).is_empty(), "every focusable take-lane node is named: {:?}", names(&r, &["take", "comp", "takes"]));
}

#[test]
fn the_sample_editor_selects_edits_and_warps_the_source() {
    let mut r = Rig::new(song());
    r.settle();
    let vox = r.track("Vox").id;
    let a = r.rt.state.project.clips.iter().find(|c| c.track == vox).unwrap().id;
    r.run(Command::SelectClip(a, false));
    r.run(Command::W7(WCmd::OpenSample));
    r.settle();
    assert_eq!(r.rt.state.w7_panel(), Some(Panel::Sample));
    wait(&mut r, "the clip's frames", |r| view(r, WKey::ClipState(a)).is_some_and(|v| v["frames"].as_i64().is_some()));
    let frames = view(&r, WKey::ClipState(a)).unwrap()["frames"].as_i64().unwrap();
    wait(&mut r, "the peaks", |r| r.rt.state.engine.tools().is_some_and(|v| v.got.keys().any(|k| matches!(k, ToolKey::W7(WKey::Peaks(c, _, 0, f)) if *c == a && *f == frames))));
    let pk = r.fe.requests().into_iter().rfind(|q| q["cmd"] == "sample.peaks").unwrap()["args"].clone();
    assert_eq!((pk["start_frame"].as_i64(), pk["end_frame"].as_i64(), pk["encoding"].as_str()), (Some(0), Some(frames), Some("json")), "the whole source: {pk}");
    // Select a quarter of the source by dragging; nothing is sent for a selection.
    let w = r.rt.presented("wave").unwrap().0;
    let n0 = r.fe.requests().len();
    r.drag((w[0] + w[2] * 0.25, w[1] + w[3] / 2.0), (w[2] * 0.25, 0.0), false);
    let sel = r.rt.state.w7.sel.expect("a selection");
    assert!((sel.0 - frames / 4).abs() < frames / 50 && (sel.1 - frames / 2).abs() < frames / 50, "{sel:?} of {frames}");
    assert!(r.fe.requests()[n0..].iter().all(|q| q["cmd"] != "sample.edit_range"), "a selection sends no edit");
    // Zoom to the selection: the engine is asked for those frames' peaks; Whole Source shows all again.
    r.click("wave-zoom-in", false);
    r.settle();
    assert_eq!(r.rt.state.w7.view, Some(sel));
    let pk = last_req(&r, "sample.peaks");
    assert_eq!((pk["start_frame"].as_i64(), pk["end_frame"].as_i64()), (Some(sel.0), Some(sel.1)), "{pk}");
    r.click("wave-zoom-fit", false);
    r.settle();
    assert_eq!(r.rt.state.w7.view, None);
    // Silence it: one sample.edit_range over exactly the selection, one undo step.
    let d = r.fe.undo_depth();
    r.click("wave-op-silence", false);
    r.settle();
    let q = last_req(&r, "sample.edit_range");
    assert_eq!((q["op"].as_str(), q["from"].as_i64(), q["to"].as_i64()), (Some("silence"), Some(sel.0), Some(sel.1)));
    assert_eq!(r.fe.undo_depth(), d + 1);
    assert_eq!(r.rt.state.undo.last().map(|s| s.1), Some("Silence Range"));
    // Delete it: the source shrinks, and the editor shows the engine's new length.
    r.click("wave-op-delete", false);
    r.settle();
    wait(&mut r, "the shorter source", |r| view(r, WKey::ClipState(a)).is_some_and(|v| v["frames"].as_i64() == Some(frames - (sel.1 - sel.0))));
    // The typed range form: frames typed, the operation from the engine's schema.
    r.run(Command::Tools(TCmd::Set { tool: "sample.edit_range", field: "op", value: "reverse".into() }));
    r.run(Command::Tools(TCmd::Set { tool: "sample.edit_range", field: "from", value: "100".into() }));
    r.run(Command::Tools(TCmd::Set { tool: "sample.edit_range", field: "to", value: "2000".into() }));
    r.run(Command::Tools(TCmd::Run("sample.edit_range")));
    r.settle();
    assert_eq!(last_req(&r, "sample.edit_range"), json!({"clip": format!("clip-{a}"), "op": "reverse", "from": 100, "to": 2000}));
    // Normalize the whole source; Undo takes it back.
    r.click("wave-whole-sample-normalize", false);
    r.settle();
    assert_eq!(last_req(&r, "sample.normalize")["target_db"], 0);
    assert_eq!(r.rt.state.undo.last().map(|s| s.1), Some("Normalize"));
    // A refusal: the clip plays its whole source, so crop has nothing to do; no UI step.
    let steps = r.rt.state.undo.len();
    r.click("wave-whole-sample-crop", false);
    r.settle();
    assert!(r.rt.state.status.contains("nothing to crop"), "{}", r.rt.state.status);
    assert_eq!(r.rt.state.undo.len(), steps);
    // A warp marker by double-click, pinned where it plays now.
    let x = w[0] + w[2] * 0.3;
    r.rt.pointer_move(x, w[1] + 40.0);
    r.rt.pointer_down(x, w[1] + 40.0);
    r.rt.pointer_up(x, w[1] + 40.0);
    r.frames(1);
    r.rt.pointer_down(x, w[1] + 40.0);
    r.rt.pointer_up(x, w[1] + 40.0);
    r.settle();
    let add = last_req(&r, "warp.add");
    let frame = add["source_frame"].as_i64().unwrap();
    wait(&mut r, "the marker drawn", |r| r.rt.find(&format!("warp-{frame}")).is_some());
    // Drag its flag right: warp.move keeps the frame, lands later.
    let f = r.rt.presented(&format!("warp-{frame}")).unwrap().0;
    r.drag((f[0] + 5.0, f[1] + 6.0), (30.0, 0.0), false);
    r.settle();
    let mv = last_req(&r, "warp.move");
    assert_eq!(mv["source_frame"], frame);
    assert!(mv["offset_ticks"].as_i64().unwrap() > add["offset_ticks"].as_i64().unwrap(), "{mv} after {add}");
    // Delete on the focused flag removes it.
    r.rt.update(move |_, tx| tx.focus(&format!("warp-{frame}"), true));
    r.frames(2);
    r.key(rune::Key::Delete, rune::Mods::default());
    r.settle();
    assert_eq!(last_req(&r, "warp.remove")["source_frame"], frame);
    wait(&mut r, "no marker", |r| view(r, WKey::Warp(a)).is_some_and(|v| v["marker_count"] == 0));
    // The spectrogram is read only while it is shown.
    assert_eq!(r.fe.count("sample.spectrogram"), 0);
    r.click("wave-spectro", false);
    r.settle();
    assert_eq!(r.fe.count("sample.spectrogram"), 1);
    assert!(names(&r, &["wave", "warp"]).is_empty(), "{:?}", names(&r, &["wave", "warp"]));
}

#[test]
fn record_options_punch_midi_arming_and_captures_are_the_engines() {
    let mut r = Rig::new(song());
    r.settle();
    show(&mut r, Panel::Capture);
    wait(&mut r, "the options", |r| view(r, WKey::RecOptions).is_some() && view(r, WKey::Punch).is_some());
    assert!(r.rt.find("rec-options").is_some() && r.rt.find("rec-punch").is_some());
    // Count-in 2, pre-roll 1, replace: one journalled transport.record_options.
    let d = r.fe.undo_depth();
    for (f, v) in [("count_in_bars", "2"), ("pre_roll_bars", "1"), ("mode", "replace")] {
        r.run(Command::Tools(TCmd::Set { tool: "transport.record_options", field: f, value: v.into() }));
    }
    r.run(Command::Tools(TCmd::Run("transport.record_options")));
    r.settle();
    assert_eq!(last_set(&r, "transport.record_options"), json!({"count_in_bars": 2, "pre_roll_bars": 1, "mode": "replace"}));
    assert_eq!(r.fe.undo_depth(), d + 1);
    wait(&mut r, "the options reread", |r| view(r, WKey::RecOptions).is_some_and(|v| v["count_in_bars"] == 2));
    // Out of range: refused before sending, never clamped.
    let n = r.fe.requests().iter().filter(|q| q["cmd"] == "transport.record_options" && q["args"]["count_in_bars"] == 9).count();
    r.run(Command::Tools(TCmd::Set { tool: "transport.record_options", field: "count_in_bars", value: "9".into() }));
    r.run(Command::Tools(TCmd::Run("transport.record_options")));
    r.settle();
    assert!(r.rt.state.status.contains("above the engine's maximum 4"), "{}", r.rt.state.status);
    assert_eq!(r.fe.requests().iter().filter(|q| q["cmd"] == "transport.record_options" && q["args"]["count_in_bars"] == 9).count(), n, "nothing sent");
    // Punch out with nothing armed: the engine's refusal. Punch in at bar 2, out at bar 3.
    press(&mut r, "rec-punch-out");
    r.settle();
    assert!(r.rt.state.status.contains("no punch region is armed"), "{}", r.rt.state.status);
    r.run(Command::Seek(BAR));
    r.settle();
    press(&mut r, "rec-punch-in");
    r.settle();
    r.run(Command::Seek(2 * BAR));
    r.settle();
    press(&mut r, "rec-punch-out");
    r.settle();
    wait(&mut r, "the punch region", |r| view(r, WKey::Punch).is_some_and(|v| v["punch_begin"] == 192 && v["punch_end"] == 384 && v["punch_armed"] == true));
    // MIDI arm on the instrument track: not an undo step; shown from the engine's status.
    let keys = r.track("Keys").id;
    let d = r.fe.undo_depth();
    press(&mut r, &format!("rec-midi-arm-{keys}"));
    r.settle();
    assert_eq!(last_req(&r, "track.set_midi_arm"), json!({"track": format!("trk-{keys}"), "armed": true}));
    assert_eq!(r.fe.undo_depth(), d);
    wait(&mut r, "armed shown", |r| view(r, WKey::MidiCapture).is_some_and(|v| v["armed_tracks"][0]["track"] == format!("trk-{keys}")));
    // Retrospective audio: arm, a write with nothing held is refused in the engine's words, then
    // with frames held the take is written to a new file in the takes folder.
    let proj = std::env::temp_dir().join(format!("w7-rec-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&proj);
    std::fs::create_dir_all(&proj).unwrap();
    r.run(Command::SaveAsPath(proj.join("song.mmpz").display().to_string()));
    r.settle();
    wait(&mut r, "saved", |r| r.rt.state.engine.file_info().is_some_and(|f| f.file.is_some()));
    let dir = proj.join("song takes");
    press(&mut r, "rec-retro-arm");
    r.settle();
    wait(&mut r, "retro armed", |r| view(r, WKey::Retro).is_some_and(|v| v["armed"] == true));
    press(&mut r, "rec-retro-write");
    r.settle();
    assert!(r.rt.state.status.contains("holds no frames"), "{}", r.rt.state.status);
    r.fe.w7(|w| w.rec.retro_frames = 44_100);
    press(&mut r, "rec-retro-write");
    r.settle();
    let f = last_req(&r, "record.retro_capture_to_take")["file"].as_str().unwrap().to_string();
    assert!(f.starts_with(dir.to_str().unwrap()) && f.ends_with(".wav"), "the take goes beside the project: {f}");
    let _ = std::fs::remove_dir_all(&proj);
    // Arm all audio tracks: one track.set_arm_many naming every audio track.
    press(&mut r, "rec-arm-all");
    r.settle();
    assert_eq!(last_req(&r, "track.set_arm_many")["tracks"], json!([format!("trk-{}", r.track("Vox").id)]));
    press(&mut r, "rec-disarm-all");
    r.settle();
    assert_eq!(r.fe.count("record.disarm_all"), 1);
    assert!(names(&r, &["rec-", "capture", "tool"]).is_empty(), "{:?}", names(&r, &["rec-", "capture", "tool"]));
}

#[test]
fn audio_tools_freeze_bounce_stems_and_video_are_the_engines() {
    let mut r = Rig::new(song());
    r.settle();
    let vox = r.track("Vox").id;
    r.run(Command::SelectTrack(vox));
    show(&mut r, Panel::Audio);
    wait(&mut r, "the track list", |r| view(r, WKey::Tracks).is_some() && view(r, WKey::Stem).is_some());
    // Freeze the selected track; its state reads FROZEN; unfreeze.
    r.run(Command::Tools(TCmd::Run("freeze.track")));
    r.settle();
    assert_eq!(last_req(&r, "freeze.track")["track"], format!("trk-{vox}"));
    wait(&mut r, "frozen shown", |r| r.rt.find("audio-track-state").is_some() && view(r, WKey::Tracks).is_some_and(|v| v["tracks"].as_array().unwrap().iter().any(|t| t["id"] == format!("trk-{vox}") && t["frozen"] == true)));
    r.run(Command::Tools(TCmd::Run("freeze.unfreeze")));
    r.settle();
    // Bounce in place: a new track, read back into the arrangement.
    r.run(Command::Tools(TCmd::Run("bounce.land")));
    r.settle();
    wait(&mut r, "the bounce track", |r| r.rt.state.project.tracks.iter().any(|t| t.name == "Vox (bounce)"));
    // Stems: not ready, in the engine's words; nothing downloads. A fake finished job lands on four tracks.
    assert!(r.rt.find("stem-state").is_some());
    assert_eq!(r.fe.count("stem.model_download"), 0);
    r.fe.w7(|w| w.rec.stem_jobs = vec![json!({"job_id": 3, "state": "completed", "progress": 1.0}), json!({"job_id": 4, "state": "running", "progress": 0.4})]);
    r.rt.update(|s, _| { let _ = s.engine.tool(crate::tools::ToolAsk::Refresh(ToolKey::W7(WKey::StemJobs))); });
    wait(&mut r, "the jobs", |r| r.rt.find("stem-tracks-3").is_some() && r.rt.find("stem-cancel-4").is_some());
    r.click("stem-cancel-4", false);
    r.settle();
    assert_eq!(last_req(&r, "stem.job_cancel")["job_id"], 4);
    r.click("stem-tracks-3", false);
    r.settle();
    wait(&mut r, "four stem tracks", |r| r.rt.state.project.tracks.iter().filter(|t| t.name.ends_with(" - drums") || t.name.ends_with(" - vocals")).count() == 2);
    // Video: a missing file is refused; an existing one is listed, moved to the play head, removed.
    r.run(Command::Tools(TCmd::Set { tool: "video.clip_add", field: "path", value: "/no/such/film.mp4".into() }));
    r.run(Command::Tools(TCmd::Run("video.clip_add")));
    r.settle();
    assert!(r.rt.state.status.contains("no file"), "{}", r.rt.state.status);
    let film = std::env::temp_dir().join(format!("w7-film-{}.mp4", std::process::id()));
    std::fs::write(&film, b"not decoded by the fake").unwrap();
    r.run(Command::Tools(TCmd::Set { tool: "video.clip_add", field: "path", value: film.display().to_string() }));
    r.run(Command::Tools(TCmd::Run("video.clip_add")));
    r.settle();
    wait(&mut r, "the video clip", |r| r.rt.find("video-clip-video-1").is_some());
    r.run(Command::Seek(BAR));
    r.settle();
    r.click("video-here-video-1", false);
    r.settle();
    assert_eq!(last_req(&r, "video.set_offset"), json!({"clip": "video-1", "offset": 192}));
    r.click("video-remove-video-1", false);
    r.settle();
    wait(&mut r, "no video", |r| r.rt.find("video-none").is_some());
    // The video window needs the engine's window: refused with kind `requires`.
    r.run(Command::Tools(TCmd::Run("video.window_show")));
    r.settle();
    assert!(r.rt.state.status.contains("requires an interface"), "{}", r.rt.state.status);
    let _ = std::fs::remove_file(film);
    assert!(names(&r, &["audio", "stem", "video", "tool"]).is_empty(), "{:?}", names(&r, &["audio", "stem", "video", "tool"]));
}
