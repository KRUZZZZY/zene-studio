//! A small fake engine for the deterministic tests: a JSON-lines server on a unix socket (a named pipe on Windows, [`net`]) that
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

pub mod arrange;
mod arrange_edit;
pub mod clips;
pub mod desk;
pub mod devices;
pub mod editors;
pub mod library;
mod files;
pub mod mixer;
mod net;
pub use net::{alive, kill, tmp};
pub mod project;
pub mod record;
pub mod render;
pub mod transport;
pub mod surface;
/// W4: the note tools, harmony, tuning and launcher commands.
pub mod tools;
pub mod session;
/// W5 (wave 2): files and projects, complete.
pub mod projects;
mod projects_edit;
mod projects_jobs;
/// W6: the Settings catalogue, devices, update checks, crash reporter, safe start, help reads.
pub mod prefs;
/// W7: take lanes, warp, sample bakes (`w7.rs`); punch, options, captures, freeze, stems, video (`w7_rec.rs`).
pub mod w7;
pub mod w7_rec;
/// W11 (wave 3): project tools, mastering, metering, hardware I/O and surround.
pub mod w11;
/// W12 (wave 3): live code, theme roles, launcher bindings, ramps, OSC, collaboration, Link, MIDI clock, MCU.
pub mod studio;
/// W8: note pitch curves, MPE streams and step input.
mod curves;
/// W17 (wave 5): track knobs, song controllers, Pattern Editor track edits, bus freeze.
pub mod w17;
/// W14 (wave 4): single-note audition and the slice tool.
pub mod w14;
mod w18;
/// W8: visibility sets, spacers, roles, presets, input transform, articulations, section moves, VCA edits.
mod extras;
/// W8: mixer console, view options, meters, VCA nesting, hosting, layers, MIDI ports, controller maps, modulator formulas.
mod console;
/// W10: tags, categories, collections, browser history and sources, the index, plug-in organisation.
pub mod browse;
/// W9: rack zones, split, wrap, macro pair and targets, patcher state, layer zones, drum racks.
pub mod racks;
/// W9: chain wiring (`patcher.*`).
pub mod patcher;
/// W9: device options, the recorder, note delay, files opened in an instrument.
mod options;
/// W9: plug-in hosting (`oop.*`).
mod hosting;
/// W9: a layer instrument's parameters (`plugin.param_*` with plug-in `layer-<n>`).
mod layers;
// Wave 4, W16: the project notes.
pub mod w16;
/// W13 (wave 4): folder routing and summary clips, track versions, the Pattern Editor's tracks.
pub mod w13;
/// W13: a clip's gain envelope, pre-fades, snap point, link groups, and the arranger's view preferences.
mod w13_clip;
// W15: device tools measured on the real engine in wave 4 (no-op steps, parameter search), mixer view state.
mod w15;
// Wave-4 integration: unix-only like the `desk` and `project` modules it is written on (it was not gated).
pub mod w15_mix;
pub mod w16_browser;
pub mod w16_session;
pub mod w16_shell;
/// W20: the front end an engine without a window hands interface commands to; `shortcuts.*`; layouts.
pub mod w20;

pub use imp::*;

mod imp {
    use std::collections::HashMap;
    use std::io::{BufRead, BufReader, Write};
    use std::path::{Path, PathBuf};
    use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
    use std::sync::{Arc, Condvar, Mutex};
    use std::time::{Duration, Instant};

    use serde_json::{Value, json};

    use super::FakeConfig;
    use super::files;
    use super::net::{Conn, Listener};
    use super::project::{FProject, is_edit};
    use super::transport::Clock;

    type Writer = Arc<Mutex<Conn>>;

    /// The engine merges a run of the same command on the same target inside this window
    /// (docs/UNDO-BOUNDS.md in the engine tree).
    pub const MERGE_WINDOW: Duration = Duration::from_millis(400);

    impl State {
        fn merge_now(&self) -> Duration {
            self.merge_clock.unwrap_or_else(|| self.born.elapsed())
        }
    }

    pub(super) struct State {
        pub(super) project: FProject,
        pub(super) undo: Vec<FProject>,
        pub(super) redo: Vec<FProject>,
        /// The command each journal step recorded (the engine's `undone_command`).
        pub(super) undo_cmds: Vec<String>,
        pub(super) redo_cmds: Vec<String>,
        /// Commands each journal step holds (the engine merges a run of the same fader or pan
        /// command on the same target inside 400 ms into one step: its `undone_commands`).
        pub(super) undo_n: Vec<u32>,
        pub(super) redo_n: Vec<u32>,
        /// The newest step's (command, target, when on the merge clock), for that merge.
        pub(super) last_step: Option<(String, String, Duration)>,
        /// The clock the 400 ms merge reads: wall time since the engine started (`None`, as the
        /// engine), or a time a test sets and advances (`merge_clock`), so a test can say whether
        /// two requests fell inside the window instead of depending on how fast the machine is.
        pub(super) merge_clock: Option<Duration>,
        pub(super) born: Instant,
        /// The newest record is a `project.save` (Q050-512): `Some(false)` for a file's first save
        /// (the engine refuses to undo it: irreversible), `Some(true)` for a later one (the engine's
        /// undo then puts the previous revision back on disk and records that as a new step).
        pub(super) save_on_top: Option<bool>,
        /// Steps the 100-step bound evicted (`control.undo_depth`'s `evicted`).
        pub(super) evicted: u64,
        /// Files opened or saved, newest first (`project.recent`).
        pub(super) recent: Vec<PathBuf>,
        /// What `project.missing_assets` reports for any file (set by a test).
        pub(super) missing: Vec<String>,
        /// The session was opened without some sections (`project.open {sections}`): saving is refused.
        pub(super) partial: Option<String>,
        /// W5: the template folder, the render queue (session state, `projects_jobs.rs`).
        pub(super) w5: super::projects::FW5Session,
    }

