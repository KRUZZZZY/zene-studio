//! W16 on the real engine (gated on `ZENE_ENGINE_BIN`): the project notes window (read, saved as one
//! undo step, following another connection, kept by the project file) and restore-and-reopen of a
//! revision (`revisions.restore {reload: true}`), each read afresh on a second connection.
//! Evidence: `$ZENE_ENGINE_EVIDENCE/real-w7/real_engine_notes_and_restore_reopen_w16/`.

use serde_json::{Value, json};

use crate::command::Command;
use crate::proj::{ProjCmd, ProjView};
use crate::real_w7_tests::{Rig, start};
use crate::state::DockTab;
use crate::w16::{Tab, W16Cmd};

const T: std::time::Duration = std::time::Duration::from_secs(60);

fn call(r: &Rig, cmd: &str, args: Value) -> Value {
    r.second.call(cmd, args.clone(), T).unwrap_or_else(|e| panic!("{cmd} {args}: {e}"))
}
fn depth(r: &Rig) -> i64 {
    call(r, "control.undo_depth", json!({}))["depth"].as_i64().unwrap_or(-1)
}
fn notes(r: &Rig) -> String {
    call(r, "project.notes_get", json!({}))["text"].as_str().unwrap_or("").to_string()
}
fn editor(r: &Rig) -> String {
    r.rt.state.w16.notes.text.text.clone()
}
fn tempo(r: &Rig) -> f64 {
    call(r, "transport.get_state", json!({}))["tempo"].as_f64().unwrap_or(0.0)
}
/// Type `text` into the notes editor and Save it; wait until the engine holds it.
fn save_notes(r: &mut Rig, text: &'static str) {
    r.rt.update(move |s, _| s.w16.notes.text = rune::TextEdit::new(text));
    r.frame();
    r.run(Command::W16(W16Cmd::NotesSave(false)));
    r.until(&format!("the engine holds the notes {text:?}"), |r| notes(r) == text);
    r.until("the editor is clean again", |r| !crate::notes::dirty(&r.rt.state));
}
fn modified(r: &Rig) -> bool {
    r.rt.state.engine.file_info().is_none_or(|i| i.modified || !i.known)
}
fn save(r: &mut Rig, c: Command) {
    r.run(c);
    r.until("the save reaches the file and the UI knows nothing is unsaved", |r| !modified(r) && call(r, "project.get_state", json!({}))["modified"] == false);
}

