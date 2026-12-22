//! The Workspace tab's Other Projects, Launcher and Sync views (W16) on the real engine (gated on
//! `ZENE_ENGINE_BIN`; Dummy audio, no MIDI port, the link audio stream bound to 127.0.0.1 with no
//! peer). Every step is made through the UI and compared with the engine read afresh on a second
//! connection; the undo steps are measured. Evidence: `$ZENE_ENGINE_EVIDENCE/real-w16-more/`.

use rune::TextEdit;
use serde_json::{Value, json};

use crate::command::Command;
use crate::real_w8_rig::Rig;
use crate::w16::W16Cmd;
use crate::ws::WsCmd;

fn open(r: &mut Rig, view: &'static str) {
    r.run(Command::W16(W16Cmd::Ws(WsCmd::Open(view))));
    r.settle();
}
fn name_of(r: &Rig, key: &str) -> String {
    r.rt.elements().into_iter().find(|e| !e.exiting && e.key.as_deref() == Some(key)).unwrap_or_else(|| panic!("no element {key}")).label.unwrap_or_default()
}
fn press(r: &mut Rig, key: &str) {
    r.press(key);
    r.settle();
}

#[test]
fn real_engine_other_projects_launcher_extras_and_sync_w16() {
    let Some(mut r) = Rig::start("real-w16-more") else { return };
    let mut ev = serde_json::Map::new();
    // Other Projects: two saved files; Switch to Last Project toggles between them.
    let (a, b) = (r.ev.join("a.mmpz"), r.ev.join("b.mmpz"));
    r.run(Command::SaveAsPath(a.display().to_string()));
    r.run(Command::SaveAsPath(b.display().to_string()));
    assert_eq!(r.call("project.get_state", json!({}))["file"], json!(b.display().to_string()));
    open(&mut r, "projects");
    assert_eq!(name_of(&r, "proj-row-0"), format!("a: {}", a.display()), "the engine's recent projects, without the open one");
    press(&mut r, "proj-last");
    assert!(r.rt.state.file_dialog.is_none(), "a saved session is left without a question");
    assert_eq!(r.call("project.get_state", json!({}))["file"], json!(a.display().to_string()), "the engine switched");
    assert!(r.rt.state.status.starts_with(&format!("Switched to {}", a.display())), "{}", r.rt.state.status);
    press(&mut r, "proj-switch-0");
    assert_eq!(r.call("project.get_state", json!({}))["file"], json!(b.display().to_string()), "Switch To the listed project");
    // Tracks between projects (W20): with nothing copied the engine's words; the copy is a payload that is
    // pasted into the other project.
    press(&mut r, "proj-paste");
    assert!(name_of(&r, "proj-result").contains("the clipboard holds no tracks"), "{}", name_of(&r, "proj-result"));
    ev.insert("paste_refused".into(), json!(name_of(&r, "proj-result")));
    let t = r.rt.state.project.tracks[0].id;
    r.run(Command::SelectTrack(t));
    press(&mut r, "proj-copy");
    assert!(name_of(&r, "proj-result").starts_with("Copied '"), "{}", name_of(&r, "proj-result"));
    let name = r.rt.state.front.tracks.as_ref().unwrap().0.clone();
    press(&mut r, "proj-last");
    assert_eq!(r.call("project.get_state", json!({}))["file"], json!(a.display().to_string()), "the other project is open");
    let (n, d) = (r.rt.state.project.tracks.len(), r.depth());
    press(&mut r, "proj-paste");
    assert_eq!((r.rt.state.project.tracks.len(), r.depth()), (n + 1, d + 1), "{}", name_of(&r, "proj-result"));
    assert!(r.rt.state.project.tracks.iter().filter(|t| t.name == name).count() >= 1, "'{name}' is here");
    r.run(Command::Undo);
    assert_eq!(r.rt.state.project.tracks.len(), n);

    // The launcher: a 3 x 2 grid with two cells in scene 1, made on the second connection.
    r.call("session.set_grid", json!({"scenes": 3, "tracks": 2}));
    r.call("session.set_slot", json!({"track": 0, "scene": 0, "type": "midi", "pattern": 0}));
    r.call("session.set_slot", json!({"track": 1, "scene": 0, "type": "midi", "pattern": 0}));
    r.settle();
    open(&mut r, "launcher");
    assert_eq!(name_of(&r, "launch-grid"), "The launcher has 3 scene(s) and 2 column(s), 2 filled cell(s).");
    r.rt.update(|s, _| {
        s.w16.launch.sub_scene = TextEdit::new("1");
        s.w16.launch.sub_cols = TextEdit::new("1, 2");
    });
    let d0 = r.depth();
    press(&mut r, "sub-create");
    assert_eq!(r.call("session.get_state", json!({}))["subscenes"], json!([{"name": "Sub-scene 1", "scene": 0, "subscene": 0, "tracks": [0, 1]}]));
    assert_eq!((r.depth(), name_of(&r, "sub-row-0")), (d0 + 1, "Sub-scene 1: scene 1, columns 1, 2".to_string()));
    r.rt.update(|s, _| s.w16.launch.sub_cols = TextEdit::new("9"));
    press(&mut r, "sub-create");
    assert!(name_of(&r, "launch-result").contains("the engine refused it: column 8 is outside the grid's 2 tracks"), "{}", name_of(&r, "launch-result"));
    r.rt.update(|s, _| s.w16.launch.sub_name = TextEdit::new("Both"));
    press(&mut r, "sub-rename-0");
    assert_eq!((r.call("session.get_state", json!({}))["subscenes"][0]["name"].clone(), r.depth()), (json!("Both"), d0 + 2));
    press(&mut r, "sub-launch-0");
    assert!(name_of(&r, "launch-result").ends_with("launch sub-scene 1: done"), "{}", name_of(&r, "launch-result"));
    assert_eq!(r.depth(), d0 + 2, "a launch is no undo step");
    r.call("session.stop_all", json!({}));
    // The playlist is written by the engine as scene chains, read back here.
    r.rt.update(|s, _| {
        s.w16.launch.list_scenes = TextEdit::new("1 3 2");
        s.w16.launch.list_bars = TextEdit::new("2");
    });
    press(&mut r, "list-set");
    let scenes = r.call("session.get_state", json!({}))["scenes"].clone();
    let chain = |i: usize| (scenes[i]["follow_actions"][0]["type"].clone(), scenes[i]["follow_actions"][0]["jump_to"].clone(), scenes[i]["follow_actions"][0]["time_bars"].as_f64());
    assert_eq!((chain(0), chain(2), chain(1).0), ((json!("jump"), json!(2), Some(2.0)), (json!("jump"), json!(1), Some(2.0)), json!("stop")), "{scenes}");
    assert!(name_of(&r, "list-now").starts_with("Chains now: scene 1 goes to scene 3 after 2"), "{}", name_of(&r, "list-now"));
    press(&mut r, "list-clear");
    assert_eq!(name_of(&r, "list-now"), "No scene has a chain.");
    assert_eq!(r.depth(), d0 + 4, "one undo step each");
    ev.insert("playlist".into(), scenes);
    // A cell: the gestures are sent; a group of a column that is no folder and a land without a take are refused.
    r.rt.update(|s, _| {
        s.w16.launch.cell_col = TextEdit::new("1");
        s.w16.launch.cell_scene = TextEdit::new("1");
        s.w16.launch.cell_bar = TextEdit::new("1.5");
    });
    press(&mut r, "cell-release");
    assert!(name_of(&r, "launch-result").ends_with("scene 1: done"), "{}", name_of(&r, "launch-result"));
    press(&mut r, "cell-jump");
    assert!(name_of(&r, "launch-result").ends_with("to bar 1.5: done"), "{}", name_of(&r, "launch-result"));
    press(&mut r, "cell-group-launch");
    assert!(name_of(&r, "launch-result").ends_with("the engine refused it: 'track' is the column of a folder track"), "{}", name_of(&r, "launch-result"));
    assert_eq!(name_of(&r, "rec-slot"), "Cell recorder: idle.");
    assert!(name_of(&r, "rec-arr").starts_with("Arrangement Record: not armed, 0 launches recorded"), "{}", name_of(&r, "rec-arr"));
    press(&mut r, "rec-land");
    assert!(name_of(&r, "launch-result").contains("there is no finished take to land"), "{}", name_of(&r, "launch-result"));
    assert_eq!(r.depth(), d0 + 4, "gestures and refusals are no undo steps");
    press(&mut r, "sub-delete-0");
    assert_eq!(r.call("session.get_state", json!({}))["subscenes"], json!([]));
    press(&mut r, "session-clear");
    assert_eq!(r.call("session.get_state", json!({}))["grid"]["scenes"], 0, "the engine's session is empty");
    assert_eq!(r.depth(), d0 + 6);
    r.run(Command::Undo);
    r.settle();
    let back = r.call("session.get_state", json!({}))["grid"].clone();
    ev.insert("grid_after_undo_of_clear".into(), back.clone());
    assert_eq!((back["scenes"].clone(), back["tracks"].clone()), (json!(3), json!(2)), "Undo puts the session back");

    // Sync: the quantum and the audio stream (loopback, no peer); the engine's facts.
    open(&mut r, "sync");
    let d1 = r.depth();
    press(&mut r, "sync-quantum-8");
    assert_eq!((r.call("link.get_state", json!({}))["quantum"].clone(), r.depth()), (json!(8), d1 + 1));
    assert!(name_of(&r, "audio-state").starts_with("Link audio stream: stopped. Listening on 127.0.0.1:"), "{}", name_of(&r, "audio-state"));
    r.rt.update(|s, _| s.w16.launch.eng.port = TextEdit::new("0"));
    press(&mut r, "audio-on");
    let st = r.call("link.audio_get_state", json!({}));
    assert_eq!((st["running"].clone(), st["bind_address"].clone(), st["peer"].clone(), st["send"].clone()), (json!(true), json!("127.0.0.1"), json!(""), json!(false)), "running on loopback, sending nowhere");
    assert!(name_of(&r, "audio-state").starts_with("Link audio stream: running."), "{}", name_of(&r, "audio-state"));
    press(&mut r, "audio-on");
    assert_eq!(r.call("link.audio_get_state", json!({}))["running"], false, "stopped again");
    ev.insert("audio".into(), st);
    let version = r.call("control.version", json!({}));
    let mine = r.rt.state.engine.desk().and_then(|d| d.get("control.version", &json!({}))).cloned();
    assert_eq!(mine.as_ref(), Some(&version), "the version shown is the engine's");
    for cmd in ["control.id_contract", "dawproject.convention", "interchange.smf_convention"] {
        assert!(r.rt.state.engine.desk().and_then(|d| d.get(cmd, &json!({}))).is_some(), "{cmd} was read");
    }
    ev.insert("version".into(), version);
    assert_eq!(r.reconcile(), Vec::<String>::new());
    r.finish("w16-more.mmpz", &Value::Object(ev));
}
