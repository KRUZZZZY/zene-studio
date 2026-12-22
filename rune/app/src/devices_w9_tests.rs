//! W9: devices and racks, headless against the fake engine (which copies the real engine's answers
//! and refusals, measured in the W9 probes). Every edit is made from a control (a press, a key, a
//! pointer drag), and the view shows the engine's read after it. The real-engine versions are in
//! `real_devices_w9_tests.rs`.

use std::time::Duration;

use rune::{Key, Mods};
use serde_json::{Value, json};
use zene_link::fake::mixer::instrument;
use zene_link::fake::project::FProject;

use crate::arrange_tests::on_engine::Rig;
use crate::command::Command;
use crate::desk::DeskCmd;

/// Bass (TripleOscillator) and Keys (Audio File Processor), each on a channel of its own; Bass's channel carries an
/// Amplifier and a BassBooster; an audio track with one clip.
fn song() -> FProject {
    let names: Vec<String> = ["Bass", "Keys"].iter().map(|s| s.to_string()).collect();
    let mut p = FProject::with_tracks(&names, 120);
    p.instruments.insert(p.tracks[0].id.clone(), instrument("tripleoscillator"));
    p.instruments.insert(p.tracks[1].id.clone(), instrument("audiofileprocessor"));
    let ch = p.tracks[0].channel.clone().unwrap();
    p.edit("plugin.load", &json!({"target": ch, "device": "dev-10"})).unwrap();
    p.edit("plugin.load", &json!({"target": ch, "device": "dev-11"})).unwrap();
    let a = p.edit("track.add", &json!({"type": "sample", "name": "Drums"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
    p.edit("clip.import_file", &json!({"path": "/fake/factory-samples/Kick Loop.wav", "track": a, "position": 0})).unwrap();
    p.modified = false;
    p
}

fn rig(view: &str) -> Rig {
    rig_with(song(), view)
}

fn rig_with(p: FProject, view: &str) -> Rig {
    let mut r = Rig::new(p);
    r.settle();
    r.run(Command::SelectTrack(r.track("Bass").id));
    r.run(Command::Desk(DeskCmd::View(crate::devices_w9::VIEWS.iter().find(|v| v.0 == view).unwrap().0)));
    r.settle();
    r
}

fn press(r: &mut Rig, key: &str) {
    assert!(r.rt.find(key).is_some(), "no control {key}; status {}", r.rt.state.status);
    let k = key.to_string();
    r.rt.update(move |_, tx| tx.focus(k, true));
    r.frames(1);
    r.key(Key::Text(" ".into()), Mods::default());
    r.settle();
}

fn keyon(r: &mut Rig, key: &str, k: Key, mods: Mods) {
    let f = key.to_string();
    r.rt.update(move |_, tx| tx.focus(f, true));
    r.frames(1);
    r.key(k, mods);
    r.settle();
}

fn get(r: &Rig, cmd: &str, args: Value) -> Value {
    r.rt.state.engine.desk().and_then(|d| d.get(cmd, &args).cloned()).unwrap_or_default()
}

fn last(r: &Rig, cmd: &str) -> Value {
    r.fe.requests().into_iter().rfind(|q| q["cmd"] == cmd).map(|q| q["args"].clone()).unwrap_or_default()
}

fn ch(r: &Rig) -> String {
    crate::desk_ui::selected_channel(&r.rt.state).unwrap().1
}

fn depth(r: &Rig) -> usize {
    r.fe.undo_depth()
}

fn clean(r: &Rig, what: &str) {
    let v = crate::a11y_tests::violations(&r.rt, what);
    assert!(v.is_empty(), "{what}: {v:?}");
}

#[test]
fn the_rack_view_routes_splits_wraps_zones_and_binds_macros() {
    let mut r = rig("rack");
    let c = ch(&r);
    let rack = |r: &Rig| get(r, "rack.get_state", json!({"channel": c}));
    press(&mut r, "rk-split-mid_side");
    assert_eq!(r.fe.count("rack.split"), 0, "one chain: refused before sending, as the Qt menu disables it");
    assert!(r.rt.state.status.contains("add a parallel chain first"), "{}", r.rt.state.status);
    press(&mut r, "rk-add-chain");
    assert_eq!(rack(&r)["chain_count"], 2);
    press(&mut r, "rk-route-1");
    assert_eq!(rack(&r)["selected"], 1);
    press(&mut r, "rk-route-par");
    press(&mut r, "rk-split-bands");
    assert_eq!(rack(&r)["split"]["mode"], "bands");
    r.rt.update(|s, _| s.desk.rack.crossovers = rune::TextEdit::new("250 Hz, x"));
    keyon(&mut r, "rk-crossovers", Key::Enter, Mods::default());
    assert!(r.rt.state.status.contains("not a frequency"), "a bad crossover is refused with the reason");
    r.rt.update(|s, _| s.desk.rack.crossovers = rune::TextEdit::new("250"));
    keyon(&mut r, "rk-crossovers", Key::Enter, Mods::default());
    assert_eq!(rack(&r)["split"]["crossovers"], json!([250.0]));
    press(&mut r, "rk-wrap");
    assert_eq!(rack(&r)["chain_count"], 3);
    press(&mut r, "rk-rm-chain-2");
    assert_eq!(rack(&r)["chain_count"], 2);
    // A zone: chain 1, keys C2..B2 (36..47), velocities 0..200.
    press(&mut r, "rk-zf-owner-1");
    for _ in 0..3 { press(&mut r, "rk-zf-lk-uu"); }
    for _ in 0..7 { press(&mut r, "rk-zf-hk-dd"); }
    for _ in 0..4 { press(&mut r, "rk-zf-hk-u"); }
    press(&mut r, "rk-zf-add");
    assert_eq!(last(&r, "rack.zone_add"), json!({"channel": c, "chain": 1, "low_key": 36, "high_key": 47, "low_velocity": 0, "high_velocity": 200}));
    assert_eq!(rack(&r)["zones"][0]["high_key"], 47);
    assert!(r.rt.find("rk-keymap").is_some());
    // An out-of-range zone goes to the engine, which refuses it in its words (the UI never clamps).
    for _ in 0..3 { press(&mut r, "rk-zf-hv-uu"); }
    press(&mut r, "rk-zf-add");
    assert!(r.rt.state.status.contains("above the maximum 200"), "{}", r.rt.state.status);
    press(&mut r, "rk-zone-rm-zone-0");
    assert_eq!(rack(&r)["zone_count"], 0);
    // A macro, bound to an Amplifier's Volume and unbound again (the wrap emptied the channel's own
    // chain, so one is loaded first).
    r.run(Command::Desk(DeskCmd::Act { cmd: "plugin.load".into(), args: json!({"target": c, "device": "dev-10"}), label: "Load".into() }));
    r.settle();
    press(&mut r, "rack-macro");
    r.rt.update(|s, _| s.desk.edit = rune::TextEdit::new("Drive"));
    let k = format!("edit-macro-new:{c}");
    keyon(&mut r, &k, Key::Enter, Mods::default());
    let m = rack(&r)["macros"][0]["macro"].as_str().unwrap().to_string();
    press(&mut r, &format!("rk-bind-{m}"));
    press(&mut r, &format!("rk-bindp-{m}-0-2"));
    assert_eq!(rack(&r)["macros"][0]["target_count"], 1, "{}", r.rt.state.status);
    press(&mut r, &format!("rk-unbind-{m}-0"));
    assert_eq!(rack(&r)["macros"][0]["target_count"], 0);
    // Receive Keys's channel here: a Receiver device on this chain and a send.
    let keys_ch = r.rt.state.engine.mixer_view().unwrap().strip(r.track("Keys").id).unwrap().channel.clone().unwrap();
    press(&mut r, &format!("rk-recv-{keys_ch}"));
    assert!(r.fe.project().chains.get(&c).unwrap().iter().any(|d| d.name == "Receiver"));
    assert!(r.reconcile().is_empty());
    clean(&r, "rack view");
}

#[test]
fn the_xy_pad_moves_two_macros_by_pointer_and_keys_in_one_undo_step() {
    let mut r = rig("rack");
    r.fe.manual_merge_clock();
    let c = ch(&r);
    assert!(r.rt.find("xy-pad").is_none(), "no pad without macros");
    for n in ["X", "Y"] {
        r.run(Command::Desk(DeskCmd::Act { cmd: "rack.macro_add".into(), args: json!({"channel": c, "name": n}), label: "Add Macro".into() }));
        r.settle();
    }
    let macros = |r: &Rig| get(r, "rack.get_state", json!({"channel": c}))["macros"].clone();
    // Keys: Right 1%, Shift+Up 10%, End = 1.
    keyon(&mut r, "xy-pad", Key::Right, Mods::default());
    keyon(&mut r, "xy-pad", Key::Up, Mods { shift: true, ..Mods::default() });
    assert_eq!(last(&r, "rack.macro_set_pair")["x_value"], 0.01);
    let m = macros(&r);
    assert_eq!((m[0]["value"].as_f64(), m[1]["value"].as_f64()), (Some(0.01), Some(0.1)), "{}", r.rt.state.status);
    // A pointer drag across the pad: values stream, ONE engine undo step.
    r.fe.advance_merge_clock(Duration::from_secs(1));
    let d0 = depth(&r);
    let rect = r.rt.presented("xy-pad").unwrap().0;
    let (x0, y0) = (rect[0] + 10.0, rect[1] + rect[3] - 10.0);
    let sent0 = r.fe.count("rack.macro_set_pair");
    r.drag((x0, y0), (rect[2] * 0.6, -rect[3] * 0.5), false);
    r.settle();
    assert!(r.fe.count("rack.macro_set_pair") - sent0 >= 3, "the drag streams");
    assert_eq!(depth(&r) - d0, 1, "one undo step for the drag");
    let m = macros(&r);
    assert!(m[0]["value"].as_f64().unwrap() > 0.5 && m[1]["value"].as_f64().unwrap() > 0.4, "{m}");
    assert!(r.rt.state.desk.rack.xy.is_none(), "the engine's values are shown after the drag");
    // Both axes on one macro: rack.macro_set, X only (the engine refuses a pair of one macro).
    let x = m[0]["macro"].as_str().unwrap().to_string();
    press(&mut r, &format!("xy-1-{x}"));
    keyon(&mut r, "xy-pad", Key::Home, Mods::default());
    assert_eq!(last(&r, "rack.macro_set"), json!({"channel": c, "macro": x, "value": 0.0}));
    clean(&r, "XY pad");
}

#[test]
fn the_chain_canvas_draws_the_wiring_moves_devices_and_refuses_cable_edits_with_the_engines_reason() {
    let mut r = rig("canvas");
    let c = ch(&r);
    assert!(r.rt.find("canvas-node-2").is_some() && r.rt.find("canvas-node-3").is_none(), "Input and two devices");
    assert!(r.rt.find("canvas-cable-1").is_some(), "the derived wiring: two cables");
    // A cable by pointer, then by keys: the engine says the chain is not editable; nothing is sent.
    let from = r.at("canvas-out-0");
    let to = r.at("canvas-node-2");
    r.drag(from, (to.0 - from.0 - 40.0, 0.0), false);
    assert!(r.rt.state.status.contains("cannot be changed here"), "{}", r.rt.state.status);
    keyon(&mut r, "canvas-node-0", Key::Text("c".into()), Mods::default());
    keyon(&mut r, "canvas-node-2", Key::Enter, Mods::default());
    assert!(r.rt.state.status.contains("cannot be changed here"), "{}", r.rt.state.status);
    keyon(&mut r, "canvas-cable-0", Key::Delete, Mods::default());
    assert_eq!(r.fe.count("patcher.set_wiring"), 0, "no wiring edit is sent to a chain the engine says is not editable");
    press(&mut r, "canvas-reset");
    assert_eq!(last(&r, "patcher.set_wiring"), json!({"target": c}));
    // Devices: move the BassBooster first, then remove the Amplifier.
    let ids: Vec<String> = r.fe.project().chains.get(&c).unwrap().iter().map(|d| d.id.clone()).collect();
    keyon(&mut r, "canvas-node-2", Key::Left, Mods::default());
    assert_eq!(r.fe.project().chains.get(&c).unwrap()[0].id, ids[1]);
    keyon(&mut r, "canvas-node-2", Key::Delete, Mods::default());
    assert_eq!(r.fe.project().chains.get(&c).unwrap().len(), 1);
    assert!(r.reconcile().is_empty());
    clean(&r, "chain canvas");
}

/// Keys's channel with three Neural Amp Modelers: a chain the engine renders through its graph.
fn amps(r: &mut Rig) -> String {
    r.run(Command::SelectTrack(r.track("Keys").id));
    let c = ch(r);
    for _ in 0..3 {
        r.run(Command::Desk(DeskCmd::Act { cmd: "plugin.load".into(), args: json!({"target": c, "device": "dev-14"}), label: "Load".into() }));
        r.settle();
    }
    c
}

fn wires(r: &Rig, c: &str) -> Vec<(String, String)> {
    get(r, "patcher.get_state", json!({"target": c}))["effective_wiring"]["edges"].as_array().unwrap().iter().map(|e| (e["from"].as_str().unwrap().to_string(), e["to"].as_str().unwrap().to_string())).collect()
}

#[test]
fn the_chain_canvas_rewires_a_graph_rendered_chain_by_pointer_and_keys() {
    let mut r = rig("canvas");
    let c = amps(&mut r);
    let w = |a: &str, b: &str| (a.to_string(), b.to_string());
    assert_eq!(wires(&r, &c), vec![w("input", "effect:0"), w("effect:0", "effect:1"), w("effect:1", "effect:2")]);
    let (d0, saved) = (depth(&r), r.fe.project().modified);
    // Keys: C on the input, Enter on the second device: a cable input > effect:1.
    keyon(&mut r, "canvas-node-0", Key::Text("c".into()), Mods::default());
    keyon(&mut r, "canvas-node-2", Key::Enter, Mods::default());
    assert_eq!(last(&r, "patcher.set_wiring")["edges"].as_array().unwrap().len(), 4, "the whole new wiring in one command: {}", r.rt.state.status);
    assert!(wires(&r, &c).contains(&w("input", "effect:1")));
    assert!(r.rt.find("canvas-cable-3").is_some(), "the new cable is drawn");
    // Pointer: from the first device's output port onto the third device's input side.
    let from = r.at("canvas-out-1");
    let to = r.at("canvas-node-3");
    r.drag(from, (to.0 - from.0 - 40.0, 0.0), false);
    r.settle();
    assert!(wires(&r, &c).contains(&w("effect:0", "effect:2")), "{}", r.rt.state.status);
    // The same cable again is refused before sending, as the Qt canvas does.
    let sent = r.fe.count("patcher.set_wiring");
    r.drag(from, (to.0 - from.0 - 40.0, 0.0), false);
    r.settle();
    assert!(r.rt.state.status.contains("wired already"), "{}", r.rt.state.status);
    assert_eq!(r.fe.count("patcher.set_wiring"), sent);
    // A cycle is the engine's to refuse, in its words; the wiring stays.
    keyon(&mut r, "canvas-node-3", Key::Text("c".into()), Mods::default());
    keyon(&mut r, "canvas-node-1", Key::Enter, Mods::default());
    assert!(r.rt.state.status.contains("the wiring has a cycle"), "{}", r.rt.state.status);
    assert_eq!(wires(&r, &c).len(), 5);
    // A cable's handle: selected by a press and disconnected with the button; another with Delete.
    let i = wires(&r, &c).iter().position(|e| *e == w("input", "effect:1")).unwrap();
    press(&mut r, &format!("canvas-cable-{i}"));
    press(&mut r, "canvas-sel-disconnect");
    assert!(!wires(&r, &c).contains(&w("input", "effect:1")));
    let i = wires(&r, &c).iter().position(|e| *e == w("effect:0", "effect:2")).unwrap();
    keyon(&mut r, &format!("canvas-cable-{i}"), Key::Delete, Mods::default());
    assert_eq!(wires(&r, &c).len(), 3);
    // The output: O on a node, and the selection's button; the engine refuses an output the input
    // cannot reach.
    keyon(&mut r, "canvas-node-2", Key::Text("o".into()), Mods::default());
    assert_eq!(get(&r, "patcher.get_state", json!({"target": c}))["effective_wiring"]["output"], "effect:1");
    press(&mut r, "canvas-node-3");
    press(&mut r, "canvas-sel-output");
    assert_eq!(get(&r, "patcher.get_state", json!({"target": c}))["effective_wiring"]["output"], "effect:2");
    let i = wires(&r, &c).iter().position(|e| *e == w("effect:1", "effect:2")).unwrap();
    keyon(&mut r, &format!("canvas-cable-{i}"), Key::Delete, Mods::default());
    assert!(r.rt.state.status.contains("cannot reach the output node effect:2"), "{}", r.rt.state.status);
    assert_eq!(wires(&r, &c).len(), 3, "a refused edit changes nothing");
    // A wiring is session state in the engine: no undo step, the project not modified by it.
    assert_eq!((depth(&r), r.fe.project().modified), (d0, saved));
    // The selection's Move and Remove (the Qt canvas's buttons).
    let ids: Vec<String> = r.fe.project().chains.get(&c).unwrap().iter().map(|d| d.id.clone()).collect();
    press(&mut r, "canvas-node-1");
    press(&mut r, "canvas-sel-right");
    assert_eq!(r.fe.project().chains.get(&c).unwrap()[1].id, ids[0]);
    assert_eq!(r.rt.state.desk.rack.node, Some(2), "the selection follows the device");
    press(&mut r, "canvas-sel-remove");
    assert_eq!(r.fe.project().chains.get(&c).unwrap().len(), 2);
    press(&mut r, "canvas-reset");
    assert_eq!(wires(&r, &c), vec![w("input", "effect:0"), w("effect:0", "effect:1")]);
    assert!(r.reconcile().is_empty());
    clean(&r, "chain canvas, editable");
}

#[test]
fn device_cards_insert_before_after_move_bypass_fold_and_parallel_chains() {
    let mut r = rig("chain");
    let c = ch(&r);
    let chain = |r: &Rig| r.fe.project().chains.get(&c).unwrap().iter().map(|d| d.name.clone()).collect::<Vec<_>>();
    let ids: Vec<String> = r.fe.project().chains.get(&c).unwrap().iter().map(|d| d.id.clone()).collect();
    press(&mut r, &format!("card-before-{}", ids[1]));
    press(&mut r, "cards-pick-dev-10");
    assert_eq!(chain(&r), vec!["Amplifier", "Amplifier", "BassBooster"]);
    assert_eq!(last(&r, "plugin.load")["position"], 1);
    press(&mut r, &format!("card-after-{}", ids[1]));
    r.rt.update(|s, _| s.desk.rack.find = rune::TextEdit::new("bass"));
    r.frames(2);
    assert!(r.rt.find("cards-pick-dev-10").is_none(), "the filter narrows the list");
    press(&mut r, "cards-pick-dev-11");
    assert_eq!(chain(&r), vec!["Amplifier", "Amplifier", "BassBooster", "BassBooster"]);
    press(&mut r, &format!("card-left-{}", ids[1]));
    assert_eq!(r.fe.project().chains.get(&c).unwrap()[1].id, ids[1]);
    press(&mut r, &format!("card-on-{}", ids[0]));
    assert!(!r.fe.project().chains.get(&c).unwrap()[0].enabled);
    press(&mut r, &format!("card-fold-{}", ids[0]));
    assert_eq!(r.fe.project().desk.devices.rackx.folded.len(), 1);
    press(&mut r, &format!("card-rand-{}", ids[0]));
    assert_eq!(last(&r, "plugin.randomise"), json!({"target": c, "plugin": ids[0]}), "W15: Randomise is the engine's own amount, as the Qt entry");
    typed(&mut r, &format!("blend:{c}:{}", ids[0]), "0.5");
    assert!(r.rt.state.status.contains("store the two settings"), "the engine's refusal: {}", r.rt.state.status);
    press(&mut r, &format!("card-rm-{}", ids[0]));
    assert!(!r.fe.project().chains.get(&c).unwrap().iter().any(|d| d.id == ids[0]));
    // A parallel chain: its device count and Add.
    r.run(Command::Desk(DeskCmd::Act { cmd: "rack.add_chain".into(), args: json!({"channel": c}), label: "Add".into() }));
    r.settle();
    press(&mut r, "cards-add-chain-1");
    press(&mut r, "cards-pick-dev-10");
    assert_eq!(last(&r, "plugin.load"), json!({"target": c, "device": "dev-10", "chain": 1}));
    assert_eq!(get(&r, "rack.get_state", json!({"channel": c}))["chains"][1]["devices"], 1);
    // Find Parameter lists matches; each opens its device.
    r.rt.update(|s, _| s.desk.rack.pfind = rune::TextEdit::new("gain"));
    keyon(&mut r, "cards-find", Key::Enter, Mods::default());
    assert!(r.rt.elements().iter().any(|e| e.key.as_deref().is_some_and(|k| k.starts_with("cards-found-"))), "matches listed");
    assert!(r.reconcile().is_empty());
    clean(&r, "device cards");
}

#[test]
fn the_drum_rack_is_built_its_pads_drawn_renamed_rekeyed_and_given_effects() {
    let mut r = rig("drums");
    assert!(r.rt.find("drum-new").is_some(), "Bass is no drum rack: the view offers a new one");
    r.rt.update(|s, _| s.desk.rack.path = rune::TextEdit::new("/fake/samples/kick.wav"));
    keyon(&mut r, "drum-path", Key::Enter, Mods::default());
    press(&mut r, "drum-new");
    let rack = r.fe.project().desk.devices.rackx.drums[0].clone();
    let folder = rack.0.clone();
    r.run(Command::SelectTrack(crate::zene_view::ui_id(&folder)));
    r.settle();
    assert!(r.rt.find("drum-pad-0").is_some(), "the pad grid");
    r.rt.update(|s, _| s.desk.rack.path = rune::TextEdit::new("/fake/samples/snare.wav"));
    keyon(&mut r, "drum-path", Key::Enter, Mods::default());
    press(&mut r, "drum-add-pad");
    let pads = |r: &Rig| get(r, "track.drum_rack_get_state", json!({"track": folder}))["pads"].clone();
    assert_eq!(pads(&r)[1]["key"], 37, "the next key after the first pad");
    press(&mut r, "drum-pad-0");
    r.rt.update(|s, _| s.desk.rack.pad_name = rune::TextEdit::new("Boom"));
    keyon(&mut r, "drum-name", Key::Enter, Mods::default());
    press(&mut r, "drum-key+12");
    assert_eq!((pads(&r)[0]["name"].as_str(), pads(&r)[0]["key"].as_i64()), (Some("Boom"), Some(48)));
    r.rt.update(|s, _| s.proj.set_text(crate::drum_ui::FILE, "/nope/missing.wav"));
    press(&mut r, "drum-sample");
    assert!(r.rt.state.status.contains("no sample file"), "the engine's refusal: {}", r.rt.state.status);
    press(&mut r, "drum-fx-add-dev-10");
    let fx = pads(&r)[0]["chain"][0]["id"].as_str().unwrap().to_string();
    press(&mut r, &format!("drum-fx-on-{fx}"));
    assert_eq!(pads(&r)[0]["chain"][0]["enabled"], false);
    press(&mut r, &format!("drum-fx-rm-{fx}"));
    assert_eq!(pads(&r)[0]["chain"], json!([]));
    clean(&r, "drum rack");
}

#[test]
fn the_instrument_panel_groups_knobs_selectors_and_switches() {
    let mut r = rig("synth");
    let t = format!("trk-{}", r.track("Bass").id);
    assert!(r.rt.find("synth-group-Osc 1").is_some() && r.rt.find("synth-group-Osc 2").is_some(), "grouped by the engine's names");
    keyon(&mut r, "synth-knob-0", Key::Up, Mods::default());
    assert_eq!(last(&r, "plugin.param_set"), json!({"target": t, "plugin": "inst", "index": 0, "value": 34.0}));
    press(&mut r, "synth-sel-3-5");
    assert_eq!(last(&r, "plugin.param_set")["value"], 5.0, "a wave shape is a row of the engine's values");
    press(&mut r, "synth-switch-5");
    assert_eq!(last(&r, "plugin.param_set")["index"], 5);
    assert!(r.rt.find("synth-ro-6").is_some(), "a read-only value is shown, never a control");
    // Typed: refused outside the range (never clamped), then sent.
    keyon(&mut r, "synth-knob-1", Key::Enter, Mods::default());
    r.rt.update(|s, _| s.plugins.edit = rune::TextEdit::new("500"));
    keyon(&mut r, "synth-entry", Key::Enter, Mods::default());
    assert!(r.rt.state.status.to_lowercase().contains("outside") || r.rt.state.status.contains("100"), "{}", r.rt.state.status);
    r.rt.update(|s, _| s.plugins.edit = rune::TextEdit::new("-20"));
    keyon(&mut r, "synth-entry", Key::Enter, Mods::default());
    assert_eq!(last(&r, "plugin.param_set")["value"], -20.0);
    // A knob drag streams and is one undo step.
    r.fe.manual_merge_clock();
    r.fe.advance_merge_clock(Duration::from_secs(1));
    let d0 = depth(&r);
    let k = r.at("synth-knob-4");
    r.drag(k, (0.0, -40.0), false);
    r.settle();
    assert_eq!(depth(&r) - d0, 1, "one step for the drag; status {}", r.rt.state.status);
    assert!(r.fe.project().instruments.get(&t).unwrap().params[4].value > 33.0);
    clean(&r, "instrument panel");
}

#[test]
fn clip_effects_add_move_bypass_and_set_parameters() {
    let mut r = rig("clipfx");
    let clip = r.rt.state.project.clips.iter().find(|c| matches!(c.kind, crate::model::ClipKind::Audio { .. })).unwrap().id;
    r.rt.update(move |s, _| s.sel = crate::state::Selection::Clips(vec![clip]));
    r.settle();
    let cid = format!("clip-{clip}");
    for _ in 0..2 {
        press(&mut r, "clipfx-add");
        press(&mut r, "cards-pick-dev-10");
    }
    let ids: Vec<String> = r.fe.project().chains.get(&cid).unwrap().iter().map(|d| d.id.clone()).collect();
    assert_eq!(ids.len(), 2);
    press(&mut r, &format!("clipfx-down-{}", ids[0]));
    assert_eq!(r.fe.project().chains.get(&cid).unwrap()[1].id, ids[0]);
    press(&mut r, &format!("clipfx-on-{}", ids[0]));
    assert!(!r.fe.project().chains.get(&cid).unwrap()[1].enabled);
    press(&mut r, &format!("clipfx-open-{}", ids[0]));
    press(&mut r, &format!("clipfx-p-{}-2-++", ids[0]));
    assert_eq!(last(&r, "plugin.param_set")["index"], 2);
    assert!((r.fe.project().chains.get(&cid).unwrap()[1].params[2].value - 101.0).abs() < 1e-6, "Volume up ten steps of 0.1");
    press(&mut r, &format!("clipfx-rm-{}", ids[1]));
    assert_eq!(r.fe.project().chains.get(&cid).unwrap().len(), 1);
    clean(&r, "clip effects");
}

#[test]
fn layer_zones_menu_views_and_the_strip_latency_read() {
    let mut r = rig("instrument");
    let t = format!("trk-{}", r.track("Bass").id);
    for _ in 0..4 { press(&mut r, "ins-zf-lk-uu"); }
    press(&mut r, "ins-zf-add");
    assert_eq!(last(&r, "rack.layer_zone_add"), json!({"target": t, "layer": "layer-0", "low_key": 48, "high_key": 127, "low_velocity": 0, "high_velocity": 200}));
    assert_eq!(get(&r, "rack.layers", json!({"target": t}))["zones"][0]["low_key"], 48);
    // Changed in place by the form's ranges: the same zone, one step.
    press(&mut r, "ins-zf-lk-uu");
    press(&mut r, "ins-zone-set-zone-0");
    assert_eq!(last(&r, "rack.layer_zone_set"), json!({"target": t, "zone": "zone-0", "low_key": 60, "high_key": 127, "low_velocity": 0, "high_velocity": 200}));
    let zones = get(&r, "rack.layers", json!({"target": t}))["zones"].clone();
    assert_eq!((zones.as_array().unwrap().len(), &zones[0]["low_key"], &zones[0]["layer"]), (1, &json!(60), &json!("layer-0")));
    press(&mut r, "ins-zone-rm-zone-0");
    assert_eq!(get(&r, "rack.layers", json!({"target": t}))["zones"], json!([]));
    clean(&r, "layer zones");
    // Every wave-3 view is in the View menu (and the palette), and the Clip menu has Clip Effects.
    for (id, view) in [("view.device_chain", "chain"), ("view.rack", "rack"), ("view.chain_canvas", "canvas"), ("view.drum_rack", "drums"), ("view.instrument_panel", "synth"), ("view.clip_effects", "clipfx"), ("clip.effects", "clipfx")] {
        let a = crate::command::ACTIONS.iter().find(|a| a.id == id).unwrap();
        r.run(a.command.clone());
        r.settle();
        assert_eq!((r.rt.state.desk.choice("devices-view"), r.rt.state.show_dock), (Some(view), true));
    }
    // The Mixer tab reads pdc.report once for the strips' tooltips.
    r.run(Command::ShowMixer);
    r.settle();
    assert!(r.fe.count("pdc.report") >= 1);
    let bass = r.track("Bass").id;
    let help = r.rt.elements().iter().find(|e| e.key.as_deref() == Some(&format!("strip-{bass}"))).and_then(|e| e.help.clone());
    assert_eq!(help.as_deref(), Some("Bass"), "no latency: the name alone, as the Qt strip");
}

/// Type `text` into the desk field `key` (pressed open first) and submit it.
fn typed(r: &mut Rig, key: &str, text: &str) {
    press(r, key);
    let t = text.to_string();
    r.rt.update(move |s, _| s.desk.edit = rune::TextEdit::new(&t));
    keyon(r, &format!("edit-{key}"), Key::Enter, Mods::default());
}

fn choose_file(r: &mut Rig, path: &'static str) {
    r.rt.update(move |s, _| s.proj.set_text(crate::drum_ui::FILE, path));
    r.settle();
}

#[test]
fn a_cards_more_section_sets_options_aliases_an_impulse_response_and_a_recorder() {
    let mut r = rig("chain");
    let c = ch(&r);
    let id = r.fe.project().chains.get(&c).unwrap()[0].id.clone();
    let dev = json!({"target": c, "plugin": id});
    let opts = |r: &Rig, id: &str| get(r, "plugin.options", json!({"target": c, "plugin": id}));
    assert_eq!(r.fe.count("plugin.options"), 0, "nothing is read for a closed section");
    press(&mut r, &format!("card-more-{id}"));
    assert_eq!(opts(&r, &id)["latency_override"], -1);
    press(&mut r, &format!("more-keep-{id}"));
    press(&mut r, &format!("more-generic-{id}"));
    assert_eq!((opts(&r, &id)["keep_running"].clone(), opts(&r, &id)["generic_editor"].clone()), (json!(true), json!(true)));
    // The latency delay compensation uses: typed in frames (a fraction refused), then its own again.
    typed(&mut r, &format!("latency:{c}:{id}"), "1.5");
    assert!(r.rt.state.status.contains("not a whole number of frames"), "{}", r.rt.state.status);
    r.rt.update(|s, _| s.desk.edit = rune::TextEdit::new("128"));
    keyon(&mut r, &format!("edit-latency:{c}:{id}"), Key::Enter, Mods::default());
    assert_eq!(opts(&r, &id)["latency_override"], 128);
    press(&mut r, &format!("more-latency-own-{id}"));
    assert_eq!(opts(&r, &id)["latency_override"], -1);
    let sent = r.fe.count("plugin.options");
    typed(&mut r, &format!("scale:{c}:{id}"), "5");
    assert!(r.rt.state.status.contains("outside 0.5..3"), "refused before sending, never clamped: {}", r.rt.state.status);
    assert_eq!(r.fe.requests().iter().filter(|q| q["cmd"] == "plugin.options" && q["args"].get("editor_scale").is_some()).count(), 0);
    let _ = sent;
    r.rt.update(|s, _| s.desk.edit = rune::TextEdit::new("2"));
    keyon(&mut r, &format!("edit-scale:{c}:{id}"), Key::Enter, Mods::default());
    assert_eq!(opts(&r, &id)["editor_scale"], 2.0);
    // Rename Parameter: an alias, found by Find Parameter, and its own name back with an empty one.
    typed(&mut r, &format!("alias:{c}:{id}:2"), "Loudness");
    let mut want = dev.clone();
    want["index"] = json!(2);
    want["alias"] = json!("Loudness");
    assert_eq!(last(&r, "plugin.param_rename"), want);
    assert_eq!(opts(&r, &id)["aliases"]["Volume"], "Loudness");
    r.rt.update(|s, _| s.desk.rack.pfind = rune::TextEdit::new("loud"));
    keyon(&mut r, "cards-find", Key::Enter, Mods::default());
    assert!(r.rt.find(&format!("cards-found-{id}-2")).is_some(), "found by its alias");
    typed(&mut r, &format!("alias:{c}:{id}:2"), "");
    assert_eq!(opts(&r, &id)["aliases"], json!({}));
    // A Convolution Reverb's impulse response, from the chosen file.
    for d in ["dev-15", "dev-16"] {
        r.run(Command::Desk(DeskCmd::Act { cmd: "plugin.load".into(), args: json!({"target": c, "device": d}), label: "Load".into() }));
        r.settle();
    }
    let chain = r.fe.project().chains.get(&c).unwrap().clone();
    let (rev, rec) = (chain[chain.len() - 2].id.clone(), chain[chain.len() - 1].id.clone());
    assert!(r.rt.find(&format!("more-impulse-{id}")).is_none(), "only a Convolution Reverb has an impulse response");
    press(&mut r, &format!("card-more-{rev}"));
    choose_file(&mut r, "/nope/ir.wav");
    press(&mut r, &format!("more-impulse-{rev}"));
    assert!(r.rt.state.status.contains("no such file: /nope/ir.wav"), "{}", r.rt.state.status);
    choose_file(&mut r, "/fake/ir.wav");
    press(&mut r, &format!("more-impulse-{rev}"));
    assert_eq!(last(&r, "plugin.impulse_load")["path"], "/fake/ir.wav");
    // A Recorder: no take yet; recording makes no undo step; the take lands on a new track.
    press(&mut r, &format!("card-more-{rec}"));
    press(&mut r, &format!("more-rec-land-{rec}"));
    assert!(r.rt.state.status.contains("has no take on disk"), "{}", r.rt.state.status);
    let d0 = depth(&r);
    press(&mut r, &format!("more-rec-on-{rec}"));
    assert!(r.rt.state.status.contains("recording to"), "the engine's answer is said: {}", r.rt.state.status);
    press(&mut r, &format!("more-rec-off-{rec}"));
    assert!(r.rt.state.status.contains("stopped"), "{}", r.rt.state.status);
    assert_eq!(depth(&r), d0, "a take is a file, not a project edit");
    let tracks = r.fe.project().tracks.len();
    press(&mut r, &format!("more-rec-land-{rec}"));
    assert_eq!((r.fe.project().tracks.len(), depth(&r)), (tracks + 1, d0 + 1));
    assert!(r.reconcile().is_empty());
    clean(&r, "card More");
}

#[test]
fn the_track_column_names_mutes_routes_delays_and_opens_files_for_instrument_and_sample_tracks() {
    let mut r = rig("instrument");
    let bass = r.track("Bass").id;
    let t = format!("trk-{bass}");
    let ft = |r: &Rig, id: &str| r.fe.project().tracks.iter().find(|x| x.id == id).unwrap().clone();
    assert!(r.rt.find("trk-col").is_some() && r.rt.find("ins-layers").is_some(), "the track's column beside the layer rack");
    typed(&mut r, &format!("trk-name:{t}"), "  ");
    assert!(r.rt.state.status.contains("A name is needed"), "{}", r.rt.state.status);
    r.rt.update(|s, _| s.desk.edit = rune::TextEdit::new("Sub"));
    keyon(&mut r, &format!("edit-trk-name:{t}"), Key::Enter, Mods::default());
    assert_eq!(ft(&r, &t).name, "Sub");
    assert_eq!(r.rt.state.project.track(bass).unwrap().name, "Sub", "the store follows the engine's event");
    press(&mut r, "trk-mute");
    assert!(ft(&r, &t).muted);
    press(&mut r, "trk-mute");
    press(&mut r, "trk-solo");
    assert!(ft(&r, &t).soloed && !ft(&r, &t).muted);
    press(&mut r, "trk-solo");
    let ch0 = ft(&r, &t).channel.clone();
    press(&mut r, "trk-ch-next");
    assert_ne!(ft(&r, &t).channel, ch0, "the next mixer channel");
    press(&mut r, "trk-ch-prev");
    assert_eq!(ft(&r, &t).channel, ch0);
    // The note delay is the engine's read; typed in milliseconds, refused outside 0..500.
    assert_eq!(get(&r, "track.set_delay", json!({"track": t}))["delay_ms"], 0);
    typed(&mut r, &format!("trk-delay:{t}"), "900");
    assert!(r.rt.state.status.contains("outside 0..500"), "{}", r.rt.state.status);
    r.rt.update(|s, _| s.desk.edit = rune::TextEdit::new("20"));
    keyon(&mut r, &format!("edit-trk-delay:{t}"), Key::Enter, Mods::default());
    assert_eq!(get(&r, "track.set_delay", json!({"track": t}))["delay_ms"], 20);
    // A file the instrument does not open is the engine's to refuse; a preset saved and put back.
    choose_file(&mut r, "/fake/kick.wav");
    press(&mut r, "trk-open-file");
    assert!(r.rt.state.status.contains("does not open .wav files"), "{}", r.rt.state.status);
    choose_file(&mut r, "/fake/sub.xpf");
    press(&mut r, "trk-preset-save");
    press(&mut r, "trk-preset-load");
    assert_eq!(last(&r, "track.preset_load"), json!({"track": t, "path": "/fake/sub.xpf"}));
    assert!(!r.rt.state.status.contains("refused"), "{}", r.rt.state.status);
    press(&mut r, "trk-effects");
    assert_eq!(r.rt.state.desk.choice("devices-view"), Some("chain"));
    clean(&r, "instrument track column");
    // The Audio File Processor opens the chosen sample from its panel.
    let keys = r.track("Keys").id;
    r.run(Command::SelectTrack(keys));
    r.run(Command::Desk(DeskCmd::View("synth")));
    r.settle();
    assert!(r.rt.find("synth-head").is_some());
    choose_file(&mut r, "/fake/kick.wav");
    press(&mut r, "synth-open-file");
    assert_eq!(last(&r, "plugin.open_file"), json!({"target": format!("trk-{keys}"), "path": "/fake/kick.wav"}));
    assert_eq!(r.fe.project().desk.devices.rackx.files, vec![(format!("trk-{keys}"), "/fake/kick.wav".to_string())]);
    assert_eq!(r.rt.state.project.track(keys).unwrap().name, "kick", "the engine names the track after the file; the UI follows");
    // A sample track: its own column (the Qt sample track window), no instrument pages.
    let drums = r.track("Drums").id;
    r.run(Command::SelectTrack(drums));
    r.run(Command::Desk(DeskCmd::View("instrument")));
    r.settle();
    assert!(r.rt.find("trk-col").is_some() && r.rt.find("ins-layers").is_none() && r.rt.find("trk-open-file").is_none());
    assert_eq!(r.fe.requests().iter().filter(|q| q["cmd"] == "track.set_delay" && q["args"]["track"] == format!("trk-{drums}").as_str()).count(), 0, "no note delay is read for a sample track");
    press(&mut r, "trk-mute");
    assert!(ft(&r, &format!("trk-{drums}")).muted);
    typed(&mut r, &format!("trk-name:trk-{drums}"), "Loops");
    assert_eq!(ft(&r, &format!("trk-{drums}")).name, "Loops");
    assert!(r.reconcile().is_empty());
    clean(&r, "sample track column");
}

#[test]
fn the_hosting_mode_is_chosen_where_the_engine_says_a_device_can() {
    // Keys carries ZynAddSubFX: the one built-in with a client executable.
    let mut p = song();
    let keys = p.tracks[1].id.clone();
    p.instruments.insert(keys.clone(), instrument("zynaddsubfx"));
    let mut r = rig_with(p, "synth");
    r.run(Command::SelectTrack(r.track("Keys").id));
    r.settle();
    let host = |r: &Rig| r.fe.project().desk.devices.rackx.hosted.iter().find(|h| h.0 == keys).cloned();
    let checked = |r: &Rig, key: &str| crate::a11y_tests::tree_nodes(&r.rt).iter().find(|n| n["key"] == key).map(|n| n["states"].to_string()).unwrap_or_default();
    let (inp, sep) = (format!("synth-host-{keys}-inst-in-process"), format!("synth-host-{keys}-inst-separate-process"));
    assert!(checked(&r, &inp).contains("\"checked\""), "in this process to begin with: {}", checked(&r, &inp));
    let d0 = depth(&r);
    press(&mut r, &sep);
    assert_eq!(host(&r).map(|h| h.1), Some("separate-process".to_string()), "{}", r.rt.state.status);
    assert_eq!(depth(&r) - d0, 1, "one undo step");
    assert!(checked(&r, &sep).contains("\"checked\""));
    press(&mut r, &sep);
    assert_eq!(depth(&r) - d0, 1, "the mode it has already: no step");
    // Restart the client: a new process, no undo step.
    let pid = host(&r).unwrap().2;
    press(&mut r, &format!("synth-host-restart-{keys}-inst"));
    assert!(host(&r).unwrap().2 != pid && depth(&r) - d0 == 1);
    // Back in this process: the engine calls the state client-exited; the chip says in-process.
    press(&mut r, &inp);
    assert_eq!(host(&r).map(|h| h.1), Some("client-exited".to_string()));
    assert!(checked(&r, &inp).contains("\"checked\"") && r.rt.find(&format!("synth-host-restart-{keys}-inst")).is_none());
    clean(&r, "instrument hosting");
    // The Console view's Device hosting column lists the instrument with the same chips, and an
    // effect with the engine's reason (it cannot choose).
    r.run(Command::Desk(DeskCmd::Show(false)));
    r.run(Command::Desk(DeskCmd::Choose { slot: "routing-view".into(), value: "console".into() }));
    r.settle();
    assert!(r.rt.find(&format!("oop-{keys}-inst-separate-process")).is_some(), "the instrument is listed");
    press(&mut r, &format!("oop-{keys}-inst-separate-process"));
    assert_eq!(host(&r).map(|h| h.1), Some("separate-process".to_string()));
    r.run(Command::SelectTrack(r.track("Bass").id));
    r.run(Command::Desk(DeskCmd::View("chain")));
    r.settle();
    let c = ch(&r);
    let id = r.fe.project().chains.get(&c).unwrap()[0].id.clone();
    assert!(r.rt.find(&format!("card-host-{c}-{id}")).is_some() && r.rt.find(&format!("card-host-{c}-{id}-separate-process")).is_none(), "an effect's hosting is said, with no choice");
    clean(&r, "card hosting");
}

#[test]
fn a_layers_instrument_is_opened_from_the_layer_rack_and_its_parameters_stepped() {
    let mut r = rig("instrument");
    let t = format!("trk-{}", r.track("Bass").id);
    // Kicker (dev-2) layered on the Bass; nothing of it is read until it is opened.
    r.run(Command::Desk(DeskCmd::Act { cmd: "rack.layer_add".into(), args: json!({"target": t, "device": "dev-2"}), label: "Add Layer".into() }));
    r.settle();
    assert_eq!(r.fe.count("plugin.param_get"), 0);
    press(&mut r, "ins-open-layer-1");
    assert!(r.rt.find("ins-layer").is_some());
    // No read lists a layer's parameters: indexes are asked until the engine refuses one; then
    // exactly the four it has are kept fresh.
    let asked = |r: &Rig| r.fe.requests().iter().filter(|q| q["cmd"] == "plugin.param_get" && q["args"]["plugin"] == "layer-1").filter_map(|q| q["args"]["index"].as_i64()).collect::<Vec<i64>>();
    assert!(asked(&r).contains(&4), "the index past the last was asked: {:?}", asked(&r));
    let wanted = crate::layer_ui::wants(&r.rt.state, &t);
    assert_eq!(wanted.len(), 4, "four parameters: {wanted:?}");
    assert!(r.rt.find("layer-p-layer-1-0-+").is_some() && r.rt.find("layer-sw-layer-1-3").is_some(), "a row a parameter; a boolean is a switch");
    let d0 = depth(&r);
    press(&mut r, "layer-p-layer-1-0-++");
    assert_eq!(last(&r, "plugin.param_set"), json!({"target": t, "plugin": "layer-1", "index": 0, "value": 160.0}));
    assert_eq!(depth(&r) - d0, 1);
    assert_eq!(get(&r, "plugin.param_get", json!({"target": t, "plugin": "layer-1", "index": 0}))["parameter"]["value"], 160.0, "the row shows the engine's value");
    press(&mut r, "layer-sw-layer-1-3");
    assert_eq!(last(&r, "plugin.param_set")["value"], 0.0);
    // The edge of the range is said, not sent.
    for _ in 0..2 { press(&mut r, "layer-p-layer-1-2---"); }
    assert!(r.rt.state.status.contains("outside it"), "{}", r.rt.state.status);
    // The base layer's Open is the instrument panel; a removed layer's column goes.
    press(&mut r, "ins-rm-layer-1");
    assert!(r.rt.find("ins-layer").is_none());
    press(&mut r, "ins-open-layer-0");
    assert_eq!(r.rt.state.desk.choice("devices-view"), Some("synth"));
    clean(&r, "layer instrument");
}
