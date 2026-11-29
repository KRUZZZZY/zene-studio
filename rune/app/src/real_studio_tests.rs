//! The Studio tab on a real engine (W12, gated on `ZENE_ENGINE_BIN`; the shared sandboxed rig of
//! `real_w8_rig.rs`: own HOME, Dummy audio device, NO SOUND; the engine quits when the rig drops).
//! Every control is pressed from the keyboard (focus, Space). After each act the view's read is
//! compared with the same read made afresh on a second connection, and the undo depth is measured.
//!
//! Only what stays on this machine is driven: live code, launcher bindings, the OSC server on
//! 127.0.0.1 (port 0), MPE input, the automation switches and a ramp, the session tuning reset and
//! the MTS-ESP refusal, plug-in folders inside the sandbox, the collaboration state read (idle: nothing
//! hosted or joined), the control surface's port list (nothing connected), a spoken level, a save's
//! announcement and the accessibility check. NOT driven here, by rule: Ableton Link (multicast
//! discovery; the Sync view is never opened, so not even `link.get_state` is sent), hosting or joining
//! (a TCP port on every interface and a router mapping), the MIDI clock and Mackie Control connect
//! (MIDI ports). Those are proven against the fake engine only (`studio_tests.rs`).

use serde_json::{Value, json};

use crate::command::Command;
use crate::real_w8_rig::Rig;
use crate::studio::{StudioCmd, View};
use crate::surface::RunState;

fn set(r: &mut Rig, key: &str, text: &str) {
    r.rt.update(|s, _| s.run(Command::Studio(StudioCmd::Set(key.into(), text.into()))));
}

fn choose(r: &mut Rig, slot: &str, v: &str) {
    r.rt.update(|s, _| s.run(Command::Studio(StudioCmd::Choose(slot.into(), v.into()))));
}

fn show(r: &mut Rig, v: View) {
    r.run(Command::Studio(StudioCmd::Show(Some(v))));
}

/// The answer to section `sec`'s newest run.
fn answer(r: &mut Rig, sec: &str) -> Result<Value, String> {
    r.settle();
    let run = crate::studio::outcome(&r.rt.state, sec).unwrap_or_else(|| panic!("no run for {sec}"));
    match &run.state {
        RunState::Done(v) => Ok(v.clone()),
        RunState::Failed { message, .. } => Err(message.clone()),
        s => panic!("{sec} not answered: {s:?}"),
    }
}

/// The view's read of `cmd` equals the engine's, read afresh on the second connection (`drop`: keys
/// that move on their own, such as counters and positions).
fn same(r: &mut Rig, cmd: &str, args: Value, drop: &[&str], diffs: &mut Vec<String>) {
    r.settle();
    let strip = |mut v: Value| {
        for k in drop {
            v.as_object_mut().map(|o| o.remove(*k));
        }
        v
    };
    let ui = r.rt.state.engine.desk().and_then(|d| d.get(cmd, &args).cloned()).map(strip);
    let fresh = strip(r.call(cmd, args.clone()));
    if ui.as_ref() != Some(&fresh) {
        diffs.push(format!("{cmd}: UI {ui:?} vs engine {fresh}"));
    }
}

