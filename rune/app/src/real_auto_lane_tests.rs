//! W8, drawn automation lanes on the real engine (gated on `ZENE_ENGINE_BIN`; `DID NOT RUN` without
//! it). A second connection makes the fixture (an instrument track) and reads the engine afresh after
//! each step: the lane is added from the panel and drawn under its owner; a click on it adds a point;
//! a point dragged is one `automation.move_point` and one engine undo step; the keys of a focused
//! point raise it and remove it; C sets a curve the engine accepts; the header folds the lanes and
//! cycles the mode; the Draw tool's sweep draws a shape; Undo walks back. After every step the
//! drawn lane's points equal the engine's (`automation.get_state` on the second connection) and the
//! UI model equals the engine (`reconcile`). Evidence: `$ZENE_ENGINE_EVIDENCE/real-auto-lanes/`.

use rune::{Key, Mods};
use serde_json::{Value, json};

use crate::arrange_cmd::{ArrCmd, Tool};
use crate::auto_lanes::PAD;
use crate::command::Command;
use crate::model::*;
use crate::real_w8_rig::Rig;

/// The engine's points of Keys' "inst/0" (engine ticks, values) and the lane's facts.
fn engine_lane(r: &Rig, keys: &str) -> (Vec<(i64, f64)>, Value) {
    let v = r.call("automation.get_state", json!({"track": keys, "automated_only": true}));
    let t = v["tracks"][0].clone();
    let p = t["parameters"].as_array().into_iter().flatten().find(|p| p["id"] == "inst/0").cloned().unwrap_or(Value::Null);
    let pts = p["automation"]["points"].as_array().into_iter().flatten().map(|x| (x["ticks"].as_i64().unwrap_or(0), (x["value"].as_f64().unwrap_or(0.0) * 100.0).round() / 100.0)).collect();
    (pts, json!({"mode": p["mode"], "lanes_collapsed": t["lanes_collapsed"], "lane": p["automation"]["track"]}))
}

fn ui_points(r: &Rig) -> Vec<(i64, f64)> {
    let v = r.rt.state.engine.arrange().cloned().unwrap();
    v.lanes.by_lane.values().find(|l| l.param == "inst/0").map(|l| l.points.iter().map(|p| (p.tick / 10, (p.value * 100.0).round() / 100.0)).collect()).unwrap_or_default()
}

