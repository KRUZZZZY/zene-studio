//! Deterministic project-store tests (Q050-507 acceptance 2-4): the store against the in-process
//! fake engine, driven frame by frame as the UI drives it. Linux and macOS; on Windows the file
//! compiles to one test that says why it did not run (unix-socket transport only until Q050-524).
//!
//! Each case names the rule it holds the store to: initial snapshot, incremental changes from
//! another connection, a reply replacing an optimistic overlay (and a refusal reverting it), a late
//! reply, a late event, a stale reread, duplicate and stale events, reconnect, events overflow,
//! malformed lines, protocol mismatch and a bounded backlog under a flood.

#[cfg(not(unix))]
#[test]
fn store_tests_skipped_on_this_platform() {
    eprintln!("SKIPPED: the store tests need the unix-socket transport; the Windows named-pipe transport is Q050-524");
}

#[cfg(unix)]
mod unix {
    use std::path::{Path, PathBuf};
    use std::sync::atomic::{AtomicU32, Ordering};
    use std::time::{Duration, Instant};

    use serde_json::json;
    use zene_link::fake::project::FProject;
    use zene_link::fake::{FakeConfig, FakeEngine};
    use zene_link::store::model::EProject;
    use zene_link::store::{Change, NoteData, Phase, ProjectStore};
    use zene_link::{Session, SessionOptions, Status};

    const T: Duration = Duration::from_secs(10);
    static N: AtomicU32 = AtomicU32::new(0);

    fn dir() -> PathBuf {
        let d = PathBuf::from(format!("/tmp/zs-{}-{}", std::process::id(), N.fetch_add(1, Ordering::SeqCst)));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        d
    }

    fn opts(d: &Path) -> SessionOptions {
        SessionOptions { log_dir: Some(d.join("logs")), state_poll: Duration::from_secs(60), reconnect_backoff: Duration::from_millis(20), ..Default::default() }
    }

    /// A project of `tracks` instrument tracks, each with `clips` MIDI clips of `notes` notes.
    fn song(tracks: usize, clips: usize, notes: usize) -> FProject {
        let names: Vec<String> = (0..tracks).map(|i| format!("Track {i}")).collect();
        let mut p = FProject::with_tracks(&names, 120);
        for t in p.tracks.clone() {
            for c in 0..clips {
                let r = p.edit("clip.add", &json!({"track": t.id, "position": c as i64 * 192, "length": 192, "name": format!("{} c{c}", t.name)})).unwrap().unwrap();
                let list: Vec<_> = (0..notes).map(|n| json!({"key": 48 + (n % 24) as i64, "position": (n * 12 % 192) as i64, "length": 12, "velocity": 100})).collect();
                p.edit("note.add_many", &json!({"clip": r["id"], "notes": list})).unwrap();
            }
        }
        p.modified = false;
        p
    }

    struct Rig {
        fe: FakeEngine,
        s: Session,
        st: ProjectStore,
        frames: u64,
        _d: PathBuf,
    }

    impl Rig {
        fn new(p: FProject) -> Rig {
            Rig::with(p, FakeConfig::default())
        }
        fn with(p: FProject, cfg: FakeConfig) -> Rig {
            let d = dir();
            let fe = FakeEngine::start_with(&d.join("e.sock"), cfg, p).unwrap();
            let s = Session::attach(&fe.socket, opts(&d));
            Rig { fe, s, st: ProjectStore::default(), frames: 0, _d: d }
        }
        /// One UI frame: tick the session, take completions and events, send reads.
        fn frame(&mut self) {
            self.s.tick();
            self.st.drive(&mut self.s, |c| panic!("a completion that is not the store's: {c:?}"));
            if let Some(c) = self.s.connection().cloned() {
                self.st.pump(&c);
            }
            self.frames += 1;
            std::thread::sleep(Duration::from_millis(2));
        }
        fn frames(&mut self, n: usize) {
            for _ in 0..n {
                self.frame();
            }
        }
        /// Frames until the store is loaded, settled and idle, and agrees with the fake.
        fn settle(&mut self) {
            let t0 = Instant::now();
            loop {
                self.frame();
                let idle = self.st.phase() == Phase::Ready && self.st.settled() && self.st.reads_in_flight() == 0 && self.st.dirty_len() == 0 && self.st.overlays_len() == 0;
                if idle && same(&self.st.view(), &self.fe.project()).is_empty() {
                    return;
                }
                assert!(t0.elapsed() < T, "not settled: phase {:?} settled {} reads {} dirty {} overlays {}; differences {:?}; status {:?}", self.st.phase(), self.st.settled(), self.st.reads_in_flight(), self.st.dirty_len(), self.st.overlays_len(), same(&self.st.view(), &self.fe.project()), self.s.status());
            }
        }
        fn until(&mut self, what: &str, f: impl Fn(&Rig) -> bool) {
            let t0 = Instant::now();
            while !f(self) {
                assert!(t0.elapsed() < T, "timed out waiting for {what}; stats {:#?}", self.st.stats);
                self.frame();
            }
        }
        fn conn(&self) -> zene_link::Connection {
            self.s.connection().unwrap().clone()
        }
        fn send(&mut self, c: Change) -> u64 {
            let conn = self.conn();
            self.st.send(&conn, c).unwrap()
        }
        fn volume(&self, ch: &str) -> f64 {
            self.st.view().channel(ch).unwrap().volume
        }
    }

