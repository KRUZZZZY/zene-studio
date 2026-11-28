//! The `Engine` boundary over a real Zene Studio engine (Q050-506 link, Q050-507 live state).
//!
//! - **The engine's project is the model.** `zene_link::store::ProjectStore` holds it in the
//!   engine's terms; `zene_view` turns it into the UI's `Project` at the view edge and keeps the
//!   id maps; nothing from the demo fixture backs anything shown here.
//! - **Nothing blocks a frame in steady state.** Once per frame (`advance`): the session ticks;
//!   completions and events go to the store (`ProjectStore::drive`); the UI's edits since the last
//!   frame go out as store edits (`zene_sync`), shown at once as overlays; the store sends the
//!   rereads its dirty set asks for (`pump`); and when the store's state changed, a new projection
//!   is offered to the UI (`take_update`, with the local-to-engine id remaps so the selection
//!   follows). Transport commands are sent without waiting too.
//! - **Start-up** waits (bounded) for the engine and its first snapshot, so the first frame shows
//!   the project; if that takes longer the window opens with a loading status and the model
//!   arrives later (`take_reload`). The close question's fresh read (`zene_link::session`) is the
//!   one other bounded wait, on the exit path.
//! - **Undo and redo** go to the engine's journal (`control.undo`, `control.redo`); the store
//!   rereads what they changed. The UI's snapshot undo is for the demo only.
//! - **Telemetry** (transport position, playing flag, meters) is read on its own thread through
//!   one seam, [`TelemetrySource`]; today that is `transport.get_state` plus one `mixer.strip_get`
//!   per channel, until the engine's one-call read (Q050-519) drops in behind the same trait.
//!
//! Units at the view edge: the UI counts 480 ticks a beat, the engine 48; faders are decibels here
//! and linear gain there; note velocity is 1..127 here and 0..200 (100 the default) there.
//! Nothing here plays sound: the engine decides its audio device. Unix sockets only (Q050-524).

use std::collections::{HashMap, HashSet};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use serde_json::{Value, json};
use zene_link::session::ReadyKind;
use zene_link::store::model::EProject;
use zene_link::store::{Phase, ProjectStore};
use zene_link::{Completion, Connection, ExitCheck, ExitChoice, ExitOutcome, LinkError, Session, Status};

use crate::demo;
use crate::engine::{Engine, EngineCommand, EngineSnapshot, meter_scale};
use crate::model::*;
pub use crate::zene_view::{LOCAL_BASE, TICK_SCALE};
use crate::zene_view::{self, ViewMaps, to_engine, ui_id};

/// How long start-up waits for the engine and its first snapshot before the window opens anyway.
pub const STARTUP_WAIT: Duration = Duration::from_secs(20);
/// A projection held back (a resync in progress, an edit waiting for an id) is shown after this anyway.
const MAX_HOLD: Duration = Duration::from_secs(2);
/// `browser.peaks` requests in flight at most.
const MAX_PEAK_REQUESTS: usize = 4;
/// Measurement vectors keep at most this many entries (the oldest half goes).
const LOG_CAP: usize = 50_000;

fn keep<T>(v: &mut Vec<T>, x: T) {
    if v.len() >= LOG_CAP {
        v.drain(..LOG_CAP / 2);
    }
    v.push(x);
}

#[derive(Clone, Debug, Default)]
pub struct Telemetry {
    pub playing: bool,
    /// Engine ticks.
    pub ticks: i64,
    pub tempo: f64,
    /// Channel id -> post-fader RMS (max of left and right), linear.
    pub levels: Vec<(String, f32)>,
    /// When this sample was taken, and how long the read that produced it took.
    pub at: Option<Instant>,
    pub cycle_ms: f32,
    pub samples: u64,
}

/// One telemetry read: transport state and a level per mixer channel. Runs on the telemetry
/// thread (blocking calls are fine there). Today's source is [`PerStripPoll`]; the engine's coming
/// one-call read (Q050-519) implements this trait and nothing else changes.
pub trait TelemetrySource: Send {
    fn read(&mut self, conn: &Connection, channels: &[String]) -> Result<Telemetry, LinkError>;
    /// Requests one read sends, for the measurements.
    fn requests_per_read(&self, channels: usize) -> usize;
}

/// `transport.get_state` plus `mixer.strip_get` for every channel: 1 + N round trips a read.
pub struct PerStripPoll;