#[test]
fn real_engine_drawn_automation_lanes() {
    let Some(mut r) = Rig::start("real-auto-lanes") else { return };
    let mut steps: Vec<Value> = Vec::new();
    let keys = r.call("track.add", json!({"type": "instrument", "name": "Keys", "instrument": "tripleoscillator"}))["id"].as_str().unwrap().to_string();
    r.settle();
    let mut check = |r: &mut Rig, what: &str, depth0: i64, steps_made: i64| {
        let (pts, facts) = engine_lane(r, &keys);
        let d = r.reconcile();
        let depth = r.depth();
        eprintln!("real-auto-lanes: {what}: engine {pts:?}, drawn {:?}, {} difference(s), depth {depth0} -> {depth}", ui_points(r), d.len());
        steps.push(json!({"step": what, "engine_points": pts, "drawn_points": ui_points(r), "facts": facts, "differences": d, "undo_depth": [depth0, depth], "status": r.rt.state.status}));
        assert_eq!(ui_points(r), pts, "{what}: the drawn lane is the engine's");
        assert!(d.is_empty(), "{what}: {d:#?}");
        if steps_made >= 0 {
            assert_eq!(depth - depth0, steps_made, "{what}: engine undo steps");
        }
    };
    let ui = |id: &str| crate::zene_view::ui_id(id);
    r.run(Command::SelectTrack(ui(&keys)));
    r.run(Command::Arr(ArrCmd::ShowPanel));
    r.press("chip-param-inst-0");
    let d0 = r.depth();
    r.press("arr-lane-add");
    let lane = r.rt.state.project.lanes().find(|t| t.name.ends_with(": Osc 1 volume")).cloned().expect("the lane is a row");
    let names: Vec<String> = r.rt.state.project.lanes().map(|t| t.name.clone()).collect();
    let k = names.iter().position(|n| n == "Keys").unwrap();
    assert_eq!(names[k + 1], lane.name, "right under its owner: {names:?}");
    check(&mut r, "lane added from the panel", d0, 1);
    let key = format!("auto-lane-{}", lane.id);
    // A click at bar 2, at the lane's top: the parameter's maximum (200).
    let g = r.rect(&key);
    let d0 = r.depth();
    r.drag((g[0] + r.rt.state.tick_to_x(BAR as f64), g[1] + PAD), (0.0, 0.0));
    check(&mut r, "a click adds a point", d0, 1);
    assert!(engine_lane(&r, &keys).0.contains(&(192, 200.0)));
    // Drag it one beat right and half the lane down: one move_point.
    let pt = format!("{key}-pt-1");
    let from = r.at(&pt);
    let ppt = r.rt.state.px_per_tick() as f32;
    let d0 = r.depth();
    r.drag(from, (TPB as f32 * ppt, (g[3] - 2.0 * PAD) / 2.0));
    check(&mut r, "a point dragged", d0, 1);
    let p = engine_lane(&r, &keys).0[1];
    assert_eq!(p.0, 240, "{p:?}");
    assert!((p.1 - 100.0).abs() < 5.0, "{p:?}");
    // Keys: Up raises it 2 (a hundredth of 0..200); C gives it the engine's first curve.
    r.focus(&pt);
    let d0 = r.depth();
    r.key(Key::Up, Mods::default());
    check(&mut r, "Up on a focused point", d0, 1);
    r.focus(&pt);
    let d0 = r.depth();
    r.key(Key::Text("c".into()), Mods::default());
    check(&mut r, "C sets the point's curve", d0, 1);
    let curve_reported = r.call("automation.get_state", json!({"track": keys, "automated_only": true}))["tracks"][0]["parameters"][0]["automation"]["points"][1].get("curve").cloned();
    eprintln!("real-auto-lanes: the engine reports a point curve: {curve_reported:?}");
    // The header: fold the lanes away and back; cycle the mode (runtime state; one undo step since the
    // engine's mode-set-undo fix, measured on 0.4.0-alpha.8829).
    let d0 = r.depth();
    r.press(&format!("auto-fold-{}", ui(&keys)));
    assert!(!r.rt.state.project.lanes().any(|t| t.id == lane.id), "folded under Keys");
    assert_eq!(engine_lane(&r, &keys).1["lanes_collapsed"], true);
    r.press(&format!("auto-fold-{}", ui(&keys)));
    check(&mut r, "fold and unfold", d0, 2);
    let d0 = r.depth();
    r.press(&format!("auto-mode-{}", lane.id));
    assert_eq!(engine_lane(&r, &keys).1["mode"], "touch");
    check(&mut r, "the lane's mode", d0, 1);
    // Flip vertically from the panel (automation.transform, value scale -1): 33 becomes 167.
    let d0 = r.depth();
    r.press("arr-flip-v");
    check(&mut r, "flip vertically", d0, 1);
    assert_eq!(engine_lane(&r, &keys).0[0], (0, 167.0));
    // The Draw tool: a sweep over bars 3-5 draws the engine's first shape (sine), 2 cycles.
    r.run(Command::Arr(ArrCmd::Tool(Tool::Draw)));
    let g = r.rect(&key);
    let (x0, x1) = (g[0] + r.rt.state.tick_to_x(2.0 * BAR as f64), g[0] + r.rt.state.tick_to_x(4.0 * BAR as f64));
    let d0 = r.depth();
    r.drag((x0, g[1] + PAD), (x1 - x0, g[3] - 2.0 * PAD));
    check(&mut r, "a drawn shape", d0, 1);
    assert!(engine_lane(&r, &keys).0.len() > 6, "{:?}", engine_lane(&r, &keys).0);
    // Delete a point from the keyboard, then walk back with Undo.
    r.focus(&format!("{key}-pt-1"));
    let d0 = r.depth();
    r.key(Key::Delete, Mods::default());
    check(&mut r, "Delete on a focused point", d0, 1);
    let mut undo = Vec::new();
    for _ in 0..3 {
        r.ctrl('z', false);
        undo.push(r.rt.state.status.clone());
    }
    check(&mut r, "three undos", -1, -1);
    assert_eq!(engine_lane(&r, &keys).0.len(), 2, "back before the shape: {:?}", engine_lane(&r, &keys).0);
    // A third Undo takes the unfold back. Engine gap (W8, ~/.cache/zene-tmp/rune-w8/repro_fold_undo.py):
    // undoing automation.lanes_set_collapsed detaches the owner's parameter from its lane's clip
    // (automation.get_state reports it unautomated, the lane track stays). The UI shows what the engine says.
    r.ctrl('z', false);
    undo.push(r.rt.state.status.clone());
    let gap = engine_lane(&r, &keys);
    eprintln!("real-auto-lanes: after undoing the unfold the engine reports {:?} {}", gap.0, gap.1);
    check(&mut r, "undo of the unfold (engine gap: the parameter loses its clip)", -1, -1);
    let ev = json!({"steps": steps, "undo": undo, "lane_reads": r.link().arrange.requests, "curve_reported_by_engine": curve_reported, "after_undo_of_unfold": gap.1});
    r.finish("auto-lanes.mmpz", &ev);
}