    /// Every difference between what the store shows and the fake's project, entity by entity.
    fn same(v: &EProject, f: &FProject) -> Vec<String> {
        let mut out = Vec::new();
        if v.transport.tempo != f.tempo as f64 {
            out.push(format!("tempo {} vs {}", v.transport.tempo, f.tempo));
        }
        let l = &v.loop_region;
        if (l.enabled, l.start, l.end) != (f.loop_enabled, f.loop_start, f.loop_end) {
            out.push(format!("loop {l:?} vs {} [{}, {})", f.loop_enabled, f.loop_start, f.loop_end));
        }
        let vt: Vec<(&str, &str, bool, bool, Option<&str>)> = v.tracks.iter().map(|t| (t.id.as_str(), t.name.as_str(), t.muted, t.soloed, t.channel.as_deref())).collect();
        let ft: Vec<(&str, &str, bool, bool, Option<&str>)> = f.tracks.iter().map(|t| (t.id.as_str(), t.name.as_str(), t.muted, t.soloed, t.channel.as_deref())).collect();
        if vt != ft {
            out.push(format!("tracks {vt:?} vs {ft:?}"));
        }
        let vc: Vec<(&str, &str, String, String)> = v.channels.iter().map(|c| (c.id.as_str(), c.name.as_str(), format!("{:.4}", c.volume), format!("{:.4}", c.pan))).collect();
        let fc: Vec<(&str, &str, String, String)> = f.channels.iter().map(|c| (c.id.as_str(), c.name.as_str(), format!("{:.4}", c.volume), format!("{:.4}", c.pan))).collect();
        if vc != fc {
            out.push(format!("channels {vc:?} vs {fc:?}"));
        }
        let mut fclips: Vec<(&str, &str, i64, i64)> = f.clips.iter().map(|c| (c.id.as_str(), c.track.as_str(), c.start, c.length)).collect();
        let mut vclips: Vec<(&str, &str, i64, i64)> = v.clips.iter().map(|c| (c.id.as_str(), c.track.as_str(), c.start, c.length)).collect();
        fclips.sort();
        vclips.sort();
        if vclips != fclips {
            out.push(format!("clips {vclips:?} vs {fclips:?}"));
        }
        for c in &f.clips {
            let mut fnotes: Vec<(&str, i64, i64, i64, i64)> = f.notes.iter().filter(|n| n.clip == c.id).map(|n| (n.id.as_str(), n.position, n.length, n.key, n.velocity)).collect();
            let mut vnotes: Vec<(&str, i64, i64, i64, i64)> = v.notes_of(&c.id).iter().map(|n| (n.id.as_str(), n.position, n.length, n.key, n.velocity)).collect();
            fnotes.sort();
            vnotes.sort();
            if fnotes != vnotes {
                out.push(format!("notes of {}: {} vs {}", c.id, vnotes.len(), fnotes.len()));
            }
        }
        out
    }

    #[test]
    fn the_initial_snapshot_is_the_engines_project() {
        let mut r = Rig::new(song(4, 3, 10));
        assert_eq!(r.st.phase(), Phase::Empty, "nothing is read before the first frame");
        r.settle();
        let v = r.st.view();
        assert_eq!((v.tracks.len(), v.clips.len(), v.note_count()), (4, 12, 120));
        assert!(r.st.time_to_first_model().is_some());
        assert_eq!(r.st.stats.full_resyncs, 0);
        // The snapshot is bounded: one read per scope (7: the loop, every clip's state and every
        // device chain (Q050-511) included, + 4 tracks + 12 clips), probes aside.
        assert_eq!(r.st.stats.reads_sent, 23, "{:#?}", r.st.stats);
        assert_eq!(r.st.stats.clip_state_reads, 1, "every clip's mute and source in one arrangement.get_state");
        assert_eq!(v.loop_region, zene_link::store::model::ELoop { enabled: false, start: 0, end: 192, known: true }, "the engine's default loop");
        assert!(r.st.stats.peak_reads_in_flight <= 32);
    }

    #[test]
    fn changes_from_another_connection_arrive_within_two_frames() {
        let mut r = Rig::new(song(2, 1, 4));
        r.settle();
        let reads = r.st.stats.reads_sent;
        // Absolute sets: applied from the event itself, no reread.
        r.fe.apply("track.rename", json!({"track": "trk-1", "name": "Renamed elsewhere"})).unwrap();
        r.fe.apply("mixer.set_volume", json!({"channel": "ch-2", "volume": 0.25})).unwrap();
        r.fe.apply("transport.set_tempo", json!({"bpm": 97})).unwrap();
        r.frames(2);
        let v = r.st.view();
        assert_eq!(v.track("trk-1").unwrap().name, "Renamed elsewhere");
        assert_eq!(v.channel("ch-2").unwrap().volume, 0.25);
        assert_eq!(v.transport.tempo, 97.0);
        assert_eq!(r.st.stats.reads_sent, reads, "absolute sets need no reread");
        // Structural: the scope is reread (one read, then visible).
        let clip = r.fe.apply("clip.add", json!({"track": "trk-2", "position": 384, "length": 96, "name": "elsewhere"})).unwrap()["id"].as_str().unwrap().to_string();
        r.fe.apply("note.add", json!({"clip": clip, "key": 70, "position": 0, "length": 12})).unwrap();
        r.frames(3);
        assert!(r.st.view().clip(&clip).is_some(), "{:#?}", r.st.stats);
        r.settle();
        assert_eq!(r.st.view().notes_of(&clip).len(), 1);
    }

