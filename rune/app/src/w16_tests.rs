//! The item lists (wave 4, W16). On the demo app (every platform): the list opens from the Window
//! menu and its chord, is a named grid, and edits clips and notes from the keyboard. Against the
//! in-process fake engine (unix): every cell edit, Insert and Delete is the canvas's own engine
//! command and one undo step, and the selection follows both ways. The real-engine walk is
//! `real_w16_tests.rs`.

use rune::{Key, KeyEvent, Mods, Runtime};

use crate::command::Command;
use crate::item_list::Surface;
use crate::model::*;
use crate::state::*;
use crate::w16::{Tab, W16Cmd};

fn frames(rt: &mut Runtime<App>, n: usize) {
    for _ in 0..n {
        rt.frame(1.0 / 60.0);
    }
}

fn demo() -> Runtime<App> {
    let mut rt = crate::a11y_tests::demo((1366.0, 768.0), 1.0);
    frames(&mut rt, 2);
    rt
}

fn key(rt: &mut Runtime<App>, k: Key) {
    rt.key(KeyEvent { key: k, mods: Mods::default() });
    frames(rt, 3);
}

fn typed(rt: &mut Runtime<App>, text: &str) {
    for ch in text.chars() {
        key(rt, Key::Text(ch.to_string()));
    }
}

fn list(rt: &mut Runtime<App>, x: Surface) {
    rt.update(move |s, _| s.run(Command::W16(W16Cmd::List(Some(x)))));
    frames(rt, 3);
    let grid = format!("tbl-{}", x.id());
    rt.update(move |_, tx| tx.focus(grid, true));
    frames(rt, 2);
}

fn status(rt: &Runtime<App>) -> String {
    rt.state.w16.list.status.clone()
}

/// The table's rows as the list shows them.
fn rows(rt: &Runtime<App>) -> Vec<crate::table::Row> {
    crate::w16::list_table(&rt.state).map(|t| t.rows).unwrap_or_default()
}

#[test]
fn the_item_list_opens_from_the_window_menu_and_its_chord_and_is_a_named_grid() {
    let mut rt = demo();
    let a = crate::command::action("window.item_list").expect("Window > Item List");
    assert_eq!(a.menu, MenuId::Window);
    assert!(a.chord.is_some(), "a shortcut, shown in the menu");
    for id in ["window.item_list_clips", "window.item_list_notes"] {
        assert_eq!(crate::command::action(id).map(|a| a.menu), Some(MenuId::Window), "{id}");
    }
    // The chord opens the list of the canvas in use (the arrangement) and, pressed again, closes it.
    let mac = cfg!(target_os = "macos");
    let chord = KeyEvent { key: Key::Command('b'), mods: Mods { cmd: true, ctrl: !mac, logo: mac, shift: true, ..Mods::default() } };
    rt.key(chord.clone());
    frames(&mut rt, 3);
    assert!(rt.state.show_dock && rt.state.dock_tab == DockTab::W16(Tab::Lists));
    assert_eq!(rt.state.w16.list.surface, Surface::Clips);
    let nodes = crate::a11y_tests::tree_nodes(&rt);
    let grid = nodes.iter().find(|n| n["key"] == "tbl-clips").expect("the grid");
    assert_eq!((grid["role"].as_str(), grid["name"].as_str()), (Some("grid"), Some("Arrangement clips")), "{grid}");
    let n = rt.state.project.clips.len();
    assert!(n > 2, "the demo has clips");
    assert_eq!(rows(&rt).len(), n, "one row a clip");
    assert!(nodes.iter().any(|x| x["role"] == "column-header" && x["name"] == "Start"), "column titles are named");
    assert!(nodes.iter().any(|x| x["role"] == "row" && x["name"].as_str().is_some_and(|s| s.starts_with("Row 1: "))), "rows are named");
    assert!(nodes.iter().any(|x| x["key"].as_str().is_some_and(|k| k.starts_with("tbl-clips-r") && k.ends_with("-cposition")) && x["name"].as_str().is_some_and(|s| s.starts_with("Start: "))), "cells are named by column and value");
    let v = crate::a11y_tests::violations(&rt, "the item list");
    assert!(v.is_empty(), "{v:#?}");
    // Tab reaches the grid and the list's buttons (keyboard reachability).
    for k in ["tbl-clips", "list-insert", "list-delete", "list-close", "list-of-clips", "list-of-notes"] {
        assert!(rt.elements().iter().any(|e| e.key.as_deref() == Some(k) && e.focusable), "{k} takes the keyboard focus");
    }
    rt.key(chord);
    frames(&mut rt, 3);
    assert!(!rt.state.show_dock, "the chord closes the list it opened");
    // Escape on the focused grid closes it too; the notes list says why it is empty.
    list(&mut rt, Surface::Clips);
    key(&mut rt, Key::Escape);
    assert!(!rt.state.show_dock);
    rt.update(|s, _| s.pr_clip = None);
    list(&mut rt, Surface::Notes);
    assert!(crate::w16::list_table(&rt.state).unwrap_err().starts_with("No clip open"));
}

