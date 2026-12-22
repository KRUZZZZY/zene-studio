//! The Workspace tab's Launcher, Other Projects and Sync views (W16) against the in-process fake
//! engine. The real-engine walk is `real_ws_more_tests.rs`.

use rune::TextEdit;
use serde_json::{Value, json};
use zene_link::fake::project::FProject;

use crate::arrange_tests::on_engine::{Rig, arrangement};
use crate::command::Command;
use crate::w16::W16Cmd;
use crate::ws::WsCmd;
use crate::ws_engine::EngCmd;
use crate::ws_launch::MoreCmd;

fn go(r: &mut Rig) {
    r.settle();
    r.frames(3);
    r.settle();
}
fn open(r: &mut Rig, view: &'static str) {
    r.run(Command::W16(W16Cmd::Ws(WsCmd::Open(view))));
    go(r);
}
fn more(r: &mut Rig, c: MoreCmd) {
    r.run(Command::W16(W16Cmd::More(c)));
    go(r);
}
fn press(r: &mut Rig, key: &str) {
    let k = key.to_string();
    r.rt.update(move |_, tx| tx.scroll_into_view(k));
    r.frames(3);
    r.click(key, false);
    go(r);
}
fn name_of(r: &Rig, key: &str) -> String {
    r.rt.elements().into_iter().find(|e| !e.exiting && e.key.as_deref() == Some(key)).unwrap_or_else(|| panic!("no element {key}")).label.unwrap_or_default()
}
fn last(r: &Rig, cmd: &str) -> Value {
    r.fe.requests().into_iter().rfind(|q| q["cmd"] == cmd && q["args"] != json!({})).unwrap_or_else(|| panic!("no {cmd} sent"))["args"].clone()
}

fn with_launcher() -> FProject {
    let mut p = arrangement();
    p.edit("session.set_grid", &json!({"scenes": 3, "tracks": 2})).unwrap();
    p.edit("session.set_slot", &json!({"track": 0, "scene": 0, "type": "midi", "pattern": 0})).unwrap();
    p.edit("session.set_slot", &json!({"track": 1, "scene": 0, "type": "midi", "pattern": 0})).unwrap();
    p.modified = false;
    p
}