    #[test]
    fn a_reply_replaces_the_overlay_and_a_refusal_reverts_it() {
        let mut r = Rig::new(song(2, 1, 2));
        r.settle();
        r.send(Change::ChannelVolume { channel: "ch-1".into(), volume: 0.5 });
        assert_eq!(r.volume("ch-1"), 0.5, "shown at once, before any reply");
        assert_eq!(r.st.base().channel("ch-1").unwrap().volume, 1.0);
        r.settle();
        assert_eq!(r.st.base().channel("ch-1").unwrap().volume, 0.5, "confirmed into the engine's state");
        assert!(r.st.stats.overlays_retired_by_echo >= 1);
        // The engine normalises: the reply's value wins over what was asked.
        r.send(Change::ChannelVolume { channel: "ch-1".into(), volume: 3.0 });
        r.settle();
        assert_eq!(r.volume("ch-1"), 2.0);
        // A refusal: the overlay goes, the view shows the engine again, a notice says why.
        r.send(Change::TrackName { track: "trk-404".into(), name: "ghost".into() });
        r.send(Change::TrackName { track: "trk-1".into(), name: "kept".into() });
        r.settle();
        assert_eq!(r.st.view().track("trk-1").unwrap().name, "kept");
        let n = r.st.take_notices();
        assert!(n.iter().any(|n| n.contains("track.rename") && n.contains("trk-404")), "{n:?}");
        assert_eq!(r.st.stats.edit_errors, 1);
        // Creation: the clip shows under a local id, then under the engine's, and its notes follow.
        let notes: Vec<(u32, NoteData)> = (0..3).map(|i| (900 + i, NoteData { position: i as i64 * 12, length: 12, key: 60 + i as i64, velocity: 90 })).collect();
        r.send(Change::ClipAdd { local: 77, track: "trk-2".into(), start: 960, length: 192, name: "new".into(), notes, muted: false });
        assert!(r.st.view().clip("~77").is_some());
        r.settle();
        let id = r.st.resolved(77).expect("named").to_string();
        assert!(r.st.view().clip(&id).is_some() && r.st.view().clip("~77").is_none());
        assert_eq!(r.st.view().notes_of(&id).len(), 3);
        let remaps = r.st.take_remaps();
        assert!(remaps.contains(&(77, id.clone())) && remaps.iter().filter(|(l, _)| (900..903).contains(l)).count() == 3, "{remaps:?}");
    }

    #[test]
    fn own_note_edits_apply_from_their_reply_and_a_no_op_or_early_event_waits_for_nothing() {
        use zene_link::store::{NOOP_OUTCOME, NoteEdit};
        let mut r = Rig::new(song(1, 1, 2));
        r.settle();
        let clip = r.st.view().clips[0].id.clone();
        let n0 = r.st.view().notes_of(&clip)[0].clone();
        let lists = r.fe.count("note.list");
        // An edit: shown at once, applied from the reply, its own event skipped: no note.list.
        r.send(Change::NoteEdit { clip: clip.clone(), edits: vec![NoteEdit { note: n0.id.clone(), key: Some(70), ..Default::default() }] });
        assert_eq!(r.st.view().notes_of(&clip).iter().find(|n| n.id == n0.id).unwrap().key, 70);
        r.settle();
        assert_eq!(r.fe.count("note.list"), lists, "{:#?}", r.st.stats);
        assert_eq!((r.st.stats.notes_from_reply, r.st.stats.echoes_skipped >= 1), (1, true));
        // An add: the reply names the note; still no reread.
        r.send(Change::NoteAdd { clip: clip.clone(), notes: vec![(5, NoteData { position: 100, length: 12, key: 72, velocity: 90 })] });
        r.settle();
        assert_eq!(r.fe.count("note.list"), lists);
        assert!(r.st.resolved(5).is_some_and(|id| r.st.view().notes_of(&clip).iter().any(|n| n.id == id)));
        // A no-op (the note already has key 70): edited 0, no event; the overlay goes at the reply
        // and its outcome says it made no undo step.
        r.st.take_outcomes();
        let seq = r.fe.seq();
        let id = r.send(Change::NoteEdit { clip: clip.clone(), edits: vec![NoteEdit { note: n0.id.clone(), key: Some(70), ..Default::default() }] });
        r.until("the reply", |r| r.st.overlays_len() == 0);
        assert_eq!(r.fe.seq(), seq, "no event");
        assert_eq!(r.st.stats.note_noops, 1);
        assert!(r.st.take_outcomes().contains(&(id, Some(NOOP_OUTCOME.to_string()))));
        // The event before the reply: recognised, not applied twice, nothing reread.
        r.fe.hold_replies(Some("note.remove"));
        r.send(Change::NoteRemove { clip: clip.clone(), notes: vec![n0.id.clone()] });
        r.frames(4);
        r.fe.release_replies();
        r.fe.hold_replies(None);
        r.settle();
        assert!(r.st.view().notes_of(&clip).iter().all(|n| n.id != n0.id));
        assert_eq!(r.fe.count("note.list"), lists, "{:#?}", r.st.stats);
        // Another client's note edit is still read (its arguments are a request, not the result).
        r.fe.apply("note.edit", json!({"clip": clip, "edits": [{"note": r.st.view().notes_of(&clip)[0].id, "velocity": 10}]})).unwrap();
        r.settle();
        assert_eq!(r.fe.count("note.list"), lists + 1);
    }