impl TelemetrySource for PerStripPoll {
    fn read(&mut self, conn: &Connection, channels: &[String]) -> Result<Telemetry, LinkError> {
        let t = Duration::from_secs(2);
        let tr = conn.call("transport.get_state", json!({}), t)?;
        let mut levels = Vec::with_capacity(channels.len());
        for ch in channels {
            if let Ok(m) = conn.call("mixer.strip_get", json!({"channel": ch}), t) {
                let m = &m["meters"];
                let l = m["rms_left"].as_f64().unwrap_or(0.0).max(m["rms_right"].as_f64().unwrap_or(0.0));
                levels.push((ch.clone(), l as f32));
            }
        }
        Ok(Telemetry { playing: tr["playing"].as_bool().unwrap_or(false), ticks: tr["position_ticks"].as_i64().unwrap_or(0), tempo: tr["tempo"].as_f64().unwrap_or(120.0), levels, ..Default::default() })
    }
    fn requests_per_read(&self, channels: usize) -> usize {
        1 + channels
    }
}

/// What the link measures (shared with the telemetry thread). Every vector is bounded.
#[derive(Default)]
pub struct LinkLog {
    /// Every answered edit: (command, milliseconds from send to reply).
    pub calls: Vec<(String, f32)>,
    pub errors: Vec<String>,
    /// Things the control surface could not express and the link had to emulate or leave out.
    pub gaps: Vec<String>,
    /// Telemetry read cycles, milliseconds each.
    pub cycles: Vec<f32>,
    /// Reply times of edits by name, for pairing with events.
    pub acks: Vec<(String, Instant)>,
    /// Event arrivals: (command named by the event, when the UI saw it).
    pub events: Vec<(String, Instant)>,
    /// How old the telemetry sample was each time a frame read it, milliseconds.
    pub staleness: Vec<f32>,
    /// Requests the UI thread sent in each frame (store reads, probes and edits, transport, peaks).
    pub frame_requests: Vec<u32>,
    /// Requests the telemetry thread sent.
    pub telemetry_requests: u64,
}

/// The connection the telemetry thread uses: replaced on every new `Ready`, `None` while down.
type ConnSlot = Arc<Mutex<Option<Connection>>>;

pub struct ZeneEngine {
    pub session: Session,
    pub store: ProjectStore,
    maps: ViewMaps,
    /// The UI model as the engine link last knew it (its last projection plus the UI's sent edits).
    shadow: Project,
    /// A whole new model (first load, or after a restart) for the UI to take.
    reload: Option<Project>,
    /// A newer projection of the same project for the UI, with (local id, engine id) remaps.
    update: Option<(Project, Vec<(u32, u32)>)>,
    /// A snapshot is being read for a new engine (process); the next projection is a reload.
    awaiting_load: bool,
    published: (u64, u64),
    held_since: Option<Instant>,
    notices: Vec<String>,
    messages: Vec<String>,
    conn_gen: u64,
    tele_conn: ConnSlot,
    tele: Arc<Mutex<Telemetry>>,
    meter_channels: Arc<Mutex<Vec<String>>>,
    tele_requests: Arc<AtomicU64>,
    stop: Arc<AtomicBool>,
    pub log: Arc<Mutex<LinkLog>>,
    snap: EngineSnapshot,
    /// Real audio files standing behind the demo browser's audio items, in item order.
    pub library_audio: Vec<String>,
    library_req: Option<u64>,
    /// The file behind an audio clip the UI made, by UI clip id (until the engine names the clip).
    clip_paths: HashMap<ClipId, String>,
    /// Real overviews by engine clip id, and the requests for them.
    peaks: HashMap<String, Peaks>,
    peaks_version: u64,
    peak_reqs: HashMap<u64, String>,
    peak_tried: HashSet<String>,
    /// Undo (false) and redo (true) requests, sent after the edits made before them.
    journal: Vec<bool>,
    journal_reqs: HashMap<u64, bool>,
    /// The engine's overlap mode before this link set it to `free`, put back on drop.
    overlap_before: Option<String>,
    overlap_req: Option<u64>,
    /// Requests the UI thread sent outside the store this frame.
    own_requests: u32,
    last_advance: Option<f64>,
    seen_sample: u64,
    sample_at: Option<Instant>,
    base_position: f64,
    in_gesture: bool,
    /// Send clip geometry on every frame of a drag (`ZENE_STREAM_CLIPS=1`) instead of at its end.
    /// S2: the engine applies its overlap rule to every intermediate position, so it is off.
    stream_clips: bool,
}

/// The model shown while no engine project has been read (start failed, engine unreachable, loading).
pub fn empty_project() -> Project {
    Project { name: "No engine".into(), tempo: 120.0, tracks: Vec::new(), clips: Vec::new(), length: 8 * BAR, next_id: LOCAL_BASE }
}

