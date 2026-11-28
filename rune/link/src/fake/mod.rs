//! A small fake engine for the deterministic tests: a JSON-lines server on a unix socket that
//! answers the commands the link and the project store use, keeps a small project (tracks,
//! channels, clips, notes, tempo, an undo journal: [`project`]) that it saves to and opens from a
//! JSON file (track names and tempo only), and pushes `project_changed` events to subscribers. Run in-process ([`FakeEngine::start`]) or as the `zene-fake-engine`
//! binary, which the supervisor can spawn, kill and watch like the real engine.
//!
//! It copies the real engine's observed behaviour where the link depends on it: `control.ping`'s
//! fields, `control.quit {save:true}` refused without a project file, the 30 s idle close (here
//! configurable) skipped for subscribed connections, `id:-1` for an unparsable request, and the
//! engine's `modified` flag NOT being set by `transport.set_tempo` (measured on the real engine,
//! see the README), so the link's own unsaved-change tracking is exercised.
//!
//! Test hooks reproduce what the store must survive: edits from another client
//! ([`FakeEngine::apply`]), events held back behind later replies ([`FakeEngine::hold_events`]),
//! replies held back behind later ones ([`FakeEngine::hold_replies`]), raw lines
//! ([`FakeEngine::inject`]), an `events_overflow` that ends subscriptions ([`FakeEngine::overflow`]),
//! a new engine session id ([`FakeEngine::new_session`]).
//!
//! It is a fixture, not a model of the engine; the real-engine tests (`tests/real_engine.rs`) are
//! the evidence that the link works with the real thing.

#[derive(Clone, Debug)]
pub struct FakeConfig {
    /// `interface: "none"` (serve mode) or `"qt"`.
    pub serve: bool,
    pub proto: i64,
    /// `engine_ready` turns true this long after start.
    pub ready_after: std::time::Duration,
    pub never_ready: bool,
    /// Close a connection with no subscription after this much silence.
    pub idle_close: Option<std::time::Duration>,
    /// Answer `mixer.meters` as an engine from before Q050-519 would (an unknown command).
    pub no_meters: bool,
    /// `render.render` takes at least this long (its reply is deferred; other connections go on).
    pub render_delay: std::time::Duration,
}

impl Default for FakeConfig {
    fn default() -> Self {
        FakeConfig { serve: true, proto: 1, ready_after: std::time::Duration::ZERO, never_ready: false, idle_close: None, no_meters: false, render_delay: std::time::Duration::ZERO }
    }
}

impl FakeConfig {
    /// The configuration the `zene-fake-engine` binary reads from its environment.
    pub fn from_env() -> FakeConfig {
        let var = |k: &str| std::env::var(k).ok();
        FakeConfig {
            serve: var("FAKE_ZENE_NOT_SERVE").as_deref() != Some("1"),
            proto: var("FAKE_ZENE_PROTO").and_then(|v| v.parse().ok()).unwrap_or(1),
            ready_after: std::time::Duration::from_millis(var("FAKE_ZENE_READY_MS").and_then(|v| v.parse().ok()).unwrap_or(0)),
            never_ready: var("FAKE_ZENE_NEVER_READY").as_deref() == Some("1"),
            idle_close: var("FAKE_ZENE_IDLE_MS").and_then(|v| v.parse().ok()).map(std::time::Duration::from_millis),
            no_meters: var("FAKE_ZENE_NO_METERS").as_deref() == Some("1"),
            render_delay: std::time::Duration::ZERO,
        }
    }
}

#[cfg(unix)]
pub mod project;
#[cfg(unix)]
pub mod transport;

#[cfg(unix)]
pub use imp::*;

#[cfg(unix)]
mod imp {
    use std::collections::HashMap;
    use std::io::{BufRead, BufReader, Write};
    use std::os::unix::net::{UnixListener, UnixStream};
    use std::path::{Path, PathBuf};
    use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
    use std::sync::{Arc, Condvar, Mutex};
    use std::time::{Duration, Instant};

    use serde_json::{Value, json};

    use super::FakeConfig;
    use super::project::{FProject, is_edit};
    use super::transport::Clock;

