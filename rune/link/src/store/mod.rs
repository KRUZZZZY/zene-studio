//! The engine's project, kept current for a front end without ever blocking it (Q050-507).
//!
//! **The engine is the model.** [`ProjectStore`] holds the project in the engine's own terms
//! (engine ids, 48 ticks a beat, linear gain: [`model`]); a front end converts at its view edge.
//! Selection is not here: the engine has no selection without its Qt window, so it is UI state.
//!
//! **One store, three writers, one ordering rule.**
//! 1. *Snapshot and rereads.* [`ProjectStore::pump`] sends reads for the dirty parts of the store
//!    (its [`Scope`]s: project, transport, the loop, tracks, mixer, the clips of one track, the notes of one
//!    clip) without waiting, at most `max_reads_in_flight` at a time; a dirty set coalesces any
//!    number of reasons to reread one scope into one read. Each batch of reads is preceded by
//!    `events.get_state`, whose `seq` is a floor of what the reads cover: an event at or below the
//!    floor of a read that already landed for its scope changes nothing (no stale re-apply, no
//!    redundant reread).
//! 2. *Command replies.* An edit ([`Change`]) is sent at once and shown as an overlay over the
//!    engine's state, keyed by its request id. Its reply confirms it (with the engine's ids and
//!    normalised values) or reverts it (a refusal: the overlay goes, the scope is reread, a notice
//!    says why). A confirmed overlay stays until the engine's state is known to include it: its own
//!    echo event for an absolute set, or a reread of its scope SENT AFTER the reply arrived
//!    (requests on one connection run in order, so such a read sees the edit). A reread that
//!    started before an edit can land after it; the overlay is still on top, so it cannot hide the
//!    edit, and it only retires overlays confirmed before it was sent.
//! 3. *Events.* `project_changed` events (seq strictly increasing) either set one field whose value
//!    their arguments state completely, or mark scopes dirty ([`events::classify`]). A duplicate or
//!    older seq is dropped; a gap, an `events_overflow`, a different engine session, a reconnect or
//!    a restart means events were missed: full resync.
//!
//! A full resync rereads everything (tracks, then each track's clips, then each MIDI clip's notes)
//! as a batch; [`ProjectStore::settled`] is false until it is done, so a front end can hold its
//! view for the moment instead of showing a half-read project.
//!
//! **Bounded.** Reads in flight are capped, the dirty set holds each scope once, overlays are capped
//! (`send` answers `Backpressure` past `max_edits_in_flight`: the caller keeps the edit and offers
//! it again next frame), events are processed as they come and kept nowhere.

/// Edit round trips kept for `take_acks` before the oldest are dropped.
const MAX_ACKS_KEPT: usize = 4096;

pub mod change;
pub mod events;
pub mod model;
pub mod report;

use std::collections::{BTreeSet, HashMap, VecDeque};
use std::time::{Duration, Instant};

use serde_json::{Value, json};

use crate::conn::{Completion, Connection};
use crate::error::LinkError;
use crate::session::{ReadyKind, Session, Subscription};
pub use change::{Change, NoteData, NoteEdit};
use events::{Effect, classify};
use model::*;

/// A part of the store that one read refreshes.
#[derive(Clone, Debug, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub enum Scope {
    Project,
    Transport,
    /// The arrangement loop (`transport.loop_get`).
    Loop,
    Tracks,
    Mixer,
    Clips(String),
    Notes(String),
    /// Every clip's mute, gain, offset and source (`arrangement.get_state`, one read).
    ClipStates,
    /// One clip's (`clip.get_state`): a clip a report created that the store could not describe.
    ClipState(String),
    /// Device chains (`dsp.get_state`): one target's (`Some`), or every target with a device.
    Devices(Option<String>),
}

impl Scope {
    fn request(&self) -> (&'static str, Value) {
        match self {
            Scope::Project => ("project.get_state", json!({})),
            Scope::Transport => ("transport.get_state", json!({})),
            Scope::Loop => ("transport.loop_get", json!({})),
            Scope::Tracks => ("track.overview", json!({})),
            Scope::Mixer => ("mixer.get_state", json!({})),
            Scope::Clips(t) => ("clip.list", json!({"track": t, "limit": CLIP_LIST_LIMIT})),
            Scope::Notes(c) => ("note.list", json!({"clip": c})),
            Scope::ClipStates => ("arrangement.get_state", json!({})),
            Scope::ClipState(c) => ("clip.get_state", json!({"clip": c})),
            Scope::Devices(Some(t)) => ("dsp.get_state", json!({"target": t})),
            Scope::Devices(None) => ("dsp.get_state", json!({})),
        }
    }
}

#[derive(Clone, Debug)]
pub struct StoreOptions {
    /// Reads in flight in steady state.
    pub max_reads_in_flight: usize,
    /// ... and while a full resync or the first snapshot is being read.
    pub max_reads_in_flight_resync: usize,
    pub max_edits_in_flight: usize,
    /// A confirmed edit whose echo or covering reread has not come by then gets its scopes reread.
    pub confirm_timeout: Duration,
}

impl Default for StoreOptions {
    fn default() -> Self {
        StoreOptions { max_reads_in_flight: 8, max_reads_in_flight_resync: 32, max_edits_in_flight: 256, confirm_timeout: Duration::from_secs(2) }
    }
}

#[derive(Clone, Debug, PartialEq)]
enum OverlayState {
    Pending,
    /// `mark`: the connection's next request id when the reply arrived; reads with an id at least
    /// this large were sent after it and see the edit.
    Confirmed { mark: u64, at: Instant },
}

#[derive(Clone, Debug)]
struct Overlay {
    id: u64,
    change: Change,
    state: OverlayState,
    reply: Option<Value>,
    echoed: bool,
    /// Its event came first and its `changes` report was applied from the event.
    applied_by_event: bool,
}

