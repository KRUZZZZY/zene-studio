//! W14's forms (`w14_tools.rs`) on the real engine (gated on `ZENE_ENGINE_BIN`; a sandboxed engine
//! on the Dummy audio device: NO SOUND, and nothing is bound to a MIDI port). A second connection
//! makes the fixture (a TripleOscillator track, a two-bar clip, three notes) and reads the engine
//! afresh after each form: one note's velocity, length, place, chance and slide; the engine's note
//! clipboard; a live take; the project's seed; a scale of your own; the tuning table; a parameter's
//! automation trim and record flag; the refusals in the engine's words. After every step the UI
//! model equals the engine and the undo steps are counted. Evidence:
//! `$ZENE_ENGINE_EVIDENCE/real-w14-tools/` (`evidence.json`, `forms.mmpz`).

use serde_json::{Value, json};

use crate::command::Command;
use crate::model::*;
use crate::real_w8_rig::Rig;
use crate::tools_ui::TCmd;

fn run(r: &mut Rig, cmd: &'static str) {
    r.rt.update(|s, _| s.status.clear());
    r.run(Command::Tools(TCmd::Run(cmd)));
}
fn set(r: &mut Rig, tool: &'static str, field: &'static str, v: &str) {
    r.run(Command::Tools(TCmd::Set { tool, field, value: v.into() }));
}
fn answer(r: &Rig, cmd: &str) -> Value {
    r.rt.state.engine.tools().and_then(|v| v.last.get(cmd).cloned()).unwrap_or_else(|| panic!("no answer of {cmd}: {}", r.rt.state.status))
}
fn select(r: &mut Rig, pitch: u8) {
    let id = r.rt.state.pr_notes().iter().find(|n| n.pitch == pitch).map(|n| n.id).unwrap_or_else(|| panic!("no note at {pitch}"));
    r.rt.update(|s, _| {
        s.sel_notes = vec![id];
        s.pr_active = true;
    });
    r.settle();
}
/// The engine's rows of the notes on `key`.
fn rows(r: &Rig, clip: &str, key: i64) -> Vec<Value> {
    r.call("note.list", json!({"clip": clip}))["notes"].as_array().unwrap().iter().filter(|n| n["key"] == key).cloned().collect()
}

