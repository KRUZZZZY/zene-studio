//! W8: drawn automation lanes, headless against the in-process fake engine (which copies the real
//! engine's lane commands, measured: `automation.lane_add` puts an automation track right under its
//! owner, `automation.get_state` names each lane's track, folds hide the lanes). Every edit is made
//! through the UI's own input: a click on the lane, a drag of a point, the Draw tool's sweep, the
//! keys of a focused point, the header's fold and mode buttons. The real-engine version is
//! `real_auto_lane_tests.rs`.

use rune::{Key, Mods};

use crate::arrange_cmd::ArrCmd;
use crate::arrange_tests::on_engine::{Rig, arrangement};
use crate::auto_lanes::PAD;
use crate::command::Command;
use crate::model::*;

fn ready() -> Rig {
    let mut r = Rig::new(arrangement());
    r.settle();
    r
}

fn press(r: &mut Rig, key: &str) {
    let k = key.to_string();
    r.rt.update(move |_, tx| tx.focus(k, true));
    r.frames(1);
    r.key(Key::Text(" ".into()), Mods::default());
    r.settle();
}

fn focus(r: &mut Rig, key: &str) {
    let k = key.to_string();
    r.rt.update(move |_, tx| tx.focus(k, true));
    r.frames(1);
}

fn points(r: &mut Rig) -> Vec<(i64, f64)> {
    let v = r.rt.state.engine.arrange().cloned().unwrap();
    let l = v.lanes.by_lane.values().find(|l| l.param == "inst/0").cloned().unwrap_or_default();
    l.points.iter().map(|p| (p.tick, (p.value * 100.0).round() / 100.0)).collect()
}

/// A lane for Keys' "Osc 1 volume", made from the Arrangement panel; returns the lane's UI track.
fn with_lane(r: &mut Rig) -> Track {
    let keys = r.track("Keys").id;
    r.run(Command::SelectTrack(keys));
    r.run(Command::Arr(ArrCmd::ShowPanel));
    r.settle();
    press(r, "chip-param-inst-0");
    press(r, "arr-lane-add");
    r.settle();
    r.track("Keys: Osc 1 volume")
}

fn rect(r: &Rig, key: &str) -> [f32; 4] {
    r.rt.presented(key).unwrap_or_else(|| panic!("no element {key}")).0
}

#[test]
fn a_lane_is_drawn_under_its_owner_and_edited_by_click_drag_and_keys() {
    let mut r = ready();
    let lane = with_lane(&mut r);
    let names: Vec<String> = r.rt.state.project.lanes().map(|t| t.name.clone()).collect();
    let k = names.iter().position(|n| n == "Keys").unwrap();
    assert_eq!(names.get(k + 1).map(String::as_str), Some("Keys: Osc 1 volume"), "right under its owner: {names:?}");
    let key = format!("auto-lane-{}", lane.id);
    let g = rect(&r, &key);
    assert_eq!(points(&mut r), [(0, 33.0)], "the lane starts at the parameter's value");
    // A click at bar 2, at the lane's top: a point with the parameter's maximum.
    let x = g[0] + r.rt.state.tick_to_x(BAR as f64);
    r.drag((x, g[1] + PAD), (0.0, 0.0), false);
    r.settle();
    assert_eq!(points(&mut r), [(0, 33.0), (BAR, 200.0)], "{}", r.rt.state.status);
    assert_eq!(r.fe.count("automation.add_point"), 1);
    let steps = r.rt.state.undo.len();
    // Drag that point one beat right and half the lane down: ONE move_point at the drag's end.
    let pt = format!("{key}-pt-1");
    let from = r.at(&pt);
    let half = (g[3] - 2.0 * PAD) / 2.0;
    r.drag(from, (TPB as f32 * r.ppt(), half), false);
    r.settle();

    assert_eq!(r.fe.count("automation.move_point"), 1);
    let p = points(&mut r);
    assert_eq!(p[1].0, BAR + TPB, "{p:?}");
    assert!((p[1].1 - 100.0).abs() < 5.0, "about the middle of 0..200: {p:?}");
    assert_eq!(r.rt.state.undo.len(), steps + 1, "one undo step");
    // The keys of a focused point: Up raises it a hundredth of the range, Right moves it a grid step.
    focus(&mut r, &pt);
    let before = points(&mut r)[1];
    r.key(Key::Up, Mods::default());
    r.settle();
    assert!((points(&mut r)[1].1 - (before.1 + 2.0)).abs() < 1e-6, "{:?}", points(&mut r));
    focus(&mut r, &pt);
    r.key(Key::Right, Mods::default());
    r.settle();
    assert!(points(&mut r)[1].0 > before.0, "{:?}", points(&mut r));
    // C gives it the engine's first curve (the engine does not report curves back: named "as set here").
    focus(&mut r, &pt);
    r.key(Key::Text("c".into()), Mods::default());
    r.settle();
    let q = r.fe.requests().into_iter().rfind(|q| q["cmd"] == "automation.set_curve").unwrap();
    assert_eq!(q["args"]["curve"], "clip");
    let l = r.rt.state.engine.arrange().unwrap().lanes.by_lane.values().next().cloned().unwrap();
    assert!(l.points[1].as_set_here && l.points[1].curve.as_deref() == Some("clip"), "{:?}", l.points[1]);
    focus(&mut r, &pt);
    r.key(Key::Text("]".into()), Mods::default());
    r.settle();
    let q = r.fe.requests().into_iter().rfind(|q| q["cmd"] == "automation.set_curve").unwrap();
    assert_eq!((q["args"]["curve"].as_str(), q["args"]["bend"].as_f64()), (Some("bend"), Some(0.25)));
    // Delete removes it; the undo walk brings it back.
    focus(&mut r, &pt);
    r.key(Key::Delete, Mods::default());
    r.settle();
    assert_eq!(points(&mut r).len(), 1);
    r.ctrl('z', false);
    r.settle();
    assert_eq!(points(&mut r).len(), 2, "one Undo puts the point back");
    assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
    // Flip vertically (automation.transform, value scale -1 about the range's middle): 33 becomes 167.
    press(&mut r, "arr-flip-v");
    assert_eq!(points(&mut r)[0], (0, 167.0), "{}", r.rt.state.status);
    let v = crate::a11y_tests::violations(&r.rt, "drawn automation lane");
    assert!(v.is_empty(), "{v:?}");
}

