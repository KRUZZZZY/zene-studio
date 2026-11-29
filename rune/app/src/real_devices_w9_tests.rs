//! W9: devices and racks on the real engine (gated on `ZENE_ENGINE_BIN`; the shared W8 rig: a
//! sandboxed engine, Dummy audio, NO SOUND). A second connection makes each fixture and reads the
//! engine afresh after each act; the engine undo steps of the acts are measured
//! (`control.undo_depth`). Evidence: `$ZENE_ENGINE_EVIDENCE/real-devices-w9-*/`.

use rune::{Key, Mods};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::DeskCmd;
use crate::real_w8_rig::Rig;

const SAMPLES: &str = "data/samples/drums";

/// A drum sample of the engine's source tree (beside the binary's build folder).
fn sample(name: &str) -> String {
    let bin = std::path::PathBuf::from(std::env::var_os("ZENE_ENGINE_BIN").unwrap_or_default());
    let root = bin.parent().and_then(|b| b.parent()).map(std::path::Path::to_path_buf).unwrap_or_default();
    root.join(SAMPLES).join(name).display().to_string()
}

fn view(r: &mut Rig, v: &'static str) {
    r.run(Command::Desk(DeskCmd::View(v)));
}

fn keyon(r: &mut Rig, key: &str, k: Key, mods: Mods) {
    r.focus(key);
    r.key(k, mods);
}

fn desk(r: &Rig, cmd: &str, args: Value) -> Value {
    r.rt.state.engine.desk().and_then(|d| d.get(cmd, &args).cloned()).unwrap_or_default()
}

/// The catalogue id of a built-in effect by its plug-in name.
fn device(r: &Rig, name: &str) -> String {
    let l = r.call("plugin.list", json!({"kind": "effect", "loadable_only": true}));
    l["devices"].as_array().unwrap().iter().find(|d| d["name"] == name).unwrap()["id"].as_str().unwrap().to_string()
}

/// An instrument track on a channel of its own with an Amplifier and a Delay: (track, channel).
fn fixture(r: &mut Rig) -> (String, String) {
    let t = r.call("track.add", json!({"type": "instrument", "name": "Bass", "instrument": "tripleoscillator"}))["id"].as_str().unwrap().to_string();
    let ch = r.call("mixer.add_channel", json!({}))["channel"].as_str().unwrap().to_string();
    r.call("track.set_mixer_channel", json!({"track": t, "channel": ch}));
    for n in ["amplifier", "delay"] {
        let d = device(r, n);
        r.call("plugin.load", json!({"target": ch, "device": d}));
    }
    r.settle();
    r.run(Command::SelectTrack(crate::zene_view::ui_id(&t)));
    (t, ch)
}

fn step(r: &mut Rig, steps: &mut Vec<Value>, key: &str) -> i64 {
    let d0 = r.depth();
    r.press(key);
    let made = r.depth() - d0;
    eprintln!("real-devices-w9: {key}: {made} undo step(s); {}", r.rt.state.status);
    steps.push(json!({"control": key, "undo_steps": made, "status": r.rt.state.status}));
    made
}

