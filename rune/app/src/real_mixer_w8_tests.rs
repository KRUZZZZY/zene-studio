//! W8, the Routing panel's Console view and the Devices panel's Instrument view on the real engine
//! (gated on `ZENE_ENGINE_BIN`). A second connection makes the fixture (two instrument tracks on
//! channels of their own, two VCA groups, a modulator) and reads the engine afresh after each act;
//! the engine undo steps of each act are measured (`control.undo_depth`). No MIDI port is opened:
//! the port list is only read. Evidence: `$ZENE_ENGINE_EVIDENCE/real-mixer-w8/`.

use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::DeskCmd;
use crate::real_w8_rig::Rig;

#[test]
fn real_engine_console_and_instrument_views() {
    let Some(mut r) = Rig::start("real-mixer-w8") else { return };
    let mut chans = Vec::new();
    for n in ["Bass", "Keys"] {
        let t = r.call("track.add", json!({"type": "instrument", "name": n, "instrument": "tripleoscillator"}))["id"].as_str().unwrap().to_string();
        let ch = r.call("mixer.add_channel", json!({}))["channel"].as_str().unwrap().to_string();
        r.call("track.set_mixer_channel", json!({"track": t, "channel": ch}));
        chans.push((t, ch));
    }
    let g1 = r.call("vca.create", json!({"name": "G1"}))["id"].as_str().unwrap().to_string();
    let g2 = r.call("vca.create", json!({"name": "G2"}))["id"].as_str().unwrap().to_string();
    let m = r.call("modulator.create", json!({"name": "LFO"}));
    let mid = m["id"].as_str().or(m["modulator"].as_str()).unwrap_or("").to_string();
    r.settle();
    let (bass, bch) = chans[0].clone();
    let ui = |id: &str| crate::zene_view::ui_id(id);
    r.run(Command::SelectTrack(ui(&bass)));
    r.run(Command::Desk(DeskCmd::Show(false)));
    r.run(Command::Desk(DeskCmd::Choose { slot: "routing-view".into(), value: "console".into() }));
    let mut steps: Vec<Value> = Vec::new();
    let mut act = |r: &mut Rig, key: &str| -> i64 {
        let d0 = r.depth();
        r.press(key);
        let made = r.depth() - d0;
        eprintln!("real-mixer-w8: {key}: {made} undo step(s); {}", r.rt.state.status);
        steps.push(json!({"control": key, "undo_steps": made, "status": r.rt.state.status}));
        made
    };
    assert_eq!(act(&mut r, "mx-trim-up"), 1);
    assert_eq!(r.call("mixer.strip_get", json!({"channel": bch}))["trim_db"], 1);
    act(&mut r, "mx-polarity_left");
    assert_eq!(r.call("mixer.strip_get", json!({"channel": bch}))["polarity_left"], true);
    act(&mut r, "mx-meter_mode-peak");
    assert_eq!(r.call("mixer.strip_get", json!({"channel": bch}))["meter_mode"], "peak");
    act(&mut r, "mx-c-low-up");
    assert_eq!(r.call("mixer.console_strip", json!({"channel": bch}))["eq_low_db"], 1);
    let view_steps = act(&mut r, "mx-view-peak_hold-3s");
    assert_eq!(r.call("window.mixer_view", json!({}))["peak_hold"], "3s");
    let arm_steps = act(&mut r, "mx-loud-arm");
    assert_eq!(r.call("meter.get_state", json!({}))["armed"], true);
    let watch_steps = act(&mut r, "mx-peak-watch");
    r.call("mixer.set_many", json!({"channels": [chans[1].1], "muted": true}));
    r.settle();
    act(&mut r, "mx-unmute-all");
    let muted = r.call("mixer.get_state", json!({}))["channels"].as_array().unwrap().iter().filter(|c| c["muted"] == true).count();
    assert_eq!(muted, 0);
    act(&mut r, &format!("mx-many-{}", chans[1].1));
    act(&mut r, "mx-many-send");
    let sends = r.call("routing.matrix", json!({}));
    eprintln!("real-mixer-w8: routing after send many {sends}");
    act(&mut r, &format!("vca-into-{g2}-{g1}"));
    act(&mut r, &format!("vca-unlink-{g2}-mute"));
    let groups = r.call("vca.list", json!({}));
    eprintln!("real-mixer-w8: vca.list {groups}");
    act(&mut r, &format!("vca-edit-{g2}"));
    let d = r.reconcile();
    assert!(d.is_empty(), "{d:#?}");
    // The Instrument view.
    r.run(Command::Desk(DeskCmd::Show(true)));
    r.run(Command::Desk(DeskCmd::Choose { slot: "devices-view".into(), value: "instrument".into() }));
    let ports = r.call("midi.device_list", json!({}));
    eprintln!("real-mixer-w8: MIDI ports (read only, none opened): {ports}");
    act(&mut r, "ins-mute-layer-0");
    let l0 = r.call("rack.layers", json!({"target": bass}))["layers"][0].clone();
    assert_eq!(l0["muted"].as_bool(), Some(true), "{l0}");
    act(&mut r, "ins-cc-up");
    act(&mut r, "ins-map-inst-0");
    let ss = r.call("controller.surface_state", json!({}));
    assert_eq!(ss["count"], 1, "{ss}");
    act(&mut r, "ins-unmap-inst-0");
    assert_eq!(r.call("controller.surface_state", json!({}))["count"], 0);
    r.rt.update(|s, _| s.desk.instr.formula.text = "sin(t*2*pi)".into());
    act(&mut r, &format!("ins-formula-{mid}"));
    act(&mut r, &format!("ins-trig-{mid}"));
    let ms = r.call("modulator.get_state", json!({}));
    eprintln!("real-mixer-w8: modulator after formula and trigger {ms}");
    let d = r.reconcile();
    assert!(d.is_empty(), "{d:#?}");
    r.finish("mixer-w8.mmpz", &json!({"steps": steps, "view_option_steps": view_steps, "meter_arm_steps": arm_steps, "peak_watch_steps": watch_steps, "vca": groups, "send_many": sends, "ports": ports, "modulators": ms}));
}
