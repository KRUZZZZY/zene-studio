//! W8: the piano roll's drawn controller lane and keyboard step input, headless against the fake
//! engine (which copies the real engine's `clip.controllers_*`, `note.pitch_curve_*`,
//! `note.expression_stream_*` and `note.step_input`, measured). Every edit through the UI's own
//! input: a click on the lane, a point dragged, a focused point's keys, the step-input keys. The
//! real-engine version is `real_ctl_lane_tests.rs`.

use rune::{Key, Mods};

use crate::arrange_tests::on_engine::{Rig, arrangement};
use crate::command::Command;
use crate::ctl_lane::Ctl;
use crate::model::*;
use crate::tools::ToolKey;
use crate::tools_ui::TCmd;

fn open(r: &mut Rig) -> ClipId {
    let clip = r.clip_at("Keys", 0).id;
    r.run(Command::OpenPianoRoll(clip));
    r.settle();
    clip
}

fn rect(r: &Rig, key: &str) -> [f32; 4] {
    r.rt.presented(key).unwrap_or_else(|| panic!("no element {key}")).0
}

fn focus(r: &mut Rig, key: &str) {
    let k = key.to_string();
    r.rt.update(move |_, tx| tx.focus(k, true));
    r.frames(1);
}

fn cc1(r: &mut Rig, clip: ClipId) -> Vec<(i64, i64)> {
    let v = r.rt.state.engine.tools().and_then(|v| v.get(&ToolKey::Controllers(clip)).cloned()).unwrap_or_default();
    v["lanes"].as_array().into_iter().flatten().filter(|l| l["lane"] == "cc:1").flat_map(|l| l["points"].as_array().cloned().unwrap_or_default()).map(|p| (p["tick"].as_i64().unwrap(), p["value"].as_i64().unwrap())).collect()
}

#[test]
fn a_cc_lane_is_drawn_and_edited_by_click_drag_and_keys() {
    let mut r = Rig::new(arrangement());
    r.settle();
    let clip = open(&mut r);
    r.run(Command::Tools(TCmd::CtlLane(Some(Ctl::Cc(1)))));
    r.settle();
    let g = rect(&r, "ctl-lane");
    // A click at beat 2, at the lane's top: CC1 127 there (one clip.controllers_set).
    let x = g[0] + r.rt.state.pr_tick_to_x(TPB as f64);
    r.drag((x, g[1] + 4.0), (0.0, 0.0), false);
    r.settle();
    assert_eq!(cc1(&mut r, clip), [(48, 127)], "{}", r.rt.state.status);
    r.drag((g[0] + r.rt.state.pr_tick_to_x(0.0) + 1.0, g[1] + g[3] - 4.0), (0.0, 0.0), false);
    r.settle();
    assert_eq!(cc1(&mut r, clip), [(0, 0), (48, 127)]);
    let steps = r.rt.state.undo.len();
    // Drag the second point half down: ONE controllers_set, one undo step.
    let sent = r.fe.count("clip.controllers_set");
    let from = r.at("ctl-pt-1");
    r.drag(from, (0.0, (g[3] - 8.0) / 2.0), false);
    r.settle();
    assert_eq!(r.fe.count("clip.controllers_set"), sent + 1);
    let v = cc1(&mut r, clip)[1].1;
    assert!((60..=67).contains(&v), "about half of 127: {v}");
    assert_eq!(r.rt.state.undo.len(), steps + 1, "{:?} {}", r.rt.state.undo.iter().map(|u| u.1).collect::<Vec<_>>(), r.rt.state.status);
    // Keys: Up adds a hundredth of the range; Delete removes the point.
    focus(&mut r, "ctl-pt-1");
    r.key(Key::Up, Mods::default());
    r.settle();
    assert_eq!(cc1(&mut r, clip)[1].1, v + 1);
    focus(&mut r, "ctl-pt-1");
    r.key(Key::Delete, Mods::default());
    r.settle();
    assert_eq!(cc1(&mut r, clip), [(0, 0)]);
    r.ctrl('z', false);
    r.settle();
    assert_eq!(cc1(&mut r, clip).len(), 2, "one Undo brings the point back");
    // A stroke across beats 1-3 draws a value at every grid step (one controllers_set); Alt erases.
    let sent = r.fe.count("clip.controllers_set");
    let (x0, x1) = (g[0] + r.rt.state.pr_tick_to_x(0.0) + 1.0, g[0] + r.rt.state.pr_tick_to_x(2.0 * TPB as f64));
    // (Starting just above the point at the clip's start, so the press draws instead of moving it.)
    r.drag((x0, g[1] + g[3] - 16.0), (x1 - x0, -(g[3] - 20.0)), false);
    r.settle();
    assert_eq!(r.fe.count("clip.controllers_set"), sent + 1);
    let drawn = cc1(&mut r, clip);
    assert!(drawn.len() >= 3 && drawn.first().map(|p| p.0) == Some(0) && drawn.windows(2).all(|w| w[0].1 <= w[1].1), "a rising stroke: {drawn:?}");
    r.rt.physical_input(rune::PhysicalInput::Modifiers(Mods { alt: true, ..Mods::default() }));
    r.frames(1);
    r.drag((x0, g[1] + 10.0), (x1 - x0, 0.0), false);
    r.rt.physical_input(rune::PhysicalInput::Modifiers(Mods::default()));
    r.settle();
    assert!(cc1(&mut r, clip).iter().all(|p| p.0 > 96), "Alt-drag erased the stroke's span: {:?}", cc1(&mut r, clip));
    // The lane's header cycles to the next lane.
    focus(&mut r, "ctl-lane-head");
    r.key(Key::Text(" ".into()), Mods::default());
    r.settle();
    assert_eq!(r.rt.state.tools.ctl.kind, Some(Ctl::Cc(7)));
    let v = crate::a11y_tests::violations(&r.rt, "controller lane");
    assert!(v.is_empty(), "{v:?}");
}