#[test]
fn real_engine_rack_xy_pad_zones_and_chain_canvas() {
    let Some(mut r) = Rig::start("real-devices-w9-rack") else { return };
    let (_, ch) = fixture(&mut r);
    view(&mut r, "rack");
    let mut steps = Vec::new();
    let rack = |r: &Rig| r.call("rack.get_state", json!({"channel": ch}));
    assert_eq!(step(&mut r, &mut steps, "rk-add-chain"), 1);
    assert_eq!(rack(&r)["chain_count"], 2);
    step(&mut r, &mut steps, "rk-route-1");
    assert_eq!(rack(&r)["selected"], 1);
    step(&mut r, &mut steps, "rk-route-par");
    step(&mut r, &mut steps, "rk-split-mid_side");
    assert_eq!(rack(&r)["split"]["mode"], "mid_side");
    step(&mut r, &mut steps, "rk-split-none");
    // A zone on chain 1 over C3 and up, then removed.
    r.press("rk-zf-owner-1");
    for _ in 0..4 { r.press("rk-zf-lk-uu"); }
    assert_eq!(step(&mut r, &mut steps, "rk-zf-add"), 1);
    let z = rack(&r)["zones"][0].clone();
    assert_eq!((z["chain"].as_i64(), z["low_key"].as_i64(), z["high_key"].as_i64()), (Some(1), Some(48), Some(127)), "{z}");
    for _ in 0..3 { r.press("rk-zf-hv-uu"); }
    step(&mut r, &mut steps, "rk-zf-add");
    assert!(r.rt.state.status.contains("200"), "the engine refuses a velocity above 200 in its words: {}", r.rt.state.status);
    step(&mut r, &mut steps, "rk-zone-rm-zone-0");
    assert_eq!(rack(&r)["zone_count"], 0);
    // Two macros; the XY pad by keys and by a drag (one engine undo step for the drag).
    for n in ["X", "Y"] {
        r.call("rack.macro_add", json!({"channel": ch, "name": n}));
    }
    r.settle();
    keyon(&mut r, "xy-pad", Key::Right, Mods { shift: true, ..Mods::default() });
    keyon(&mut r, "xy-pad", Key::Up, Mods::default());
    let m = rack(&r)["macros"].clone();
    assert!((m[0]["value"].as_f64().unwrap() - 0.1).abs() < 1e-4 && (m[1]["value"].as_f64().unwrap() - 0.01).abs() < 1e-4, "{m}");
    std::thread::sleep(std::time::Duration::from_millis(500));
    let d0 = r.depth();
    let rect = r.rect("xy-pad");
    let sent0 = r.link().desk.sent;
    r.drag((rect[0] + 10.0, rect[1] + rect[3] - 10.0), (rect[2] * 0.7, -rect[3] * 0.6));
    let drag_steps = r.depth() - d0;
    let sent = r.link().desk.sent - sent0;
    let m = rack(&r)["macros"].clone();
    eprintln!("real-devices-w9: XY drag sent {sent} requests, {drag_steps} undo step(s), macros {m}");
    assert_eq!(drag_steps, 1, "the engine merges the drag's pairs into one step");
    assert!(m[0]["value"].as_f64().unwrap() > 0.6 && m[1]["value"].as_f64().unwrap() > 0.5, "{m}");
    let shown = desk(&r, "rack.get_state", json!({"channel": ch}))["macros"].clone();
    assert_eq!(shown, m, "the UI shows the engine's values after the drag");
    // The chain canvas: the engine says no chain is editable; nothing is sent for a cable.
    view(&mut r, "canvas");
    r.settle();
    let wires0 = r.call("patcher.get_state", json!({"target": ch}))["effective_wiring"].clone();
    let from = r.at("canvas-out-0");
    let to = r.at("canvas-node-2");
    r.drag(from, (to.0 - from.0 - 40.0, 0.0));
    let refusal = r.rt.state.status.clone();
    assert!(refusal.contains("cannot be changed here"), "{refusal}");
    assert_eq!(r.call("patcher.get_state", json!({"target": ch}))["effective_wiring"], wires0);
    step(&mut r, &mut steps, "canvas-reset");
    let names = |r: &Rig| r.call("dsp.get_state", json!({"target": ch}))["chains"][0]["devices"].as_array().unwrap().iter().map(|d| d["display_name"].as_str().unwrap().to_string()).collect::<Vec<_>>();
    let d0 = r.depth();
    keyon(&mut r, "canvas-node-2", Key::Left, Mods::default());
    assert_eq!(names(&r), vec!["Delay", "Amplifier"]);
    assert_eq!(r.depth() - d0, 1);
    let d = r.reconcile();
    assert!(d.is_empty(), "{d:#?}");
    r.finish("rack.mmpz", &json!({"steps": steps, "xy_drag": {"requests": sent, "undo_steps": drag_steps, "macros": m}, "canvas_refusal": refusal, "wiring": wires0}));
}

