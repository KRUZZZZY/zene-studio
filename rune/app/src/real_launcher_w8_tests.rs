//! W8, follow-action chains and Perform Mode on the real engine (gated on `ZENE_ENGINE_BIN`). A
//! second connection makes a 2 x 3 launcher grid with MIDI cells in scenes 1 and 2 and reads the
//! engine afresh: a cell's two-row chain applied from the rows (one engine undo step) and read back
//! by `session.get_state`; the scene's chain applied and armed (arming is no undo step); Perform
//! Mode: key 2 launches scene 2 (`session.follow_get_state`'s active scene), Escape stops all, Page
//! Down and Learn MIDI show the engine's refusals (no setlist, no controller). Evidence:
//! `$ZENE_ENGINE_EVIDENCE/real-launcher-w8/`.

use rune::{Key, Mods};
use serde_json::{Value, json};

use crate::command::Command;
use crate::real_w8_rig::Rig;
use crate::tools_ui::{Panel, TCmd};

#[test]
fn real_engine_follow_action_chains_and_perform_mode() {
    let Some(mut r) = Rig::start("real-launcher-w8") else { return };
    r.call("session.set_grid", json!({"scenes": 3, "tracks": 2}));
    for sc in 0..2 {
        r.call("session.set_slot", json!({"track": 0, "scene": sc, "type": "midi", "pattern": 0}));
    }
    r.settle();
    let mut ev: Vec<Value> = Vec::new();
    r.run(Command::Tools(TCmd::Show(Panel::Launcher)));
    r.run(Command::Tools(TCmd::Cell(Some((0, 0)))));
    for k in ["fa-0-0-add", "fa-0-0-add", "fa-0-0-1-type", "fa-0-0-1-chance-down", "fa-0-0-1-linked", "fa-0-0-1-bars-up"] {
        r.press(k);
    }
    let d0 = r.depth();
    r.press("fa-0-0-apply");
    let st = r.call("session.get_state", json!({}));
    let chain = st["slots"].as_array().unwrap().iter().find(|x| x["track"] == 0 && x["scene"] == 0).unwrap()["follow_actions"].clone();
    eprintln!("real-launcher-w8: chain read back {chain}");
    assert_eq!(chain, json!([{"chance": 1, "jump_to": 0, "linked": true, "time_bars": 1, "type": "next"}, {"chance": 0.9, "jump_to": 0, "linked": false, "time_bars": 1.25, "type": "first"}]));
    assert_eq!(r.depth() - d0, 1, "one engine undo step");
    ev.push(json!({"cell_chain": chain, "undo_depth": [d0, r.depth()]}));
    r.press("fa-s0-add");
    let d0 = r.depth();
    r.press("fa-s0-apply");
    r.press("fa-s0-arm");
    let f = r.call("session.follow_get_state", json!({}));
    eprintln!("real-launcher-w8: armed scenes {} status {}", f["armed_scenes"], r.rt.state.status);
    assert_eq!(r.depth() - d0, 1, "set_scene one step, arming none");
    ev.push(json!({"scene_chain_armed": f["armed_scenes"], "undo_depth": [d0, r.depth()]}));
    // Perform Mode.
    r.run(Command::Tools(TCmd::Perform));
    let d0 = r.depth();
    r.key(Key::Text("2".into()), Mods::default());
    let f = r.call("session.follow_get_state", json!({}));
    assert_eq!(f["active_scene"], 1, "{f}");
    r.key(Key::Escape, Mods::default());
    r.key(Key::PageDown, Mods::default());
    let setlist = r.rt.state.status.clone();
    assert!(setlist.contains("setlist is empty"), "{setlist}");
    r.press("perform-learn");
    let learn = r.rt.state.status.clone();
    assert!(learn.contains("no controller"), "{learn}");
    assert_eq!(r.depth(), d0, "launch, stop all and the refusals made no undo step");
    ev.push(json!({"perform_active_scene": 1, "setlist": setlist, "learn": learn}));
    let d = r.reconcile();
    assert!(d.is_empty(), "{d:#?}");
    r.run(Command::Tools(TCmd::Perform));
    r.finish("launcher-w8.mmpz", &json!(ev));
}