    type Writer = Arc<Mutex<UnixStream>>;

    struct State {
        project: FProject,
        undo: Vec<FProject>,
        redo: Vec<FProject>,
    }

    struct Shared {
        cfg: FakeConfig,
        /// Playback: not project state (never journalled or saved), as in the engine.
        clock: Mutex<Clock>,
        started: Instant,
        state: Mutex<State>,
        subscribers: Mutex<HashMap<u64, Writer>>,
        streams: Mutex<HashMap<u64, UnixStream>>,
        writers: Mutex<HashMap<u64, Writer>>,
        seq: Mutex<u64>,
        session: Mutex<String>,
        next_conn: AtomicU64,
        stop: AtomicBool,
        quit: Mutex<Option<bool>>,
        quit_cv: Condvar,
        /// Every request line received, for assertions.
        requests: Mutex<Vec<Value>>,
        /// While `Some`, events are kept here instead of being written (`hold_events`).
        held_events: Mutex<Option<Vec<String>>>,
        /// Replies to this command are kept back until `release_replies` (`hold_replies`).
        hold_cmd: Mutex<Option<String>>,
        held_replies: Mutex<Vec<(Writer, String)>>,
        /// Requests naming this command are refused (`refuse`).
        refuse_cmd: Mutex<Option<String>>,
    }

    pub struct FakeEngine {
        shared: Arc<Shared>,
        pub socket: PathBuf,
    }

    impl FakeEngine {
        /// Listen at `socket` and serve until stopped, crashed or quit. `project` is opened first.
        pub fn start(socket: &Path, cfg: FakeConfig, project: Option<&Path>) -> std::io::Result<FakeEngine> {
            let p = match project {
                Some(path) => FProject::load(path)?,
                None => FProject::with_tracks(&["Bass".to_string(), "Keys".to_string()], 120),
            };
            FakeEngine::start_with(socket, cfg, p)
        }

        /// Listen at `socket` serving `project` (built by the test).
        pub fn start_with(socket: &Path, cfg: FakeConfig, project: FProject) -> std::io::Result<FakeEngine> {
            let listener = UnixListener::bind(socket)?;
            let shared = Arc::new(Shared {
                cfg,
                clock: Mutex::new(Clock::default()),
                started: Instant::now(),
                state: Mutex::new(State { project, undo: Vec::new(), redo: Vec::new() }),
                subscribers: Mutex::new(HashMap::new()),
                streams: Mutex::new(HashMap::new()),
                writers: Mutex::new(HashMap::new()),
                seq: Mutex::new(0),
                session: Mutex::new(format!("fake-session-{}", std::process::id())),
                next_conn: AtomicU64::new(0),
                stop: AtomicBool::new(false),
                quit: Mutex::new(None),
                quit_cv: Condvar::new(),
                requests: Mutex::new(Vec::new()),
                held_events: Mutex::new(None),
                hold_cmd: Mutex::new(None),
                held_replies: Mutex::new(Vec::new()),
                refuse_cmd: Mutex::new(None),
            });
            let sh = shared.clone();
            std::thread::spawn(move || {
                for s in listener.incoming() {
                    if sh.stop.load(Ordering::SeqCst) {
                        break;
                    }
                    let Ok(s) = s else { continue };
                    let id = sh.next_conn.fetch_add(1, Ordering::SeqCst);
                    if let Ok(c) = s.try_clone() {
                        sh.streams.lock().unwrap().insert(id, c);
                    }
                    let sh2 = sh.clone();
                    std::thread::spawn(move || serve(sh2, id, s));
                }
            });
            Ok(FakeEngine { shared, socket: socket.to_path_buf() })
        }

        /// Block until a client sent `control.quit`; returns its `save` flag.
        pub fn wait_quit(&self) -> bool {
            let mut q = self.shared.quit.lock().unwrap();
            while q.is_none() {
                q = self.shared.quit_cv.wait(q).unwrap();
            }
            q.unwrap()
        }

        /// The `save` flag of a `control.quit` received so far, if any.
        pub fn quit_requested(&self) -> Option<bool> {
            *self.shared.quit.lock().unwrap()
        }