#[test]
fn real_engine_device_cards_drum_rack_and_clip_effects() {
    let Some(mut r) = Rig::start("real-devices-w9-cards") else { return };
    let (_, ch) = fixture(&mut r);
    view(&mut r, "chain");
    let mut steps = Vec::new();
    let names = |r: &Rig| r.call("dsp.get_state", json!({"target": ch}))["chains"][0]["devices"].as_array().unwrap().iter().map(|d| (d["id"].as_str().unwrap().to_string(), d["display_name"].as_str().unwrap().to_string(), d["enabled"] == true)).collect::<Vec<_>>();
    let ids: Vec<String> = names(&r).into_iter().map(|x| x.0).collect();
    let bass = device(&r, "bassbooster");
    r.press(&format!("card-before-{}", ids[1]));
    assert_eq!(step(&mut r, &mut steps, &format!("cards-pick-{bass}")), 1);
    assert_eq!(names(&r).iter().map(|x| x.1.as_str()).collect::<Vec<_>>(), vec!["Amplifier", "BassBooster", "Delay"]);
    step(&mut r, &mut steps, &format!("card-on-{}", ids[0]));
    assert!(!names(&r)[0].2);
    assert_eq!(step(&mut r, &mut steps, &format!("card-fold-{}", ids[0])), 1);
    assert_eq!(step(&mut r, &mut steps, &format!("card-rand-{}", ids[1])), 1);
    assert_eq!(step(&mut r, &mut steps, &format!("card-blend-{}", ids[1])), 0);
    assert!(r.rt.state.status.contains("store the two settings"), "{}", r.rt.state.status);
    let d = r.reconcile();
    assert!(d.is_empty(), "{d:#?}");
    // A drum rack from a typed file, its pads edited.
    view(&mut r, "drums");
    r.rt.update(|s, _| s.proj.set_text(crate::drum_ui::FILE, &sample("kick01.ogg")));
    assert_eq!(step(&mut r, &mut steps, "drum-new"), 1);
    let folder = r.call("track.list", json!({}))["tracks"].as_array().unwrap().iter().rfind(|t| t["type"] == "folder" || t["name"] == "Drum Rack").unwrap()["id"].as_str().unwrap().to_string();
    r.run(Command::SelectTrack(crate::zene_view::ui_id(&folder)));
    r.rt.update(|s, _| s.proj.set_text(crate::drum_ui::FILE, &sample("snare01.ogg")));
    step(&mut r, &mut steps, "drum-add-pad");
    let pads = |r: &Rig| r.call("track.drum_rack_get_state", json!({"track": folder}))["pads"].clone();
    assert_eq!(pads(&r).as_array().unwrap().len(), 2);
    r.press("drum-pad-0");
    r.rt.update(|s, _| s.desk.rack.pad_name = rune::TextEdit::new("Boom"));
    keyon(&mut r, "drum-name", Key::Enter, Mods::default());
    step(&mut r, &mut steps, "drum-key+1");
    assert_eq!((pads(&r)[0]["name"].as_str(), pads(&r)[0]["key"].as_i64()), (Some("Boom"), Some(37)));
    let amp = device(&r, "amplifier");
    step(&mut r, &mut steps, &format!("drum-fx-add-{amp}"));
    assert_eq!(pads(&r)[0]["chain"][0]["display_name"], "Amplifier");
    assert_eq!(desk(&r, "track.drum_rack_get_state", json!({"track": folder})), r.call("track.drum_rack_get_state", json!({"track": folder})), "the view shows the engine's read");
    // Clip effects on an imported sample clip.
    let at = r.call("track.add", json!({"type": "sample", "name": "Audio"}))["id"].as_str().unwrap().to_string();
    let clip = r.call("clip.import_file", json!({"track": at, "path": sample("kick01.ogg"), "position": 0}))["clip"].as_str().unwrap().to_string();
    r.settle();
    let cid = crate::zene_view::ui_id(&clip);
    r.rt.update(move |s, _| s.sel = crate::state::Selection::Clips(vec![cid]));
    view(&mut r, "clipfx");
    for _ in 0..2 {
        r.press("clipfx-add");
        step(&mut r, &mut steps, &format!("cards-pick-{amp}"));
    }
    let cfx = |r: &Rig| r.call("dsp.get_state", json!({"target": clip}))["chains"][0]["devices"].clone();
    let f0 = cfx(&r)[0]["id"].as_str().unwrap().to_string();
    step(&mut r, &mut steps, &format!("clipfx-down-{f0}"));
    assert_eq!(cfx(&r)[1]["id"], f0.as_str());
    r.press(&format!("clipfx-open-{f0}"));
    step(&mut r, &mut steps, &format!("clipfx-p-{f0}-5--"));
    assert!((cfx(&r)[1]["parameters"][5]["value"].as_f64().unwrap() - 99.9).abs() < 0.01, "Volume one step down: {}", cfx(&r)[1]["parameters"][5]);
    let d = r.reconcile();
    assert!(d.is_empty(), "{d:#?}");
    let ev = json!({"steps": steps, "drum_rack": pads(&r), "clip_effects": cfx(&r)});
    r.finish("cards.mmpz", &ev);
}