    #[test]
    fn the_loop_is_engine_state_set_refused_followed_and_undone() {
        use zene_link::store::model::ELoop;
        let mut r = Rig::new(song(1, 1, 2));
        r.settle();
        let lp = |r: &Rig| r.st.view().loop_region.clone();
        // Set: shown at once, confirmed by the reply, retired by its echo.
        r.send(Change::Loop { enabled: true, start: 192, end: 576 });
        assert_eq!(lp(&r), ELoop { enabled: true, start: 192, end: 576, known: true });
        r.settle();
        assert_eq!((r.fe.project().loop_enabled, r.fe.project().loop_start, r.fe.project().loop_end), (true, 192, 576));
        // Refused (end before start): reverted to the engine's loop, and said.
        r.send(Change::Loop { enabled: true, start: 576, end: 192 });
        r.settle();
        assert_eq!(lp(&r), ELoop { enabled: true, start: 192, end: 576, known: true });
        let n = r.st.take_notices();
        assert!(n.iter().any(|n| n.contains("transport.loop_set") && n.contains("refused rather than swapped")), "{n:?}");
        // Another client's loop arrives from its event alone, within two frames, without a reread.
        let reads = r.st.stats.reads_sent;
        r.fe.apply("transport.loop_set", json!({"enabled": false, "start_ticks": 0, "end_ticks": 96})).unwrap();
        r.frames(2);
        assert_eq!(lp(&r), ELoop { enabled: false, start: 0, end: 96, known: true });
        assert_eq!(r.st.stats.reads_sent, reads);
        // ... and a partial one (the engine echoes the arguments it got) is reread.
        r.fe.apply("transport.loop_set", json!({"enabled": true})).unwrap();
        r.settle();
        assert!(lp(&r).enabled);
        // Undo in the engine: a full resync puts the loop back as the engine has it.
        r.fe.apply("control.undo", json!({})).unwrap();
        r.settle();
        assert_eq!(lp(&r), ELoop { enabled: false, start: 0, end: 96, known: true });
    }

    #[test]
    fn a_late_reply_does_not_put_back_what_a_newer_change_replaced() {
        let mut r = Rig::new(song(1, 0, 0));
        r.settle();
        r.fe.hold_replies(Some("track.rename"));
        r.send(Change::TrackName { track: "trk-1".into(), name: "Mine".into() });
        r.frames(3);
        // Another client renames it after the engine ran mine; my reply is still held back.
        r.fe.apply("track.rename", json!({"track": "trk-1", "name": "Theirs"})).unwrap();
        r.frames(3);
        assert_eq!(r.st.view().track("trk-1").unwrap().name, "Mine", "my edit is pending: it shows until answered");
        r.fe.release_replies();
        r.settle();
        assert_eq!(r.st.view().track("trk-1").unwrap().name, "Theirs", "the engine ran theirs last");
    }

    #[test]
    fn late_events_never_show_stale_values() {
        let mut r = Rig::new(song(1, 0, 0));
        r.settle();
        // Two edits whose echoes arrive after both replies.
        r.fe.hold_events(true);
        r.send(Change::ChannelVolume { channel: "ch-1".into(), volume: 0.3 });
        r.send(Change::ChannelVolume { channel: "ch-1".into(), volume: 0.6 });
        r.frames(3);
        assert_eq!(r.volume("ch-1"), 0.6);
        r.fe.flush_events_n(1);
        r.frames(2);
        assert_eq!(r.volume("ch-1"), 0.6, "the first echo retires the first edit only");
        r.fe.hold_events(false);
        r.settle();
        assert_eq!(r.st.stats.echoes_matched, 2);
        // An event older than a reread that already covered it is not applied again.
        r.fe.hold_events(true);
        r.fe.apply("mixer.set_volume", json!({"channel": "ch-1", "volume": 0.2})).unwrap();
        r.fe.apply("mixer.set_volume", json!({"channel": "ch-1", "volume": 0.9})).unwrap();
        r.st.full_resync("test");
        r.until("the reread", |r| r.st.settled() && r.st.reads_in_flight() == 0 && r.st.dirty_len() == 0);
        assert_eq!(r.volume("ch-1"), 0.9);
        r.fe.flush_events_n(1);
        r.frames(2);
        assert_eq!(r.volume("ch-1"), 0.9, "the 0.2 event was covered by the reread");
        r.fe.hold_events(false);
        r.until("both held events", |r| r.st.stats.events_seen >= 4);
        assert_eq!(r.volume("ch-1"), 0.9);
        assert!(r.st.stats.events_covered >= 2, "{:#?}", r.st.stats);
    }

    #[test]
    fn a_reread_started_before_an_edit_does_not_overwrite_it() {
        let mut r = Rig::new(song(1, 0, 0));
        r.settle();
        r.fe.hold_replies(Some("mixer.get_state"));
        r.st.full_resync("test");
        r.frames(2); // the mixer read is out, its reply held (it shows volume 1.0)
        r.send(Change::ChannelVolume { channel: "ch-1".into(), volume: 0.4 });
        r.frames(3); // reply and echo: the edit is in the engine's state
        assert_eq!(r.volume("ch-1"), 0.4);
        r.fe.release_replies();
        for _ in 0..5 {
            r.frame();
            assert_eq!(r.volume("ch-1"), 0.4, "the stale read must never show");
        }
        r.settle();
        assert!(r.st.stats.reads_rechecked >= 1, "{:#?}", r.st.stats);
    }

