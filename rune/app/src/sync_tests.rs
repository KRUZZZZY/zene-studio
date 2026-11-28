//! The UI on live engine state (Q050-507), headless, against the in-process fake engine: the model
//! is the engine's project, another client's edits reach the UI within two frames, the selection
//! stays on the same objects across resyncs and id remaps, UI edits converge (`reconcile` = 0),
//! undo and redo go to the engine's journal, a refused edit is reverted and said, strips are the
//! engine's channels (nothing created behind the user's back), and no frame waits for the engine.

#[cfg(not(unix))]
#[test]
fn sync_ui_tests_skipped_on_this_platform() {
    eprintln!("SKIPPED: the UI sync tests need the unix-socket transport; Windows is Q050-524");
}

#[cfg(unix)]
mod unix {
    use std::path::PathBuf;
    use std::sync::atomic::{AtomicU32, Ordering};
    use std::time::{Duration, Instant};

    use rune::{Env, Runtime};
    use serde_json::json;
    use zene_link::fake::project::FProject;
    use zene_link::fake::{FakeConfig, FakeEngine};
    use zene_link::{Session, SessionOptions};

    use crate::command::Command;
    use crate::model::*;
    use crate::state::*;
    use crate::ui;
    use crate::zene::{ZeneEngine, empty_project};

    static N: AtomicU32 = AtomicU32::new(0);

    fn dir() -> PathBuf {
        let d = PathBuf::from(format!("/tmp/zy-{}-{}", std::process::id(), N.fetch_add(1, Ordering::SeqCst)));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        d
    }

    fn song() -> FProject {
        let names: Vec<String> = ["Bass", "Keys", "Lead"].iter().map(|s| s.to_string()).collect();
        let mut p = FProject::with_tracks(&names, 120);
        for t in p.tracks.clone() {
            let c = p.edit("clip.add", &json!({"track": t.id, "position": 0, "length": 192, "name": format!("{} intro", t.name)})).unwrap().unwrap();
            p.edit("note.add_many", &json!({"clip": c["id"], "notes": [{"key": 60, "position": 0, "length": 12}, {"key": 64, "position": 24, "length": 12}]})).unwrap();
        }
        p.modified = false;
        p
    }

    struct Rig {
        fe: FakeEngine,
        rt: Runtime<App>,
        _d: PathBuf,
    }