/// Attach to a running engine at `path` (never stopped by this UI). For the Phase 0 engine tests.
#[cfg(test)]
pub fn connect(path: &str) -> Result<(Project, ZeneEngine), String> {
    let mut e = ZeneEngine::start(Session::attach(path, zene_link::SessionOptions::default()));
    match e.session.status() {
        Status::Ready { .. } => {}
        s => return Err(s.sentence()),
    }
    let p = e.reload.take().unwrap_or_else(empty_project);
    Ok((p, e))
}

impl ZeneEngine {
    /// Wrap a session; at start-up wait (bounded, start-up only) for the engine and its first
    /// snapshot; start the telemetry thread.
    pub fn start(session: Session) -> ZeneEngine {
        ZeneEngine::start_with(session, Box::new(PerStripPoll))
    }

    pub fn start_with(mut session: Session, telemetry: Box<dyn TelemetrySource>) -> ZeneEngine {
        let t0 = Instant::now();
        let _ = session.wait_ready(STARTUP_WAIT);
        let mut e = ZeneEngine {
            session,
            store: ProjectStore::default(),
            maps: ViewMaps::default(),
            shadow: empty_project(),
            reload: None,
            update: None,
            awaiting_load: true,
            published: (0, 0),
            held_since: None,
            notices: Vec::new(),
            messages: Vec::new(),
            conn_gen: 0,
            tele_conn: Arc::new(Mutex::new(None)),
            tele: Arc::new(Mutex::new(Telemetry::default())),
            meter_channels: Arc::new(Mutex::new(Vec::new())),
            tele_requests: Arc::new(AtomicU64::new(0)),
            stop: Arc::new(AtomicBool::new(false)),
            log: Arc::new(Mutex::new(LinkLog::default())),
            snap: EngineSnapshot::default(),
            library_audio: Vec::new(),
            library_req: None,
            clip_paths: HashMap::new(),
            peaks: HashMap::new(),
            peaks_version: 0,
            peak_reqs: HashMap::new(),
            peak_tried: HashSet::new(),
            journal: Vec::new(),
            journal_reqs: HashMap::new(),
            overlap_before: None,
            overlap_req: None,
            own_requests: 0,
            last_advance: None,
            seen_sample: 0,
            sample_at: None,
            base_position: 0.0,
            in_gesture: false,
            stream_clips: std::env::var("ZENE_STREAM_CLIPS").is_ok_and(|v| v == "1"),
        };
        let us = |k: &str, d: u64| Duration::from_micros(std::env::var(k).ok().and_then(|v| v.parse().ok()).unwrap_or(d));
        let period = Pace { playing: us("ZENE_TELEMETRY_US", 8000), stopped: us("ZENE_TELEMETRY_IDLE_US", 50_000) };
        spawn_telemetry(e.tele_conn.clone(), e.tele.clone(), e.meter_channels.clone(), e.stop.clone(), e.log.clone(), e.tele_requests.clone(), period, telemetry);
        let left = STARTUP_WAIT.saturating_sub(t0.elapsed());
        e.wait_loaded(left);
        e
    }

    /// Follow the engine until the first model is ready or `timeout` passes (start-up and tests).
    pub fn wait_loaded(&mut self, timeout: Duration) -> bool {
        let t0 = Instant::now();
        let empty = empty_project();
        while self.reload.is_none() && t0.elapsed() < timeout {
            self.follow(&empty, false);
            if self.session.connection().is_none() && !matches!(self.session.status(), Status::Starting { .. } | Status::Connecting { .. } | Status::Reconnecting { .. }) {
                return false;
            }
            std::thread::sleep(Duration::from_millis(1));
        }
        self.reload.is_some()
    }