    struct Shared {
        cfg: FakeConfig,
        /// Playback: not project state (never journalled or saved), as in the engine.
        clock: Mutex<Clock>,
        started: Instant,
        state: Mutex<State>,
        subscribers: Mutex<HashMap<u64, Writer>>,
        streams: Mutex<HashMap<u64, Conn>>,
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
        /// The file `browser.preview` is playing (session state; the fake plays nothing).
        preview: Mutex<Option<String>>,
        /// `sample.peaks` requests per source so far (for the `building` answers).
        peak_asks: Mutex<HashMap<String, u32>>,
        /// Events' reports cut as the engine cuts an over-long line (`cut_event_reports`).
        event_cut: Mutex<EventCut>,
        /// `control.redo` answers `redone` and changes nothing (`redo_does_nothing`).
        noop_redo: AtomicBool,
        /// The audio device, record routes, monitoring and takes (Q050-514).
        rec: Mutex<super::record::Recorder>,
        /// Render tasks, their cancel and the export settings (Q050-513).
        renders: super::render::Renders,
        /// Plug-in editor windows (Q050-515): interface state, never journalled.
        editors: Mutex<super::editors::FEditors>,
        /// The catalogue, tasks, workflows and the command record (W1).
        surface: Mutex<super::surface::FSurface>,
        /// The listen bus and other desk interface state (W3): never journalled.
        desk_ui: Mutex<super::desk::FDeskUi>,
        /// The crash reporter, safe start and MIDI reconnect (W6): runtime state, never journalled.
        prefs_rt: Mutex<super::prefs::FPrefsRt>,
        /// W12: the OSC server, collaboration, the control surface: runtime state, never journalled.
        studio_rt: Mutex<super::studio::FStudioRt>,
        /// W20: the attached front end (runtime state, never journalled).
        front: Mutex<super::w20::FFront>,
        /// W10: the browser's session state (history, sources, index).
        browse: Mutex<super::browse::FSession>,
    }

    /// How events' `changes` reports are cut (the engine does so only past its 16 KiB line bound).
    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    pub enum EventCut {
        None,
        /// `states` dropped, ids kept (`states_omitted`).
        States,
        /// The report replaced by counts (`changes_omitted`).
        All,
    }

