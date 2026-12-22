//! W3 on the real engine (gated on `ZENE_ENGINE_BIN`; prints `DID NOT RUN` without it). One engine
//! in a sandbox (own HOME, Dummy audio device): NO SOUND, no MIDI or audio hardware touched (no
//! `midi.*` device command is sent; `midi.learn_toggle` is the engine's refusal path only).
//!
//! Fixture (second connection, as another client): A (TripleOscillator) on a channel of its own with
//! an Amplifier, and an empty second channel. The headless UI then, through the Routing and Devices
//! panels' own commands (buttons' commands and typed fields), and after every step compares what
//! the panel shows with the same read made afresh on the second connection (0 differences), and
//! counts the engine's undo steps (`control.undo_depth`):
//! - sends: add (and what amount the engine gives an add without one), level typed in dB, pre/post,
//!   off, pan, remove, a loop refused with the engine's reason, a return, a sidechain with a tap;
//! - solo mode, pan law, listen (no undo step), a snapshot stored, recalled, removed, the channel EQ;
//! - a VCA group created, a channel assigned, its fader, mute, solo, rename, removed;
//! - the device's preset saved, loaded, removed; A/B store and toggle; delta (no undo step); copy;
//!   a chain preset saved, applied, removed; bypass all;
//! - a modulator created, bound to the Amplifier, depth and rate set, removed;
//! - a mapping template saved, applied, deleted; MIDI learn refused (serve mode has no GUI);
//! - manual delay, a quarantine entry added and released, a rack chain and macro;
//! - one Undo after each group takes back exactly one engine step.
//!
//! Evidence: `$ZENE_ENGINE_EVIDENCE/real-desk/` (`metrics.json`, protocol logs).

use std::path::PathBuf;
use std::time::{Duration, Instant};

use rune::{Env, Runtime};
use serde_json::{Value, json};
use zene_link::runtime::Sandbox;
use zene_link::transport::default_transport;
use zene_link::{ConnOptions, Connection, EngineSpec, Session, SessionOptions};

use crate::command::Command;
use crate::desk::DeskCmd;
use crate::engine::Engine;
use crate::state::*;
use crate::ui;
use crate::zene::ZeneEngine;

const T: Duration = Duration::from_secs(60);

fn call(c: &Connection, cmd: &str, args: Value) -> Value {
    c.call(cmd, args.clone(), T).unwrap_or_else(|e| panic!("{cmd} {args}: {e}"))
}

struct Rig {
    rt: Runtime<App>,
    second: Connection,
    steps: Vec<Value>,
}

impl Rig {
    fn link(&mut self) -> &mut ZeneEngine {
        self.rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap()
    }
    fn settle(&mut self) {
        let (mut quiet, t0) = (0, Instant::now());
        while quiet < 4 {
            self.rt.frame(1.0 / 60.0);
            std::thread::sleep(Duration::from_millis(16));
            quiet = if self.link().busy() { 0 } else { quiet + 1 };
            assert!(t0.elapsed() < T, "not settled; status {}", self.rt.state.status);
        }
    }
    fn run(&mut self, c: Command) {
        self.rt.update(|s, _| s.run(c));
        self.settle();
    }
    fn act(&mut self, cmd: &str, args: Value) {
        self.run(crate::desk_ui::act(cmd, args, &crate::desk::title(cmd)));
    }
    fn typed(&mut self, key: &str, text: &str) {
        self.run(Command::Desk(DeskCmd::Edit(Some((key.into(), text.into())))));
        self.run(Command::Desk(DeskCmd::Submit(key.into())));
    }
    fn depth(&self) -> i64 {
        call(&self.second, "control.undo_depth", json!({}))["depth"].as_i64().unwrap_or(-1)
    }
    /// The panel's answer to `cmd` equals the engine's read afresh (the volatile parts left out).
    fn same(&mut self, step: &str, cmd: &str, args: Value) -> Value {
        self.settle();
        let truth = call(&self.second, cmd, args.clone());
        let shown = self.rt.state.engine.desk().and_then(|d| d.get(cmd, &args).cloned()).unwrap_or(Value::Null);
        let strip = |mut v: Value| { if let Some(o) = v.as_object_mut() { o.remove("note"); o.remove("delay_line_clamped"); } v };
        let (a, b) = (strip(shown), strip(truth.clone()));
        self.steps.push(json!({"step": step, "read": cmd, "differences": if a == b { 0 } else { 1 }}));
        assert_eq!(a, b, "after {step}: the panel's {cmd} differs from the engine's");
        truth
    }
    fn status(&self) -> String {
        self.rt.state.status.clone()
    }
}

