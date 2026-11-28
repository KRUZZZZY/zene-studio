//! Project files, the dirty rule, the engine's history and recovery copies (Q050-512), headless,
//! against the in-process fake engine (which answers as the engine does: `link/src/fake/files.rs`).

#[cfg(not(unix))]
#[test]
fn file_ui_tests_skipped_on_this_platform() {
    eprintln!("SKIPPED: the project-file UI tests need the unix-socket transport; Windows is Q050-524");
}

#[cfg(unix)]
mod unix {
    use std::path::{Path, PathBuf};
    use std::sync::atomic::{AtomicU32, Ordering};
    use std::time::{Duration, Instant};

    use rune::{Env, Runtime};
    use serde_json::json;
    use zene_link::fake::project::FProject;
    use zene_link::fake::{FakeConfig, FakeEngine};
    use zene_link::{Session, SessionOptions};

    use crate::command::Command;
    use crate::engine::Engine;
    use crate::model::*;
    use crate::project_file::{DialogKind, FileInfo};
    use crate::state::*;
    use crate::ui;
    use crate::zene::{ZeneEngine, empty_project};

    static N: AtomicU32 = AtomicU32::new(0);

    fn dir() -> PathBuf {
        let d = PathBuf::from(format!("/tmp/zf-{}-{}", std::process::id(), N.fetch_add(1, Ordering::SeqCst)));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        d
    }

    fn song() -> FProject {
        let names: Vec<String> = ["Bass", "Keys"].iter().map(|s| s.to_string()).collect();
        let mut p = FProject::with_tracks(&names, 120);
        let t = p.tracks[0].id.clone();
        p.edit("clip.add", &json!({"track": t, "position": 0, "length": 192, "name": "intro"})).unwrap();
        p.modified = false;
        p
    }

    struct Rig {
        fe: FakeEngine,
        rt: Runtime<App>,
        d: PathBuf,
    }

    impl Rig {
        fn new(p: FProject) -> Rig {
            Rig::at(dir(), p, None)
        }
        fn at(d: PathBuf, p: FProject, recovery: Option<PathBuf>) -> Rig {
            let _ = std::fs::remove_file(d.join("e.sock"));
            let fe = FakeEngine::start_with(&d.join("e.sock"), FakeConfig::default(), p).unwrap();
            let opts = SessionOptions { log_dir: Some(d.join("logs")), state_poll: Duration::from_millis(40), reconnect_backoff: Duration::from_millis(20), ..Default::default() };
            let mut e = ZeneEngine::start(Session::attach(&fe.socket, opts));
            e.files.recovery.configure(recovery);
            e.files.recovery.interval = Duration::from_millis(150);
            let model = e.take_reload().unwrap_or_else(empty_project);
            let mut app = App::with(model, Box::new(e));
            app.zoom_fit();
            let mut rt = Runtime::new(app, ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
            rt.on_key = Some(crate::on_key);
            rt.poll = Some(crate::poll);
            let mut r = Rig { fe, rt, d };
            r.settle();
            r
        }
        fn frames(&mut self, n: usize) {
            for _ in 0..n {
                self.rt.frame(1.0 / 60.0);
                std::thread::sleep(Duration::from_millis(3));
            }
        }
        fn link(&mut self) -> &mut ZeneEngine {
            self.rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap()
        }
        fn run(&mut self, c: Command) {
            self.rt.update(|s, _| s.run(c));
        }
        fn settle(&mut self) {
            let t0 = Instant::now();
            loop {
                self.frames(1);
                if !self.link().busy() {
                    self.frames(2);
                    if !self.link().busy() {
                        return;
                    }
                }
                assert!(t0.elapsed() < Duration::from_secs(10), "not settled: {}", self.link().journal.describe());
            }
        }
        /// Frames until `f` holds (bounded).
        fn until(&mut self, what: &str, f: impl Fn(&mut Rig) -> bool) {
            let t0 = Instant::now();
            while !f(self) {
                if t0.elapsed() > Duration::from_secs(5) {
                    let j = self.link().journal.describe();
                    panic!("{what}; status: {}; {j}", self.rt.state.status);
                }
                self.frames(1);
            }
        }
        fn info(&self) -> FileInfo {
            self.rt.state.engine.file_info().unwrap()
        }
        fn dirty(&mut self) -> bool {
            self.info().modified
        }
        fn history(&self) -> crate::project_file::HistoryInfo {
            self.rt.state.engine.history().unwrap()
        }
        fn dialog(&self) -> Option<DialogKind> {
            self.rt.state.file_dialog.as_ref().map(|d| d.kind.clone())
        }
        fn type_path(&mut self, p: &Path) {
            let text = p.display().to_string();
            self.rt.update(|s, _| s.file_dialog.as_mut().unwrap().path = rune::TextEdit::new(&text));
            self.run(Command::DialogOk);
        }
        fn track(&self, name: &str) -> Track {
            self.rt.state.project.tracks.iter().find(|t| t.name == name).cloned().unwrap_or_else(|| panic!("no track {name}"))
        }
        fn rename_track(&mut self, name: &str, to: &str) {
            let id = self.track(name).id;
            self.run(Command::SelectTrack(id));
            self.run(Command::Rename(to.into()));
            self.settle();
        }
        fn title(&self) -> String {
            self.rt.state.file_title().unwrap_or_default()
        }
    }

