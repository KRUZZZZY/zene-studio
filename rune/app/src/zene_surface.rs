//! The engine side of the generic command surface and the shell panels (W1).
//!
//! - **The catalogue** is `control.commands_list` (about 0.9 MB on the real engine), read on the
//!   commands connection once per connection, when the palette, the Commands panel or a script first
//!   needs it; never at start-up.
//! - **Runs never block anything.** A command run from the generic form or a panel's button goes out on
//!   a connection and a thread of its own (at most `MAX_RUNNING` at once, the rest queued): a command the
//!   engine answers only when its job ends (`render.render`, a stem split, a bounce) holds that
//!   connection alone, while the commands connection, telemetry and the frames go on. A long job the
//!   engine lists as a task shows in the Background tasks panel, which cancels it (`task.cancel`).
//! - **Mutating commands join the history and the store.** Before a mutating command is sent its step is
//!   named in the journal mirror (`Journal::sent_other`), so Undo names it and unwinds it one engine step
//!   at a time; when it is answered, the store rereads whatever that command may have changed
//!   (`ProjectStore::reconcile_command`: the same table the `project_changed` events use), so the
//!   dedicated views and this generic path show one state. Its event is followed as any event is.
//! - **Shell reads** (`task.list`, `app.tasks`, `control.undo_depth`, `control.transactions`,
//!   `workflow.list`, `workflow.status`, `mixer.cpu_load`) are quick reads on the commands connection,
//!   asked while a panel that shows them is on screen (`ReadKind::period_ms`) and once after any action.

use std::collections::{HashMap, VecDeque};
use std::sync::mpsc;
use std::time::{Duration, Instant};

use serde_json::{Value, json};
use zene_link::store::ProjectStore;
use zene_link::transport::default_transport;
use zene_link::{Completion, ConnOptions, Connection, LinkError};

use crate::surface::*;
use crate::surface_model::{Catalog, title_of};
use crate::zene_journal::Journal;

/// Commands run at once on connections of their own; more wait their turn.
pub const MAX_RUNNING: usize = 4;
/// The longest a run's connection waits for its reply (a render of a long song, a stem split).
const RUN_WAIT: Duration = Duration::from_secs(6 * 3600);

type Outcome = (Result<Value, LinkError>, f64);

#[derive(Default)]
struct ReadSlot {
    in_flight: Option<u64>,
    sent: Option<Instant>,
    wanted: bool,
}

#[derive(Default)]
pub struct SurfaceLink {
    pub view: SurfaceView,
    catalog_req: Option<u64>,
    catalog_wanted: bool,
    reads: HashMap<ReadKind, ReadSlot>,
    queue: VecDeque<u64>,
    running: Vec<(u64, mpsc::Receiver<Outcome>)>,
    next_seq: u64,
    jumped: bool,
    /// Runs answered since the last `take_answered` (other panels' reads may now be stale).
    answered: Vec<String>,
    messages: Vec<String>,
    /// Requests sent on the commands connection (measurements).
    pub requests: u64,
    /// The store version the id choices were built from.
    ids_built: Option<u64>,
}

impl SurfaceLink {
    /// A new connection: requests in flight on the old one are gone. The catalogue read is kept (the
    /// same engine build); one being read is asked again.
    pub fn connected(&mut self) {
        if self.catalog_req.take().is_some() {
            self.view.catalog = CatalogState::NotAsked;
            self.catalog_wanted = true;
        }
        for r in self.reads.values_mut() {
            r.in_flight = None;
            r.wanted = true;
        }
        self.view.version += 1;
    }

    pub fn ask(&mut self, ask: SurfaceAsk, catalog_mutating: impl Fn(&str) -> bool) -> Result<u64, String> {
        match ask {
            SurfaceAsk::Catalog => {
                if matches!(self.view.catalog, CatalogState::NotAsked | CatalogState::Failed(_)) {
                    self.catalog_wanted = true;
                }
                Ok(0)
            }
            SurfaceAsk::Watch(k, on) => {
                let changed = if on { self.view.watching.insert(k) } else { self.view.watching.remove(&k) };
                if on && changed {
                    self.reads.entry(k).or_default().wanted = true;
                }
                Ok(0)
            }
            SurfaceAsk::Refresh(k) => {
                self.reads.entry(k).or_default().wanted = true;
                Ok(0)
            }
            SurfaceAsk::Run { cmd, args, purpose } => {
                if !args.is_object() {
                    return Err(format!("{cmd}: the arguments must be a JSON object"));
                }
                self.next_seq += 1;
                let seq = self.next_seq;
                let mutating = catalog_mutating(&cmd);
                self.view.runs.push_back(Run { seq, cmd, args, purpose, state: RunState::Queued, took_ms: None, mutating });
                while self.view.runs.len() > MAX_RUNS {
                    if let Some(i) = self.view.runs.iter().position(Run::finished) {
                        self.view.runs.remove(i);
                    } else {
                        break;
                    }
                }
                self.queue.push_back(seq);
                self.view.version += 1;
                Ok(seq)
            }
        }
    }