#[test]
fn real_engine_instrument_panel_layer_zones_and_strip_tooltip() {
    let Some(mut r) = Rig::start("real-devices-w9-synth") else { return };
    let (t, _) = fixture(&mut r);
    view(&mut r, "synth");
    let inst = |r: &Rig, i: usize| r.call("dsp.get_state", json!({"target": t}))["chains"][0]["instrument"]["parameters"][i]["value"].as_f64().unwrap();
    let keys: Vec<String> = r.rt.elements().iter().filter_map(|e| e.key.clone()).filter(|k| k.starts_with("synth-") && !k.contains("knob")).collect();
    assert!(r.rt.find("synth-group-Osc 1").is_some() && r.rt.find("synth-group-Osc 3").is_some(), "grouped by the engine's names: {keys:?}; sel {:?}", r.rt.state.focus_track());
    let d0 = r.depth();
    keyon(&mut r, "synth-knob-0", Key::Up, Mods::default());
    assert_eq!((inst(&r, 0), r.depth() - d0), (34.0, 1));
    r.press("synth-sel-7-3");
    assert_eq!(inst(&r, 7), 3.0, "Osc 1 wave shape from its numbered choices");
    std::thread::sleep(std::time::Duration::from_millis(500));
    let d0 = r.depth();
    let k = r.at("synth-knob-9");
    r.drag(k, (0.0, -45.0));
    let drag_steps = r.depth() - d0;
    let v = inst(&r, 9);
    eprintln!("real-devices-w9: knob drag {drag_steps} step(s), Osc 2 volume {v}");
    assert_eq!(drag_steps, 1);
    assert!(v > 33.0);
    // Layer zones.
    view(&mut r, "instrument");
    for _ in 0..3 { r.press("ins-zf-lk-uu"); }
    let d0 = r.depth();
    r.press("ins-zf-add");
    let z = r.call("rack.layers", json!({"target": t}))["zones"].clone();
    assert_eq!((z[0]["layer"].as_str(), z[0]["low_key"].as_i64(), r.depth() - d0), (Some("layer-0"), Some(36), 1), "{z}");
    r.press("ins-zone-rm-zone-0");
    assert_eq!(r.call("rack.layers", json!({"target": t}))["zones"], json!([]));
    // The Mixer tab: each strip's tooltip from pdc.report (no latency here: the name alone).
    r.run(Command::ShowMixer);
    r.settle();
    let report = r.call("pdc.report", json!({}));
    let id = crate::zene_view::ui_id(&t);
    let help = r.rt.elements().iter().find(|e| e.key.as_deref() == Some(&format!("strip-{id}"))).and_then(|e| e.help.clone());
    assert_eq!(help.as_deref(), Some("Bass"));
    let d = r.reconcile();
    assert!(d.is_empty(), "{d:#?}");
    r.finish("synth.mmpz", &json!({"knob_drag_steps": drag_steps, "zones": z, "pdc": report}));
}

