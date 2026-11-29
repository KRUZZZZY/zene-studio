//! Recording (Q050-514), headless, against the in-process fake engine: the input's state in words
//! (a device with no input refuses to record, with the reason), arm and monitoring from the header,
//! the panel, keys and other clients, a pass from Record to a named take (fitted clip, one UI undo
//! step, redo), a silent take named silent, a refused pass leaving nothing behind, the route bound
//! and a take file the engine cannot open (refused with the engine's reason), disarm during a pass,
//! a dropped connection during a pass, interrupted captures offered, placed and dismissed, and the
//! accessibility tree. The real engine (with its loopback capture fixture) is `real_record_tests.rs`.

#[cfg(not(unix))]
#[test]
fn record_ui_tests_skipped_on_this_platform() {
    eprintln!("SKIPPED: the recording UI tests need the unix-socket transport; Windows is Q050-524");
}

#[cfg(unix)]
mod unix {
    use std::time::{Duration, Instant};

    use serde_json::json;
    use zene_link::fake::project::FProject;
    use zene_link::fake::record::InputSim;

    use crate::arrange_tests::unix::{Rig, collect};
    use crate::command::Command;
    use crate::engine::Engine;
    use crate::model::*;
    use crate::record_model::*;

    /// Keys (instrument) and Vox (audio) at 120 BPM.
    fn song() -> FProject {
        let mut p = FProject::with_tracks(&["Keys".to_string()], 120);
        p.add_track("sample", "Vox");
        p.modified = false;
        p
    }

    fn rig() -> Rig {
        let mut r = Rig::new(song());
        r.run(Command::ShowRecord);
        r.settle();
        wait(&mut r, "the input's state", |r| view(r).input.is_some());
        r
    }

    fn view(r: &Rig) -> RecordView {
        r.rt.state.engine.recording().cloned().expect("an engine records")
    }

    fn wait(r: &mut Rig, what: &str, f: impl Fn(&Rig) -> bool) {
        let t0 = Instant::now();
        while !f(r) {
            assert!(t0.elapsed() < Duration::from_secs(10), "timed out waiting for {what}; status {:?}; view {:#?}", r.rt.state.status, view(r));
            r.frames(1);
        }
    }

    fn delivering(r: &Rig) {
        r.fe.recorder(|x| x.input = InputSim { capable: false, open: false, reason: String::new(), delivering: true });
    }

    fn vox(r: &Rig) -> TrackId {
        r.track("Vox").id
    }

    /// Arm Vox through its header's R button and wait for the engine's meters to say so.
    fn arm_vox(r: &mut Rig) {
        let id = vox(r);
        r.click(&format!("arm-{id}"), false);
        wait(r, "Vox armed", |r| view(r).armed_track(vox(r)).is_some());
    }

    fn nodes(r: &Rig) -> Vec<serde_json::Value> {
        let tree = r.rt.accessibility_json();
        let mut out = Vec::new();
        collect(&tree, &mut out);
        out.into_iter().cloned().collect()
    }

    #[test]
    fn a_device_with_no_input_refuses_to_record_and_says_why() {
        let mut r = rig();
        let v = view(&r);
        let input = v.input.as_ref().unwrap();
        assert_eq!(input.device, "Dummy (no sound output)");
        assert!(matches!(input.verdict(), Verdict::Nothing(_)));
        arm_vox(&mut r);
        let adds = r.fe.count("clip.add");
        r.key(rune::Key::Text("r".into()), rune::Mods::default());
        r.settle();
        assert!(r.rt.state.status.starts_with("Not recording: The Dummy device has no input"), "{}", r.rt.state.status);
        assert_eq!(r.fe.count("clip.add"), adds, "nothing is sent for a pass that would capture nothing");
        assert_eq!(r.fe.count("transport.record"), 0);
        // A device with an input that would not open: its own reason.
        r.fe.recorder(|x| x.input = InputSim { capable: true, open: false, reason: "Device or resource busy".into(), delivering: false });
        r.run(Command::Record(RecordOp::Device("ALSA (Advanced Linux Sound Architecture)".into())));
        r.settle();
        wait(&mut r, "the input reread", |r| view(r).input.as_ref().is_some_and(|i| i.capture_capable));
        r.run(Command::Record(RecordOp::Record { at: 0 }));
        assert!(r.rt.state.status.contains("Device or resource busy"), "{}", r.rt.state.status);
        // The device applies at the next start, and the panel says so.
        let v = view(&r);
        assert_eq!(v.next_device.as_deref(), Some("ALSA (Advanced Linux Sound Architecture)"));
        assert!(r.rt.find("record-next-device").is_some(), "the next-start device is written out");
        assert_eq!(v.input.unwrap().device, "Dummy (no sound output)", "the running device is not switched");
    }

