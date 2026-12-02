//! `zene-rune --snap` with an engine it started always stops that engine: when the snapshot is
//! written, and when the run fails after the engine was started. Both runs edit the project
//! first, which is the case that used to leave an engine behind (a session dropped with unsaved
//! changes keeps its engine "so nothing is lost"; a headless run has nobody to ask and nothing to
//! keep, and Rune's headless tooling leaves through `std::process::exit` on an error, which drops
//! nothing at all).
//!
//! The engine is `zene-fake-engine`, a real process that `cargo test` builds for the workspace
//! beside `zene-rune`. No display, no sound, nothing outside the test's own directory.

#[cfg(not(unix))]
#[test]
fn snap_engine_tests_skipped_on_this_platform() {
    eprintln!("SKIPPED: the snapshot engine tests need the unix-socket transport; Windows is Q050-524");
}

#[cfg(unix)]
mod unix {
    use std::path::{Path, PathBuf};
    use std::process::{Command, Stdio};
    use std::time::{Duration, Instant};

    const RUNE: &str = env!("CARGO_BIN_EXE_zene-rune");
    /// A cold GPU start under a loaded machine is slow; a run that takes longer than this is hung.
    const RUN_LIMIT: Duration = Duration::from_secs(180);

    fn fake_engine() -> PathBuf {
        let p = Path::new(RUNE).parent().unwrap().join("zene-fake-engine");
        assert!(p.is_file(), "{} is missing: run `cargo test` for the workspace (rune/app), which builds it", p.display());
        p
    }

    fn dir(name: &str) -> PathBuf {
        let d = PathBuf::from(format!("/tmp/zr-snap-{}-{name}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        d
    }

    fn alive(pid: u32) -> bool {
        Command::new("kill").args(["-0", &pid.to_string()]).stderr(Stdio::null()).status().is_ok_and(|s| s.success())
    }

    struct Run {
        code: Option<i32>,
        /// The engine process the run started (from the link's protocol log).
        engine: u32,
        log: String,
        said: String,
    }

    /// One headless run that sets the tempo (an unsaved edit) and asks for a snapshot at `png`.
    fn snap(d: &Path, png: &Path) -> Run {
        let script = d.join("edit.txt");
        std::fs::write(&script, "transport.set_tempo 133\n").unwrap();
        let logs = d.join("logs");
        let out = std::fs::File::create(d.join("zene-rune.out")).unwrap();
        let mut child = Command::new(RUNE)
            .args(["--size", "1100x640", "--scale", "1", "--settle-ms", "5000", "--snap"])
            .arg(png)
            .arg("--engine-bin")
            .arg(fake_engine())
            .arg("--engine-log-dir")
            .arg(&logs)
            .arg("--rune-settings")
            .arg(d.join("rune-settings.json"))
            .arg("--recovery-dir")
            .arg(d.join("recovery"))
            .arg("--commands")
            .arg(&script)
            .env_remove("DISPLAY")
            .env_remove("WAYLAND_DISPLAY")
            .env_remove("ZENE_ENGINE_BIN")
            .env_remove("ZENE_CONTROL_SOCKET")
            .env("HOME", d)
            .env("XDG_CONFIG_HOME", d.join("config"))
            .env("XDG_STATE_HOME", d.join("state"))
            .env("XDG_CACHE_HOME", d.join("cache"))
            .stdin(Stdio::null())
            .stdout(out.try_clone().unwrap())
            .stderr(out)
            .spawn()
            .unwrap();
        let t0 = Instant::now();
        let status = loop {
            if let Some(s) = child.try_wait().unwrap() {
                break Some(s);
            }
            if t0.elapsed() > RUN_LIMIT {
                let _ = child.kill();
                let _ = child.wait();
                break None;
            }
            std::thread::sleep(Duration::from_millis(20));
        };
        let said = std::fs::read_to_string(d.join("zene-rune.out")).unwrap_or_default();
        let log = std::fs::read_to_string(logs.join("protocol.log")).unwrap_or_default();
        let engine = log.split("started engine process ").nth(1).and_then(|r| r.split(':').next()).and_then(|p| p.trim().parse().ok());
        let engine = engine.unwrap_or_else(|| panic!("no engine was started; zene-rune said: {said}; protocol log: {log}"));
        let status = status.unwrap_or_else(|| {
            stop_leftover(engine);
            panic!("zene-rune --snap did not end within {RUN_LIMIT:?}: {said}")
        });
        Run { code: status.code(), engine, log, said }
    }

    /// The engine has ended (bounded: an engine whose parent left through `exit` is reaped by init).
    fn engine_gone(r: &Run) -> bool {
        let t0 = Instant::now();
        while alive(r.engine) && t0.elapsed() < Duration::from_secs(10) {
            std::thread::sleep(Duration::from_millis(10));
        }
        let gone = !alive(r.engine);
        if !gone {
            stop_leftover(r.engine);
        }
        gone
    }

    /// A failed test leaves nothing behind: the pid is the one this test's own run logged.
    fn stop_leftover(pid: u32) {
        let _ = Command::new("kill").args(["-9", &pid.to_string()]).status();
    }

    #[test]
    fn a_snapshot_run_that_edits_the_project_stops_its_engine() {
        let d = dir("ok");
        let png = d.join("out.png");
        let r = snap(&d, &png);
        let gone = engine_gone(&r);
        assert!(r.log.contains("transport.set_tempo"), "the run edited the project (unsaved changes): {}", r.log);
        assert!(gone, "engine {} outlived a successful snapshot run: {}", r.engine, r.said);
        assert_eq!(r.code, Some(0), "{}", r.said);
        assert!(std::fs::metadata(&png).is_ok_and(|m| m.len() > 1000), "the snapshot was written: {}", r.said);
        assert!(r.log.contains("exit requested: Discard"), "stopped by the session, without saving: {}", r.log);
        let _ = std::fs::remove_dir_all(&d);
    }

    #[test]
    fn a_snapshot_run_that_fails_after_the_engine_started_stops_its_engine() {
        let d = dir("fail");
        // The snapshot cannot be written (its folder is a file), which Rune finds out only after
        // the app, and so the engine, was started; it then leaves through `std::process::exit`.
        std::fs::write(d.join("not-a-folder"), "x").unwrap();
        let png = d.join("not-a-folder/out.png");
        let r = snap(&d, &png);
        let gone = engine_gone(&r);
        assert!(r.log.contains("transport.set_tempo"), "the run edited the project (unsaved changes): {}", r.log);
        assert!(gone, "engine {} outlived a failed snapshot run: {}", r.engine, r.said);
        assert!(r.code.is_some_and(|c| c != 0) && !png.exists(), "the run failed: code {:?}: {}", r.code, r.said);
        let _ = std::fs::remove_dir_all(&d);
    }
}