#[test]
fn real_engine_studio_live_code_bindings_osc_ramps_folders_and_announcements() {
    let Some(mut r) = Rig::start("real-studio") else { return };
    let mut diffs = Vec::new();
    let mut ev = serde_json::Map::new();
    // ---- Live code: schedule, a compile refusal, load the source back, cancel, undo ----
    show(&mut r, View::Live);
    set(&mut r, "lc.source", "x = (x or 0) + 1");
    set(&mut r, "lc.id", "w12");
    choose(&mut r, "lc.hook", "beat");
    r.press("lc-schedule");
    let v = answer(&mut r, "live").expect("scheduled");
    assert_eq!((v["id"].as_str(), v["hook"].as_str()), (Some("w12"), Some("beat")));
    same(&mut r, "livecode.get_state", json!({}), &["position_ticks", "next_bar_ticks", "next_beat_ticks", "playing", "ticks_per_bar", "ticks_per_beat"], &mut diffs);
    assert!(r.rt.find("lc-row-w12").is_some(), "the table lists the engine's schedule");
    set(&mut r, "lc.source", "y = (");
    set(&mut r, "lc.id", "");
    r.press("lc-schedule");
    let why = answer(&mut r, "live").expect_err("a syntax error is refused");
    assert!(why.contains("does not compile"), "{why}");
    ev.insert("live_compile_refusal".into(), json!(why));
    r.press("lc-load-w12");
    assert_eq!(r.rt.state.studio.source.text, "x = (x or 0) + 1", "Load Source put the captured script back");
    r.press("lc-cancel-w12");
    answer(&mut r, "live").expect("cancelled");
    assert!(r.call("livecode.get_state", json!({}))["schedules"].as_array().unwrap().is_empty());
    r.run(Command::Undo);
    let back = r.call("livecode.get_state", json!({}));
    assert_eq!(back["schedules"][0]["id"], "w12", "one Undo rearmed the schedule: {back}");
    ev.insert("live_undo".into(), back["schedules"][0].clone());
    // ---- Controllers: a launcher binding and a command binding, each one engine step ----
    show(&mut r, View::Control);
    let d0 = r.depth();
    set(&mut r, "bd.key", "C3");
    set(&mut r, "bd.scene", "1");
    choose(&mut r, "bd.action", "scene");
    r.press("bd-add");
    answer(&mut r, "bind").expect("bound");
    assert_eq!(r.depth() - d0, 1, "a binding is one engine step");
    same(&mut r, "session.bindings", json!({}), &[], &mut diffs);
    choose(&mut r, "cb.trigger", "cc");
    set(&mut r, "cb.num", "20");
    set(&mut r, "cb.cmd", "transport.play");
    r.press("cb-add");
    answer(&mut r, "cbind").expect("bound to a command");
    same(&mut r, "session.command_bindings", json!({}), &[], &mut diffs);
    set(&mut r, "cb.cmd", "track.rename");
    r.press("cb-add");
    let why = answer(&mut r, "cbind").expect_err("a command that needs arguments is refused");
    assert!(why.contains("needs arguments"), "{why}");
    r.press("bd-remove-48--1");
    answer(&mut r, "bind").expect("unbound");
    assert!(r.call("session.bindings", json!({}))["bindings"].as_array().unwrap().is_empty());
    // ---- OSC on this machine only, then stopped; not an undo step ----
    let d1 = r.depth();
    set(&mut r, "osc.port", "0");
    r.press("osc-start");
    let v = answer(&mut r, "osc").expect("OSC started");
    assert_eq!((v["address"].as_str(), v["running"].as_bool()), (Some("127.0.0.1"), Some(true)), "loopback only: {v}");
    ev.insert("osc".into(), v.clone());
    same(&mut r, "osc.get_state", json!({}), &["received", "succeeded", "errors"], &mut diffs);
    r.press("osc-stop");
    answer(&mut r, "osc").expect("OSC stopped");
    assert_eq!(r.call("osc.get_state", json!({}))["running"], false);
    assert_eq!(r.depth(), d1, "the OSC server is not an undo step");
    // MPE input: one step; Undo takes it back.
    r.press("mpe-input");
    answer(&mut r, "mpe").expect("MPE on");
    assert_eq!(r.call("device.mpe_get_state", json!({}))["enabled"], true);
    r.run(Command::Undo);
    assert_eq!(r.call("device.mpe_get_state", json!({}))["enabled"], false, "Undo took back the MPE switch");
    // The surface's ports and state are the engine's (nothing is connected here).
    same(&mut r, "surface.mcu_ports", json!({}), &[], &mut diffs);
    same(&mut r, "surface.mcu_state", json!({}), &[], &mut diffs);
    // ---- Collaboration: the idle session as the engine reports it (nothing hosted) ----
    show(&mut r, View::Collab);
    same(&mut r, "collab.get_state", json!({}), &[], &mut diffs);
    assert!(r.rt.find("co-status").is_some());
    assert_eq!(r.call("collab.get_state", json!({}))["mode"], "idle");
    // ---- Ramps: the switches and one automated parameter's precision ----
    let track = r.call("track.list", json!({}))["tracks"].as_array().unwrap().iter().find(|t| t["type"] == "instrument").map(|t| t["id"].as_str().unwrap().to_string()).expect("an instrument track");
    r.call("automation.lane_add", json!({"track": track, "parameter": "inst/0"}));
    show(&mut r, View::Ramps);
    let d2 = r.depth();
    r.press("auto-read");
    answer(&mut r, "ramps").expect("switched");
    assert_eq!(r.call("automation.switches", json!({}))["read"], false);
    assert_eq!(r.depth() - d2, 1);
    let key = format!("ramp-{track}-inst/0-sample");
    r.press(&key);
    let v = answer(&mut r, "ramps").expect("ramp mode set");
    assert_eq!((v["mode_before"].as_str(), v["mode"].as_str(), v["changed"].as_bool()), (Some("block"), Some("sample"), Some(true)), "{v}");
    let rg = r.call("automation.ramp_get", json!({"include_block_mode": true}));
    assert_eq!(rg["parameters"][0]["mode_source"], "explicit", "{rg}");
    ev.insert("ramp_after".into(), rg["parameters"][0].clone());
    same(&mut r, "automation.ramp_get", json!({"include_block_mode": true}), &["live_ramp_count"], &mut diffs);
    r.press("mts-master");
    let why = answer(&mut r, "tuning").expect_err("no MTS-ESP library in the sandbox");
    ev.insert("mts_master_refusal".into(), json!(why));
    r.press("mts-reset");
    let _ = answer(&mut r, "tuning");
    same(&mut r, "mts.get_state", json!({}), &[], &mut diffs);
    // ---- Plug-in folders (the sandbox's configuration) ----
    r.run(Command::Prefs(crate::prefs_cmd::PrefsCmd::Open(crate::prefs::Page::Folders)));
    let dir = r.ev.join("sandbox").join("clap-extra").display().to_string();
    set(&mut r, "pa.clap", &dir);
    let d3 = r.depth();
    r.press("folder-add-clap");
    answer(&mut r, "paths").expect("folder added");
    let got = r.call("plugin.paths_get", json!({}));
    let clap = got["formats"].as_array().unwrap().iter().find(|f| f["format"] == "clap").unwrap().clone();
    assert_eq!(clap["dirs"], json!([dir.clone()]), "{clap}");
    assert_eq!(r.depth() - d3, 1);
    same(&mut r, "plugin.paths_get", json!({}), &[], &mut diffs);
    r.press(&format!("folder-remove-clap-{dir}"));
    answer(&mut r, "paths").expect("folder removed");
    r.run(Command::Prefs(crate::prefs_cmd::PrefsCmd::Close));
    // ---- A spoken level and a save's announcement ----
    // The master strip (in the engine's default project every track feeds it; none has a channel of its own).
    let master = r.rt.state.project.tracks.iter().find(|t| t.kind == crate::model::TrackKind::Master).map(|t| t.id).expect("a master strip");
    r.run(Command::SelectTrack(master));
    r.run(Command::Studio(StudioCmd::SayLevel));
    r.settle();
    let spoken: Vec<String> = r.rt.state.prefs.log.iter().map(|l| l.0.clone()).collect();
    ev.insert("said".into(), json!(spoken));
    assert!(spoken.iter().any(|t| t.contains("dBFS")), "the engine's meter.speak sentence was said: {spoken:?}");
    // ---- The accessibility check on the real data ----
    show(&mut r, View::Access);
    r.press("a11y-run");
    crate::audit::on_frame(&r.rt);
    r.settle();
    let rep = r.rt.state.studio.audit.clone().expect("a report");
    ev.insert("audit".into(), json!({"summary": rep.summary(), "controls": rep.controls, "nameless": rep.nameless, "roleless": rep.roleless, "stateless": rep.stateless, "unreachable": rep.unreachable}));
    assert_eq!(rep.nameless, 0, "{}", rep.summary());
    ev.insert("diffs".into(), json!(diffs));
    assert!(diffs.is_empty(), "{diffs:#?}");
    r.finish("studio.mmpz", &Value::Object(ev));
}