    pub struct FakeEngine {
        shared: Arc<Shared>,
        accepting: Mutex<Option<std::thread::JoinHandle<()>>>,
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
            let listener = Listener::bind(socket)?;
            let renders = super::render::Renders::new(cfg.render_delay);
            let shared = Arc::new(Shared {
                cfg,
                clock: Mutex::new(Clock::default()),
                started: Instant::now(),
                state: Mutex::new(State { project, undo: Vec::new(), redo: Vec::new(), undo_cmds: Vec::new(), redo_cmds: Vec::new(), undo_n: Vec::new(), redo_n: Vec::new(), last_step: None, merge_clock: None, born: Instant::now(), save_on_top: None, evicted: 0, recent: Vec::new(), missing: Vec::new(), partial: None, w5: Default::default() }),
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
                preview: Mutex::new(None),
                peak_asks: Mutex::new(HashMap::new()),
                event_cut: Mutex::new(EventCut::None),
                noop_redo: AtomicBool::new(false),
                rec: Mutex::new(super::record::Recorder::default()),
                renders,
                editors: Mutex::new(Default::default()),
                surface: Mutex::new(Default::default()),
                desk_ui: Mutex::new(Default::default()),
                prefs_rt: Mutex::new(Default::default()),
                studio_rt: Mutex::new(Default::default()),
                front: Mutex::new(Default::default()),
                browse: Mutex::new(Default::default()),
            });
            let sh = shared.clone();
            let accepting = std::thread::spawn(move || {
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
            Ok(FakeEngine { shared, accepting: Mutex::new(Some(accepting)), socket: socket.to_path_buf() })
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

        /// Stop like a crash: connections close, the socket file stays behind (stale; a pipe leaves nothing).
        pub fn crash(&self) {
            self.shared.stop.store(true, Ordering::SeqCst);
            self.drop_connections();
            // Wake the accept loop so it ends, and see it end: the endpoint is then free for the next engine.
            let accepting = self.accepting.lock().unwrap().take();
            if let (Ok(_), Some(t)) = (Conn::connect(&self.socket), accepting) {
                let _ = t.join();
            }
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
        /// W20: `cmd` as another control client calls it, when the attached front end is to answer it:
        /// the test keeps the app running while it waits on the receiver.
        pub fn ask_front(&self, cmd: &str, args: Value) -> Option<std::sync::mpsc::Receiver<super::w20::FReply>> {
            hand_over(&self.shared, cmd, &args, None)
        }
        /// W20: what is attached, as `interface.get_state` says.
        pub fn front(&self) -> Value {
            self.apply("interface.get_state", json!({})).unwrap_or(Value::Null)
        }
        /// The render tasks and export settings (Q050-513 hooks: delay, a lying render).
        pub fn renders(&self) -> &super::render::Renders {
            &self.shared.renders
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
        /// The track `transport.audition_start` soloed, while an audition runs.
        pub fn auditioning(&self) -> Option<Option<String>> {
            self.shared.clock.lock().unwrap().audition.as_ref().map(|a| a.0.clone())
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
        /// The file a `browser.preview` is playing, as the engine's session state says.
        pub fn previewing(&self) -> Option<String> {
            self.shared.preview.lock().unwrap().clone()
        }
        /// Cut the reports of the events from now on (as an over-long line would be).
        pub fn cut_event_reports(&self, cut: EventCut) {
            *self.shared.event_cut.lock().unwrap() = cut;
        }
        /// Reproduce the engine defect where a redo answers `redone: true` and changes nothing (after
        /// a redone `track.add` re-created its track under a new id).
        pub fn redo_does_nothing(&self, on: bool) {
            self.shared.noop_redo.store(on, Ordering::SeqCst);
        }
        /// Steps on the fake's undo stack (`control.undo_depth`'s `depth`).
        /// Put the 400 ms merge on a clock the test drives: it starts at zero and moves only by
        /// [`FakeEngine::advance_merge_clock`]. Without this the merge reads wall time, as the engine.
        pub fn manual_merge_clock(&self) {
            self.shared.state.lock().unwrap().merge_clock = Some(Duration::ZERO);
        }
        /// On from where the merge reads now: a test that has not set the clock leaves wall time here.
        pub fn advance_merge_clock(&self, by: Duration) {
            let mut st = self.shared.state.lock().unwrap();
            let now = st.merge_clock.unwrap_or_else(|| st.born.elapsed());
            st.merge_clock = Some(now + by);
        }
        pub fn undo_depth(&self) -> usize {
            self.shared.state.lock().unwrap().undo.len()
        }
        /// What `project.missing_assets` reports from now on (paths).
        /// W5: the engine's working folder (`settings.get paths/workingdir`; templates are under it).
        pub fn set_workdir(&self, dir: &Path) {
            self.shared.state.lock().unwrap().w5.workdir = Some(dir.to_path_buf());
        }
        pub fn set_missing(&self, paths: Vec<String>) {
            self.shared.state.lock().unwrap().missing = paths;
        }
        /// Replace the content library.
        pub fn set_library(&self, lib: Vec<super::library::LibEntry>) {
            self.shared.state.lock().unwrap().project.library = lib;
        }
        /// Editors unavailable from now on, for `reason` (as `zene --engine` without `--editors`), or
        /// available again (`None`).
        pub fn set_editors(&self, unavailable: Option<&str>) {
            self.shared.editors.lock().unwrap().unavailable = unavailable.map(String::from);
        }
        /// The editor windows open now.
        /// Add a running background task (W1): (kind, title, whether it can be cancelled). Its id.
        pub fn add_task(&self, kind: &str, title: &str, cancellable: bool) -> i64 {
            self.shared.surface.lock().unwrap().add_task(kind, title, cancellable)
        }
        /// The background tasks as the fake holds them: (id, state).
        pub fn tasks(&self) -> Vec<(i64, String)> {
            self.shared.surface.lock().unwrap().tasks.iter().map(|t| (t.id, t.state.clone())).collect()
        }
        pub fn editors(&self) -> Vec<super::editors::FEditor> {
            self.shared.editors.lock().unwrap().open.clone()
        }
        /// The user closes an editor from its own window: it goes and subscribers get the event.
        pub fn close_editor_from_window(&self, target: &str, plugin: &str) -> bool {
            let gone = self.shared.editors.lock().unwrap().close_from_window(target, plugin);
            gone.map(|e| write_editor_event(&self.shared, "closed", "window", &e)).is_some()
        }
        /// A plug-in's own editor window changes a parameter: the value changes and NO event is sent
        /// (as in the engine: only control commands announce changes).
        pub fn set_param_silently(&self, target: &str, plugin: &str, index: usize, value: f64) -> bool {
            let mut st = self.shared.state.lock().unwrap();
            let p = &mut st.project;
            let d = if plugin == "inst" { p.instruments.get_mut(target) } else { p.chains.get_mut(target).and_then(|c| c.iter_mut().find(|d| d.id == plugin)) };
            d.and_then(|d| d.params.get_mut(index)).map(|x| x.value = value).is_some()
        }
        /// A foreign window id that is not there (a parent refused `not_found`).
        pub fn dead_window(&self, id: u64) {
            self.shared.editors.lock().unwrap().dead_windows.push(id);
        }
        /// The recorder (Q050-514): set what the device's input does, refuse take files, offer an
        /// interrupted capture, or read what was armed and placed.
        pub fn recorder<R>(&self, f: impl FnOnce(&mut super::record::Recorder) -> R) -> R {
            f(&mut self.shared.rec.lock().unwrap())
        }
        /// W7's state in the project (a stem job in place, retained capture frames, the bakes done).
        pub fn w7<R>(&self, f: impl FnOnce(&mut super::w7::FW7) -> R) -> R {
            f(&mut self.shared.state.lock().unwrap().project.w7)
        }
        /// The recorded take of clip `id`: (frames, silent).
        /// The crash reporter, safe start and MIDI reconnect state (W6), for a test to set or read.
        pub fn prefs_rt<R>(&self, f: impl FnOnce(&mut super::prefs::FPrefsRt) -> R) -> R {
            f(&mut self.shared.prefs_rt.lock().unwrap())
        }
        /// The OSC server, collaboration session and control surface (W12), for a test to set or read.
        pub fn studio_rt<R>(&self, f: impl FnOnce(&mut super::studio::FStudioRt) -> R) -> R {
            f(&mut self.shared.studio_rt.lock().unwrap())
        }
        pub fn take(&self, id: &str) -> Option<(i64, bool)> {
            self.shared.state.lock().unwrap().project.takes.get(id).copied()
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

    /// A `plugin_editor` line (no `seq`: not a project change) to every subscriber.
    fn write_editor_event(sh: &Shared, kind: &str, reason: &str, e: &super::editors::FEditor) {
        let session = sh.session.lock().unwrap().clone();
        let seq = *sh.seq.lock().unwrap();
        write_subscribers(sh, &super::editors::event_line(kind, reason, e, &session, seq));
    }

    fn write_subscribers(sh: &Shared, line: &str) {
        let subs: Vec<Writer> = sh.subscribers.lock().unwrap().values().cloned().collect();
        for s in subs {
            let _ = s.lock().unwrap().write_all(line.as_bytes());
        }
    }

    fn emit(sh: &Shared, kind: &str, command: &str, args: Value) {
        emit_with(sh, kind, command, args, None);
    }

    /// An event, with the command's `changes` report when it has one (cut as `event_cut` says).
    fn emit_with(sh: &Shared, kind: &str, command: &str, args: Value, changes: Option<&Value>) {
        let seq = {
            let mut s = sh.seq.lock().unwrap();
            *s += 1;
            *s
        };
        let session = sh.session.lock().unwrap().clone();
        let mut ev = json!({"event": "project_changed", "command": command, "args": args, "kind": kind, "seq": seq, "session": session, "source": "command"});
        if let Some(c) = changes {
            match *sh.event_cut.lock().unwrap() {
                EventCut::None => ev["changes"] = c.clone(),
                EventCut::States => {
                    let mut c = c.clone();
                    if let Some(o) = c.as_object_mut() {
                        o.remove("states");
                        o.insert("states_omitted".into(), json!(true));
                    }
                    ev["changes"] = c;
                }
                EventCut::All => {
                    let n = |k: &str| c[k].as_array().map_or(0, Vec::len);
                    ev["changes"] = json!({"counts": {"created": n("created"), "removed": n("removed"), "modified": n("modified")}});
                    ev["changes_omitted"] = json!(true);
                }
            }
        }
        let line = format!("{ev}\n");
        let mut held = sh.held_events.lock().unwrap();
        match held.as_mut() {
            Some(h) => h.push(line),
            None => {
                drop(held);
                write_subscribers(sh, &line);
            }
        }
    }

    /// W20: the stored keys changed (no `seq` of its own, as measured).
    fn keys_changed(sh: &Shared) {
        let (seq, session) = (*sh.seq.lock().unwrap(), sh.session.lock().unwrap().clone());
        write_subscribers(sh, &format!("{}\n", json!({"event": "shortcuts_changed", "project_seq": seq, "session": session})));
    }

    fn serve(sh: Arc<Shared>, conn: u64, s: Conn) {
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
            if let Some(rx) = hand_over(&sh, &cmd, &req["args"], Some(conn)) {
                // W20: the attached front end answers this one; other requests go on meanwhile.
                let (w, id) = (w.clone(), req["id"].clone());
                std::thread::spawn(move || {
                    let reply = match front_answer(rx, &cmd) {
                        Ok(result) => json!({"id": id, "ok": true, "result": result}),
                        Err((kind, message)) => json!({"id": id, "ok": false, "error": {"kind": kind, "message": message}}),
                    };
                    let _ = writeln!(w.lock().unwrap(), "{reply}");
                });
                continue;
            }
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
        front_gone(&sh, conn);
        sh.streams.lock().unwrap().remove(&conn);
        sh.writers.lock().unwrap().remove(&conn);
    }

    type Reply = Result<Value, (&'static str, String)>;

    /// W20: the front end's connection closed: it is detached.
    fn front_gone(sh: &Shared, conn: u64) {
        let mut f = sh.front.lock().unwrap();
        if f.conn == Some(conn) {
            f.forget("disconnected");
            sh.state.lock().unwrap().project.w20.actions.clear();
        }
    }

    /// W20: a command the attached front end handles, sent to it as an event; where its answer arrives.
    /// `None`: the engine answers itself (a call by the front end is refused in `handle_command`).
    fn hand_over(sh: &Shared, cmd: &str, args: &Value, from: Option<u64>) -> Option<std::sync::mpsc::Receiver<super::w20::FReply>> {
        let mut f = sh.front.lock().unwrap();
        let to = f.conn.filter(|c| f.handles.iter().any(|h| h == cmd) && Some(*c) != from)?;
        let w = sh.writers.lock().unwrap().get(&to).cloned()?;
        let (tx, rx) = std::sync::mpsc::channel();
        let mut e = f.hand_over(cmd, args, tx);
        e["subscription"] = json!(format!("sub-{to}"));
        e["session"] = json!(*sh.session.lock().unwrap());
        drop(f);
        let _ = writeln!(w.lock().unwrap(), "{e}");
        Some(rx)
    }

    fn front_answer(rx: std::sync::mpsc::Receiver<super::w20::FReply>, cmd: &str) -> super::w20::FReply {
        rx.recv_timeout(Duration::from_secs(5)).unwrap_or_else(|_| Err(("busy".into(), format!("the front end did not answer '{cmd}' within 5000 ms"))))
    }

    /// One command. `conn` is the requesting connection (`None`: a test acting as another client).
    fn handle(sh: &Shared, conn: Option<(u64, &Writer)>, cmd: &str, args: &Value) -> Reply {
        if let Some(r) = surface_command(sh, conn, cmd, args) {
            return r;
        }
        let mark = journal_mark(sh);
        let mut r = handle_command(sh, conn, cmd, args);
        if r.is_ok() && cmd != "control.redo" && cmd != "control.undo" {
            let now = journal_mark(sh);
            // A new journal step, or one the engine merged this command into: the command record (W1).
            if now.0 > mark.0 || now.2 > mark.2 || (now.0 == mark.0 && now.1 > mark.1 && now.0 > 0) {
                let merged = now.0 == mark.0 && now.2 == mark.2;
                sh.surface.lock().unwrap().recorded(cmd, args, merged);
            }
        }
        if let (Ok(v), "control.undo_depth") = (&mut r, cmd) {
            let f = sh.surface.lock().unwrap();
            if let Some(n) = f.cap_steps { v["cap_steps"] = json!(n); }
            if let Some(n) = f.cap_bytes { v["cap_bytes"] = json!(n); }
            if let Some(n) = f.window_ms { v["coalescing"]["window_ms"] = json!(n); }
        }
        // A device or a project that went takes its editor windows with it (reason `host`).
        if r.is_ok() && matches!(cmd, "plugin.unload" | "track.remove" | "mixer.remove_channel" | "project.open" | "project.new" | "control.undo" | "control.redo") {
            let p = sh.state.lock().unwrap().project.clone();
            let gone = sh.editors.lock().unwrap().gone(&p);
            for e in gone {
                write_editor_event(sh, "closed", "host", &e);
            }
        }
        r
    }

    /// W19: whether the clip's track is bound to a MIDI input.
    fn heard(p: &FProject, clip: &str) -> bool {
        p.clips.iter().find(|c| c.id == clip).is_some_and(|c| p.arr.console.inputs.iter().any(|i| i.0 == c.track))
    }

    /// (journal steps, commands in the newest step, evicted): a change says a step was recorded.
    fn journal_mark(sh: &Shared) -> (usize, u32, u64) {
        let st = sh.state.lock().unwrap();
        (st.undo.len(), st.undo_n.last().copied().unwrap_or(0), st.evicted)
    }

    /// The catalogue and the shell commands (W1, `surface.rs`); workflow runs and history jumps run
    /// their steps through `handle` as themselves.
    fn surface_command(sh: &Shared, conn: Option<(u64, &Writer)>, cmd: &str, args: &Value) -> Option<Reply> {
        if conn.is_some() && sh.refuse_cmd.lock().unwrap().as_deref() == Some(cmd) {
            return None;
        }
        match cmd {
            "workflow.run" | "workflow.resume" => {
                let plan = match sh.surface.lock().unwrap().run_plan(cmd, args) {
                    Ok(p) => p,
                    Err(e) => return Some(Err(e)),
                };
                let (name, from, queued) = (plan.0.clone(), plan.2, plan.1.len().saturating_sub(plan.2));
                let mut results = Vec::new();
                for step in plan.1.iter().skip(from) {
                    let r = handle(sh, conn, step["command"].as_str().unwrap_or(""), &step["args"]);
                    let failed = r.is_err();
                    results.push(r.map(|_| ()).map_err(|e| e.1));
                    if failed {
                        break;
                    }
                }
                sh.surface.lock().unwrap().ran(plan, results);
                Some(Ok(json!({"from": from, "name": name, "poll": "workflow.status", "queued": queued})))
            }
            "control.history_jump" => {
                let asked = args["steps"].as_i64().unwrap_or(0);
                let c = if asked < 0 { "control.undo" } else { "control.redo" };
                let mut went = 0i64;
                for _ in 0..asked.unsigned_abs() {
                    match handle(sh, conn, c, &json!({})) {
                        Ok(v) if v["undone"] == true || v["redone"] == true => went += asked.signum(),
                        _ => break,
                    }
                }
                Some(Ok(json!({"asked": asked, "steps": went, "stopped": "", "changes": {"created": [], "modified": [], "removed": [], "states": {}}})))
            }
            // Render tasks are the renders' (Q050-513); the others are the surface's, ids from 1000.
            "task.list" => {
                let mut v = sh.renders.handle(cmd, args).and_then(Result::ok).unwrap_or_else(|| json!({"active": 0, "tasks": []}));
                let mine = sh.surface.lock().unwrap().handle(cmd, args).and_then(Result::ok).unwrap_or_default();
                if let (Some(a), Some(b)) = (v["tasks"].as_array_mut(), mine["tasks"].as_array()) {
                    a.extend(b.iter().cloned());
                }
                v["active"] = json!(v["active"].as_i64().unwrap_or(0) + mine["active"].as_i64().unwrap_or(0));
                Some(Ok(v))
            }
            "task.cancel" if !sh.surface.lock().unwrap().owns(args["id"].as_i64()) => None,
            _ => sh.surface.lock().unwrap().handle(cmd, args),
        }
    }

    fn handle_command(sh: &Shared, conn: Option<(u64, &Writer)>, cmd: &str, args: &Value) -> Reply {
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
                let mut v = json!({"pong": true, "engine_ready": ready, "interface": if sh.cfg.serve { "none" } else { "qt" }, "proto": sh.cfg.proto, "version": "fake-1", "reason": if ready { "" } else { "loading the project" }});
                if let (Some(o), Value::Object(e)) = (v.as_object_mut(), sh.editors.lock().unwrap().ping_fields()) {
                    o.extend(e);
                }
                return Ok(v);
            }
            "plugin.editor_get_state" => return Ok(sh.editors.lock().unwrap().state()),
            "plugin.editor_open" | "plugin.editor_close" => {
                let p = sh.state.lock().unwrap().project.clone();
                let (r, events) = sh.editors.lock().unwrap().command(&p, cmd, args);
                for (kind, reason, e) in events {
                    write_editor_event(sh, kind, reason, &e);
                }
                return r;
            }
            "events.subscribe" => {
                let Some((id, w)) = conn else { return Err(("refused", "no connection".into())) };
                let seq = *sh.seq.lock().unwrap();
                sh.subscribers.lock().unwrap().insert(id, w.clone());
                return Ok(json!({"subscription": format!("sub-{id}"), "seq": seq, "session": session, "queue_limit": args["queue_limit"].as_i64().unwrap_or(256)}));
            }
            _ if cmd.starts_with("interface.") => {
                let subscribed = conn.is_some_and(|c| sh.subscribers.lock().unwrap().contains_key(&c.0));
                let mut f = sh.front.lock().unwrap();
                if let Some(r) = f.command(conn.map(|c| c.0), subscribed, cmd, args) {
                    sh.state.lock().unwrap().project.w20.actions = f.actions.clone();
                    return r;
                }
            }
            "app.tour_get" | "meter.scope" | "video.frame" => {
                let st = sh.state.lock().unwrap();
                let at = sh.clock.lock().unwrap().position(&st.project) as i64;
                return sh.front.lock().unwrap().preview(&st.project, cmd, args, at);
            }
            _ if conn.is_some() && sh.front.lock().unwrap().owns(conn.map(|c| c.0), cmd) => {
                return Err(("refused", format!("this connection is the front end that answers '{cmd}'")));
            }
            "events.get_state" => return Ok(json!({"seq": *sh.seq.lock().unwrap(), "session": session, "overflows": 0})),
            _ => {}
        }
        if let Some(r) = w7_command(sh, cmd, args) {
            return r;
        }
        // W7: punch reads and Punch Here act at the play head, which the fake's clock holds.
        let owned;
        let args = if matches!(cmd, "transport.punch_here" | "transport.punch_get_state") {
            let st = sh.state.lock().unwrap();
            let at = sh.clock.lock().unwrap().position(&st.project) as i64;
            owned = super::w7::with_position(args, at);
            &owned
        } else {
            args
        };
        if let Some(r) = record_command(sh, cmd, args) {
            return r;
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
            return sh.renders.render(&project, args);
        }
        if let Some(r) = sh.renders.handle(cmd, args) {
            if matches!(cmd, "export.preset_apply" | "export.preset_add" | "export.preset_remove" | "export.set_dither" | "export.set_src_quality" | "export.set_loudness_report") && r.is_ok() {
                // As the engine: a journalled step, announced (the fake does not journal it).
                emit(sh, "edit", cmd, args.clone());
            }
            return r;
        }
        if let Some(r) = library_command(sh, cmd, args) {
            return r;
        }
        // W2: a jump moves the play head (as a seek; the engine answers with what it jumped to).
        let jump = {
            let st = sh.state.lock().unwrap();
            let at = sh.clock.lock().unwrap().position(&st.project) as i64;
            super::arrange::jump_target(&st.project, cmd, args, at)
        };
        if let Some(j) = jump {
            let (t, v) = j?;
            let _ = super::transport::handle(sh.cfg.no_meters, &sh.clock, &sh.state, |st: &State| &st.project, "transport.seek", &json!({"ticks": t}));
            return Ok(v);
        }
        // W6: runtime preferences (no undo step); crash and safe-start switches announce an edit.
        let rt = super::prefs::interface(&mut sh.prefs_rt.lock().unwrap(), cmd, args);
        if let Some((r, announces)) = rt {
            if announces && r.is_ok() {
                emit(sh, "edit", cmd, args.clone());
            }
            if cmd == "midi.reconnect_status" {
                // W19: the tracks' MIDI inputs are the project's.
                let rows: Vec<Value> = sh.state.lock().unwrap().project.arr.console.inputs.iter().map(|(t, n)| json!({"address": "", "direction": "read", "identity": n, "identity_matches": 1, "live": true, "lost": false, "name": n, "port": t, "reconnects": 0})).collect();
                return r.map(|mut v| { (v["assignment_count"], v["live_count"], v["assignments"]) = (json!(rows.len()), json!(rows.len()), json!(rows)); v });
            }
            return r;
        }
        // W12: the OSC server, collaboration and the control surface (no undo step, no event).
        if let Some(r) = super::studio::interface(&mut sh.studio_rt.lock().unwrap(), cmd, args) {
            return r;
        }
        // W19: a message on the test MIDI port (`midi.test_inject`) does what a player's would: a controller ends a
        // learn with its mapping, a key goes in at the step cursor. Each is the engine's own edit.
        if cmd == "midi.test_inject" {
            let b = |i: usize| args["bytes"][i].as_i64().unwrap_or(0);
            if b(0) & 0xF0 == 0xB0 && sh.desk_ui.lock().unwrap().learn.is_none() {
                let moved = super::w17::controller_moved(&mut sh.state.lock().unwrap().project, b(1), (b(0) & 0x0F) + 1, b(2));
                let session = sh.session.lock().unwrap().clone();
                for mut e in moved {
                    e["session"] = json!(session);
                    write_subscribers(sh, &format!("{e}\n"));
                }
            }
            let edit = {
                let mut ui = sh.desk_ui.lock().unwrap();
                match b(0) & 0xF0 {
                    0xB0 => ui.learn.take().map(|(mut a, control)| {
                        (a["controller"], a["channel"]) = (json!(b(1)), json!((b(0) & 0x0F) + 1));
                        ui.learned = json!({"channel": a["channel"], "control": control, "controller": b(1)});
                        ("controller.map", a)
                    }),
                    // The clip's track hears the port only once it is bound to it.
                    0x90 if b(2) > 0 && ui.steps.on && heard(&sh.state.lock().unwrap().project, &ui.steps.clip) => {
                        ui.steps.held.push((b(1), (b(2) * 200 + 63) / 127));
                        None
                    }
                    // Keys held together are one step, which goes in when the first of them is let go.
                    0x80 | 0x90 if ui.steps.held.iter().any(|k| k.0 == b(1)) => {
                        let x = &mut ui.steps;
                        let notes: Vec<Value> = std::mem::take(&mut x.held).into_iter().map(|(k, v)| json!({"key": k, "position": x.cursor, "length": x.length, "velocity": v})).collect();
                        let a = json!({"clip": x.clip, "notes": notes});
                        x.cursor += x.step;
                        Some(("note.add_many", a))
                    }
                    _ => None,
                }
            };
            if let Some((c, a)) = edit {
                handle(sh, conn, c, &a)?;
            }
            return Ok(json!({"messages": 1, "port": "Test keyboard"}));
        }
        let mut st = sh.state.lock().unwrap();
        if let Some(r) = super::desk::interface(&mut sh.desk_ui.lock().unwrap(), &st.project, cmd, args) {
            return r;
        }
        // W10: the browser's history, sources and index are session state (no step, no event).
        if let Some(r) = super::browse::session(&mut sh.browse.lock().unwrap(), &st.project, cmd, args) {
            return r;
        }
        // W5: session and file level project commands (no journal step; some announced).
        if let Some((r, announce)) = super::projects::handle(&mut st, cmd, args) {
            drop(st);
            if announce {
                emit(sh, "edit", cmd, args.clone());
            }
            return r;
        }
        if cmd == "mastering.get_state" {
            super::w11::advance(&mut st.project);
        }
        if let Some(r) = st.project.read(cmd, args) {
            return r;
        }
        let reporting = super::clips::REPORTING.contains(&cmd) || super::arrange::REPORTING.contains(&cmd);
        let photo = reporting.then(|| super::clips::photo(&st.project));
        match cmd {
            "project.save" | "project.open" | "project.new" | "project.recent" | "project.missing_assets" | "project.handoff" | "control.undo_depth" | "project.save_version" | "project.new_document" | "project.alternative_switch" | "project.switch" => {
                let r = files::handle(&mut st, cmd, args);
                drop(st);
                if let Ok(v) = &r {
                    match cmd {
                        "project.save" | "project.save_version" => emit(sh, "edit", cmd, args.clone()),
                        "project.open" | "project.new" | "project.new_document" | "project.alternative_switch" | "project.switch" => emit(sh, "project_replaced", cmd, json!({"path": v["file"]})),
                        _ => {}
                    }
                }
                r
            }
            "control.quit" => {
                let save_it = args["save"].as_bool().unwrap_or(false);
                if save_it {
                    let file = st.project.file.clone().ok_or(("refused", "control.quit with save:true needs a project file; call project.save first".to_string()))?;
                    st.project.save(&file).map_err(|e| ("io", e.to_string()))?;
                }
                Ok(json!({"quitting": true, "save_requested": save_it, "project_modified": st.project.modified}))
            }
            "control.redo" if sh.noop_redo.load(Ordering::SeqCst) && !st.redo.is_empty() => {
                st.redo.pop();
                st.redo_cmds.pop();
                st.redo_n.pop();
                drop(st);
                Ok(json!({"redone": true, "can_undo": true, "can_redo": false, "changes": {"created": [], "removed": [], "modified": [], "states": {}}}))
            }
            "control.undo" if st.save_on_top.is_some() => {
                // As the engine (measured, Q050-512): the newest record is a save. A first save has no
                // inverse; a later one is undone by putting the previous revision back on disk,
                // which is recorded as a new step, and the session is not touched.
                if st.save_on_top == Some(false) {
                    return Err(("irreversible", "cannot undo 'project.save' (class 'snapshot'): this is the file's first save - there was no previous revision to keep".into()));
                }
                st.save_on_top = None;
                let cur = st.project.clone();
                st.undo.push(cur);
                st.undo_cmds.push("project.restore_revision".into());
                st.undo_n.push(1);
                Ok(json!({"undone": true, "undone_command": "project.save", "undone_commands": 1, "class": "snapshot", "restored_by": "project.restore_revision", "can_undo": true, "can_redo": !st.redo.is_empty()}))
            }
            "control.undo" | "control.redo" => {
                st.save_on_top = None;
                let (from, kind) = if cmd == "control.undo" { (st.undo.pop(), "undo") } else { (st.redo.pop(), "redo") };
                let Some(prev) = from else { return Ok(json!({"undone": false, "redone": false, "can_undo": !st.undo.is_empty(), "can_redo": !st.redo.is_empty()})) };
                let cur = std::mem::replace(&mut st.project, prev);
                let (file, modified) = (cur.file.clone(), true);
                st.project.file = file;
                st.project.modified = modified;
                // Session settings and the library are not journalled.
                st.project.overlap = cur.overlap.clone();
                st.project.ripple = cur.ripple.clone();
                let prev_library = std::mem::replace(&mut st.project.library, cur.library.clone());
                st.project.w11.session = cur.w11.session.clone();
                // W16: running controller scripts are device state.
                st.project.w16.shell.scripts = cur.w16.shell.scripts.clone();
                st.project.w16.browser = cur.w16.browser.clone();
                st.project.w20.actions = cur.w20.actions.clone();
                // W9: a chain's authored wiring is session state too (`patcher.rs`).
                st.project.desk.devices.rackx.wirings = cur.desk.devices.rackx.wirings.clone();
                let name = if kind == "undo" { st.undo_cmds.pop() } else { st.redo_cmds.pop() }.unwrap_or_default();
                if let Some(f) = st.project.file.as_deref().filter(|_| name == "revisions.restore") {
                    super::projects::swap_with_rev0(f);
                }
                // W10: a file's tags and category are undone with their own step, as the engine does.
                if name.starts_with("browser.tag.") || name.starts_with("browser.category.") {
                    super::browse::restore_tags(&mut st.project.library, &prev_library);
                }
                let n = if kind == "undo" { st.undo_n.pop() } else { st.redo_n.pop() }.unwrap_or(1);
                st.last_step = None;
                if kind == "undo" {
                    st.redo.push(cur);
                    st.redo_cmds.push(name.clone());
                    st.redo_n.push(n);
                } else {
                    st.undo.push(cur);
                    st.undo_cmds.push(name.clone());
                    st.undo_n.push(n);
                }
                let mut r = json!({"undone": kind == "undo", "redone": kind == "redo", "can_undo": !st.undo.is_empty(), "can_redo": !st.redo.is_empty(), "undone_commands": n});
                if kind == "undo" {
                    r["undone_command"] = json!(name);
                }
                let changes = photo.as_ref().map(|b| super::clips::report(b, &super::clips::photo(&st.project)));
                if let Some(c) = &changes {
                    r["changes"] = c.clone();
                }
                let keys = st.project.w20.keys != if kind == "undo" { &st.redo } else { &st.undo }.last().map(|p| p.w20.keys.clone()).unwrap_or_default();
                drop(st);
                if keys {
                    keys_changed(sh);
                }
                emit_with(sh, kind, cmd, json!({}), changes.as_ref());
                Ok(r)
            }
            _ => {
                let before = st.project.clone();
                match st.project.edit(cmd, args)? {
                    // A batch that changed nothing (`note.edit` answered `edited: 0`): as the engine,
                    // no undo step and no event.
                    Some(r) if super::tools::noop(cmd, &r) || super::studio::noop(cmd, &r) || super::w13_clip::noop(cmd, &r) || super::w15::noop(cmd, &r) || super::w15_mix::noop(cmd, &r) || super::w17::noop(cmd, &r) || (cmd == "window.appearance" && st.project.w16.shell.unchanged) => {
                        st.project.modified = before.modified;
                        Ok(r)
                    }
                    // W15: announced as an edit, no undo step (`bus.remove`, `oop.reset_crashes`; measured).
                    Some(r) if super::w15_mix::announced(cmd) => {
                        drop(st);
                        emit_with(sh, "edit", cmd, args.clone(), None);
                        Ok(r)
                    }
                    Some(mut r) => {
                        let changes = photo.as_ref().map(|b| super::clips::report(b, &super::clips::photo(&st.project)));
                        if let Some(c) = &changes {
                            r["changes"] = c.clone();
                        }
                        if is_edit(cmd) {
                            // As the engine (docs/UNDO-BOUNDS.md): a fader or pan run on one channel
                            // inside 400 ms is one step.
                            // `plugin.param_set` merges per parameter (Q050-515, `control.undo_depth`'s coalescing list);
                            // W19: so do a track's and a song controller's knobs (`w17::knob_of`).
                            let target = if cmd.starts_with("rack.macro_set") { format!("{}/{}{}", args["channel"].as_str().unwrap_or(""), args["macro"].as_str().unwrap_or(""), args["x_macro"].as_str().unwrap_or("")) } else if cmd == "plugin.param_set" { format!("{}/{}/{}", args["target"].as_str().unwrap_or(""), args["plugin"].as_str().unwrap_or(""), args["index"]) } else if let Some(k) = super::w17::knob_of(cmd, args) { k } else { args["channel"].as_str().unwrap_or("").to_string() };
                            let merge = matches!(cmd, "mixer.set_volume" | "mixer.set_pan" | "plugin.param_set" | "track.param_set" | "songcontroller.param_set" | "rack.macro_set" | "rack.macro_set_pair")
                                && st.last_step.as_ref().is_some_and(|(c, t, at)| c == cmd && *t == target && st.merge_now().saturating_sub(*at) < MERGE_WINDOW)
                                && !st.undo.is_empty();
                            if merge {
                                if let Some(n) = st.undo_n.last_mut() { *n += 1; }
                            } else {
                                st.undo.push(before);
                                st.undo_cmds.push(cmd.to_string());
                                st.undo_n.push(1);
                            }
                            let now = st.merge_now();
                            st.last_step = Some((cmd.to_string(), target, now));
                            st.save_on_top = None;
                            if st.undo.len() > 100 {
                                st.evicted += 1;
                                st.undo.remove(0);
                                st.undo_cmds.remove(0);
                                st.undo_n.remove(0);
                            }
                            st.redo.clear();
                            st.redo_cmds.clear();
                            st.redo_n.clear();
                            drop(st);
                            if super::w20::KEY_EDITS.contains(&cmd) {
                                keys_changed(sh);
                            }
                            emit_with(sh, "edit", cmd, args.clone(), changes.as_ref());
                        }
                        Ok(r)
                    }
                    None => Err(("not_found", format!("no command '{cmd}'"))),
                }
            }
        }
    }

    /// W7 commands that need the shared state beyond the project: the waveform's JSON peaks (the
    /// library's are base64 only), and Arm All / Disarm All, which arm each route as `track.set_arm`.
    fn w7_command(sh: &Shared, cmd: &str, args: &Value) -> Option<Reply> {
        match cmd {
            "sample.peaks" if args["encoding"] == "json" => {
                let st = sh.state.lock().unwrap();
                super::w7::peaks_json(&st.project, args)
            }
            "track.set_arm_many" => {
                let armed = args["armed"].as_bool().unwrap_or(true);
                let (mut routes, mut refused) = (Vec::new(), Vec::new());
                for t in args["tracks"].as_array().into_iter().flatten().filter_map(|t| t.as_str()) {
                    match record_command(sh, "track.set_arm", &json!({"track": t, "armed": armed})) {
                        Some(Ok(v)) => routes.push(v),
                        Some(Err(e)) => refused.push(json!({"track": t, "reason": e.1})),
                        None => {}
                    }
                }
                Some(Ok(json!({"armed": armed, "refused": refused, "routes": routes})))
            }
            "record.disarm_all" => {
                let tracks: Vec<String> = sh.state.lock().unwrap().project.tracks.iter().map(|t| t.id.clone()).collect();
                let armed: Vec<String> = tracks.into_iter().filter(|t| sh.rec.lock().unwrap().armed(t).is_some()).collect();
                for t in &armed {
                    let _ = record_command(sh, "track.set_arm", &json!({"track": t, "armed": false}));
                }
                Some(Ok(json!({"armed_before": armed.len(), "route_count": 64})))
            }
            _ => None,
        }
    }

    /// The recorder's commands (Q050-514), with `transport.record` and the take landing at `transport.stop`.
    fn record_command(sh: &Shared, cmd: &str, args: &Value) -> Option<Reply> {
        let transport = |c: &str| super::transport::handle(sh.cfg.no_meters, &sh.clock, &sh.state, |st: &State| &st.project, c, &json!({}));
        match cmd {
            "transport.record" => {
                if sh.clock.lock().unwrap().playing {
                    return Some(Err(("refused", "transport.record: the song is already playing, and the record mode cannot be switched on mid-run; stop first".into())));
                }
                if let Some(Err(e)) = transport("transport.play") {
                    return Some(Err(e));
                }
                let st = sh.state.lock().unwrap();
                sh.rec.lock().unwrap().start(&st.project);
                return Some(Ok(json!({"playing": true, "recording": true, "midi_tracks": []})));
            }
            "transport.stop" => {
                let r = transport("transport.stop")?;
                let mut st = sh.state.lock().unwrap();
                sh.rec.lock().unwrap().land(&mut st.project);
                return Some(r);
            }
            _ => {}
        }
        let mut st = sh.state.lock().unwrap();
        if let Some(r) = super::record::take_reads(&st.project, cmd, args) {
            return Some(r);
        }
        let mut rec = sh.rec.lock().unwrap();
        if cmd == "track.list" {
            let r = st.project.read(cmd, args)?;
            return Some(r.map(|v| super::record::with_monitor(&rec, &st.project, v)));
        }
        let before = st.project.clone();
        let done = rec.handle(&mut st.project, cmd, args)?;
        drop(rec);
        if done.journal && done.reply.is_ok() {
            st.undo.push(before);
            st.undo_cmds.push(cmd.to_string());
            st.undo_n.push(1);
            st.redo.clear();
            st.redo_cmds.clear();
            st.redo_n.clear();
            st.last_step = None;
            st.save_on_top = None;
            st.project.modified = true;
        }
        drop(st);
        if let (Some((c, a)), true) = (&done.event, done.reply.is_ok()) {
            emit(sh, "edit", c, a.clone());
        }
        Some(done.reply)
    }

    /// The content library and the waveform lane (`browser.*`, `plugin.list`, `sample.peaks`).
    fn library_command(sh: &Shared, cmd: &str, a: &Value) -> Option<Reply> {
        use super::library as lib;
        let st = sh.state.lock().unwrap();
        let p = &st.project;
        Some(match cmd {
            "browser.roots" => Ok(lib::roots()),
            "browser.tags" => Ok(lib::tags(&p.library)),
            "browser.categories" => Ok(lib::categories(&p.library)),
            "browser.query" => lib::query(&p.library, a),
            "plugin.list" => {
                // As the engine: `kind` narrows the catalogue; effects are listed too (Q050-511).
                let mut all: Vec<Value> = lib::plugins()["devices"].as_array().cloned().unwrap_or_default();
                all.extend(super::mixer::effects());
                let list: Vec<Value> = all.into_iter().filter(|d| a["kind"].as_str().is_none_or(|k| d["kind"] == k)).collect();
                Ok(json!({"count": list.len(), "total": list.len(), "devices": list}))
            }
            "browser.preview" => {
                let path = a["path"].as_str().unwrap_or("").to_string();
                match p.library.iter().find(|e| e.path == path) {
                    None => Err(("not_found", format!("browser.preview: {path}: no such file"))),
                    Some(e) if e.kind != "audio" => Err(("refused", format!("browser.preview: {path}: only audio files can be previewed"))),
                    Some(e) if !e.valid => Err(("io", format!("browser.preview: {path}: {}", e.error.clone().unwrap_or_default()))),
                    Some(_) => {
                        *sh.preview.lock().unwrap() = Some(path.clone());
                        Ok(json!({"previewing": true, "path": path}))
                    }
                }
            }
            "browser.preview_stop" => {
                let was = sh.preview.lock().unwrap().take();
                Ok(json!({"stopped": was.is_some()}))
            }
            "sample.peaks" => peaks_command(sh, p, a),
            _ => return None,
        })
    }

    fn peaks_command(sh: &Shared, p: &FProject, a: &Value) -> Reply {
        let buckets = a["buckets"].as_i64().unwrap_or(0);
        if !(1..=8192).contains(&buckets) {
            return Err(("invalid_args", format!("buckets: {buckets} is outside 1..8192")));
        }
        let (path, clip) = match (a["clip"].as_str(), a["path"].as_str()) {
            (Some(c), _) => {
                let clip = p.clips.iter().find(|x| x.id == c).ok_or(("not_found", format!("no clip '{c}'")))?;
                (clip.path.clone().ok_or(("refused", format!("sample.peaks: '{c}' is not an audio clip")))?, Some(clip))
            }
            (None, Some(path)) => (path.to_string(), None),
            _ => return Err(("invalid_args", "give 'clip' or 'path'".into())),
        };
        let e = p.library.iter().find(|e| e.path == path).ok_or(("not_found", format!("sample.peaks: {path}: no such file")))?;
        if e.kind != "audio" || !e.valid {
            return Err(("refused", format!("sample.peaks: {path}: {}", e.error.clone().unwrap_or_else(|| "not an audio file".into()))));
        }
        let n = e.frames();
        let (mut start, mut end, mut extra) = (0, n, json!({"path": path, "sample_rate": e.sample_rate, "source_channels": 2}));
        if let Some(c) = clip {
            let fpt = e.sample_rate as f64 * 60.0 / (p.tempo.max(1) as f64 * 48.0);
            start = ((c.offset as f64 * fpt).round() as i64).clamp(0, n);
            end = (start + (c.length as f64 * fpt).round() as i64).clamp(0, n);
            extra = json!({"path": path, "sample_rate": e.sample_rate, "clip": c.id, "window": {"source_in": start, "source_out": end}, "audible": {"source_in": start, "source_out": end},
                "reversed": false, "position_ticks": c.start, "start_time_offset_ticks": 0, "frames_per_tick": fpt, "lead_frames": 0, "warped": false, "clip_start_frame": 0});
        }
        if let Some(s) = a["start_frame"].as_i64() { start = s.clamp(0, n); }
        if let Some(x) = a["end_frame"].as_i64() { end = x.clamp(0, n); }
        if end <= start {
            return Err(("invalid_args", format!("the range [{start}, {end}) has no frames")));
        }
        if end - start > 524_288 {
            // As the engine: a file and a clip's buffer are different sources, each built once.
            let mut asks = sh.peak_asks.lock().unwrap();
            let k = asks.entry(clip.map_or(path.clone(), |c| c.id.clone())).or_default();
            *k += 1;
            if *k <= e.building_answers {
                return Ok(json!({"status": "building", "retry_ms": 20, "task": format!("task-{k}"), "path": path}));
            }
        }
        Ok(super::library::peaks_reply(n, start, end, buckets, extra))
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
            return match Listener::bind(Path::new(path)) {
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
