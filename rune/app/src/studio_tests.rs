//! The Studio tab (wave 3, W12), headless against the in-process fake engine (whose answers copy the
//! real engine's, measured on `0.4.0-alpha.8831`; Link, hosting, the MIDI clock and Mackie Control from
//! the engine's source, since a test must not reach beyond this machine or a MIDI device): every
//! button is one engine command, the view shows the engine's reads again after it, refusals carry the
//! engine's words, typed values outside the schema are refused before anything is sent, hosting is
//! asked first, the OSC server starts on 127.0.0.1, Undo is the engine's, and every control is named.
//! The real-engine walk is `real_studio_tests.rs`.

use serde_json::json;
use zene_link::fake::project::FProject;

use crate::arrange_tests::on_engine::Rig;
use crate::command::Command;
use crate::studio::{StudioCmd, View};

pub(crate) fn rig(view: View) -> Rig {
    let names: Vec<String> = ["Bass", "Keys"].iter().map(|s| s.to_string()).collect();
    let mut r = Rig::new(FProject::with_tracks(&names, 120));
    r.settle();
    r.run(Command::Studio(StudioCmd::Show(Some(view))));
    r.settle();
    r
}

/// Scroll the control into view, then press it with the pointer.
pub(crate) fn press(r: &mut Rig, key: &str) {
    let k = key.to_string();
    r.rt.update(move |_, tx| tx.scroll_into_view(k));
    r.frames(3);
    let els = r.rt.elements();
    let e = els.iter().find(|e| e.key.as_deref() == Some(key) && !e.exiting).unwrap_or_else(|| panic!("no element {key}"));
    let v = e.visible;
    assert!(v[2] > 1.0 && v[3] > 1.0, "{key} is not on screen after scrolling: {v:?}");
    let (x, y) = (v[0] + v[2] / 2.0, v[1] + v[3] / 2.0);
    let _ = r.drag((x, y), (0.0, 0.0), false);
    r.settle();
}

pub(crate) fn set(r: &mut Rig, key: &str, text: &str) {
    r.run(Command::Studio(StudioCmd::Set(key.into(), text.into())));
}

pub(crate) fn choose(r: &mut Rig, slot: &str, v: &str) {
    r.run(Command::Studio(StudioCmd::Choose(slot.into(), v.into())));
}

/// The accessible name of the element with `key`.
pub(crate) fn lbl(r: &Rig, key: &str) -> Option<String> {
    r.rt.elements().into_iter().find(|e| e.key.as_deref() == Some(key) && !e.exiting).and_then(|e| e.label.clone())
}

pub(crate) fn names_ok(r: &Rig, stage: &str) {
    let v = crate::a11y_tests::violations(&r.rt, stage);
    assert!(v.is_empty(), "{v:#?}");
}

/// The section's newest run, answered: its reply, or the engine's refusal.
pub(crate) fn answered(r: &mut Rig, sec: &str) -> Result<serde_json::Value, String> {
    for _ in 0..200 {
        r.frames(1);
        if let Some(run) = crate::studio::outcome(&r.rt.state, sec) {
            match &run.state {
                crate::surface::RunState::Done(v) => return Ok(v.clone()),
                crate::surface::RunState::Failed { message, .. } => return Err(message.clone()),
                _ => {}
            }
        }
    }
    panic!("no answer for {sec}")
}

