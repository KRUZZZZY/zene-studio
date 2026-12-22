//! Deterministic lifecycle tests: the session against the fake engine (`zene-fake-engine`, a real
//! process the supervisor spawns, kills and watches, or the in-process `FakeEngine`), each in an
//! isolated runtime directory.

mod on_engine {
    use std::path::{Path, PathBuf};
    use std::process::Command;
    use std::sync::atomic::{AtomicU32, Ordering};
    use std::time::{Duration, Instant};

    use serde_json::json;
    use zene_link::fake::{FakeConfig, FakeEngine, alive, kill, load_project};
    use zene_link::runtime::endpoint_in;
    use zene_link::session::ReadyKind;
    use zene_link::{EngineSpec, ExitCheck, ExitChoice, ExitOutcome, LinkError, Session, SessionOptions, Status};

    const BIN: &str = env!("CARGO_BIN_EXE_zene-fake-engine");
    const T: Duration = Duration::from_secs(10);
    static N: AtomicU32 = AtomicU32::new(0);

    /// A fresh short directory under /tmp (socket paths must stay short).
    fn dir() -> PathBuf {
        let d = zene_link::fake::tmp().join(format!("zl-{}-{}", std::process::id(), N.fetch_add(1, Ordering::SeqCst)));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        d
    }

    fn opts(d: &Path) -> SessionOptions {
        SessionOptions { runtime_dir: Some(d.join("rt")), log_dir: Some(d.join("logs")), state_poll: Duration::from_millis(50), reconnect_backoff: Duration::from_millis(20), ..Default::default() }
    }

    fn spec(env: &[(&str, &str)], project: Option<&Path>) -> EngineSpec {
        EngineSpec { env: env.iter().map(|(k, v)| (k.to_string(), v.to_string())).collect(), project: project.map(Path::to_path_buf), ..EngineSpec::new(BIN) }
    }

    /// Tick until `f` holds (or fail after `T`).
    fn until(s: &mut Session, what: &str, f: impl Fn(&Session) -> bool) {
        let t0 = Instant::now();
        while !f(s) {
            assert!(t0.elapsed() < T, "timed out waiting for {what}; status {:?}; history {:#?}", s.status(), s.history());
            s.tick();
            std::thread::sleep(Duration::from_millis(5));
        }
    }

    fn call(s: &Session, cmd: &str, args: serde_json::Value) -> serde_json::Value {
        s.connection().expect("ready").call(cmd, args, T).unwrap()
    }

    /// A socket file nobody accepts on, made by a child process that has exited, so no process
    /// can still hold its listener (see `zene_link::fake::main_with`, `--stale-socket`).
    #[cfg(unix)]
    fn stale_socket(path: &Path) {
        let st = Command::new(BIN).arg("--stale-socket").arg(path).status().unwrap();
        assert!(st.success() && path.exists(), "the stale socket at {} was not made: {st}", path.display());
    }

    fn saved_project(d: &Path, tracks: &[&str]) -> PathBuf {
        let p = d.join("song.json");
        std::fs::write(&p, json!({"tracks": tracks, "tempo": 120}).to_string()).unwrap();
        p
    }

    #[test]
    fn normal_launch_reaches_ready_and_a_clean_close_stops_the_engine_with_exit_0() {
        let d = dir();
        let mut s = Session::supervise(spec(&[], None), opts(&d));
        s.wait_ready(T).unwrap();
        let pid = s.pid().unwrap();
        assert!(matches!(s.status(), Status::Ready { pid: Some(p), .. } if *p == pid));
        assert!(s.ping().unwrap().is_serve());
        until(&mut s, "project state", |s| s.project().known);
        assert_eq!(s.exit_check(), ExitCheck::Clean);
        let out = s.stop_if_clean().unwrap();
        assert!(matches!(out, ExitOutcome::Stopped { exit: Some(e) } if e.is_clean()), "{out:?}");
        assert!(!alive(pid));
        assert!(!d.join("rt/engine.sock").exists(), "the engine unlinks its socket on quit");
        assert_eq!(*s.status(), Status::Stopped);
        assert!(std::fs::read_to_string(d.join("logs/protocol.log")).unwrap().contains("control.quit"));
    }