#[test]
fn the_clip_list_types_steps_inserts_and_removes_and_shares_the_arrangers_selection() {
    let mut rt = demo();
    list(&mut rt, Surface::Clips);
    let first = rows(&rt)[0].clone();
    let id: ClipId = first.id.parse().unwrap();
    let c0 = rt.state.project.clip(id).unwrap().clone();
    // Down then Up: the list's cursor selects the clip on the arranger.
    key(&mut rt, Key::Down);
    key(&mut rt, Key::Up);
    assert_eq!(rt.state.sel.clips(), [id], "the list's row is the arranger's selection");
    // The Length cell (the last): typed, applied with Enter, shown and undoable.
    key(&mut rt, Key::End);
    typed(&mut rt, "3 bars");
    assert!(rt.state.w16.list.table.edit.is_some(), "typing started the cell's edit");
    key(&mut rt, Key::Enter);
    assert_eq!(rt.state.project.clip(id).unwrap().len, 3 * BAR, "{}", status(&rt));
    assert_eq!(rows(&rt).iter().find(|r| r.id == first.id).unwrap().cells[3], "3 bars");
    assert_eq!(rt.elements().iter().find(|e| e.focused).and_then(|e| e.key.clone()).as_deref(), Some("tbl-clips"), "the focus returns to the grid");
    // Escape leaves a cell as it was.
    typed(&mut rt, "9");
    key(&mut rt, Key::Escape);
    assert_eq!(rt.state.project.clip(id).unwrap().len, 3 * BAR);
    assert!(rt.state.show_dock, "Escape left the cell, not the list");
    // + and - step by one engine tick.
    key(&mut rt, Key::Text("+".into()));
    assert_eq!(rt.state.project.clip(id).unwrap().len, 3 * BAR + ENGINE_TICK);
    key(&mut rt, Key::Text("-".into()));
    assert_eq!(rt.state.project.clip(id).unwrap().len, 3 * BAR);
    // A text that is no length is refused in the list's status line, and nothing changes.
    typed(&mut rt, "soon");
    key(&mut rt, Key::Enter);
    assert!(status(&rt).starts_with("Not done: "), "{}", status(&rt));
    assert_eq!(rt.state.project.clip(id).unwrap().len, 3 * BAR);
    // The Start cell: a position as the readout writes it; before bar 1 is refused.
    key(&mut rt, Key::Left);
    typed(&mut rt, "9.3");
    key(&mut rt, Key::Enter);
    assert_eq!(rt.state.project.clip(id).unwrap().start, 8 * BAR + 2 * TPB, "{}", status(&rt));
    assert!(status(&rt).is_empty(), "a done edit clears the refusal");
    typed(&mut rt, "0");
    key(&mut rt, Key::Enter);
    assert!(status(&rt).contains("not a position"), "{}", status(&rt));
    // Undo is the project's own: the two edits and the two steps unwind.
    for _ in 0..4 {
        rt.update(|s, _| s.run(Command::Undo));
    }
    frames(&mut rt, 3);
    let back = rt.state.project.clip(id).unwrap();
    assert_eq!((back.start, back.len), (c0.start, c0.len), "each list edit was one undo step");
    // A clip selected on the arranger is the list's row.
    let other: ClipId = rows(&rt).last().unwrap().id.parse().unwrap();
    rt.update(move |s, _| s.select_clip(other, false));
    frames(&mut rt, 2);
    let tb = crate::w16::list_table(&rt.state).unwrap();
    assert_eq!(rt.state.w16.list.table.row(&tb), Some(tb.rows.len() - 1), "the cursor shows on the arranger's selection");
    // Delete removes it, Insert adds a clip after the current row (where its track takes one).
    let n = rt.state.project.clips.len();
    key(&mut rt, Key::Delete);
    assert_eq!(rt.state.project.clips.len(), n - 1);
    assert!(rt.state.project.clip(other).is_none());
    let midi = rt.state.project.clips.iter().find(|c| matches!(c.kind, ClipKind::Midi { .. })).map(|c| c.id).expect("a MIDI clip in the demo");
    rt.update(move |s, _| s.select_clip(midi, false));
    frames(&mut rt, 2);
    key(&mut rt, Key::Insert);
    assert_eq!(rt.state.project.clips.len(), n, "{}", status(&rt));
    let made = rt.state.sel.clips()[0];
    let (m, after) = (rt.state.project.clip(made).unwrap().clone(), rt.state.project.clip(midi).unwrap().clone());
    assert_eq!((m.track, m.start), (after.track, after.end()), "after the current clip, on its track");
}