        /// Close every connection (the engine dropping its clients) but keep serving.
        pub fn drop_connections(&self) {
            for (_, s) in self.shared.streams.lock().unwrap().drain() {
                let _ = s.shutdown(std::net::Shutdown::Both);
            }
            self.shared.subscribers.lock().unwrap().clear();
            self.shared.writers.lock().unwrap().clear();
        }

        /// Stop like a crash: connections close, the socket file stays behind (stale).
        pub fn crash(&self) {
            self.shared.stop.store(true, Ordering::SeqCst);
            self.drop_connections();
            let _ = UnixStream::connect(&self.socket); // wake the accept loop so it ends
        }

        /// Stop like a clean quit: as `crash`, and the socket file is removed.
        pub fn stop(&self) {
            self.crash();
            let _ = std::fs::remove_file(&self.socket);
        }

        pub fn requests(&self) -> Vec<Value> {
            self.shared.requests.lock().unwrap().clone()
        }
        /// How many requests named `cmd`.
        pub fn count(&self, cmd: &str) -> usize {
            self.shared.requests.lock().unwrap().iter().filter(|r| r["cmd"] == cmd).count()
        }
        /// Change the project as another control client would (it emits an event).
        pub fn edit_from_outside(&self, track: &str) {
            let _ = self.apply("track.add", json!({"type": "instrument", "name": track}));
        }
        /// Run `cmd` as another control client would: the project changes and subscribers get the event.
        pub fn apply(&self, cmd: &str, args: Value) -> Result<Value, String> {
            handle(&self.shared, None, cmd, &args).map_err(|(k, m)| format!("{k}: {m}"))
        }
        /// A copy of the fake's project, to compare with what a client shows.
        pub fn project(&self) -> FProject {
            self.shared.state.lock().unwrap().project.clone()
        }
        pub fn project_file(&self) -> Option<PathBuf> {
            self.shared.state.lock().unwrap().project.file.clone()
        }
        pub fn modified(&self) -> bool {
            self.shared.state.lock().unwrap().project.modified
        }
        /// The play head now (sub-tick), as `mixer.meters` would report it.
        pub fn position(&self) -> f64 {
            let st = self.shared.state.lock().unwrap();
            self.shared.clock.lock().unwrap().position(&st.project)
        }
        pub fn playing(&self) -> bool {
            self.shared.clock.lock().unwrap().playing
        }
        pub fn metronome(&self) -> bool {
            self.shared.clock.lock().unwrap().metronome
        }
        /// The newest event seq.
        pub fn seq(&self) -> u64 {
            *self.shared.seq.lock().unwrap()
        }
        /// Keep events back (`true`) until `flush_events`, so they arrive after later replies,
        /// as the real engine's sometimes do.
        pub fn hold_events(&self, on: bool) {
            let mut h = self.shared.held_events.lock().unwrap();
            if on && h.is_none() {
                *h = Some(Vec::new());
            }
            if !on {
                drop(h);
                self.flush_events();
                *self.shared.held_events.lock().unwrap() = None;
            }
        }
        /// Write the events held so far (holding goes on if it was on).
        pub fn flush_events(&self) {
            let lines: Vec<String> = self.shared.held_events.lock().unwrap().as_mut().map(std::mem::take).unwrap_or_default();
            for l in lines {
                write_subscribers(&self.shared, &l);
            }
        }
        /// Write only the oldest `n` events held so far.
        pub fn flush_events_n(&self, n: usize) {
            let lines: Vec<String> = self.shared.held_events.lock().unwrap().as_mut().map(|h| h.drain(..n.min(h.len())).collect()).unwrap_or_default();
            for l in lines {
                write_subscribers(&self.shared, &l);
            }
        }
        /// Keep replies to `cmd` back until `release_replies` (later requests are answered first).
        pub fn hold_replies(&self, cmd: Option<&str>) {
            *self.shared.hold_cmd.lock().unwrap() = cmd.map(String::from);
        }
        pub fn release_replies(&self) {
            *self.shared.hold_cmd.lock().unwrap() = None;
            for (w, line) in self.shared.held_replies.lock().unwrap().drain(..) {
                let _ = w.lock().unwrap().write_all(line.as_bytes());
            }
        }
        /// Refuse every request naming `cmd` (kind `refused`) until called with `None`, as the
        /// engine refuses `transport.play` without an audio device.
        pub fn refuse(&self, cmd: Option<&str>) {
            *self.shared.refuse_cmd.lock().unwrap() = cmd.map(String::from);
        }
        /// Write a raw line to every connection (malformed input, foreign events).
        pub fn inject(&self, line: &str) {
            let ws: Vec<Writer> = self.shared.writers.lock().unwrap().values().cloned().collect();
            for w in ws {
                let _ = writeln!(w.lock().unwrap(), "{line}");
            }
        }
        /// As the engine when a subscriber falls behind: one `events_overflow` line, and the
        /// subscription ends.
        pub fn overflow(&self) {
            let first = *self.shared.seq.lock().unwrap() + 1;
            let line = format!("{}\n", json!({"event": "events_overflow", "session": *self.shared.session.lock().unwrap(), "first_missed_seq": first, "message": "this subscription has ended"}));
            let subs: Vec<Writer> = self.shared.subscribers.lock().unwrap().drain().map(|(_, w)| w).collect();
            for w in subs {
                let _ = w.lock().unwrap().write_all(line.as_bytes());
            }
        }
        /// A different engine session id from now on (as if another instance answered).
        pub fn new_session(&self, id: &str) {
            *self.shared.session.lock().unwrap() = id.to_string();
        }
    }