    #[test]
    fn arm_and_monitoring_are_the_engines_from_every_path() {
        let mut r = rig();
        let id = vox(&r);
        arm_vox(&mut r);
        assert!(r.fe.recorder(|x| x.armed(&format!("trk-{id}")).is_some()), "the engine's route is armed");
        let a = view(&r).armed_track(id).cloned().unwrap();
        assert!(a.file.ends_with(".wav") || a.file.is_empty());
        // An instrument track records MIDI, which this unit does not build: refused before sending.
        let keys = r.track("Keys").id;
        r.run(Command::Record(RecordOp::Arm { track: keys, on: true }));
        assert!(r.rt.state.status.contains("not an audio track"), "{}", r.rt.state.status);
        // Monitoring from the panel's radio, then from another client.
        r.click(&format!("record-mon-auto-{id}"), false);
        r.settle();
        let fp = r.fe.project();
        assert_eq!(r.fe.recorder(|x| x.monitor_of(&fp, &format!("trk-{id}"))), "auto");
        wait(&mut r, "auto shown", |r| view(r).monitor(&format!("trk-{}", vox(r))) == Some(Monitor::Auto));
        r.fe.apply("track.set_monitor", json!({"track": format!("trk-{id}"), "mode": "in"})).unwrap();
        wait(&mut r, "another client's monitoring shown", |r| view(r).monitor(&format!("trk-{}", vox(r))) == Some(Monitor::In));
        // Another client disarms, then arms again: the header follows.
        r.fe.apply("track.set_arm", json!({"track": format!("trk-{id}"), "armed": false})).unwrap();
        wait(&mut r, "disarm shown", |r| view(r).armed.is_empty());
        r.fe.apply("track.set_arm", json!({"track": format!("trk-{id}"), "armed": true})).unwrap();
        wait(&mut r, "another client's arm shown", |r| view(r).armed_track(vox(r)).is_some());
        // Disarm from the panel.
        r.click(&format!("record-arm-{id}"), false);
        wait(&mut r, "disarmed", |r| view(r).armed.is_empty());
        assert!(r.fe.recorder(|x| x.armed(&format!("trk-{id}")).is_none()));
    }

    #[test]
    fn a_pass_lands_a_named_fitted_take_that_is_one_undo_step() {
        let mut r = rig();
        delivering(&r);
        r.run(Command::Record(RecordOp::Pair(0, 1)));
        r.settle();
        wait(&mut r, "input frames", |r| view(r).input.as_ref().is_some_and(|i| i.delivering()));
        arm_vox(&mut r);
        r.run(Command::Seek(BAR));
        r.settle();
        let depth0 = r.fe.undo_depth();
        r.click("record", false);
        wait(&mut r, "recording", |r| view(r).recording());
        assert!(r.fe.recorder(|x| x.recording()), "the engine records");
        assert_eq!(r.rt.find("record-phase").is_some(), true);
        std::thread::sleep(Duration::from_millis(400));
        r.frames(2);
        r.key(rune::Key::Text("r".into()), rune::Mods::default());
        wait(&mut r, "the take named", |r| view(r).takes.len() == 1 && view(r).phase == Phase::Idle);
        r.settle();
        let tk = view(&r).takes[0].clone();
        assert_eq!(tk.state, TakeState::Landed, "{tk:?}");
        assert_eq!(tk.start, 192, "the take starts where the play head was (bar 2)");
        assert!(tk.frames > 10_000 && tk.rate == 44_100 && tk.channels == 2, "{tk:?}");
        assert!(tk.peak_db.is_some_and(|p| (p + 6.02).abs() < 0.1), "{tk:?}");
        let (frames, silent) = r.fe.take(&tk.clip).expect("the take is in the engine's clip");
        assert!(!silent && frames == tk.frames);
        let fit = fit_ticks(frames, 44_100.0 * 60.0 / (120.0 * 48.0));
        let clip = r.fe.project().clips.into_iter().find(|c| c.id == tk.clip).unwrap();
        assert_eq!(clip.length, fit, "the clip is fitted to the take");
        assert_eq!(tk.fitted, Some((192, fit)));
        let file = tk.file.clone().expect("the take is kept as a file");
        assert_eq!(clip.path.as_deref(), Some(file.as_str()), "the clip plays the take's file");
        assert!(!tk.memory_only);
        assert!(r.rt.state.status.starts_with("Recorded. Vox: take at bar 2 beat 1"), "{}", r.rt.state.status);
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
        // clip.add, clip.set_record, clip.resize (the take is shorter than the one-bar clip), clip.consolidate.
        assert_eq!(r.fe.undo_depth() - depth0, 4);
        // One Undo takes the whole pass back; Redo puts the take back in its clip.
        assert_eq!(r.rt.state.undo.last().map(|s| s.1), Some("Record Take"));
        r.run(Command::Undo);
        r.settle();
        assert_eq!(r.fe.undo_depth(), depth0, "the pass is undone whole");
        assert!(!r.fe.project().clips.iter().any(|c| c.id == tk.clip));
        assert!(r.reconcile().is_empty());
        r.run(Command::Redo);
        r.settle();
        assert_eq!(r.fe.take(&tk.clip).map(|t| t.0), Some(frames), "redo puts the take back");
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
        r.settle();
        assert!(!view(&r).takes[0].memory_only, "this fake redoes the file too (the real engine does not: real_record_tests)");
    }