#[test]
fn real_engine_notes_and_restore_reopen_w16() {
    let Some(mut r) = start("real_engine_notes_and_restore_reopen_w16", false) else { return };
    let ping = call(&r, "control.ping", json!({}));
    let mut m = json!({"engine_version": ping["version"]});
    // 1. The notes window: empty, then typed and saved as one undo step.
    r.run(crate::command::action("file.project_notes").expect("File > Project Notes").command.clone());
    assert_eq!(r.rt.state.dock_tab, DockTab::W16(Tab::Notes));
    r.until("the notes are read", |r| crate::notes::side_text(&r.rt.state) == "Project notes: none yet");
    let d0 = depth(&r);
    save_notes(&mut r, "Mix & master\nby <Friday>");
    let got = call(&r, "project.notes_get", json!({}));
    assert_eq!(depth(&r) - d0, 1, "one undo step");
    assert_eq!(got["empty"], false);
    m["notes_html_as_stored"] = got["html"].clone();
    // Save with nothing changed sends nothing (no further step).
    r.run(Command::W16(W16Cmd::NotesSave(false)));
    r.settle();
    assert_eq!(depth(&r) - d0, 1);
    assert!(r.rt.state.w16.notes.said.starts_with("Nothing to save"), "{}", r.rt.state.w16.notes.said);
    // Another connection's formatted notes: the editor follows, as plain text.
    call(&r, "project.notes_set", json!({"html": "<p><b>Bold</b> plan</p>"}));
    r.until("the editor follows another connection's notes", |r| editor(r) == "Bold plan");
    assert!(crate::notes::formatted(call(&r, "project.notes_get", json!({}))["html"].as_str().unwrap_or("")), "the formatting is noticed");
    // Undo twice (the engine's): the other connection's set, then this window's.
    r.undo();
    r.until("undo puts the typed notes back in the engine", |r| notes(r) != "Bold plan");
    assert_eq!(notes(&r), "Mix & master\nby <Friday>", "one undo, one step");
    r.until("the editor follows the undo", |r| editor(r) == "Mix & master\nby <Friday>");
    r.undo();
    r.until("undo empties the notes", |r| notes(r).is_empty() && editor(r).is_empty());
    m["notes_undo_depth_after"] = json!(depth(&r) - d0);

    // 2. Two saves: notes "first" at the starting tempo, then "second" at 133. rev0 is the first.
    let dir = r.ev.join("project");
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    let song = dir.join("song.mmp");
    let t0 = tempo(&r);
    save_notes(&mut r, "first");
    save(&mut r, Command::SaveAsPath(song.display().to_string()));
    r.run(Command::SetTempo(133.0));
    r.until("the tempo reaches the engine", |r| tempo(r) == 133.0);
    save_notes(&mut r, "second");
    save(&mut r, Command::SaveProject);
    let rev0 = dir.join("song.mmp.rev0");
    let (first, second) = (std::fs::read(&rev0).expect("the save kept rev0"), std::fs::read(&song).unwrap());
    // Unsaved notes on top, then Restore and reopen rev0 from the Versions page.
    save_notes(&mut r, "third, unsaved");
    r.until("the UI knows of the unsaved change", modified);
    r.run(Command::Proj(ProjCmd::Show(Some(ProjView::Versions))));
    r.run(Command::Proj(ProjCmd::Act("ver.restore_reopen".into(), "rev0".into())));
    let asked = r.rt.state.proj.confirm.as_ref().map(|c| c.text.clone()).expect("it asks first");
    assert!(asked.contains("unsaved changes"), "{asked}");
    r.run(Command::Proj(ProjCmd::Confirm(true)));
    r.until("the session is the revision", |r| tempo(r) == t0 && notes(r) == "first");
    r.until("the UI shows the revision's tempo and nothing unsaved", |r| r.rt.state.project.tempo as f64 == t0 && !modified(r));
    r.run(Command::W16(W16Cmd::Show(Tab::Notes)));
    r.until("the notes window shows the revision's notes", |r| editor(r) == "first");
    assert_eq!(std::fs::read(&song).unwrap(), first, "the file is the revision's bytes");
    assert_eq!(std::fs::read(&rev0).unwrap(), second, "the replaced file is kept as rev0");
    r.settle();
    let ui = r.rt.state.project.clone();
    let diff = r.rt.state.engine.as_any().downcast_mut::<crate::zene::ZeneEngine>().unwrap().reconcile(&ui);
    assert!(diff.is_empty(), "the UI's project equals the reopened engine's: {diff:#?}");
    m["restore_reopen"] = json!({"status": r.rt.state.status, "tempo": t0, "undo_depth_after": depth(&r), "ui_differences": diff.len()});
    // Again: rev0 is now the replaced file, so the second save comes back; nothing unsaved to warn of.
    r.run(Command::Proj(ProjCmd::Act("ver.restore_reopen".into(), "rev0".into())));
    let asked = r.rt.state.proj.confirm.as_ref().map(|c| c.text.clone()).expect("it asks first");
    assert!(!asked.contains("unsaved changes"), "{asked}");
    r.run(Command::Proj(ProjCmd::Confirm(true)));
    r.until("the replaced file is back", |r| tempo(r) == 133.0 && notes(r) == "second" && editor(r) == "second" && r.rt.state.project.tempo == 133.0);
    r.run(Command::Proj(ProjCmd::Show(Some(ProjView::Versions))));
    // A revision that is not there: refused by the engine, said, the session stays.
    r.run(Command::Proj(ProjCmd::Act("ver.restore_reopen".into(), "rev9".into())));
    r.run(Command::Proj(ProjCmd::Confirm(true)));
    r.until("the refusal is said", |r| r.rt.state.status.starts_with("Restore and reopen"));
    m["missing_revision_refusal"] = json!(r.rt.state.status);
    assert_eq!((tempo(&r), notes(&r)), (133.0, "second".to_string()));
    r.write(m);
}
