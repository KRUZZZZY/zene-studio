//! W2, the arrangement complete, headless against the in-process fake engine (which copies the real
//! engine's shapes and refusals, measured): clip edits from the Clip menu, its keys and the panel's
//! typed fields; track commands; markers, sections, locations and saved selections; the time range
//! and its operations; the tempo map and time signature; automation lanes and points; the tools,
//! rubber band, Ctrl+drag copy, left-edge trim and knife; zoom history and clip stepping; another
//! client's edits; one engine undo step per edit and the engine's reasons for refusals. The
//! real-engine version is `real_arrange_w2_tests.rs`.

use rune::{Key, Mods};
use serde_json::json;

use crate::arrange_cmd::{ArrCmd, Tool};
use crate::arrange_model::ArrOp;
use crate::arrange_tests::unix::{Rig, arrangement};
use crate::command::Command;
use crate::model::*;
use crate::state::*;

fn ready() -> Rig {
    let mut r = Rig::new(arrangement());
    r.settle();
    r
}

fn arr(r: &mut Rig, c: ArrCmd) {
    r.run(Command::Arr(c));
    r.settle();
}

fn text_key(r: &mut Rig, s: &str) {
    for ch in s.chars() {
        r.rt.key(rune::KeyEvent { key: Key::Text(ch.to_string()), mods: Mods::default() });
    }
    r.frames(2);
}

fn type_into(r: &mut Rig, key: &str, text: &str) {
    let k = key.to_string();
    r.rt.update(move |_, tx| tx.focus(k, true));
    r.frames(1);
    r.ctrl('a', false);
    text_key(r, text);
    r.key(Key::Enter, Mods::default());
    r.settle();
}

/// Activate a control from the keyboard: focus it, press Space (a button's press).
fn press(r: &mut Rig, key: &str) {
    let k = key.to_string();
    r.rt.update(move |_, tx| tx.focus(k, true));
    r.frames(1);
    r.key(Key::Text(" ".into()), Mods::default());
    r.settle();
}

fn view(r: &mut Rig) -> crate::arrange_model::ArrangeView {
    r.rt.state.engine.arrange().cloned().unwrap()
}

fn seek(r: &mut Rig, t: i64) {
    r.run(Command::Seek(t));
    r.settle();
}

#[test]
fn clip_menu_edits_are_the_engines_one_undo_step_each() {
    let mut r = ready();
    let riff = r.clip_at("Keys", 0);
    r.run(Command::SelectClip(riff.id, false));
    seek(&mut r, TPB);
    // H: trim the head to the play head; J: the tail. Each one clip.trim, applied from its report.
    let lists = r.link().store.stats.clip_list_reads;
    r.key(Key::Text("h".into()), Mods::default());
    r.settle();
    assert_eq!(r.rt.state.project.clip(riff.id).map(|c| (c.start, c.len)), Some((TPB, BAR - TPB)));
    seek(&mut r, 3 * TPB);
    r.key(Key::Text("j".into()), Mods::default());
    r.settle();
    assert_eq!(r.rt.state.project.clip(riff.id).map(|c| (c.start, c.len)), Some((TPB, 2 * TPB)));
    assert_eq!(r.fe.count("clip.trim"), 2);
    // Ctrl+R repeats the clip right after itself (clip.repeat): a new clip, from the report.
    r.ctrl('r', false);
    r.settle();
    assert!(r.rt.state.project.clips.iter().any(|c| c.track == riff.track && c.start == 3 * TPB && c.len == 2 * TPB), "{:?}", r.rt.state.project.clips);
    assert_eq!(r.link().store.stats.clip_list_reads, lists, "reports applied, no clip list reread");
    // Transpose and time scale from the menu.
    r.run(Command::SelectClip(riff.id, false));
    arr(&mut r, ArrCmd::Transpose(1));
    assert_eq!(view(&mut r).clips.get(&format!("clip-{}", riff.id)).map(|f| f.transpose), Some(1));
    arr(&mut r, ArrCmd::TimeScale(2.0));
    assert_eq!(r.rt.state.project.clip(riff.id).map(|c| c.len), Some(4 * TPB));
    assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
    assert_eq!(r.rt.state.undo.len(), 5, "five UI steps");
    // One Undo per step, through the engine's journal.
    r.ctrl('z', false);
    r.settle();
    assert_eq!(r.rt.state.project.clip(riff.id).map(|c| c.len), Some(2 * TPB), "the time scale undone");
    r.ctrl('z', false);
    r.settle();
    assert_eq!(view(&mut r).clips.get(&format!("clip-{}", riff.id)).map(|f| f.transpose), Some(0), "the transpose undone, the clip's facts read again");
    assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
}

