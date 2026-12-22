//! W8's real-engine rig (gated on `ZENE_ENGINE_BIN`): one supervised engine in a sandbox (own HOME
//! and TMPDIR, a `--config` naming the Dummy audio device: NO SOUND), the headless UI on it, and a
//! second connection that builds fixtures and reads the engine afresh. The engine is told to quit
//! when the rig is dropped, so a failed test leaves no process behind.

use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use rune::{Env, Key, KeyEvent, Mods, Runtime};
use serde_json::{Value, json};
use zene_link::runtime::Sandbox;
use zene_link::transport::default_transport;
use zene_link::{ConnOptions, Connection, EngineSpec, Session, SessionOptions};

use crate::command::Command;
use crate::engine::Engine;
use crate::state::*;
use crate::ui;
use crate::zene::ZeneEngine;

pub const T: Duration = Duration::from_secs(60);

pub fn call(c: &Connection, cmd: &str, args: Value) -> Value {
    c.call(cmd, args.clone(), T).unwrap_or_else(|e| panic!("{cmd} {args}: {e}"))
}

pub struct Rig {
    pub rt: Runtime<App>,
    pub c2: Connection,
    pub ev: PathBuf,
    sock: PathBuf,
}

impl Drop for Rig {
    fn drop(&mut self) {
        // Always ask the engine to go (a passing test has already quit through the UI).
        if let Ok(c) = Connection::open(&*default_transport(), &self.sock, ConnOptions::default()) {
            let _ = c.call("control.quit", json!({"save": false}), Duration::from_secs(5));
        }
    }
}