#[test]
fn live_code_is_scheduled_loaded_cancelled_and_undone_through_the_engine() {
    let mut r = rig(View::Live);
    assert!(r.rt.find("lc-schedule").is_some() && r.rt.find("lc-source").is_some(), "the Live Code editor is shown");
    r.run(Command::Studio(StudioCmd::Set("lc.source".into(), "x = (x or 0) + 1".into())));
    set(&mut r, "lc.id", "lc-a");
    choose(&mut r, "lc.hook", "beat");
    press(&mut r, "lc-schedule");
    assert_eq!(answered(&mut r, "live").unwrap()["scheduled"], true);
    r.settle();
    let p = r.fe.project();
    assert_eq!(p.w12.live.len(), 1);
    assert_eq!((p.w12.live[0].id.as_str(), p.w12.live[0].hook.as_str(), p.w12.live[0].source.as_str()), ("lc-a", "beat", "x = (x or 0) + 1"));
    assert!(r.rt.find("lc-row-lc-a").is_some(), "the table lists it from livecode.get_state");
    // A source the engine cannot compile is refused in its words; nothing is scheduled.
    r.run(Command::Studio(StudioCmd::Set("lc.source".into(), "y = (".into())));
    set(&mut r, "lc.id", "");
    press(&mut r, "lc-schedule");
    assert!(answered(&mut r, "live").unwrap_err().contains("does not compile"));
    assert_eq!(r.fe.project().w12.live.len(), 1);
    // A budget outside the engine's schema is refused before sending.
    set(&mut r, "lc.budget", "-5");
    let before = r.fe.count("livecode.schedule");
    r.run(Command::Studio(StudioCmd::Do("lc.schedule".into(), String::new())));
    r.settle();
    assert_eq!(r.fe.count("livecode.schedule"), before);
    assert!(r.rt.state.status.contains("outside"), "{}", r.rt.state.status);
    set(&mut r, "lc.budget", "");
    // Load Source puts the captured script back into the editor.
    press(&mut r, "lc-load-lc-a");
    r.settle();
    assert_eq!(r.rt.state.studio.source.text, "x = (x or 0) + 1");
    assert_eq!(r.rt.state.studio.choice("lc.hook"), Some("beat"));
    // Cancel, then Undo rearms it (the engine's journal).
    press(&mut r, "lc-cancel-lc-a");
    answered(&mut r, "live").unwrap();
    r.settle();
    assert!(r.fe.project().w12.live.is_empty());
    assert!(r.rt.find("lc-row-lc-a").is_none());
    r.run(Command::Undo);
    r.settle();
    assert_eq!(r.fe.project().w12.live.len(), 1, "Undo rearmed the schedule in the engine");
    r.frames(40);
    r.settle();
    assert!(r.rt.find("lc-row-lc-a").is_some());
    names_ok(&r, "live code");
}

#[test]
fn hosting_is_asked_first_and_the_session_follows_the_engine() {
    let mut r = rig(View::Collab);
    assert!(r.rt.find("co-status").is_some());
    press(&mut r, "co-host");
    assert!(r.rt.state.studio.ask_host, "Host... asks: {}", r.rt.state.status);
    assert!(r.rt.find("studio-host-ask").is_some(), "the question is shown");
    assert_eq!(r.fe.count("collab.host"), 0, "nothing is opened before the answer");
    press(&mut r, "studio-host-no");
    assert_eq!(r.fe.count("collab.host"), 0);
    choose(&mut r, "co.map", "off");
    set(&mut r, "co.name", "Ana");
    press(&mut r, "co-host");
    press(&mut r, "studio-host-yes");
    answered(&mut r, "collab").unwrap();
    r.settle();
    let req = r.fe.requests().into_iter().find(|q| q["cmd"] == "collab.host").unwrap();
    assert_eq!((req["args"]["consent"].clone(), req["args"]["map_port"].clone(), req["args"]["name"].clone()), (json!(true), json!(false), json!("Ana")));
    let status = lbl(&r, "co-status").unwrap_or_default();
    assert!(status.contains("hosting") && status.contains("LAN only"), "{status}");
    // A peer connects (the fake's session state); the next answered act makes the view read it again.
    r.fe.studio_rt(|rt| rt.peers.push((2, "Ben".into(), "editor".into())));
    choose(&mut r, "co.role", "remote");
    press(&mut r, "co-copy");
    let inv = answered(&mut r, "invite").unwrap();
    assert_eq!(inv["role"], "remote");
    r.settle();
    assert!(r.rt.find("co-role-2-viewer").is_some(), "the connected peer is listed with its roles");
    press(&mut r, "co-role-2-viewer");
    answered(&mut r, "collab").unwrap();
    assert_eq!(r.fe.studio_rt(|rt| rt.peers[0].2.clone()), "viewer");
    assert!(lbl(&r, "co-invite").is_some_and(|l| l == "The invite, to copy"), "the invite is shown to copy");
    press(&mut r, "co-stop");
    answered(&mut r, "collab").unwrap();
    assert_eq!(r.fe.studio_rt(|rt| rt.collab.clone()), "");
    // Joining: the invite is checked by the engine; Leave.
    set(&mut r, "co.invite", "ZENE1-FAKE-editor-127.0.0.1-41740");
    press(&mut r, "co-join");
    answered(&mut r, "collab").unwrap();
    press(&mut r, "co-leave");
    answered(&mut r, "collab").unwrap();
    press(&mut r, "co-leave");
    assert!(answered(&mut r, "collab").unwrap_err().contains("has not joined"), "a refusal in the engine's words");
    // None of it is an undo step: Undo sends nothing.
    let undos = r.fe.count("control.undo");
    r.run(Command::Undo);
    r.settle();
    assert_eq!(r.fe.count("control.undo"), undos, "hosting and joining are session state, never undone");
    names_ok(&r, "collaborate");
}