    /// Read a fake project file.
    pub fn load_project(path: &Path) -> std::io::Result<Value> {
        let text = std::fs::read_to_string(path)?;
        serde_json::from_str(&text).map_err(|e| std::io::Error::new(std::io::ErrorKind::InvalidData, e))
    }

    fn write_subscribers(sh: &Shared, line: &str) {
        let subs: Vec<Writer> = sh.subscribers.lock().unwrap().values().cloned().collect();
        for s in subs {
            let _ = s.lock().unwrap().write_all(line.as_bytes());
        }
    }

    fn emit(sh: &Shared, kind: &str, command: &str, args: Value) {
        let seq = {
            let mut s = sh.seq.lock().unwrap();
            *s += 1;
            *s
        };
        let session = sh.session.lock().unwrap().clone();
        let line = format!("{}\n", json!({"event": "project_changed", "command": command, "args": args, "kind": kind, "seq": seq, "session": session, "source": "command"}));
        let mut held = sh.held_events.lock().unwrap();
        match held.as_mut() {
            Some(h) => h.push(line),
            None => {
                drop(held);
                write_subscribers(sh, &line);
            }
        }
    }

    fn serve(sh: Arc<Shared>, conn: u64, s: UnixStream) {
        let w: Writer = Arc::new(Mutex::new(match s.try_clone() {
            Ok(w) => w,
            Err(_) => return,
        }));
        sh.writers.lock().unwrap().insert(conn, w.clone());
        let mut r = BufReader::new(s);
        let mut line = String::new();
        loop {
            let subscribed = sh.subscribers.lock().unwrap().contains_key(&conn);
            let _ = r.get_ref().set_read_timeout(if subscribed { None } else { sh.cfg.idle_close });
            line.clear();
            match r.read_line(&mut line) {
                Ok(0) | Err(_) => break,
                Ok(_) => {}
            }
            let req: Value = match serde_json::from_str(line.trim()) {
                Ok(v) => v,
                Err(e) => {
                    let _ = writeln!(w.lock().unwrap(), "{}", json!({"id": -1, "ok": false, "error": {"kind": "invalid_args", "message": format!("malformed JSON request: {e}")}}));
                    continue;
                }
            };
            sh.requests.lock().unwrap().push(req.clone());
            let cmd = req["cmd"].as_str().unwrap_or("").to_string();
            let reply = match handle(&sh, Some((conn, &w)), &cmd, &req["args"]) {
                Ok(result) => json!({"id": req["id"], "ok": true, "result": result}),
                Err((kind, message)) => json!({"id": req["id"], "ok": false, "error": {"kind": kind, "message": message}}),
            };
            let text = format!("{reply}\n");
            if sh.hold_cmd.lock().unwrap().as_deref() == Some(cmd.as_str()) {
                sh.held_replies.lock().unwrap().push((w.clone(), text));
            } else {
                let _ = w.lock().unwrap().write_all(text.as_bytes());
            }
            if cmd == "control.quit" && reply["ok"] == true {
                let save = req["args"]["save"].as_bool().unwrap_or(false);
                *sh.quit.lock().unwrap() = Some(save);
                sh.quit_cv.notify_all();
            }
        }
        sh.subscribers.lock().unwrap().remove(&conn);
        sh.streams.lock().unwrap().remove(&conn);
        sh.writers.lock().unwrap().remove(&conn);
    }