#[test]
fn a_notes_pitch_curve_and_mpe_stream_are_drawn_lanes() {
    let mut r = Rig::new(arrangement());
    r.settle();
    let clip = open(&mut r);
    let note = r.rt.state.project.clip(clip).unwrap().notes()[0].id;
    r.run(Command::Tools(TCmd::CtlLane(Some(Ctl::PitchCurve))));
    r.settle();
    assert!(r.rt.state.engine.tools().is_some());
    r.run(Command::SelectNote(note, false));
    r.settle();
    let g = rect(&r, "ctl-lane");
    // A click a beat into the note at the top: +12 semitones there (the lane's range is +-12).
    r.drag((g[0] + r.rt.state.pr_tick_to_x(TPB as f64), g[1] + 4.0), (0.0, 0.0), false);
    r.settle();
    let q = r.fe.requests().into_iter().rfind(|q| q["cmd"] == "note.pitch_curve_set").unwrap_or_else(|| panic!("{}", r.rt.state.status));
    assert_eq!(q["args"]["points"], serde_json::json!([{"tick": 48, "semitones": 12.0}]));
    assert_eq!(q["args"]["note"], format!("note-{note}"));
    // MPE pressure of the same note.
    r.run(Command::Tools(TCmd::CtlLane(Some(Ctl::Expr("pressure")))));
    r.settle();
    let g = rect(&r, "ctl-lane");
    r.drag((g[0] + r.rt.state.pr_tick_to_x(0.0) + 1.0, g[1] + g[3] - 4.0), (0.0, 0.0), false);
    r.settle();
    let v = r.rt.state.engine.tools().and_then(|v| v.get(&ToolKey::ExprStream(clip, note)).cloned()).unwrap();
    assert_eq!(v["pressure"], serde_json::json!([{"tick": 0, "value": 0}]), "{v}");
    assert!(r.reconcile().is_empty());
}

#[test]
fn keyboard_step_input_enters_notes_at_the_cursor() {
    let mut r = Rig::new(arrangement());
    r.settle();
    let clip = open(&mut r);
    let before = r.rt.state.project.clip(clip).unwrap().notes().len();
    r.run(Command::Seek(0));
    r.run(Command::Tools(TCmd::StepInput));
    assert!(r.rt.state.tools.ctl.step);
    // Z is C3, X D3, Right a rest, Q C4: three notes on consecutive grid steps with a gap.
    for k in ["z", "x"] {
        r.key(Key::Text(k.into()), Mods::default());
        r.settle();
    }
    r.key(Key::Right, Mods::default());
    r.key(Key::Text("q".into()), Mods::default());
    r.settle();
    let notes = r.rt.state.project.clip(clip).unwrap().notes().to_vec();
    assert_eq!(notes.len(), before + 3, "{}", r.rt.state.status);
    let g = r.rt.state.grid(false).max(10);
    let added: Vec<(i64, u8)> = notes.iter().map(|n| (n.start, n.pitch)).collect();
    assert!(added.contains(&(3 * g, 60)) && added.contains(&(g, 50)) && added.contains(&(0, 48)), "{added:?}");
    assert_eq!(r.fe.count("note.step_input"), 3);
    // Escape leaves the mode; letters are shortcuts again.
    r.key(Key::Escape, Mods::default());
    assert!(!r.rt.state.tools.ctl.step);
    assert!(r.reconcile().is_empty());
}

#[test]
fn shift_click_selects_a_range_and_the_menu_key_opens_the_note_menu() {
    let mut r = Rig::new(arrangement());
    r.settle();
    let clip = open(&mut r);
    // A third note between the two (bar 1, beat 1.5, E-flat): inside the range of the other two.
    r.rt.update(|s, _| s.run(Command::AddNote { clip, start: TPB / 2, pitch: 62, len: TPB / 4, vel: 100 }));
    r.settle();
    let ns = r.rt.state.project.clip(clip).unwrap().notes().to_vec();
    let id = |p: u8| ns.iter().find(|n| n.pitch == p).unwrap().id;
    // Zoomed in so a press lands on the notes' bodies, not their edge grips.
    r.rt.update(|s, _| { s.pr_ppb = 220.0; s.pr_set_scroll(0.0); });
    r.frames(2);
    r.click(&format!("note-{}", id(60)), false);
    r.click(&format!("note-{}", id(64)), true);
    let mut sel = r.rt.state.sel_notes.clone();
    sel.sort();
    let mut want = vec![id(60), id(62), id(64)];
    want.sort();
    assert_eq!(sel, want, "the range from the lead note to the Shift-clicked one");
    // The Menu key (or Shift+F10) on a focused note: its context menu, the Notes menu on the selection
    // (a plain right-click still deletes, as in the Qt editor).
    focus(&mut r, &format!("note-{}", id(62)));
    r.key(Key::ContextMenu, Mods::default());
    assert_eq!(r.rt.state.menu, Some(crate::state::MenuId::Notes));
    assert_eq!(r.rt.state.project.clip(clip).unwrap().notes().len(), 3, "nothing deleted");
}