#[test]
fn fades_are_typed_with_the_engines_shapes_and_a_refusal_keeps_the_text() {
    let mut r = ready();
    let a = r.clip_at("A", 0);
    r.run(Command::SelectClip(a.id, false));
    arr(&mut r, ArrCmd::ShowPanel);
    r.settle();
    let v = view(&mut r);
    assert_eq!(v.enums.fade_shapes, ["linear", "exponential", "logarithmic", "s_curve", "equal_power"], "the shapes come from the engine's schema");
    press(&mut r, "chip-fade-s_curve");
    type_into(&mut r, "arr-fade-in", "0.5");
    let f = view(&mut r).clips.get(&format!("clip-{}", a.id)).cloned().unwrap();
    assert_eq!((f.fade_in, f.fade_in_shape.as_str()), (TPB / 2, "s_curve"), "{} {:?}", r.rt.state.status, r.fe.requests().iter().filter(|q| q["cmd"] == "clip.set_fade").collect::<Vec<_>>());
    // Longer than the clip with the fade-in: the engine refuses, says why, nothing changes.
    type_into(&mut r, "arr-fade-out", "4");
    assert!(r.rt.state.status.contains("do not fit"), "{} {:?}", r.rt.state.status, r.fe.project().tracks.iter().map(|t| t.name.clone()).collect::<Vec<_>>());
    assert_eq!(view(&mut r).clips.get(&format!("clip-{}", a.id)).map(|f| f.fade_out), Some(0));
    // Not a number: refused before anything is sent, the text kept.
    let sent = r.fe.count("clip.set_fade");
    type_into(&mut r, "arr-fade-out", "lots");
    assert_eq!(r.fe.count("clip.set_fade"), sent);
    assert_eq!(r.rt.state.arr.fade_out_edit.text, "lots");
    assert!(crate::a11y_tests::violations(&r.rt, "arrangement panel").is_empty(), "{:?}", crate::a11y_tests::violations(&r.rt, "arrangement panel"));
}

#[test]
fn a_locked_clip_refuses_a_move_with_the_engines_reason() {
    let mut r = ready();
    let a = r.clip_at("A", 0);
    r.run(Command::SelectClip(a.id, false));
    r.ctrl('l', false);
    r.settle();
    assert_eq!(view(&mut r).clips.get(&format!("clip-{}", a.id)).and_then(|f| f.locked), Some(true));
    r.run(Command::NudgeSelection(1));
    r.settle();
    assert_eq!(r.rt.state.project.clip(a.id).map(|c| c.start), Some(0), "reverted");
    assert!(r.rt.state.status.contains("locked against editing"), "{}", r.rt.state.status);
}

#[test]
fn track_commands_add_colour_hide_fold_move_and_remove() {
    let mut r = ready();
    arr(&mut r, ArrCmd::AddTrack("folder"));
    let folder = r.track("Folder").id;
    let b = r.track("B").id;
    r.run(Command::SelectTrack(b));
    arr(&mut r, ArrCmd::NextColor);
    assert_eq!(r.track("B").color, (r.rt.state.project.track(b).unwrap().color), "a colour");
    assert_eq!(r.fe.requests().iter().rfind(|q| q["cmd"] == "track.set_color").unwrap()["args"]["color"].as_str().map(|c| c.starts_with('#')), Some(true));
    // Into the folder below? The folder is after B: move it up first, then B goes in and the folder folds.
    r.run(Command::SelectTrack(folder));
    let lanes = |r: &Rig| r.rt.state.project.lanes().map(|t| t.name.clone()).collect::<Vec<_>>();
    while lanes(&r).iter().position(|n| n == "Folder") > lanes(&r).iter().position(|n| n == "B") {
        arr(&mut r, ArrCmd::MoveTrack(-1));
    }
    r.run(Command::SelectTrack(b));
    arr(&mut r, ArrCmd::IntoFolder);
    r.run(Command::SelectTrack(folder));
    arr(&mut r, ArrCmd::Collapse);
    assert!(!lanes(&r).contains(&"B".to_string()), "B is folded away: {:?}", lanes(&r));
    assert!(r.rt.state.project.track(b).is_some(), "it is still in the project (and plays)");
    arr(&mut r, ArrCmd::Collapse);
    assert!(lanes(&r).contains(&"B".to_string()));
    // Hide and show.
    r.run(Command::SelectTrack(b));
    arr(&mut r, ArrCmd::HideTrack);
    assert!(!lanes(&r).contains(&"B".to_string()));
    arr(&mut r, ArrCmd::ShowAll);
    assert!(lanes(&r).contains(&"B".to_string()));
    // Remove, then one Undo brings it back.
    r.run(Command::SelectTrack(b));
    arr(&mut r, ArrCmd::RemoveTrack);
    // Its mixer channel stays (now a strip of its own, as in the engine); the lane is gone.
    assert!(!lanes(&r).contains(&"B".to_string()), "{}", r.rt.state.status);
    r.ctrl('z', false);
    r.settle();
    assert!(lanes(&r).contains(&"B".to_string()));
    assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
}