#[test]
fn sub_scenes_the_scene_playlist_cell_gestures_and_clear_are_one_engine_command_each() {
    let mut r = Rig::new(with_launcher());
    open(&mut r, "launcher");
    assert_eq!(name_of(&r, "launch-grid"), "The launcher has 3 scene(s) and 2 column(s), 2 filled cell(s).");
    // Nothing typed: nothing is sent, and the line says why.
    press(&mut r, "sub-create");
    assert!(name_of(&r, "launch-result").starts_with("Not sent: the scene is a number from 1"), "{}", name_of(&r, "launch-result"));
    assert_eq!(r.fe.count("session.subscene_create"), 0);
    // Typed from 1 as the launcher numbers them; sent from 0 as the engine counts.
    r.rt.update(|s, _| {
        s.w16.launch.sub_scene = TextEdit::new("1");
        s.w16.launch.sub_cols = TextEdit::new("1, 2");
    });
    let d0 = r.fe.undo_depth();
    press(&mut r, "sub-create");
    assert_eq!(last(&r, "session.subscene_create"), json!({"scene": 0, "tracks": [0, 1]}));
    assert_eq!((r.fe.undo_depth(), name_of(&r, "sub-row-0")), (d0 + 1, "Sub-scene 1: scene 1, columns 1, 2".to_string()));
    // A column outside the grid is sent and refused in the engine's words.
    r.rt.update(|s, _| s.w16.launch.sub_cols = TextEdit::new("9"));
    press(&mut r, "sub-create");
    assert!(name_of(&r, "launch-result").contains("the engine refused it: column 8 is outside the grid's 2 tracks"), "{}", name_of(&r, "launch-result"));
    r.rt.update(|s, _| s.w16.launch.sub_name = TextEdit::new("Both"));
    press(&mut r, "sub-rename-0");
    assert_eq!((last(&r, "session.subscene_rename"), r.fe.undo_depth()), (json!({"subscene": 0, "name": "Both"}), d0 + 2));
    press(&mut r, "sub-launch-0");
    assert_eq!(r.fe.project().tools.playing, [(0, 0), (1, 0)], "its cells play");
    assert_eq!(r.fe.undo_depth(), d0 + 2, "a launch is no undo step");
    // The playlist: chains written by the engine, read back; Clear takes them off.
    r.rt.update(|s, _| {
        s.w16.launch.list_scenes = TextEdit::new("1 3 2");
        s.w16.launch.list_bars = TextEdit::new("2");
    });
    press(&mut r, "list-loop");
    press(&mut r, "list-set");
    assert_eq!(last(&r, "session.set_playlist"), json!({"scenes": [0, 2, 1], "bars": 2.0, "loop": true}));
    assert_eq!(name_of(&r, "list-now"), "Chains now: scene 1 goes to scene 3 after 2.0 bar(s); scene 2 goes to scene 1 after 2.0 bar(s); scene 3 goes to scene 2 after 2.0 bar(s).");
    press(&mut r, "list-clear");
    assert_eq!((last(&r, "session.set_playlist"), name_of(&r, "list-now")), (json!({"scenes": [0, 2, 1], "clear": true}), "No scene has a chain.".to_string()));
    assert_eq!(r.fe.undo_depth(), d0 + 4);
    // A cell: Release and Jump are sent as typed; Launch Group is refused for a column that is no folder.
    r.rt.update(|s, _| {
        s.w16.launch.cell_col = TextEdit::new("1");
        s.w16.launch.cell_scene = TextEdit::new("1");
        s.w16.launch.cell_bar = TextEdit::new("1.5");
    });
    press(&mut r, "cell-release");
    press(&mut r, "cell-jump");
    assert_eq!((last(&r, "session.release_slot"), last(&r, "session.jump_slot")), (json!({"track": 0, "scene": 0}), json!({"track": 0, "scene": 0, "position_ticks": 96})));
    press(&mut r, "cell-group-launch");
    assert!(name_of(&r, "launch-result").ends_with("the engine refused it: 'track' is the column of a folder track"), "{}", name_of(&r, "launch-result"));
    assert_eq!(r.fe.undo_depth(), d0 + 4, "gestures are no undo steps");
    // Recording: the engine's states; Land without a take is refused in its words.
    assert_eq!(name_of(&r, "rec-slot"), "Cell recorder: idle.");
    assert!(name_of(&r, "rec-arr").starts_with("Arrangement Record: not armed, 0 launches recorded"));
    press(&mut r, "rec-land");
    assert!(name_of(&r, "launch-result").contains("there is no finished take to land"), "{}", name_of(&r, "launch-result"));
    let v = crate::a11y_tests::violations(&r.rt, "Workspace > Launcher");
    assert!(v.is_empty(), "{v:#?}");
    // Delete, then Clear Session: the grid is gone, and Undo is the engine's.
    press(&mut r, "sub-delete-0");
    assert!(r.rt.find("sub-row-0").is_none());
    press(&mut r, "session-clear");
    assert_eq!((r.fe.project().tools.grid, r.fe.undo_depth()), ((0, 0), d0 + 6));
    r.run(Command::Undo);
    go(&mut r);
    assert_eq!(name_of(&r, "launch-grid"), "The launcher has 3 scene(s) and 2 column(s), 2 filled cell(s).");
}