    #[test]
    fn save_as_save_new_and_open_go_to_the_engine_and_the_title_says_the_state() {
        let mut r = Rig::new(song());
        assert_eq!(r.title(), "Untitled", "a fresh project: no file, nothing unsaved");
        r.rename_track("Bass", "Low");
        r.until("dirty after an edit", |r| r.dirty());
        assert!(r.title().ends_with("unsaved changes"), "{}", r.title());
        // Save without a file asks where (Save As), never writes anywhere by itself.
        r.run(Command::SaveProject);
        assert!(matches!(r.dialog(), Some(DialogKind::SaveAs { then: None })));
        let song = r.d.join("song");
        r.type_path(&song);
        r.settle();
        let saved = r.d.join("song.mmpz");
        assert!(saved.is_file(), "the product extension is added: {:?}", std::fs::read_dir(&r.d).unwrap().flatten().map(|e| e.path()).collect::<Vec<_>>());
        r.until("clean after the save", |r| !r.dirty());
        assert_eq!(r.info().file.as_deref(), Some(saved.as_path()));
        assert_eq!(r.title(), "song.mmpz");
        assert!(r.rt.state.status.starts_with("Saved"), "{}", r.rt.state.status);
        // An edit, then Save: to the same file, no question.
        r.rename_track("Keys", "Pad");
        r.until("dirty", |r| r.dirty());
        r.rt.update(|s, _| s.run(Command::SaveProject));
        assert!(r.dialog().is_none());
        r.settle();
        r.until("clean", |r| !r.dirty());
        assert!(std::fs::read_to_string(&saved).unwrap().contains("Pad"));
        // New while dirty asks; Cancel changes nothing; Don't Save starts the new project.
        r.rename_track("Pad", "Strings");
        r.until("dirty", |r| r.dirty());
        r.run(Command::NewProject);
        assert!(matches!(r.dialog(), Some(DialogKind::Unsaved { .. })));
        r.run(Command::DialogCancel);
        r.settle();
        assert_eq!(r.fe.count("project.new"), 0);
        assert!(r.rt.state.project.tracks.iter().any(|t| t.name == "Strings"));
        r.run(Command::NewProject);
        r.run(Command::DialogDiscard);
        r.settle();
        assert_eq!(r.fe.count("project.new"), 1);
        r.until("no file and nothing unsaved after New", |r| r.info().file.is_none() && !r.dirty());
        assert!(r.rt.state.undo.is_empty() && !r.history().can_undo, "the engine's journal is empty after New, and so is the UI's");
        // Open (a typed path) and Open Recent (the engine's list).
        r.run(Command::OpenProject);
        assert!(matches!(r.dialog(), Some(DialogKind::Open)));
        r.type_path(&saved);
        r.settle();
        r.until("opened", |r| r.info().file.as_deref() == Some(saved.as_path()));
        assert!(r.rt.state.project.tracks.iter().any(|t| t.name == "Pad"), "the saved project");
        let other = r.d.join("other.mmpz");
        r.run(Command::SaveAsPath(other.display().to_string()));
        r.settle();
        r.until("the saved file in the engine's recent list", |r| r.rt.state.engine.recent().iter().any(|x| x.path == saved));
        let i = r.rt.state.engine.recent().iter().position(|x| x.path == saved).unwrap();
        r.run(Command::OpenRecent(i));
        r.settle();
        r.until("the recent project is open", |r| r.info().file.as_deref() == Some(saved.as_path()));
    }

