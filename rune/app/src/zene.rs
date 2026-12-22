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
//! - **Undo and redo** go to the engine's journal (`control.undo`, `control.redo`) through
//!   `zene_history`: a UI step remembers the engine requests it sent, and its undo unwinds exactly
//!   those; the store applies their `changes` reports. The UI's snapshot undo is for the demo only.
//! - **Structural edits are the engine's** (Q050-509): the engine applies its overlap mode as the
//!   user set it and reports what changed; split, duplicate and file import are its own commands
//!   (`engine::Intent`). No mode is changed behind the user's back.
//! - **Telemetry** (transport position, playing flag, meters) is read on its own thread through
//!   one seam, [`TelemetrySource`] (`zene_telemetry`): `mixer.meters`, one request for every strip
//!   and the sub-tick play head, or per-strip polling on an engine without it.
//! - **Transport** (Q050-508): play, stop, seek and the metronome go out at once and show at once,
//!   then follow the engine (`zene_transport`); the play head is the engine's sub-tick position run
//!   on at the tempo for at most one poll period (`playhead`). Tempo and the loop are project
//!   state and travel with the sync (`zene_sync`), so their refusals revert like any edit.
//!
//! Units at the view edge: the UI counts 480 ticks a beat, the engine 48; faders are decibels here
//! and linear gain there; note velocity is 1..127 here and 0..200 (100 the default) there.
//! Nothing here plays sound: the engine decides its audio device.


use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

#[cfg(test)]
use serde_json::Value;
use zene_link::session::ReadyKind;
#[cfg(test)]
use zene_link::store::model::EProject;
use zene_link::store::{Change, Phase, ProjectStore};
use zene_link::{Completion, Connection, ExitCheck, ExitChoice, ExitOutcome, LinkError, Session, Status};

use crate::engine::{Engine, EngineCommand, EngineSnapshot, Intent, meter_scale};
use crate::model::*;
pub use crate::zene_view::{LOCAL_BASE, TICK_SCALE};
use crate::zene_telemetry::{self as tele, ConnSlot, Pace, TeleShared};
pub use crate::zene_telemetry::{AutoSource, Telemetry, TelemetrySource};
use crate::zene_transport::{Kind, TransportLink};
use crate::zene_history::History;
use crate::zene_library::LibraryLink;
use crate::zene_wave::WaveCache;
use crate::zene_view::{self, ViewMaps, to_engine, ui_id};

/// How long start-up waits for the engine and its first snapshot before the window opens anyway.
pub const STARTUP_WAIT: Duration = Duration::from_secs(20);
/// A projection held back (a resync in progress, an edit waiting for an id) is shown after this anyway.
const MAX_HOLD: Duration = Duration::from_secs(2);
/// Measurement vectors keep at most this many entries (the oldest half goes).
const LOG_CAP: usize = 50_000;

pub(crate) fn keep<T>(v: &mut Vec<T>, x: T) {
    if v.len() >= LOG_CAP {
        v.drain(..LOG_CAP / 2);
    }
    v.push(x);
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
    /// Real waveforms of audio clips, from the engine's peaks.
    pub waves: WaveCache,
    /// The UI's history steps over the engine's journal.
    pub history: History,
    /// The engine's content library behind the browser.
    pub library: LibraryLink,
    /// Requests the UI thread sent outside the store this frame.
    own_requests: u32,
    last_advance: Option<f64>,
    /// Play, stop, seek, metronome and the play head (Q050-508).
    pub transport: TransportLink,
    /// The telemetry source in use, as last announced in the status.
    source_seen: &'static str,
    /// W15: each strip's meter between frames, drawn with the mixer view options (`mixer_opts.rs`).
    meter_state: crate::mixer_opts::MeterState,
    in_gesture: bool,
    /// UI steps an undo also unwound, for the App to drop from its undo stack.
    absorbed: Vec<u64>,
    /// Clips whose full state was asked for (once each) because the UI shows their details.
    facts_asked: std::collections::HashSet<String>,
    /// Send clip geometry on every frame of a drag (`ZENE_STREAM_CLIPS=1`) instead of at its end.
    /// S2: the engine applies its overlap rule to every intermediate position, so it is off.
    stream_clips: bool,
    /// Send note edits on every frame of a drag (`ZENE_STREAM_NOTES=1`, for measurement) instead of
    /// at its end: the engine journals each `note.edit` as its own undo step (Q050-510, zene_sync).
    pub stream_notes: bool,
    /// The engine's audition (`transport.audition_start`/`stop`) behind the piano roll's preview.
    audition: crate::zene_audition::Audition,
    /// The effect catalogue and the mixer facts beside the UI model (Q050-511).
    pub catalog: crate::mixer_model::Catalog,
    mixer: crate::mixer_model::MixerView,
    /// (store version, catalogue version) the mixer facts were built from.
    mixer_built: (u64, u64),
    /// During a gesture: each streamed fader or pan, when it was last sent and its value. A control
    /// held still longer than the engine's 400 ms merge window would split the drag into several
    /// engine undo steps, so its value is sent again (the same value: nothing changes but the run).
    streamed: Vec<(Instant, Change)>,
    /// Project files and recovery copies (Q050-512).
    pub files: crate::zene_file::FileLink,
    /// The engine's journal as Undo and Redo show it (Q050-512).
    pub journal: crate::zene_journal::Journal,
    /// The UI's own history steps are no longer the engine's (a replaced project, a reconnect).
    history_reset: bool,
    /// Look for a recovery copy once the project's file is known (after a start or a restart).
    scan_due: bool,
    /// Recording: the input, armed tracks, passes and takes (Q050-514).
    pub record: crate::zene_record::RecordLink,
    /// Render and export (Q050-513): its own connection and thread per render.
    pub render: crate::export::Renderer,
    /// Plug-in editor windows and parameter streaming (Q050-515).
    pub editors: crate::zene_plugins::EditorLink,
    /// The generic command surface and the shell panels' reads (W1).
    pub surface: crate::zene_surface::SurfaceLink,
    /// The desk panels' reads and acts: sends, routing, VCA, devices, modulators (wave 1, W3).
    pub desk: crate::zene_desk::DeskLink,
    /// W2: markers, sections, locations, the tempo map, folders, clip facts, automation, the arrangement edits.
    pub arrange: crate::zene_arrange::ArrangeLink,
    /// Note properties and transforms, steps, harmony, tuning, the clip launcher (W4, `zene_tools`).
    pub tools: crate::zene_tools::ToolsLink,
    /// The Project panel's reads (W5, `zene_proj`); its acts run through the surface's runner.
    pub proj: crate::zene_proj::ProjLink,
    /// W20: this window as the engine's front end (`interface.attach`), and the engine's key map.
    pub front: crate::zene_front::FrontLink,
}