#[test]
fn markers_locations_sections_and_selections_from_keys_and_the_panel() {
    let mut r = ready();
    arr(&mut r, ArrCmd::ShowPanel);
    type_into(&mut r, "arr-name", "Verse");
    seek(&mut r, BAR);
    r.key(Key::Text("u".into()), Mods::default());
    r.settle();
    seek(&mut r, 3 * BAR);
    type_into(&mut r, "arr-name", "Chorus");
    r.key(Key::Text("u".into()), Mods::default());
    r.settle();
    let v = view(&mut r);
    assert_eq!(v.markers.iter().map(|m| (m.name.as_str(), m.tick)).collect::<Vec<_>>(), [("Verse", BAR), ("Chorus", 3 * BAR)]);
    // ; and ' jump (the engine's marker.jump moves the play head).
    r.key(Key::Text(";".into()), Mods::default());
    r.settle();
    assert_eq!(r.fe.position() as i64 * 10, BAR);
    r.key(Key::Text("'".into()), Mods::default());
    r.settle();
    assert_eq!(r.fe.position() as i64 * 10, 3 * BAR);
    // Undo removes the last marker (one step each).
    r.ctrl('z', false);
    r.settle();
    assert_eq!(view(&mut r).markers.len(), 1);
    // A location, recalled.
    seek(&mut r, 2 * BAR);
    type_into(&mut r, "arr-name", "Bridge");
    arr(&mut r, ArrCmd::SaveLocation);
    seek(&mut r, 0);
    r.run(Command::Arr(ArrCmd::Op(ArrOp::LocationRecall { name: "Bridge".into() })));
    r.settle();
    assert_eq!(r.fe.position() as i64 * 10, 2 * BAR);
    // A section from the range; a saved selection brought back.
    arr(&mut r, ArrCmd::RangeFromLoop);
    arr(&mut r, ArrCmd::SectionFromRange);
    assert_eq!(view(&mut r).sections.len(), 1);
    let (a, b) = (r.clip_at("A", 0).id, r.clip_at("A", BAR).id);
    r.run(Command::SelectClip(a, false));
    r.run(Command::SelectClip(b, true));
    arr(&mut r, ArrCmd::SaveSelection);
    r.run(Command::Deselect);
    r.run(Command::Arr(ArrCmd::Op(ArrOp::SelectionApply { name: "Bridge".into() })));
    r.settle();
    r.frames(2);
    assert_eq!(r.rt.state.sel.clips().len(), 2, "{:?}", r.rt.state.status);
    // Another client's marker shows.
    r.fe.apply("marker.add", json!({"tick": 96, "name": "Theirs"})).unwrap();
    r.settle();
    assert!(view(&mut r).markers.iter().any(|m| m.name == "Theirs"));
}

#[test]
fn the_range_tool_and_range_operations() {
    let mut r = ready();
    r.key(Key::Text("4".into()), Mods::default());
    assert_eq!(r.rt.state.arr.tool, Tool::Range);
    // The range over track A, bar 2 (the drag itself is `a_range_drag_and_a_rubber_band_select_what_they_cross`).
    r.rt.update(move |s, _| s.arr.range = Some(crate::arrange_model::Range { start: BAR, end: 2 * BAR, tracks: vec![s.project.tracks.iter().find(|t| t.name == "A").unwrap().id] }));
    // Delete Time (Ctrl+Shift+X): bar 2 goes, bar 3 moves left.
    let c = r.clip_at("A", 2 * BAR).id;
    r.ctrl('x', true);
    r.settle();
    assert_eq!(r.rt.state.project.clip(c).map(|c| c.start), Some(BAR));
    assert_eq!(r.fe.requests().iter().filter(|q| q["cmd"] == "range.set").count(), 1, "range.set before the operation");
    // Insert Time puts it back where it was.
    r.ctrl('i', true);
    r.settle();
    assert_eq!(r.rt.state.project.clip(c).map(|c| c.start), Some(2 * BAR));
    assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
    // No range: refused with a sentence, nothing sent.
    arr(&mut r, ArrCmd::ClearRange);
    let n = r.fe.count("range.crop");
    r.ctrl('c', true);
    assert_eq!(r.fe.count("range.crop"), n);
    assert!(r.rt.state.status.contains("Set a range first"));
}