    type Reply = Result<Value, (&'static str, String)>;

    /// One command. `conn` is the requesting connection (`None`: a test acting as another client).
    fn handle(sh: &Shared, conn: Option<(u64, &Writer)>, cmd: &str, args: &Value) -> Reply {
        let ready = !sh.cfg.never_ready && sh.started.elapsed() >= sh.cfg.ready_after;
        if !ready && cmd != "control.ping" {
            return Err(("not_ready", "the engine is still starting".into()));
        }
        if conn.is_some() && sh.refuse_cmd.lock().unwrap().as_deref() == Some(cmd) {
            return Err(("refused", format!("{cmd} is refused by the test")));
        }
        let session = sh.session.lock().unwrap().clone();
        match cmd {
            "control.ping" => {
                return Ok(json!({"pong": true, "engine_ready": ready, "interface": if sh.cfg.serve { "none" } else { "qt" }, "proto": sh.cfg.proto, "version": "fake-1", "reason": if ready { "" } else { "loading the project" }}));
            }
            "events.subscribe" => {
                let Some((id, w)) = conn else { return Err(("refused", "no connection".into())) };
                let seq = *sh.seq.lock().unwrap();
                sh.subscribers.lock().unwrap().insert(id, w.clone());
                return Ok(json!({"subscription": format!("sub-{id}"), "seq": seq, "session": session, "queue_limit": args["queue_limit"].as_i64().unwrap_or(256)}));
            }
            "events.get_state" => return Ok(json!({"seq": *sh.seq.lock().unwrap(), "session": session, "overflows": 0})),
            _ => {}
        }
        if let Some(r) = super::transport::handle(sh.cfg.no_meters, &sh.clock, &sh.state, |st: &State| &st.project, cmd, args) {
            if cmd == "transport.seek" && r.is_ok() {
                // As the engine: a seek is journalled (not here) and announced.
                emit(sh, "edit", cmd, args.clone());
            }
            return r;
        }
        if cmd == "render.render" {
            let project = sh.state.lock().unwrap().project.clone();
            std::thread::sleep(sh.cfg.render_delay);
            return super::transport::render(&project, args);
        }
        let mut st = sh.state.lock().unwrap();
        if let Some(r) = st.project.read(cmd, args) {
            return r;
        }
        match cmd {
            "project.save" => {
                let path = args["path"].as_str().map(PathBuf::from).or_else(|| st.project.file.clone()).ok_or(("refused", "the project has no file; pass path".to_string()))?;
                st.project.save(&path).map_err(|e| ("io", e.to_string()))?;
                drop(st);
                emit(sh, "edit", "project.save", args.clone());
                Ok(json!({"saved": true, "file": path.display().to_string()}))
            }
            "project.open" => {
                let path = PathBuf::from(args["path"].as_str().unwrap_or(""));
                st.project = FProject::load(&path).map_err(|e| ("io", e.to_string()))?;
                st.undo.clear();
                st.redo.clear();
                drop(st);
                emit(sh, "project_replaced", "project.open", args.clone());
                Ok(json!({"file": path.display().to_string()}))
            }
            "control.quit" => {
                let save_it = args["save"].as_bool().unwrap_or(false);
                if save_it {
                    let file = st.project.file.clone().ok_or(("refused", "control.quit with save:true needs a project file; call project.save first".to_string()))?;
                    st.project.save(&file).map_err(|e| ("io", e.to_string()))?;
                }
                Ok(json!({"quitting": true, "save_requested": save_it, "project_modified": st.project.modified}))
            }
            "control.undo" | "control.redo" => {
                let (from, kind) = if cmd == "control.undo" { (st.undo.pop(), "undo") } else { (st.redo.pop(), "redo") };
                let Some(prev) = from else { return Ok(json!({"undone": false, "redone": false, "can_undo": !st.undo.is_empty(), "can_redo": !st.redo.is_empty()})) };
                let cur = std::mem::replace(&mut st.project, prev);
                let (file, modified) = (cur.file.clone(), true);
                st.project.file = file;
                st.project.modified = modified;
                if kind == "undo" { st.redo.push(cur) } else { st.undo.push(cur) }
                let r = json!({"undone": kind == "undo", "redone": kind == "redo", "can_undo": !st.undo.is_empty(), "can_redo": !st.redo.is_empty()});
                drop(st);
                emit(sh, kind, cmd, json!({}));
                Ok(r)
            }
            _ => {
                let before = st.project.clone();
                match st.project.edit(cmd, args)? {
                    Some(r) => {
                        if is_edit(cmd) {
                            st.undo.push(before);
                            if st.undo.len() > 100 {
                                st.undo.remove(0);
                            }
                            st.redo.clear();
                            drop(st);
                            emit(sh, "edit", cmd, args.clone());
                        }
                        Ok(r)
                    }
                    None => Err(("not_found", format!("no command '{cmd}'"))),
                }
            }
        }
    }

    /// The `zene-fake-engine` binary's main: `--control-socket PATH [--engine] [--config X] [project]`.
    /// Exits 1 without `--control-socket`, `FAKE_ZENE_EXIT_AT_START=N` exits N before listening,
    /// and a `control.quit` ends it with 0 after removing the socket.
    ///
    /// `--stale-socket PATH` binds a socket at PATH and exits at once, leaving a socket file that
    /// nothing accepts on. Tests make their stale sockets this way: a listener bound and dropped in
    /// the test process itself can be inherited, for the moment between fork and exec, by a child
    /// another test is spawning, and that child then accepts the "refused" connect into its backlog
    /// (measured: 46 of 3,000 connects accepted with spawns running, 0 of 3,000 without).
    pub fn main_with(args: Vec<String>) -> i32 {
        if let (Some("--stale-socket"), Some(path)) = (args.get(1).map(String::as_str), args.get(2)) {
            return match UnixListener::bind(path) {
                Ok(_) => 0,
                Err(e) => {
                    eprintln!("fake engine: --stale-socket {path}: {e}");
                    2
                }
            };
        }
        if let Some(code) = std::env::var("FAKE_ZENE_EXIT_AT_START").ok().and_then(|v| v.parse().ok()) {
            eprintln!("fake engine: exiting at start with {code} as asked");
            return code;
        }
        let mut socket = None;
        let mut project = None;
        let mut it = args.into_iter().skip(1);
        while let Some(a) = it.next() {
            match a.as_str() {
                "--control-socket" => socket = it.next(),
                "--config" => {
                    it.next();
                }
                "--engine" => {}
                other => project = Some(PathBuf::from(other)),
            }
        }
        let Some(socket) = socket else {
            eprintln!("fake engine: --engine needs --control-socket");
            return 1;
        };
        let fe = match FakeEngine::start(Path::new(&socket), FakeConfig::from_env(), project.as_deref()) {
            Ok(f) => f,
            Err(e) => {
                eprintln!("fake engine: {e}");
                return 2;
            }
        };
        eprintln!("fake engine: listening at {socket}");
        fe.wait_quit();
        // Let the reply reach the client before the socket goes.
        std::thread::sleep(Duration::from_millis(20));
        fe.stop();
        0
    }
}

#[cfg(not(unix))]
pub fn main_with(_args: Vec<String>) -> i32 {
    eprintln!("zene-fake-engine: unix sockets only; the Windows transport is Q050-524");
    2
}
