//! W16 over the fake engine: a revision is put back over the project's file and reopened in one
//! engine call (`revisions.restore {reload: true}`), so the session becomes the revision.
#![cfg(test)]

use std::path::PathBuf;

use serde_json::json;
use zene_link::fake::project::FProject;

use crate::arrange_tests::on_engine::Rig;
use crate::command::Command;
use crate::proj::{ProjCmd, ProjView};

fn dir() -> PathBuf {
    let d = std::env::temp_dir().join(format!("zr-w16-{}-restore", std::process::id()));
    let _ = std::fs::remove_dir_all(&d);
    std::fs::create_dir_all(&d).unwrap();
    d
}
fn pc(r: &mut Rig, c: ProjCmd) {
    r.run(Command::Proj(c));
    r.settle();
    r.frames(3);
    r.settle();
}
fn tempo(r: &mut Rig, bpm: f32) {
    r.run(Command::SetTempo(bpm));
    r.settle();
}
fn restores(r: &Rig) -> Vec<serde_json::Value> {
    r.fe.requests().into_iter().filter(|q| q["cmd"] == "revisions.restore").map(|q| q["args"].clone()).collect()
}

#[test]
fn restore_and_reopen_makes_the_session_the_revision_in_one_engine_call() {
    let d = dir();
    let names: Vec<String> = ["Bass", "Keys"].iter().map(|s| s.to_string()).collect();
    let mut r = Rig::new(FProject::with_tracks(&names, 120));
    r.settle();
    // No file yet: said, nothing asked, nothing sent.
    pc(&mut r, ProjCmd::Show(Some(ProjView::Versions)));
    pc(&mut r, ProjCmd::Act("ver.restore_reopen".into(), "rev0".into()));
    assert!(r.rt.state.proj.confirm.is_none() && restores(&r).is_empty(), "{}", r.rt.state.status);
    // Saved at 120, then at 133: rev0 is the 120 file. Then 99, unsaved.
    let song = d.join("song.mmpz");
    r.run(Command::SaveAsPath(song.display().to_string()));
    r.settle();
    tempo(&mut r, 133.0);
    r.run(Command::SaveProject);
    r.settle();
    let (at_120, at_133) = (std::fs::read(d.join("song.mmpz.rev0")).unwrap(), std::fs::read(&song).unwrap());
    assert_ne!(at_120, at_133);
    tempo(&mut r, 99.0);
    r.frames(3);
    r.settle();
    assert!(r.rt.find("rev-reopen-rev0").is_some(), "each revision offers Restore and reopen");
    pc(&mut r, ProjCmd::Act("ver.restore_reopen".into(), "rev0".into()));
    let asked = r.rt.state.proj.confirm.as_ref().map(|c| c.text.clone()).expect("it asks first");
    assert!(asked.contains("unsaved changes") && asked.contains("rev0"), "{asked}");
    assert!(restores(&r).is_empty(), "nothing is sent before the answer");
    // Declined: nothing happens.
    pc(&mut r, ProjCmd::Confirm(false));
    assert!(restores(&r).is_empty() && r.fe.project().tempo == 99);
    pc(&mut r, ProjCmd::Act("ver.restore_reopen".into(), "rev0".into()));
    let opens = r.fe.count("project.open");
    pc(&mut r, ProjCmd::Confirm(true));
    assert_eq!(restores(&r), [json!({"id": "rev0", "project": song, "reload": true})]);
    assert_eq!(r.fe.count("project.open"), opens, "one call: the engine reopens the file itself");
    assert_eq!((r.fe.project().tempo, r.rt.state.project.tempo), (120, 120.0), "the session is the revision: {}", r.rt.state.status);
    assert_eq!(std::fs::read(&song).unwrap(), at_120, "the revision is the file");
    assert_eq!(std::fs::read(d.join("song.mmpz.rev0")).unwrap(), at_133, "the replaced file is kept as rev0");
    assert!(!r.fe.modified());
    assert!(r.rt.state.status.contains("Put revision rev0 back") || r.rt.state.status.contains("reopened"), "{}", r.rt.state.status);
    // One Undo puts the file and the session back, unsaved tempo included; one Redo does the restore again.
    assert_eq!(r.rt.state.engine.history().and_then(|h| h.undo_label).as_deref(), Some("Restore Revision (puts back the file, and the session a reopen replaced)"));
    r.run(Command::Undo);
    r.settle();
    assert_eq!((r.fe.project().tempo, r.rt.state.project.tempo), (99, 99.0), "{}", r.rt.state.status);
    assert_eq!(std::fs::read(&song).unwrap(), at_133, "the replaced file is back");
    assert!(r.fe.modified());
    r.run(Command::Redo);
    r.settle();
    assert_eq!((r.fe.project().tempo, r.rt.state.project.tempo), (120, 120.0), "{}", r.rt.state.status);
    assert_eq!(std::fs::read(&song).unwrap(), at_120);
    r.run(Command::SaveProject);
    r.settle();
    std::fs::write(d.join("song.mmpz.rev0"), &at_133).unwrap();
    // Again with rev0: the 133 file comes back, nothing unsaved to warn about.
    pc(&mut r, ProjCmd::Act("ver.restore_reopen".into(), "rev0".into()));
    let asked = r.rt.state.proj.confirm.as_ref().map(|c| c.text.clone()).expect("it asks first");
    assert!(!asked.contains("unsaved changes"), "{asked}");
    pc(&mut r, ProjCmd::Confirm(true));
    assert_eq!((r.fe.project().tempo, r.rt.state.project.tempo), (133, 133.0), "{}", r.rt.state.status);
    // A revision that is not there: the engine's refusal is said and the session stays.
    pc(&mut r, ProjCmd::Act("ver.restore_reopen".into(), "rev9".into()));
    pc(&mut r, ProjCmd::Confirm(true));
    assert!(r.rt.state.status.contains("Restore and reopen") && r.rt.state.status.contains("rev9"), "{}", r.rt.state.status);
    assert_eq!(r.fe.project().tempo, 133);
    let _ = std::fs::remove_dir_all(&d);
}