    #[test]
    fn errors_say_the_engines_reason_and_change_nothing() {
        let mut r = Rig::new(song());
        let before = r.rt.state.project.clone();
        let check = |r: &mut Rig, words: &[&str]| {
            r.settle();
            for w in words {
                assert!(r.rt.state.status.contains(w), "{w:?} not in: {}", r.rt.state.status);
            }
        };
        r.run(Command::OpenPath(r.d.join("nope.mmpz").display().to_string()));
        check(&mut r, &["Not opened", "no such project file", "unchanged"]);
        std::fs::write(r.d.join("garbage.mmpz"), "not a project").unwrap();
        r.run(Command::OpenPath(r.d.join("garbage.mmpz").display().to_string()));
        check(&mut r, &["could not be read or parsed"]);
        std::fs::write(r.d.join("locked.mmpz"), "{}").unwrap();
        use std::os::unix::fs::PermissionsExt;
        std::fs::set_permissions(r.d.join("locked.mmpz"), std::fs::Permissions::from_mode(0o000)).unwrap();
        r.run(Command::OpenPath(r.d.join("locked.mmpz").display().to_string()));
        check(&mut r, &["permission denied"]);
        assert_eq!(r.rt.state.project, before, "no open changed the project");
        r.rename_track("Bass", "Low");
        let ro = r.d.join("ro");
        std::fs::create_dir_all(&ro).unwrap();
        std::fs::set_permissions(&ro, std::fs::Permissions::from_mode(0o555)).unwrap();
        r.run(Command::SaveAsPath(ro.join("x.mmpz").display().to_string()));
        check(&mut r, &["Not saved", "refused to write", "read-only"]);
        r.run(Command::SaveAsPath(r.d.join("missing/x.mmpz").display().to_string()));
        check(&mut r, &["does not exist"]);
        assert!(r.dirty(), "a failed save leaves the project unsaved");
        assert!(r.info().file.is_none());
        // A failed Save before an Open: the Open does not go.
        r.run(Command::OpenPath(r.d.join("garbage.mmpz").display().to_string()));
        assert!(matches!(r.dialog(), Some(DialogKind::Unsaved { .. })));
        r.run(Command::DialogOk);
        r.type_path(&ro.join("y.mmpz"));
        r.settle();
        assert_eq!(r.fe.count("project.open"), 3, "the open after the failed save was dropped");
        // A partial load: the engine refuses to save it, and says why.
        r.fe.apply("project.save", json!({"path": r.d.join("p.mmpz")})).unwrap();
        r.fe.apply("project.open", json!({"path": r.d.join("p.mmpz"), "sections": ["mixer"]})).unwrap();
        r.settle();
        let p = r.d.join("p.mmpz");
        r.until("the session's file is the partial one", |r| r.info().file.as_deref() == Some(p.as_path()));
        r.run(Command::SaveProject);
        check(&mut r, &["loaded PARTIALLY", "Reopen the project"]);
        std::fs::set_permissions(&ro, std::fs::Permissions::from_mode(0o755)).unwrap();
    }