#[test]
fn link_and_the_midi_clock_are_the_engines_and_undone_there() {
    let mut r = rig(View::Sync);
    assert!(lbl(&r, "sy-status").is_some_and(|l| l.contains("Disabled")));
    press(&mut r, "sy-sync");
    answered(&mut r, "sync").unwrap();
    r.settle();
    assert!(r.fe.project().w12.link.0, "link.set_enabled reached the engine");
    r.frames(40);
    r.settle();
    assert!(lbl(&r, "sy-status").is_some_and(|l| l.contains("Enabled")));
    press(&mut r, "sy-q-8");
    answered(&mut r, "sync").unwrap();
    set(&mut r, "sy.tempo", "128");
    press(&mut r, "sy-tempo");
    answered(&mut r, "sync").unwrap();
    set(&mut r, "sy.tempo", "fast");
    r.run(Command::Studio(StudioCmd::Do("link.tempo".into(), String::new())));
    assert!(r.rt.state.status.contains("not a tempo"), "{}", r.rt.state.status);
    let p = r.fe.project();
    assert_eq!((p.w12.link.1, p.w12.link.3), (8, 128.0));
    choose(&mut r, "ck.out", "14:0 Midi Through:Midi Through Port-0");
    press(&mut r, "ck-send");
    answered(&mut r, "clock").unwrap();
    assert_eq!(r.fe.project().w12.master, (true, "14:0 Midi Through:Midi Through Port-0".to_string()));
    choose(&mut r, "ck.tempo", "on");
    press(&mut r, "ck-follow");
    answered(&mut r, "clock").unwrap();
    r.settle();
    assert_eq!((r.fe.project().w12.slave.0, r.fe.project().w12.slave.1), (true, true));
    r.frames(40);
    r.settle();
    assert!(lbl(&r, "ck-status").is_some_and(|l| l.contains("sending") && l.contains("following")), "{:?}", lbl(&r, "ck-status"));
    r.run(Command::Undo);
    r.settle();
    assert!(!r.fe.project().w12.slave.0, "one Undo took back the engine's follow step");
    names_ok(&r, "sync");
}

