//! The item lists of the automation lane, the controller lane, the comp and the XY pad (W16),
//! against the in-process fake engine: each list shows what its canvas shows, and each edit is the
//! canvas's own engine command and one undo step. The real-engine walk is `real_w16_tests.rs`.

use rune::{Key, Mods};
use serde_json::{Value, json};
use zene_link::fake::project::FProject;

use crate::arrange_tests::on_engine::{Rig, arrangement};
use crate::command::Command;
use crate::ctl_lane::Ctl;
use crate::item_list::Surface;
use crate::model::*;
use crate::tools_ui::TCmd;
use crate::w16::W16Cmd;

/// Show the list of `x` (asked again while it shows, the command would close it) and focus its grid.
fn show(r: &mut Rig, x: Surface) {
    let s = &r.rt.state;
    if !(s.show_dock && s.dock_tab == crate::state::DockTab::W16(crate::w16::Tab::Lists) && s.w16.list.surface == x) {
        r.run(Command::W16(W16Cmd::List(Some(x))));
    }
    r.settle();
    r.frames(3);
    let grid = format!("tbl-{}", x.id());
    r.rt.update(move |_, tx| tx.focus(grid, true));
    r.frames(2);
}
fn k(r: &mut Rig, key: Key) {
    r.key(key, Mods::default());
    r.settle();
    r.frames(2);
}
fn typed(r: &mut Rig, text: &str) {
    for ch in text.chars() {
        r.key(Key::Text(ch.to_string()), Mods::default());
    }
    k(r, Key::Enter);
}
fn cells(r: &Rig) -> Vec<Vec<String>> {
    crate::w16::list_table(&r.rt.state).unwrap_or_else(|e| panic!("no list: {e}")).rows.into_iter().map(|x| x.cells).collect()
}
fn status(r: &Rig) -> String {
    r.rt.state.w16.list.status.clone()
}
fn last(r: &Rig, cmd: &str) -> Value {
    r.fe.requests().into_iter().rfind(|q| q["cmd"] == cmd).unwrap_or_else(|| panic!("no {cmd} sent"))["args"].clone()
}
fn eid(r: &Rig, track: &str) -> String {
    format!("trk-{}", r.track(track).id)
}

#[test]
fn the_automation_list_moves_points_by_position_and_share_of_the_range() {
    let mut r = Rig::new(arrangement());
    r.settle();
    let keys = eid(&r, "Keys");
    r.fe.apply("automation.lane_add", json!({"track": keys, "parameter": "inst/0"})).unwrap();
    r.fe.apply("automation.add_point", json!({"track": keys, "parameter": "inst/0", "ticks": 192, "value": 100.0})).unwrap();
    r.settle();
    let id = r.track("Keys").id;
    r.run(Command::SelectTrack(id));
    r.rt.update(|s, _| s.arr.param = Some("inst/0".into()));
    show(&mut r, Surface::Automation);
    let l = r.rt.state.focus_lane().expect("the lane");
    assert_eq!((l.min, l.max), (0.0, 200.0), "the fake's Osc 1 volume");
    assert_eq!(cells(&r), [["1.1.000", "17 %", "33"], ["2.1.000", "50 %", "100"]], "position, share of the range, the stored value");
    // The second point to bar 3: one automation.move_point, one undo step.
    k(&mut r, Key::Down);
    let (d0, m0) = (r.fe.undo_depth(), r.fe.count("automation.move_point"));
    typed(&mut r, "3");
    assert_eq!(cells(&r)[1], ["3.1.000", "50 %", "100"], "{}", status(&r));
    assert_eq!((r.fe.count("automation.move_point") - m0, r.fe.undo_depth() - d0), (1, 1));
    // Its value to 75 % of the range, then one hundredth down.
    k(&mut r, Key::Right);
    typed(&mut r, "75 %");
    assert_eq!(cells(&r)[1][1..], ["75 %", "150"], "{}", status(&r));
    k(&mut r, Key::Text("-".into()));
    assert_eq!(cells(&r)[1][1..], ["74 %", "148"]);
    assert_eq!(last(&r, "automation.move_point")["new_value"], 148.0);
    // Refused here, with the reason, and nothing sent: outside the range, onto another point, the read-only column.
    let sent = r.fe.count("automation.move_point");
    typed(&mut r, "101");
    assert!(status(&r).contains("0 to 100"), "{}", status(&r));
    k(&mut r, Key::Left);
    typed(&mut r, "1");
    assert_eq!(status(&r), "Not done: an automation point already exists at that position");
    k(&mut r, Key::Insert);
    assert_eq!(r.fe.count("automation.move_point"), sent);
    assert!(r.rt.find("list-insert").is_none() && r.rt.find("list-delete").is_none(), "the Qt list has neither for automation points");
    r.run(Command::Undo);
    r.settle();
    assert_eq!(cells(&r)[1][1..], ["75 %", "150"], "Undo is the engine's");
}