    /// One frame of the engine link (see the module comment). `ui` is the UI's model now.
    fn follow(&mut self, ui: &Project, ui_live: bool) {
        self.session.tick();
        self.notices.extend(self.session.take_notices());
        let Some(conn) = self.session.connection().cloned() else {
            if self.tele_conn.lock().unwrap().take().is_some() {
                self.log.lock().unwrap().errors.push("the connection to the engine dropped".into());
            }
            return;
        };
        let store_sent0 = self.store_requests();
        self.own_requests = 0;
        if self.session.generation() != self.conn_gen {
            self.conn_gen = self.session.generation();
            *self.tele_conn.lock().unwrap() = Some(conn.clone());
            if self.session.ready_kind() != ReadyKind::Reconnected {
                // A new engine process (or the first): its project replaces the UI's.
                self.awaiting_load = true;
                self.clip_paths.clear();
                self.peaks.clear();
                self.peak_tried.clear();
            }
            self.on_new_connection(&conn);
        }
        let mut other = Vec::new();
        let evs = self.store.drive(&mut self.session, |c| other.push(c));
        for c in other {
            self.on_completion(c);
        }
        {
            let now = Instant::now();
            let mut log = self.log.lock().unwrap();
            for ev in &evs {
                keep(&mut log.events, (ev["command"].as_str().unwrap_or("").to_string(), now));
            }
            for (cmd, d) in self.store.take_acks() {
                keep(&mut log.calls, (cmd.to_string(), d.as_secs_f32() * 1000.0));
                keep(&mut log.acks, (cmd.to_string(), now));
            }
        }
        self.messages.extend(self.store.take_notices());
        let mut deferred = 0;
        if ui_live && !self.awaiting_load && self.store.phase() == Phase::Ready {
            if *ui != self.shadow {
                let mut gaps = Vec::new();
                let hold = self.in_gesture && !self.stream_clips;
                let mut s = crate::zene_sync::Sync { store: &mut self.store, conn: &conn, maps: &self.maps, clip_paths: &self.clip_paths, library: &self.library_audio, gaps: &mut gaps, sent: 0, deferred: 0 };
                let next = s.run(&self.shadow, ui, hold);
                deferred = s.deferred;
                self.shadow = next;
                let mut log = self.log.lock().unwrap();
                for g in gaps {
                    if !log.gaps.contains(&g) {
                        log.gaps.push(g);
                    }
                }
            }
            for redo in std::mem::take(&mut self.journal) {
                let cmd = if redo { "control.redo" } else { "control.undo" };
                if let Ok(id) = conn.send(cmd, json!({})) {
                    self.journal_reqs.insert(id, redo);
                    self.own_requests += 1;
                }
            }
        }
        self.store.pump(&conn);
        self.request_peaks(&conn);
        self.publish(ui, deferred);
        let sent = (self.store_requests() - store_sent0) as u32 + self.own_requests;
        keep(&mut self.log.lock().unwrap().frame_requests, sent);
    }

    fn store_requests(&self) -> u64 {
        let s = &self.store.stats;
        s.reads_sent + s.probes_sent + s.edits_sent
    }

    /// After every new Ready: the overlap mode (read, then `free`: the UI applies its own overlap
    /// rule and sends each trim as a command, so the engine must not trim a second time; a session
    /// setting, not saved, no `project_changed`), and the library's audio files for the demo browser.
    fn on_new_connection(&mut self, conn: &Connection) {
        if !self.stream_clips {
            if let Ok(id) = conn.send("arrangement.modes", json!({})) {
                self.overlap_req = Some(id);
            }
            let _ = conn.send("arrangement.modes", json!({"overlap": "free"}));
            self.own_requests += 2;
        }
        if self.library_audio.is_empty() {
            self.library_req = conn.send("browser.query", json!({"kind": "audio", "root": "factory-samples", "limit": 64})).ok();
            self.own_requests += 1;
        }
    }

    /// A reply that is not the store's: overlap mode, library, peaks, undo/redo, transport.
    fn on_completion(&mut self, c: Completion) {
        if Some(c.id) == self.overlap_req {
            self.overlap_req = None;
            if self.overlap_before.is_none() {
                self.overlap_before = c.result.as_ref().ok().and_then(|m| m["overlap"].as_str().map(String::from));
            }
            return;
        }
        if Some(c.id) == self.library_req {
            self.library_req = None;
            if let Ok(q) = &c.result {
                self.library_audio = q["items"].as_array().into_iter().flatten().filter_map(|i| i["path"].as_str().map(String::from)).collect();
            }
            return;
        }
        if let Some(eid) = self.peak_reqs.remove(&c.id) {
            if let Some(p) = c.result.as_ref().ok().and_then(|r| file_peaks(r, self.store.base().transport.tempo)) {
                self.peaks.insert(eid, p);
                self.peaks_version += 1;
            }
            return;
        }
        if let Some(redo) = self.journal_reqs.remove(&c.id) {
            let what = if redo { "Redo" } else { "Undo" };
            self.messages.push(match &c.result {
                Ok(v) if v["undone"] == true || v["redone"] == true => match v["undone_command"].as_str() {
                    Some(cmd) => format!("{what} in the engine: {cmd}"),
                    None => format!("{what} in the engine done"),
                },
                Ok(_) => format!("Nothing to {} in the engine", what.to_lowercase()),
                Err(e) => format!("{what} failed: {e}"),
            });
            return;
        }
        if let Err(e) = c.result {
            keep(&mut self.log.lock().unwrap().errors, format!("{}: {e}", c.cmd));
        }
    }