#[test]
fn controller_bindings_surfaces_osc_and_mpe_are_one_engine_command_each() {
    let mut r = rig(View::Control);
    set(&mut r, "bd.key", "C3");
    set(&mut r, "bd.scene", "2");
    choose(&mut r, "bd.action", "scene");
    press(&mut r, "bd-add");
    answered(&mut r, "bind").unwrap();
    r.settle();
    assert_eq!(r.fe.project().w12.binds, vec![json!({"action": "scene", "channel": -1, "key": 48, "scene": 1})]);
    r.frames(10);
    assert!(r.rt.find("bd-48--1").is_some(), "listed from session.bindings");
    // A note that is not one is refused before sending.
    set(&mut r, "bd.key", "H9");
    let n = r.fe.count("session.bind");
    r.run(Command::Studio(StudioCmd::Do("bind.add".into(), String::new())));
    assert_eq!(r.fe.count("session.bind"), n);
    assert!(r.rt.state.status.contains("not a pitch"), "{}", r.rt.state.status);
    press(&mut r, "bd-remove-48--1");
    answered(&mut r, "bind").unwrap();
    assert!(r.fe.project().w12.binds.is_empty());
    choose(&mut r, "cb.trigger", "cc");
    set(&mut r, "cb.num", "20");
    set(&mut r, "cb.cmd", "transport.play");
    press(&mut r, "cb-add");
    answered(&mut r, "cbind").unwrap();
    r.settle();
    assert_eq!(r.fe.project().w12.cmd_binds.len(), 1);
    set(&mut r, "cb.cmd", "track.rename");
    press(&mut r, "cb-add");
    assert!(answered(&mut r, "cbind").unwrap_err().contains("needs arguments"));
    choose(&mut r, "mcu.in", "14:0 Midi Through:Midi Through Port-0");
    choose(&mut r, "mcu.out", "14:0 Midi Through:Midi Through Port-0");
    press(&mut r, "mcu-connect");
    answered(&mut r, "mcu").unwrap();
    r.frames(80);
    r.settle();
    assert!(r.rt.find("mcu-bank-up").is_some(), "connected: the bank buttons are shown");
    press(&mut r, "mcu-bank-up");
    answered(&mut r, "mcu").unwrap();
    assert_eq!(r.fe.studio_rt(|rt| rt.mcu.clone()).map(|m| m.2), Some(8));
    press(&mut r, "mcu-disconnect");
    answered(&mut r, "mcu").unwrap();
    press(&mut r, "osc-start");
    let v = answered(&mut r, "osc").unwrap();
    assert_eq!((v["address"].as_str(), v["running"].as_bool()), (Some("127.0.0.1"), Some(true)), "OSC starts on this machine only unless an address is typed");
    press(&mut r, "osc-stop");
    answered(&mut r, "osc").unwrap();
    assert!(r.fe.requests().iter().filter(|q| q["cmd"] == "osc.start").all(|q| q["args"]["address"] == "127.0.0.1"));
    press(&mut r, "mpe-input");
    answered(&mut r, "mpe").unwrap();
    assert!(r.fe.project().w12.mpe);
    // Undo: the MPE switch (a step), not the OSC or surface acts (none).
    r.run(Command::Undo);
    r.settle();
    assert!(!r.fe.project().w12.mpe, "Undo took back the MPE switch, not a session act");
    names_ok(&r, "controllers and osc");
}

#[test]
fn ramps_switches_per_sample_routes_and_tuning_are_the_engines() {
    let mut r = rig(View::Ramps);
    r.fe.apply("automation.lane_add", json!({"track": "trk-1", "parameter": "inst/0"})).unwrap();
    let m = r.fe.apply("modulator.create", json!({"name": "Wobble"})).unwrap()["modulator"].as_str().unwrap().to_string();
    r.fe.apply("modulator.target_set", json!({"modulator": m, "channel": "ch-1", "effect": 0, "parameter": "0", "depth": 0.5})).unwrap();
    r.frames(10);
    r.settle();
    press(&mut r, "auto-read");
    answered(&mut r, "ramps").unwrap();
    assert!(!r.fe.project().w12.switches.0, "read automation switched off in the engine");
    let key = "ramp-trk-1-inst/0-sample";
    r.frames(20);
    r.settle();
    let d = r.rt.state.engine.desk().map(|d| format!("{:?}", d.get("automation.ramp_get", &json!({"include_block_mode": true})))).unwrap_or_default();
    assert!(r.rt.find(key).is_some(), "ramp read: {d}; choices {:?}", crate::studio::choices(&r.rt.state, "automation.ramp_set", "mode"));
    press(&mut r, key);
    let v = answered(&mut r, "ramps").unwrap();
    assert_eq!((v["mode_before"].as_str(), v["mode"].as_str()), (Some("block"), Some("sample")));
    let ps = format!("ps-{m}-0");
    r.frames(20);
    r.settle();
    press(&mut r, &ps);
    answered(&mut r, "ramps").unwrap();
    r.frames(20);
    r.settle();
    assert!(lbl(&r, &ps).is_some_and(|l| l.ends_with(": on")), "the route reads back per-sample: {:?}", lbl(&r, &ps));
    set(&mut r, "mts.scale", "");
    r.run(Command::Studio(StudioCmd::Do("mts.scale".into(), String::new())));
    assert!(r.rt.state.status.contains("Type the .scl"), "{}", r.rt.state.status);
    press(&mut r, "mts-reset");
    answered(&mut r, "tuning").unwrap();
    r.run(Command::Undo);
    r.settle();
    names_ok(&r, "ramps and tuning");
}