#[test]
fn real_engine_chain_canvas_rewires_a_graph_rendered_chain() {
    let Some(mut r) = Rig::start("real-devices-w9-canvas") else { return };
    // Three Neural Amp Modelers on a channel of its own: no audio-ports model, so the engine renders
    // the chain through its routing graph and the cables can be changed.
    let t = r.call("track.add", json!({"type": "instrument", "name": "Amp", "instrument": "tripleoscillator"}))["id"].as_str().unwrap().to_string();
    let ch = r.call("mixer.add_channel", json!({}))["channel"].as_str().unwrap().to_string();
    r.call("track.set_mixer_channel", json!({"track": t, "channel": ch}));
    let nam = device(&r, "neuralamp");
    for _ in 0..3 {
        r.call("plugin.load", json!({"target": ch, "device": nam}));
    }
    r.settle();
    r.run(Command::SelectTrack(crate::zene_view::ui_id(&t)));
    view(&mut r, "canvas");
    let wires = |r: &Rig| {
        let v = r.call("patcher.get_state", json!({"target": ch}));
        let es: Vec<(String, String)> = v["effective_wiring"]["edges"].as_array().unwrap().iter().map(|e| (e["from"].as_str().unwrap().to_string(), e["to"].as_str().unwrap().to_string())).collect();
        (es, v["effective_wiring"]["output"].as_str().unwrap().to_string(), v["editable"]["editable"] == true)
    };
    let w = |a: &str, b: &str| (a.to_string(), b.to_string());
    assert_eq!(wires(&r), (vec![w("input", "effect:0"), w("effect:0", "effect:1"), w("effect:1", "effect:2")], "effect:2".to_string(), true));
    let d0 = r.depth();
    // Keys: a cable from the input to the second device.
    keyon(&mut r, "canvas-node-0", Key::Text("c".into()), Mods::default());
    keyon(&mut r, "canvas-node-2", Key::Enter, Mods::default());
    assert!(wires(&r).0.contains(&w("input", "effect:1")), "{}", r.rt.state.status);
    // Pointer: the first device's output onto the third device's input.
    let from = r.at("canvas-out-1");
    let to = r.at("canvas-node-3");
    r.drag(from, (to.0 - from.0 - 40.0, 0.0));
    assert!(wires(&r).0.contains(&w("effect:0", "effect:2")), "{}", r.rt.state.status);
    // The engine refuses a cycle in its words; nothing changes.
    keyon(&mut r, "canvas-node-3", Key::Text("c".into()), Mods::default());
    keyon(&mut r, "canvas-node-1", Key::Enter, Mods::default());
    let cycle = r.rt.state.status.clone();
    assert!(cycle.contains("cycle"), "{cycle}");
    assert_eq!(wires(&r).0.len(), 5);
    // Disconnect by the selection's button and by Delete; the second device as the output.
    let i = wires(&r).0.iter().position(|e| *e == w("input", "effect:1")).unwrap();
    r.press(&format!("canvas-cable-{i}"));
    r.press("canvas-sel-disconnect");
    let i = wires(&r).0.iter().position(|e| *e == w("effect:0", "effect:2")).unwrap();
    keyon(&mut r, &format!("canvas-cable-{i}"), Key::Delete, Mods::default());
    keyon(&mut r, "canvas-node-2", Key::Text("o".into()), Mods::default());
    assert_eq!(wires(&r), (vec![w("input", "effect:0"), w("effect:0", "effect:1"), w("effect:1", "effect:2")], "effect:1".to_string(), true));
    let shown = desk(&r, "patcher.get_state", json!({"target": ch}))["effective_wiring"].clone();
    assert_eq!(shown, r.call("patcher.get_state", json!({"target": ch}))["effective_wiring"], "the canvas draws the engine's wiring");
    let steps = r.depth() - d0;
    assert_eq!(steps, 0, "a wiring is session state in the engine: no undo step");
    r.press("canvas-reset");
    assert_eq!(wires(&r).1, "effect:2");
    let d = r.reconcile();
    assert!(d.is_empty(), "{d:#?}");
    r.finish("canvas.mmpz", &json!({"undo_steps_of_wiring_edits": steps, "cycle_refusal": cycle, "wiring": shown}));
}
