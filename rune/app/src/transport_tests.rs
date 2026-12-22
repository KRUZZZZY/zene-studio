//! The transport on a live engine (Q050-508), headless, against the in-process fake engine: play,
//! stop, seek, tempo, loop and metronome go to the engine and show its state; another client's
//! changes reach the UI within two frames of the telemetry read or event that carries them; a
//! refusal reverts with a notice; the play head follows the engine's sub-tick position, round the
//! loop, without running away when the engine stops answering; the telemetry source falls back
//! to per-strip polling on an engine without `mixer.meters`; and transport keys work whenever
//! focus is not in a text field. The real-engine versions are in `real_transport_tests.rs`.

#[cfg(not(unix))]
#[test]
fn transport_tests_skipped_on_this_platform() {
    eprintln!("SKIPPED: the transport tests need the unix-socket transport; Windows is Q050-524");
}

#[cfg(unix)]
mod unix {
    use std::path::PathBuf;
    use std::sync::atomic::{AtomicU32, Ordering};
    use std::time::{Duration, Instant};

    use rune::{Env, Key, KeyEvent, Mods, Runtime};
    use serde_json::json;
    use zene_link::fake::project::FProject;
    use zene_link::fake::{FakeConfig, FakeEngine};
    use zene_link::{Session, SessionOptions};

    use crate::command::Command;
    use crate::engine::Engine;
    use crate::model::*;
    use crate::state::*;
    use crate::ui;
    use crate::zene::{ZeneEngine, empty_project};

    static N: AtomicU32 = AtomicU32::new(0);
    const T: Duration = Duration::from_secs(8);

    fn dir() -> PathBuf {
        let d = PathBuf::from(format!("/tmp/zt-{}-{}", std::process::id(), N.fetch_add(1, Ordering::SeqCst)));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        d
    }

    /// Two instrument tracks; Bass has a clip with notes over its first bar, Keys has an empty clip.
    pub fn song(tempo: i64) -> FProject {
        let mut p = FProject::with_tracks(&["Bass".to_string(), "Keys".to_string()], tempo);
        let c = p.edit("clip.add", &json!({"track": "trk-1", "position": 0, "length": 768, "name": "bass"})).unwrap().unwrap();
        let notes: Vec<_> = (0..16).map(|i| json!({"key": 40, "position": i * 48, "length": 46})).collect();
        p.edit("note.add_many", &json!({"clip": c["id"], "notes": notes})).unwrap();
        p.edit("clip.add", &json!({"track": "trk-2", "position": 0, "length": 192, "name": "empty"})).unwrap();
        p.modified = false;
        p
    }

    pub struct Rig {
        pub fe: FakeEngine,
        pub rt: Runtime<App>,
        pub d: PathBuf,
    }

