//! W8: the launcher's follow-action chains (rows, applied as one engine step) and Perform Mode,
//! headless against the fake engine (which copies the real engine's chain vocabulary, refusals and
//! answers, measured: W8 probes p7, p8). The real-engine version is `real_launcher_w8_tests.rs`.

use rune::{Key, Mods};
use serde_json::json;

use crate::arrange_tests::on_engine::{Rig, arrangement};
use crate::command::Command;
use crate::tools_ui::{Panel, TCmd};

fn grid() -> Rig {
    let mut p = arrangement();
    p.edit("session.set_grid", &json!({"scenes": 3, "tracks": 2})).unwrap();
    for sc in 0..2 {
        p.edit("session.set_slot", &json!({"track": 0, "scene": sc, "type": "midi", "pattern": 0})).unwrap();
    }
    let mut r = Rig::new(p);
    r.settle();
    r.run(Command::Tools(TCmd::Show(Panel::Launcher)));
    r.settle();
    r
}

fn press(r: &mut Rig, key: &str) {
    let k = key.to_string();
    r.rt.update(move |_, tx| tx.focus(k, true));
    r.frames(1);
    r.key(Key::Text(" ".into()), Mods::default());
    r.settle();
}

#[test]
fn a_cells_follow_action_chain_is_edited_as_rows_and_applied_once() {
    let mut r = grid();
    r.run(Command::Tools(TCmd::Cell(Some((0, 0)))));
    r.settle();
    press(&mut r, "fa-0-0-add");
    press(&mut r, "fa-0-0-add");
    // Row 2: next -> previous? The action cycles in the engine's order: next is followed by first.
    press(&mut r, "fa-0-0-1-type");
    press(&mut r, "fa-0-0-1-chance-down");
    press(&mut r, "fa-0-0-1-linked");
    press(&mut r, "fa-0-0-1-bars-up");
    assert_eq!(r.fe.count("session.set_slot"), 0, "a draft until Apply");
    let steps = r.rt.state.undo.len();
    press(&mut r, "fa-0-0-apply");
    let q = r.fe.requests().into_iter().rfind(|q| q["cmd"] == "session.set_slot").unwrap();
    assert_eq!(q["args"]["follow_actions"], json!([
        {"type": "next", "chance": 1.0, "linked": true, "time_bars": 1.0, "jump_to": 0},
        {"type": "first", "chance": 0.9, "linked": false, "time_bars": 1.25, "jump_to": 0}]));
    assert_eq!(r.rt.state.undo.len(), steps + 1, "one undo step");
    // The chain shown is the engine's again (no draft), with both rows.
    assert!(r.rt.state.tools.follow.draft.is_none());
    assert!(r.rt.find("fa-0-0-1-type").is_some());
    // The scene's own chain, and arming it.
    press(&mut r, "fa-s0-add");
    press(&mut r, "fa-s0-apply");
    assert_eq!(r.fe.count("session.set_scene"), 1);
    press(&mut r, "fa-s0-arm");
    assert_eq!(r.fe.count("session.scene_follow_set"), 1);
    assert_eq!(r.rt.state.undo.len(), steps + 2, "arming is no undo step");
    r.ctrl('z', false);
    r.settle();
    assert!(r.reconcile().is_empty());
    let v = crate::a11y_tests::violations(&r.rt, "follow action chain");
    assert!(v.is_empty(), "{v:?}");
}

#[test]
fn perform_mode_launches_scenes_by_key_and_stops_all_with_escape() {
    let mut r = grid();
    r.run(Command::Tools(TCmd::Perform));
    r.settle();
    assert!(r.rt.find("perform-scene-1").is_some());
    r.key(Key::Text("2".into()), Mods::default());
    r.settle();
    let q = r.fe.requests().into_iter().rfind(|q| q["cmd"] == "session.launch_scene").unwrap();
    assert_eq!(q["args"]["scene"], 1);
    r.frames(20);
    r.settle();
    assert!(r.rt.state.status.is_empty() || !r.rt.state.status.contains("refused"), "{}", r.rt.state.status);
    r.key(Key::Escape, Mods::default());
    r.settle();
    assert_eq!(r.fe.count("session.stop_all"), 1);
    // Page Down with no setlist: the engine's refusal is said.
    r.key(Key::PageDown, Mods::default());
    r.settle();
    assert!(r.rt.state.status.contains("setlist is empty"), "{}", r.rt.state.status);
    // Learn MIDI: the engine refuses without a connected controller, and says so.
    press(&mut r, "perform-learn");
    assert!(r.rt.state.status.contains("no controller"), "{}", r.rt.state.status);
    let v = crate::a11y_tests::violations(&r.rt, "perform mode");
    assert!(v.is_empty(), "{v:?}");
    press(&mut r, "perform-leave");
    assert!(!r.rt.state.tools.follow.perform);
}