    #[test]
    fn connection_refusal_is_reported_with_the_cause() {
        let d = dir();
        let missing = endpoint_in(&d.join("none"));
        let s = Session::attach(&missing, opts(&d));
        let Status::Disconnected { reason } = s.status().clone() else { panic!("{:?}", s.status()) };
        assert!(reason.contains("No engine is running") && reason.contains(&*missing.to_string_lossy()), "{reason}");
        assert!(s.status().sentence().contains("Engine > Reconnect"));
        // A socket file nobody accepts on: refused, and said so (a dead engine's pipe leaves nothing).
        #[cfg(unix)]
        {
            let stale = d.join("stale.sock");
            stale_socket(&stale);
            let s = Session::attach(&stale, opts(&d));
            let Status::Disconnected { reason } = s.status().clone() else { panic!("{:?}", s.status()) };
            assert!(reason.contains("connection refused"), "{reason}");
            assert!(stale.exists(), "attach never deletes anything");
        }
        // A file's path is no pipe's name.
        #[cfg(windows)]
        {
            let s = Session::attach(d.join("engine.sock"), opts(&d));
            let Status::Disconnected { reason } = s.status().clone() else { panic!("{:?}", s.status()) };
            assert!(reason.contains(r"\\.\pipe\"), "{reason}");
        }
    }

    #[test]
    fn startup_failures_are_actionable_and_leave_no_process() {
        let d = dir();
        let cases: [(&[(&str, &str)], &str); 3] = [
            (&[("FAKE_ZENE_EXIT_AT_START", "3")], "exit code 3"),
            (&[("FAKE_ZENE_NOT_SERVE", "1")], "not running in engine mode"),
            (&[("FAKE_ZENE_PROTO", "2")], "protocol 2"),
        ];
        for (env, want) in cases {
            let mut s = Session::supervise(spec(env, None), opts(&dir()));
            let err = s.wait_ready(T).unwrap_err();
            let Status::StartFailed { reason } = &err else { panic!("{err:?}") };
            assert!(reason.contains(want), "{env:?}: {reason}");
            for pid in s.pids() {
                assert!(!alive(*pid), "{env:?}: process {pid} still running");
            }
        }
        let mut slow = Session::supervise(spec(&[("FAKE_ZENE_NEVER_READY", "1")], None), SessionOptions { ready_timeout: Duration::from_millis(400), ..opts(&dir()) });
        let err = slow.wait_ready(T).unwrap_err();
        assert!(matches!(&err, Status::StartFailed { reason } if reason.contains("did not report ready") && reason.contains("loading the project")), "{err:?}");
        let mut missing = Session::supervise(EngineSpec::new(d.join("no-zene")), opts(&dir()));
        let err = missing.wait_ready(T).unwrap_err();
        assert!(matches!(&err, Status::StartFailed { reason } if reason.contains("Check the engine path")), "{err:?}");
    }

    #[test]
    fn an_engine_killed_mid_session_is_restarted_with_the_last_saved_file_and_the_loss_is_said() {
        let d = dir();
        let song = saved_project(&d, &["Bass"]);
        let mut s = Session::supervise(spec(&[], Some(&song)), opts(&d));
        s.wait_ready(T).unwrap();
        call(&s, "track.add", json!({"name": "Saved"}));
        call(&s, "project.save", json!({}));
        call(&s, "track.add", json!({"name": "Unsaved"}));
        until(&mut s, "the unsaved edit noticed", |s| s.project().modified());
        let first = s.pid().unwrap();
        kill(first);
        until(&mut s, "ready again", |s| s.status().is_ready() && s.pid() != Some(first));
        assert!(s.history().iter().any(|(_, st)| matches!(st, Status::EngineExited { exit, restarting: true, .. } if exit.signal == cfg!(unix).then_some(9))), "{:#?}", s.history());
        assert_eq!(s.ready_kind(), ReadyKind::Restarted);
        assert_eq!(s.generation(), 2);
        let notices = s.take_notices();
        assert!(notices.iter().any(|n| n.contains(if cfg!(unix) { "signal 9" } else { "code 9" }) && n.contains("song.json") && n.contains("Changes made after that save were lost")), "{notices:?}");
        let state = call(&s, "project.get_state", json!({}));
        assert_eq!(state["file"], song.display().to_string());
        let tracks = call(&s, "track.overview", json!({}));
        let names: Vec<&str> = tracks["tracks"].as_array().unwrap().iter().map(|t| t["name"].as_str().unwrap()).collect();
        assert_eq!(names, ["Bass", "Saved"], "the last saved version, without the unsaved track");
        assert_eq!(s.pids().len(), 2);
        s.stop_if_clean().unwrap();
    }

    #[test]
    fn an_engine_that_dies_before_it_said_its_file_is_restarted_with_the_one_it_was_started_with() {
        let d = dir();
        let song = saved_project(&d, &["Bass"]);
        let mut s = Session::supervise(spec(&[], Some(&song)), opts(&d));
        s.wait_ready(T).unwrap();
        // The save makes the first answer about the project an old one, and the engine is gone before the next is read.
        call(&s, "project.save", json!({}));
        std::thread::sleep(Duration::from_millis(200));
        s.tick();
        let first = s.pid().unwrap();
        kill(first);
        std::thread::sleep(Duration::from_millis(200));
        until(&mut s, "ready again", |s| s.status().is_ready() && s.pid() != Some(first));
        let notices = s.take_notices();
        assert!(notices.iter().any(|n| n.contains("reopened") && n.contains("song.json")), "{notices:?}");
        assert_eq!(call(&s, "project.get_state", json!({}))["file"], song.display().to_string());
        s.stop_if_clean().unwrap();
    }

    #[test]
    fn an_engine_that_keeps_dying_is_not_restarted_forever() {
        let d = dir();
        let mut s = Session::supervise(spec(&[], None), SessionOptions { restart_limit: 1, ..opts(&d) });
        s.wait_ready(T).unwrap();
        kill(s.pid().unwrap());
        until(&mut s, "restarted once", |s| s.status().is_ready() && s.pids().len() == 2);
        kill(s.pid().unwrap());
        until(&mut s, "given up", |s| matches!(s.status(), Status::EngineExited { restarting: false, .. }));
        let text = s.status().sentence();
        assert!(text.contains("Engine > Restart") && text.contains("engine-2.log"), "{text}");
        s.restart();
        s.wait_ready(T).unwrap();
        assert_eq!(s.pids().len(), 3);
        s.stop_if_clean().unwrap();
    }

    #[test]
    fn a_dropped_connection_reconnects_to_the_same_process_and_signals_a_reread() {
        let d = dir();
        let mut s = Session::supervise(spec(&[], None), opts(&d));
        s.wait_ready(T).unwrap();
        let pid = s.pid().unwrap();
        s.connection().unwrap().close();
        until(&mut s, "reconnecting", |s| matches!(s.status(), Status::Reconnecting { .. }));
        until(&mut s, "ready again", |s| s.status().is_ready());
        assert_eq!(s.pid(), Some(pid), "the engine was not restarted");
        assert_eq!(s.pids(), [pid]);
        assert_eq!((s.generation(), s.ready_kind()), (2, ReadyKind::Reconnected));
        s.stop_if_clean().unwrap();

        // The engine side dropping every client (attached, in-process engine).
        let sock = endpoint_in(&d);
        let fe = FakeEngine::start(&sock, FakeConfig::default(), None).unwrap();
        let mut a = Session::attach(&sock, opts(&d));
        a.wait_ready(T).unwrap();
        fe.drop_connections();
        until(&mut a, "reattached", |a| a.status().is_ready() && a.generation() == 2);
        assert_eq!(a.ready_kind(), ReadyKind::Reconnected);
        // ... and the engine going away for good ends in Disconnected with the reason.
        fe.crash();
        until(&mut a, "disconnected", |a| matches!(a.status(), Status::Disconnected { .. }));
        let gone = if cfg!(windows) { "No engine is running" } else { "connection refused" };
        assert!(a.status().sentence().contains(gone), "{}", a.status().sentence());
    }

    /// Unix: a pipe is no file, so nothing stale or foreign can be where it goes.
    #[cfg(unix)]
    #[test]
    fn a_stale_socket_is_cleaned_but_a_regular_file_is_never_touched() {
        // Stale: a socket file nobody accepts on.
        let d = dir();
        std::fs::create_dir_all(d.join("rt")).unwrap();
        stale_socket(&d.join("rt/engine.sock"));
        let mut s = Session::supervise(spec(&[], None), opts(&d));
        s.wait_ready(T).unwrap();
        assert!(s.log().contains("removed a stale socket"));
        s.stop_if_clean().unwrap();

        // A regular file at the socket path: refused, left exactly as it was.
        let d = dir();
        std::fs::create_dir_all(d.join("rt")).unwrap();
        std::fs::write(d.join("rt/engine.sock"), "precious").unwrap();
        let mut s = Session::supervise(spec(&[], None), opts(&d));
        let err = s.wait_ready(T).unwrap_err();
        assert!(matches!(&err, Status::StartFailed { reason } if reason.contains("not a socket") && reason.contains("left untouched")), "{err:?}");
        assert_eq!(std::fs::read_to_string(d.join("rt/engine.sock")).unwrap(), "precious");
        assert!(s.pids().is_empty(), "no engine was started");
    }

    /// A live engine at the endpoint: refused, and it keeps serving.
    #[test]
    fn an_endpoint_a_live_engine_serves_is_never_taken() {
        let d = dir();
        std::fs::create_dir_all(d.join("rt")).unwrap();
        let fe = FakeEngine::start(&endpoint_in(&d.join("rt")), FakeConfig::default(), None).unwrap();
        let mut s = Session::supervise(spec(&[], None), opts(&d));
        let err = s.wait_ready(T).unwrap_err();
        assert!(matches!(&err, Status::StartFailed { reason } if reason.contains("already running")), "{err:?}");
        let mut probe = Session::attach(&fe.socket, opts(&d));
        probe.wait_ready(T).unwrap();
        fe.stop();
    }

    #[test]
    fn a_seek_is_not_an_unsaved_change_but_a_tempo_edit_is() {
        let d = dir();
        let fe = FakeEngine::start(&endpoint_in(&d), FakeConfig::default(), None).unwrap();
        let mut s = Session::attach(&fe.socket, opts(&d));
        s.wait_ready(T).unwrap();
        until(&mut s, "subscribed", |s| s.subscription().is_some());
        call(&s, "transport.seek", json!({"ticks": 96}));
        let t0 = Instant::now();
        let mut seen = Vec::new();
        while !seen.iter().any(|e: &serde_json::Value| e["command"] == "transport.seek") {
            assert!(t0.elapsed() < T, "the seek's event never arrived");
            s.tick();
            seen.extend(s.take_events());
            std::thread::sleep(Duration::from_millis(5));
        }
        assert!(!s.project().modified(), "a seek made the project look unsaved");
        call(&s, "transport.set_tempo", json!({"bpm": 99}));
        until(&mut s, "the tempo edit counted", |s| s.project().modified());
    }

    /// The regular read is an hour away here: the save alone makes the project clean and names its file.
    #[test]
    fn a_save_is_known_at_once_and_not_at_the_next_regular_read() {
        let d = dir();
        let fe = FakeEngine::start(&endpoint_in(&d), FakeConfig::default(), None).unwrap();
        fe.apply("track.add", json!({"type": "instrument", "name": "Bass"})).unwrap();
        assert!(fe.modified());
        let mut s = Session::attach(&fe.socket, SessionOptions { state_poll: Duration::from_secs(3600), ..opts(&d) });
        s.wait_ready(T).unwrap();
        until(&mut s, "subscribed, the edit read", |s| s.subscription().is_some() && s.project().engine_modified);
        let song = d.join("song.mmpz");
        call(&s, "project.save", json!({"path": song}));
        until(&mut s, "the save seen", |s| !s.project().modified());
        until(&mut s, "the file read", |s| s.project().file.as_deref() == Some(song.as_path()));
    }

    #[test]
    fn keepalive_holds_an_idle_connection_that_the_engine_would_close() {
        // Ten pings to an idle limit, so that a build machine that stalls for a few of them does not look like a lost
        // connection (150 ms did: hosted windows, 2026-12-22); and more than two limits watched.
        let (ping, limit) = (Duration::from_millis(80), Duration::from_millis(800));
        let d = dir();
        let sock = endpoint_in(&d);
        let _fe = FakeEngine::start(&sock, FakeConfig { idle_close: Some(limit), ..Default::default() }, None).unwrap();
        let quiet = |keepalive| SessionOptions {
            subscribe_events: false,
            state_poll: Duration::from_secs(3600),
            conn: zene_link::ConnOptions { keepalive, ..Default::default() },
            ..opts(&d)
        };
        let mut with = Session::attach(&sock, quiet(Some(ping)));
        with.wait_ready(T).unwrap();
        let mut without = Session::attach(&sock, quiet(None));
        without.wait_ready(T).unwrap();
        let t0 = Instant::now();
        while t0.elapsed() < limit * 5 / 2 {
            with.tick();
            without.tick();
            std::thread::sleep(Duration::from_millis(10));
        }
        assert_eq!(with.generation(), 1, "with keep-alive the first connection is still the one: {:#?}", with.history());
        assert!(with.status().is_ready());
        assert!(without.generation() > 1 || !without.status().is_ready(), "without keep-alive the engine closes the idle connection: {:#?}", without.history());
    }

    #[test]
    fn quitting_never_discards_unsaved_changes_without_an_explicit_choice() {
        let d = dir();
        let song = saved_project(&d, &["Bass"]);
        let mut s = Session::supervise(spec(&[], Some(&song)), opts(&d));
        s.wait_ready(T).unwrap();
        let pid = s.pid().unwrap();
        // The engine does not set `modified` for a tempo change; its event still counts.
        call(&s, "transport.set_tempo", json!({"bpm": 133}));
        assert_eq!(call(&s, "project.get_state", json!({}))["modified"], false);
        until(&mut s, "event seen", |s| s.project().changed_since_save);
        assert_eq!(s.exit_check(), ExitCheck::Unsaved { file: Some(song.clone()), known: true });
        assert!(matches!(s.stop_if_clean(), Err(LinkError::UnsavedChanges(_))));
        assert!(alive(pid) && s.status().is_ready(), "refusing to quit leaves the engine running");
        assert_eq!(s.exit(ExitChoice::Cancel).unwrap(), ExitOutcome::Cancelled);
        assert!(alive(pid));
        let out = s.exit(ExitChoice::Save).unwrap();
        assert!(matches!(out, ExitOutcome::Stopped { exit: Some(e) } if e.is_clean()), "{out:?}");
        assert_eq!(load_project(&song).unwrap()["tempo"], 133, "the saved file holds the edit");

        // Discard: chosen explicitly, the edit is not written.
        let mut s = Session::supervise(spec(&[], Some(&song)), opts(&dir()));
        s.wait_ready(T).unwrap();
        call(&s, "track.add", json!({"name": "Scratch"}));
        assert!(matches!(s.exit_check(), ExitCheck::Unsaved { .. }));
        assert!(matches!(s.exit(ExitChoice::Discard).unwrap(), ExitOutcome::Stopped { exit: Some(e) } if e.is_clean()));
        assert_eq!(load_project(&song).unwrap()["tracks"], json!(["Bass"]));
    }

    #[test]
    fn discard_while_the_connection_is_down_stops_the_engine_at_once() {
        let d = dir();
        let mut s = Session::supervise(spec(&[], None), opts(&d));
        s.wait_ready(T).unwrap();
        let pid = s.pid().unwrap();
        s.connection().unwrap().close();
        // Save cannot work without a connection: refused, engine untouched.
        assert!(s.exit(ExitChoice::Save).is_err());
        assert!(alive(pid));
        let t0 = Instant::now();
        let out = s.exit(ExitChoice::Discard).unwrap();
        assert!(matches!(out, ExitOutcome::Stopped { exit: Some(e) } if e.signal == if cfg!(unix) { Some(15) } else { None }), "{out:?}");
        assert!(t0.elapsed() < Duration::from_secs(3), "no wait for a quit that never reached the engine");
    }

    #[test]
    fn an_untitled_project_cannot_be_saved_on_quit_until_it_has_a_file() {
        let d = dir();
        let mut s = Session::supervise(spec(&[], None), opts(&d));
        s.wait_ready(T).unwrap();
        let pid = s.pid().unwrap();
        call(&s, "track.add", json!({"name": "New idea"}));
        assert_eq!(s.exit_check(), ExitCheck::Unsaved { file: None, known: true });
        let err = s.exit(ExitChoice::Save).unwrap_err();
        assert!(matches!(&err, LinkError::UnsavedChanges(m) if m.contains("never been saved") && m.contains("Save As")), "{err}");
        assert!(alive(pid) && s.status().is_ready());
        let target = d.join("idea.json");
        assert!(matches!(s.exit(ExitChoice::SaveAs(target.clone())).unwrap(), ExitOutcome::Stopped { .. }));
        assert!(load_project(&target).unwrap()["tracks"].as_array().unwrap().iter().any(|t| t == "New idea"));
    }

    #[test]
    fn attached_engines_are_never_stopped_and_dropped_sessions_keep_unsaved_engines_alive() {
        let d = dir();
        let sock = endpoint_in(&d);
        let fe = FakeEngine::start(&sock, FakeConfig::default(), None).unwrap();
        let mut a = Session::attach(&sock, opts(&d));
        a.wait_ready(T).unwrap();
        call(&a, "track.add", json!({"name": "x"}));
        assert_eq!(a.exit_check(), ExitCheck::Detach);
        assert_eq!(a.exit(ExitChoice::Discard).unwrap(), ExitOutcome::Detached);
        drop(a);
        assert_eq!(fe.quit_requested(), None, "no control.quit reached the attached engine");
        assert!(!fe.requests().iter().any(|r| r["cmd"] == "control.quit"));

        // A supervised session dropped with unsaved changes leaves its engine running.
        let mut s = Session::supervise(spec(&[], None), opts(&dir()));
        s.wait_ready(T).unwrap();
        call(&s, "track.add", json!({"name": "unsaved"}));
        until(&mut s, "noticed", |s| s.project().modified());
        let pid = s.pid().unwrap();
        drop(s);
        assert!(alive(pid), "the engine with unsaved changes was left running");
        kill(pid);
        // ... and one with nothing unsaved is stopped.
        let mut s = Session::supervise(spec(&[], None), opts(&dir()));
        s.wait_ready(T).unwrap();
        until(&mut s, "state", |s| s.project().known);
        let pid = s.pid().unwrap();
        drop(s);
        let t0 = Instant::now();
        while alive(pid) && t0.elapsed() < T {
            std::thread::sleep(Duration::from_millis(10));
        }
        assert!(!alive(pid));
    }

    fn gone_within(pid: u32, limit: Duration) -> bool {
        let t0 = Instant::now();
        while alive(pid) && t0.elapsed() < limit {
            std::thread::sleep(Duration::from_millis(10));
        }
        !alive(pid)
    }

    /// A throwaway run (`SessionOptions::disposable`: what `zene-rune --snap` asks for) never leaves
    /// its engine behind: not with unsaved changes, and not when the engine never became ready.
    #[test]
    fn a_disposable_session_always_stops_its_engine_and_saves_nothing() {
        let d = dir();
        let song = d.join("song.mmp");
        std::fs::write(&song, r#"{"tempo": 120, "tracks": ["Bass"]}"#).unwrap();
        let mut s = Session::supervise(spec(&[], Some(&song)), SessionOptions { disposable: true, ..opts(&d) });
        s.wait_ready(T).unwrap();
        call(&s, "track.add", json!({"name": "unsaved"}));
        until(&mut s, "noticed", |s| s.project().modified());
        assert!(matches!(s.exit_check(), ExitCheck::Unsaved { .. }), "the case that used to leave the engine running");
        let pid = s.pid().unwrap();
        assert!(zene_link::process::at_exit::guarded().contains(&pid), "named for the process-exit hook while it runs");
        let log = s.log().clone();
        drop(s);
        assert!(!alive(pid), "a disposable engine with unsaved changes is stopped when its session is dropped");
        assert!(log.contains("exit requested: Discard"));
        assert!(!zene_link::process::at_exit::guarded().contains(&pid), "un-named once its exit was seen");
        assert_eq!(load_project(&song).unwrap()["tracks"], json!(["Bass"]), "nothing was saved");

        // An engine that never reports ready answers no quit: it is ended by signal.
        let mut s = Session::supervise(spec(&[("FAKE_ZENE_NEVER_READY", "1")], None), SessionOptions { disposable: true, ..opts(&dir()) });
        until(&mut s, "a process", |s| s.pid().is_some());
        let pid = s.pid().unwrap();
        assert!(alive(pid));
        drop(s);
        assert!(!alive(pid), "a disposable engine that never became ready is stopped too");
        assert!(!zene_link::process::at_exit::guarded().contains(&pid));
    }

    /// The other half of `a_disposable_engine_ends_when_its_process_exits_without_dropping_the_session`:
    /// run by that test in a process of its own (never by a plain `cargo test`). It starts a disposable
    /// session, edits the project and leaves through `std::process::exit`, which drops nothing.
    #[test]
    #[ignore = "helper process of a_disposable_engine_ends_when_its_process_exits_without_dropping_the_session"]
    fn disposable_exit_helper() {
        let Some(d) = std::env::var_os("ZL_DISPOSABLE_EXIT_DIR").map(PathBuf::from) else { return };
        let mut s = Session::supervise(spec(&[], None), SessionOptions { disposable: true, ..opts(&d) });
        s.wait_ready(T).unwrap();
        call(&s, "track.add", json!({"name": "unsaved"}));
        until(&mut s, "noticed", |s| s.project().modified());
        std::fs::write(d.join("pid"), s.pid().unwrap().to_string()).unwrap();
        std::process::exit(7);
    }

    /// `std::process::exit` runs no destructor, so the session's own stop never happens (Rune's
    /// headless tooling ends that way on an error after the app was built). The engine is ended by
    /// the link's process-exit hook all the same.
    #[test]
    fn a_disposable_engine_ends_when_its_process_exits_without_dropping_the_session() {
        let d = dir();
        let out = Command::new(std::env::current_exe().unwrap())
            .args(["--exact", "on_engine::disposable_exit_helper", "--ignored", "--nocapture", "--test-threads=1"])
            .env("ZL_DISPOSABLE_EXIT_DIR", &d)
            .output()
            .unwrap();
        let said = format!("{}{}", String::from_utf8_lossy(&out.stdout), String::from_utf8_lossy(&out.stderr));
        assert_eq!(out.status.code(), Some(7), "the helper left through process::exit(7) with its session alive: {said}");
        let pid: u32 = std::fs::read_to_string(d.join("pid")).expect("the helper wrote its engine's pid").trim().parse().unwrap();
        let gone = gone_within(pid, T);
        if !gone {
            kill(pid);
        }
        assert!(gone, "engine {pid} outlived the process that started it: {said}");
        let log = std::fs::read_to_string(d.join("logs/protocol.log")).unwrap();
        assert!(log.contains("track.add") && !log.contains("exit requested"), "the project was edited and no session exit ran: {log}");
    }
}