#[test]
fn the_note_list_types_pitch_and_velocity_and_refuses_what_the_roll_refuses() {
    let mut rt = demo();
    let clip = rt.state.project.clips.iter().find(|c| matches!(&c.kind, ClipKind::Midi { notes } if notes.len() > 1)).map(|c| c.id).expect("a MIDI clip with notes");
    rt.update(move |s, _| s.run(Command::OpenPianoRoll(clip)));
    frames(&mut rt, 3);
    // With the piano roll showing, the chord's list is the notes'.
    rt.update(|s, _| s.run(Command::W16(W16Cmd::List(None))));
    frames(&mut rt, 3);
    assert_eq!(rt.state.w16.list.surface, Surface::Notes);
    list(&mut rt, Surface::Clips);
    list(&mut rt, Surface::Notes);
    let r0 = rows(&rt)[0].clone();
    let id: NoteId = r0.id.parse().unwrap();
    let note = |rt: &Runtime<App>| *rt.state.pr_notes().iter().find(|n| n.id == id).unwrap();
    let n0 = note(&rt);
    assert_eq!(r0.cells, vec![bar_beat(rt.state.pr_geometry().unwrap().1 + n0.start), pitch_name(n0.pitch), length_text(n0.len), n0.vel.to_string()]);
    key(&mut rt, Key::Down);
    key(&mut rt, Key::Up);
    assert_eq!(rt.state.sel_notes, vec![id], "the list's row is the piano roll's selection");
    // Pitch: a name or a number; velocity: 1..127, refused outside it (never clamped).
    key(&mut rt, Key::Right);
    typed(&mut rt, "C5");
    key(&mut rt, Key::Enter);
    assert_eq!(note(&rt).pitch, 72, "{}", status(&rt));
    key(&mut rt, Key::Text("+".into()));
    assert_eq!(note(&rt).pitch, 73);
    key(&mut rt, Key::End);
    typed(&mut rt, "128");
    key(&mut rt, Key::Enter);
    assert!(status(&rt).contains("1 to 127"), "{}", status(&rt));
    assert_eq!(note(&rt).vel, n0.vel);
    typed(&mut rt, "64");
    key(&mut rt, Key::Enter);
    assert_eq!(note(&rt).vel, 64);
    // A start outside the clip is the piano roll's refusal, said in the list.
    key(&mut rt, Key::Home);
    typed(&mut rt, "900");
    key(&mut rt, Key::Enter);
    assert!(status(&rt).contains("outside its clip"), "{}", status(&rt));
    assert_eq!(note(&rt).start, n0.start);
    // Insert after the current note, Delete the selected one.
    let n = rt.state.pr_notes().len();
    key(&mut rt, Key::Insert);
    assert_eq!(rt.state.pr_notes().len(), n + 1, "{}", status(&rt));
    let made = rt.state.sel_notes[0];
    let m = *rt.state.pr_notes().iter().find(|x| x.id == made).unwrap();
    assert_eq!((m.start, m.pitch), (note(&rt).start + note(&rt).len, 73), "after the current note, at its pitch");
    key(&mut rt, Key::Delete);
    assert_eq!(rt.state.pr_notes().len(), n);
    assert!(rt.state.pr_notes().iter().all(|x| x.id != made));
}