#[test]
fn lanes_fold_under_their_owner_cycle_their_mode_and_take_drawn_shapes() {
    let mut r = ready();
    let lane = with_lane(&mut r);
    let keys = r.track("Keys").id;
    let shown = |r: &Rig| r.rt.state.project.lanes().any(|t| t.id == lane.id);
    press(&mut r, &format!("auto-fold-{keys}"));
    assert!(!shown(&r), "folded away under Keys");
    assert!(r.rt.state.project.track(lane.id).is_some(), "still in the project (it still plays)");
    press(&mut r, &format!("auto-fold-{keys}"));
    assert!(shown(&r));
    assert_eq!(r.fe.count("automation.lanes_set_collapsed"), 2);
    // The lane's header cycles the engine's modes: runtime state, no undo step.
    let steps = r.rt.state.undo.len();
    press(&mut r, &format!("auto-mode-{}", lane.id));
    let mode = r.rt.state.engine.arrange().unwrap().lanes.by_lane.values().next().unwrap().mode.clone();
    assert_eq!(mode, "touch", "the mode after read in the engine's list");
    assert_eq!(r.rt.state.undo.len(), steps);
    // The Draw tool: a sweep across bars 2-4 draws the engine's first shape between the two heights.
    r.key(Key::Text("2".into()), Mods::default());
    let g = rect(&r, &format!("auto-lane-{}", lane.id));
    let x0 = g[0] + r.rt.state.tick_to_x(BAR as f64);
    let x1 = g[0] + r.rt.state.tick_to_x(3.0 * BAR as f64);
    r.drag((x0, g[1] + PAD), (x1 - x0, g[3] - 2.0 * PAD), false);
    r.settle();
    let q = r.fe.requests().into_iter().rfind(|q| q["cmd"] == "automation.draw_shape").unwrap_or_else(|| panic!("no shape: {}", r.rt.state.status));
    assert_eq!((q["args"]["shape"].as_str(), q["args"]["start"].as_i64(), q["args"]["end"].as_i64(), q["args"]["cycles"].as_i64()), (Some("sine"), Some(192), Some(576), Some(2)));
    assert!(q["args"]["max"].as_f64().unwrap() > 195.0 && q["args"]["min"].as_f64().unwrap() < 5.0, "{q}");
    assert!(points(&mut r).len() > 4);
    // Follow Playback off: the arranger no longer pages with the play head.
    r.run(Command::Arr(ArrCmd::FollowPlayback));
    assert!(r.rt.state.arr.auto.no_follow);
}
