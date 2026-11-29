//! Deterministic render-job tests (Q050-513) against the in-process fake engine: a render on its own
//! connection and thread while the commands connection keeps answering, the engine's task seen
//! running and then ended, a cancel from the task list, an engine refusal, and a render that claims
//! success without the file (missing, empty, another format) never reported as success. Linux and
//! macOS; on Windows the file compiles to one test that says why it did not run.

#[cfg(not(unix))]
#[test]
fn export_job_tests_skipped_on_this_platform() {
    eprintln!("SKIPPED: the render-job tests need the unix-socket transport; Windows is Q050-524");
}

#[cfg(unix)]
mod unix {
    use std::path::PathBuf;
    use std::sync::atomic::{AtomicU32, Ordering};
    use std::time::{Duration, Instant};

    use serde_json::json;
    use zene_link::export::{Outcome, Phase, RenderJob, RenderRequest, expected_duration};
    use zene_link::fake::render::Lie;
    use zene_link::fake::{FakeConfig, FakeEngine};
    use zene_link::transport::default_transport;
    use zene_link::{ConnOptions, Connection};

    static N: AtomicU32 = AtomicU32::new(0);

    struct Rig {
        fe: FakeEngine,
        conn: Connection,
        dir: PathBuf,
    }

    fn rig() -> Rig {
        let dir = PathBuf::from(format!("/tmp/zx-{}-{}", std::process::id(), N.fetch_add(1, Ordering::SeqCst)));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let fe = FakeEngine::start(&dir.join("e.sock"), FakeConfig::default(), None).unwrap();
        // A clip with notes on bars 1-2 of the first track: the song ends at bar 2, renders 3 bars.
        let t = fe.project().tracks[0].id.clone();
        let c = fe.apply("clip.add", json!({"track": t, "position": 0, "length": 384})).unwrap();
        fe.apply("note.add_many", json!({"clip": c["id"], "notes": [{"key": 60, "position": 0, "length": 384, "velocity": 100}]})).unwrap();
        let conn = Connection::open(&*default_transport(), &fe.socket, ConnOptions::default()).unwrap();
        Rig { fe, conn, dir }
    }

    impl Rig {
        fn req(&self, name: &str, format: &str, range: Option<(i64, i64)>) -> RenderRequest {
            let end = self.fe.project().clips.iter().map(|c| c.start + c.length).max().unwrap_or(0);
            RenderRequest { out: self.dir.join(name), format: format.into(), range, expected: expected_duration(range, end, 120.0, 192), channels: None }
        }
        /// Drive the job as the UI's frames do until it ends; returns the outcome and the commands
        /// connection's round trips measured meanwhile (ms).
        fn drive(&self, job: &mut RenderJob, mut each: impl FnMut(&mut RenderJob)) -> (Outcome, Vec<f64>) {
            let (t0, mut rtt) = (Instant::now(), Vec::new());
            loop {
                job.pump(&self.conn);
                for c in self.conn.drain() {
                    job.on_completion(&c);
                }
                each(job);
                if let Phase::Finished(o) = job.phase() {
                    return (o, rtt);
                }
                let a = Instant::now();
                self.conn.call("transport.get_state", json!({}), Duration::from_secs(5)).unwrap();
                rtt.push(a.elapsed().as_secs_f64() * 1000.0);
                assert!(t0.elapsed() < Duration::from_secs(20), "the render never ended: {:?}", job.phase());
                std::thread::sleep(Duration::from_millis(10));
            }
        }
    }