    impl Rig {
        fn new(p: FProject) -> Rig {
            let d = dir();
            let fe = FakeEngine::start_with(&d.join("e.sock"), FakeConfig::default(), p).unwrap();
            let opts = SessionOptions { log_dir: Some(d.join("logs")), state_poll: Duration::from_millis(50), reconnect_backoff: Duration::from_millis(20), ..Default::default() };
            let mut e = ZeneEngine::start(Session::attach(&fe.socket, opts));
            let model = crate::engine::Engine::take_reload(&mut e).unwrap_or_else(empty_project);
            let mut app = App::with(model, Box::new(e));
            app.zoom_fit();
            let mut rt = Runtime::new(app, ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
            rt.on_key = Some(crate::on_key);
            rt.poll = Some(crate::poll);
            let mut r = Rig { fe, rt, _d: d };
            r.frames(2);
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
        /// Frames until nothing is in flight and the UI holds the latest projection.
        fn settle(&mut self) {
            let t0 = Instant::now();
            loop {
                self.frames(1);
                if !self.link().busy() {
                    self.frames(1);
                    if !self.link().busy() {
                        return;
                    }
                }
                assert!(t0.elapsed() < Duration::from_secs(10), "not settled; stats {:#?}", self.link().store.stats);
            }
        }
        fn reconcile(&mut self) -> Vec<String> {
            let p = self.rt.state.project.clone();
            self.link().reconcile(&p)
        }
        fn track(&self, name: &str) -> Track {
            self.rt.state.project.tracks.iter().find(|t| t.name == name).cloned().unwrap_or_else(|| panic!("no track {name}: {:?}", self.rt.state.project.tracks.iter().map(|t| &t.name).collect::<Vec<_>>()))
        }
    }

    #[test]
    fn the_ui_shows_the_engines_project_and_follows_another_client() {
        let mut r = Rig::new(song());
        let p = &r.rt.state.project;
        assert_eq!(p.lanes().map(|t| t.name.as_str()).collect::<Vec<_>>(), ["Bass", "Keys", "Lead"]);
        assert_eq!(p.clips.len(), 3);
        assert_eq!(p.clips.iter().map(|c| c.notes().len()).sum::<usize>(), 6);
        assert!(p.lanes().all(|t| t.strip), "each fake track feeds a channel of its own");
        assert_eq!(p.tracks.iter().filter(|t| t.kind == TrackKind::Master).count(), 1);
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
        let keys = r.track("Keys").id;
        r.run(Command::SelectTrack(keys));
        // Another client: absolute sets arrive from the event itself, within two frames.
        r.fe.apply("track.rename", json!({"track": "trk-2", "name": "Keys (theirs)"})).unwrap();
        r.fe.apply("mixer.set_volume", json!({"channel": "ch-2", "volume": 0.5})).unwrap();
        r.frames(2);
        let k = r.rt.state.project.track(keys).unwrap().clone();
        assert_eq!(k.name, "Keys (theirs)");
        assert!((k.volume_db - (-6.02)).abs() < 0.05, "{}", k.volume_db);
        assert_eq!(r.rt.state.sel, Selection::Track(keys), "the selection is UI state and stays");
        // A structural edit: one reread of that track's clips.
        r.fe.apply("clip.add", json!({"track": "trk-1", "position": 384, "length": 96, "name": "theirs"})).unwrap();
        r.frames(3);
        assert!(r.rt.state.project.clips.iter().any(|c| c.name == "theirs"));
        // A full resync (the engine ended the subscription) keeps the selection too.
        r.fe.overflow();
        r.settle();
        assert_eq!(r.rt.state.sel, Selection::Track(keys));
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
    }

    #[test]
    fn ui_edits_converge_and_new_objects_keep_their_selection() {
        let mut r = Rig::new(song());
        let bass = r.track("Bass").id;
        r.run(Command::NewMidiClip { track: bass, tick: 4 * BAR });
        let local = r.rt.state.sel.clips().first().copied().expect("the new clip is selected");
        assert!(local >= crate::zene::LOCAL_BASE);
        // A note into the clip before the engine has named it: it waits, then follows.
        r.run(Command::AddNote { clip: local, start: 0, len: TPB, pitch: 67, vel: 100 });
        r.settle();
        let sel = r.rt.state.sel.clips().to_vec();
        assert_eq!(sel.len(), 1);
        assert!(sel[0] < crate::zene::LOCAL_BASE, "the selection follows the engine's id: {sel:?}");
        let c = r.rt.state.project.clip(sel[0]).unwrap();
        assert_eq!(c.notes().len(), 1);
        assert_eq!(r.fe.project().clips.len(), 4);
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
        // Mixed edits, then the engine agrees field by field.
        let keys = r.track("Keys").id;
        r.run(Command::SetVolume(keys, -9.0));
        r.run(Command::SetPan(keys, 0.3));
        r.run(Command::SetMute(bass, true));
        r.run(Command::NudgeTempo(2.0));
        r.run(Command::MoveClip { id: sel[0], start: 6 * BAR, track: bass });
        r.settle();
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
        assert_eq!(r.fe.project().tempo, 122);
    }

    #[test]
    fn undo_and_redo_go_to_the_engines_journal() {
        let mut r = Rig::new(song());
        let lead = r.track("Lead").id;
        r.run(Command::SelectTrack(lead));
        r.run(Command::Rename("Lead Renamed".into()));
        r.settle();
        assert_eq!(r.fe.project().tracks[2].name, "Lead Renamed");
        r.run(Command::Undo);
        r.settle();
        assert_eq!(r.fe.count("control.undo"), 1);
        assert_eq!(r.fe.project().tracks[2].name, "Lead");
        assert_eq!(r.rt.state.project.track(lead).unwrap().name, "Lead", "the model follows the engine's journal");
        assert!(r.rt.state.status.contains("Undo"), "{}", r.rt.state.status);
        r.run(Command::Redo);
        r.settle();
        assert_eq!(r.fe.count("control.redo"), 1);
        assert_eq!(r.rt.state.project.track(lead).unwrap().name, "Lead Renamed");
        assert!(r.rt.state.undo.iter().all(|(p, _, _)| p.tracks.is_empty()), "no project copies are kept for an engine's history");
    }

    #[test]
    fn a_refused_edit_is_undone_in_the_view_and_said() {
        let mut r = Rig::new(song());
        let keys = r.track("Keys").id;
        r.run(Command::SelectTrack(keys));
        // Another client removes the track; this UI renames it before it has heard.
        r.fe.apply("track.remove", json!({"track": "trk-2"})).unwrap();
        r.run(Command::Rename("Too late".into()));
        r.settle();
        assert!(r.rt.state.status.contains("refused"), "{}", r.rt.state.status);
        assert!(r.rt.state.project.track(keys).is_none(), "the engine's state wins");
        assert_eq!(r.rt.state.sel, Selection::None, "a selection of something gone is dropped");
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
    }

    #[test]
    fn strips_are_the_engines_channels_and_nothing_is_created_behind_the_users_back() {
        let mut p = song();
        // A track on the master, as in the engine's default project, and a pattern track.
        p.tracks[0].channel = Some("ch-0".into());
        p.channels.retain(|c| c.id != "ch-1");
        p.edit("track.add", &json!({"type": "pattern", "name": "Beat"})).unwrap();
        p.modified = false;
        let mut r = Rig::new(p);
        let bass = r.track("Bass");
        assert!(!bass.strip && bass.output.is_none(), "{bass:?}");
        assert_eq!(r.track("Beat").kind, TrackKind::Pattern);
        assert!(r.rt.state.project.lanes().any(|t| t.name == "Beat"), "every engine track type is shown");
        r.frames(5);
        assert_eq!(r.fe.count("mixer.add_channel") + r.fe.count("track.set_mixer_channel"), 0);
        assert!(!r.fe.modified(), "opening a project must not modify it");
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
    }

    #[test]
    fn frames_never_wait_for_the_engine() {
        let mut r = Rig::new(song());
        // The engine stops answering reads: frames go on at once, edits still show.
        r.fe.hold_replies(Some("track.overview"));
        r.link().store.full_resync("test");
        let keys = r.track("Keys").id;
        let mut worst = Duration::ZERO;
        for i in 0..30 {
            let t0 = Instant::now();
            if i == 5 {
                r.run(Command::SetVolume(keys, -12.0));
            }
            r.rt.frame(1.0 / 60.0);
            worst = worst.max(t0.elapsed());
        }
        assert!(worst < Duration::from_millis(100), "a frame took {worst:?}");
        assert_eq!(r.rt.state.project.track(keys).unwrap().volume_db, -12.0);
        r.fe.release_replies();
        r.settle();
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
    }
}