#[cfg(not(unix))]
#[test]
fn item_list_engine_tests_skipped_on_this_platform() {
    eprintln!("SKIPPED: the item list's engine tests need the unix-socket transport; Windows is Q050-524");
}

#[cfg(unix)]
mod unix {
    use zene_link::fake::project::FProject;

    use super::*;
    use crate::arrange_tests::unix::{Rig, arrangement};

    fn open(p: FProject, x: Surface) -> Rig {
        let mut r = Rig::new(p);
        r.settle();
        show(&mut r, x);
        r
    }
    fn show(r: &mut Rig, x: Surface) {
        r.run(Command::W16(W16Cmd::List(Some(x))));
        r.frames(3);
        let grid = format!("tbl-{}", x.id());
        r.rt.update(move |_, tx| tx.focus(grid, true));
        r.frames(2);
    }
    fn k(r: &mut Rig, key: Key) {
        r.key(key, Mods::default());
        r.settle();
    }
    fn typed(r: &mut Rig, text: &str) {
        for ch in text.chars() {
            r.key(Key::Text(ch.to_string()), Mods::default());
        }
        k(r, Key::Enter);
    }
    fn check(r: &mut Rig, what: &str) {
        r.settle();
        let d = r.reconcile();
        assert!(d.is_empty(), "{what}: {d:#?}");
    }
    /// The engine's clips of a track: (position, length) in engine ticks, sorted.
    fn engine_clips(r: &Rig, track: &str) -> Vec<(i64, i64)> {
        let p = r.fe.project();
        let id = p.tracks.iter().find(|t| t.name == track).unwrap().id.clone();
        let mut v: Vec<_> = p.clips.iter().filter(|c| c.track == id).map(|c| (c.start, c.length)).collect();
        v.sort();
        v
    }