#[test]
fn the_controller_list_rewrites_the_lane_in_one_command_an_edit() {
    let mut r = Rig::new(arrangement());
    r.settle();
    let clip = r.clip_at("Keys", 0).id;
    r.fe.apply("clip.controllers_set", json!({"clip": format!("clip-{clip}"), "lane": "cc:1", "points": [{"tick": 0, "value": 10}, {"tick": 48, "value": 100}]})).unwrap();
    r.run(Command::OpenPianoRoll(clip));
    r.settle();
    show(&mut r, Surface::Controller);
    assert!(crate::w16::list_table(&r.rt.state).unwrap_err().starts_with("No controller lane chosen"));
    r.run(Command::Tools(TCmd::CtlLane(Some(Ctl::Cc(1)))));
    show(&mut r, Surface::Controller);
    assert_eq!(cells(&r), [["1.1.000", "10"], ["1.2.000", "100"]]);
    let pts = |r: &Rig| last(r, "clip.controllers_set")["points"].as_array().unwrap().iter().map(|p| (p["tick"].as_i64().unwrap(), p["value"].as_i64().unwrap())).collect::<Vec<_>>();
    // A value typed: the whole lane in one clip.controllers_set, one undo step.
    k(&mut r, Key::Right);
    let (d0, c0) = (r.fe.undo_depth(), r.fe.count("clip.controllers_set"));
    typed(&mut r, "64");
    assert_eq!(pts(&r), [(0, 64), (48, 100)], "{}", status(&r));
    assert_eq!((r.fe.count("clip.controllers_set") - c0, r.fe.undo_depth() - d0), (1, 1));
    assert_eq!(cells(&r)[0], ["1.1.000", "64"]);
    typed(&mut r, "128");
    assert!(status(&r).contains("0 to 127"), "{}", status(&r));
    // Insert after the first point: a grid step later, at the line's value there; onto a point is refused.
    r.run(Command::SetSnap(Snap::Sixteenth));
    let grid = r.rt.state.snap.ticks() / 10;
    assert_eq!(grid, 12, "a sixteenth in engine ticks");
    k(&mut r, Key::Insert);
    assert_eq!(pts(&r), [(0, 64), (grid, 64 + ((100 - 64) as f64 * grid as f64 / 48.0).round() as i64), (48, 100)], "{}", status(&r));
    k(&mut r, Key::Left);
    typed(&mut r, "1.2");
    assert_eq!(status(&r), "Not done: a controller point already exists at that position");
    // The position stepped a grid step, then the two first points removed together: one command.
    k(&mut r, Key::Down);
    k(&mut r, Key::Text("+".into()));
    assert_eq!(pts(&r)[1].0, 2 * grid, "{}", status(&r));
    r.key(Key::Up, Mods { shift: true, ..Mods::default() });
    r.settle();
    let c0 = r.fe.count("clip.controllers_set");
    k(&mut r, Key::Delete);
    assert_eq!((pts(&r), r.fe.count("clip.controllers_set") - c0), (vec![(48, 100)], 1));
    assert_eq!(cells(&r), [["1.2.000", "100"]]);
}