/// The model shown while no engine project has been read (start failed, engine unreachable, loading).
pub fn empty_project() -> Project {
    Project { name: "No engine".into(), tempo: 120.0, loop_region: None, tracks: Vec::new(), clips: Vec::new(), length: 8 * BAR, next_id: LOCAL_BASE }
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
        ZeneEngine::start_with(session, Box::new(AutoSource::default()))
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
            waves: WaveCache::default(),
            history: History::default(),
            library: LibraryLink::default(),
            own_requests: 0,
            last_advance: None,
            transport: TransportLink::new(Pace::from_env().playing),
            source_seen: "",
            meter_state: crate::mixer_opts::MeterState::default(),
            in_gesture: false,
            absorbed: Vec::new(),
            facts_asked: Default::default(),
            stream_clips: std::env::var("ZENE_STREAM_CLIPS").is_ok_and(|v| v == "1"),
            stream_notes: std::env::var("ZENE_STREAM_NOTES").is_ok_and(|v| v == "1"),
            audition: Default::default(),
            catalog: Default::default(),
            mixer: Default::default(),
            mixer_built: (u64::MAX, u64::MAX),
            streamed: Vec::new(),
            files: Default::default(),
            journal: Default::default(),
            history_reset: false,
            scan_due: true,
            record: Default::default(),
            render: Default::default(),
            editors: Default::default(),
            surface: Default::default(),
            desk: Default::default(),
            arrange: Default::default(),
            tools: Default::default(),
            proj: Default::default(),
            front: Default::default(),
        };
        e.files.recovery.configure(std::env::var_os("ZENE_RUNE_RECOVERY_DIR").map(PathBuf::from));
        let sh = TeleShared { slot: e.tele_conn.clone(), tele: e.tele.clone(), channels: e.meter_channels.clone(), stop: e.stop.clone(), log: e.log.clone(), requests: e.tele_requests.clone() };
        tele::spawn(sh, Pace::from_env(), telemetry);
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
            *self.tele_conn.lock().unwrap() = Some((self.conn_gen, conn.clone()));
            self.transport.reset();
            if self.session.ready_kind() != ReadyKind::Reconnected {
                // A new engine process (or the first): its project replaces the UI's.
                self.awaiting_load = true;
                self.history = History::default();
                self.journal = Default::default();
                self.waves = WaveCache::default();
                self.scan_due = true;
            } else {
                // Events may have been missed while away: the journal's order is no longer known.
                // The engine still has every step; Undo goes one engine step at a time until the
                // UI records new ones.
                self.journal.forget();
                self.history_reset = true;
            }
            self.files.refresh_recent(&conn);
            self.record.connected(self.session.ready_kind() != ReadyKind::Reconnected);
            self.on_new_connection(&conn);
            self.editors.on_new_connection(&conn, self.session.ping());
            self.surface.connected();
            self.desk.on_new_connection();
            self.arrange.connected();
            self.tools.connected();
            self.proj.on_new_connection();
            self.front.on_new_connection(self.session.ready_kind() != ReadyKind::Reconnected);
        }
        let mut other = Vec::new();
        let evs = self.store.drive(&mut self.session, |c| other.push(c));
        for c in other {
            self.on_completion(c);
        }
        for (id, err) in self.store.take_outcomes() {
            self.history.outcome(id, err.is_none());
            self.arrange.on_outcome(id, err.is_none());
            self.tools.outcome(id, err.as_deref());
            self.library.on_outcome(id, err.as_deref());
            if err.is_some() {
                self.journal.refused(id);
            }
            self.journal.touch();
        }
        for (parent, id, c) in self.store.take_followed() {
            let (cmd, args) = c.command();
            self.journal.sent(id, cmd, &args);
            self.history.followed(parent, id, c);
        }
        for ev in &evs {
            self.journal.on_event(ev, &self.history);
            self.editors.on_event(ev);
            self.desk.on_event(ev);
            self.proj.on_event(ev);
            self.front.on_event(ev);
        }
        self.front.pump(&conn, self.session.subscription().map(|s| s.number));
        self.messages.extend(self.front.take_messages());
        self.record.on_events(&evs);
        self.arrange.on_events(&evs);
        self.tools.on_events(&evs);
        for (id, v) in self.store.take_command_replies() {
            self.tools.command_reply(id, &v);
        }
        for (id, r) in self.store.take_journal_results() {
            self.history.on_result(id, &r);
        }
        for (token, redo, absorbed) in self.history.take_finished() {
            self.journal.on_finished(token, redo, &absorbed, &self.history);
        }
        for t in self.history.take_absorbed() {
            self.absorbed.push(t);
        }
        self.messages.extend(self.history.take_messages());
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
        self.messages.extend(self.transport.take_messages());
        let mut deferred = 0;
        if ui_live && !self.awaiting_load && self.store.phase() == Phase::Ready {
            let hold = self.in_gesture && !self.stream_clips;
            deferred = self.sync_with(&conn, ui, hold, self.in_gesture && !self.stream_notes, self.in_gesture && self.stream_notes, self.in_gesture);
            self.keep_run(&conn);
            let moves = self.history.journal_requests;
            self.history.pump(&mut self.store, &conn);
            self.journal.moves_sent((self.history.journal_requests - moves) as u32);
        }
        if !self.awaiting_load {
            // After the frame's edits, so a Save includes them.
            let info = self.session.project();
            // A panel's edit runs on a connection of its own (W1/W5): a file operation waits for it.
            if !self.surface.mutation_in_flight() {
                self.files.pump(&conn, info.file.as_deref());
            }
            if self.files.take_replaced() {
                self.history = History::default();
                self.history_reset = true;
                self.proj.invalidate();
            }
            if self.scan_due && info.known {
                self.scan_due = false;
                self.files.recovery.scan(info.file.as_deref());
            }
            self.files.recovery.tick(&conn, info.file.as_deref(), info.modified(), self.store.version(), !self.in_gesture);
        }
        if !self.awaiting_load {
            // A render opens a connection of its own; the commands connection only reads its task.
            self.render.pump(&conn, self.conn_gen, &self.session.socket_path());
            for (id, cmd, label) in self.render.take_steps() {
                self.journal.sent_other(id, cmd, label);
            }
            self.messages.extend(self.render.take_messages());
        }
        if !self.awaiting_load {
            // After the frame's edits: generic commands and the shell panels' reads (W1).
            self.surface.pump(&conn, &self.session.socket_path(), &mut self.store, &mut self.journal);
            if self.surface.take_jumped() {
                // A jump through the engine's journal: the UI's own steps no longer match it; Undo goes
                // one engine step at a time until new steps are recorded (as after a reconnect).
                self.journal.forget();
                self.history = History::default();
                self.history_reset = true;
            }
            self.messages.extend(self.surface.take_messages());
            // A command from the generic form may change what the desk panels read (W1+W3): one rule,
            // the desk's own (`DeskLink::invalidate`, as for a project_changed event).
            if !self.surface.take_answered().is_empty() {
                self.desk.invalidate();
                self.proj.invalidate();
            }
        }
        self.journal.pump(&conn);
        self.messages.extend(self.files.take_messages());
        self.store.pump(&conn);
        let before = self.library.requests;
        self.library.pump(&conn);
        self.own_requests += (self.library.requests - before) as u32;
        self.messages.extend(self.library.take_messages());
        if !self.awaiting_load {
            self.pump_plugins(&conn);
            self.share_catalog();
            self.pump_arrange(&conn);
        }
        self.messages.extend(self.editors.take_messages());
        if !self.awaiting_load {
            self.desk.pump(&conn, self.conn_gen);
            self.register_knob();
            self.share_catalog();
            for (id, cmd, label) in self.desk.take_steps() {
                self.journal.sent_other(id, &cmd, &label);
            }
        }
        for id in self.desk.take_refused() {
            self.journal.unname(id);
        }
        self.messages.extend(self.desk.take_messages());
        if !self.awaiting_load {
            self.proj.pump(&conn);
        }
        if !self.awaiting_load {
            let before = self.tools.requests;
            self.pump_tools(&conn);
            self.own_requests += (self.tools.requests - before) as u32;
        }
        let noops = self.tools.take_noops();
        self.messages.extend(self.tools.take_messages());
        for id in noops {
            // Not journalled by the engine: not a step for Undo to unwind (`zene_tools`).
            self.history.outcome(id, false);
            self.journal.refused(id);
            if let Some(t) = self.history.empty_step_of(id) {
                self.absorbed.push(t);
            }
        }
        self.pump_record(&conn);
        self.publish(ui, deferred);
        self.build_mixer();
        let sent = (self.store_requests() - store_sent0) as u32 + self.own_requests;
        keep(&mut self.log.lock().unwrap().frame_requests, sent);
    }

    /// Send what the UI changed since the engine's last projection (`hold`: clip geometry waits for
    /// the gesture's end). Returns how many edits had to wait.
    fn sync_now(&mut self, conn: &Connection, ui: &Project, hold: bool) -> usize {
        self.sync_with(conn, ui, hold, false, false, false)
    }

    /// As `sync_now`; `hold_notes`: note edits wait for the gesture's end; `stream_gate`: notes
    /// stream, one `note.edit` per clip in flight; `coalesce`: a gesture is streaming faders or pans:
    /// at most one request in flight per control (a newer value waits for the answer and replaces any
    /// older waiting one).
    fn sync_with(&mut self, conn: &Connection, ui: &Project, hold: bool, hold_notes: bool, stream_gate: bool, coalesce: bool) -> usize {
        if *ui == self.shadow {
            return 0;
        }
        let mut gaps = Vec::new();
        let mut sent = Vec::new();
        let mut s = crate::zene_sync::Sync { store: &mut self.store, conn, maps: &self.maps, gaps: &mut gaps, sent_log: &mut sent, sent: 0, deferred: 0, stream_gate, coalesce };
        let next = s.run(&self.shadow, ui, hold, hold_notes);
        let deferred = s.deferred;
        self.shadow = next;
        for (id, c) in sent {
            if coalesce && matches!(c, Change::ChannelVolume { .. } | Change::ChannelPan { .. }) {
                let same = |x: &Change| std::mem::discriminant(x) == std::mem::discriminant(&c) && x.echo() == c.echo();
                self.streamed.retain(|(_, x)| !same(x));
                self.streamed.push((Instant::now(), c.clone()));
            }
            let (cmd, args) = c.command();
            self.journal.sent(id, cmd, &args);
            self.history.sent(id, c);
        }
        let mut log = self.log.lock().unwrap();
        for g in gaps {
            if !log.gaps.contains(&g) {
                log.gaps.push(g);
            }
        }
        deferred
    }

    /// Send one structural edit of an intent (logged for the UI's history step).
    pub(crate) fn send_change(&mut self, conn: &Connection, c: Change) -> Result<u64, String> {
        match self.store.send(conn, c.clone()) {
            Ok(id) => {
                let (cmd, args) = c.command();
                self.journal.sent(id, cmd, &args);
                self.history.sent(id, c);
                Ok(id)
            }
            Err(e) => Err(format!("not sent: {e}")),
        }
    }

    /// The engine's project is read and the store can take edits (W2 helpers below).
    pub(crate) fn ready_for_edits(&self) -> bool {
        !self.awaiting_load && self.store.phase() == Phase::Ready
    }
    /// What the UI changed before goes first, in the order it was made.
    pub(crate) fn sync_ui(&mut self, conn: &Connection, ui: &Project) {
        self.sync_now(conn, ui, false);
    }
    pub(crate) fn count_requests(&mut self, n: u32) {
        self.own_requests += n;
    }
    pub(crate) fn push_messages(&mut self, m: Vec<String>) {
        self.messages.extend(m);
    }

    fn store_requests(&self) -> u64 {
        let s = &self.store.stats;
        s.reads_sent + s.probes_sent + s.edits_sent
    }

    /// After every new Ready: the library's roots, tags and first page. Nothing is changed in the
    /// engine's settings (its overlap mode stays as the user set it).
    fn on_new_connection(&mut self, conn: &Connection) {
        let before = self.library.requests;
        self.library.start(conn);
        self.own_requests += (self.library.requests - before) as u32;
        self.catalog.start(conn);
        self.own_requests += 1;
    }

    /// A streamed control held still during a gesture: its value again before the engine's merge
    /// window closes, so the whole drag stays one engine undo step (docs/UNDO-BOUNDS.md: 400 ms).
    fn keep_run(&mut self, conn: &Connection) {
        if !self.in_gesture {
            self.streamed.clear();
            return;
        }
        const RESEND: Duration = Duration::from_millis(250);
        for i in 0..self.streamed.len() {
            let (at, c) = self.streamed[i].clone();
            if at.elapsed() < RESEND || self.store.pending(|x| x == &c || (std::mem::discriminant(x) == std::mem::discriminant(&c) && x.echo() == c.echo())) {
                continue;
            }
            if let Ok(id) = self.store.send(conn, c.clone()) {
                let (cmd, args) = c.command();
                self.journal.sent(id, cmd, &args);
                self.history.sent(id, c);
                self.streamed[i].0 = Instant::now();
            }
        }
    }

    /// Rebuild the mixer facts when the store or the effect catalogue changed (not per frame).
    fn build_mixer(&mut self) {
        let now = (self.store.version(), self.catalog.version);
        if now == self.mixer_built || self.store.phase() != Phase::Ready {
            return;
        }
        self.mixer_built = now;
        let version = self.mixer.version + 1;
        self.mixer = crate::mixer_model::build(&self.store.view(), &self.maps, &self.catalog);
        self.mixer.version = version;
    }

    /// A reply that is not the store's: library, peaks, transport.
    fn on_completion(&mut self, c: Completion) {
        if self.surface.on_completion(&c) || self.front.on_completion(&c) {
            return;
        }
        if self.journal.on_completion(&c) || self.arrange.on_completion(&c) {
            return;
        }
        if let Some(conn) = self.session.connection().cloned() {
            if self.files.on_completion(&c, &conn) {
                self.journal.touch();
                return;
            }
            if self.record.on_completion(&c, &conn) {
                self.register_record();
                return;
            }
        }
        if self.render.on_completion(&c) {
            return;
        }
        if self.tools.on_completion(&c) {
            return;
        }
        if self.editors.on_completion(&c, self.session.connection()) {
            return;
        }
        if self.proj.on_completion(&c) {
            return;
        }
        if self.desk.on_completion(&c) {
            self.journal.touch();
            return;
        }
        if let Some(m) = self.audition.on_completion(&c) {
            self.messages.push(m);
            return;
        }
        if self.transport.on_completion(&c) {
            self.own_requests += 1;
            return;
        }
        if self.catalog.on_completion(&c) {
            return;
        }
        if self.library.on_completion(&c) {
            return;
        }
        if self.waves.on_completion(&c, TICK_SCALE as f64) {
            return;
        }
        if let Err(e) = c.result {
            keep(&mut self.log.lock().unwrap().errors, format!("{}: {e}", c.cmd));
        }
    }

    /// Offer the UI a new projection when the store changed (not during a gesture; held while a
    /// resync is being read or an edit waits for an id, at most `MAX_HOLD`).
    fn publish(&mut self, ui: &Project, deferred: usize) {
        let version = (self.store.version(), self.arrange.layout_version);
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
        let view = self.store.view();
        let (mut p, maps) = zene_view::project(&view, next_id);
        self.arrange.apply_layout(&mut p, &view);
        self.maps = maps;
        let remaps: Vec<(u32, u32)> = self.store.take_remaps().into_iter().map(|(l, e)| (l, ui_id(&e))).collect();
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

    #[cfg(test)]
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
    #[cfg(test)]
    pub fn engine_channel(&self, id: TrackId) -> Option<&str> {
        self.maps.channel(id)
    }
    #[cfg(test)]
    pub fn telemetry(&self) -> Telemetry {
        self.tele.lock().unwrap().clone()
    }
    #[cfg(test)]
    /// Requests the telemetry thread sent so far.
    pub fn telemetry_requests(&self) -> u64 {
        self.tele_requests.load(Ordering::Relaxed)
    }
    #[cfg(test)]
    /// The current engine's project has been read and handed to the UI.
    pub fn loaded(&self) -> bool {
        !self.awaiting_load && self.reload.is_none()
    }
    /// A projection is waiting for the UI or edits are unanswered (tests wait on this).
    pub fn busy(&self) -> bool {
        self.in_flight() || self.front.waits_for_a_frame()
    }

    /// Something the engine has not answered yet.
    fn in_flight(&self) -> bool {
        self.update.is_some() || self.reload.is_some() || !self.record.idle() || self.store.overlays_len() > 0 || !self.store.settled() || self.store.reads_in_flight() > 0 || self.store.dirty_len() > 0 || self.history.busy() || !self.files.idle() || self.editors.busy() || self.desk.busy() || self.render.reading() || self.surface.busy() || self.arrange.busy() || self.tools.busy() || self.proj.busy() || self.front.busy()
    }

    fn send_transport(&mut self, kind: Kind) {
        let conn = self.session.connection().cloned();
        self.transport.send(conn.as_ref(), kind);
        self.own_requests += 1;
        self.snap.playing = self.transport.playing();
        self.snap.metronome = self.transport.metronome();
        // A refusal or a message must reach the status line even before the next frame's follow.
        self.messages.extend(self.transport.take_messages());
    }

    /// Recording, once a frame (after the frame's edits): reads, the pass, the takes landing.
    fn pump_record(&mut self, conn: &Connection) {
        let before = self.record.requests;
        let ready = !self.awaiting_load && self.store.phase() == Phase::Ready && self.store.settled();
        self.record.pump(conn, self.transport.playing(), self.store.base(), ready);
        self.register_record();
        self.own_requests += (self.record.requests - before) as u32;
        self.messages.extend(self.record.take_messages());
        // Its notices are status lines, not link notices: the Record panel keeps them in view.
        self.messages.extend(self.record.take_notices());
        for c in std::mem::take(&mut self.record.stale_waves) {
            self.waves.forget(&c);
        }
    }

    /// W19: a turned knob's requests join the UI's history like a fader's: one UI step a turn.
    fn register_knob(&mut self) {
        for (id, cmd, args) in self.desk.take_knob_sent() {
            self.journal.sent(id, cmd, &args);
            let scopes = args["target"].as_str().map(|t| zene_link::store::Scope::Devices(Some(t.to_string()))).into_iter().collect();
            self.history.sent(id, Change::Op { cmd, args, report: false, scopes });
        }
        for (id, step) in self.desk.take_knob_done() {
            self.history.outcome(id, step);
            if !step {
                self.journal.refused(id);
                self.absorbed.extend(self.history.empty_step_of(id));
            }
            self.journal.touch();
        }
    }

    /// The recording link's edits join the UI's history and the journal mirror like any other edit:
    /// a pass is one UI step ("Record Take"), its later requests follow its first.
    fn register_record(&mut self) {
        for s in self.record.take_sent() {
            self.journal.sent(s.id, s.cmd, &s.args);
            match s.parent {
                Some(p) => self.history.followed(p, s.id, s.change),
                None => self.history.sent(s.id, s.change),
            }
        }
        for (id, ok) in self.record.take_outcomes() {
            self.history.outcome(id, ok);
            if !ok {
                self.journal.refused(id);
            }
            self.journal.touch();
        }
    }

    /// One `control.commands_list` a connection: the command surface reads it; the desk's (W3) and the
    /// arrangement's (W2) enumerations are taken from it, in the reply's shape their parsers read.
    fn share_catalog(&mut self) {
        let (desk, arr) = (self.desk.wants_schema(), self.arrange.wants_enums());
        if !desk && !arr {
            return;
        }
        let _ = self.surface.ask(crate::surface::SurfaceAsk::Catalog, |_| false);
        match &self.surface.view.catalog {
            crate::surface::CatalogState::Ready(c) => {
                if desk {
                    self.desk.give_schema(Some(c));
                }
                if arr {
                    self.arrange.give_enums(Some(&c.to_value()));
                }
            }
            crate::surface::CatalogState::Failed(_) => {
                self.desk.give_schema(None);
                self.arrange.give_enums(None);
            }
            _ => {}
        }
    }

    /// The telemetry source in use (`mixer.meters` or `per-strip polling`), once a sample came.
    pub fn telemetry_source(&self) -> &'static str {
        self.tele.lock().unwrap().source
    }
}