    /// Real overviews for audio clips whose source file is known (imported through this link).
    fn request_peaks(&mut self, conn: &Connection) {
        if self.peak_reqs.len() >= MAX_PEAK_REQUESTS {
            return;
        }
        let want: Vec<(String, String)> = self.store.base().extras.iter().filter(|(id, x)| x.source.is_some() && !self.peak_tried.contains(*id)).map(|(id, x)| (id.clone(), x.source.clone().unwrap())).take(MAX_PEAK_REQUESTS - self.peak_reqs.len()).collect();
        for (eid, path) in want {
            self.peak_tried.insert(eid.clone());
            if let Ok(id) = conn.send("browser.peaks", json!({"path": path, "buckets": 2048})) {
                self.peak_reqs.insert(id, eid);
                self.own_requests += 1;
            }
        }
    }

    /// Offer the UI a new projection when the store changed (not during a gesture; held while a
    /// resync is being read or an edit waits for an id, at most `MAX_HOLD`).
    fn publish(&mut self, ui: &Project, deferred: usize) {
        let version = (self.store.version(), self.peaks_version);
        if self.store.phase() != Phase::Ready || version == self.published || (self.in_gesture && !self.awaiting_load) {
            return;
        }
        if !self.store.settled() || deferred > 0 {
            let since = *self.held_since.get_or_insert_with(Instant::now);
            if since.elapsed() < MAX_HOLD {
                return;
            }
        }
        self.held_since = None;
        self.published = version;
        let next_id = ui.next_id.max(self.shadow.next_id);
        let (p, maps) = zene_view::project(&self.store.view(), &self.peaks, next_id);
        self.maps = maps;
        let remaps: Vec<(u32, u32)> = self.store.take_remaps().into_iter().map(|(l, e)| (l, ui_id(&e))).collect();
        for (l, e) in &remaps {
            if let Some(path) = self.clip_paths.remove(l) {
                self.clip_paths.insert(*e, path);
            }
        }
        let mut chans: Vec<String> = self.store.base().channels.iter().map(|c| c.id.clone()).collect();
        chans.sort();
        *self.meter_channels.lock().unwrap() = chans;
        if self.awaiting_load {
            self.awaiting_load = false;
            self.reload = Some(p.clone());
            self.update = None;
        } else if p != *ui {
            self.update = Some((p.clone(), remaps));
        }
        self.shadow = p;
    }

    /// One blocking command (tests and the bench, never a frame): renders, verification reads.
    pub fn raw(&mut self, cmd: &str, args: Value) -> Result<Value, String> {
        let c = self.session.connection().ok_or_else(|| format!("{cmd}: the engine is not connected"))?;
        c.call(cmd, args.clone(), Duration::from_secs(60)).map_err(|e| match e {
            LinkError::Remote { kind, message, .. } => format!("{cmd} {args}: {message} ({kind})"),
            e => e.to_string(),
        })
    }
    pub fn engine_clip(&self, id: ClipId) -> Option<&str> {
        self.store.resolved(id).or_else(|| self.maps.clip(id).map(|c| c.0))
    }
    pub fn engine_track(&self, id: TrackId) -> Option<&str> {
        self.store.resolved(id).or_else(|| self.maps.track(id))
    }
    pub fn engine_channel(&self, id: TrackId) -> Option<&str> {
        self.maps.channel(id)
    }
    pub fn telemetry(&self) -> Telemetry {
        self.tele.lock().unwrap().clone()
    }
    /// Requests the telemetry thread sent so far.
    pub fn telemetry_requests(&self) -> u64 {
        self.tele_requests.load(Ordering::Relaxed)
    }
    /// The current engine's project has been read and handed to the UI.
    pub fn loaded(&self) -> bool {
        !self.awaiting_load && self.reload.is_none()
    }
    /// A projection is waiting for the UI or edits are unanswered (tests wait on this).
    pub fn busy(&self) -> bool {
        self.update.is_some() || self.reload.is_some() || self.store.overlays_len() > 0 || !self.store.settled() || self.store.reads_in_flight() > 0 || self.store.dirty_len() > 0
    }

    fn send_transport(&mut self, cmd: &str, args: Value) {
        match self.session.connection() {
            Some(c) => match c.send(cmd, args) {
                Ok(_) => self.own_requests += 1,
                Err(e) => keep(&mut self.log.lock().unwrap().errors, format!("{cmd}: {e}")),
            },
            None => keep(&mut self.log.lock().unwrap().errors, format!("{cmd}: the engine is not connected")),
        }
    }
}