/// Vox with two one-bar takes on two lanes, the comp bar 1 from lane 1.
fn takes() -> FProject {
    let mut p = FProject::with_tracks(&[], 120);
    p.overlap = "free".into();
    let vox = p.edit("track.add", &json!({"type": "sample", "name": "Vox"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
    for lane in 0..2 {
        p.edit("clip.import_file", &json!({"path": "/fake/factory-samples/Kick Loop.wav", "track": vox, "position": 0})).unwrap();
        let c = p.clips.last().unwrap().id.clone();
        p.edit("comp.lane_add", &json!({"track": vox})).unwrap();
        p.edit("comp.assign", &json!({"clip": c, "lane": lane})).unwrap();
    }
    p.edit("comp.select", &json!({"track": vox, "begin": 0, "end": 192, "lane": 0})).unwrap();
    p.edit("comp.select", &json!({"track": vox, "begin": 96, "end": 192, "lane": 1})).unwrap();
    p.modified = false;
    p
}

#[test]
fn the_comp_list_edits_segments_with_comp_select() {
    let mut r = Rig::new(takes());
    r.settle();
    let vox = r.track("Vox").id;
    r.run(Command::SelectTrack(vox));
    show(&mut r, Surface::Comp);
    assert_eq!(cells(&r), [["1.1.000", "1.3.000", "1"], ["1.3.000", "2.1.000", "2"]], "the list reads the comp while it shows (no take panel open)");
    // The boundary moved to beat 2 from the first segment's end: the span goes to the neighbour's lane.
    k(&mut r, Key::Right);
    let (d0, c0) = (r.fe.undo_depth(), r.fe.count("comp.select"));
    typed(&mut r, "1.2");
    assert_eq!(last(&r, "comp.select"), json!({"track": format!("trk-{vox}"), "begin": 48, "end": 96, "lane": 1}));
    assert_eq!((r.fe.count("comp.select") - c0, r.fe.undo_depth() - d0), (1, 1));
    assert_eq!(cells(&r), [["1.1.000", "1.2.000", "1"], ["1.2.000", "2.1.000", "2"]], "{}", status(&r));
    // The lane typed and stepped; a lane the track has not is refused.
    k(&mut r, Key::Right);
    typed(&mut r, "3");
    assert!(status(&r).contains("1 to 2"), "{}", status(&r));
    k(&mut r, Key::Down);
    k(&mut r, Key::Text("-".into()));
    assert_eq!(cells(&r), [["1.1.000", "2.1.000", "1"]], "the second segment on lane 1 joins the first");
    // Insert splits the segment, its second half on the next lane; Delete gives it back.
    k(&mut r, Key::Insert);
    assert_eq!(cells(&r), [["1.1.000", "1.3.000", "1"], ["1.3.000", "2.1.000", "2"]], "{}", status(&r));
    k(&mut r, Key::Down);
    k(&mut r, Key::Delete);
    assert_eq!(cells(&r), [["1.1.000", "2.1.000", "1"]]);
    k(&mut r, Key::Delete);
    assert_eq!(status(&r), "Not done: the comp's only segment cannot go");
}

#[test]
fn the_xy_list_sets_each_axis_macro() {
    let mut r = Rig::new(FProject::with_tracks(&["Bass".to_string()], 120));
    r.settle();
    r.run(Command::SelectTrack(r.track("Bass").id));
    r.settle();
    let ch = crate::desk_ui::selected_channel(&r.rt.state).unwrap().1;
    show(&mut r, Surface::Xy);
    assert!(crate::w16::list_table(&r.rt.state).unwrap_err().contains("no macro"), "the rack is read for the list, and has no macro yet");
    for n in ["Cutoff", "Drive"] {
        r.fe.apply("rack.macro_add", json!({"channel": ch, "name": n})).unwrap();
    }
    r.settle();
    r.frames(3);
    show(&mut r, Surface::Xy);
    assert_eq!(cells(&r), [["X (left-right)", "Cutoff", "0 %"], ["Y (up-down)", "Drive", "0 %"]]);
    k(&mut r, Key::Down);
    k(&mut r, Key::End);
    let (d0, c0) = (r.fe.undo_depth(), r.fe.count("rack.macro_set"));
    typed(&mut r, "40 %");
    let q = last(&r, "rack.macro_set");
    assert_eq!((q["channel"].as_str(), q["value"].as_f64()), (Some(ch.as_str()), Some(0.4)), "{q}");
    assert_eq!((r.fe.count("rack.macro_set") - c0, r.fe.undo_depth() - d0), (1, 1));
    assert_eq!(cells(&r)[1][2], "40 %");
    k(&mut r, Key::Text("+".into()));
    assert_eq!(cells(&r)[1][2], "41 %");
    typed(&mut r, "140");
    assert!(status(&r).contains("0 to 100"), "{}", status(&r));
    k(&mut r, Key::Up);
    k(&mut r, Key::Text("-".into()));
    assert_eq!(status(&r), "Not done: a macro runs 0 to 100 %");
}

// ---- the project notes (`notes.rs`) ---------------------------------------------------------------

fn press(r: &mut Rig, key: &str) {
    assert!(r.rt.find(key).is_some(), "no control {key}");
    let k = key.to_string();
    r.rt.update(move |_, tx| tx.focus(k, true));
    r.frames(1);
    r.key(Key::Text(" ".into()), Mods::default());
    r.settle();
    r.frames(3);
}
fn notes_text(r: &Rig) -> String {
    r.rt.state.w16.notes.text.text.clone()
}
fn type_notes(r: &mut Rig, text: &str) {
    let t = text.to_string();
    r.rt.update(move |s, _| s.w16.notes.text = rune::TextEdit::new(&t));
    r.frames(2);
}

#[test]
fn project_notes_are_read_typed_saved_as_one_undo_step_and_follow_the_engine() {
    let mut r = Rig::new(arrangement());
    r.settle();
    let open = crate::command::action("file.project_notes").expect("File > Project Notes");
    assert_eq!(open.menu, crate::state::MenuId::File);
    r.run(open.command.clone());
    r.settle();
    r.frames(3);
    assert_eq!(r.rt.state.dock_tab, crate::state::DockTab::W16(crate::w16::Tab::Notes));
    assert_eq!(crate::notes::side_text(&r.rt.state), "Project notes: none yet");
    assert_eq!(r.fe.count("project.notes_get"), 1, "read once when the panel opens, not every frame");
    // Typed into the editor (the keyboard), then Save: one project.notes_set, one undo step.
    r.rt.update(|_, tx| tx.focus("notes-text", true));
    r.frames(2);
    for ch in "Mix".chars() {
        r.key(Key::Text(ch.to_string()), Mods::default());
    }
    assert_eq!(notes_text(&r), "Mix");
    assert!(crate::notes::dirty(&r.rt.state));
    type_notes(&mut r, "Mix & master\nby <Friday>");
    let (d0, m0) = (r.fe.undo_depth(), r.fe.modified());
    press(&mut r, "notes-save");
    assert_eq!(last(&r, "project.notes_set"), json!({"text": "Mix & master\nby <Friday>"}));
    assert_eq!(r.fe.project().w16.notes_html, "<p>Mix &amp; master<br/>by &lt;Friday&gt;</p>");
    assert_eq!((r.fe.undo_depth() - d0, m0, r.fe.modified()), (1, false, true), "one undo step; the project is modified");
    assert!(!crate::notes::dirty(&r.rt.state), "the editor is as the engine holds the notes");
    // Save again: nothing changed, so nothing is sent (a no-change set upsets the real engine's journal).
    let sent = r.fe.count("project.notes_set");
    press(&mut r, "notes-save");
    assert_eq!(r.fe.count("project.notes_set"), sent);
    assert!(r.rt.state.w16.notes.said.starts_with("Nothing to save"), "{}", r.rt.state.w16.notes.said);
    // Undo is the engine's, named; the editor follows.
    let h = r.rt.state.engine.history().expect("the engine's history");
    assert!(h.can_undo && h.undo_label.as_deref().is_some_and(|l| l == "Project: Notes Set"), "Undo names the step as the command surface titles it: {h:?}");
    r.run(Command::Undo);
    r.settle();
    r.frames(3);
    assert_eq!((r.fe.project().w16.notes_html.as_str(), notes_text(&r).as_str()), ("", ""));
    // Notes with formatting from another client: shown as plain text, said, and Save asks before replacing it.
    r.fe.apply("project.notes_set", json!({"html": "<p><i>Draft</i></p>"})).unwrap();
    r.settle();
    r.frames(3);
    assert_eq!(notes_text(&r), "Draft");
    // (An editor filled from formatted notes is not unsaved typing: it keeps following.)
    r.fe.apply("project.notes_set", json!({"html": "<p><b>Bold</b> plan</p>"})).unwrap();
    r.settle();
    r.frames(3);
    assert_eq!(notes_text(&r), "Bold plan", "the editor follows another client's edit");
    let status = |r: &Rig| r.rt.elements().iter().find(|e| e.key.as_deref() == Some("notes-status")).and_then(|e| e.label.clone()).unwrap_or_default();
    press(&mut r, "notes-save");
    assert!(r.rt.state.w16.notes.said.contains("formatting is kept"), "unchanged text is not sent: {}", r.rt.state.w16.notes.said);
    type_notes(&mut r, "Bold plan, revised");
    let sent = r.fe.count("project.notes_set");
    press(&mut r, "notes-save");
    assert!(r.rt.state.w16.notes.asking && r.fe.count("project.notes_set") == sent, "asked first: {}", status(&r));
    assert!(r.rt.find("notes-save").is_none(), "the question replaces Save");
    press(&mut r, "notes-save-sure");
    assert_eq!(r.fe.project().w16.notes_html, "<p>Bold plan, revised</p>");
    // Unsaved typing is not overwritten by another client's edit; Revert takes the engine's notes.
    type_notes(&mut r, "mine, unsaved");
    r.fe.apply("project.notes_set", json!({"text": "theirs"})).unwrap();
    r.settle();
    r.frames(3);
    assert_eq!(notes_text(&r), "mine, unsaved");
    press(&mut r, "notes-revert");
    assert_eq!(notes_text(&r), "theirs");
    // Longer than the engine keeps (524,288 bytes): refused here with the reason, nothing sent.
    type_notes(&mut r, &"x".repeat(crate::notes::MAX_BYTES + 1));
    let sent = r.fe.count("project.notes_set");
    press(&mut r, "notes-save");
    assert!(r.rt.state.w16.notes.said.starts_with("Not saved: the notes are 524289 bytes"), "{}", &r.rt.state.w16.notes.said[..60]);
    assert_eq!(r.fe.count("project.notes_set"), sent);
    let v = crate::a11y_tests::violations(&r.rt, "the notes panel");
    assert!(v.is_empty(), "{v:#?}");
}