#[cfg(test)]
/// What `reconcile` found: one line per field where the engine and the UI model disagree.
pub type Mismatches = Vec<String>;

#[cfg(test)]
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
        compare(ui, &zene_view::project(&truth, ui.next_id).0)
    }
}

#[cfg(test)]
/// Every difference between the UI's model and `truth` (the engine read afresh, projected).
pub fn compare(ui: &Project, truth: &Project) -> Mismatches {
    let mut out = Vec::new();
    if (truth.tempo - ui.tempo.round()).abs() > 1e-3 {
        out.push(format!("tempo: ui {} engine {}", ui.tempo, truth.tempo));
    }
    let lp = |l: Option<LoopRegion>| l.map(|l| (l.enabled, to_engine(l.start), to_engine(l.end)));
    if lp(ui.loop_region) != lp(truth.loop_region) {
        out.push(format!("loop: ui {:?} engine {:?}", ui.loop_region, truth.loop_region));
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
        // An engine that goes on without this window refuses its interface commands again at once.
        self.front.detach();
        // `session` drops after this: an engine this UI started is stopped only if nothing is
        // unsaved (zene_link::session, rule 4); an attached engine is never stopped.
    }
}

impl Engine for ZeneEngine {
    fn send(&mut self, command: EngineCommand) {
        match command {
            EngineCommand::Play => self.send_transport(Kind::Play),
            EngineCommand::Stop => {
                // A recording pass ends here too: its takes are read once the engine has stopped.
                self.record.stop_requested();
                self.send_transport(Kind::Stop)
            }
            EngineCommand::Seek(t) => {
                // A seek is a journal step in the engine (named as a play-head move).
                self.journal.seek_sent();
                self.send_transport(Kind::Seek(to_engine(t)));
                self.snap.position = (to_engine(t) * TICK_SCALE) as f64;
            }
            EngineCommand::Metronome(on) => self.send_transport(Kind::Metronome(on)),
            // Tempo and the loop are part of the project and travel with the sync.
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
        if t.source != self.source_seen && !t.source.is_empty() {
            if !self.source_seen.is_empty() || t.source != "mixer.meters" {
                self.messages.push(telemetry_sentence(t.source));
            }
            self.source_seen = t.source;
        }
        self.transport.on_sample(&t);
        let lp = self.store.view().loop_region;
        self.transport.playhead.set_loop((lp.known && lp.enabled).then_some((lp.start as f64, lp.end as f64)));
        let now_s = self.transport.secs(Instant::now());
        self.snap.position = self.transport.playhead.position(now_s) * TICK_SCALE as f64;
        self.snap.playing = self.transport.playing();
        self.snap.metronome = self.transport.metronome();

        // Held pre-fader peak and the latched clip light, as the engine reports them (Q050-511).
        self.snap.peaks = project
            .tracks
            .iter()
            .filter(|tr| tr.strip)
            .filter_map(|tr| {
                let ch = self.maps.channel(tr.id)?;
                let (_, peak, clipped) = t.held.iter().find(|h| h.0 == ch)?;
                let db = if *peak <= 1e-6 { -120.0 } else { (20.0 * peak.log10()).max(-120.0) };
                Some((tr.id, db, *clipped))
            })
            .collect();
        // Meters: the engine's post-fader RMS per channel, with the simulation's ballistics; once the
        // engine's mixer view options are read (W15), the source, scale, fall and peak hold they name.
        let fall = dt * 0.34;
        let mo = crate::mixer_opts::meter_opts(Some(self.desk.view()));
        let mut meters = Vec::with_capacity(project.tracks.len());
        for tr in &project.tracks {
            let ch = self.maps.channel(tr.id).filter(|_| tr.strip);
            let level = ch.as_ref().and_then(|ch| t.levels.iter().find(|l| l.0 == *ch)).map_or(0.0, |l| l.1);
            if mo.known {
                let pre = ch.as_ref().and_then(|ch| t.held.iter().find(|h| h.0 == *ch)).map_or(0.0, |h| h.1);
                let (now_level, now_hold) = self.meter_state.advance(&mo, tr.id, mo.source(level, pre), dt);
                meters.push((tr.id, now_level, now_hold));
                continue;
            }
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

    fn tempo_rule(&self) -> TempoRule {
        TempoRule::ENGINE
    }

    fn link_detail(&self) -> Option<String> {
        let src = self.telemetry_source();
        (!src.is_empty()).then(|| telemetry_sentence(src))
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

    fn mark(&mut self, ui: &Project) -> u64 {
        if let Some(conn) = self.session.connection().cloned().filter(|_| !self.awaiting_load && self.store.phase() == Phase::Ready) {
            // The step closes: its last value goes now, whatever is in flight.
            self.sync_now(&conn, ui, false);
        }
        self.history.mark()
    }

    fn journal(&mut self, token: u64, redo: bool, label: &str) {
        let commands = if redo || token == 0 { None } else { self.journal.commands_of(token, &self.history) };
        self.history.request_counted(token, redo, label, commands);
    }

    fn name_step(&mut self, token: u64, label: &str) {
        self.history.name(token, label);
    }

    fn file_info(&self) -> Option<crate::project_file::FileInfo> {
        let p = self.session.project();
        Some(crate::project_file::FileInfo {
            file: p.file.clone(),
            // An edit sent and not yet answered is unsaved too (a New pressed in the same frame as
            // an edit must still ask).
            modified: p.modified() || self.store.overlays_len() > 0,
            known: p.known,
            busy: self.files.busy(),
            recovered_from: self.files.recovered_from.clone().map(|o| o.unwrap_or_else(|| PathBuf::from("untitled.mmpz"))),
            read_only: self.files.read_only.clone(),
            missing: self.files.missing.clone(),
        })
    }

    fn file_op(&mut self, op: crate::project_file::FileOp) -> Result<(), String> {
        if self.session.connection().is_none() {
            return Err(format!("The engine is not connected: {}", self.session.status().sentence()));
        }
        self.files.push(op)
    }

    fn recent(&self) -> Vec<crate::project_file::RecentItem> {
        self.files.recent.clone()
    }

    fn history(&self) -> Option<crate::project_file::HistoryInfo> {
        Some(self.journal.info(self.history.newest(), &self.history))
    }

    fn undo_target(&self, redo: bool, own_top: Option<u64>) -> crate::project_file::UndoTarget {
        self.journal.target(redo, own_top, &self.history)
    }

    fn take_history_reset(&mut self) -> bool {
        std::mem::take(&mut self.history_reset)
    }

    fn recovery_offer(&self) -> Option<crate::project_file::RecoveryOffer> {
        self.files.recovery.offer.clone()
    }

    fn take_absorbed(&mut self) -> Vec<u64> {
        std::mem::take(&mut self.absorbed)
    }

    fn owns_overlap(&self) -> bool {
        true
    }

    fn wave(&self, clip: ClipId, buckets: u32) -> Option<Wave> {
        let eid = self.engine_clip(clip)?;
        let c = self.store.base().clip(eid)?;
        let off = self.store.base().clip_states.get(eid).map_or(0, |s| s.offset);
        self.waves.get(eid, (c.start, c.length, off, self.store.base().transport.tempo.round() as i64), buckets)
    }

    fn want_waves(&mut self, wants: &[(ClipId, u32)]) {
        let Some(conn) = self.session.connection().cloned() else { return };
        // W8: the same audio clips are the ones whose transients the arranger draws.
        let shown: Vec<String> = wants.iter().filter_map(|(id, _)| self.store.resolved(*id).or_else(|| self.maps.clip(*id).map(|c| c.0)).map(String::from)).collect();
        self.arrange.set_shown_audio(shown);
        let base = self.store.base();
        let list: Vec<(String, crate::zene_wave::Geometry, u32)> = wants
            .iter()
            .filter_map(|(id, b)| {
                let eid = self.store.resolved(*id).or_else(|| self.maps.clip(*id).map(|c| c.0))?;
                let c = base.clip(eid).filter(|c| c.kind == "audio")?;
                let off = base.clip_states.get(eid).map_or(0, |s| s.offset);
                Some((eid.to_string(), (c.start, c.length, off, base.transport.tempo.round() as i64), *b))
            })
            .collect();
        let before = self.waves.requests;
        self.waves.want(&conn, &list);
        self.own_requests += (self.waves.requests - before) as u32;
    }

    fn wave_failure(&self, clip: ClipId) -> Option<String> {
        self.waves.failed.get(self.engine_clip(clip)?).cloned()
    }

    fn waves_version(&self) -> u64 {
        self.waves.version
    }

    fn real_waves(&self) -> bool {
        true
    }

    fn idle(&self) -> bool {
        self.settled() && !self.front.waits_for_a_frame()
    }

    fn settled(&self) -> bool {
        !self.in_flight() && !self.library.view.loading && self.waves.in_flight() == 0 && self.library.art_pending() == 0 && !self.render.running()
    }

    fn library(&self) -> Option<&crate::library::LibView> {
        Some(&self.library.view)
    }

    fn library_query(&mut self, filter: &crate::library::LibFilter) {
        if let Some(c) = self.session.connection().cloned() {
            self.library.query(&c, filter);
        }
    }

    fn library_more(&mut self) {
        if let Some(c) = self.session.connection().cloned() {
            self.library.more(&c);
        }
    }

    fn library_preview(&mut self, path: Option<&str>) {
        if let Some(c) = self.session.connection().cloned() {
            self.library.preview(&c, path);
        }
    }

    fn library_fail(&mut self, key: &str, why: &str) {
        self.library.fail(key, why);
    }

    fn need_clip_facts(&mut self, clip: ClipId) {
        let Some(eid) = self.engine_clip(clip).map(String::from) else { return };
        let base = self.store.base();
        let known = base.clip_states.get(&eid).is_some_and(|s| s.path.is_some());
        if !known && base.clip(&eid).is_some_and(|c| c.kind == "audio") && self.facts_asked.insert(eid.clone()) {
            self.store.refresh_clip(&eid);
        }
    }

    fn clip_source(&self, clip: ClipId) -> Option<String> {
        let eid = self.engine_clip(clip)?;
        self.store.base().clip_states.get(eid).and_then(|s| s.path.clone())
    }

    fn audition(&mut self, at: Option<(TrackId, i64)>) -> Result<(), String> {
        let conn = self.session.connection().cloned().ok_or("the engine is not connected")?;
        let track = match at {
            Some((t, _)) => Some(self.engine_track(t).filter(|e| !e.starts_with('~')).ok_or("its track is not named by the engine yet")?.to_string()),
            None => None,
        };
        self.own_requests += 1;
        self.audition.send(&conn, track.zip(at.map(|a| to_engine(a.1).max(0))))
    }

    fn auditioning(&self) -> Option<bool> {
        Some(self.audition.on)
    }

    fn intent(&mut self, ui: &Project, intent: &Intent) -> Option<Result<(), String>> {
        Some(self.carry_out(ui, intent))
    }

    fn loading(&self) -> bool {
        self.awaiting_load && self.session.status().is_ready()
    }

    fn exit_check(&mut self) -> ExitCheck {
        self.session.exit_check()
    }

    fn exit(&mut self, choice: ExitChoice) -> Result<ExitOutcome, LinkError> {
        let discard = choice == ExitChoice::Discard;
        let file = self.session.project().file;
        let r = self.session.exit(choice);
        if discard && r.is_ok() {
            // The user threw the unsaved changes away: their recovery copy goes with them.
            self.files.recovery.discarded(file.as_deref());
        }
        self.notices.extend(self.session.take_notices());
        r
    }

    fn stop_if_clean(&mut self) -> Result<ExitOutcome, LinkError> {
        self.session.stop_if_clean()
    }

    fn mixer_view(&self) -> Option<&crate::mixer_model::MixerView> {
        Some(&self.mixer)
    }

    fn clear_clips(&mut self) {
        // Meter state, not an edit: outside the store and the history (no undo step).
        if let Some(c) = self.session.connection() {
            let _ = c.send("mixer.clear_clips", serde_json::json!({}));
            self.own_requests += 1;
        }
    }

    fn recording(&self) -> Option<&crate::record_model::RecordView> {
        Some(&self.record.view)
    }

    fn record_op(&mut self, ui: &Project, op: &crate::record_model::RecordOp) -> Result<String, String> {
        use crate::record_model::RecordOp;
        let conn = self.session.connection().cloned().ok_or("the engine is not connected")?;
        if self.awaiting_load || self.store.phase() != Phase::Ready {
            return Err("the engine's project is still being read".into());
        }
        // What the user changed before goes first, in the order it was made.
        self.sync_now(&conn, ui, false);
        let tid = match op {
            RecordOp::Arm { track, .. } | RecordOp::Monitor { track, .. } => self.engine_track(*track).filter(|e| !e.starts_with('~')).map(String::from),
            _ => None,
        };
        let playing = self.transport.playing();
        let r = self.record.op(&conn, self.store.base(), playing, op, move |_| tid.clone());
        self.register_record();
        self.messages.extend(self.record.take_messages());
        r
    }

    fn reconnect(&mut self) {
        self.session.reconnect();
    }

    fn renderer(&mut self) -> Option<&mut crate::export::Renderer> {
        Some(&mut self.render)
    }

    fn renderer_ref(&self) -> Option<&crate::export::Renderer> {
        Some(&self.render)
    }

    fn plugins(&self) -> Option<&crate::plugins::PluginsView> {
        Some(self.editors.view())
    }

    fn plugin_ask(&mut self, ask: crate::plugins::Ask) -> Result<String, String> {
        self.plugin_ask_impl(ask)
    }

    fn surface(&self) -> Option<&crate::surface::SurfaceView> {
        Some(&self.surface.view)
    }
    fn surface_ask(&mut self, ask: crate::surface::SurfaceAsk) -> Result<u64, String> {
        let m = match &ask {
            crate::surface::SurfaceAsk::Run { cmd, .. } => self.surface.mutating(cmd),
            _ => false,
        };
        self.surface.ask(ask, |_| m)
    }
    fn desk(&self) -> Option<&crate::desk::DeskView> {
        Some(self.desk.view())
    }

    fn proj(&self) -> Option<&crate::proj::ProjView2> {
        Some(self.proj.view())
    }

    fn proj_want(&mut self, reads: &[(String, serde_json::Value)]) {
        self.proj.want(reads);
    }

    fn proj_refresh(&mut self) {
        self.proj.invalidate();
    }

    fn front_take(&mut self) -> Vec<crate::front::Work> {
        self.front.take()
    }

    fn front_reply(&mut self, request: &str, answer: crate::front::Answer) {
        self.front.reply(request, answer);
    }

    fn front_ask(&mut self, ask: crate::front::Ask) -> Result<(), String> {
        self.front.ask(ask)
    }

    fn front_state(&self) -> Option<&crate::front::FrontState> {
        Some(&self.front.state)
    }

    fn desk_want(&mut self, reads: &[(String, serde_json::Value)]) {
        self.desk.want(reads);
    }

    fn desk_act(&mut self, cmd: &str, args: &serde_json::Value, label: &str) -> Result<(), String> {
        if self.session.connection().is_none() {
            return Err("the engine is not connected".into());
        }
        self.desk.act(cmd, args, label)
    }

    fn knob_stream(&mut self, cmd: &'static str, args: serde_json::Value, label: &str, last: bool) -> Result<(), String> {
        let conn = self.session.connection().cloned().ok_or("the engine is not connected")?;
        let sent = self.desk.stream(&conn, cmd, args, label, last);
        self.register_knob();
        sent
    }

    fn knob_end(&mut self) -> Result<(), String> {
        let conn = self.session.connection().cloned().ok_or("the engine is not connected")?;
        let sent = self.desk.end_stream(&conn);
        self.register_knob();
        sent
    }

    fn note_marks(&self, clip: ClipId) -> Option<&std::collections::HashMap<String, zene_link::store::model::NoteMark>> {
        self.store.note_marks(self.engine_clip(clip)?)
    }

    fn tools(&self) -> Option<&crate::tools::ToolsView> {
        Some(&self.tools.view)
    }

    fn tool(&mut self, ask: crate::tools::ToolAsk) -> Result<String, String> {
        self.tool_impl(ask)
    }

    fn restart(&mut self) {
        self.session.restart();
    }

    fn arrange(&self) -> Option<&crate::arrange_model::ArrangeView> {
        Some(&self.arrange.view)
    }

    fn arrange_op(&mut self, ui: &Project, op: &crate::arrange_model::ArrOp) -> Result<(Option<&'static str>, String), String> {
        self.arrange_op_impl(ui, op)
    }

    fn arrange_focus(&mut self, clips: &[ClipId], track: Option<TrackId>, enums: bool) {
        self.arrange_focus_impl(clips, track, enums);
    }

    fn take_arrange_select(&mut self) -> Option<Vec<ClipId>> {
        self.take_arrange_select_impl()
    }

    fn as_any(&mut self) -> &mut dyn std::any::Any {
        self
    }
}

/// What the status says about the telemetry source.
fn telemetry_sentence(source: &str) -> String {
    match source {
        "mixer.meters" => "Meters and play head: one mixer.meters read per frame".to_string(),
        s => format!("Meters and play head: {s} (this engine has no mixer.meters; one request per channel per frame)"),
    }
}

impl ZeneEngine {
    /// An intent as engine edits, sent now after whatever the UI changed before it (so the engine
    /// sees them in the order the user made them).
    fn carry_out(&mut self, ui: &Project, intent: &Intent) -> Result<(), String> {
        let conn = self.session.connection().cloned().ok_or("the engine is not connected")?;
        if self.awaiting_load || self.store.phase() != Phase::Ready {
            return Err("the engine's project is still being read".into());
        }
        self.sync_now(&conn, ui, false);
        let clip = |me: &Self, id: ClipId| -> Result<(String, String), String> {
            let c = ui.clip(id).ok_or(format!("clip {id} is gone"))?;
            let eid = me.engine_clip(id).filter(|e| !e.starts_with('~')).ok_or(format!("\"{}\" is not named by the engine yet; try again in a moment", c.name))?.to_string();
            let tid = me.engine_track(c.track).filter(|e| !e.starts_with('~')).ok_or("its track is not named by the engine yet")?.to_string();
            Ok((eid, tid))
        };
        match intent {
            Intent::Split { parts, at } => {
                for (id, local) in parts {
                    let (eid, track) = clip(self, *id)?;
                    self.send_change(&conn, Change::ClipSplit { local: *local, clip: eid, track, at: to_engine(*at) })?;
                }
            }
            Intent::Duplicate { parts } => {
                for (id, local, start) in parts {
                    let (eid, track) = clip(self, *id)?;
                    self.send_change(&conn, Change::ClipDuplicate { local: *local, clip: eid, track, start: to_engine(*start).max(0) })?;
                }
            }
            Intent::AddContent { item, track, tick, local } => {
                let track = match track {
                    Some(t) => Some(self.engine_track(*t).filter(|e| !e.starts_with('~')).ok_or("that track is not named by the engine yet")?.to_string()),
                    None => None,
                };
                let lane = track.as_deref().and_then(|t| self.store.base().track(t)).map(|t| zene_view::track_kind(&t.kind));
                if let Err(e) = item.accepts(lane) {
                    self.library.fail(&item.key, &e);
                    return Err(e);
                }
                let c = match (item.kind, &item.path, &item.plugin) {
                    (crate::library::LibKind::Instrument, _, Some(p)) => Change::TrackAdd { local: *local, kind: "instrument".into(), name: item.name.clone(), instrument: Some(p.clone()) },
                    (crate::library::LibKind::Preset, Some(path), _) => Change::PresetLoad { local: *local, path: path.clone(), name: item.name.clone() },
                    (crate::library::LibKind::Audio | crate::library::LibKind::Midi, Some(path), _) => {
                        Change::ClipImport { local: *local, track, start: to_engine(*tick).max(0), path: path.clone(), kind: if item.kind == crate::library::LibKind::Audio { "audio".into() } else { "midi".into() } }
                    }
                    _ => return Err(format!("{} has nothing the engine can load", item.name)),
                };
                let id = self.send_change(&conn, c)?;
                self.library.adding(id, &item.key);
            }
            Intent::Mixer(m) => {
                let c = self.mixer_change(m)?;
                self.send_change(&conn, c)?;
            }
        }
        Ok(())
    }
}

impl ZeneEngine {
    /// A mixer intent as the store edit that carries it out (Q050-511).
    fn mixer_change(&self, m: &crate::mixer_model::MixerIntent) -> Result<Change, String> {
        use crate::mixer_model::MixerIntent as M;
        let named = |id: TrackId| self.engine_track(id).filter(|e| !e.starts_with('~')).map(String::from).ok_or("that track is not named by the engine yet; try again in a moment".to_string());
        let not_local = |id: &str, what: &str| if id.starts_with('~') { Err(format!("{what} is not named by the engine yet; try again in a moment")) } else { Ok(()) };
        Ok(match m {
            M::OwnChannel { track, local } => Change::OwnChannel { local: *local, track: named(*track)? },
            M::AddChannel { local } => Change::ChannelAdd { local: *local },
            M::RemoveChannel { channel } => {
                not_local(channel, "that channel")?;
                if self.store.base().channel(channel).is_some_and(|c| c.is_master) {
                    return Err("the master channel cannot be removed".into());
                }
                Change::ChannelRemove { channel: channel.clone() }
            }
            M::RouteTrack { track, channel } => {
                not_local(channel, "that channel")?;
                Change::TrackChannel { track: named(*track)?, channel: channel.clone() }
            }
            M::Insert { target, device, name, local } => {
                not_local(target, "that track or channel")?;
                Change::PluginLoad { local: *local, target: target.clone(), device: device.clone(), name: name.clone() }
            }
            M::Remove { target, plugin } => {
                not_local(plugin, "that effect")?;
                Change::PluginUnload { target: target.clone(), plugin: plugin.clone() }
            }
            M::Bypass { target, plugin, bypass } => {
                not_local(plugin, "that effect")?;
                Change::PluginBypass { target: target.clone(), plugin: plugin.clone(), bypass: *bypass }
            }
            M::Move { target, plugin, position } => {
                not_local(plugin, "that effect")?;
                Change::PluginMove { target: target.clone(), plugin: plugin.clone(), position: *position }
            }
            M::Param { target, plugin, index, value } => {
                not_local(plugin, "that effect")?;
                Change::ParamSet { target: target.clone(), plugin: plugin.clone(), index: *index, value: *value }
            }
        })
    }
}