#[derive(Clone, Debug)]
struct Read {
    scope: Scope,
    probe: Option<u64>,
    /// The `events.get_state` seq answered just before this read ran.
    floor: Option<i64>,
    /// Part of a full resync: its children (clips of every track, notes of every clip) follow.
    resync: bool,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Phase {
    /// Nothing read yet (no engine, or before the first snapshot started).
    Empty,
    /// The first snapshot is being read.
    Loading,
    Ready,
}

/// Counters for the measurements and the tests.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct StoreStats {
    pub reads_sent: u64,
    pub probes_sent: u64,
    pub edits_sent: u64,
    pub follow_ups_sent: u64,
    pub events_seen: u64,
    pub events_applied: u64,
    pub events_dirtied: u64,
    pub events_duplicate: u64,
    pub events_covered: u64,
    pub events_ignored: u64,
    pub echoes_matched: u64,
    pub gaps: u64,
    pub full_resyncs: u64,
    pub malformed_events: u64,
    pub malformed_replies: u64,
    pub read_errors: u64,
    pub edit_errors: u64,
    pub overlays_retired_by_read: u64,
    pub overlays_retired_by_echo: u64,
    pub confirm_timeouts: u64,
    pub reads_rechecked: u64,
    pub peak_reads_in_flight: usize,
    pub peak_dirty: usize,
    pub peak_overlays: usize,
    pub backpressure: u64,
    /// `clip.list` replies as long as the engine's maximum page: there may be more clips.
    pub truncated_reads: u64,
    /// Structural edits (own replies and other clients' events) applied from the engine's
    /// `changes` report alone.
    pub structural_from_changes: u64,
    /// Structural edits whose report was missing or cut, so their tracks were reread.
    pub structural_rereads: u64,
    /// `clip.list` reads sent (every reason: snapshot, resync, fallback).
    pub clip_list_reads: u64,
    /// `clip.get_state` and `arrangement.get_state` reads sent.
    pub clip_state_reads: u64,
    /// Events of the front end's own structural edits whose report the reply had already applied.
    pub echoes_skipped: u64,
    /// Redos the engine answered `redone` while changing nothing it was expected to change.
    pub empty_redos: u64,
    /// Own note edits applied from their reply (no `note.list` reread).
    pub notes_from_reply: u64,
    /// Own `note.edit`s the engine answered `edited: 0` (nothing changed after rounding: no event, no undo step).
    pub note_noops: u64,
}