/// Peaks for a whole file from a `browser.peaks` reply, `PEAKS_PER_BEAT` a beat at `tempo`.
fn file_peaks(r: &Value, tempo: f64) -> Option<Peaks> {
    let buckets = r["peaks"].as_array()?;
    let dur = r["duration_seconds"].as_f64()?.max(1e-6);
    let beats = dur * tempo.max(1.0) / 60.0;
    let n = ((beats * PEAKS_PER_BEAT as f64).ceil() as usize).max(1);
    let out: Vec<f32> = (0..n)
        .map(|i| {
            let secs = i as f64 / PEAKS_PER_BEAT as f64 * 60.0 / tempo.max(1.0);
            let b = (secs / dur * buckets.len() as f64) as usize;
            buckets.get(b).map_or(0.0, |p| p["max"].as_f64().unwrap_or(0.0).abs().max(p["min"].as_f64().unwrap_or(0.0).abs()) as f32).min(1.0)
        })
        .collect();
    Some(Peaks(out.into()))
}

/// How often telemetry is read: at display rate while playing, at 20 Hz while stopped (meters fall
/// to rest and the playhead only moves when someone seeks or presses play, which a 50 ms read still
/// catches). Measured on the real engine with 7 strips: 8 ms always costs about 1,000 requests and
/// 450 KB a second on the wire while nothing happens.
#[derive(Clone, Copy)]
struct Pace {
    playing: Duration,
    stopped: Duration,
}

/// The telemetry thread: one `source.read` per period on the session's current connection.
#[allow(clippy::too_many_arguments)]
fn spawn_telemetry(slot: ConnSlot, tele: Arc<Mutex<Telemetry>>, chans: Arc<Mutex<Vec<String>>>, stop: Arc<AtomicBool>, log: Arc<Mutex<LinkLog>>, count: Arc<AtomicU64>, pace: Pace, mut source: Box<dyn TelemetrySource>) {
    let _ = std::thread::Builder::new().name("zene-telemetry".into()).spawn(move || {
        while !stop.load(Ordering::Relaxed) {
            let t0 = Instant::now();
            let conn = slot.lock().unwrap().clone();
            let Some(conn) = conn.filter(|c| c.is_open()) else {
                std::thread::sleep(Duration::from_millis(50));
                continue;
            };
            let list: Vec<String> = chans.lock().unwrap().clone();
            count.fetch_add(source.requests_per_read(list.len()) as u64, Ordering::Relaxed);
            let Ok(mut sample) = source.read(&conn, &list) else {
                std::thread::sleep(Duration::from_millis(50));
                continue;
            };
            let cycle = t0.elapsed().as_secs_f32() * 1000.0;
            let period = if sample.playing { pace.playing } else { pace.stopped };
            {
                let mut t = tele.lock().unwrap();
                sample.at = Some(Instant::now());
                sample.cycle_ms = cycle;
                sample.samples = t.samples + 1;
                *t = sample;
            }
            {
                let mut l = log.lock().unwrap();
                keep(&mut l.cycles, cycle);
                l.telemetry_requests = count.load(Ordering::Relaxed);
            }
            if let Some(rest) = period.checked_sub(t0.elapsed()) {
                std::thread::sleep(rest);
            }
        }
    });
}

/// What `reconcile` found: one line per field where the engine and the UI model disagree.
pub type Mismatches = Vec<String>;

impl ZeneEngine {
    /// Read the engine afresh (blocking: tests and diagnostics only) and list every field where it
    /// disagrees with `ui`. Positions compare at engine resolution; fields the surface cannot report
    /// (clip gain and mute) are not compared.
    pub fn reconcile(&mut self, ui: &Project) -> Mismatches {
        let Some(conn) = self.session.connection().cloned() else { return vec!["not connected".into()] };
        let truth = match EProject::read_blocking(&conn, Duration::from_secs(30)) {
            Ok(t) => t,
            Err(e) => return vec![format!("reading the engine failed: {e}")],
        };
        compare(ui, &zene_view::project(&truth, &self.peaks, ui.next_id).0)
    }
}