    #[test]
    fn a_silent_take_and_a_refused_pass_are_named_not_hidden() {
        let mut r = rig();
        delivering(&r);
        r.run(Command::Record(RecordOp::Pair(0, 1)));
        r.settle();
        wait(&mut r, "input frames", |r| view(r).input.as_ref().is_some_and(|i| i.delivering()));
        arm_vox(&mut r);
        r.run(Command::Record(RecordOp::Record { at: 0 }));
        wait(&mut r, "recording", |r| view(r).recording());
        // The input goes quiet during the take (a cable pulled): the take is silent and says so.
        r.fe.recorder(|x| x.input.delivering = false);
        std::thread::sleep(Duration::from_millis(200));
        r.run(Command::Record(RecordOp::Record { at: 0 }));
        wait(&mut r, "the take named", |r| view(r).takes.len() == 1 && view(r).phase == Phase::Idle);
        let tk = view(&r).takes[0].clone();
        assert_eq!(tk.state, TakeState::Silent, "{tk:?}");
        assert!(r.rt.state.status.contains("SILENT take"), "{}", r.rt.state.status);
        // The engine refuses to start: the shell clip goes, nothing is left behind.
        delivering(&r);
        r.run(Command::Record(RecordOp::Pair(0, 1)));
        r.settle();
        r.fe.refuse(Some("transport.record"));
        let clips0 = r.fe.project().clips.len();
        r.run(Command::Record(RecordOp::Record { at: 4 * BAR }));
        wait(&mut r, "the refusal", |r| r.rt.state.status.starts_with("Not recording: the engine refused to record"));
        r.settle();
        assert_eq!(r.fe.project().clips.len(), clips0, "the empty clip made for the pass is removed");
        assert_eq!(view(&r).phase, Phase::Idle);
        r.fe.refuse(None);
    }

    #[test]
    fn the_route_bound_and_an_unwritable_take_file_are_refused_with_the_engines_reason() {
        let mut p = song();
        for i in 0..64 {
            p.add_track("sample", &format!("A{i}"));
        }
        let mut r = Rig::new(p);
        r.run(Command::ShowRecord);
        r.settle();
        let last = r.track("A63").id;
        r.run(Command::Record(RecordOp::Arm { track: last, on: true }));
        wait(&mut r, "the refusal", |r| r.rt.state.status.contains("record route"));
        assert!(r.rt.state.status.contains("64 record route(s)"), "{}", r.rt.state.status);
        assert!(view(&r).armed.is_empty());
        r.fe.recorder(|x| x.refuse_files = true);
        let id = vox(&r);
        r.run(Command::Record(RecordOp::Arm { track: id, on: true }));
        wait(&mut r, "the refusal", |r| r.rt.state.status.contains("could not be opened for writing"));
        assert!(r.rt.state.status.starts_with("The engine refused to arm Vox"), "{}", r.rt.state.status);
        r.settle();
        assert!(view(&r).armed.is_empty(), "a refused arm is not shown armed");
    }