    /// Whether the catalogue says `cmd` changes the project (an unknown command counts as changing it,
    /// so its outcome is reconciled).
    pub fn mutating(&self, cmd: &str) -> bool {
        self.view.catalog().and_then(|c| c.get(cmd)).is_none_or(|c| c.mutating)
    }

    /// Once a frame, after the frame's edits: the catalogue, queued runs, finished runs, due reads.
    pub fn pump(&mut self, conn: &Connection, socket: &std::path::Path, store: &mut ProjectStore, journal: &mut Journal) {
        if self.catalog_wanted && self.catalog_req.is_none() {
            self.catalog_wanted = false;
            if let Ok(id) = conn.send("control.commands_list", json!({})) {
                self.catalog_req = Some(id);
                self.view.catalog = CatalogState::Reading;
                self.requests += 1;
                self.view.version += 1;
            }
        }
        if self.ids_built != Some(store.version()) {
            self.ids_built = Some(store.version());
            self.view.ids = id_choices(store.base());
            self.view.version += 1;
        }
        self.start_runs(socket, journal);
        self.finish_runs(store, journal);
        self.send_reads(conn);
    }

    fn start_runs(&mut self, socket: &std::path::Path, journal: &mut Journal) {
        while self.running.len() < MAX_RUNNING {
            let Some(seq) = self.queue.pop_front() else { break };
            let Some(run) = self.view.runs.iter_mut().find(|r| r.seq == seq) else { continue };
            if crate::step_rules::makes_step(&run.cmd, run.mutating) {
                // Named before it is sent: its journal event can come before its reply.
                journal.sent_other(seq, &run.cmd, &title_of(&run.cmd));
            }
            run.state = RunState::Running;
            let (tx, rx) = mpsc::channel();
            let (cmd, args, socket) = (run.cmd.clone(), run.args.clone(), socket.to_path_buf());
            std::thread::spawn(move || {
                let t0 = Instant::now();
                let r = Connection::open(&*default_transport(), &socket, ConnOptions::default()).and_then(|c| {
                    let r = c.call(&cmd, args, RUN_WAIT);
                    c.close();
                    r
                });
                let _ = tx.send((r, t0.elapsed().as_secs_f64() * 1000.0));
            });
            self.running.push((seq, rx));
            self.view.version += 1;
        }
    }

    fn finish_runs(&mut self, store: &mut ProjectStore, journal: &mut Journal) {
        let mut done = Vec::new();
        self.running.retain(|(seq, rx)| match rx.try_recv() {
            Ok(o) => {
                done.push((*seq, Some(o)));
                false
            }
            Err(mpsc::TryRecvError::Empty) => true,
            Err(mpsc::TryRecvError::Disconnected) => {
                done.push((*seq, None));
                false
            }
        });
        for (seq, outcome) in done {
            self.view.version += 1;
            let Some(run) = self.view.runs.iter_mut().find(|r| r.seq == seq) else { continue };
            let (state, ms) = match outcome {
                Some((Ok(v), ms)) => (RunState::Done(v), Some(ms)),
                Some((Err(LinkError::Remote { kind, message, .. }), ms)) => (RunState::Failed { kind, message }, Some(ms)),
                Some((Err(e), ms)) => (RunState::Failed { kind: "link".into(), message: e.to_string() }, Some(ms)),
                None => (RunState::Failed { kind: "link".into(), message: "the runner stopped without an answer".into() }, None),
            };
            run.state = state;
            run.took_ms = ms;
            let ok = matches!(run.state, RunState::Done(_));
            if ok {
                self.answered.push(run.cmd.clone());
            }
            if ok && run.mutating {
                store.reconcile_command(&run.cmd, &run.args);
            }
            if !ok {
                // No step comes for a refused command: its name goes (as the desk's do).
                journal.unname(seq);
            }
            journal.touch();
            match &run.purpose {
                Purpose::Jump if ok => self.jumped = true,
                Purpose::Action(_) | Purpose::Jump => {
                    let m = run.sentence();
                    self.messages.push(m);
                }
                Purpose::Form => {}
            }
            // Whatever a panel shows may have changed: read it again.
            for k in self.view.watching.clone() {
                self.reads.entry(k).or_default().wanted = true;
            }
        }
    }