/// Every difference between the UI's model and `truth` (the engine read afresh, projected).
pub fn compare(ui: &Project, truth: &Project) -> Mismatches {
    let mut out = Vec::new();
    if (truth.tempo - ui.tempo.round()).abs() > 1e-3 {
        out.push(format!("tempo: ui {} engine {}", ui.tempo, truth.tempo));
    }
    for t in &ui.tracks {
        let Some(e) = truth.track(t.id) else {
            out.push(format!("track {} ({}): not in the engine", t.id, t.name));
            continue;
        };
        let f = |what: &str, a: String, b: String| if a != b { Some(format!("track {} ({}) {what}: ui {a} engine {b}", t.id, t.name)) } else { None };
        out.extend(f("name", t.name.clone(), e.name.clone()));
        out.extend(f("kind", format!("{:?}", t.kind), format!("{:?}", e.kind)));
        out.extend(f("mute", t.mute.to_string(), e.mute.to_string()));
        out.extend(f("solo", t.solo.to_string(), e.solo.to_string()));
        out.extend(f("strip", t.strip.to_string(), e.strip.to_string()));
        if t.strip && (e.volume_db - t.volume_db).abs() > 0.05 {
            out.push(format!("track {} ({}) volume: ui {:.2} dB engine {:.2} dB", t.id, t.name, t.volume_db, e.volume_db));
        }
        if t.strip && (e.pan - t.pan).abs() > 0.005 {
            out.push(format!("track {} ({}) pan: ui {:.3} engine {:.3}", t.id, t.name, t.pan, e.pan));
        }
    }
    if truth.tracks.len() != ui.tracks.len() {
        out.push(format!("track and strip count: ui {} engine {}", ui.tracks.len(), truth.tracks.len()));
    }
    for c in &ui.clips {
        let Some(e) = truth.clip(c.id) else {
            out.push(format!("clip {} ({}): not in the engine", c.id, c.name));
            continue;
        };
        if e.track != c.track { out.push(format!("clip {} ({}) track: ui {} engine {}", c.id, c.name, c.track, e.track)); }
        if to_engine(c.start) != to_engine(e.start) { out.push(format!("clip {} ({}) start: ui {} engine {}", c.id, c.name, c.start, e.start)); }
        if to_engine(c.len).max(1) != to_engine(e.len).max(1) { out.push(format!("clip {} ({}) length: ui {} engine {}", c.id, c.name, c.len, e.len)); }
        if c.name != e.name { out.push(format!("clip {} name: ui {:?} engine {:?}", c.id, c.name, e.name)); }
        if c.notes().len() != e.notes().len() {
            out.push(format!("clip {} ({}) note count: ui {} engine {}", c.id, c.name, c.notes().len(), e.notes().len()));
        }
        for n in c.notes() {
            let Some(en) = e.notes().iter().find(|x| x.id == n.id) else {
                out.push(format!("clip {} note {}: not in the engine", c.id, n.id));
                continue;
            };
            let key = |n: &Note| (to_engine(n.start), to_engine(n.len).max(1), n.pitch, zene_view::vel_to_engine(n.vel));
            if key(n) != key(en) {
                out.push(format!("clip {} note {}: ui {:?} engine {:?}", c.id, n.id, key(n), key(en)));
            }
        }
    }
    if truth.clips.len() != ui.clips.len() {
        out.push(format!("clip count: ui {} engine {}", ui.clips.len(), truth.clips.len()));
    }
    out
}

impl Drop for ZeneEngine {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Relaxed);
        if let (Some(c), Some(mode)) = (self.session.connection().cloned(), self.overlap_before.take()) {
            // Exit path: put the engine's overlap mode back (bounded wait).
            c.call("arrangement.modes", json!({"overlap": mode}), Duration::from_secs(2)).ok();
        }
        // `session` drops after this: an engine this UI started is stopped only if nothing is
        // unsaved (zene_link::session, rule 4); an attached engine is never stopped.
    }
}

impl Engine for ZeneEngine {
    fn send(&mut self, command: EngineCommand) {
        match command {
            EngineCommand::Play => {
                self.send_transport("transport.play", json!({}));
                self.snap.playing = true;
            }
            EngineCommand::Stop => {
                self.send_transport("transport.stop", json!({}));
                self.snap.playing = false;
            }
            EngineCommand::Seek(t) => {
                self.send_transport("transport.seek", json!({"ticks": to_engine(t)}));
                self.snap.position = (to_engine(t) * TICK_SCALE) as f64;
                // Telemetry older than this seek must not pull the playhead back.
                self.sample_at = None;
                self.seen_sample = self.tele.lock().unwrap().samples + 1;
            }
            // Tempo is part of the project and travels with the sync.
            EngineCommand::SetTempo(_) => {}
        }
    }