    #[test]
    fn duplicate_stale_and_foreign_session_events() {
        let mut r = Rig::new(song(1, 0, 0));
        r.settle();
        r.fe.apply("track.rename", json!({"track": "trk-1", "name": "A"})).unwrap();
        r.frames(2);
        let seq = r.fe.seq();
        let session = r.fe.project(); // keep borrowck simple
        let _ = session;
        let dup = json!({"event": "project_changed", "command": "track.rename", "args": {"track": "trk-1", "name": "STALE"}, "kind": "edit", "seq": seq, "session": format!("fake-session-{}", std::process::id()), "source": "command"});
        r.fe.inject(&dup.to_string());
        let older = json!({"event": "project_changed", "command": "track.rename", "args": {"track": "trk-1", "name": "OLDER"}, "kind": "edit", "seq": seq - 1, "session": format!("fake-session-{}", std::process::id()), "source": "command"});
        r.fe.inject(&older.to_string());
        r.frames(3);
        assert_eq!(r.st.view().track("trk-1").unwrap().name, "A");
        assert!(r.st.stats.events_duplicate >= 2);
        // Another engine session: everything is reread.
        let resyncs = r.st.stats.full_resyncs;
        r.fe.new_session("another-instance");
        r.fe.apply("track.rename", json!({"track": "trk-1", "name": "B"})).unwrap();
        r.settle();
        assert_eq!(r.st.stats.full_resyncs, resyncs + 1);
        assert_eq!(r.st.view().track("trk-1").unwrap().name, "B");
    }

    #[test]
    fn a_reconnect_rereads_and_converges() {
        let mut r = Rig::new(song(2, 2, 3));
        r.settle();
        r.fe.hold_replies(Some("track.rename"));
        r.send(Change::TrackName { track: "trk-1".into(), name: "in flight".into() });
        r.frames(2);
        r.fe.drop_connections();
        r.fe.release_replies();
        // While we are away another client edits.
        r.fe.apply("clip.delete", json!({"clip": r.fe.project().clips[0].id.clone()})).unwrap();
        r.fe.apply("track.rename", json!({"track": "trk-2", "name": "while away"})).unwrap();
        r.until("reconnected", |r| r.s.generation() >= 2 && r.s.status().is_ready());
        r.settle();
        assert_eq!(r.st.view().track("trk-2").unwrap().name, "while away");
        let n = r.st.take_notices();
        assert!(n.iter().any(|n| n.contains("unanswered")), "{n:?}");
        assert_eq!(r.st.view().track("trk-1").unwrap().name, r.fe.project().tracks[0].name, "whatever the engine kept");
    }

    #[test]
    fn events_overflow_resubscribes_and_rereads() {
        let mut r = Rig::new(song(2, 1, 1));
        r.settle();
        r.fe.overflow();
        r.fe.apply("track.rename", json!({"track": "trk-1", "name": "missed"})).unwrap(); // no subscriber gets this
        r.until("the new subscription", |r| r.s.subscriptions() == 2);
        r.settle();
        assert_eq!(r.st.view().track("trk-1").unwrap().name, "missed");
        assert!(r.st.stats.full_resyncs >= 1);
        assert_eq!(r.fe.count("events.subscribe"), 2);
        // Events flow again on the new subscription.
        r.fe.apply("track.rename", json!({"track": "trk-2", "name": "after"})).unwrap();
        r.frames(2);
        assert_eq!(r.st.view().track("trk-2").unwrap().name, "after");
    }

    #[test]
    fn malformed_lines_are_counted_and_never_panic() {
        let mut r = Rig::new(song(1, 1, 1));
        r.settle();
        for bad in ["not json at all", "[1,2,3]", r#"{"id":"seven","ok":true}"#, r#"{"id":5}"#, r#"{"event":"project_changed","command":"track.rename","args":{}}"#, r#"{"event":"project_changed","command":"track.rename","args":{"track":7},"seq":"x"}"#] {
            r.fe.inject(bad);
        }
        r.frames(3);
        r.fe.apply("track.rename", json!({"track": "trk-1", "name": "still fine"})).unwrap();
        r.settle();
        let c = r.conn().counters();
        assert!(c.malformed >= 3, "{c:?}");
        assert!(r.st.stats.malformed_events >= 2, "{:#?}", r.st.stats);
        assert_eq!(r.st.view().track("trk-1").unwrap().name, "still fine");
    }