    fn send_reads(&mut self, conn: &Connection) {
        for k in ReadKind::ALL {
            let watched = self.view.watching.contains(&k);
            let slot = self.reads.entry(k).or_default();
            if slot.in_flight.is_some() {
                continue;
            }
            let due = watched && slot.sent.is_none_or(|t| t.elapsed() >= Duration::from_millis(k.period_ms()));
            if !(slot.wanted || due) {
                continue;
            }
            if let Ok(id) = conn.send(k.command(), json!({})) {
                slot.in_flight = Some(id);
                slot.sent = Some(Instant::now());
                slot.wanted = false;
                self.requests += 1;
            }
        }
    }

    /// A reply on the commands connection: true when it was this link's.
    pub fn on_completion(&mut self, c: &Completion) -> bool {
        if self.catalog_req == Some(c.id) {
            self.catalog_req = None;
            self.view.catalog = match &c.result {
                Ok(v) => match Catalog::parse(v) {
                    Ok(cat) => CatalogState::Ready(cat),
                    Err(e) => CatalogState::Failed(e),
                },
                Err(e) => CatalogState::Failed(e.to_string()),
            };
            self.view.version += 1;
            return true;
        }
        let Some((&k, slot)) = self.reads.iter_mut().find(|(_, s)| s.in_flight == Some(c.id)) else { return false };
        slot.in_flight = None;
        let answer = match &c.result {
            Ok(v) => Ok(v.clone()),
            Err(LinkError::Remote { kind, message, .. }) => Err(crate::surface_model::refusal(kind, message)),
            Err(e) => Err(e.to_string()),
        };
        if self.view.reads.get(&k) != Some(&answer) {
            self.view.reads.insert(k, answer);
            self.view.version += 1;
        }
        true
    }

    /// A history jump finished: the UI's own history steps no longer match the engine's (once).
    pub fn take_jumped(&mut self) -> bool {
        std::mem::take(&mut self.jumped)
    }
    /// The commands of runs the engine accepted since the last call: panels with reads of their own
    /// (the desk) reread, since a generic command may change what they show without any event.
    pub fn take_answered(&mut self) -> Vec<String> {
        std::mem::take(&mut self.answered)
    }
    pub fn take_messages(&mut self) -> Vec<String> {
        std::mem::take(&mut self.messages)
    }
    /// A run that changes the project is queued or running (W5: a Save waits for it, so a Save made
    /// after a panel's edit includes the edit, as it does a store edit).
    pub fn mutation_in_flight(&self) -> bool {
        self.view.runs.iter().any(|r| r.mutating && !r.finished())
    }
    /// Something is in flight: the catalogue, a read, or a run not answered yet.
    pub fn busy(&self) -> bool {
        self.catalog_req.is_some() || self.catalog_wanted || !self.queue.is_empty() || !self.running.is_empty() || self.reads.values().any(|r| r.in_flight.is_some() || r.wanted)
    }
}

/// The objects an id field offers: tracks, mixer channels and clips, named as the project names them.
fn id_choices(p: &zene_link::store::model::EProject) -> Vec<(crate::surface_model::IdKind, String, String)> {
    use crate::surface_model::IdKind;
    let mut out: Vec<(IdKind, String, String)> = p.tracks.iter().map(|t| (IdKind::Track, t.id.clone(), t.name.clone())).collect();
    out.extend(p.channels.iter().map(|c| (IdKind::Channel, c.id.clone(), c.name.clone())));
    for c in &p.clips {
        let track = p.tracks.iter().find(|t| t.id == c.track).map_or(c.track.as_str(), |t| t.name.as_str());
        let name = if c.name.is_empty() { c.kind.clone() } else { c.name.clone() };
        out.push((IdKind::Clip, c.id.clone(), format!("{name} on {track}, bar {}", c.start / 192 + 1)));
    }
    out
}