    fn advance(&mut self, now: f64, project: &Project) -> bool {
        let before = self.snap.clone();
        self.follow(project, true);
        let dt = self.last_advance.map_or(0.0, |l| (now - l).clamp(0.0, 0.25)) as f32;
        self.last_advance = Some(now);

        let t = self.tele.lock().unwrap().clone();
        if let Some(at) = t.at {
            keep(&mut self.log.lock().unwrap().staleness, at.elapsed().as_secs_f32() * 1000.0);
        }
        if t.samples > self.seen_sample {
            self.snap.playing = t.playing;
            // The engine reports whole ticks (48 a beat); between two reports the playhead runs
            // on at the tempo, capped at one engine tick so it never passes the next report.
            if self.sample_at.is_none() || (t.ticks * TICK_SCALE) as f64 != self.base_position {
                self.base_position = (t.ticks * TICK_SCALE) as f64;
                self.sample_at = t.at;
            }
            self.seen_sample = t.samples;
        }
        if let (true, Some(at)) = (self.snap.playing, self.sample_at) {
            let run = at.elapsed().as_secs_f64() * t.tempo / 60.0 * TPB as f64;
            self.snap.position = self.base_position + run.min(TICK_SCALE as f64);
        } else if self.sample_at.is_some() {
            self.snap.position = self.base_position;
        }

        // Meters: the engine's post-fader RMS per channel, with the simulation's ballistics.
        let fall = dt * 0.34;
        let mut meters = Vec::with_capacity(project.tracks.len());
        for tr in &project.tracks {
            let level = self.maps.channel(tr.id).filter(|_| tr.strip).and_then(|ch| t.levels.iter().find(|l| l.0 == ch)).map_or(0.0, |l| l.1);
            // RMS reads about 3 dB under a sine's peak; the scale is the UI's own (-48..+6 dB).
            let target = meter_scale(level * 1.41);
            let (old, hold) = self.snap.meter(tr.id);
            let now_level = if target >= old { target } else { (old - fall).max(target) };
            let now_hold = if now_level >= hold { now_level } else { (hold - fall * 0.35).max(now_level) };
            meters.push((tr.id, now_level, now_hold));
        }
        self.snap.meters = meters;
        self.snap != before
    }

    fn snapshot(&self) -> &EngineSnapshot {
        &self.snap
    }

    fn describe(&self) -> &'static str {
        "Zene Studio engine over the control socket: the project, transport, meters and edits are the engine's"
    }

    fn label(&self) -> &'static str {
        "Zene engine (control socket)"
    }

    fn meters_note(&self) -> &'static str {
        "Meters are the engine's post-fader RMS per mixer channel. Tracks on the master or a shared channel have no strip of their own."
    }

    fn gesture(&mut self, active: bool) {
        self.in_gesture = active;
    }

    fn link_status(&self) -> Option<&Status> {
        Some(self.session.status())
    }

    fn take_reload(&mut self) -> Option<Project> {
        let p = self.reload.take();
        if p.is_some() {
            self.update = None;
        }
        p
    }

    fn take_update(&mut self) -> Option<(Project, Vec<(u32, u32)>)> {
        self.update.take()
    }

    fn take_notices(&mut self) -> Vec<String> {
        std::mem::take(&mut self.notices)
    }

    fn take_messages(&mut self) -> Vec<String> {
        std::mem::take(&mut self.messages)
    }

    fn owns_history(&self) -> bool {
        true
    }

    fn journal(&mut self, redo: bool) {
        self.journal.push(redo);
    }

    fn loading(&self) -> bool {
        self.awaiting_load && self.session.status().is_ready()
    }

    fn exit_check(&mut self) -> ExitCheck {
        self.session.exit_check()
    }

    fn exit(&mut self, choice: ExitChoice) -> Result<ExitOutcome, LinkError> {
        let r = self.session.exit(choice);
        self.notices.extend(self.session.take_notices());
        r
    }

    fn stop_if_clean(&mut self) -> Result<ExitOutcome, LinkError> {
        self.session.stop_if_clean()
    }

    fn reconnect(&mut self) {
        self.session.reconnect();
    }

    fn restart(&mut self) {
        self.session.restart();
    }

    fn as_any(&mut self) -> &mut dyn std::any::Any {
        self
    }
}

/// The demo browser's audio item named `name`, as one of the engine library's real files.
pub fn library_file(library: &[String], name: &str) -> Option<String> {
    let i = demo::LIBRARY.iter().filter(|it| it.kind != demo::ItemKind::Midi).position(|it| it.name == name)?;
    if library.is_empty() { None } else { Some(library[i % library.len()].clone()) }
}