#[test]
fn a_range_drag_and_a_rubber_band_select_what_they_cross() {
    let mut r = ready();
    let (a0, a1, b0) = (r.clip_at("A", 0).id, r.clip_at("A", BAR).id, r.clip_at("Keys", 0).id);
    // A band on the empty part of the lanes after bar 4, dragged back over A's first two clips.
    let rect = r.rt.state.lanes_rect;
    let th = r.rt.state.track_height();
    let x_end = rect[0] + r.rt.state.tick_to_x((BAR + TPB) as f64);
    let start = (rect[0] + r.rt.state.tick_to_x((3 * BAR + TPB) as f64), rect[1] + th * 0.5);
    r.drag(start, (x_end - start.0, 2.0), false);
    r.settle();
    let sel = r.rt.state.sel.clips().to_vec();
    assert!(sel.contains(&a1) && !sel.contains(&a0) && !sel.contains(&b0), "{sel:?}");
    // The range tool: a drag over two lanes sets the range over both tracks, on the grid.
    r.rt.update(|s, _| s.arr.tool = Tool::Range);
    let from = (rect[0] + r.rt.state.tick_to_x(BAR as f64) + 1.0, rect[1] + th * 1.5);
    r.drag(from, (BAR as f32 * r.ppt(), th), false);
    let range = r.rt.state.arr.range.clone().expect("a range");
    assert_eq!((range.start, range.end, range.tracks.len()), (BAR, 2 * BAR, 2));
}

#[test]
fn ctrl_drag_copies_the_left_edge_trims_and_the_knife_splits() {
    let mut r = ready();
    let a = r.clip_at("A", 0);
    // Ctrl+drag one bar right... onto the next clip's place on bar 4 (empty): a copy, the original stays.
    let a2 = r.clip_at("A", 2 * BAR);
    let from = r.at(&format!("clip-{}", a2.id));
    r.rt.physical_input(rune::PhysicalInput::Modifiers(Mods { ctrl: true, cmd: !cfg!(target_os = "macos"), logo: cfg!(target_os = "macos"), ..Mods::default() }));
    r.rt.frame(1.0 / 60.0);
    r.drag(from, (BAR as f32 * r.ppt(), 0.0), false);
    r.rt.physical_input(rune::PhysicalInput::Modifiers(Mods::default()));
    r.settle();
    assert_eq!(r.rt.state.project.clip(a2.id).map(|c| c.start), Some(2 * BAR), "the original stays");
    assert!(r.rt.state.project.clips.iter().any(|c| c.track == a2.track && c.start == 3 * BAR), "a copy on bar 4");
    assert_eq!(r.fe.count("clip.move"), 0);
    // The left edge: one clip.trim at the drag's end.
    let (gx, gy) = r.at(&format!("clip-start-{}", a.id));
    r.drag((gx, gy), (TPB as f32 * r.ppt(), 0.0), false);
    r.settle();
    assert_eq!(r.fe.count("clip.trim"), 1);
    assert_eq!(r.rt.state.project.clip(a.id).map(|c| (c.start, c.end())), Some((TPB, BAR)));
    // The knife: a click inside the clip splits it there.
    r.key(Key::Text("3".into()), Mods::default());
    let (cx, cy) = r.at(&format!("clip-{}", a.id));
    let _ = cx;
    let rect = r.rt.state.lanes_rect;
    let x = rect[0] + r.rt.state.tick_to_x((2 * TPB) as f64) + 1.0;
    r.drag((x, cy), (0.0, 0.0), false);
    r.settle();
    assert_eq!(r.fe.count("clip.split"), 1);
    assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
}

#[test]
fn tempo_map_and_time_signature_are_typed_and_checked() {
    let mut r = ready();
    arr(&mut r, ArrCmd::ShowPanel);
    type_into(&mut r, "arr-sig", "6/8");
    assert_eq!(view(&mut r).sig, Some((6, 8)));
    let sent = r.fe.count("project.settings");
    type_into(&mut r, "arr-sig", "5/7");
    assert_eq!(r.fe.count("project.settings"), sent, "refused before sending");
    assert!(r.rt.state.status.contains("not a time signature the engine takes"), "{}", r.rt.state.status);
    seek(&mut r, 2 * BAR);
    type_into(&mut r, "arr-tempo-add", "140 3/4");
    let tm = view(&mut r).tempo;
    assert_eq!((tm.active, tm.events.len(), tm.events[0].bpm, tm.events[0].sig, tm.events[0].tick), (true, 1, Some(140), Some((3, 4)), 2 * BAR));
    type_into(&mut r, "arr-tempo-add", "120.5");
    assert!(r.rt.state.status.contains("whole tempo"), "{}", r.rt.state.status);
    press(&mut r, "arr-map-active");
    r.settle();
    assert!(!view(&mut r).tempo.active);
    press(&mut r, &format!("arr-rmtempo-{}", 2 * BAR));
    r.settle();
    assert!(view(&mut r).tempo.events.is_empty());
    r.ctrl('z', false);
    r.settle();
    assert_eq!(view(&mut r).tempo.events.len(), 1, "one Undo puts the event back");
}

