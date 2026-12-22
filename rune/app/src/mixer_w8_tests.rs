//! W8: the Routing panel's Console view and the Devices panel's Instrument view, headless against
//! the fake engine (which copies the real engine's answers, measured: W8 probe p11). Every edit from
//! a control; the panel shows the engine's read again after it. The real-engine version is
//! `real_mixer_w8_tests.rs`.

use serde_json::json;
use zene_link::fake::project::FProject;

use crate::arrange_tests::on_engine::Rig;
use crate::command::Command;
use crate::desk::DeskCmd;

fn mix() -> FProject {
    let names: Vec<String> = ["Bass", "Keys", "Lead"].iter().map(|s| s.to_string()).collect();
    let mut p = FProject::with_tracks(&names, 120);
    p.edit("vca.create", &json!({"name": "G1"})).unwrap();
    p.edit("vca.create", &json!({"name": "G2"})).unwrap();
    p.edit("modulator.create", &json!({"name": "LFO"})).unwrap();
    p.modified = false;
    p
}

fn rig(devices: bool, view: &str) -> Rig {
    let mut r = Rig::new(mix());
    r.settle();
    r.run(Command::SelectTrack(r.track("Bass").id));
    r.run(Command::Desk(DeskCmd::Show(devices)));
    r.run(Command::Desk(DeskCmd::Choose { slot: if devices { "devices-view".into() } else { "routing-view".into() }, value: view.into() }));
    r.settle();
    r
}

fn press(r: &mut Rig, key: &str) {
    let k = key.to_string();
    r.rt.update(move |_, tx| tx.focus(k, true));
    r.frames(1);
    r.key(rune::Key::Text(" ".into()), rune::Mods::default());
    r.settle();
}

fn get(r: &Rig, cmd: &str, args: serde_json::Value) -> serde_json::Value {
    r.rt.state.engine.desk().and_then(|d| d.get(cmd, &args).cloned()).unwrap_or_default()
}

#[test]
fn the_console_view_sets_strips_console_view_options_meters_and_vca_nesting() {
    let mut r = rig(false, "console");
    let ch = crate::desk_ui::selected_channel(&r.rt.state).unwrap().1;
    press(&mut r, "mx-trim-up");
    assert_eq!(get(&r, "mixer.strip_get", json!({"channel": ch}))["trim_db"], 1.0, "{}", r.rt.state.status);
    press(&mut r, "mx-polarity_left");
    assert_eq!(get(&r, "mixer.strip_get", json!({"channel": ch}))["polarity_left"], true);
    press(&mut r, "mx-meter_mode-peak");
    assert_eq!(get(&r, "mixer.strip_get", json!({"channel": ch}))["meter_mode"], "peak");
    press(&mut r, "mx-c-low-up");
    assert_eq!(get(&r, "mixer.console_strip", json!({"channel": ch}))["eq_low_db"], 1.0);
    press(&mut r, "mx-view-peak_hold-3s");
    assert_eq!(get(&r, "window.mixer_view", json!({}))["peak_hold"], "3s");
    press(&mut r, "mx-loud-arm");
    assert_eq!(get(&r, "meter.get_state", json!({}))["armed"], true);
    // Unmute all (every channel but the master).
    let keys_ch = r.rt.state.engine.mixer_view().unwrap().strip(r.track("Keys").id).unwrap().channel.clone().unwrap();
    r.run(Command::Desk(DeskCmd::Act { cmd: "mixer.set_many".into(), args: json!({"channels": [keys_ch], "muted": true}), label: "Mute".into() }));
    r.settle();
    assert!(r.fe.project().channels.iter().any(|c| c.muted));
    press(&mut r, "mx-unmute-all");
    assert!(r.fe.project().channels.iter().all(|c| !c.muted), "{}", r.rt.state.status);
    // Route many: Keys sent to Bass's channel.
    press(&mut r, &format!("mx-many-{keys_ch}"));
    press(&mut r, "mx-many-send");
    let q = r.fe.requests().into_iter().rfind(|q| q["cmd"] == "mixer.send_many").unwrap();
    assert_eq!((q["args"]["to"].as_str(), q["args"]["channels"].clone()), (Some(ch.as_str()), json!([keys_ch])));
    // VCA: G2 inside G1, its mute link off, the selected track in its edit set.
    press(&mut r, "vca-into-vca-1-vca-0");
    let g2 = |r: &Rig| get(r, "vca.list", json!({}))["groups"][1].clone();
    assert_eq!(r.fe.requests().into_iter().rfind(|q| q["cmd"] == "vca.set_parent").unwrap()["args"], json!({"group": "vca-1", "parent": "vca-0"}));
    press(&mut r, "vca-unlink-vca-1-mute");
    assert_eq!(r.fe.requests().into_iter().rfind(|q| q["cmd"] == "vca.set_links").unwrap()["args"], json!({"group": "vca-1", "mute": false}));
    press(&mut r, "vca-edit-vca-1");
    assert_eq!(g2(&r)["track_count"], 1);
    assert!(r.reconcile().is_empty());
    let v = crate::a11y_tests::violations(&r.rt, "console view");
    assert!(v.is_empty(), "{v:?}");
}

#[test]
fn the_instrument_view_layers_maps_controllers_and_sets_modulator_formulas() {
    let mut r = rig(true, "instrument");
    let t = format!("trk-{}", r.track("Bass").id);
    // Integration: the fake engine's MIDI device list is W6's (the ALSA client a sandboxed engine reports,
    // measured: Midi Through is writable); the view lists its ports and the test drives none of them.
    assert!(get(&r, "midi.device_list", json!({}))["writable"].is_array(), "the engine's port list is read");
    assert_eq!(r.fe.count("track.midi_out"), 0, "no MIDI port is driven by the test");
    assert!(r.rt.find("ins-lvl-down-layer-0").is_none(), "the track's own instrument has no layer level (the engine refuses one)");
    press(&mut r, "ins-mute-layer-0");
    let l0 = get(&r, "rack.layers", json!({"target": t}))["layers"][0].clone();
    assert_eq!(l0["muted"].as_bool(), Some(true), "{}", r.rt.state.status);
    press(&mut r, "ins-cc-up");
    press(&mut r, "ins-map-inst-0");
    let q = r.fe.requests().into_iter().rfind(|q| q["cmd"] == "controller.map").unwrap();
    assert_eq!((q["args"]["parameter"].as_str(), q["args"]["controller"].as_i64()), (Some("inst/0"), Some(1)));
    press(&mut r, "ins-unmap-inst-0");
    assert_eq!(r.fe.count("controller.unmap"), 1);
    let m = get(&r, "modulator.get_state", json!({}))["modulators"][0]["id"].as_str().unwrap().to_string();
    r.rt.update(|s, _| s.desk.instr.formula.text = "sin(t*2*pi)".into());
    press(&mut r, &format!("ins-formula-{m}"));
    press(&mut r, &format!("ins-trig-{m}"));
    let q = r.fe.requests().into_iter().rfind(|q| q["cmd"] == "modulator.formula_set").unwrap();
    assert_eq!(q["args"]["formula"], "sin(t*2*pi)");
    assert_eq!(r.fe.requests().into_iter().rfind(|q| q["cmd"] == "modulator.trigger_set").unwrap()["args"]["track"], t);
    let v = crate::a11y_tests::violations(&r.rt, "instrument view");
    assert!(v.is_empty(), "{v:?}");
}