#[test]
fn another_project_is_switched_to_after_the_unsaved_question_and_tracks_go_through_the_engines_clipboard() {
    let d = std::env::temp_dir().join(format!("zr-w16-more-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&d);
    std::fs::create_dir_all(&d).unwrap();
    let mut r = Rig::new(arrangement());
    r.settle();
    let (a, b) = (d.join("a.mmpz"), d.join("b.mmpz"));
    r.run(Command::SaveAsPath(a.display().to_string()));
    r.settle();
    r.run(Command::SaveAsPath(b.display().to_string()));
    r.settle();
    open(&mut r, "projects");
    assert_eq!(name_of(&r, "proj-row-0"), format!("a.mmpz: {}", a.display()), "the engine's recent projects, without the open one");
    // Saved: the switch goes at once, with the Qt menu's arguments.
    press(&mut r, "proj-last");
    assert_eq!(last(&r, "project.switch"), json!({"save_current": false}));
    assert_eq!(r.fe.project_file(), Some(a.clone()));
    assert!(r.rt.state.status.starts_with(&format!("Switched to {}", a.display())), "{}", r.rt.state.status);
    assert_eq!(name_of(&r, "proj-row-0"), format!("b.mmpz: {}", b.display()), "again switches back");
    // Unsaved changes: this window asks first; nothing is sent until the answer.
    r.fe.edit_from_outside(&r.fe.project().tracks[0].id.clone());
    go(&mut r);
    let n = r.fe.count("project.switch");
    press(&mut r, "proj-switch-0");
    assert!(r.rt.state.file_dialog.is_some() && r.fe.count("project.switch") == n, "asked first");
    r.run(Command::DialogDiscard);
    go(&mut r);
    assert_eq!(last(&r, "project.switch"), json!({"save_current": false, "path": b.display().to_string()}));
    assert_eq!(r.fe.project_file(), Some(b.clone()));
    more(&mut r, MoreCmd::Engine(EngCmd::Switch(None, true)));
    assert_eq!(last(&r, "project.switch"), json!({"save_current": false, "keep_as_reference": true}));
    // A file that is gone: the engine's refusal, the project unchanged.
    more(&mut r, MoreCmd::Engine(EngCmd::Switch(Some("/nowhere/x.mmpz".into()), false)));
    assert!(r.rt.state.status.contains("Not switched: no project file '/nowhere/x.mmpz'"), "{}", r.rt.state.status);
    // Tracks between projects: without a selected track nothing is sent; the engine's refusals are shown.
    r.rt.update(|s, _| s.sel = crate::state::Selection::None);
    if r.rt.state.focus_track().is_none() {
        press(&mut r, "proj-copy");
        assert_eq!(name_of(&r, "proj-result"), "Not sent: select a track to copy");
    }
    let t = r.rt.state.project.tracks[0].id;
    r.run(Command::SelectTrack(t));
    go(&mut r);
    press(&mut r, "proj-copy");
    assert_eq!(last(&r, "project.copy_tracks"), json!({"tracks": [format!("trk-{t}")]}));
    assert!(name_of(&r, "proj-result").starts_with("Copied '"), "{}", name_of(&r, "proj-result"));
    // W20: the engine answers the tracks as text; it is pasted into whichever project is open then.
    let (n, steps) = (r.rt.state.project.tracks.len(), r.fe.undo_depth());
    press(&mut r, "proj-paste");
    assert!(last(&r, "project.paste_tracks")["payload"].is_string());
    assert_eq!((r.rt.state.project.tracks.len(), r.fe.undo_depth()), (n + 1, steps + 1), "{}", name_of(&r, "proj-result"));
    // With nothing copied the engine's own words say so.
    r.rt.update(|s, _| s.front.tracks = None);
    press(&mut r, "proj-paste");
    assert!(name_of(&r, "proj-result").contains("the clipboard holds no tracks"), "{}", name_of(&r, "proj-result"));
    let v = crate::a11y_tests::violations(&r.rt, "Workspace > Other Projects");
    assert!(v.is_empty(), "{v:#?}");
    let _ = std::fs::remove_dir_all(&d);
}

#[test]
fn the_link_audio_stream_the_quantum_and_the_engines_facts_are_the_engines() {
    let mut r = Rig::new(arrangement());
    open(&mut r, "sync");
    assert!(name_of(&r, "audio-state").starts_with("Link audio stream: stopped. Listening on 127.0.0.1:20810, peer none (receive only)"), "{}", name_of(&r, "audio-state"));
    // A peer that is no address is sent and refused in the engine's words; a bad port is refused here.
    r.rt.update(|s, _| s.w16.launch.eng.peer = TextEdit::new("studio-b"));
    press(&mut r, "audio-on");
    assert!(name_of(&r, "sync-result").contains("peer 'studio-b' is not an IPv4 address"), "{}", name_of(&r, "sync-result"));
    r.rt.update(|s, _| {
        s.w16.launch.eng.peer = TextEdit::new("");
        s.w16.launch.eng.port = TextEdit::new("70000");
    });
    let n = r.fe.count("link.audio_set_enabled");
    press(&mut r, "audio-on");
    assert_eq!((r.fe.count("link.audio_set_enabled"), name_of(&r, "sync-result")), (n, "Not sent: the listen port is a number from 0 to 65535, not '70000'".to_string()));
    r.rt.update(|s, _| s.w16.launch.eng.port = TextEdit::new("0"));
    press(&mut r, "audio-on");
    assert_eq!(last(&r, "link.audio_set_enabled"), json!({"enabled": true, "listen_port": 0}));
    assert!(name_of(&r, "audio-state").starts_with("Link audio stream: running."), "{}", name_of(&r, "audio-state"));
    press(&mut r, "audio-on");
    assert_eq!(last(&r, "link.audio_set_enabled"), json!({"enabled": false}));
    // The quantum: the engine's value lit, one command a change.
    press(&mut r, "sync-quantum-8");
    assert_eq!(last(&r, "link.set_quantum"), json!({"quantum": 8}));
    assert_eq!(r.fe.apply("link.get_state", json!({})).unwrap()["quantum"], 8);
    // The engine's own facts.
    assert_eq!(name_of(&r, "eng-control-version"), "Engine");
    for cmd in ["control.version", "control.id_contract", "dawproject.convention", "interchange.smf_convention"] {
        assert!(r.fe.count(cmd) >= 1, "{cmd} is read");
    }
    let v = crate::a11y_tests::violations(&r.rt, "Workspace > Sync");
    assert!(v.is_empty(), "{v:#?}");
}

#[test]
fn the_launcher_projects_and_sync_views_fit_the_smallest_window() {
    let mut p = with_launcher();
    p.edit("session.subscene_create", &json!({"scene": 0, "tracks": [0, 1], "name": "A sub-scene with quite a long name to be cut short"})).unwrap();
    let mut r = crate::ws_tests::small(p);
    for (view, key) in [("launcher", "sub-delete-0"), ("projects", "proj-paste"), ("sync", "sync-quantum-16")] {
        open(&mut r, view);
        assert!(r.rt.state.show_dock && r.rt.find(key).is_some(), "{view} shows {key}");
        crate::ws_tests::fits_and_is_named(&mut r, &format!("Workspace > {view}"));
    }
}

/// W16: Qt's LED feedback toggle of a MIDI-mapped control (fake engine only: mapping a control on a
/// real engine listens on the machine's MIDI inputs, which the test rules forbid).
#[test]
fn a_mapped_controls_led_feedback_is_one_engine_command_read_back() {
    let mut p = arrangement();
    let t = p.tracks[2].id.clone();
    p.instruments.insert(t.clone(), zene_link::fake::mixer::instrument("tripleoscillator"));
    p.edit("controller.map", &json!({"track": t, "parameter": "inst/0", "controller": 7})).unwrap();
    // The control's name as the engine gives it (W19: `<track>>><parameter>`).
    let name = p.read("controller.surface_state", &json!({})).unwrap().unwrap()["controls"][0]["control"].as_str().unwrap().to_string();
    assert!(name.starts_with(&format!("{}>>", p.tracks[2].name)), "{name}");
    p.modified = false;
    let mut r = Rig::new(p);
    r.settle();
    r.run(Command::Desk(crate::desk::DeskCmd::Show(true)));
    r.run(Command::Desk(crate::desk::DeskCmd::Choose { slot: "devices-view".into(), value: "control".into() }));
    go(&mut r);
    assert!(name_of(&r, "ctl-led-0").starts_with(&format!("LED feedback for {name} (CC 7 ch 1)")), "{}", name_of(&r, "ctl-led-0"));
    press(&mut r, "ctl-led-0");
    assert_eq!(last(&r, "controller.feedback"), json!({"track": t, "parameter": "inst/0", "enabled": true}));
    assert_eq!(r.fe.apply("controller.surface_state", json!({})).unwrap()["controls"][0]["feedback"], true, "kept by the engine");
    press(&mut r, "ctl-led-0");
    assert_eq!(last(&r, "controller.feedback")["enabled"], false, "the chip shows the engine's flag, so the second press turns it off");
    let v = crate::a11y_tests::violations(&r.rt, "Devices > Control");
    assert!(v.is_empty(), "{v:#?}");
}