    #[test]
    fn replacing_an_existing_file_names_it_first_and_cancel_writes_nothing() {
        let mut r = Rig::new(song());
        let other = r.d.join("keep.mmpz");
        std::fs::write(&other, "precious").unwrap();
        r.run(Command::SaveAs);
        r.type_path(&other);
        let Some(DialogKind::Overwrite { path, .. }) = r.dialog() else { panic!("{:?}", r.dialog()) };
        assert_eq!(path, other);
        r.run(Command::DialogCancel);
        r.settle();
        assert_eq!(std::fs::read_to_string(&other).unwrap(), "precious", "Cancel before a destructive write leaves it unchanged");
        assert_eq!(r.fe.count("project.save"), 0);
        r.run(Command::SaveAsPath(other.display().to_string()));
        r.run(Command::DialogOk);
        r.settle();
        assert!(std::fs::read_to_string(&other).unwrap().contains("Bass"));
    }

    #[test]
    fn one_dirty_rule_for_every_edit_kind_and_another_connection_but_not_a_seek() {
        let mut r = Rig::new(song());
        let file = r.d.join("d.mmpz");
        r.run(Command::SaveAsPath(file.display().to_string()));
        r.settle();
        r.until("clean", |r| !r.dirty());
        let bass = r.track("Bass").id;
        let clip = r.rt.state.project.clips[0].id;
        let edits: Vec<(&str, Command)> = vec![
            ("tempo", Command::SetTempo(131.0)),
            ("mute", Command::SetMute(bass, true)),
            ("clip move", Command::MoveClip { id: clip, start: BAR, track: bass }),
            ("note", Command::AddNote { clip, start: 0, len: TPB, pitch: 60, vel: 100 }),
            ("volume", Command::SetVolume(bass, -6.0)),
            ("loop", Command::SetLoop { start: 0, end: 2 * BAR }),
        ];
        for (what, c) in edits {
            r.run(c);
            r.settle();
            r.until(&format!("{what} makes the project dirty"), |r| r.dirty());
            r.run(Command::SaveProject);
            r.settle();
            r.until(&format!("clean after saving the {what}"), |r| !r.dirty());
        }
        r.run(Command::Seek(3 * BAR));
        r.settle();
        r.frames(10);
        assert!(!r.dirty(), "a seek is journalled but changes nothing a save keeps");
        r.fe.apply("track.rename", json!({"track": "trk-2", "name": "From elsewhere"})).unwrap();
        r.until("another connection's edit makes it dirty", |r| r.dirty());
    }