#[test]
fn plugin_folders_are_added_and_removed_in_preferences() {
    let mut r = rig(View::Live);
    r.run(Command::Prefs(crate::prefs_cmd::PrefsCmd::Open(crate::prefs::Page::Folders)));
    r.settle();
    assert!(r.rt.find("folders-clap").is_some(), "the formats from plugin.paths_get");
    set(&mut r, "pa.clap", "relative/dir");
    r.run(Command::Studio(StudioCmd::Do("paths.add".into(), "clap".into())));
    assert!(r.rt.state.status.contains("not a full path"), "{}", r.rt.state.status);
    let folder = if cfg!(windows) { r"C:\clap" } else { "/opt/clap" };
    set(&mut r, "pa.clap", folder);
    press(&mut r, "folder-add-clap");
    answered(&mut r, "paths").unwrap();
    r.frames(10);
    r.settle();
    assert_eq!(r.fe.project().w12.paths.get("clap").cloned(), Some(vec![folder.to_string()]));
    press(&mut r, &format!("folder-remove-clap-{folder}"));
    answered(&mut r, "paths").unwrap();
    assert_eq!(r.fe.project().w12.paths.get("clap").cloned(), Some(Vec::new()));
    names_ok(&r, "folders");
}

#[test]
fn the_accessibility_check_walks_runes_own_tree() {
    let mut r = rig(View::Access);
    press(&mut r, "a11y-run");
    assert!(r.rt.state.studio.audit_asked);
    crate::audit::on_frame(&r.rt);
    r.frames(3);
    let rep = r.rt.state.studio.audit.clone().expect("the report was taken at the poll");
    let named = crate::a11y_tests::violations(&r.rt, "check").iter().filter(|v| v.contains("no accessible name")).count();
    assert!(rep.controls > 50, "{}", rep.summary());
    assert_eq!(rep.nameless, named, "the check agrees with the tests' own walk");
    assert!(lbl(&r, "a11y-summary").is_some_and(|l| l.contains("controls checked")));
}

#[test]
fn launcher_changes_transitions_and_a_spoken_level_are_announced() {
    let mut r = rig(View::Live);
    let app = &r.rt.state;
    let v = json!({"grid": {"tracks": 2, "scenes": 2}, "scenes": [{"name": "Verse"}, {"name": ""}], "slots": [{"track": 0, "scene": 1, "name": "Riff"}]});
    assert_eq!(crate::speech::session_words(app, &v, &[-1, -1], &[0, 0]), vec!["Verse playing"]);
    assert_eq!(crate::speech::session_words(app, &v, &[0, 0], &[1, 0]), vec!["Bass, scene 2: Riff playing"]);
    assert_eq!(crate::speech::session_words(app, &v, &[0, 0], &[-1, -1]), vec!["Verse stopped"]);
    assert_eq!(crate::speech::session_words(app, &v, &[1, 0], &[-1, 0]), vec!["Bass, scene 2: Riff stopped"]);
    assert_eq!(crate::speech::crossing("Master", -3.24, -6.0), "Master peak -3.2 dBFS crossed the -6.0 dBFS threshold.");
    // A spoken level: the selected track's channel through meter.speak, said through Rune.
    let bass = r.track("Bass").id;
    r.run(Command::SelectTrack(bass));
    r.run(Command::Studio(StudioCmd::SayLevel));
    r.settle();
    r.frames(3);
    assert_eq!(r.fe.count("meter.speak"), 1);
    assert!(r.rt.state.prefs.log.iter().any(|(t, spoken)| t.starts_with("Channel ") && t.contains("peak -120.0 dBFS") && *spoken), "{:?}", r.rt.state.prefs.log);
    // A refusal is said, assertively ("Not done: ..."), and a save is said.
    r.run(Command::Studio(StudioCmd::Set("lc.source".into(), "y = (".into())));
    press(&mut r, "lc-schedule");
    assert!(answered(&mut r, "live").is_err());
    r.frames(3);
    assert!(r.rt.state.prefs.log.iter().any(|(t, _)| t.starts_with("Not done: ") && t.contains("compile")), "{:?}", r.rt.state.prefs.log);
    let d = std::env::temp_dir().join(format!("zr-w12-say-{}.mmpz", std::process::id()));
    r.run(Command::SaveAsPath(d.display().to_string()));
    r.settle();
    r.frames(5);
    assert!(r.rt.state.prefs.log.iter().any(|(t, _)| t.starts_with("Saved ")), "{:?}", r.rt.state.prefs.log);
    let _ = std::fs::remove_file(&d);
}