    #[test]
    fn a_clip_lists_cell_edit_insert_and_delete_are_each_one_engine_command_and_one_undo_step() {
        let mut r = open(arrangement(), Surface::Clips);
        assert_eq!(rows(&r.rt).len(), 4, "A's three clips and Keys' riff");
        assert_eq!(rows(&r.rt)[0].cells[..3], ["A".to_string(), "Kick Loop".to_string(), "1.1.000".to_string()], "track order, then start");
        // The third clip of A (bar 3) to bar 5, typed: one clip.move, one step.
        k(&mut r, Key::Down);
        k(&mut r, Key::Down);
        k(&mut r, Key::Right);
        k(&mut r, Key::Right);
        let (d0, m0) = (r.fe.undo_depth(), r.fe.count("clip.move"));
        typed(&mut r, "5");
        assert_eq!(engine_clips(&r, "A"), vec![(0, 192), (192, 192), (768, 192)]);
        assert_eq!((r.fe.count("clip.move") - m0, r.fe.undo_depth() - d0), (1, 1), "one command, one undo step");
        check(&mut r, "a typed start");
        // + on the Length cell: one engine tick longer, one clip.resize.
        k(&mut r, Key::Right);
        let (d0, z0) = (r.fe.undo_depth(), r.fe.count("clip.resize"));
        k(&mut r, Key::Text("+".into()));
        assert_eq!(engine_clips(&r, "A")[2], (768, 193));
        assert_eq!((r.fe.count("clip.resize") - z0, r.fe.undo_depth() - d0), (1, 1));
        check(&mut r, "a stepped length");
        // Undo is the engine's: the step, then the move.
        r.run(Command::Undo);
        r.settle();
        r.run(Command::Undo);
        r.settle();
        assert_eq!(engine_clips(&r, "A"), vec![(0, 192), (192, 192), (384, 192)]);
        check(&mut r, "undone");
        // Insert on a sample track is refused with the reason (an audio clip comes from a file); nothing is sent.
        let sent = r.fe.requests().len();
        k(&mut r, Key::Insert);
        assert!(status(&r.rt).contains("takes no empty clip"), "{}", status(&r.rt));
        assert_eq!(r.fe.requests().iter().skip(sent).filter(|q| q["cmd"] == "clip.add").count(), 0);
        // On the instrument track's riff: a new one-bar clip after it, one clip.add, selected in the arranger.
        k(&mut r, Key::Down);
        let (d0, a0) = (r.fe.undo_depth(), r.fe.count("clip.add"));
        k(&mut r, Key::Insert);
        assert_eq!(engine_clips(&r, "Keys"), vec![(0, 192), (192, 192)], "{}", status(&r.rt));
        assert_eq!((r.fe.count("clip.add") - a0, r.fe.undo_depth() - d0), (1, 1));
        check(&mut r, "an inserted clip");
        let made = r.rt.state.sel.clips().to_vec();
        assert_eq!(made.len(), 1);
        let tb = crate::w16::list_table(&r.rt.state).unwrap();
        assert_eq!(r.rt.state.w16.list.table.row(&tb), tb.row_ix(&made[0].to_string()), "the list's cursor is on the new clip");
        // Shift+Up extends the selection to the riff; Delete removes both: a clip.delete and an undo step
        // a row, as the Qt list (`ItemListSurfaceSources.cpp:285`) and the arranger's own Delete.
        r.key(Key::Up, Mods { shift: true, ..Mods::default() });
        r.settle();
        assert_eq!(r.rt.state.sel.clips().len(), 2, "the arranger's selection follows the list's");
        let (d0, x0) = (r.fe.undo_depth(), r.fe.count("clip.delete"));
        k(&mut r, Key::Delete);
        assert_eq!(engine_clips(&r, "Keys"), vec![]);
        assert_eq!((r.fe.count("clip.delete") - x0, r.fe.undo_depth() - d0), (2, 2), "one command and one undo step a removed row");
        check(&mut r, "removed");
    }

    #[test]
    fn a_note_lists_edits_are_the_piano_rolls_engine_commands_and_follow_other_clients() {
        let mut r = Rig::new(arrangement());
        r.settle();
        let riff = r.clip_at("Keys", 0).id;
        r.run(Command::OpenPianoRoll(riff));
        r.settle();
        show(&mut r, Surface::Notes);
        let engine = |r: &Rig| {
            let mut v: Vec<_> = r.fe.project().notes.iter().map(|n| (n.position, n.length, n.key, n.velocity)).collect();
            v.sort();
            v
        };
        let e0 = engine(&r);
        assert_eq!(rows(&r.rt).len(), 2);
        assert_eq!(rows(&r.rt)[0].cells[..2], ["1.1.000".to_string(), "C4".to_string()]);
        // Velocity typed: one note command, one step, read back.
        k(&mut r, Key::End);
        let (d0, n0) = (r.fe.undo_depth(), r.fe.count("note.edit"));
        typed(&mut r, "90");
        assert_eq!(r.rt.state.pr_notes().iter().find(|n| n.pitch == 60).unwrap().vel, 90, "{}", status(&r.rt));
        assert_ne!(engine(&r)[0].3, e0[0].3, "the engine's velocity (its own 0..200 scale) changed; `check` compares the two");
        assert_eq!((r.fe.count("note.edit") - n0, r.fe.undo_depth() - d0), (1, 1));
        check(&mut r, "a typed velocity");
        // Pitch stepped down, start typed on the second note.
        k(&mut r, Key::Home);
        k(&mut r, Key::Right);
        k(&mut r, Key::Text("-".into()));
        assert_eq!(engine(&r)[0].2, 59);
        k(&mut r, Key::Down);
        k(&mut r, Key::Home);
        typed(&mut r, "1.2");
        assert_eq!(engine(&r)[1].0, 48, "{}", status(&r.rt));
        check(&mut r, "a typed start");
        // Insert: one note after the current one; Delete: gone again; the engine as before the pair.
        let before = engine(&r);
        let d0 = r.fe.undo_depth();
        k(&mut r, Key::Insert);
        assert_eq!(engine(&r).len(), 3, "{}", status(&r.rt));
        assert_eq!(r.fe.undo_depth() - d0, 1);
        check(&mut r, "an inserted note");
        k(&mut r, Key::Delete);
        assert_eq!(engine(&r), before);
        check(&mut r, "a removed note");
        // Another client removes a note: the list follows (it re-reads what the canvas shows).
        let (gone, of) = (r.fe.project().notes[0].id.clone(), r.fe.project().notes[0].clip.clone());
        r.fe.apply("note.remove", serde_json::json!({"clip": of, "note": gone})).unwrap();
        r.settle();
        r.frames(3);
        assert_eq!(rows(&r.rt).len(), 1, "the list re-read the canvas");
        assert_ne!(e0, engine(&r));
    }