#[test]
fn real_engine_w14_forms_reach_the_engine_and_the_model_follows() {
    let Some(mut r) = Rig::start("real-w14-tools") else { return };
    let keys = r.call("track.add", json!({"type": "instrument", "name": "Keys", "instrument": "tripleoscillator"}))["id"].as_str().unwrap().to_string();
    let clip = r.call("clip.add", json!({"track": keys, "position": 0, "length": 384, "name": "riff"}))["clip"].as_str().unwrap().to_string();
    for (key, pos, vel) in [(60, 0, 100), (64, 48, 80), (67, 96, 60)] {
        r.call("note.add", json!({"clip": clip, "key": key, "position": pos, "length": 24, "velocity": vel}));
    }
    r.settle();
    let ui = |id: &str| crate::zene_view::ui_id(id);
    let mut steps: Vec<Value> = Vec::new();
    // Run a form: the engine made `made` undo steps and the UI model equals the engine.
    let mut form = |r: &mut Rig, cmd: &'static str, made: i64| {
        let d0 = r.depth();
        run(r, cmd);
        let (d, depth) = (r.reconcile(), r.depth());
        eprintln!("real-w14-tools: {cmd}: {} difference(s), depth {d0} -> {depth}, {}", d.len(), r.rt.state.status);
        steps.push(json!({"form": cmd, "differences": d, "undo_depth": [d0, depth], "status": r.rt.state.status}));
        assert!(d.is_empty(), "{cmd}: {d:#?}");
        assert_eq!(depth - d0, made, "{cmd}: engine undo steps ({})", r.rt.state.status);
    };
    r.run(Command::OpenPianoRoll(ui(&clip)));
    // ---- one note's values
    select(&mut r, 64);
    set(&mut r, "note.velocity_set", "velocity", "150");
    form(&mut r, "note.velocity_set", 1);
    form(&mut r, "note.resize", 1);
    r.run(Command::Seek(3 * TPB));
    form(&mut r, "note.move", 1);
    form(&mut r, "note.probability_set", 1);
    form(&mut r, "note.slide_set", 1);
    let e4 = rows(&r, &clip, 64);
    assert_eq!(e4.len(), 1);
    assert_eq!((&e4[0]["velocity"], &e4[0]["length"], &e4[0]["position"], &e4[0]["probability"], &e4[0]["slide"]), (&json!(150), &json!(48), &json!(144), &json!(0.5), &json!(true)), "{}", e4[0]);
    // ---- the engine's note clipboard
    select(&mut r, 64);
    form(&mut r, "note.copy", 0);
    assert_eq!(answer(&r, "note.copy")["copied"], 1, "the roll's selection was the engine's: {}", answer(&r, "note.copy"));
    r.run(Command::Seek(6 * TPB));
    form(&mut r, "note.paste", 1);
    assert!(rows(&r, &clip, 64).iter().any(|n| n["position"] == 288), "{:?}", rows(&r, &clip, 64));
    select(&mut r, 67);
    form(&mut r, "note.cut", 1);
    assert!(rows(&r, &clip, 67).is_empty());
    // ---- a live take at the play head (bar 1): one undo step for the whole take
    r.run(Command::Seek(0));
    form(&mut r, "note.record_on", 1);
    set(&mut r, "note.record_on", "key", "D4");
    form(&mut r, "note.record_on", 0);
    assert!(r.rt.state.status.contains("inside the take's undo step"), "{}", r.rt.state.status);
    form(&mut r, "note.record_off", 0);
    form(&mut r, "note.record_end", 0);
    assert_eq!(answer(&r, "note.record_end")["count"], 1, "D4 was still held: {}", answer(&r, "note.record_end"));
    assert_eq!(rows(&r, &clip, 62).len(), 1);
    assert!(r.rt.state.pr_notes().iter().any(|n| n.pitch == 62), "the take's notes are in the roll");
    // ---- the project's seed
    form(&mut r, "note.random_seed_set", 1);
    form(&mut r, "note.random_seed_set", 0);
    form(&mut r, "note.random_seed_get", 0);
    assert_eq!(answer(&r, "note.random_seed_get")["seed"], 42);
    // ---- a scale of your own, the detected key's refusal, the tuning table
    form(&mut r, "scale.define", 1);
    assert_eq!(r.call("scale.custom", json!({}))["scales"]["My scale"], json!([0, 3, 5, 7, 10]));
    form(&mut r, "scale.custom", 0);
    assert_eq!(crate::w14_tools::answer("scale.custom", &answer(&r, "scale.custom")).unwrap(), "My scale (0 3 5 7 10)");
    set(&mut r, "scale.define", "degrees", "");
    form(&mut r, "scale.define", 1);
    assert_eq!(r.call("scale.custom", json!({}))["scales"], json!({}));
    form(&mut r, "scale.from_detected_key", 0);
    assert!(r.rt.state.status.contains("no detected key"), "the engine's refusal: {}", r.rt.state.status);
    form(&mut r, "mts.set_tuning", 1);
    let mts = r.call("mts.get_state", json!({}));
    assert_eq!((mts["frequencies"][69].as_f64(), &mts["active"]), (Some(432.0), &json!(true)));
    // ---- a parameter's trim and record flag on the selected track
    r.run(Command::SelectTrack(ui(&keys)));
    form(&mut r, "automation.trim_set", 1);
    assert_eq!(r.call("automation.trim_get", json!({"track": keys, "parameter": "inst/0"}))["offset"], -10);
    form(&mut r, "automation.trim_get", 0);
    assert_eq!(answer(&r, "automation.trim_get")["offset"], -10);
    // The record flag is the automation clip's: without one the engine refuses, in its words.
    form(&mut r, "automation.record_mode_set", 0);
    assert!(r.rt.state.status.contains("has no automation clip"), "{}", r.rt.state.status);
    r.run(Command::Arr(crate::arrange_cmd::ArrCmd::Op(crate::arrange_model::ArrOp::LaneAdd { track: ui(&keys), param: "inst/0".into() })));
    r.run(Command::SelectTrack(ui(&keys)));
    form(&mut r, "automation.record_mode_set", 1);
    form(&mut r, "automation.record_mode_set", 0);
    set(&mut r, "automation.trim_set", "parameter", "volume");
    form(&mut r, "automation.trim_set", 0);
    assert!(r.rt.state.status.contains("not a parameter id of the form <plugin>/<index>"), "the engine's refusal: {}", r.rt.state.status);
    form(&mut r, "automation.last_touched", 0);
    assert!(r.rt.state.status.contains("no addressable parameter has been touched yet"), "{}", r.rt.state.status);
    // ---- the MIDI ports the engine sees (read only: nothing is bound)
    form(&mut r, "midi.clients_list", 0);
    let ports = answer(&r, "midi.clients_list");
    assert!(ports["client"].is_string() && ports["clients"].is_array(), "{ports}");
    let engine = r.call("control.version", json!({}));
    r.finish("forms.mmpz", &json!({"steps": steps, "midi_clients_listed": ports["client_count"], "engine": engine}));
}
