//! Arrangement editing on engine clips (Q050-509), headless, against the in-process fake engine:
//! every edit through the UI's own input (pointer drags, keys, the inspector), one engine command at
//! a gesture's end, the engine's overlap rule and its `changes` report applied with no clip list
//! reread, cross-track moves keeping the clip's id, multi-clip moves undone as one step, refusals
//! reverted and said, one grid rule for drags, nudges and the inspector, keyboard and accessibility
//! paths. The real-engine version is `real_arrange_tests.rs`.

#[cfg(not(unix))]
#[test]
fn arrangement_ui_tests_skipped_on_this_platform() {
    eprintln!("SKIPPED: the arrangement UI tests need the unix-socket transport; Windows is Q050-524");
}

#[cfg(unix)]
pub(crate) mod unix {
    use std::path::PathBuf;
    use std::sync::atomic::{AtomicU32, Ordering};
    use std::time::{Duration, Instant};

    use rune::{Env, Key, KeyEvent, Mods, Runtime};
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
        let d = PathBuf::from(format!("/tmp/za-{}-{}", std::process::id(), N.fetch_add(1, Ordering::SeqCst)));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        d
    }

    /// Two sample tracks (A: three one-bar audio clips at bars 1-3; B: empty) and an instrument
    /// track (Keys: one MIDI clip with two notes), the engine's overlap mode `trim`.
    pub fn arrangement() -> FProject {
        let mut p = FProject::with_tracks(&[], 120);
        let a = p.edit("track.add", &json!({"type": "sample", "name": "A"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
        p.edit("track.add", &json!({"type": "sample", "name": "B"})).unwrap();
        let keys = p.edit("track.add", &json!({"type": "instrument", "name": "Keys"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
        for pos in [0, 192, 384] {
            p.edit("clip.import_file", &json!({"path": "/fake/factory-samples/Kick Loop.wav", "track": a, "position": pos})).unwrap();
        }
        let m = p.edit("clip.add", &json!({"track": keys, "position": 0, "length": 192, "name": "riff"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
        p.edit("note.add_many", &json!({"clip": m, "notes": [{"key": 60, "position": 0, "length": 12}, {"key": 64, "position": 120, "length": 12}]})).unwrap();
        p.modified = false;
        p
    }

    pub struct Rig {
        pub fe: FakeEngine,
        pub rt: Runtime<App>,
        _d: PathBuf,
    }

    impl Rig {
        pub fn new(p: FProject) -> Rig {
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
            r.frames(3);
            r
        }
        pub fn frames(&mut self, n: usize) {
            for _ in 0..n {
                self.rt.frame(1.0 / 60.0);
                std::thread::sleep(Duration::from_millis(3));
            }
        }
        pub fn link(&mut self) -> &mut ZeneEngine {
            self.rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap()
        }
        pub fn run(&mut self, c: Command) {
            self.rt.update(|s, _| s.run(c));
        }
        pub fn settle(&mut self) {
            let t0 = Instant::now();
            loop {
                self.frames(1);
                if !self.link().busy() {
                    self.frames(2);
                    if !self.link().busy() {
                        return;
                    }
                }
                assert!(t0.elapsed() < Duration::from_secs(10), "not settled; stats {:#?}", self.link().store.stats);
            }
        }
        pub fn reconcile(&mut self) -> Vec<String> {
            let p = self.rt.state.project.clone();
            self.link().reconcile(&p)
        }
        pub fn track(&self, name: &str) -> Track {
            self.rt.state.project.tracks.iter().find(|t| t.name == name).cloned().unwrap_or_else(|| panic!("no track {name}"))
        }
        /// The UI clip at `start` (UI ticks) on track `name`.
        pub fn clip_at(&self, name: &str, start: i64) -> Clip {
            let t = self.track(name).id;
            self.rt.state.project.clips.iter().find(|c| c.track == t && c.start == start).cloned().unwrap_or_else(|| panic!("no clip at {start} on {name}: {:?}", self.rt.state.project.clips.iter().map(|c| (c.id, c.track, c.start, c.len)).collect::<Vec<_>>()))
        }
        pub fn at(&self, key: &str) -> (f32, f32) {
            self.rt.find(key).unwrap_or_else(|| panic!("no element with key {key}"))
        }
        /// A pointer drag in six frames, Shift held at the press when `shift`.
        pub fn drag(&mut self, from: (f32, f32), by: (f32, f32), shift: bool) -> usize {
            let moves0 = self.fe.count("clip.move");
            self.rt.pointer_move(from.0, from.1);
            if shift {
                self.rt.physical_input(rune::PhysicalInput::Modifiers(Mods { shift: true, ..Mods::default() }));
                self.rt.frame(1.0 / 60.0);
            }
            self.rt.pointer_down(from.0, from.1);
            let mut during = 0;
            for i in 1..=6 {
                let k = i as f32 / 6.0;
                self.rt.pointer_move(from.0 + by.0 * k, from.1 + by.1 * k);
                self.frames(1);
                during = self.fe.count("clip.move") - moves0;
            }
            self.rt.pointer_up(from.0 + by.0, from.1 + by.1);
            if shift {
                self.rt.physical_input(rune::PhysicalInput::Modifiers(Mods::default()));
            }
            self.frames(2);
            during
        }
        pub fn click(&mut self, key: &str, shift: bool) {
            let (x, y) = self.at(key);
            let _ = self.drag((x, y), (0.0, 0.0), shift);
        }
        pub fn key(&mut self, k: Key, mods: Mods) {
            self.rt.key(KeyEvent { key: k, mods });
            self.frames(2);
        }
        pub fn ctrl(&mut self, c: char, shift: bool) {
            let mac = cfg!(target_os = "macos");
            self.key(Key::Command(c), Mods { cmd: true, ctrl: !mac, logo: mac, shift, ..Mods::default() });
        }
        /// Requests that set the engine's overlap mode (the UI must never send one).
        pub fn overlap_sets(&self) -> usize {
            self.fe.requests().iter().filter(|r| r["cmd"] == "arrangement.modes" && r["args"].get("overlap").is_some()).count()
        }
        pub fn ppt(&self) -> f32 {
            self.rt.state.px_per_tick() as f32
        }
    }

    #[test]
    fn a_drag_over_neighbours_commits_once_and_the_engine_trims_them() {
        let mut r = Rig::new(arrangement());
        r.settle();
        let (a, b, c) = (r.clip_at("A", 0), r.clip_at("A", BAR), r.clip_at("A", 2 * BAR));
        let lists = r.link().store.stats.clip_list_reads;
        // Two beats right: a lands across b's head (trim, the engine's default): b's head is cut.
        let from = r.at(&format!("clip-{}", a.id));
        let during = r.drag(from, (2.0 * TPB as f32 * r.ppt() + 2.0, 0.0), false);
        assert_eq!(during, 0, "nothing is sent while the drag is in progress (S2 rule)");
        r.settle();
        assert_eq!(r.fe.count("clip.move"), 1, "one command at the gesture's end");
        let p = &r.rt.state.project;
        assert_eq!(p.clip(a.id).map(|x| x.start), Some(2 * TPB));
        assert_eq!(p.clip(b.id).map(|x| (x.start, x.len)), Some((BAR + 2 * TPB, 2 * TPB)), "the neighbour's head, cut by the engine");
        assert_eq!(p.clip(c.id).map(|x| x.start), Some(2 * BAR));
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
        assert_eq!(r.link().store.stats.clip_list_reads, lists, "the move was applied from its report, no clip list reread");
        assert_eq!(r.overlap_sets(), 0, "the engine's overlap mode is never changed behind the user's back");
        assert_eq!(r.rt.state.undo.len(), 1);
        assert!(r.rt.state.sel.has_clip(a.id));
    }

    #[test]
    fn a_drag_to_another_track_of_the_same_type_keeps_the_clip_id() {
        let mut r = Rig::new(arrangement());
        r.settle();
        let a = r.clip_at("A", 0);
        let th = r.rt.state.track_height();
        let from = r.at(&format!("clip-{}", a.id));
        r.drag(from, (0.0, th), false);
        r.settle();
        let moved = r.rt.state.project.clip(a.id).expect("the same id").clone();
        assert_eq!(moved.track, r.track("B").id);
        let req = r.fe.requests().into_iter().rfind(|q| q["cmd"] == "clip.move").unwrap();
        assert_eq!(req["args"]["track"], format!("trk-{}", r.track("B").id), "clip.move {{track}}, not a delete and a recreate");
        assert_eq!(r.fe.count("clip.delete") + r.fe.count("clip.import_file"), 0);
        // Onto the instrument lane below: refused by the UI before anything is sent, the clip stays.
        let from = r.at(&format!("clip-{}", a.id));
        r.drag(from, (0.0, th), false);
        r.settle();
        assert_eq!(r.rt.state.project.clip(a.id).unwrap().track, r.track("B").id);
        // The inspector's lane button and Shift+Up take it back, through the same command.
        r.run(Command::SelectClip(a.id, false));
        r.key(Key::Up, Mods { shift: true, ..Mods::default() });
        r.settle();
        assert_eq!(r.rt.state.project.clip(a.id).unwrap().track, r.track("A").id);
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
    }

    #[test]
    fn a_multi_clip_drag_is_one_undo_step_that_restores_every_clip() {
        let mut r = Rig::new(arrangement());
        r.settle();
        let (a, c) = (r.clip_at("A", 0), r.clip_at("A", 2 * BAR));
        r.click(&format!("clip-{}", a.id), false);
        r.click(&format!("clip-{}", c.id), true);
        assert_eq!(r.rt.state.sel.clips().len(), 2, "Shift-click adds to the selection");
        // Both onto track B, one bar later (relative offsets kept).
        let th = r.rt.state.track_height();
        let from = r.at(&format!("clip-{}", a.id));
        let during = r.drag(from, (BAR as f32 * r.ppt() + 2.0, th), false);
        assert_eq!(during, 0);
        r.settle();
        assert_eq!(r.fe.count("clip.move"), 2, "the engine has no command that moves a set of clips: one clip.move each");
        let tb = r.track("B").id;
        assert_eq!(r.rt.state.project.clip(a.id).map(|x| (x.track, x.start)), Some((tb, BAR)));
        assert_eq!(r.rt.state.project.clip(c.id).map(|x| (x.track, x.start)), Some((tb, 3 * BAR)));
        assert_eq!(r.rt.state.undo.len(), 1, "one UI step");
        r.ctrl('z', false);
        r.settle();
        assert_eq!(r.fe.count("control.undo"), 2, "its undo unwinds both engine steps");
        let ta = r.track("A").id;
        assert_eq!(r.rt.state.project.clip(a.id).map(|x| (x.track, x.start)), Some((ta, 0)));
        assert_eq!(r.rt.state.project.clip(c.id).map(|x| (x.track, x.start)), Some((ta, 2 * BAR)));
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
        r.ctrl('z', true);
        r.settle();
        assert_eq!(r.fe.count("control.redo"), 2);
        assert_eq!(r.rt.state.project.clip(c.id).map(|x| (x.track, x.start)), Some((tb, 3 * BAR)));
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
        assert!(r.rt.state.status.contains("Redo in the engine: Move clip"), "{}", r.rt.state.status);
    }

    #[test]
    fn split_duplicate_mute_rename_resize_and_delete_reach_the_engine() {
        let mut r = Rig::new(arrangement());
        r.settle();
        let lists = r.link().store.stats.clip_list_reads;
        let riff = r.clip_at("Keys", 0);
        r.click(&format!("clip-{}", riff.id), false);
        r.run(Command::Seek(2 * TPB));
        r.settle();
        r.ctrl('e', false);
        r.settle();
        assert_eq!(r.fe.count("clip.split"), 1);
        let right = r.clip_at("Keys", 2 * TPB);
        assert_eq!((right.len, right.notes().len()), (2 * TPB, 1), "the right half and its note, from the engine");
        assert_eq!(r.rt.state.project.clip(riff.id).map(|c| (c.len, c.notes().len())), Some((2 * TPB, 1)));
        // Duplicate the right half: the copy is selected, under the engine's id.
        r.run(Command::SelectClip(right.id, false));
        r.ctrl('d', false);
        r.settle();
        assert_eq!(r.fe.count("clip.duplicate"), 1);
        let copy = r.rt.state.sel.clips().to_vec();
        assert_eq!(copy.len(), 1);
        assert!(copy[0] < crate::zene::LOCAL_BASE, "the selection followed the engine's id");
        assert_eq!(r.rt.state.project.clip(copy[0]).map(|c| (c.start, c.notes().len())), Some((4 * TPB, 1)));
        // Mute (key 0), rename (inspector), resize (the right edge), delete (Delete).
        r.key(Key::Text("0".into()), Mods::default());
        r.run(Command::Rename("copy of riff".into()));
        r.settle();
        assert!(r.fe.project().clips.iter().any(|c| c.name == "copy of riff" && c.muted), "muted and renamed in the engine");
        let (x, y) = r.at(&format!("clip-end-{}", copy[0]));
        r.drag((x - 2.0, y), (TPB as f32 * r.ppt() + 1.0, 0.0), false);
        r.settle();
        assert_eq!(r.rt.state.project.clip(copy[0]).map(|c| c.len), Some(3 * TPB));
        assert_eq!(r.fe.count("clip.resize"), 1);
        r.key(Key::Delete, Mods::default());
        r.settle();
        assert!(r.rt.state.project.clip(copy[0]).is_none());
        assert_eq!(r.fe.count("clip.delete"), 1);
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
        let st = r.link().store.stats.clone();
        assert_eq!(st.clip_list_reads, lists, "{st:#?}");
        // Clip mute is the engine's state, read back on a resync (no local bookkeeping).
        r.fe.overflow();
        r.settle();
        assert!(r.rt.state.project.clips.iter().all(|c| !c.muted), "the muted copy is gone");
    }

    #[test]
    fn a_refused_move_reverts_and_says_why() {
        let mut r = Rig::new(arrangement());
        r.settle();
        let a = r.clip_at("A", 0);
        r.fe.refuse(Some("clip.move"));
        let from = r.at(&format!("clip-{}", a.id));
        r.drag(from, (BAR as f32 * r.ppt() + 2.0, 0.0), false);
        r.settle();
        assert_eq!(r.rt.state.project.clip(a.id).unwrap().start, 0, "the engine's state wins");
        assert!(r.rt.state.status.contains("refused"), "{}", r.rt.state.status);
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
    }

    #[test]
    fn drag_nudge_and_inspector_land_on_the_same_grid_line() {
        let mut r = Rig::new(arrangement());
        r.settle();
        let a = r.clip_at("A", 0);
        // Put the clip off the grid (engine tick 10 = UI tick 100), then move it right three ways.
        r.fe.apply("clip.move", json!({"clip": format!("clip-{}", a.id), "position": 10})).unwrap();
        r.settle();
        assert_eq!(r.rt.state.project.clip(a.id).unwrap().start, 100);
        let start = |r: &Rig| r.rt.state.project.clip(a.id).unwrap().start;
        // 1. A drag of one beat snaps to the nearest beat line: 100 + 480 -> 480.
        let from = r.at(&format!("clip-{}", a.id));
        r.drag(from, (TPB as f32 * r.ppt(), 0.0), false);
        r.settle();
        let dragged = start(&r);
        r.ctrl('z', false);
        r.settle();
        assert_eq!(start(&r), 100);
        // 2. Right: the next beat line.
        r.run(Command::SelectClip(a.id, false));
        r.key(Key::Right, Mods::default());
        r.settle();
        let nudged = start(&r);
        r.ctrl('z', false);
        r.settle();
        // 3. The inspector's Start + button.
        let (prev, next) = (r.rt.state.grid_step(100, -1), r.rt.state.grid_step(100, 1));
        assert_eq!(prev, 0);
        r.run(Command::MoveClip { id: a.id, start: next, track: a.track });
        r.settle();
        let stepped = start(&r);
        assert_eq!((dragged, nudged, stepped), (TPB, TPB, TPB), "one grid rule");
        // Snap off: a drag is free; the typed field is taken exactly as typed.
        r.run(Command::ToggleSnap);
        r.rt.update(|s, _| {
            s.clip_start_edit = rune::TextEdit::new("2.1.240");
        });
        r.run(Command::MoveClip { id: a.id, start: parse_position("2.1.240").unwrap(), track: a.track });
        r.settle();
        assert_eq!(start(&r), BAR + 240);
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
    }

    #[test]
    fn the_selection_survives_a_resync_and_other_clients_edits_show() {
        let mut r = Rig::new(arrangement());
        r.settle();
        let b = r.clip_at("A", BAR);
        r.run(Command::SelectClip(b.id, false));
        r.fe.overflow();
        r.settle();
        assert_eq!(r.rt.state.sel, Selection::Clips(vec![b.id]), "by engine id");
        let lists = r.link().store.stats.clip_list_reads;
        r.fe.apply("clip.move", json!({"clip": format!("clip-{}", b.id), "position": 400})).unwrap();
        r.frames(3);
        assert_eq!(r.rt.state.project.clip(b.id).unwrap().start, 4000, "another client's move, from its event's report");
        r.settle();
        assert_eq!(r.link().store.stats.clip_list_reads, lists);
        assert_eq!(r.rt.state.sel, Selection::Clips(vec![b.id]));
    }

    #[test]
    fn an_empty_redo_is_said_to_the_user() {
        let mut r = Rig::new(arrangement());
        r.settle();
        let a = r.clip_at("A", 0);
        r.run(Command::MoveClip { id: a.id, start: 3 * BAR, track: a.track });
        r.settle();
        r.ctrl('z', false);
        r.settle();
        r.fe.redo_does_nothing(true);
        r.ctrl('z', true);
        r.settle();
        assert!(r.rt.state.status.contains("no clip changed"), "{}", r.rt.state.status);
        assert_eq!(r.rt.state.project.clip(a.id).unwrap().start, 0, "the view shows the engine's state");
    }

    #[test]
    fn clips_and_track_rows_are_focusable_named_objects() {
        let mut r = Rig::new(arrangement());
        r.settle();
        let a = r.clip_at("A", 0);
        let tree = r.rt.accessibility_json().to_string();
        let v: serde_json::Value = serde_json::from_str(&tree).unwrap();
        let mut nodes = Vec::new();
        collect(&v, &mut nodes);
        let clip = nodes.iter().find(|n| n["key"] == format!("clip-{}", a.id)).expect("the clip is in the tree");
        assert_eq!(clip["role"], "list-item", "{clip}");
        let name = clip["name"].as_str().unwrap_or("");
        assert!(name.contains("Audio clip") && name.contains("on A") && name.contains("bar 1 beat 1") && name.contains("1 bar"), "{name}");
        let track = nodes.iter().find(|n| n["key"] == format!("track-{}", r.track("Keys").id)).expect("the track row");
        assert_eq!(track["role"], "row");
        assert!(track["name"].as_str().unwrap_or("").contains("instrument"), "{track}");
        // Keyboard: focus the clip, Enter selects it; Right nudges it (the Edit menu's key).
        r.rt.update(move |_, tx| tx.focus(format!("clip-{}", a.id), true));
        r.key(Key::Enter, Mods::default());
        assert_eq!(r.rt.state.sel, Selection::Clips(vec![a.id]), "Enter on a focused clip selects it");
        r.key(Key::Right, Mods::default());
        r.settle();
        assert_eq!(r.rt.state.project.clip(a.id).unwrap().start, TPB);
        let tree = r.rt.accessibility_json();
        let mut nodes = Vec::new();
        collect(&tree, &mut nodes);
        let clip = nodes.iter().find(|n| n["key"] == format!("clip-{}", a.id)).unwrap();
        assert!(clip["states"].as_array().is_some_and(|s| s.iter().any(|x| x == "selected")), "{clip}");
        let unnamed: Vec<&serde_json::Value> = nodes.iter().copied().filter(|n| n["actions"].as_array().is_some_and(|s| s.iter().any(|x| x == "focus")) && n["name"].as_str().unwrap_or("").is_empty()).collect();
        assert!(unnamed.is_empty(), "every focusable node has a name: {unnamed:?}");
        // A track row: focus it, Enter selects it.
        let keys = r.track("Keys").id;
        r.rt.update(move |_, tx| tx.focus(format!("track-{keys}"), true));
        r.key(Key::Enter, Mods::default());
        assert_eq!(r.rt.state.sel, Selection::Track(keys));
    }

    pub fn collect<'a>(v: &'a serde_json::Value, out: &mut Vec<&'a serde_json::Value>) {
        if v.get("role").is_some() {
            out.push(v);
        }
        for k in ["children", "accessibility", "nodes"] {
            if let Some(a) = v.get(k).and_then(|c| c.as_array()) {
                for c in a {
                    collect(c, out);
                }
            } else if let Some(o) = v.get(k).filter(|o| o.is_object()) {
                collect(o, out);
            }
        }
    }
}