    #[test]
    fn the_note_list_shows_and_edits_the_rolls_lane_property_as_one_engine_command() {
        use crate::tools_ui::{Lane, TCmd};
        let mut r = Rig::new(arrangement());
        r.settle();
        let riff = r.clip_at("Keys", 0).id;
        r.run(Command::OpenPianoRoll(riff));
        r.settle();
        show(&mut r, Surface::Notes);
                assert_eq!(rows(&r.rt)[0].cells.len(), 4, "the velocity lane: four columns");
        r.run(Command::Tools(TCmd::Lane(Lane::Pan)));
        r.settle();
        r.frames(3);
        assert_eq!(rows(&r.rt)[0].cells[4], "0", "the engine's pan, read: {:?}", rows(&r.rt)[0]);
        assert!(r.rt.find("tbl-notes-h-pan").is_some(), "a named column header");
        // Typed: one note.edit, one undo step, read back from the engine.
        k(&mut r, Key::End);
        let (d0, n0) = (r.fe.undo_depth(), r.fe.count("note.edit"));
        typed(&mut r, "L40");
        r.frames(3);
        assert_eq!(rows(&r.rt)[0].cells[4], "-40", "{}", status(&r.rt));
        assert_eq!((r.fe.count("note.edit") - n0, r.fe.undo_depth() - d0), (1, 1));
        let last = |r: &Rig| r.fe.requests().into_iter().rev().find(|q| q["cmd"] == "note.edit").unwrap()["args"]["edits"][0].clone();
        assert_eq!(last(&r)["pan"], -40);
        // Stepped: one more command; outside the range: refused here, nothing sent.
        k(&mut r, Key::Text("+".into()));
        r.frames(3);
        assert_eq!(rows(&r.rt)[0].cells[4], "-39", "{}", status(&r.rt));
        let n1 = r.fe.count("note.edit");
        typed(&mut r, "150");
        assert_eq!(r.fe.count("note.edit"), n1, "nothing sent");
        assert!(status(&r.rt).contains("-100 to 100"), "{}", status(&r.rt));
        // Probability is shown and typed in per cent.
        k(&mut r, Key::Escape);
        r.run(Command::Tools(TCmd::Lane(Lane::Probability)));
        r.settle();
        r.frames(3);
        assert_eq!(rows(&r.rt)[0].cells[4], "100%");
        show(&mut r, Surface::Notes);
        k(&mut r, Key::End);
        typed(&mut r, "40%");
        r.frames(3);
        assert_eq!(rows(&r.rt)[0].cells[4], "40%", "{}", status(&r.rt));
        assert_eq!(last(&r)["probability"], 0.4);
        check(&mut r, "the lane column");
        r.run(Command::Tools(TCmd::Lane(Lane::Velocity)));
        r.frames(3);
        assert_eq!(rows(&r.rt)[0].cells.len(), 4);
    }
}