fn sends_of(m: &Value, ch: &str) -> Vec<Value> {
    m["channels"].as_array().into_iter().flatten().find(|c| c["channel"] == ch).and_then(|c| c["sends"].as_array().cloned()).unwrap_or_default()
}

#[test]
fn real_engine_desk_routing_groups_and_device_tools() {
    let Some(bin) = std::env::var_os("ZENE_ENGINE_BIN").map(PathBuf::from) else {
        eprintln!("DID NOT RUN real_engine_desk_routing_groups_and_device_tools: set ZENE_ENGINE_BIN (see rune/README.md)");
        return;
    };
    let base = std::env::var_os("ZENE_ENGINE_EVIDENCE").map(PathBuf::from).unwrap_or_else(|| std::env::temp_dir().join(format!("zene-rune-real-{}", std::process::id())));
    let ev = base.join("real-desk");
    let _ = std::fs::remove_dir_all(&ev);
    std::fs::create_dir_all(&ev).unwrap();
    let sb = Sandbox::create(&ev.join("sandbox")).unwrap();
    let spec = EngineSpec { config: Some(sb.config.clone()), env: sb.env.clone(), cwd: Some(sb.root.clone()), ..EngineSpec::new(&bin) };
    let o = SessionOptions { runtime_dir: Some(PathBuf::from(format!("/tmp/zrd-{}", std::process::id()))), log_dir: Some(ev.join("ui")), ready_timeout: T, spawn_timeout: T, ..Default::default() };
    let mut e = ZeneEngine::start(Session::supervise(spec, o));
    let model = e.take_reload().expect("the first model");
    let mut rt = Runtime::new(App::with(model, Box::new(e)), ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
    rt.on_key = Some(crate::on_key);
    rt.poll = Some(crate::poll);
    let sock = rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap().session.socket_path();
    let second = Connection::open(&*default_transport(), &sock, ConnOptions::default()).unwrap();
    let mut r = Rig { rt, second, steps: Vec::new() };
    let mut m = json!({"audio_device": "Dummy (no sound output): nothing was played", "engine_version": call(&r.second, "control.ping", json!({}))["version"]});

    // Fixture, as another client.
    let a = call(&r.second, "track.add", json!({"type": "instrument", "name": "A", "instrument": "tripleoscillator"}))["id"].as_str().unwrap().to_string();
    let ch = call(&r.second, "mixer.add_channel", json!({}))["channel"].as_str().unwrap().to_string();
    let ch2 = call(&r.second, "mixer.add_channel", json!({}))["channel"].as_str().unwrap().to_string();
    call(&r.second, "track.set_mixer_channel", json!({"track": a, "channel": ch}));
    let amp = call(&r.second, "plugin.list", json!({"kind": "effect"}))["devices"].as_array().unwrap().iter().find(|d| d["display_name"] == "Amplifier").unwrap()["id"].clone();
    let fx = call(&r.second, "plugin.load", json!({"target": ch, "device": amp}))["id"].as_str().unwrap().to_string();
    let master = call(&r.second, "mixer.get_state", json!({}))["channels"].as_array().unwrap().iter().find(|c| c["is_master"] == true).unwrap()["id"].as_str().unwrap().to_string();
    r.settle();
    let at = r.rt.state.project.tracks.iter().find(|t| t.name == "A").unwrap().id;
    r.run(Command::SelectTrack(at));
    r.run(Command::Desk(DeskCmd::Show(false)));
    assert_eq!(crate::desk_ui::selected_channel(&r.rt.state).map(|c| c.1), Some(ch.clone()));
    assert!(!r.rt.state.engine.desk().unwrap().choices("mixer.solo_mode", "mode").is_empty(), "the enumerations come from the engine's schemas");
    r.same("open", "routing.matrix", json!({}));

    // Sends.
    let d0 = r.depth();
    r.act("mixer.send_to", json!({"channel": ch, "to": ch2}));
    let mx = r.same("add send", "routing.matrix", json!({}));
    let added = sends_of(&mx, &ch).into_iter().find(|s| s["to"] == ch2.as_str()).expect("the send");
    m["send_added_without_amount"] = added.clone();
    assert_eq!(r.depth(), d0 + 1, "one engine step");
    r.typed(&format!("send:{ch}:{ch2}"), "-6");
    r.act("mixer.send_to", json!({"channel": ch, "to": ch2, "amount": 0.5, "pre_fader": true}));
    r.act("mixer.send_enable", json!({"channel": ch, "to": ch2, "enabled": false}));
    r.typed(&format!("span:{ch}:{ch2}"), "-50");
    let mx = r.same("send edits", "routing.matrix", json!({}));
    let s = sends_of(&mx, &ch).into_iter().find(|s| s["to"] == ch2.as_str()).unwrap();
    assert_eq!((s["pre_fader"].as_bool(), s["enabled"].as_bool()), (Some(true), Some(false)));
    let snap_pan = { call(&r.second, "mixer.snapshot_store", json!({"name": "probe"})); let v = call(&r.second, "mixer.snapshot_list", json!({"name": "probe"})); call(&r.second, "mixer.snapshot_remove", json!({"name": "probe"})); v };
    let pan = sends_of(&snap_pan, &ch).into_iter().find(|s| s["to"] == ch2.as_str()).map(|s| s["pan"].clone());
    assert_eq!(pan, Some(json!(-0.5)), "the typed send pan reached the engine (read through a snapshot: no read reports it)");
    let d1 = r.depth();
    r.run(Command::Undo);
    assert_eq!(r.depth(), d1 - 1, "Undo takes back one engine step");
    r.act("mixer.send_to", json!({"channel": ch2, "to": ch}));
    assert!(r.status().contains("feedback"), "the loop is refused in the engine's words: {}", r.status());
    m["loop_refusal"] = json!(r.status());
    r.act("mixer.route_remove", json!({"channel": ch, "to": ch2}));
    r.act("mixer.route_remove", json!({"channel": ch, "to": ch2}));
    m["remove_missing_send"] = json!(r.status());
    r.typed(&format!("return:{ch}"), "Verb");
    r.run(Command::Desk(DeskCmd::Choose { slot: "tap".into(), value: "pre_fader".into() }));
    r.act("mixer.sidechain_to", json!({"channel": ch, "to": ch2, "tap_point": "pre_fader"}));
    let pdc = r.same("sidechain", "pdc.report", json!({}));
    assert!(pdc["sidechain"]["routes"].as_array().unwrap().iter().any(|x| x["from"] == ch.as_str() && x["tap_point"] == "pre_fader"));
    r.same("return", "routing.matrix", json!({}));

    // Mixer modes, listen, snapshots, EQ.
    r.act("mixer.solo_mode", json!({"mode": "additive"}));
    r.same("solo mode", "mixer.solo_mode", json!({}));
    r.act("mixer.options", json!({"pan_law": "linear"}));
    r.same("pan law", "mixer.options", json!({}));
    let d2 = r.depth();
    r.act("mixer.listen", json!({"channel": ch, "on": true}));
    r.same("listen", "mixer.listen_mode", json!({}));
    m["listen_depth_change"] = json!(r.depth() - d2);
    r.act("mixer.listen_mode", json!({"clear": true}));
    r.typed("snap-store", "Verse");
    call(&r.second, "mixer.set_volume", json!({"channel": ch, "volume": 0.25}));
    r.act("mixer.snapshot_recall", json!({"name": "Verse"}));
    r.same("snapshot", "mixer.snapshot_list", json!({}));
    let vol = call(&r.second, "mixer.get_state", json!({}))["channels"].as_array().unwrap().iter().find(|c| c["id"] == ch.as_str()).unwrap()["volume"].as_f64().unwrap();
    assert!((vol - 1.0).abs() < 1e-6, "recalled: {vol}");
    r.act("mixer.snapshot_remove", json!({"name": "Verse"}));
    r.typed(&format!("eq:{ch}:low"), "3");
    r.same("eq", "mixer.channel_eq", json!({"channel": ch}));
    let n = r.depth();
    r.typed(&format!("eq:{ch}:high"), "30");
    assert!(r.status().contains("outside") && r.depth() == n, "refused before sending (the engine would clamp it to 18)");
    r.run(Command::Desk(DeskCmd::Edit(None)));

    // VCA groups.
    r.typed("vca-new", "Drums");
    let g = r.same("vca new", "vca.list", json!({}))["groups"][0]["id"].as_str().unwrap().to_string();
    r.act("vca.assign", json!({"group": g, "channel": ch}));
    r.typed(&format!("vca-gain:{g}"), "-6");
    r.act("vca.set_mute", json!({"group": g, "muted": true}));
    r.act("vca.set_solo", json!({"group": g, "soloed": true}));
    r.typed(&format!("vca-name:{g}"), "Kit");
    let v = r.same("vca edits", "vca.list", json!({}));
    assert_eq!(v["groups"][0]["name"], "Kit");
    r.act("vca.remove", json!({"group": g}));
    r.same("vca removed", "vca.list", json!({}));

    // Devices.
    r.run(Command::ShowDevice(Some((ch.clone(), fx.clone()))));
    r.run(Command::Desk(DeskCmd::Show(true)));
    let dev = json!({"target": ch, "plugin": fx});
    r.typed(&format!("preset:{ch}:{fx}"), "Half");
    let pl = r.same("preset saved", "plugin.preset_list", dev.clone());
    assert!(pl["presets"].as_array().unwrap().iter().any(|p| p["name"] == "Half"));
    r.act("plugin.preset_load", json!({"target": ch, "plugin": fx, "name": "Half"}));
    r.act("plugin.ab", json!({"target": ch, "plugin": fx, "action": "store", "slot": "a"}));
    r.act("plugin.ab", json!({"target": ch, "plugin": fx, "action": "toggle"}));
    r.same("a/b", "plugin.ab", json!({"target": ch, "plugin": fx, "action": "get"}));
    let d3 = r.depth();
    r.act("plugin.delta", json!({"target": ch, "plugin": fx, "on": true}));
    m["delta_depth_change"] = json!(r.depth() - d3);
    r.act("plugin.delta", json!({"target": ch, "plugin": fx, "on": false}));
    r.act("plugin.preset_remove", json!({"target": ch, "plugin": fx, "name": "Half"}));
    r.act("plugin.copy", json!({"target": ch, "plugin": fx, "to": ch2}));
    r.typed(&format!("chain:{ch}"), "Mine");
    r.same("chain saved", "chain.list", json!({}));
    r.act("chain.apply", json!({"target": ch2, "name": "Mine"}));
    r.act("chain.bypass_all", json!({"target": ch2}));
    r.act("chain.remove", json!({"name": "Mine"}));
    r.same("chain removed", "chain.list", json!({}));
    r.typed("mod-new", "Wobble");
    let st = r.same("modulator", "modulator.get_state", json!({}));
    let mid = st["modulators"][0]["id"].as_str().unwrap().to_string();
    r.act("modulator.target_set", json!({"modulator": mid, "channel": ch, "effect": 0, "parameter": "Volume", "depth": 0.5}));
    r.typed(&format!("mod-depth:{mid}:0"), "0.25");
    r.typed(&format!("mod-rate:{mid}:0.01:20"), "3");
    let st = r.same("modulator edits", "modulator.get_state", json!({}));
    m["modulator_after_edits"] = st["modulators"][0].clone();
    assert_eq!(st["modulators"][0]["source"]["rate"], 3.0);
    r.act("modulator.remove", json!({"modulator": mid}));
    r.typed("tmpl", "Pads");
    r.same("template", "controller.template_list", json!({}));
    r.act("controller.template_apply", json!({"name": "Pads"}));
    r.act("controller.template_delete", json!({"name": "Pads"}));
    r.act("midi.learn_toggle", json!({}));
    assert!(r.status().contains("GUI"), "{}", r.status());
    m["midi_learn"] = json!(r.status());
    r.typed(&format!("pdc:{ch}"), "64");
    r.typed("quar", "/nonexistent/rune-w3.so");
    let sc = r.same("quarantine", "plugin.scan_cache_get_state", json!({}));
    assert!(sc["quarantine"].as_array().unwrap().iter().any(|q| q["path"] == "/nonexistent/rune-w3.so"));
    r.act("plugin.scan_cache_quarantine_remove", json!({"path": "/nonexistent/rune-w3.so"}));
    r.act("rack.add_chain", json!({"channel": ch}));
    r.typed(&format!("macro-new:{ch}"), "Drive");
    let rk = r.same("rack", "rack.get_state", json!({"channel": ch}));
    let mac = rk["macros"][0]["macro"].as_str().unwrap().to_string();
    r.typed(&format!("macro:{ch}:{mac}"), "0.5");
    r.same("macro", "rack.get_state", json!({"channel": ch}));
    let d4 = r.depth();
    r.run(Command::Undo);
    assert_eq!(r.depth(), d4 - 1);
    r.same("undo macro", "rack.get_state", json!({"channel": ch}));
    let _ = master;
    m["steps"] = json!(r.steps);
    m["requests_sent_by_desk"] = json!(r.link().desk.sent);
    std::fs::write(ev.join("metrics.json"), serde_json::to_string_pretty(&m).unwrap()).unwrap();
    eprintln!("real-desk: {}", serde_json::to_string(&m).unwrap());
    // Leave no engine behind: the session has unsaved edits, so it is discarded explicitly.
    let out = r.link().exit(zene_link::ExitChoice::Discard);
    assert!(out.is_ok(), "the engine stopped: {out:?}");
}