    /// Wave-4 integration: `meter.get_state`, `script.set_memory_budget` and `track.set_role` each had two fakes,
    /// one shadowing the other. Each has one now, and it answers as the real engine did (0.4.0-alpha.8838).
    #[test]
    fn the_three_once_duplicated_fakes_answer_as_the_engine_measured() {
        let r = Rig::new(song(1, 0, 0));
        let fe = &r.fe;
        // The loudness tap: a disarmed tap reads null; the target names its true-peak ceiling.
        let m = fe.apply("meter.get_state", json!({})).unwrap();
        assert_eq!((&m["armed"], &m["live"]["enabled"], &m["live"]["integrated_lufs"], &m["live"]["plr_db"]), (&json!(false), &json!(false), &json!(null), &json!(null)), "{m}");
        assert_eq!((&m["target"]["true_peak_ceiling_dbtp"], &m["target"]["integrated_lufs"], m["target"].get("true_peak_max_dbtp")), (&json!(-1), &json!(-23), None), "{m}");
        // The script memory budget: the engine's refusals and reply; undoable, and no step when nothing changes.
        assert!(fe.apply("script.set_memory_budget", json!({})).unwrap_err().contains("needs 'bytes'"));
        assert!(fe.apply("script.set_memory_budget", json!({"bytes": 100})).unwrap_err().contains("bytes: 100 is below the minimum 524288"));
        assert!(fe.apply("script.set_memory_budget", json!({"bytes": 2_000_000_000i64})).unwrap_err().contains("above the maximum"));
        let d0 = fe.undo_depth();
        let b = fe.apply("script.set_memory_budget", json!({"bytes": 1_048_576})).unwrap();
        assert_eq!(b, json!({"changed": true, "memory_budget": 1_048_576, "previous_memory_budget": 67_108_864, "min_memory_budget": 524_288, "max_memory_budget": 1_073_741_824}));
        assert_eq!(fe.undo_depth(), d0 + 1, "one control.undo puts the budget back");
        assert_eq!(fe.apply("script.set_memory_budget", json!({"bytes": 1_048_576})).unwrap()["changed"], false);
        assert_eq!(fe.undo_depth(), d0 + 1, "a budget that does not change is no step");
        // The row's role: refused when it has it, the row's state with its role when it changes.
        assert!(fe.apply("track.set_role", json!({"track": "trk-1", "role": "instrument"})).unwrap_err().contains("already has the instrument role"));
        assert!(fe.apply("track.set_role", json!({"track": "trk-9", "role": "neutral"})).unwrap_err().contains("no track trk-9 (the song has 1)"));
        let n = fe.apply("track.set_role", json!({"track": "trk-1", "role": "neutral"})).unwrap();
        assert_eq!((&n["track"], &n["role"], &n["type"], &n["kept_roles"][0]["role"], &n["name"]), (&json!("trk-1"), &json!("neutral"), &json!("neutral"), &json!("instrument"), &json!("Track 0")), "{n}");
        assert_eq!(fe.undo_depth(), d0 + 2);
        assert!(fe.apply("track.set_role", json!({"track": "trk-1", "role": "instrument", "instrument": "kicker"})).unwrap_err().contains("keeps its instrument role"));
        let i = fe.apply("track.set_role", json!({"track": "trk-1", "role": "instrument"})).unwrap();
        assert_eq!((&i["type"], i.get("kept_roles")), (&json!("instrument"), None), "{i}");
    }

    #[test]
    fn a_protocol_mismatch_is_a_status_not_a_crash() {
        let mut r = Rig::with(song(1, 0, 0), FakeConfig { proto: 2, ..Default::default() });
        r.until("the refusal", |r| matches!(r.s.status(), Status::Disconnected { .. }));
        r.frames(3);
        let Status::Disconnected { reason } = r.s.status().clone() else { panic!("{:?}", r.s.status()) };
        assert!(reason.contains("protocol 2"), "{reason}");
        assert_eq!(r.st.phase(), Phase::Empty);
        assert!(r.st.view().tracks.is_empty());
    }

    #[test]
    fn a_flood_of_events_is_one_bounded_resync() {
        let mut r = Rig::new(song(8, 2, 4));
        r.settle();
        let reads = r.st.stats.reads_sent;
        // 20,000 edits from another client while this one is not reading: more than every bound.
        let clip = r.fe.project().clips[0].id.clone();
        for i in 0..20_000 {
            if i % 2 == 0 {
                r.fe.apply("track.rename", json!({"track": "trk-1", "name": format!("n{i}")})).unwrap();
            } else {
                r.fe.apply("clip.move", json!({"clip": clip, "position": i % 1000})).unwrap();
            }
        }
        let t0 = Instant::now();
        r.settle();
        let c = r.conn();
        assert!(c.dropped_events() > 0, "the connection's bound dropped the oldest");
        assert!(r.st.stats.gaps >= 1 && r.st.stats.full_resyncs >= 1);
        let spent = r.st.stats.reads_sent - reads;
        assert!(spent < 200, "one resync, not a reread per event: {spent} reads");
        assert!(r.st.stats.peak_reads_in_flight <= 32 && r.st.stats.peak_dirty <= 64, "{:#?}", r.st.stats);
        eprintln!("flood: settled in {:?}, {spent} reads, {} frames", t0.elapsed(), r.frames);
        // Streamed edits across frames coalesce: at most one clips read per frame for that track.
        let before = r.st.stats.reads_sent;
        let frames0 = r.frames;
        for i in 0..200 {
            r.fe.apply("clip.move", json!({"clip": clip, "position": i})).unwrap();
            if i % 10 == 0 {
                r.frame();
            }
        }
        r.settle();
        let per_frame = (r.st.stats.reads_sent - before) as f64 / (r.frames - frames0) as f64;
        assert!(per_frame <= 1.0, "{per_frame} reads per frame");
    }

    // ---- structural edits from the engine's `changes` report (Q050-509, engine Q050-520) --------