    #[test]
    fn undo_names_the_engines_next_step_whoever_made_it_and_stops_at_a_save() {
        let mut r = Rig::new(song());
        r.rename_track("Bass", "Low");
        r.until("undo named", |r| r.history().undo_label.as_deref() == Some("Rename track"));
        // Another connection's edit is now on top of the engine's journal.
        let keys = r.track("Keys").id;
        let eid = r.link().engine_track(keys).unwrap().to_string();
        r.fe.apply("track.rename", json!({"track": eid, "name": "Theirs"})).unwrap();
        r.until("their step on top", |r| r.history().undo_label.as_deref() == Some("Rename Track (another connection)"));
        assert!(r.history().can_undo);
        let undos = r.fe.count("control.undo");
        r.run(Command::Undo);
        r.settle();
        assert_eq!(r.fe.count("control.undo"), undos + 1, "one engine step");
        assert!(r.rt.state.project.tracks.iter().any(|t| t.name == "Keys"), "their rename was undone, not ours");
        assert!(r.rt.state.project.tracks.iter().any(|t| t.name == "Low"));
        assert_eq!(r.history().undo_label.as_deref(), Some("Rename track"), "ours is next");
        assert_eq!(r.history().redo_label.as_deref(), Some("Rename Track (another connection)"));
        // A seek is a journal step: named so.
        r.run(Command::Redo);
        r.settle();
        r.run(Command::Seek(2 * BAR));
        r.until("seek named", |r| r.history().undo_label.as_deref() == Some("Play-Head Move"));
        // After a save, Undo is not offered and nothing is sent.
        let file = r.d.join("h.mmpz");
        r.run(Command::SaveAsPath(file.display().to_string()));
        r.settle();
        r.until("blocked", |r| r.history().undo_blocked.is_some());
        let undos = r.fe.count("control.undo");
        r.rt.update(|s, _| s.run(Command::Undo));
        r.settle();
        assert_eq!(r.fe.count("control.undo"), undos, "no undo across the save");
        assert!(r.rt.state.status.contains("Undo stops at the last save"), "{}", r.rt.state.status);
        // An edit after the save can be undone, and then the save blocks again.
        r.rename_track("Low", "Lower");
        r.until("undoable again", |r| r.history().undo_blocked.is_none() && r.history().undo_label.as_deref() == Some("Rename track"));
        r.run(Command::Undo);
        r.settle();
        assert!(r.rt.state.project.tracks.iter().any(|t| t.name == "Low"));
        r.until("blocked again", |r| r.history().undo_blocked.is_some());
        assert!(r.history().can_redo, "redo of the undone edit still works");
    }

    #[test]
    fn open_over_unsaved_changes_is_one_engine_step_and_open_clears_the_history() {
        let mut r = Rig::new(song());
        let file = r.d.join("o.mmpz");
        r.run(Command::SaveAsPath(file.display().to_string()));
        r.settle();
        r.rename_track("Bass", "Unsaved");
        r.until("dirty", |r| r.dirty());
        r.run(Command::OpenPath(file.display().to_string()));
        r.run(Command::DialogDiscard);
        r.settle();
        assert!(r.rt.state.project.tracks.iter().any(|t| t.name == "Bass"), "the saved file");
        assert!(r.rt.state.undo.is_empty(), "the UI's own steps went with the replaced project");
        r.until("Undo Open offered", |r| r.history().undo_label.as_deref() == Some("Open (puts back the session it replaced)"));
        r.run(Command::Undo);
        r.settle();
        assert!(r.rt.state.project.tracks.iter().any(|t| t.name == "Unsaved"), "the displaced session is back");
        r.until("dirty again", |r| r.dirty());
    }

    #[test]
    fn the_history_line_says_the_engines_bound_and_what_it_dropped() {
        let mut r = Rig::new(song());
        for i in 0..103 {
            r.fe.apply("track.rename", json!({"track": "trk-2", "name": format!("n{i}")})).unwrap();
        }
        r.settle();
        r.until("evictions read", |r| r.history().evicted == 3);
        let h = r.history();
        assert_eq!((h.depth, h.cap), (100, 100));
        assert!(h.summary().contains("keeps at most 100") && h.summary().contains("3 older steps dropped by the bound"), "{}", h.summary());
    }

    #[test]
    fn content_the_ui_cannot_edit_is_saved_back_untouched() {
        let d = dir();
        let mut p = song();
        p.add_track("automation", "Filter sweep");
        p.opaque = json!({"controllers": [{"id": 7, "curve": [0, 0.5, 1]}], "projectnotes": "<p>keep me</p>"});
        p.save(&d.join("in.mmpz")).unwrap();
        let mut r = Rig::at(d.clone(), p, None);
        r.run(Command::OpenPath(d.join("in.mmpz").display().to_string()));
        r.settle();
        let auto = r.track("Filter sweep");
        assert_eq!(auto.kind, TrackKind::Automation, "shown, read-only");
        r.rename_track("Bass", "Edited");
        r.run(Command::SaveAsPath(d.join("out.mmpz").display().to_string()));
        r.settle();
        let a: serde_json::Value = serde_json::from_str(&std::fs::read_to_string(d.join("in.mmpz")).unwrap()).unwrap();
        let b: serde_json::Value = serde_json::from_str(&std::fs::read_to_string(d.join("out.mmpz")).unwrap()).unwrap();
        assert_eq!(a["opaque"], b["opaque"], "what the UI has no model for is kept byte for byte");
        assert_eq!(a["kinds"], b["kinds"]);
        assert!(b["tracks"].as_array().unwrap().iter().any(|t| t == "Filter sweep"));
    }