    #[test]
    fn interruptions_keep_the_take_and_interrupted_captures_are_offered() {
        let mut r = rig();
        delivering(&r);
        r.run(Command::Record(RecordOp::Pair(0, 1)));
        r.settle();
        wait(&mut r, "input frames", |r| view(r).input.as_ref().is_some_and(|i| i.delivering()));
        arm_vox(&mut r);
        r.run(Command::Record(RecordOp::Record { at: 0 }));
        wait(&mut r, "recording", |r| view(r).recording());
        // Disarming during a pass is refused (the take and its backup end together).
        r.run(Command::Record(RecordOp::Arm { track: vox(&r), on: false }));
        assert!(r.rt.state.status.starts_with("Stop recording first"), "{}", r.rt.state.status);
        assert!(r.fe.recorder(|x| x.armed(&format!("trk-{}", vox(&r))).is_some()));
        // The connection drops during the pass; the engine goes on recording; Stop lands the take.
        r.fe.drop_connections();
        wait(&mut r, "reconnected", |r| r.rt.state.engine.link_status().is_some_and(|s| s.is_ready()) && r.fe.count("events.subscribe") >= 2);
        r.frames(5);
        assert!(view(&r).recording(), "the pass survives a reconnect: {:?} {:?}", view(&r).phase, r.rt.state.status);
        std::thread::sleep(Duration::from_millis(200));
        r.run(Command::Record(RecordOp::Record { at: 0 }));
        wait(&mut r, "the take named", |r| view(r).takes.len() == 1 && view(r).phase == Phase::Idle);
        assert_eq!(view(&r).takes[0].state, TakeState::Landed);
        // An interrupted capture the engine found: offered, placed on a new track; another dismissed.
        r.fe.recorder(|x| {
            x.offers = vec![
                json!({"take": "/fake/takes/zene-take-trk9.wav", "frames_recoverable": 64512, "sample_rate": 44100, "channels": 1, "updated_utc": "2026-11-29T00:10:47Z"}),
                json!({"take": "/fake/takes/zene-take-trk9-1.wav", "frames_recoverable": 4410, "sample_rate": 44100, "channels": 1, "updated_utc": "2026-11-29T00:12:00Z"}),
            ]
        });
        r.fe.drop_connections();
        wait(&mut r, "the offers", |r| view(r).offers.len() == 2);
        assert!(r.rt.find("record-offer-0").is_some());
        r.click("record-place-0", false);
        wait(&mut r, "placed", |r| r.rt.state.project.tracks.iter().any(|t| t.name.starts_with("Recovered: zene-take-trk9.wav")));
        assert_eq!(r.fe.recorder(|x| x.placed.clone()), vec!["/fake/takes/zene-take-trk9.wav".to_string()]);
        wait(&mut r, "one offer left", |r| view(r).offers.len() == 1);
        r.click("record-dismiss-0", false);
        wait(&mut r, "no offer left", |r| view(r).offers.is_empty());
        assert!(r.rt.state.status.contains("stays on disk"), "{}", r.rt.state.status);
    }

    #[test]
    fn the_recording_controls_are_named_objects() {
        let mut r = rig();
        arm_vox(&mut r);
        r.settle();
        let ns = nodes(&r);
        let node = |k: &str| ns.iter().find(|n| n["key"] == k).cloned().unwrap_or_else(|| panic!("no node {k}"));
        let id = vox(&r);
        assert_eq!(node("record-panel")["name"], "Recording");
        assert_eq!(node("record")["name"], "Record");
        assert_eq!(node(&format!("arm-{id}"))["name"], "Disarm Vox (armed for recording)");
        assert!(node(&format!("record-mon-off-{id}"))["name"].as_str().unwrap().starts_with("Monitor Vox: Off"));
        assert!(node("record-verdict")["name"].as_str().unwrap().contains("Dummy device has no input"));
        assert!(node(&format!("record-level-{id}")).is_object());
        assert!(node("record-phase")["name"].as_str().unwrap().starts_with("1 armed"));
        let unnamed: Vec<&serde_json::Value> = ns.iter().filter(|x| x["key"].as_str().is_some_and(|k| k.starts_with("record") || k.starts_with("arm-")) && x["actions"].as_array().is_some_and(|s| s.iter().any(|a| a == "focus")) && x["name"].as_str().unwrap_or("").is_empty()).collect();
        assert!(unnamed.is_empty(), "every focusable recording control has a name: {unnamed:?}");
        // No recording control without an engine: the demo says why.
        let demo = crate::state::App::new();
        assert!(demo.engine.recording().is_none());
    }
}
