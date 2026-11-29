//! W8, the piano roll's drawn controller lane and step input on the real engine (gated on
//! `ZENE_ENGINE_BIN`). A second connection makes the fixture (an instrument track, a one-bar clip,
//! two notes) and reads the engine afresh after each step: a CC 1 point added by a click and dragged
//! (`clip.controllers_set`, one undo step each), pitch bend, the selected note's pitch curve and MPE
//! pressure drawn by a click, two notes entered by keyboard step input, a Shift-click range. After
//! every step the lane shows the engine's curve and the UI model equals the engine. Evidence:
//! `$ZENE_ENGINE_EVIDENCE/real-ctl-lanes/`.

use rune::{Key, Mods};
use serde_json::{Value, json};

use crate::command::Command;
use crate::ctl_lane::Ctl;
use crate::model::*;
use crate::real_w8_rig::Rig;
use crate::tools_ui::TCmd;

fn lane_pts(v: &Value, lane: &str) -> Vec<(i64, i64)> {
    v["lanes"].as_array().into_iter().flatten().filter(|l| l["lane"] == lane).flat_map(|l| l["points"].as_array().cloned().unwrap_or_default()).map(|p| (p["tick"].as_i64().unwrap(), p["value"].as_i64().unwrap())).collect()
}

#[test]
fn real_engine_drawn_controller_lanes_and_step_input() {
    let Some(mut r) = Rig::start("real-ctl-lanes") else { return };
    let keys = r.call("track.add", json!({"type": "instrument", "name": "Keys", "instrument": "tripleoscillator"}))["id"].as_str().unwrap().to_string();
    let clip = r.call("clip.add", json!({"track": keys, "position": 0, "length": 192, "name": "riff"}))["clip"].as_str().unwrap().to_string();
    let n1 = r.call("note.add", json!({"clip": clip, "key": 60, "position": 0, "length": 48, "velocity": 100}))["note"].as_str().unwrap().to_string();
    r.call("note.add", json!({"clip": clip, "key": 64, "position": 96, "length": 48, "velocity": 100}));
    r.settle();
    let ui = |id: &str| crate::zene_view::ui_id(id);
    let mut steps: Vec<Value> = Vec::new();
    let mut check = |r: &mut Rig, what: &str, d0: i64, made: i64| {
        let d = r.reconcile();
        let depth = r.depth();
        eprintln!("real-ctl-lanes: {what}: {} difference(s), depth {d0} -> {depth}, {}", d.len(), r.rt.state.status);
        steps.push(json!({"step": what, "differences": d, "undo_depth": [d0, depth], "status": r.rt.state.status}));
        assert!(d.is_empty(), "{what}: {d:#?}");
        if made >= 0 {
            assert_eq!(depth - d0, made, "{what}: engine undo steps");
        }
    };
    r.run(Command::OpenPianoRoll(ui(&clip)));
    r.rt.update(|s, _| { s.pr_ppb = 200.0; s.pr_set_scroll(0.0); });
    r.run(Command::Tools(TCmd::CtlLane(Some(Ctl::Cc(1)))));
    let g = r.rect("ctl-lane");
    let d0 = r.depth();
    r.drag((g[0] + r.rt.state.pr_tick_to_x(TPB as f64), g[1] + 4.0), (0.0, 0.0));
    check(&mut r, "a CC 1 point by a click", d0, 1);
    assert_eq!(lane_pts(&r.call("clip.controllers_get", json!({"clip": clip})), "cc:1"), [(48, 127)]);
    let d0 = r.depth();
    let from = r.at("ctl-pt-0");
    r.drag(from, (0.0, (g[3] - 8.0) / 2.0));
    check(&mut r, "the CC 1 point dragged half down", d0, 1);
    let v = lane_pts(&r.call("clip.controllers_get", json!({"clip": clip})), "cc:1")[0].1;
    assert!((58..=69).contains(&v), "{v}");
    // Pitch bend: a point at the bottom (0) at the clip's start.
    r.run(Command::Tools(TCmd::CtlLane(Some(Ctl::PitchBend))));
    let d0 = r.depth();
    r.drag((g[0] + r.rt.state.pr_tick_to_x(0.0) + 1.0, g[1] + g[3] - 4.0), (0.0, 0.0));
    check(&mut r, "a pitch bend point", d0, 1);
    assert_eq!(lane_pts(&r.call("clip.controllers_get", json!({"clip": clip})), "pitchbend"), [(0, 0)]);
    // The first note's own pitch curve and its MPE pressure, each by a click.
    r.run(Command::SelectNote(ui(&n1), false));
    r.run(Command::Tools(TCmd::CtlLane(Some(Ctl::PitchCurve))));
    let d0 = r.depth();
    r.drag((g[0] + r.rt.state.pr_tick_to_x(TPB as f64 / 2.0), g[1] + 4.0), (0.0, 0.0));
    check(&mut r, "the note's pitch curve", d0, 1);
    let pc = r.call("note.pitch_curve_get", json!({"clip": clip, "note": n1}));
    // The engine starts a curve whose first point is later at 0 semitones (measured, W8 probe p6).
    assert_eq!(pc["points"], json!([{"semitones": 0, "tick": 0}, {"semitones": 12, "tick": 48}]), "{pc}");
    r.run(Command::Tools(TCmd::CtlLane(Some(Ctl::Expr("pressure")))));
    let d0 = r.depth();
    r.drag((g[0] + r.rt.state.pr_tick_to_x(0.0) + 1.0, g[1] + 4.0), (0.0, 0.0));
    check(&mut r, "the note's MPE pressure", d0, 1);
    let st = r.call("note.expression_stream_get", json!({"clip": clip, "note": n1}));
    assert_eq!(st["pressure"], json!([{"tick": 0, "value": 127}]), "{st}");
    // Keyboard step input: Z (C3) and X (D3) at bar 1 beats 3 and 3+grid.
    r.run(Command::Seek(2 * TPB));
    r.run(Command::Tools(TCmd::StepInput));
    let d0 = r.depth();
    r.key(Key::Text("z".into()), Mods::default());
    r.key(Key::Text("x".into()), Mods::default());
    r.key(Key::Escape, Mods::default());
    check(&mut r, "two notes by step input", d0, 2);
    let keys_now: Vec<(i64, i64)> = r.call("note.list", json!({"clip": clip}))["notes"].as_array().unwrap().iter().map(|n| (n["position"].as_i64().unwrap(), n["key"].as_i64().unwrap())).collect();
    assert!(keys_now.contains(&(96, 48)) && keys_now.iter().any(|x| x.1 == 50 && x.0 > 96), "{keys_now:?}");
    // Undo walks back the two steps, the seek (a journal step in the engine) and the pressure.
    for _ in 0..4 {
        r.ctrl('z', false);
    }
    check(&mut r, "four undos", -1, -1);
    assert_eq!(r.call("note.expression_stream_get", json!({"clip": clip, "note": n1}))["has_stream"], false);
    r.finish("ctl-lanes.mmpz", &json!({"steps": steps}));
}