    #[test]
    fn a_render_runs_beside_the_commands_connection_and_its_file_is_checked() {
        let r = rig();
        r.fe.renders().set_delay(Duration::from_millis(600));
        let mut job = RenderJob::start(&r.fe.socket, r.req("song.wav", "wav", None), ConnOptions::default());
        let mut seen_running = false;
        let (o, rtt) = r.drive(&mut job, |j| seen_running |= j.task.as_ref().is_some_and(|t| t.state == "running" && t.progress.is_none()));
        assert!(seen_running, "the engine's task was seen running, with no invented percentage");
        assert!(rtt.len() >= 10 && rtt.iter().all(|ms| *ms < 200.0), "the commands connection answered all along: {rtt:?}");
        match o {
            Outcome::Done(f) => {
                assert_eq!((f.format.as_str(), f.sample_rate), ("wav", Some(44_100)));
                assert!((f.duration_s.unwrap() - 6.0).abs() < 0.01, "3 bars at 120 bpm: {:?}", f.duration_s);
                assert_eq!(f.silent(), Some(false));
            }
            o => panic!("{o:?}"),
        }
        // A range render at the applied preset's rate.
        r.conn.call("export.preset_apply", json!({"name": "Master 48k"}), Duration::from_secs(5)).unwrap();
        let mut job = RenderJob::start(&r.fe.socket, r.req("bar.wav", "wav", Some((192, 384))), ConnOptions::default());
        match r.drive(&mut job, |_| {}).0 {
            Outcome::Done(f) => assert_eq!((f.sample_rate, f.preset.as_str(), f.duration_s.map(|d| (d * 1000.0).round())), (Some(48_000), "Master 48k", Some(2000.0))),
            o => panic!("{o:?}"),
        }
    }

    #[test]
    fn a_cancel_goes_through_the_engines_task_and_keeps_the_old_file() {
        let r = rig();
        r.fe.renders().set_delay(Duration::from_secs(10));
        let out = r.dir.join("keep.wav");
        std::fs::write(&out, b"previous").unwrap();
        let mut job = RenderJob::start(&r.fe.socket, r.req("keep.wav", "wav", None), ConnOptions::default());
        // Cancelled before the task is known: sent as soon as it is.
        job.cancel().unwrap();
        let (o, _) = r.drive(&mut job, |_| {});
        assert!(matches!(&o, Outcome::Cancelled(m) if m.contains("cancelled from the task list")), "{o:?}");
        assert_eq!(std::fs::read(&out).unwrap(), b"previous", "the destination is as it was");
        assert_eq!(r.fe.count("task.cancel"), 1);
        assert!(job.cancel().is_err(), "an ended render cannot be cancelled again");
    }

    #[test]
    fn refusals_and_false_successes_are_never_success() {
        let r = rig();
        // The engine refuses (a folder that vanished after Rune's own check).
        let mut job = RenderJob::start(&r.fe.socket, RenderRequest { out: r.dir.join("gone/x.wav"), ..r.req("x.wav", "wav", None) }, ConnOptions::default());
        assert!(matches!(r.drive(&mut job, |_| {}).0, Outcome::Failed(m) if m.contains("Could not open file")));
        // Success without a file, with an empty one, and WAV bytes for a FLAC request.
        for (lie, name, fmt, words) in [(Lie::NoFile, "a.wav", "wav", "cannot be read"), (Lie::Empty, "b.wav", "wav", "is empty"), (Lie::None, "c.flac", "flac", "holds WAV data, not the FLAC")] {
            r.fe.renders().set_lie(lie);
            let mut job = RenderJob::start(&r.fe.socket, r.req(name, fmt, Some((0, 192))), ConnOptions::default());
            match r.drive(&mut job, |_| {}).0 {
                Outcome::CheckFailed(m, _) => assert!(m.starts_with("The engine reported success, but") && m.contains(words), "{m}"),
                o => panic!("{name}: {o:?}"),
            }
        }
        // A render to an engine that has gone: said, nothing claimed.
        r.fe.renders().set_lie(Lie::None);
        r.fe.renders().set_delay(Duration::from_secs(5));
        let job = RenderJob::start(&r.fe.socket, r.req("d.wav", "wav", None), ConnOptions::default());
        let t0 = Instant::now();
        while job.phase() == Phase::Starting && t0.elapsed() < Duration::from_secs(5) {
            std::thread::sleep(Duration::from_millis(5));
        }
        std::thread::sleep(Duration::from_millis(50));
        r.fe.crash();
        while !job.finished() && t0.elapsed() < Duration::from_secs(10) {
            std::thread::sleep(Duration::from_millis(5));
        }
        assert!(matches!(job.phase(), Phase::Finished(Outcome::Failed(m)) if m.contains("connection to the engine ended")), "{:?}", job.phase());
    }
}