    #[test]
    fn a_recovery_copy_changes_nothing_in_the_session_and_is_offered_to_a_later_session() {
        let d = dir();
        let rec = d.join("recovery");
        let mut r = Rig::at(d.clone(), song(), Some(rec.clone()));
        let file = d.join("r.mmpz");
        r.run(Command::SaveAsPath(file.display().to_string()));
        r.settle();
        r.rename_track("Bass", "After the save");
        let (depth, seq, modified) = (r.fe.undo_depth(), r.fe.seq(), r.fe.modified());
        r.until("a recovery copy", |r| r.link().files.recovery.copies > 0);
        r.settle();
        assert_eq!((r.fe.undo_depth(), r.fe.seq(), r.fe.modified()), (depth, seq, modified), "project.handoff: no journal step, no event, the flag untouched");
        assert_eq!(r.info().file.as_deref(), Some(file.as_path()), "the project's file is still its own");
        let copy = std::fs::read_dir(&rec).unwrap().flatten().next().unwrap().path();
        assert!(copy.join("copy").join("r.mmpz").is_file() && copy.join("recovery.json").is_file());
        // A later session of the same project (as after a crash) is offered the copy.
        r.fe.stop();
        drop(r);
        let mut r2 = Rig::at(d.clone(), FProject::load(&file).unwrap(), Some(rec.clone()));
        r2.until("the offer", |r| matches!(r.dialog(), Some(DialogKind::Recovery(_))));
        r2.run(Command::DialogOk);
        r2.settle();
        assert!(r2.rt.state.project.tracks.iter().any(|t| t.name == "After the save"), "the copy holds the edit made after the save");
        assert!(r2.title().contains("recovered copy"), "{}", r2.title());
        // Save asks where: the recovery copy is not saved over silently.
        r2.run(Command::SaveProject);
        let Some(DialogKind::SaveAs { .. }) = r2.dialog() else { panic!("{:?}", r2.dialog()) };
        assert_eq!(r2.rt.state.file_dialog.as_ref().unwrap().path.text, file.display().to_string(), "it suggests the original file");
        r2.run(Command::DialogOk);
        r2.run(Command::DialogOk);
        r2.settle();
        assert!(std::fs::read_to_string(&file).unwrap().contains("After the save"));
        r2.until("the copy is gone after the save", |_| std::fs::read_dir(&rec).map_or(0, |d| d.count()) == 0);
    }

    #[test]
    fn closing_an_unnamed_project_offers_save_as_with_a_typed_path() {
        let mut r = Rig::new(song());
        r.rename_track("Bass", "Unsaved");
        r.until("dirty", |r| r.dirty());
        // An attached engine is never stopped; the question still offers to save first.
        r.rt.update(|s, _| {
            s.exit_prompt = Some(ExitPrompt { file: None, known: true, problem: None, replace: None });
            s.exit_path = rune::TextEdit::new("");
        });
        let p = r.d.join("named");
        let text = p.display().to_string();
        r.rt.update(|s, _| s.exit_path = rune::TextEdit::new(&text));
        r.rt.update(|s, _| s.exit_save_as());
        assert!(r.rt.state.quit_requested, "{:?}", r.rt.state.exit_prompt);
        assert!(r.d.join("named.mmpz").is_file());
    }
}