    /// Audio clips on two sample tracks: A has clips at 0, 192, 384 (192 long), B is empty.
    fn arrangement() -> FProject {
        let mut p = FProject::with_tracks(&[], 120);
        let a = p.edit("track.add", &json!({"type": "sample", "name": "A"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
        p.edit("track.add", &json!({"type": "sample", "name": "B"})).unwrap();
        p.edit("track.add", &json!({"type": "instrument", "name": "Keys"})).unwrap();
        for pos in [0, 192, 384] {
            p.edit("clip.import_file", &json!({"path": "/fake/factory-samples/Kick Loop.wav", "track": a, "position": pos})).unwrap();
        }
        p.modified = false;
        p
    }

    fn clip_on(r: &Rig, track_name: &str, start: i64) -> String {
        let f = r.fe.project();
        let t = f.tracks.iter().find(|t| t.name == track_name).unwrap().id.clone();
        f.clips.iter().find(|c| c.track == t && c.start == start).unwrap_or_else(|| panic!("no clip at {start} on {track_name}: {:?}", f.clips)).id.clone()
    }

    fn track_id(r: &Rig, name: &str) -> String {
        r.fe.project().tracks.iter().find(|t| t.name == name).unwrap().id.clone()
    }

    #[test]
    fn a_move_over_neighbours_is_applied_from_the_reply_alone() {
        let mut r = Rig::new(arrangement());
        r.settle();
        let (a, b, c) = (clip_on(&r, "A", 0), clip_on(&r, "A", 192), clip_on(&r, "A", 384));
        let ta = track_id(&r, "A");
        let lists = r.st.stats.clip_list_reads;
        // a lands across b's tail and c's head (trim, the engine's default): b trimmed, c's head cut.
        r.send(Change::ClipMove { clip: a.clone(), track: ta.clone(), to: None, start: 288 });
        assert_eq!(r.st.view().clip(&a).unwrap().start, 288, "optimistic at once");
        r.until("the reply", |r| r.st.overlays_len() == 0);
        let v = r.st.view();
        assert_eq!(v.clip(&b).map(|c| (c.start, c.length)), Some((192, 96)), "the neighbour's tail, from the report");
        assert_eq!(v.clip(&c).map(|c| (c.start, c.length)), Some((480, 96)));
        assert_eq!(v.clip_states[&c].offset, 96, "its source offset moved with the cut");
        r.settle();
        assert_eq!(r.st.stats.clip_list_reads, lists, "no clip list was reread: {:#?}", r.st.stats);
        assert_eq!(r.st.stats.structural_from_changes, 1);
        // Its own event carries the same report: whichever came first applied it, once.
        assert_eq!(r.st.stats.echoes_skipped + r.st.stats.overlays_retired_by_echo, 1, "{:#?}", r.st.stats);
    }

    #[test]
    fn a_clip_moves_to_another_track_of_its_type_keeping_its_id() {
        let mut r = Rig::new(arrangement());
        r.settle();
        let a = clip_on(&r, "A", 0);
        let (ta, tb, keys) = (track_id(&r, "A"), track_id(&r, "B"), track_id(&r, "Keys"));
        let lists = r.st.stats.clip_list_reads;
        r.send(Change::ClipMove { clip: a.clone(), track: ta.clone(), to: Some(tb.clone()), start: 96 });
        r.settle();
        assert_eq!(r.st.view().clip(&a).map(|c| (c.track.clone(), c.start)), Some((tb.clone(), 96)), "the same id on the other track");
        assert_eq!(r.st.stats.clip_list_reads, lists);
        // Onto an instrument track: refused by the engine, reverted, said.
        r.send(Change::ClipMove { clip: a.clone(), track: tb.clone(), to: Some(keys), start: 0 });
        r.settle();
        assert_eq!(r.st.view().clip(&a).map(|c| c.track.clone()), Some(tb));
        assert!(r.st.take_notices().iter().any(|n| n.contains("refused") && n.contains("same type")), "the engine's reason reaches the notice");
    }

    #[test]
    fn split_duplicate_and_delete_with_ripple_need_no_reread() {
        let mut p = arrangement();
        p.edit("arrangement.modes", &json!({"ripple": "track"})).unwrap();
        // A MIDI clip with notes on both sides of the cut.
        let keys = p.tracks.iter().find(|t| t.name == "Keys").unwrap().id.clone();
        let m = p.edit("clip.add", &json!({"track": keys, "position": 0, "length": 192, "name": "riff"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
        p.edit("note.add_many", &json!({"clip": m, "notes": [{"key": 60, "position": 0, "length": 12}, {"key": 62, "position": 120, "length": 12}]})).unwrap();
        let mut r = Rig::new(p);
        r.settle();
        let lists = r.st.stats.clip_list_reads;
        let ta = track_id(&r, "A");
        r.send(Change::ClipSplit { local: 900, clip: m.clone(), track: keys.clone(), at: 96 });
        r.settle();
        let right = r.st.resolved(900).expect("the right half is named").to_string();
        let v = r.st.view();
        assert_eq!(v.clip(&right).map(|c| (c.start, c.length, c.name.as_str(), c.kind.as_str())), Some((96, 96, "riff", "midi")), "described from the source, no clip.get_state");
        assert_eq!((v.notes_of(&m).len(), v.notes_of(&right).len()), (1, 1), "each half's notes, read for the cut clips only");
        r.send(Change::ClipDuplicate { local: 901, clip: right.clone(), track: keys.clone(), start: 384 });
        let (b, c) = (clip_on(&r, "A", 192), clip_on(&r, "A", 384));
        // Ripple: deleting b (192..384) moves c back to 192.
        r.send(Change::ClipDelete { clip: b.clone(), track: ta.clone() });
        r.settle();
        let v = r.st.view();
        assert!(v.clip(&b).is_none());
        assert_eq!(v.clip(&c).unwrap().start, 192, "the ripple side effect, from the report");
        let copy = r.st.resolved(901).unwrap().to_string();
        assert_eq!(v.notes_of(&copy).len(), 1, "the copy's notes");
        assert_eq!(r.st.stats.clip_list_reads, lists, "{:#?}", r.st.stats);
        assert_eq!(r.st.stats.structural_from_changes, 3);
    }

    #[test]
    fn another_connections_structural_edits_apply_from_their_events() {
        let mut r = Rig::new(arrangement());
        r.settle();
        let (a, b) = (clip_on(&r, "A", 0), clip_on(&r, "A", 192));
        let lists = r.st.stats.clip_list_reads;
        let states = r.st.stats.clip_state_reads;
        r.fe.apply("clip.move", json!({"clip": a, "position": 96})).unwrap();
        // The event reaches the store in the first frame after the session's reader has it (on a loaded
        // machine that can take longer than two 2 ms frames: seen at --test-threads=16). The frame that
        // applies it must already show the result: no reread, no further frame (the report is applied).
        let (seq, t0) = (r.fe.seq() as i64, Instant::now());
        while r.st.last_seq().is_none_or(|s| s < seq) {
            assert!(t0.elapsed() < Duration::from_secs(10), "the event never reached the store");
            r.frame();
        }
        assert_eq!(r.st.view().clip(&b).map(|c| (c.start, c.length)), Some((288, 96)), "in the frame the event arrived, from the event's report");
        assert_eq!(r.st.reads_in_flight(), 0, "nothing was reread for it");
        // A clip the store could not describe: its facts from one clip.get_state, not a clip list.
        let tb = track_id(&r, "B");
        r.fe.apply("clip.import_file", json!({"path": "/fake/factory-samples/Snare Hit.wav", "track": tb, "position": 0})).unwrap();
        r.settle();
        assert_eq!(r.st.stats.clip_list_reads, lists, "{:#?}", r.st.stats);
        assert_eq!(r.st.stats.clip_state_reads, states + 1);
        assert!(r.st.view().clips.iter().any(|c| c.name == "Snare Hit" && c.kind == "audio"));
    }

    #[test]
    fn cut_reports_reread_only_the_tracks_they_name() {
        let mut p = arrangement();
        p.edit("track.add", &json!({"type": "sample", "name": "C"})).unwrap();
        let mut r = Rig::new(p);
        r.settle();
        let a = clip_on(&r, "A", 0);
        r.fe.cut_event_reports(zene_link::fake::EventCut::States);
        let lists = r.st.stats.clip_list_reads;
        r.fe.apply("clip.move", json!({"clip": a, "position": 96})).unwrap();
        r.settle();
        assert_eq!(r.st.stats.clip_list_reads, lists + 1, "ids without states: one reread, of track A only");
        r.fe.cut_event_reports(zene_link::fake::EventCut::All);
        r.fe.apply("clip.move", json!({"clip": a, "position": 0})).unwrap();
        r.settle();
        assert_eq!(r.st.stats.clip_list_reads, lists + 2, "counts only: the command's own track");
        assert_eq!(r.st.stats.full_resyncs, 0);
    }

    #[test]
    fn an_event_before_its_reply_is_applied_once() {
        let mut r = Rig::new(arrangement());
        r.settle();
        let a = clip_on(&r, "A", 0);
        let ta = track_id(&r, "A");
        r.fe.hold_replies(Some("clip.move"));
        r.send(Change::ClipMove { clip: a.clone(), track: ta.clone(), to: None, start: 600 });
        r.until("the event", |r| r.st.stats.structural_from_changes == 1);
        r.fe.release_replies();
        r.settle();
        assert_eq!(r.st.stats.structural_from_changes, 1, "applied once, from the event");
        assert_eq!(r.st.stats.overlays_retired_by_echo, 1, "the reply retired the overlay without applying the report a second time");
        assert_eq!(r.st.overlays_len(), 0);
        assert_eq!(r.st.view().clip(&a).unwrap().start, 600);
    }

    #[test]
    fn undo_and_redo_apply_their_reports_and_an_empty_redo_is_said() {
        let mut r = Rig::new(arrangement());
        r.settle();
        let (a, b) = (clip_on(&r, "A", 0), clip_on(&r, "A", 192));
        let ta = track_id(&r, "A");
        let mv = Change::ClipMove { clip: a.clone(), track: ta.clone(), to: None, start: 288 };
        r.send(mv.clone());
        r.settle();
        let lists = r.st.stats.clip_list_reads;
        r.send(Change::Undo { hints: vec![mv.clone()] });
        r.settle();
        assert_eq!(r.st.view().clip(&b).map(|c| (c.start, c.length)), Some((192, 192)), "the trimmed neighbour restored, from the undo's report");
        r.send(Change::Redo { hints: vec![mv.clone()] });
        r.settle();
        assert_eq!(r.st.view().clip(&a).unwrap().start, 288);
        assert_eq!(r.st.stats.clip_list_reads, lists, "undo and redo of clip edits reread no clip list");
        assert_eq!(r.st.stats.full_resyncs, 0);
        r.send(Change::Undo { hints: vec![mv.clone()] });
        r.settle();
        r.fe.redo_does_nothing(true);
        r.send(Change::Redo { hints: vec![mv] });
        r.settle();
        assert_eq!(r.st.stats.empty_redos, 1);
        assert!(r.st.take_notices().iter().any(|n| n.contains("no clip changed")), "the empty redo is said");
        assert_eq!(r.st.view().clip(&a).unwrap().start, 0, "the view shows what the engine has");
    }
}
