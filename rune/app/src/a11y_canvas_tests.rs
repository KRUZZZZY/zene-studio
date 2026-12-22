//! W14, the `a11y-canvas` audit W12 left open: the drawn surfaces it did not check, each on a project
//! with content, against the fake engine (accessibility is the UI's own; no engine answer decides it).
//! Automation-lane points, controller-lane points, the waveform's selection, take lanes with takes and
//! a composite, and the crossfade editor: every drawn item a person acts on is a named node, the
//! ones that take keys are focusable, what is only drawn (a selection, a take, a curve) is said in
//! words on its owner, and the accessibility check finds nothing nameless, roleless or unreachable.

use std::time::{Duration, Instant};

use serde_json::{Value, json};
use zene_link::fake::project::FProject;

use crate::arrange_cmd::ArrCmd;
use crate::arrange_model::ArrOp;
use crate::arrange_tests::on_engine::{Rig, collect};
use crate::command::Command;
use crate::ctl_lane::Ctl;
use crate::model::*;
use crate::tools::ToolKey;
use crate::tools_ui::{Panel, TCmd};
use crate::w7::WKey;
use crate::w7_ui::WCmd;

/// Vox (audio: two overlapping takes of one file), Keys (instrument: a one-bar clip with two notes).
fn song() -> FProject {
    let mut p = FProject::with_tracks(&[], 120);
    p.overlap = "free".into();
    let vox = p.edit("track.add", &json!({"type": "sample", "name": "Vox"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
    let keys = p.edit("track.add", &json!({"type": "instrument", "name": "Keys"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
    for pos in [0, 96] {
        p.edit("clip.import_file", &json!({"path": "/fake/factory-samples/Kick Loop.wav", "track": vox, "position": pos})).unwrap();
    }
    let m = p.edit("clip.add", &json!({"track": keys, "position": 0, "length": 192, "name": "riff"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
    p.edit("note.add_many", &json!({"clip": m, "notes": [{"key": 60, "position": 0, "length": 48, "velocity": 100}, {"key": 64, "position": 96, "length": 48, "velocity": 100}]})).unwrap();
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

/// The accessibility nodes whose key starts with `prefix`: (key, name, value, focusable).
fn nodes(r: &Rig, prefix: &str) -> Vec<(String, String, String, bool)> {
    let tree = r.rt.accessibility_json();
    let mut all = Vec::new();
    collect(&tree, &mut all);
    all.iter().filter(|n| n["key"].as_str().is_some_and(|k| k.starts_with(prefix)))
        .map(|n| (n["key"].as_str().unwrap_or("").to_string(), n["name"].as_str().unwrap_or("").to_string(), n["value"].as_str().unwrap_or("").to_string(), n["actions"].as_array().is_some_and(|a| a.iter().any(|x| x == "focus"))))
        .collect()
}

/// The accessibility check on what is shown now: nothing nameless, roleless, stateless or unreachable.
fn clean(r: &Rig, what: &str) {
    let rep = crate::audit::check(&r.rt.accessibility_json());
    assert!(rep.nameless + rep.roleless + rep.stateless + rep.unreachable == 0, "{what}: {} {:#?}", rep.summary(), rep.findings.iter().take(8).collect::<Vec<_>>());
    let v = crate::a11y_tests::violations(&r.rt, what);
    assert!(v.is_empty(), "{what}: {v:#?}");
}

#[test]
fn automation_points_and_controller_points_are_named_focusable_items() {
    let mut r = Rig::new(song());
    r.settle();
    let keys = r.track("Keys").id;
    // An automation lane with two points, drawn under its owner.
    r.run(Command::Arr(ArrCmd::Op(ArrOp::LaneAdd { track: keys, param: "inst/0".into() })));
    r.settle();
    r.run(Command::Arr(ArrCmd::Op(ArrOp::PointAdd { track: keys, param: "inst/0".into(), tick: 2 * TPB, value: 150.0 })));
    r.settle();
    wait(&mut r, "the lane's points drawn", |r| nodes(r, "auto-lane").iter().filter(|n| n.0.contains("-pt-")).count() == 2);
    let all = nodes(&r, "auto-lane");
    let lane = all.iter().find(|n| !n.0.contains("-pt-") && !n.0.contains("-bend-")).expect("the lane itself");
    assert!(lane.1.starts_with("Automation lane ") && lane.1.contains("of Keys") && lane.1.ends_with("2 points") && lane.3, "{lane:?}");
    let pts: Vec<_> = all.iter().filter(|n| n.0.contains("-pt-")).collect();
    assert!(pts.iter().all(|p| p.3 && !p.2.is_empty()), "each point is focusable and has a value: {pts:?}");
    assert!(pts[1].1.contains("bar 1 beat 3") || pts[1].1.contains("1.3"), "a point says where it is: {:?}", pts[1]);
    assert!(pts[1].1.contains("150"), "and its value: {:?}", pts[1]);
    clean(&r, "the arrangement with an automation lane");
    // The roll's controller lane with two CC 1 points.
    let riff = r.clip_at("Keys", 0).id;
    r.run(Command::OpenPianoRoll(riff));
    r.run(Command::Tools(TCmd::CtlLane(Some(Ctl::Cc(1)))));
    r.settle();
    let g = r.rt.presented("ctl-lane").expect("the controller lane").0;
    for (beat, y) in [(1, 4.0), (2, g[3] / 2.0)] {
        let x = g[0] + r.rt.state.pr_tick_to_x((beat * TPB) as f64);
        r.drag((x, g[1] + y), (0.0, 0.0), false);
        r.settle();
    }
    let pts = nodes(&r, "ctl-pt-");
    assert_eq!(pts.len(), 2, "{pts:?}");
    assert!(pts[0].1.starts_with("CC 1 mod wheel point 1 of 2: beat 2.00, value 127") && pts[0].3 && pts[0].2 == "127", "{:?}", pts[0]);
    assert!(pts[1].1.starts_with("CC 1 mod wheel point 2 of 2: beat 3.00") && pts[1].3, "{:?}", pts[1]);
    // The keyboard reaches a point: focused, an arrow changes its value (one engine command).
    let n = r.fe.count("clip.controllers_set");
    r.rt.update(|_, tx| tx.focus("ctl-pt-0", true));
    r.frames(2);
    assert_eq!(crate::a11y_tests::focused(&r.rt).as_deref(), Some("ctl-pt-0"));
    r.key(rune::Key::Down, rune::Mods::default());
    r.settle();
    assert_eq!(r.fe.count("clip.controllers_set"), n + 1, "{}", r.rt.state.status);
    clean(&r, "the piano roll with a controller lane");
}

#[test]
fn the_waveforms_selection_take_lanes_and_the_crossfade_editor_say_what_is_drawn() {
    let mut r = Rig::new(song());
    r.settle();
    let vox = r.track("Vox").id;
    let clips: Vec<ClipId> = r.rt.state.project.clips.iter().filter(|c| c.track == vox).map(|c| c.id).collect();
    let view = |r: &Rig, k: WKey| -> Option<Value> { r.rt.state.engine.tools().and_then(|v| v.get(&ToolKey::W7(k)).cloned()) };
    // ---- the sample editor: a dragged selection is said in the waveform's value
    r.run(Command::SelectClip(clips[0], false));
    r.run(Command::W7(WCmd::OpenSample));
    r.settle();
    wait(&mut r, "the clip's frames", |r| view(r, WKey::ClipState(clips[0])).is_some_and(|v| v["frames"].as_i64().is_some()));
    let w = r.rt.presented("wave").unwrap().0;
    r.drag((w[0] + w[2] * 0.25, w[1] + w[3] / 2.0), (w[2] * 0.25, 0.0), false);
    assert!(r.rt.state.w7.sel.is_some());
    let wave = nodes(&r, "wave").into_iter().find(|n| n.0 == "wave").expect("the waveform");
    assert!(wave.1.starts_with("Waveform of the clip's source") && wave.2.contains("selected ") && wave.2.contains(" to "), "{wave:?}");
    clean(&r, "the sample editor with a selection");
    // ---- take lanes holding takes, and a composite
    r.run(Command::SelectTrack(vox));
    r.run(Command::Tools(TCmd::Show(Panel::Takes)));
    r.settle();
    wait(&mut r, "the comp state", |r| view(r, WKey::Comp(vox)).is_some());
    for _ in 0..2 {
        r.click("takes-add", false);
        r.settle();
    }
    wait(&mut r, "two lanes", |r| view(r, WKey::Comp(vox)).is_some_and(|v| v["lane_count"] == 2));
    for (clip, lane) in [(clips[0], 0), (clips[1], 1)] {
        r.run(Command::SelectClip(clip, false));
        r.settle();
        r.click(&format!("take-assign-{lane}"), false);
        r.settle();
    }
    wait(&mut r, "lane 1 holds its take", |r| view(r, WKey::Comp(vox)).is_some_and(|v| v["lanes"][1]["takes"] == json!([format!("clip-{}", clips[1])])));
    r.run(Command::SelectTrack(vox));
    r.settle();
    let strip = r.rt.presented("take-lane-1").expect("lane 1 is drawn").0;
    r.drag((strip[0] + 2.0, strip[1] + strip[3] / 2.0), (strip[2] * 0.12, 0.0), false);
    r.settle();
    wait(&mut r, "the composite drawn", |r| r.rt.find("comp-seg-0").is_some());
    let lanes = nodes(&r, "take-lane-");
    assert_eq!(lanes.len(), 2, "{lanes:?}");
    assert!(lanes[0].1.ends_with(": 1 takes") && lanes[0].2 == "take 1.1.000 to 2.1.000", "a lane says its takes and where they lie: {:?}", lanes[0]);
    assert!(lanes[1].2 == "take 1.3.000 to 2.3.000", "{:?}", lanes[1]);
    let comp = nodes(&r, "comp-strip").remove(0);
    assert!(comp.1.starts_with("Composite: ") && comp.1.contains(": lane 2"), "the composite is said in words: {comp:?}");
    let grid = nodes(&r, "takes-strip").remove(0);
    assert!(grid.3 && grid.2.starts_with("Lane "), "the lanes take the keyboard and say where its cursor is: {grid:?}");
    clean(&r, "take lanes with takes and a composite");
    // ---- the crossfade editor on the two overlapping takes
    r.run(Command::SelectClip(clips[0], false));
    r.run(Command::SelectClip(clips[1], true));
    r.run(Command::Arr(ArrCmd::ShowPanel));
    r.settle();
    r.run(Command::Arr(ArrCmd::CrossfadeEditor));
    r.settle();
    let curves = nodes(&r, "xf-curves").pop().unwrap_or_else(|| panic!("the crossfade editor: {}", r.rt.state.status));
    assert!(curves.1.starts_with("Crossfade curves: fade out ") && curves.1.contains(" beats, fade in "), "{curves:?}");
    let xf = nodes(&r, "xf-");
    assert!(xf.iter().filter(|n| n.3).count() >= 8 && xf.iter().filter(|n| n.3).all(|n| !n.1.is_empty()), "every control of the editor is named: {xf:?}");
    clean(&r, "the crossfade editor");
}