pub struct ProjectStore {
    opts: StoreOptions,
    base: EProject,
    overlays: Vec<Overlay>,
    dirty: BTreeSet<Scope>,
    reads: HashMap<u64, Read>,
    probes: BTreeSet<u64>,
    /// Per scope: every event at or below this seq is included in what the store holds.
    covered: HashMap<Scope, i64>,
    /// Per scope: the newest event applied directly (a read whose floor is below it may predate it).
    applied: HashMap<Scope, i64>,
    /// By clip: see [`Store::note_marks`].
    marks: HashMap<String, HashMap<String, NoteMark>>,
    last_seq: Option<i64>,
    session: Option<String>,
    subscription: u64,
    dropped_seen: u64,
    phase: Phase,
    resyncing: bool,
    resync_started: Option<Instant>,
    /// A resync whose children (clips, notes) must all be reread.
    resync_children: bool,
    /// (the request that asked for it, the edit).
    follow_ups: VecDeque<(u64, Change)>,
    /// Follow-ups sent since the caller last asked: (parent request, request, edit).
    followed: Vec<(u64, u64, Change)>,
    /// Replies to undo and redo since the caller last asked: (request, the reply).
    journal_results: Vec<(u64, Result<Value, String>)>,
    /// Replies to `Change::Op` edits without a report (W2, W4), for the front end that reads them.
    command_replies: Vec<(u64, Value)>,
    resolved: HashMap<u32, String>,
    remaps: Vec<(u32, String)>,
    notices: Vec<String>,
    version: u64,
    started: Option<Instant>,
    first_ready: Option<Duration>,
    resync_times: Vec<Duration>,
    /// The session generation this store last followed (`drive`).
    generation: u64,
    /// Tracks a structural report created: all their clips are already in the base, so the
    /// track-list reread that names them does not reread their clips.
    known_new_tracks: std::collections::HashSet<String>,
    /// Round trip of each answered edit, newest last (bounded), for the caller's measurements.
    acks: VecDeque<(&'static str, Duration)>,
    /// Own structural edits applied from their reply, oldest first: (command, key). Their events
    /// carry the same report and are skipped (a late event must not put back older state).
    own_reports: VecDeque<(&'static str, String)>,
    /// Outcome of each answered edit by request id (true: accepted), for the caller's history.
    outcomes: VecDeque<(u64, Option<String>)>,
    pub stats: StoreStats,
}

/// The outcome of an accepted edit that changed nothing (a `note.edit` answered `edited: 0`): not
/// in the engine's journal.
pub const NOOP_OUTCOME: &str = "accepted, changed nothing (no undo step)";

/// Own reports remembered for echo matching, and outcomes kept for the caller.
const MAX_OWN_REPORTS: usize = 1024;
const MAX_OUTCOMES: usize = 4096;

impl Default for ProjectStore {
    fn default() -> Self {
        ProjectStore::new(StoreOptions::default())
    }
}

impl ProjectStore {
    pub fn new(opts: StoreOptions) -> ProjectStore {
        ProjectStore {
            opts,
            base: EProject::default(),
            overlays: Vec::new(),
            dirty: BTreeSet::new(),
            reads: HashMap::new(),
            probes: BTreeSet::new(),
            covered: HashMap::new(),
            applied: HashMap::new(),
            marks: HashMap::new(),
            last_seq: None,
            session: None,
            subscription: 0,
            dropped_seen: 0,
            phase: Phase::Empty,
            resyncing: false,
            resync_started: None,
            resync_children: false,
            follow_ups: VecDeque::new(),
            followed: Vec::new(),
            journal_results: Vec::new(),
            command_replies: Vec::new(),
            resolved: HashMap::new(),
            remaps: Vec::new(),
            notices: Vec::new(),
            version: 0,
            started: None,
            first_ready: None,
            resync_times: Vec::new(),
            generation: 0,
            known_new_tracks: Default::default(),
            acks: VecDeque::new(),
            own_reports: VecDeque::new(),
            outcomes: VecDeque::new(),
            stats: StoreStats::default(),
        }
    }

    // ---- lifecycle --------------------------------------------------------------------------

    /// Forget everything and read the engine's project afresh (a first Ready, or a new engine
    /// process after a restart). Ids the front end created are forgotten with it.
    pub fn start_snapshot(&mut self) {
        let stats = std::mem::take(&mut self.stats);
        let times = std::mem::take(&mut self.resync_times);
        let generation = self.generation;
        *self = ProjectStore::new(self.opts.clone());
        self.stats = stats;
        self.resync_times = times;
        self.generation = generation;
        self.phase = Phase::Loading;
        self.started = Some(Instant::now());
        self.full_resync("snapshot");
        self.stats.full_resyncs -= 1; // the first snapshot is not a resync
    }

    /// The same engine on a new connection: requests in flight on the old one are gone (their
    /// edits may or may not have run), events may have been missed. Overlays of unanswered edits
    /// are dropped (the reread shows what the engine did) and everything is reread.
    pub fn reconnected(&mut self) {
        let lost = self.overlays.iter().filter(|o| o.state == OverlayState::Pending).count();
        if lost > 0 {
            self.notices.push(format!("The connection to the engine dropped with {lost} edit(s) unanswered; the project was read again to show what the engine kept."));
        }
        self.overlays.clear();
        self.reads.clear();
        self.probes.clear();
        self.follow_ups.clear();
        self.own_reports.clear();
        self.covered.clear();
        self.applied.clear();
        self.last_seq = None;
        self.session = None;
        self.subscription = 0;
        self.dropped_seen = 0;
        self.full_resync("reconnect");
    }

    /// Mark everything for a reread, as one batch.
    pub fn full_resync(&mut self, why: &str) {
        self.stats.full_resyncs += 1;
        let _ = why;
        for s in [Scope::Project, Scope::Transport, Scope::Loop, Scope::Tracks, Scope::Mixer, Scope::ClipStates, Scope::Devices(None)] {
            self.dirty.insert(s);
        }
        self.covered.clear();
        self.resync_children = true;
        if !self.resyncing {
            self.resyncing = true;
            self.resync_started = Some(Instant::now());
        }
    }

    // ---- what the front end reads -----------------------------------------------------------

    pub fn phase(&self) -> Phase {
        self.phase
    }
    /// No full resync or snapshot is being read.
    pub fn settled(&self) -> bool {
        !self.resyncing
    }
    /// Increases whenever what [`view`](Self::view) returns may have changed.
    pub fn version(&self) -> u64 {
        self.version
    }
    /// The engine's project as last read, without edits in flight.
    pub fn base(&self) -> &EProject {
        &self.base
    }
    /// W18: the lyric, slide and mute of a clip's notes, as its last `note.list` said (only notes that have one).
    pub fn note_marks(&self, clip: &str) -> Option<&HashMap<String, NoteMark>> {
        self.marks.get(clip)
    }
    /// The engine's project with every edit in flight or awaiting confirmation shown on top.
    pub fn view(&self) -> EProject {
        let mut v = self.base.clone();
        for o in &self.overlays {
            o.change.apply(&mut v, o.reply.as_ref());
        }
        v
    }
    /// The engine id of an object this front end created, once the engine named it.
    pub fn resolved(&self, local: u32) -> Option<&str> {
        self.resolved.get(&local).map(String::as_str)
    }
    /// (local number, engine id) for objects named since the last call.
    pub fn take_remaps(&mut self) -> Vec<(u32, String)> {
        std::mem::take(&mut self.remaps)
    }
    /// Sentences for the user (a refused edit, edits lost with a connection).
    pub fn take_notices(&mut self) -> Vec<String> {
        std::mem::take(&mut self.notices)
    }
    pub fn reads_in_flight(&self) -> usize {
        self.reads.len()
    }
    pub fn dirty_len(&self) -> usize {
        self.dirty.len()
    }
    pub fn overlays_len(&self) -> usize {
        self.overlays.len()
    }
    /// Whether an edit `f` picks is sent and not yet answered (the front end streams a fader with
    /// at most one request in flight per control, Q050-511).
    pub fn pending(&self, f: impl Fn(&Change) -> bool) -> bool {
        self.overlays.iter().any(|o| o.state == OverlayState::Pending && f(&o.change))
    }
    /// Edits sent and not yet answered.
    pub fn edits_pending(&self) -> usize {
        self.overlays.iter().filter(|o| o.state == OverlayState::Pending).count()
    }
    pub fn last_seq(&self) -> Option<i64> {
        self.last_seq
    }
    /// From the first snapshot's start until it was all read.
    pub fn time_to_first_model(&self) -> Option<Duration> {
        self.first_ready
    }
    /// Round trips of edits answered since the last call: (command, time from send to reply).
    pub fn take_acks(&mut self) -> Vec<(&'static str, Duration)> {
        self.acks.drain(..).collect()
    }
    /// How long each full resync took.
    pub fn resync_times(&self) -> &[Duration] {
        &self.resync_times
    }
    /// Follow-up edits sent since the last call: (the request that asked for it, its request, the edit).
    pub fn take_followed(&mut self) -> Vec<(u64, u64, Change)> {
        std::mem::take(&mut self.followed)
    }
    /// Replies to undo and redo since the last call: (request id, the reply or the error).
    pub fn take_journal_results(&mut self) -> Vec<(u64, Result<Value, String>)> {
        std::mem::take(&mut self.journal_results)
    }
    /// (request id, reply) of `Change::Op` edits without a report answered since the last call (bounded).
    pub fn take_command_replies(&mut self) -> Vec<(u64, Value)> {
        std::mem::take(&mut self.command_replies)
    }
    /// Read one clip's full state (`clip.get_state`: its file, offset, mute) at the next pump.
    pub fn refresh_clip(&mut self, clip: &str) {
        if self.base.clip(clip).is_some() {
            self.dirty.insert(Scope::ClipState(clip.to_string()));
        }
    }
    /// Read one target's devices and instrument (`dsp.get_state {target}`) at the next pump: a
    /// plug-in's own editor changes parameters without any event (Q050-515), so the front end asks.
    /// Coalesced with any other reread of that target.
    pub fn refresh_devices(&mut self, target: &str) {
        self.dirty.insert(Scope::Devices(Some(target.to_string())));
    }
    /// A command this store did not send (a front end's generic command form, W1) was accepted: reread
    /// what it may have changed, by the same table the `project_changed` events use (a command the
    /// table does not know means a full resync; a group whose state the store does not hold, nothing).
    /// Its event, when one comes, is followed as any event is; this covers commands that emit none.
    pub fn reconcile_command(&mut self, cmd: &str, args: &Value) {
        let ev = json!({"kind": "edit", "source": "command", "command": cmd, "args": args});
        match classify(&ev, &self.base) {
            Effect::Ignore => {}
            Effect::Dirty(scopes) => self.dirty.extend(scopes),
            Effect::Set(f) => {
                self.dirty.insert(f.scope());
            }
            Effect::Full(why) | Effect::Changes { cmd: why, .. } => self.full_resync(&why),
        }
    }
    /// (request id, `None` if accepted, else the engine's reason) of edits answered since the last call.
    /// An accepted edit that changed nothing (no engine undo step) reads [`NOOP_OUTCOME`].
    pub fn take_outcomes(&mut self) -> Vec<(u64, Option<String>)> {
        self.outcomes.drain(..).collect()
    }

    // ---- edits ------------------------------------------------------------------------------

    /// Send an edit now and show it at once. `Backpressure` when too many are unconfirmed: keep
    /// the edit and offer it again later.
    pub fn send(&mut self, conn: &Connection, change: Change) -> Result<u64, LinkError> {
        if self.overlays.len() >= self.opts.max_edits_in_flight {
            self.stats.backpressure += 1;
            return Err(LinkError::Backpressure(self.overlays.len()));
        }
        let (cmd, args) = change.command();
        let id = conn.send(cmd, args)?;
        self.overlays.push(Overlay { id, change, state: OverlayState::Pending, reply: None, echoed: false, applied_by_event: false });
        self.stats.edits_sent += 1;
        self.stats.peak_overlays = self.stats.peak_overlays.max(self.overlays.len());
        self.version += 1;
        Ok(id)
    }

    // ---- driving ----------------------------------------------------------------------------

    /// Once per frame (and freely in between): follow-up edits, overdue confirmations, then reads
    /// for dirty scopes up to the in-flight cap. Never waits.
    pub fn pump(&mut self, conn: &Connection) {
        while let Some((parent, c)) = self.follow_ups.pop_front() {
            match self.send(conn, c.clone()) {
                Ok(id) => {
                    self.stats.follow_ups_sent += 1;
                    self.followed.push((parent, id, c));
                }
                Err(_) => {
                    self.follow_ups.push_front((parent, c));
                    break;
                }
            }
        }
        let timeout = self.opts.confirm_timeout;
        for o in self.overlays.iter_mut() {
            if let OverlayState::Confirmed { at, .. } = &mut o.state {
                if at.elapsed() >= timeout {
                    *at = Instant::now();
                    self.stats.confirm_timeouts += 1;
                    for s in o.change.scopes() {
                        self.dirty.insert(s);
                    }
                }
            }
        }
        self.stats.peak_dirty = self.stats.peak_dirty.max(self.dirty.len());
        let cap = if self.resyncing { self.opts.max_reads_in_flight_resync } else { self.opts.max_reads_in_flight };
        if self.dirty.is_empty() || self.reads.len() >= cap {
            self.check_settled();
            return;
        }
        let probe = conn.send("events.get_state", json!({})).ok();
        if let Some(p) = probe {
            self.probes.insert(p);
            self.stats.probes_sent += 1;
        }
        while self.reads.len() < cap {
            let Some(scope) = self.dirty.pop_first() else { break };
            let (cmd, args) = scope.request();
            match conn.send(cmd, args) {
                Ok(id) => {
                    match scope {
                        Scope::Clips(_) => self.stats.clip_list_reads += 1,
                        Scope::ClipStates | Scope::ClipState(_) => self.stats.clip_state_reads += 1,
                        _ => {}
                    }
                    self.reads.insert(id, Read { scope, probe, floor: None, resync: self.resyncing && self.resync_children });
                    self.stats.reads_sent += 1;
                }
                Err(_) => {
                    self.dirty.insert(scope);
                    break;
                }
            }
        }
        self.stats.peak_reads_in_flight = self.stats.peak_reads_in_flight.max(self.reads.len());
    }

    fn check_settled(&mut self) {
        if self.resyncing && self.dirty.is_empty() && self.reads.is_empty() {
            self.resyncing = false;
            self.resync_children = false;
            let took = self.resync_started.take().map(|t| t.elapsed()).unwrap_or_default();
            if self.phase == Phase::Loading {
                self.phase = Phase::Ready;
                self.first_ready = self.started.map(|t| t.elapsed());
            } else {
                self.resync_times.push(took);
            }
            self.version += 1;
        }
    }

    /// Offer a completion from the connection's queue; true if it was the store's.
    /// `next_id` is the connection's [`Connection::next_id`] now.
    pub fn on_completion(&mut self, c: &Completion, next_id: u64) -> bool {
        if self.probes.remove(&c.id) {
            let seq = c.result.as_ref().ok().and_then(|v| v["seq"].as_i64());
            for r in self.reads.values_mut().filter(|r| r.probe == Some(c.id)) {
                r.floor = seq;
            }
            return true;
        }
        if let Some(r) = self.reads.remove(&c.id) {
            self.on_read(c.id, r, &c.result);
            self.check_settled();
            return true;
        }
        if let Some(i) = self.overlays.iter().position(|o| o.id == c.id) {
            let (cmd, _) = self.overlays[i].change.command();
            if self.acks.len() >= MAX_ACKS_KEPT {
                self.acks.pop_front();
            }
            self.acks.push_back((cmd, c.elapsed));
            self.on_reply(i, c.id, &c.result, next_id);
            return true;
        }
        false
    }

    fn on_read(&mut self, id: u64, r: Read, result: &Result<Value, LinkError>) {
        let v = match result {
            Ok(v) => v,
            Err(LinkError::Disconnected(_)) => return, // the reconnect rereads everything
            Err(e) => {
                // A refused read (a track type clip.list does not serve, say): keep what we had.
                self.stats.read_errors += 1;
                let _ = e;
                return;
            }
        };
        // A read that ran before an event this store already applied directly would put older
        // state back: discard it and read again.
        if let Some(floor) = r.floor {
            if self.applied.get(&r.scope).is_some_and(|a| *a > floor) {
                self.stats.reads_rechecked += 1;
                self.dirty.insert(r.scope.clone());
                return;
            }
        }
        let applied = match &r.scope {
            Scope::Project => {
                self.base.file = parse_file(v);
                Ok(())
            }
            Scope::Transport => parse_transport(v).map(|t| self.base.transport = t),
            Scope::Loop => parse_loop(v).map(|l| self.base.loop_region = l),
            Scope::Tracks => parse_tracks(v).map(|tracks| {
                let new = self.base.set_tracks(tracks);
                let children: Vec<String> = if r.resync { self.base.tracks.iter().map(|t| t.id.clone()).collect() } else { new.into_iter().filter(|t| !self.known_new_tracks.remove(t)).collect() };
                for t in children {
                    self.dirty.insert(Scope::Clips(t));
                }
                // W9: an instrument track whose instrument the store has not read (a track added
                // after the first `dsp.get_state`, or its instrument replaced; the track list names
                // the instrument by its display name): read its chain.
                if self.base.chains_known {
                    let unread: Vec<String> = self.base.tracks.iter().filter(|t| t.kind == "instrument" && !t.instrument.is_empty() && self.base.instruments.get(&t.id).is_none_or(|d| d.plugin != t.instrument && d.name != t.instrument)).map(|t| t.id.clone()).collect();
                    for t in unread {
                        self.dirty.insert(Scope::Devices(Some(t)));
                    }
                }
            }),
            Scope::Mixer => parse_channels(v).map(|c| self.base.channels = c),
            Scope::Clips(t) => parse_clips(t, v).map(|clips| {
                if clips.len() as i64 >= CLIP_LIST_LIMIT {
                    self.stats.truncated_reads += 1;
                }
                let t = t.clone();
                if self.base.track(&t).is_none() {
                    return; // the track went while the read was in flight
                }
                let new = self.base.set_clips_of(&t, clips);
                let midi: Vec<String> = self.base.clips_of(&t).filter(|c| c.kind == "midi").filter(|c| r.resync || new.contains(&c.id)).map(|c| c.id.clone()).collect();
                for c in midi {
                    self.dirty.insert(Scope::Notes(c));
                }
            }),
            Scope::Notes(c) => parse_notes(v).map(|notes| {
                if self.base.clip(c).is_some() {
                    self.marks.insert(c.clone(), parse_marks(v));
                    self.base.notes.insert(c.clone(), notes);
                }
            }),
            // The engine's arrangement.get_state entries carry mute and gain but not every clip's
            // offset or file (measured): what an entry leaves out keeps what the store knew.
            Scope::ClipStates => parse_clip_states(v).map(|list| {
                let raw: Vec<&Value> = v["clips"].as_array().map(|a| a.iter().collect()).unwrap_or_default();
                for (id, st) in list {
                    if self.base.clip(&id).is_none() {
                        continue;
                    }
                    let entry = raw.iter().find(|e| e["id"].as_str().or(e["clip"].as_str()) == Some(id.as_str()));
                    let has = |k: &str| entry.is_some_and(|e| e.get(k).is_some());
                    let e = self.base.clip_states.entry(id.clone()).or_default();
                    e.muted = st.muted;
                    e.gain_db = st.gain_db;
                    if has("offset") {
                        e.offset = st.offset;
                    }
                    if has("path") {
                        e.path = st.path;
                    }
                    if let (Some(n), Some(c)) = (entry.and_then(|e| e["name"].as_str()), self.base.clips.iter_mut().find(|c| c.id == id)) {
                        c.name = n.to_string();
                    }
                }
            }),
            Scope::Devices(target) => parse_chains(v).map(|chains| {
                if target.is_none() {
                    // Every target that carries a device; the others have none.
                    self.base.chains.clear();
                    self.base.instruments.clear();
                    self.base.chains_known = true;
                }
                // The instruments of the chains the reply covers (Q050-515).
                for (t, inst) in parse_instruments(v) {
                    match inst {
                        Some(d) => self.base.instruments.insert(t, d),
                        None => self.base.instruments.remove(&t),
                    };
                }
                if let Some(t) = target {
                    self.base.chains.remove(t);
                }
                for (t, devices) in chains {
                    self.base.chains.insert(t, devices);
                }
            }),
            Scope::ClipState(c) => match parse_clip_state(v) {
                Some((id, st)) if &id == c => {
                    if let Some(clip) = self.base.clip_mut(&id) {
                        // The facts clip.list also has: the name and kind (a clip a report created).
                        if let Some(n) = v["name"].as_str() { clip.name = n.to_string(); }
                        if let Some(k) = v["kind"].as_str() { clip.kind = k.to_string(); }
                        self.base.clip_states.insert(id, st);
                    }
                    Ok(())
                }
                _ => Err(format!("clip.get_state: not the clip asked for: {v}")),
            },
        };
        if applied.is_err() {
            self.stats.malformed_replies += 1;
            return;
        }
        if let Some(floor) = r.floor {
            let e = self.covered.entry(r.scope.clone()).or_insert(floor);
            *e = (*e).max(floor);
        }
        let before = self.overlays.len();
        self.overlays.retain(|o| match o.state {
            OverlayState::Confirmed { mark, .. } => !(id >= mark && o.change.scopes().contains(&r.scope)),
            OverlayState::Pending => true,
        });
        self.stats.overlays_retired_by_read += (before - self.overlays.len()) as u64;
        self.version += 1;
    }

    fn on_reply(&mut self, i: usize, id: u64, result: &Result<Value, LinkError>, next_id: u64) {
        self.version += 1;
        if self.outcomes.len() >= MAX_OUTCOMES {
            self.outcomes.pop_front();
        }
        self.outcomes.push_back((id, result.as_ref().err().map(|e| e.to_string())));
        match result {
            Ok(v) => {
                let created = self.overlays[i].change.created(v);
                for (local, eid) in created {
                    self.resolved.insert(local, eid.clone());
                    self.remaps.push((local, eid));
                }
                let follow = self.overlays[i].change.follow_ups(v);
                self.follow_ups.extend(follow.into_iter().map(|c| (id, c)));
                if matches!(self.overlays[i].change, Change::Undo { .. } | Change::Redo { .. }) {
                    self.journal_results.push((id, Ok(v.clone())));
                }
                if self.overlays[i].change.is_note() {
                    self.note_reply(i, id, v);
                    return;
                }
                if self.overlays[i].change.structural() {
                    if self.structural_reply(i, v) {
                        return;
                    }
                    // No report (an engine before Q050-520): its scopes are reread below.
                    self.stats.structural_rereads += 1;
                }
                if let Change::Op { scopes, report: false, .. } = &self.overlays[i].change {
                    // The engine computed the result: read what it touched now (W2, W4).
                    self.dirty.extend(scopes.iter().cloned());
                    if self.command_replies.len() < MAX_OUTCOMES {
                        self.command_replies.push((id, v.clone()));
                    }
                }
                let o = &mut self.overlays[i];
                o.reply = Some(v.clone());
                o.state = OverlayState::Confirmed { mark: next_id, at: Instant::now() };
                if o.change.scopes().is_empty() {
                    // Answered with the applied value: what the engine accepted is all anyone needs.
                    let o = self.overlays.remove(i);
                    o.change.apply(&mut self.base, o.reply.as_ref());
                    self.after_journal(&o.change, v, None);
                } else if o.echoed && o.change.echo().is_some() {
                    // Its echo already put it into the base; a newer event may have changed the
                    // field since, so the late reply must not apply it again.
                    self.overlays.remove(i);
                    self.stats.overlays_retired_by_echo += 1;
                }
            }
            Err(e) => {
                let o = self.overlays.remove(i);
                if matches!(o.change, Change::Undo { .. } | Change::Redo { .. }) {
                    self.journal_results.push((id, Err(e.to_string())));
                }
                for s in o.change.scopes() {
                    self.dirty.insert(s);
                }
                if !matches!(e, LinkError::Disconnected(_)) {
                    self.stats.edit_errors += 1;
                    let (cmd, _) = o.change.command();
                    self.notices.push(match o.change {
                        Change::Undo { .. } | Change::Redo { .. } => format!("The engine refused {cmd}: {e}. Nothing was changed."),
                        _ => format!("The engine refused {cmd}: {e}. The change was undone in the view."),
                    });
                }
            }
        }
    }

    /// A structural edit answered with its `changes` report: apply it to the base and retire the
    /// overlay now. False if the reply has no usable report (the caller falls back to rereads).
    fn structural_reply(&mut self, i: usize, v: &Value) -> bool {
        let report::Found::Report(r) = report::parse(v) else { return false };
        if r.states_omitted {
            return false;
        }
        let o = self.overlays.remove(i);
        if o.applied_by_event {
            // Its event came first and was applied as it stood; nothing newer to add.
            self.stats.overlays_retired_by_echo += 1;
        } else {
            let hints: HashMap<String, (String, String)> = r.created.iter().filter_map(|id| o.change.describe_created(&self.base, id, v).map(|h| (id.clone(), h))).collect();
            let applied = report::apply(&r, &mut self.base, &|id| hints.get(id).cloned(), o.change.cuts_content());
            self.read_after_report(&applied);
            if !o.echoed {
                // Its event is still to come: remember it, so that event is skipped.
                if self.own_reports.len() >= MAX_OWN_REPORTS {
                    self.own_reports.pop_front();
                }
                self.own_reports.push_back(o.change.event_key());
            }
        }
        let new_track = match &o.change {
            Change::ClipImport { track: None, .. } => v["track"].as_str().map(String::from),
            _ => None,
        };
        // A clip moved to another track is rebuilt there by the engine; facts outside the report
        // can change with it (measured: a sample clip's name is cleared), so read them once.
        if let Change::ClipMove { clip, track, to: Some(to), .. } = &o.change {
            if to != track {
                self.dirty.insert(Scope::ClipState(clip.clone()));
            }
        }
        if new_track.is_some() || !r.tracks_created.is_empty() || !r.tracks_removed.is_empty() {
            // The track list changed: its facts (name, type, channel) are not in the report. The
            // clips of a track the report created are all in it, so they are not reread.
            self.known_new_tracks.extend(new_track.into_iter().chain(r.tracks_created.iter().cloned()));
            self.dirty.insert(Scope::Tracks);
            self.dirty.insert(Scope::Mixer);
        }
        self.after_journal(&o.change, v, Some(&r));
        if !o.applied_by_event {
            self.stats.structural_from_changes += 1;
        }
        true
    }

    /// A note edit answered (Q050-510): applied to the base from the reply and retired now, with
    /// no `note.list` reread. The engine refuses an out-of-range value instead of clamping it and
    /// keeps note ids through `note.edit` (measured), so the edit as sent is what it applied; the
    /// reply names the ids `note.add`/`note.add_many` made. A `note.edit` that changed nothing
    /// (`edited: 0`, a value that rounds to what the note has) records no undo step and sends no
    /// event, so nothing is waited for. Otherwise its own event is still to come and is skipped
    /// (unless it came first: it was then recognised and not applied, see `apply_event`).
    fn note_reply(&mut self, i: usize, id: u64, v: &Value) {
        let o = self.overlays.remove(i);
        let noop = matches!(o.change, Change::NoteEdit { .. }) && v["edited"].as_i64() == Some(0);
        if noop {
            // Not journalled by the engine: a front end's history must not count it as a step to
            // undo (its Undo would unwind an older edit). Its outcome says so.
            if let Some(out) = self.outcomes.iter_mut().rev().find(|o| o.0 == id) {
                out.1 = Some(NOOP_OUTCOME.to_string());
            }
            self.stats.note_noops += 1;
            return;
        }
        o.change.apply(&mut self.base, Some(v));
        self.stats.notes_from_reply += 1;
        if !o.echoed {
            if self.own_reports.len() >= MAX_OWN_REPORTS {
                self.own_reports.pop_front();
            }
            self.own_reports.push_back(o.change.event_key());
        }
    }

    /// An unanswered `note.edit` on `clip` (a streamed drag sends the next only after it).
    pub fn note_edit_pending(&self, clip: &str) -> bool {
        self.overlays.iter().any(|o| o.state == OverlayState::Pending && matches!(&o.change, Change::NoteEdit { clip: c, .. } if c == clip))
    }

    /// What a report leaves to read: notes of MIDI clips it made or cut, and the facts of clips it
    /// created that the store could not describe. Never a track's clip list.
    fn read_after_report(&mut self, a: &report::Applied) {
        for c in &a.notes {
            self.dirty.insert(Scope::Notes(c.clone()));
        }
        for c in &a.unknown {
            self.dirty.insert(Scope::ClipState(c.clone()));
        }
    }

    /// After an undo or redo: what its report does not state (track, mixer, transport, note and
    /// clip-state edits) is reread from the edits it was expected to unwind or replay; an unknown
    /// step means a full resync. A redo the engine answers `redone` while changing none of the
    /// clips it was expected to is said, not hidden (a known engine defect: a redo after a
    /// `track.add` redo re-created the track under a new id).
    fn after_journal(&mut self, change: &Change, v: &Value, r: Option<&report::Report>) {
        let (hints, redo) = match change {
            Change::Undo { hints } => (hints, false),
            Change::Redo { hints } => (hints, true),
            _ => return,
        };
        let did = v["undone"] == true || v["redone"] == true;
        if !did {
            return;
        }
        let undone = v["undone_command"].as_str().filter(|c| !c.is_empty());
        if r.is_some() {
            // The journal re-creates clips from checkpoints, and facts outside the report can come
            // back different (measured: sample clips' names are cleared): every clip's mute and
            // name in one arrangement.get_state, never a clip list.
            self.dirty.insert(Scope::ClipStates);
        }
        if hints.is_empty() && undone.is_none() {
            self.full_resync("an undo or redo of a step this front end did not make");
            return;
        }
        for h in hints {
            match h {
                Change::ClipMute { clip, .. } | Change::ClipRename { clip, .. } | Change::ClipGain { clip, .. } => {
                    self.dirty.insert(Scope::ClipState(clip.clone()));
                }
                // A structural edit's clips are in the report; without one they are reread.
                h if h.structural() && r.is_some() => {}
                h => self.dirty.extend(h.scopes()),
            }
        }
        if let Some(cmd) = undone.filter(|c| !hints.iter().any(|h| h.command().0 == *c)) {
            // A step other than the one expected (another client's): reread what its group touches.
            match cmd.split('.').next().unwrap_or("") {
                "track" | "mixer" => self.dirty.extend([Scope::Tracks, Scope::Mixer]),
                "plugin" => {
                    self.dirty.insert(Scope::Devices(None));
                }
                "transport" => self.dirty.extend([Scope::Transport, Scope::Loop]),
                // State the store does not hold (the launcher grid, tuning, key names): nothing to reread.
                "session" | "mts" | "key_names" => {}
                "clip" if r.is_some() => {
                    self.dirty.insert(Scope::ClipStates);
                }
                _ => self.full_resync("an undo of a step whose effect the store cannot tell"),
            }
        }
        if redo && r.is_some_and(|r| r.is_empty()) && hints.iter().any(|h| h.structural()) {
            self.stats.empty_redos += 1;
            let (cmd, _) = hints.iter().find(|h| h.structural()).map(|h| h.command()).unwrap_or(("an edit", Value::Null));
            self.notices.push(format!("The engine answered that it redid {cmd}, but no clip changed: its redo did nothing (a known engine defect after a redone track.add re-created the track under a new id). The view shows the engine's state."));
        }
    }

    /// One frame's intake from `session` (call after `session.tick()`): a new Ready starts a
    /// snapshot (first start, restart) or a resync (reconnect); then every completion on the
    /// connection (those that are not the store's go to `other`), the subscription, and the
    /// events. Returns the events taken, for the caller's own records. Sends nothing: call
    /// [`pump`](Self::pump) after the caller's own edits went out.
    pub fn drive(&mut self, session: &mut Session, mut other: impl FnMut(Completion)) -> Vec<Value> {
        let Some(conn) = session.connection().cloned() else { return Vec::new() };
        if session.generation() != self.generation {
            self.generation = session.generation();
            match session.ready_kind() {
                ReadyKind::Reconnected => self.reconnected(),
                ReadyKind::First | ReadyKind::Restarted => self.start_snapshot(),
            }
        }
        for c in conn.drain() {
            if !self.on_completion(&c, conn.next_id()) {
                other(c);
            }
        }
        self.observe_session(session.subscription().as_ref(), session.events_dropped());
        let evs = session.take_events();
        self.on_events(&evs);
        evs
    }

    /// The session's subscription and dropped-event count, once per frame before
    /// [`on_events`](Self::on_events): a new subscription or lost events mean a full resync.
    pub fn observe_session(&mut self, sub: Option<&Subscription>, dropped: u64) {
        if let Some(s) = sub {
            if s.number != self.subscription {
                let first = self.subscription == 0;
                self.subscription = s.number;
                self.last_seq = s.seq;
                if self.session.as_deref().is_some_and(|old| old != s.session) || !first {
                    self.stats.gaps += 1;
                    self.full_resync("new subscription");
                }
                self.session = Some(s.session.clone());
            }
        }
        if dropped > self.dropped_seen {
            self.dropped_seen = dropped;
            self.stats.gaps += 1;
            self.full_resync("events dropped before the store took them");
        }
    }

    pub fn on_events(&mut self, evs: &[Value]) {
        for ev in evs {
            self.stats.events_seen += 1;
            match ev["event"].as_str() {
                Some("events_overflow") => {
                    self.stats.gaps += 1;
                    self.full_resync("events_overflow");
                    continue;
                }
                Some("project_changed") => {}
                Some("parameter_moved") => {
                    // A MIDI controller's move: no project change and no `seq`, and the value itself.
                    if let Some(f) = events::moved(ev) {
                        f.apply(&mut self.base);
                        self.version += 1;
                    } else if let (Some(t), true) = (ev["track"].as_str(), ev["parameter"].is_string()) {
                        self.refresh_devices(t);
                    }
                    continue;
                }
                _ => {
                    self.stats.events_ignored += 1;
                    continue;
                }
            }
            if let Some(sess) = ev["session"].as_str() {
                if self.session.as_deref().is_some_and(|s| s != sess) {
                    self.stats.gaps += 1;
                    self.full_resync("another engine session");
                }
                self.session = Some(sess.to_string());
            }
            let Some(seq) = ev["seq"].as_i64() else {
                // Without a seq the store cannot place it: assume anything changed.
                self.stats.malformed_events += 1;
                self.full_resync("an event without seq");
                continue;
            };
            if let Some(last) = self.last_seq {
                if seq <= last {
                    self.stats.events_duplicate += 1;
                    continue;
                }
                if seq > last + 1 {
                    self.stats.gaps += 1;
                    self.full_resync("a gap in event seq");
                }
            }
            self.last_seq = Some(seq);
            self.apply_event(ev, seq);
        }
    }

    fn apply_event(&mut self, ev: &Value, seq: i64) {
        let covered = |s: &Scope, me: &Self| me.covered.get(s).is_some_and(|c| *c >= seq);
        match classify(ev, &self.base) {
            Effect::Ignore => self.stats.events_ignored += 1,
            Effect::Full(why) => {
                // The front end's own undo or redo, already applied from its reply: not a resync.
                let cmd = ev["command"].as_str().unwrap_or("");
                if matches!(cmd, "control.undo" | "control.redo") {
                    if self.take_own_report(cmd, "") {
                        self.stats.echoes_skipped += 1;
                        return;
                    }
                    // The front end's own undo or redo whose event came before its reply: the reply
                    // carries the same report and is applied when it comes.
                    if let Some(o) = self.overlays.iter_mut().find(|o| o.state == OverlayState::Pending && !o.echoed && o.change.command().0 == cmd) {
                        o.echoed = true;
                        self.stats.echoes_skipped += 1;
                        return;
                    }
                }
                self.full_resync(&why)
            }
            Effect::Dirty(scopes) => {
                // A cut report of the front end's own edit, or its own note edit: the reply already
                // applied it.
                let cmd = ev["command"].as_str().unwrap_or("");
                let key = ev["args"]["clip"].as_str().unwrap_or("");
                if !key.is_empty() && self.take_own_report(cmd, key) {
                    self.stats.echoes_skipped += 1;
                    return;
                }
                // The front end's own note edit whose event came before its reply: the reply applies it.
                if cmd.starts_with("note.") && !key.is_empty() {
                    if let Some(o) = self.overlays.iter_mut().find(|o| o.state == OverlayState::Pending && !o.echoed && o.change.is_note() && o.change.event_key() == (cmd_static(cmd), key.to_string())) {
                        o.echoed = true;
                        self.stats.echoes_skipped += 1;
                        return;
                    }
                }
                let mut any = false;
                for s in scopes {
                    if covered(&s, self) {
                        continue;
                    }
                    any = true;
                    self.dirty.insert(s);
                }
                if any { self.stats.events_dirtied += 1 } else { self.stats.events_covered += 1 }
            }
            Effect::Changes { report, cmd, key } => {
                if self.take_own_report(&cmd, &key) {
                    // Applied from the reply already; a late event must not put back older state.
                    self.stats.echoes_skipped += 1;
                    return;
                }
                // The front end's own edit whose event came before its reply: apply the event now,
                // and the reply will not apply it a second time.
                if let Some(o) = self.overlays.iter_mut().find(|o| o.state == OverlayState::Pending && !o.echoed && o.change.structural() && o.change.event_key().0 == cmd && o.change.event_key().1 == key) {
                    o.echoed = true;
                    o.applied_by_event = true;
                }
                let tracks = report.tracks(&self.base);
                if !tracks.is_empty() && tracks.iter().all(|t| covered(&Scope::Clips(t.clone()), self)) {
                    self.stats.events_covered += 1;
                    return;
                }
                let content = !matches!(cmd.as_str(), "clip.move" | "clip.resize" | "arrangement.nudge");
                let applied = report::apply(&report, &mut self.base, &|_| None, content);
                self.read_after_report(&applied);
                if !report.tracks_created.is_empty() || !report.tracks_removed.is_empty() {
                    self.known_new_tracks.extend(report.tracks_created.iter().cloned());
                    self.dirty.insert(Scope::Tracks);
                    self.dirty.insert(Scope::Mixer);
                }
                for t in tracks {
                    let a = self.applied.entry(Scope::Clips(t)).or_insert(seq);
                    *a = (*a).max(seq);
                }
                self.stats.structural_from_changes += 1;
                self.stats.events_applied += 1;
                self.version += 1;
            }
            Effect::Set(field) => {
                let scope = field.scope();
                if covered(&scope, self) {
                    self.stats.events_covered += 1;
                    return;
                }
                let (cmd, target) = field.echo_key();
                // The front end's own edit, echoed: the engine's state now includes it.
                let mine = self.overlays.iter().position(|o| !o.echoed && o.change.echo().is_some_and(|e| e.cmd == cmd && e.target == target));
                match mine {
                    Some(i) => {
                        self.stats.echoes_matched += 1;
                        if matches!(self.overlays[i].state, OverlayState::Confirmed { .. }) {
                            let o = self.overlays.remove(i);
                            o.change.apply(&mut self.base, o.reply.as_ref());
                            self.stats.overlays_retired_by_echo += 1;
                        } else {
                            field.apply(&mut self.base);
                            self.overlays[i].echoed = true;
                        }
                    }
                    None => field.apply(&mut self.base),
                }
                let a = self.applied.entry(scope).or_insert(seq);
                *a = (*a).max(seq);
                self.stats.events_applied += 1;
                self.version += 1;
            }
        }
    }

    /// Remove the oldest remembered own report matching (cmd, key); true if there was one.
    fn take_own_report(&mut self, cmd: &str, key: &str) -> bool {
        match self.own_reports.iter().position(|(c, k)| *c == cmd && k == key) {
            Some(i) => {
                self.own_reports.remove(i);
                true
            }
            None => false,
        }
    }
}

/// The note commands a front end sends, as the static names `Change::event_key` gives.
fn cmd_static(cmd: &str) -> &'static str {
    match cmd {
        "note.add" => "note.add",
        "note.add_many" => "note.add_many",
        "note.edit" => "note.edit",
        "note.remove" => "note.remove",
        "note.remove_many" => "note.remove_many",
        _ => "",
    }
}

#[cfg(test)]
mod tests;