    impl Rig {
        pub fn new(p: FProject) -> Rig {
            Rig::with(p, FakeConfig::default())
        }
        pub fn with(p: FProject, cfg: FakeConfig) -> Rig {
            let d = dir();
            let fe = FakeEngine::start_with(&d.join("e.sock"), cfg, p).unwrap();
            let opts = SessionOptions { log_dir: Some(d.join("logs")), state_poll: Duration::from_millis(50), reconnect_backoff: Duration::from_millis(20), ..Default::default() };
            let mut e = ZeneEngine::start(Session::attach(&fe.socket, opts));
            let model = e.take_reload().unwrap_or_else(empty_project);
            let mut app = App::with(model, Box::new(e));
            app.zoom_fit();
            let mut rt = Runtime::new(app, ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
            rt.on_key = Some(crate::on_key);
            rt.poll = Some(crate::poll);
            let mut r = Rig { fe, rt, d };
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
        pub fn until(&mut self, what: &str, f: impl Fn(&mut Rig) -> bool) {
            let t0 = Instant::now();
            while !f(self) {
                assert!(t0.elapsed() < T, "timed out waiting for {what}; status {:?}", self.rt.state.status);
                self.frames(1);
            }
        }
        /// The UI's play head in engine ticks.
        pub fn ui_ticks(&self) -> f64 {
            self.rt.state.engine.snapshot().position / crate::zene::TICK_SCALE as f64
        }
        pub fn key(&mut self, k: Key) {
            self.rt.key(KeyEvent { key: k, mods: Mods::default() });
            self.frames(1);
        }
        pub fn text(&mut self, t: &str) {
            for c in t.chars() {
                self.rt.key(KeyEvent { key: Key::Text(c.to_string()), mods: Mods::default() });
            }
            self.frames(1);
        }
        pub fn focus(&mut self, key: &str) {
            let k = key.to_string();
            self.rt.update(move |_, tx| tx.focus(k, true));
            self.frames(1);
        }
        /// Block (without frames) until telemetry has a sample READ after `t`; then the UI has
        /// two frames to show it.
        pub fn read_after(&mut self, t: Instant) {
            let t0 = Instant::now();
            while self.link().telemetry().sent_at.is_none_or(|s| s <= t) {
                assert!(t0.elapsed() < T, "no telemetry read after the change");
                std::thread::sleep(Duration::from_millis(2));
            }
        }
        pub fn fe_loop(&self) -> (bool, i64, i64) {
            let p = self.fe.project();
            (p.loop_enabled, p.loop_start, p.loop_end)
        }
        pub fn ui_loop(&self) -> Option<LoopRegion> {
            self.rt.state.project.loop_region
        }
        pub fn click_at(&mut self, x: f32, y: f32) {
            self.rt.pointer_move(x, y);
            self.rt.pointer_down(x, y);
            self.rt.pointer_up(x, y);
            self.frames(2);
        }
        pub fn ruler(&self) -> [f32; 4] {
            self.rt.presented("ruler").expect("the ruler").0
        }
    }

    #[test]
    fn play_stop_and_seek_show_at_once_then_follow_the_engine() {
        let mut r = Rig::new(song(120));
        // The telemetry thread takes its connection from the first frame's follow and polls for it
        // every 50 ms; until its first read the source is not known yet (""), which a slow runner
        // showed (hosted macOS, run 46217482540). Wait for that read (bounded), then check the source.
        r.until("the first telemetry sample", |r| r.link().telemetry().samples > 0);
        assert_eq!(r.link().telemetry_source(), "mixer.meters");
        // Play: the button shows it before any reply, the engine plays, the play head follows.
        r.run(Command::TogglePlay);
        assert!(r.rt.state.playing(), "shown at once");
        r.until("the engine playing", |r| r.fe.playing());
        r.until("the play head moving", |r| r.ui_ticks() > 20.0);
        let (ui, fe) = (r.ui_ticks(), r.fe.position());
        assert!((ui - fe).abs() < 12.0, "ui {ui} engine {fe}");
        // Seek while playing, from the keyboard (one bar on): drawn at once, the engine follows.
        let before = r.ui_ticks();
        r.key(Key::Text(".".into()));
        r.until("the engine past the seek", |r| r.fe.position() >= 192.0);
        assert!(r.ui_ticks() >= 192.0 && r.ui_ticks() > before);
        // Stop: the engine goes back to where play started (as the engine does); the UI shows that.
        r.key(Key::Text(" ".into()));
        r.until("stopped", |r| !r.fe.playing() && !r.rt.state.playing());
        r.until("the engine's stop position", |r| (r.ui_ticks() - r.fe.position()).abs() < 1e-6);
        // A ruler click seeks once, at the release (a seek is an undo step in the engine).
        let rr = r.ruler();
        let seeks = r.fe.count("transport.seek");
        let x = rr[0] + r.rt.state.tick_to_x((4 * BAR) as f64);
        r.click_at(x, rr[1] + rr[3] - 4.0);
        r.until("the engine at bar 5", |r| (r.fe.position() - 4.0 * 192.0).abs() < 1e-6);
        assert_eq!(r.fe.count("transport.seek"), seeks + 1, "one seek for the click");
        r.until("the UI at bar 5", |r| (r.ui_ticks() - 768.0).abs() < 1e-6);
        r.key(Key::Home);
        r.until("back at the start", |r| r.fe.position() == 0.0 && r.ui_ticks() == 0.0);
    }

    #[test]
    fn another_clients_transport_reaches_the_ui_within_two_frames_of_its_read_or_event() {
        let mut r = Rig::new(song(120));
        r.frames(3);
        // Play from elsewhere: no event exists for it; the next telemetry read carries it.
        let t = Instant::now();
        r.fe.apply("transport.play", json!({})).unwrap();
        r.read_after(t);
        r.frames(2);
        assert!(r.rt.state.playing(), "another client's play");
        // Seek from elsewhere while playing: a jump, not a rubber band.
        let t = Instant::now();
        r.fe.apply("transport.seek", json!({"ticks": 1000})).unwrap();
        r.read_after(t);
        r.frames(2);
        assert!((r.ui_ticks() - r.fe.position()).abs() < 12.0, "ui {} engine {}", r.ui_ticks(), r.fe.position());
        // Tempo from elsewhere: its event carries it.
        r.fe.apply("transport.set_tempo", json!({"bpm": 133})).unwrap();
        r.frames(2);
        assert_eq!(r.rt.state.project.tempo, 133.0);
        // The loop from elsewhere: its event states the whole loop.
        r.fe.apply("transport.loop_set", json!({"enabled": true, "start_ticks": 192, "end_ticks": 384})).unwrap();
        r.frames(2);
        assert_eq!(r.ui_loop(), Some(LoopRegion { enabled: true, start: 1920, end: 3840 }));
        let t = Instant::now();
        r.fe.apply("transport.stop", json!({})).unwrap();
        r.read_after(t);
        r.frames(2);
        assert!(!r.rt.state.playing(), "another client's stop");
    }

    #[test]
    fn refusals_revert_with_a_notice() {
        let mut r = Rig::new(song(120));
        // Play refused (as the engine refuses it without an audio device).
        r.fe.refuse(Some("transport.play"));
        r.run(Command::Play);
        assert!(r.rt.state.playing(), "optimistic");
        r.until("reverted", |r| !r.rt.state.playing() && r.rt.state.status.contains("refused transport.play"));
        r.fe.refuse(None);
        // A refused loop edit: the engine's loop comes back and the status says why.
        r.fe.refuse(Some("transport.loop_set"));
        r.run(Command::SetLoop { start: 2 * BAR, end: 4 * BAR });
        r.until("the loop reverted", |r| r.ui_loop() == Some(LoopRegion { enabled: false, start: 0, end: 1920 }) && r.rt.state.status.contains("transport.loop_set"));
        r.fe.refuse(None);
        // A refused tempo edit, likewise.
        r.fe.refuse(Some("transport.set_tempo"));
        r.run(Command::NudgeTempo(1.0));
        assert_eq!(r.rt.state.project.tempo, 121.0, "optimistic");
        r.until("the tempo reverted", |r| r.rt.state.project.tempo == 120.0 && r.rt.state.status.contains("transport.set_tempo"));
        // A refused seek lets the engine's position back in at once.
        r.fe.refuse(Some("transport.seek"));
        r.run(Command::Seek(3 * BAR));
        r.until("the seek reverted", |r| r.ui_ticks() == 0.0 && r.rt.state.status.contains("transport.seek"));
    }

    #[test]
    fn whole_bpm_is_the_rule_in_engine_mode() {
        let mut r = Rig::new(song(120));
        assert_eq!(r.rt.state.engine.tempo_rule(), TempoRule::ENGINE);
        assert_eq!(r.rt.state.tempo_edit.text, "120", "shown in whole BPM, no decimal");
        // Typed: a fractional value is refused with the reason and the text is kept.
        r.focus("tempo");
        r.rt.update(|s, _| s.tempo_edit = rune::TextEdit::new("120.5"));
        r.rt.state.tempo_edit.focused = true;
        r.focus("tempo");
        r.key(Key::Enter);
        assert!(r.rt.state.status.contains("whole BPM"), "{}", r.rt.state.status);
        assert_eq!(r.rt.state.tempo_edit.text, "120.5", "the entered value stays for correcting");
        assert_eq!(r.fe.project().tempo, 120);
        r.rt.update(|s, _| s.tempo_edit = rune::TextEdit::new("133"));
        r.rt.state.tempo_edit.focused = true;
        r.focus("tempo");
        r.key(Key::Enter);
        r.until("the engine at 133", |r| r.fe.project().tempo == 133);
        // Stepped by one, through the engine's range only.
        r.run(Command::NudgeTempo(1.0));
        r.until("134", |r| r.fe.project().tempo == 134);
        r.run(Command::SetTempo(1000.0));
        assert!(r.rt.state.status.contains("outside 10..999"), "{}", r.rt.state.status);
        assert_eq!(r.rt.state.project.tempo, 134.0);
    }

    #[test]
    fn the_loop_is_engine_state_played_round_saved_and_undone() {
        let mut r = Rig::new(song(600));
        // Typed in the inspector: start bar 2, end bar 3 (one bar), then L turns it on.
        for (field, text) in [("loop-end", "3"), ("loop-start", "2")] {
            let f = field.to_string();
            r.rt.update(move |s, _| {
                let e = if f == "loop-end" { &mut s.loop_end_edit } else { &mut s.loop_start_edit };
                *e = rune::TextEdit::new(text);
                e.focused = true;
            });
            r.focus(field);
            r.key(Key::Enter);
        }
        r.until("the engine's loop", |r| r.fe_loop() == (false, 192, 384));
        r.key(Key::Text("l".into()));
        r.until("loop on", |r| r.fe_loop() == (true, 192, 384) && r.ui_loop().is_some_and(|l| l.enabled));
        // Play from inside it: the engine stays inside across at least 3 wraps (600 BPM: a bar is 0.4 s), and so does the UI.
        r.run(Command::Seek(BAR + TPB));
        r.until("seeked", |r| r.fe.position() == 240.0);
        r.run(Command::Play);
        let t0 = Instant::now();
        let (mut wraps, mut last) = (0, 0.0);
        while t0.elapsed() < Duration::from_millis(1700) {
            r.frames(1);
            let (fe, ui) = (r.fe.position(), r.ui_ticks());
            assert!((192.0..384.0).contains(&fe), "engine outside the loop: {fe}");
            assert!((191.0..385.0).contains(&ui), "UI play head outside the loop: {ui}");
            if fe < last {
                wraps += 1;
            }
            last = fe;
        }
        assert!(wraps >= 3, "{wraps} wraps");
        r.run(Command::Stop);
        // Saved and reopened: the loop comes back with the project.
        let song_file = r.d.join("song.json");
        r.fe.apply("project.save", json!({"path": song_file})).unwrap();
        r.fe.apply("project.open", json!({"path": song_file})).unwrap();
        r.until("reread after the reopen", |r| r.link().store.stats.full_resyncs >= 1 && !r.link().busy());
        assert_eq!(r.ui_loop(), Some(LoopRegion { enabled: true, start: 1920, end: 3840 }));
        // A loop change from the UI, undone through the engine's journal.
        r.run(Command::SetLoop { start: 0, end: 2 * BAR });
        r.until("set", |r| r.fe_loop() == (true, 0, 384));
        r.run(Command::Undo);
        r.until("undone in the engine", |r| r.fe_loop() == (true, 192, 384) && r.ui_loop() == Some(LoopRegion { enabled: true, start: 1920, end: 3840 }));
        assert_eq!(r.fe.count("control.undo"), 1);
    }

    /// Wave-4 integration: the race behind three sightings of the test above timing out with "Nothing
    /// to undo in the engine's history". A step's journal event had arrived, its `control.undo_depth`
    /// reread had not, and the counts from before the step still said nothing could be undone.
    #[test]
    fn undo_right_after_an_edit_does_not_wait_for_the_reread_of_the_engines_counts() {
        let mut r = Rig::new(song(120));
        r.until("the first counts", |r| r.link().journal.depth.is_some_and(|d| !d.can_undo) && !r.link().busy());
        r.fe.hold_replies(Some("control.undo_depth"));
        r.run(Command::SetLoop { start: 0, end: 2 * BAR });
        r.until("set", |r| r.fe_loop().1 == 0 && r.fe_loop().2 == 384);
        // Long enough for the reply and the step's event to arrive; the counts' reread stays unanswered.
        r.frames(30);
        r.run(Command::Undo);
        assert!(r.rt.state.status.starts_with("Undo sent to the engine"), "{}", r.rt.state.status);
        r.until("undone in the engine", |r| r.fe.count("control.undo") == 1);
        r.fe.release_replies();
        r.frames(10);
        assert_eq!(r.fe.count("control.undo"), 1);
    }

    /// What the Redo control offers, and whether a press would act.
    fn redo_offer(r: &mut Rig) -> (bool, Option<String>) {
        let h = r.link().history().unwrap();
        (h.can_redo, h.redo_label)
    }

    #[test]
    fn redo_right_after_an_undo_does_not_wait_for_the_reread_of_the_engines_counts() {
        let mut r = Rig::new(song(120));
        r.until("the first counts", |r| r.link().journal.depth.is_some_and(|d| !d.can_redo) && !r.link().busy());
        r.run(Command::SetLoop { start: 0, end: 2 * BAR });
        r.until("set", |r| r.fe_loop().2 == 384 && r.link().journal.depth.is_some_and(|d| d.can_undo));
        assert_eq!(redo_offer(&mut r), (false, None));
        r.fe.hold_replies(Some("control.undo_depth"));
        r.run(Command::Undo);
        r.until("undone, reply and event read", |r| r.fe.count("control.undo") == 1 && !r.link().history.busy());
        r.frames(10);
        assert!(r.link().journal.depth.is_some_and(|d| !d.can_redo), "the counts are still those from before the undo");
        assert_eq!(redo_offer(&mut r), (true, Some("Set loop".into())), "the button offers it");
        r.run(Command::Redo);
        assert!(r.rt.state.status.starts_with("Redo sent to the engine"), "{}", r.rt.state.status);
        r.until("redone in the engine", |r| r.fe.count("control.redo") == 1 && !r.link().history.busy());
        assert_eq!(r.fe_loop().2, 384);
        // The one undone step is back: nothing is left to redo, whatever the old counts say.
        assert_eq!(redo_offer(&mut r), (false, None));
        r.run(Command::Redo);
        assert!(r.rt.state.status.starts_with("Nothing to redo"), "{}", r.rt.state.status);
        r.fe.release_replies();
        r.frames(10);
        assert_eq!((r.fe.count("control.undo"), r.fe.count("control.redo")), (1, 1));
    }

    #[test]
    fn an_undo_and_its_redo_pressed_in_one_frame_both_reach_the_engine_in_order() {
        let mut r = Rig::new(song(120));
        r.run(Command::SetLoop { start: 0, end: 2 * BAR });
        r.until("set", |r| r.fe_loop().2 == 384 && r.link().journal.depth.is_some_and(|d| d.can_undo) && !r.link().busy());
        r.run(Command::Undo);
        assert_eq!(redo_offer(&mut r), (true, Some("Set loop".into())));
        r.run(Command::Redo);
        assert!(r.rt.state.status.starts_with("Redo sent to the engine"), "{}", r.rt.state.status);
        r.until("both done", |r| r.fe.count("control.redo") == 1 && !r.link().history.busy());
        assert_eq!((r.fe.count("control.undo"), r.fe_loop().2), (1, 384));
    }

    #[test]
    fn a_redo_the_engine_dropped_is_not_offered_while_its_counts_are_reread() {
        // Another connection's edit, then this UI's own: each empties the engine's redo.
        for own in [false, true] {
            let mut r = Rig::new(song(120));
            r.run(Command::SetLoop { start: 0, end: 2 * BAR });
            r.until("set", |r| r.fe_loop().2 == 384 && r.link().journal.depth.is_some_and(|d| d.can_undo) && !r.link().busy());
            r.run(Command::Undo);
            r.until("redo counted", |r| r.link().journal.depth.is_some_and(|d| d.can_redo) && !r.link().busy());
            assert!(redo_offer(&mut r).0);
            r.fe.hold_replies(Some("control.undo_depth"));
            if own {
                // Not even a frame later: the edit is on its way and will drop the undone step.
                r.run(Command::SetLoop { start: 0, end: 3 * BAR });
            } else {
                r.fe.apply("track.rename", json!({"track": "trk-1", "name": "Low"})).unwrap();
                r.until("the event", |r| r.link().journal.describe().contains("Rename Track"));
            }
            assert!(r.link().journal.depth.is_some_and(|d| d.can_redo), "the counts are still the old ones");
            assert_eq!(redo_offer(&mut r), (false, None), "own edit: {own}");
            r.run(Command::Redo);
            assert!(r.rt.state.status.starts_with("Nothing to redo"), "{}", r.rt.state.status);
            r.frames(20);
            assert_eq!(redo_offer(&mut r), (false, None), "own edit: {own}");
            r.fe.release_replies();
            r.frames(10);
            assert_eq!(r.fe.count("control.redo"), 0);
        }
    }

    #[test]
    fn a_ruler_drag_sets_the_loop_once_at_its_end() {
        let mut r = Rig::new(song(120));
        let rr = r.ruler();
        let x = |r: &Rig, tick: i64| rr[0] + r.rt.state.tick_to_x(tick as f64);
        let (x0, x1) = (x(&r, 2 * BAR), x(&r, 6 * BAR));
        let y = rr[1] + 4.0;
        r.rt.pointer_move(x0, y);
        r.rt.pointer_down(x0, y);
        for i in 1..=8 {
            r.rt.pointer_move(x0 + (x1 - x0) * i as f32 / 8.0, y);
            r.frames(1);
        }
        assert_eq!(r.fe.count("transport.loop_set"), 0, "nothing reaches the engine during the drag");
        assert_eq!(r.ui_loop(), Some(LoopRegion { enabled: false, start: 2 * BAR, end: 6 * BAR }), "but it is drawn");
        r.rt.pointer_up(x1, y);
        r.until("one loop_set", |r| r.fe_loop() == (false, 384, 1152));
        r.frames(5);
        assert_eq!(r.fe.count("transport.loop_set"), 1);
        assert_eq!(r.rt.state.undo.last().map(|u| u.1), Some("Set loop"));
    }

    #[test]
    fn space_works_with_a_mixer_control_focused_but_never_from_a_text_field() {
        let mut r = Rig::new(song(120));
        // A fader has focus (S5 defect 4): Space plays and stops.
        let fader = r.rt.state.project.tracks.iter().find(|t| t.strip && t.kind == TrackKind::Instrument).map(|t| t.id).unwrap();
        r.focus(&format!("fader-{fader}"));
        r.key(Key::Text(" ".into()));
        r.until("playing from Space on a fader", |r| r.fe.playing());
        r.key(Key::Text(" ".into()));
        r.until("stopped", |r| !r.fe.playing());
        // L and Home reach the transport from the fader too.
        r.key(Key::Text("l".into()));
        r.until("loop on", |r| r.fe_loop().0);
        // In a text field (the tempo entry) Space, L and Home are text, never transport.
        r.rt.state.tempo_edit.focused = true;
        r.focus("tempo");
        let plays = r.fe.count("transport.play");
        let loops = r.fe.count("transport.loop_set");
        r.text(" l");
        r.key(Key::Home);
        r.frames(3);
        assert_eq!((r.fe.count("transport.play"), r.fe.count("transport.loop_set")), (plays, loops), "typing fired a transport key");
        assert!(r.rt.state.tempo_edit.text.contains(" l"), "the keys were typed: {:?}", r.rt.state.tempo_edit.text);
        // A focused button keeps Space as its press (the platform convention): the Loop button toggles.
        r.rt.state.tempo_edit.focused = false;
        r.focus("loop");
        r.key(Key::Text(" ".into()));
        r.until("the loop button pressed", |r| !r.fe_loop().0);
        assert_eq!(r.fe.count("transport.play"), plays);
    }

    #[test]
    fn meters_are_the_engines_and_the_metronome_switch_reports_what_the_engine_says() {
        let mut r = Rig::new(song(120));
        assert_eq!(r.rt.state.engine.snapshot().metronome, None, "the engine has not said");
        r.key(Key::Text("k".into()));
        r.until("metronome on", |r| r.fe.metronome() && r.rt.state.engine.snapshot().metronome == Some(true));
        r.run(Command::Play);
        let id = |r: &Rig, name: &str| r.rt.state.project.tracks.iter().find(|t| t.name == name).unwrap().id;
        let (bass, keys) = (id(&r, "Bass"), id(&r, "Keys"));
        r.until("the Bass strip moving", |r| r.rt.state.engine.snapshot().meter(bass).0 > 0.3);
        assert_eq!(r.rt.state.engine.snapshot().meter(keys).0, 0.0, "a channel no note feeds stays at rest");
        r.run(Command::Stop);
    }

    #[test]
    fn an_engine_without_mixer_meters_gets_per_strip_polling_and_the_status_says_so() {
        let mut r = Rig::with(song(120), FakeConfig { no_meters: true, ..Default::default() });
        r.until("the fallback", |r| r.link().telemetry_source() == "per-strip polling");
        r.until("said", |r| r.rt.state.status.contains("per-strip polling"));
        r.run(Command::Play);
        r.until("the play head moving", |r| r.ui_ticks() > 10.0);
        assert!(r.fe.count("mixer.strip_get") > 0);
        r.run(Command::Stop);
    }

    #[test]
    fn the_play_head_never_runs_away_while_the_engine_holds_its_answers() {
        let mut r = Rig::new(song(120));
        r.run(Command::Play);
        r.until("moving", |r| r.ui_ticks() > 10.0);
        // The engine stops answering the telemetry read for 500 ms (a save holding it, say).
        r.fe.hold_replies(Some("mixer.meters"));
        std::thread::sleep(Duration::from_millis(30));
        r.frames(1);
        let frozen_at = r.ui_ticks();
        let t0 = Instant::now();
        let mut worst = 0f64;
        while t0.elapsed() < Duration::from_millis(500) {
            r.frames(1);
            worst = worst.max(r.ui_ticks() - frozen_at);
        }
        // One poll period (8 ms) at 120 BPM is under one tick; allow two for the frame in flight.
        assert!(worst < 2.0, "the play head ran on {worst} ticks with no answers");
        r.fe.release_replies();
        r.until("following again", |r| (r.ui_ticks() - r.fe.position()).abs() < 12.0);
        r.run(Command::Stop);
    }
}