fn act(r: &mut Rig, a: &str, arg: &str) {
    r.run(Command::Studio(StudioCmd::Do(a.into(), arg.into())));
}

/// The articulation map (the notes follow a moved articulation: the engine's `notes_remapped`), the
/// user's theme colours (refused below contrast, drawn by Rune at once, exported, reset, imported),
/// Auto-Warp Dropped Loops, and a peak crossing said while the Dummy device plays (NO SOUND).
#[test]
fn real_engine_articulations_theme_colours_auto_warp_and_a_peak_crossing() {
    let Some(mut r) = Rig::start("real-studio-more") else { return };
    let mut diffs = Vec::new();
    let mut ev = serde_json::Map::new();
    let tid = r.rt.state.project.tracks.iter().find(|t| t.kind == crate::model::TrackKind::Instrument).map(|t| t.id).expect("an instrument track");
    let track = format!("trk-{tid}");
    r.run(Command::SelectTrack(tid));
    // ---- Articulations ----
    show(&mut r, View::Artic);
    for name in ["Legato", "Staccato"] {
        set(&mut r, "ar.name", name);
        r.press("ar-new");
        answer(&mut r, "artic").expect("added");
    }
    for (key, text) in [("ar.0.keyswitch", "C1"), ("ar.1.controller", "32"), ("ar.1.value", "5")] {
        set(&mut r, key, text);
        act(&mut r, "ar.cell", key);
        answer(&mut r, "artic").expect("cell set");
    }
    same(&mut r, "track.articulations", json!({"track": track}), &[], &mut diffs);
    assert_eq!(r.call("track.articulations", json!({"track": track}))["articulations"], json!([{"keyswitch": 24, "name": "Legato"}, {"controller": 32, "name": "Staccato", "value": 5}]));
    // A note that asks for articulation 1 follows it when it moves down.
    let clip = r.call("clip.add", json!({"track": track, "position": 0, "length": 768}))["id"].as_str().unwrap().to_string();
    let note = r.call("note.add", json!({"clip": clip, "key": 60, "position": 0, "length": 700}))["id"].as_str().unwrap().to_string();
    r.call("note.edit", json!({"clip": clip, "edits": [{"note": note, "articulation": 1}]}));
    r.settle();
    let d0 = r.depth();
    r.press("ar-down-0");
    let v = answer(&mut r, "artic").expect("moved");
    assert_eq!(v["notes_remapped"], 1, "the note followed its articulation: {v}");
    assert_eq!(r.depth() - d0, 1, "the map and its notes are one engine step");
    ev.insert("articulation_move".into(), v);
    r.run(Command::Undo);
    assert_eq!(r.call("track.articulations", json!({"track": track}))["articulations"][0]["name"], "Legato", "Undo put the order back");
    // ---- Theme colours ----
    r.run(Command::Prefs(crate::prefs_cmd::PrefsCmd::Theme(crate::prefs::ThemeChoice::Dark)));
    r.run(Command::Prefs(crate::prefs_cmd::PrefsCmd::Open(crate::prefs::Page::Colours)));
    set(&mut r, "th.text", "#202020");
    act(&mut r, "th.set", "th.text");
    let why = answer(&mut r, "theme").expect_err("below contrast: refused");
    assert!(why.contains("below WCAG AA contrast"), "{why}");
    ev.insert("theme_contrast_refusal".into(), json!(why));
    let d1 = r.depth();
    set(&mut r, "th.accent", "#3fd0c0");
    act(&mut r, "th.set", "th.accent");
    answer(&mut r, "theme").expect("a colour of the user's");
    assert_eq!(r.depth() - d1, 1);
    same(&mut r, "theme.get", json!({}), &[], &mut diffs);
    assert_eq!(r.call("theme.get", json!({}))["overrides"], json!({"accent": "#3fd0c0"}));
    assert_eq!(r.rt.state.theme_now(true).accent, crate::theme::rgb(0x3fd0c0), "Rune draws the override at once");
    let file = r.ev.join("sandbox").join("w12-theme.json").display().to_string();
    set(&mut r, "th.file", &file);
    r.press("th-export");
    answer(&mut r, "theme").expect("exported");
    assert!(std::fs::read_to_string(&file).unwrap().contains("#3fd0c0"));
    r.press("th-reset");
    answer(&mut r, "theme").expect("reset");
    assert_eq!(r.call("theme.get", json!({}))["overrides"], json!({}));
    r.settle();
    assert_eq!(r.rt.state.theme_now(true).accent, crate::theme::DARK.accent, "Rune's own accent again");
    r.press("th-import-replace");
    answer(&mut r, "theme").expect("imported");
    // An exported theme names every role, so importing it makes every role the user's (the engine's answer).
    let over = r.call("theme.get", json!({}))["overrides"].clone();
    assert_eq!((over["accent"].as_str(), over.as_object().map(|o| o.len())), (Some("#3fd0c0"), Some(31)), "{over}");
    ev.insert("theme_import_overrides".into(), json!(over.as_object().map(|o| o.len())));
    r.run(Command::Undo);
    assert_eq!(r.call("theme.get", json!({}))["overrides"], json!({}), "Undo took the import back");
    // ---- Auto-Warp Dropped Loops ----
    r.run(Command::Prefs(crate::prefs_cmd::PrefsCmd::Open(crate::prefs::Page::Folders)));
    let lw = json!({"key": "import/loopwarp"});
    assert_eq!(r.call("settings.get", lw.clone())["present"], false);
    // The Paths entries are shown as the engine has them (its own sandbox folders here).
    for (key, _) in crate::studio_ui2::PATHS {
        same(&mut r, "settings.get", json!({"key": key}), &[], &mut diffs);
    }
    let work = r.call("settings.get", json!({"key": "paths/workingdir"}))["value"].as_str().unwrap_or("").to_string();
    let shown = r.rt.elements().into_iter().find(|e| e.key.as_deref() == Some("path-paths-workingdir")).and_then(|e| e.label.clone()).unwrap_or_default();
    assert!(!work.is_empty() && shown.ends_with(&work), "{shown} / {work}");
    r.press("loopwarp");
    answer(&mut r, "import").expect("set");
    assert_eq!(r.call("settings.get", lw.clone())["value"], "follow_project");
    same(&mut r, "settings.get", lw.clone(), &[], &mut diffs);
    r.press("loopwarp");
    answer(&mut r, "import").expect("set back");
    assert_eq!(r.call("settings.get", lw)["value"], "keep_unstretched");
    r.run(Command::Prefs(crate::prefs_cmd::PrefsCmd::Close));
    // ---- A peak crossing, said once (the Dummy device: nothing is heard) ----
    show(&mut r, View::Live);
    r.run(Command::Studio(StudioCmd::Run { sec: "watch".into(), cmd: "meter.set_peak_watch".into(), args: json!({"enabled": true, "threshold_dbfs": -40.0}), label: "Peak Watch".into() }));
    answer(&mut r, "watch").expect("the peak watch is on");
    r.run(Command::Seek(0));
    r.rt.update(|s, _| s.run(Command::Play));
    let t0 = std::time::Instant::now();
    let crossed = |r: &Rig| r.rt.state.prefs.log.iter().filter(|l| l.0.starts_with("Master peak ") && l.0.ends_with("crossed the -40.0 dBFS threshold.")).count();
    while crossed(&r) == 0 && t0.elapsed() < std::time::Duration::from_secs(8) {
        r.frame();
    }
    r.run(Command::Stop);
    let said: Vec<String> = r.rt.state.prefs.log.iter().map(|l| l.0.clone()).filter(|t| t.starts_with("Master peak")).collect();
    ev.insert("peak_crossings_said".into(), json!(said));
    assert!(!said.is_empty(), "the master rose over -40 dBFS while the note played and Rune said so: {:?}", r.rt.state.prefs.log);
    ev.insert("diffs".into(), json!(diffs));
    assert!(diffs.is_empty(), "{diffs:#?}");
    r.finish("studio-more.mmpz", &Value::Object(ev));
}