#[test]
fn automation_lanes_points_and_modes_of_the_selected_track() {
    let mut r = ready();
    let keys = r.track("Keys").id;
    r.run(Command::SelectTrack(keys));
    arr(&mut r, ArrCmd::ShowPanel);
    r.settle();
    assert!(view(&mut r).automation.as_ref().is_some_and(|a| a.1.len() == 2), "{:?}", view(&mut r).automation);
    press(&mut r, "chip-param-inst-0");
    r.settle();
    press(&mut r, "arr-lane-add");
    r.settle();
    type_into(&mut r, "arr-point", "2.1 150");
    let pts = |r: &mut Rig| view(r).automation.unwrap().1.into_iter().find(|p| p.id == "inst/0").unwrap().points;
    assert_eq!(pts(&mut r), [(0, 33.0), (BAR, 150.0)]);
    // Out of the parameter's range: refused before sending, with the range.
    type_into(&mut r, "arr-point", "3.1 900");
    assert!(r.rt.state.status.contains("0..200"), "{}", r.rt.state.status);
    press(&mut r, "chip-mode-latch");
    r.settle();
    assert_eq!(view(&mut r).automation.unwrap().1[0].mode, "latch");
    assert_eq!(r.rt.state.undo.len(), 2, "the mode is runtime state: no undo step");
    press(&mut r, &format!("arr-rmpt-{}", BAR));
    r.settle();
    assert_eq!(pts(&mut r), [(0, 33.0)]);
}

#[test]
fn zoom_history_and_clip_stepping() {
    let mut r = ready();
    let z0 = r.rt.state.ppb;
    r.run(Command::SelectClip(r.clip_at("A", 0).id, false));
    arr(&mut r, ArrCmd::ZoomSelection);
    let z1 = r.rt.state.ppb;
    assert!(z1 > z0);
    r.ctrl('[', false);
    assert_eq!(r.rt.state.ppb, z0, "back");
    r.ctrl(']', false);
    assert_eq!(r.rt.state.ppb, z1, "forward");
    arr(&mut r, ArrCmd::ZoomToggle);
    assert_eq!(r.rt.state.ppb, z0, "toggle swaps with the zoom last left");
    r.key(Key::Text("w".into()), Mods::default());
    assert_eq!(r.rt.state.sel.clips(), [r.clip_at("A", BAR).id]);
    r.key(Key::Text("y".into()), Mods::default());
    assert_eq!(r.rt.state.sel.clips(), [r.clip_at("A", 0).id]);
}

#[test]
fn links_formants_record_into_clip_and_range_fade() {
    let mut r = ready();
    let (a0, a1) = (r.clip_at("A", 0).id, r.clip_at("A", BAR).id);
    r.run(Command::SelectClip(a0, false));
    r.run(Command::SelectClip(a1, true));
    arr(&mut r, ArrCmd::Link);
    let q = r.fe.requests().into_iter().rfind(|q| q["cmd"] == "clip.link_create").unwrap();
    assert_eq!((q["args"]["clip"].clone(), q["args"]["clips"].clone()), (json!(format!("clip-{a0}")), json!([format!("clip-{a1}")])));
    r.run(Command::SelectClip(a1, false));
    arr(&mut r, ArrCmd::Unlink);
    arr(&mut r, ArrCmd::Unlink);
    assert!(r.rt.state.status.contains("not linked"), "the engine's refusal: {}", r.rt.state.status);
    arr(&mut r, ArrCmd::Formants(true));
    arr(&mut r, ArrCmd::RecordInto(true));
    assert_eq!(r.fe.count("clip.set_formant") + r.fe.count("clip.set_record"), 2);
    arr(&mut r, ArrCmd::RangeFromLoop);
    let n = r.rt.state.undo.len();
    arr(&mut r, ArrCmd::RangeOp("fade"));
    assert_eq!(r.fe.count("range.fade"), 1);
    assert_eq!(r.rt.state.undo.len(), n + 1, "one step");
}