impl Rig {
    /// Start an engine for test `name` (evidence in `$ZENE_ENGINE_EVIDENCE/<name>/`); `None` (and
    /// `DID NOT RUN` printed) without `ZENE_ENGINE_BIN`.
    pub fn start(name: &str) -> Option<Rig> {
        Rig::start_with(name, None)
    }
    /// As `start`, the engine on its own in-process MIDI client: `midi.test_inject` plays its inputs, and no
    /// port of the machine is opened (W19).
    pub fn start_midi(name: &str) -> Option<Rig> {
        Rig::start_with(name, Some("Test (in-process, no device)"))
    }
    fn start_with(name: &str, mididev: Option<&str>) -> Option<Rig> {
        let Some(bin) = std::env::var_os("ZENE_ENGINE_BIN").map(PathBuf::from) else {
            eprintln!("DID NOT RUN {name}: set ZENE_ENGINE_BIN (see rune/README.md)");
            return None;
        };
        let base = std::env::var_os("ZENE_ENGINE_EVIDENCE").map(PathBuf::from).unwrap_or_else(|| std::env::temp_dir().join(format!("zene-rune-real-{}", std::process::id())));
        let ev = base.join(name);
        let _ = std::fs::remove_dir_all(&ev);
        std::fs::create_dir_all(&ev).unwrap();
        eprintln!("{name}: evidence in {}", ev.display());
        let sb = Sandbox::create(&ev.join("sandbox")).unwrap();
        if let Some(m) = mididev {
            let c = std::fs::read_to_string(&sb.config).unwrap();
            let with = c.replacen(" audiodev=", &format!(" mididev=\"{m}\" audiodev="), 1);
            assert_ne!(c, with, "no audioengine line in the sandbox's config");
            std::fs::write(&sb.config, with).unwrap();
        }
        let spec = |project: Option<&Path>| EngineSpec { config: Some(sb.config.clone()), env: sb.env.clone(), cwd: Some(sb.root.clone()), project: project.map(Path::to_path_buf), ..EngineSpec::new(&bin) };
        let o = SessionOptions { runtime_dir: Some(PathBuf::from(format!("/tmp/zw8-{}-{}", std::process::id(), name.len()))), log_dir: Some(ev.join("ui")), ready_timeout: T, spawn_timeout: T, ..Default::default() };
        let mut e = ZeneEngine::start(Session::supervise(spec(None), o));
        let model = e.take_reload().expect("the first model");
        let mut app = App::with(model, Box::new(e));
        app.zoom_fit();
        let mut rt = Runtime::new(app, ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
        rt.on_key = Some(crate::on_key);
        rt.poll = Some(crate::poll);
        let sock = rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap().session.socket_path();
        let c2 = Connection::open(&*default_transport(), &sock, ConnOptions::default()).unwrap();
        let mut r = Rig { rt, c2, ev, sock };
        r.settle();
        Some(r)
    }
    pub fn frame(&mut self) {
        self.rt.frame(1.0 / 60.0);
        std::thread::sleep(Duration::from_millis(16));
    }
    pub fn link(&mut self) -> &mut ZeneEngine {
        self.rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap()
    }
    /// Until the UI has seen every event the engine has sent so far (the second connection's edits
    /// too: on a loaded machine their events can come after three quiet frames), then until it is idle.
    pub fn settle(&mut self) {
        let t0 = Instant::now();
        let sent = self.call("events.get_state", json!({}))["seq"].as_i64().unwrap_or(0);
        while self.link().store.last_seq().is_none_or(|seen| seen < sent) {
            self.frame();
            assert!(t0.elapsed() < T, "the UI has not seen event {sent}");
        }
        let mut quiet = 0;
        while quiet < 3 {
            self.frame();
            quiet = if self.rt.state.engine.idle() { quiet + 1 } else { 0 };
            assert!(t0.elapsed() < T, "not settled");
        }
    }
    pub fn call(&self, cmd: &str, args: Value) -> Value {
        call(&self.c2, cmd, args)
    }
    pub fn depth(&self) -> i64 {
        self.call("control.undo_depth", json!({}))["depth"].as_i64().unwrap_or(-1)
    }
    pub fn run(&mut self, c: Command) {
        self.rt.update(|s, _| s.run(c));
        self.settle();
    }
    pub fn key(&mut self, k: Key, mods: Mods) {
        self.rt.key(KeyEvent { key: k, mods });
        self.settle();
    }
    pub fn ctrl(&mut self, c: char, shift: bool) {
        let mac = cfg!(target_os = "macos");
        self.key(Key::Command(c), Mods { cmd: true, ctrl: !mac, logo: mac, shift, ..Mods::default() });
    }
    pub fn focus(&mut self, key: &str) {
        let k = key.to_string();
        self.rt.update(move |_, tx| tx.focus(k, true));
        self.frame();
    }
    /// Focus a control and press Space (a button's press from the keyboard).
    pub fn press(&mut self, key: &str) {
        self.focus(key);
        self.key(Key::Text(" ".into()), Mods::default());
    }
    pub fn rect(&self, key: &str) -> [f32; 4] {
        self.rt.presented(key).unwrap_or_else(|| panic!("no element {key}")).0
    }
    pub fn at(&self, key: &str) -> (f32, f32) {
        self.rt.find(key).unwrap_or_else(|| panic!("no element {key}"))
    }
    /// A pointer drag in six frames.
    pub fn drag(&mut self, from: (f32, f32), by: (f32, f32)) {
        self.rt.pointer_move(from.0, from.1);
        self.rt.pointer_down(from.0, from.1);
        for i in 1..=6 {
            let k = i as f32 / 6.0;
            self.rt.pointer_move(from.0 + by.0 * k, from.1 + by.1 * k);
            self.frame();
        }
        self.rt.pointer_up(from.0 + by.0, from.1 + by.1);
        self.settle();
    }
    pub fn reconcile(&mut self) -> Vec<String> {
        let p = self.rt.state.project.clone();
        self.link().reconcile(&p)
    }
    /// Save the project for the reference snapshots, then quit through the UI (discarding).
    pub fn finish(mut self, file: &str, evidence: &Value) {
        let path = self.ev.join(file);
        self.call("project.save", json!({"path": path.display().to_string()}));
        std::fs::write(self.ev.join("evidence.json"), serde_json::to_string_pretty(evidence).unwrap()).unwrap();
        self.rt.update(|s, _| s.run(Command::Quit));
        if self.rt.state.exit_prompt.is_some() {
            self.rt.update(|s, _| s.run(Command::ExitDiscard));
        }
        self.frame();
    }
}
