//! Recording on the engine (Q050-514): the input device and its capture state, arming and
//! monitoring tracks, a recording pass from arm to landed take, and interrupted captures. Sent
//! without waiting, like every other link module; the state shown is the engine's answer
//! (`record_model::RecordView`).
//!
//! How a take is made, and why (measured on the engine `0.4.0-alpha.8823`, rune/README.md):
//! - **Arm** is `track.set_arm` (as the product's own arm button): the track's record route starts
//!   writing its input channel to a mono WAV beside the engine's working files, journalled, so a crash
//!   mid-take leaves a recoverable file (`record.recovery_get_state`). Rune never passes `file`: the
//!   engine then picks a new name for every arm, while an explicit path to an existing file is
//!   overwritten without a word (measured: an engine gap, reported).
//! - **Record** puts an empty audio clip at the play head on every armed audio track (`clip.add`),
//!   arms each for the pass (`clip.set_record`) and starts `transport.record`. When the transport
//!   stops (this UI's Stop, Space, R, or another client's) the engine lands each take in its clip,
//!   latency-compensated, and says nothing (no event): the link then reads each clip
//!   (`clip.get_state` frames, `sample.peaks` level), fits the clip to the take (`clip.resize`: the
//!   engine keeps a take longer than its clip whole, but shows only the clip's length) and names
//!   the take, silent and empty takes included. The take is project state, saved with the project.
//! - **One UI step**: the clips, their arming and the fit are one history step ("Record Take"),
//!   undone whole (the engine's undo of `clip.set_record` takes the audio back out; redo puts it back).
//! - **The device** (`audio.device_set`) and the input pair (`record.input_set`) apply at the
//!   engine's next start, and the view says so; nothing pretends to switch live.
//!
//! Reads: once at every new connection; again on the events that change them; while a track is
//! armed or a pass runs, `meter.inputs` every 100 ms and `record.get_state` every second. Nothing is
//! read while nothing is armed.

use std::collections::HashMap;
use std::time::{Duration, Instant};

use serde_json::{Value, json};
use zene_link::store::Change;
use zene_link::store::model::EProject;
use zene_link::{Completion, Connection, LinkError};

use crate::record_model::*;
use crate::zene_view::ui_id;

const METER_EVERY: Duration = Duration::from_millis(100);
const STATE_EVERY: Duration = Duration::from_secs(1);
const REMAINING_EVERY: Duration = Duration::from_secs(5);
/// After the transport stops, wait this long before reading the takes (the engine lands them as it stops).
const LAND_DELAY: Duration = Duration::from_millis(200);
/// A record clip starts one bar long (engine ticks); it is fitted to the take when it lands.
const CLIP_TICKS: i64 = 192;
/// Takes listed at most (the oldest go).
const MAX_TAKES: usize = 64;

#[derive(Clone, Debug)]
enum Req {
    Devices,
    Input,
    State,
    Meters,
    Tracks,
    Remaining,
    Offers,
    Arm { name: String, on: bool },
    Monitor { track: String, name: String, mode: Monitor },
    DeviceSet(String),
    PairSet(i64, i64),
    Place(String),
    Dismiss(String),
    /// The plan's `clip.add` for track `i` of the plan.
    ClipAdd(usize),
    SetRecord(usize),
    Record,
    /// After a reconnect during a pass: is the engine still playing?
    Transport,
    /// Aborting a plan: the shell clip goes again.
    Unmake,
    LandState(usize),
    LandPeaks(usize),
    Fit(usize),
    /// The plan track's take kept as a file.
    Consolidate(usize),
    /// Take `n`'s clip read again after an undo or redo.
    Check(usize),
    /// `RecordOp::Keep` of take `n`: the fit, then the file.
    KeepFit(usize),
    Keep(usize),
}

/// A request this link sent as an edit: the engine journals it, so the UI's history and the journal
/// mirror must know it (`ZeneEngine` registers it: `parent` is the step's first request).
pub struct Sent {
    pub id: u64,
    pub cmd: &'static str,
    pub args: Value,
    pub change: Change,
    pub parent: Option<u64>,
}

#[derive(Clone, Debug)]
struct PlanTrack {
    track: String,
    name: String,
    add: Option<u64>,
    clip: Option<String>,
    armed: bool,
    /// The route's backup file when the pass started.
    backup: Option<String>,
    frames: i64,
    rate: i64,
    channels: i64,
    length: i64,
    fpt: f64,
    peak: Option<f32>,
    done: bool,
    /// Other clips on the track when the pass started (engine ticks): a take whose region they
    /// overlap is not consolidated (that would merge them into its file).
    others: Vec<(i64, i64)>,
    /// Where its file goes, and where it went.
    out: Option<String>,
    file: Option<String>,
    fit: i64,
}

#[derive(Clone, Debug)]
struct Plan {
    at: i64,
    tracks: Vec<PlanTrack>,
    input: String,
    started: Option<Instant>,
    stopped: Option<Instant>,
    /// The transport was seen playing since the pass started (or since a reconnect), or this UI
    /// asked it to stop: only then does "not playing" mean the pass ended (the transport link
    /// learns of a `transport.record` start from telemetry, a moment later).
    seen_playing: bool,
    stop_asked: bool,
}

#[derive(Default)]
pub struct RecordLink {
    pub view: RecordView,
    pending: HashMap<u64, Req>,
    want: Wants,
    last_meters: Option<Instant>,
    last_state: Option<Instant>,
    last_remaining: Option<Instant>,
    plan: Option<Plan>,
    sent: Vec<Sent>,
    /// Edit requests (in `sent`) still unanswered, and (request id, accepted) of the answered ones,
    /// for the history.
    edits: std::collections::HashSet<u64>,
    outcomes: Vec<(u64, bool)>,
    /// Clips whose audio changed with no event (a take landed, or an undo took one out).
    pub stale_waves: Vec<String>,
    messages: Vec<String>,
    notices: Vec<String>,
    /// Requests sent (measurements).
    pub requests: u64,
    seen_offers: bool,
    /// Where `RecordOp::Keep` writes; the step its fit opened.
    keep_dir: Option<std::path::PathBuf>,
    keep_parent: Option<u64>,
}

#[derive(Default, Clone, Copy)]
struct Wants {
    devices: bool,
    input: bool,
    state: bool,
    tracks: bool,
    offers: bool,
    meters: bool,
    transport: bool,
    check: bool,
}

fn why(e: &LinkError) -> String {
    match e {
        LinkError::Remote { message, .. } => message.clone(),
        e => e.to_string(),
    }
}

impl RecordLink {
    pub fn take_messages(&mut self) -> Vec<String> {
        std::mem::take(&mut self.messages)
    }
    pub fn take_notices(&mut self) -> Vec<String> {
        std::mem::take(&mut self.notices)
    }
    pub fn take_sent(&mut self) -> Vec<Sent> {
        std::mem::take(&mut self.sent)
    }
    pub fn take_outcomes(&mut self) -> Vec<(u64, bool)> {
        std::mem::take(&mut self.outcomes)
    }
    /// Nothing but the periodic reads of an armed track is in flight, and no pass is being prepared
    /// or landed (tests wait on this).
    pub fn idle(&self) -> bool {
        !self.pending.values().any(|r| !matches!(r, Req::Meters | Req::State | Req::Remaining)) && !matches!(self.view.phase, Phase::Preparing { .. } | Phase::Landing)
    }
    fn bump(&mut self) {
        self.view.version += 1;
    }

    /// A new connection: read everything again. `new_engine`: a different engine process (a
    /// restart), whose project no longer holds the takes of a pass that was running.
    pub fn connected(&mut self, new_engine: bool) {
        self.pending.clear();
        self.want = Wants { devices: true, input: true, state: true, tracks: true, offers: true, meters: true, transport: false, check: true };
        if let (false, Some(p)) = (new_engine, self.plan.as_mut()) {
            // The same engine: a pass may still be running, or may have been stopped meanwhile.
            p.seen_playing = false;
            p.stop_asked = false;
            self.want.transport = true;
            if let Phase::Preparing { .. } = self.view.phase {
                // Its replies are lost with the old connection: it cannot be finished.
                let names: Vec<String> = p.tracks.iter().map(|t| t.name.clone()).collect();
                self.messages.push(format!("The connection dropped while a recording on {} was starting: it did not start (nothing was recorded). Any empty clip made for it stays; Undo removes it.", names.join(", ")));
                self.plan = None;
                self.view.phase = Phase::Idle;
                self.want.transport = false;
            }
        }
        if new_engine {
            if let Some(p) = self.plan.take() {
                let names: Vec<String> = p.tracks.iter().map(|t| t.name.clone()).collect();
                self.notices.push(format!("The engine stopped during a recording on {}: the takes in the clips went with it. Each track's backup file is kept on disk, and the engine offers interrupted ones in the Record panel.", names.join(", ")));
            }
            for t in self.view.takes.iter_mut().filter(|t| !matches!(t.state, TakeState::Gone(_))) {
                let backup = t.backup.as_deref().map(|b| format!(" Its backup file is {b}.")).unwrap_or_default();
                t.state = TakeState::Gone(format!("was recorded in an engine that has since stopped: it is in the project only if the project was saved after it.{backup}"));
            }
            self.view.phase = Phase::Idle;
            self.view.armed.clear();
            self.seen_offers = false;
        }
        self.bump();
    }

    /// `project_changed` events: reread what they touch.
    pub fn on_events(&mut self, evs: &[Value]) {
        for ev in evs {
            let cmd = ev["command"].as_str().unwrap_or("");
            match cmd {
                "track.set_arm" | "track.set_arm_many" | "record.arm_track" | "record.disarm_track" | "record.disarm_all" => self.want.state = true,
                "track.set_monitor" | "track.add" | "track.remove" | "track.move" | "track.rename" => {
                    self.want.tracks = true;
                    self.want.state = true;
                }
                "record.input_set" | "audio.device_set" | "audio.io_setup" => self.want.input = true,
                "project.open" | "project.new" | "project.switch" | "record.recovery_place" | "record.recovery_discard" => {
                    self.want = Wants { devices: false, input: false, state: true, tracks: true, offers: true, meters: true, transport: self.want.transport, check: true };
                }
                "control.undo" | "control.redo" => {
                    // An undo or redo of a recording takes its audio out of (or back into) the clip,
                    // with no other sign: the take clips' waveforms are read again.
                    self.stale_waves.extend(self.view.takes.iter().map(|t| t.clip.clone()));
                    self.want.tracks = true;
                    self.want.check = true;
                }
                _ => {}
            }
        }
    }

    fn send(&mut self, conn: &Connection, cmd: &str, args: Value, req: Req) -> Result<u64, String> {
        let id = conn.send(cmd, args).map_err(|e| format!("not sent: {e}"))?;
        self.requests += 1;
        self.pending.insert(id, req);
        Ok(id)
    }
    fn in_flight(&self, f: impl Fn(&Req) -> bool) -> bool {
        self.pending.values().any(f)
    }
    /// Send `cmd` as an edit belonging to a history step.
    fn send_edit(&mut self, conn: &Connection, cmd: &'static str, args: Value, req: Req, change: Change, parent: Option<u64>) -> Result<u64, String> {
        let id = self.send(conn, cmd, args.clone(), req)?;
        self.edits.insert(id);
        self.sent.push(Sent { id, cmd, args, change, parent });
        Ok(id)
    }

    /// Once a frame. `p`: the engine's project as the store holds it; `ready`: the store holds the
    /// current engine's project (not still reading it after a start or restart).
    pub fn pump(&mut self, conn: &Connection, playing: bool, p: &EProject, ready: bool) {
        let now = Instant::now();
        // After an undo, a redo or a new engine, once the store has the project (its model is what is checked).
        if self.want.check && ready && self.plan.is_none() && !self.in_flight(|r| matches!(r, Req::Check(_) | Req::Keep(_) | Req::KeepFit(_))) {
            self.want.check = false;
            self.check_takes(conn, p);
        }
        let reads: [(bool, &str, Req); 5] = [
            (self.want.devices, "audio.device_list", Req::Devices),
            (self.want.input, "record.input_get_state", Req::Input),
            (self.want.state, "record.get_state", Req::State),
            (self.want.tracks, "track.list", Req::Tracks),
            (self.want.offers, "record.recovery_get_state", Req::Offers),
        ];
        for (due, cmd, req) in reads {
            let kind = std::mem::discriminant(&req);
            if due && !self.in_flight(|r| std::mem::discriminant(r) == kind) && self.send(conn, cmd, json!({}), req).is_ok() {
                match cmd {
                    "audio.device_list" => self.want.devices = false,
                    "record.input_get_state" => self.want.input = false,
                    "record.get_state" => {
                        self.want.state = false;
                        self.last_state = Some(now);
                    }
                    "track.list" => self.want.tracks = false,
                    _ => self.want.offers = false,
                }
            }
        }
        if self.want.transport && !self.in_flight(|r| matches!(r, Req::Transport)) && self.send(conn, "transport.get_state", json!({}), Req::Transport).is_ok() {
            self.want.transport = false;
        }
        let live = !self.view.armed.is_empty() || self.view.phase.busy();
        if self.want.meters && !live && !self.in_flight(|r| matches!(r, Req::Meters)) && self.send(conn, "meter.inputs", json!({}), Req::Meters).is_ok() {
            self.want.meters = false;
            self.last_meters = Some(now);
        }
        if live {
            let due = |t: Option<Instant>, every: Duration| t.is_none_or(|t| now.duration_since(t) >= every);
            if (self.want.meters || due(self.last_meters, METER_EVERY)) && !self.in_flight(|r| matches!(r, Req::Meters)) && self.send(conn, "meter.inputs", json!({}), Req::Meters).is_ok() {
                self.last_meters = Some(now);
                self.want.meters = false;
            }
            if due(self.last_state, STATE_EVERY) && !self.in_flight(|r| matches!(r, Req::State)) && self.send(conn, "record.get_state", json!({}), Req::State).is_ok() {
                self.last_state = Some(now);
            }
            if due(self.last_remaining, REMAINING_EVERY) && !self.in_flight(|r| matches!(r, Req::Remaining)) && self.send(conn, "record.remaining", json!({}), Req::Remaining).is_ok() {
                self.last_remaining = Some(now);
            }
        }
        self.follow_pass(conn, playing, now);
    }

    /// The pass: the transport stopped (anyone's stop) -> read and fit the takes.
    fn follow_pass(&mut self, conn: &Connection, playing: bool, now: Instant) {
        let Some(plan) = self.plan.as_mut() else { return };
        if playing {
            plan.seen_playing = true;
        }
        if matches!(self.view.phase, Phase::Recording { .. }) && !playing && (plan.seen_playing || plan.stop_asked) && plan.started.is_some() {
            plan.stopped.get_or_insert(now);
            self.view.phase = Phase::Landing;
            self.bump();
        }
        let Some(plan) = self.plan.as_ref() else { return };
        if self.view.phase != Phase::Landing || plan.stopped.is_some_and(|s| now.duration_since(s) < LAND_DELAY) {
            return;
        }
        let todo: Vec<(usize, String)> = plan.tracks.iter().enumerate().filter(|(_, t)| !t.done && t.armed && t.frames == 0 && t.rate == 0).filter_map(|(i, t)| t.clip.clone().map(|c| (i, c))).collect();
        for (i, clip) in todo {
            if !self.in_flight(|r| matches!(r, Req::LandState(j) | Req::LandPeaks(j) | Req::Fit(j) if *j == i)) {
                let _ = self.send(conn, "clip.get_state", json!({"clip": clip}), Req::LandState(i));
            }
        }
        self.finish_if_landed();
    }

    /// Every track of the pass is read (and fitted): name the takes.
    fn finish_if_landed(&mut self) {
        let Some(plan) = self.plan.as_ref() else { return };
        if self.view.phase != Phase::Landing || plan.tracks.iter().any(|t| t.armed && !t.done) || self.in_flight(|r| matches!(r, Req::LandState(_) | Req::LandPeaks(_) | Req::Fit(_))) {
            return;
        }
        let plan = self.plan.take().unwrap();
        for t in plan.tracks.iter().filter(|t| t.armed) {
            let state = take_state(t.frames, t.peak);
            // The record clip started CLIP_TICKS long; the landing fitted it to the take.
            let fitted = (t.frames > 0 && t.fit > 0).then_some(t.fit).filter(|f| *f != CLIP_TICKS).map(|f| (CLIP_TICKS, f));
            let take = Take { track: t.track.clone(), track_name: t.name.clone(), clip: t.clip.clone().unwrap_or_default(), ui_clip: t.clip.as_deref().map(ui_id).unwrap_or(0), start: plan.at, frames: t.frames, rate: t.rate, channels: t.channels, peak_db: t.peak, fitted, backup: t.backup.clone(), file: t.file.clone(), memory_only: false, input: plan.input.clone(), state };
            let line = match &take.state {
                TakeState::Landed => format!("Recorded. {}{}", take.summary(), take.file.as_deref().map(|f| format!("; kept as {f}")).unwrap_or_default()),
                TakeState::Silent => format!("{}. {}", take.summary(), take.input),
                TakeState::Empty => format!("{}. The empty clip is kept; Undo removes it. {}", take.summary(), take.input),
                TakeState::Gone(_) => take.summary(),
            };
            self.messages.push(line);
            self.stale_waves.push(take.clip.clone());
            if self.view.takes.len() >= MAX_TAKES {
                self.view.takes.remove(0);
            }
            self.view.takes.push(take);
        }
        self.view.phase = Phase::Idle;
        self.want.state = true;
        self.bump();
    }

    /// An operation from the UI. `p`: the engine's project (track kinds and names); `playing`: the
    /// transport as shown. Returns the status sentence.
    pub fn op(&mut self, conn: &Connection, p: &EProject, playing: bool, op: &RecordOp, track_of: impl Fn(u32) -> Option<String>) -> Result<String, String> {
        match op {
            RecordOp::Arm { track, on } => {
                let tid = track_of(*track).ok_or("that track is not named by the engine yet")?;
                let t = p.track(&tid).ok_or("that track is not in the engine's project")?;
                if t.kind != "sample" {
                    return Err(format!("{} is not an audio track: only audio tracks record audio here (instrument tracks record MIDI, which Rune does not build yet)", t.name));
                }
                if self.view.phase.busy() {
                    return Err(if *on { "Stop recording first: a track armed now would not be in this take".to_string() } else { "Stop recording first, so the take and the track's backup file end together".to_string() });
                }
                let mut args = json!({"track": tid, "armed": on});
                if let Some(i) = self.view.input.as_ref().filter(|_| *on) {
                    // The route (monitoring and the backup file) follows the bus pair's first channel.
                    args["input_channel"] = json!(i.pair.0.clamp(0, (i.recordable_channels - 1).max(0)));
                }
                self.send(conn, "track.set_arm", args, Req::Arm { name: t.name.clone(), on: *on })?;
                Ok(format!("{} {} ...", if *on { "Arming" } else { "Disarming" }, t.name))
            }
            RecordOp::Monitor { track, mode } => {
                let tid = track_of(*track).ok_or("that track is not named by the engine yet")?;
                let t = p.track(&tid).ok_or("that track is not in the engine's project")?;
                self.send(conn, "track.set_monitor", json!({"track": tid, "mode": mode.wire()}), Req::Monitor { track: tid.clone(), name: t.name.clone(), mode: *mode })?;
                Ok(format!("Monitoring of {}: {} ...", t.name, mode.label()))
            }
            RecordOp::Record { at } => self.start_pass(conn, p, playing, *at),
            RecordOp::Device(d) => {
                self.send(conn, "audio.device_set", json!({"device": d}), Req::DeviceSet(d.clone()))?;
                Ok(format!("Choosing {d} for the engine's next start ..."))
            }
            RecordOp::Pair(l, r) => {
                self.send(conn, "record.input_set", json!({"left": l, "right": r}), Req::PairSet(*l, *r))?;
                Ok(format!("Choosing inputs {}/{} for the engine's next start ...", l + 1, r + 1))
            }
            RecordOp::Place(take) => {
                self.send(conn, "record.recovery_place", json!({"take": take}), Req::Place(take.clone()))?;
                Ok("Placing the recovered recording on a new track ...".into())
            }
            RecordOp::Dismiss(take) => {
                self.send(conn, "record.recovery_discard", json!({"take": take}), Req::Dismiss(take.clone()))?;
                Ok("Dismissing the offer (the file stays on disk) ...".into())
            }
            RecordOp::Keep(n) => {
                let tk = self.view.takes.get(*n).cloned().ok_or("that take is no longer listed")?;
                let clip = p.clip(&tk.clip).cloned().ok_or("the take's clip is not in the project now (Redo may bring it back)")?;
                let fit = tk.fitted.map_or(clip.length, |f| f.1);
                self.keep_dir = takes_dir(p);
                if clip.length < fit {
                    let c = Change::ClipResize { clip: clip.id.clone(), track: clip.track.clone(), length: fit };
                    let id = self.send_edit(conn, "clip.resize", json!({"clip": clip.id, "length": fit}), Req::KeepFit(*n), c, None)?;
                    // The file follows once the clip fits: the same UI step.
                    self.keep_parent = Some(id);
                } else {
                    self.keep_file_now(conn, *n, clip.start, clip.start + clip.length.max(fit), &clip.track, None)?;
                }
                Ok(format!("Keeping {}'s take as a file ...", tk.track_name))
            }
        }
    }

    fn start_pass(&mut self, conn: &Connection, p: &EProject, playing: bool, at_ui: i64) -> Result<String, String> {
        if self.view.phase.busy() {
            return Err("A recording is already being prepared, running or landing".into());
        }
        if playing {
            return Err("Stop playback first: the engine starts a recording from a stopped transport".into());
        }
        let input = self.view.input.clone().ok_or("The input's state has not been read from the engine yet; try again in a moment")?;
        let armed: Vec<&Armed> = self.view.armed.iter().filter(|a| p.track(&a.track).is_some_and(|t| t.kind == "sample")).collect();
        if armed.is_empty() {
            return Err("Arm an audio track first: R on its header, or Arm in the Record panel".into());
        }
        let verdict = input.verdict();
        if !verdict.records() {
            return Err(format!("Not recording: {}", verdict.sentence()));
        }
        let at = (at_ui as f64 / crate::zene_view::TICK_SCALE as f64).floor().max(0.0) as i64;
        let dir = takes_dir(p);
        let stamp = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_millis()).unwrap_or(0);
        let tracks: Vec<PlanTrack> = armed.iter().map(|a| PlanTrack {
            track: a.track.clone(), name: a.name.clone(), add: None, clip: None, armed: false, backup: (!a.file.is_empty()).then(|| a.file.clone()), frames: 0, rate: 0, channels: 0, length: CLIP_TICKS, fpt: 0.0, peak: None, done: false,
            others: p.clips_of(&a.track).map(|c| (c.start, c.start + c.length)).collect(),
            out: dir.as_ref().map(|d| d.join(format!("{}-take-{stamp}.wav", file_safe(&a.name))).display().to_string()),
            file: None, fit: 0,
        }).collect();
        let names: Vec<String> = tracks.iter().map(|t| t.name.clone()).collect();
        self.plan = Some(Plan { at, tracks, input: verdict.sentence().to_string(), started: None, stopped: None, seen_playing: false, stop_asked: false });
        for i in 0..names.len() {
            let track = self.plan.as_ref().unwrap().tracks[i].track.clone();
            let args = json!({"track": track, "position": at, "length": CLIP_TICKS, "name": ""});
            let change = Change::ClipAdd { local: 0, track: track.clone(), start: at, length: CLIP_TICKS, name: String::new(), notes: Vec::new(), muted: false };
            match self.send_edit(conn, "clip.add", args, Req::ClipAdd(i), change, None) {
                Ok(id) => self.plan.as_mut().unwrap().tracks[i].add = Some(id),
                Err(e) => {
                    self.abort(conn, &e);
                    return Err(format!("Not recording: {e}"));
                }
            }
        }
        self.view.phase = Phase::Preparing { at };
        self.bump();
        Ok(format!("Preparing to record on {} from {} ...", names.join(", "), engine_bar_beat(at)))
    }

    /// The second half of `RecordOp::Keep`: the clip fits the take; now the file.
    fn keep_file(&mut self, conn: &Connection, n: usize) {
        let Some(tk) = self.view.takes.get(n).cloned() else { return };
        let end = tk.start + tk.fitted.map_or(1, |f| f.1);
        let parent = self.keep_parent.take();
        let _ = self.keep_file_now(conn, n, tk.start, end, &tk.track, parent);
    }

    fn keep_file_now(&mut self, conn: &Connection, n: usize, start: i64, end: i64, track: &str, parent: Option<u64>) -> Result<u64, String> {
        let name = self.view.takes.get(n).map(|t| t.track_name.clone()).unwrap_or_default();
        let stamp = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_millis()).unwrap_or(0);
        let mut args = json!({"track": track, "start": start, "end": end});
        if let Some(d) = &self.keep_dir {
            args["out"] = json!(d.join(format!("{}-take-{stamp}.wav", file_safe(&name))).display().to_string());
        }
        let c = Change::ClipConsolidate { track: track.to_string(), start, end };
        self.send_edit(conn, "clip.consolidate", args, Req::Keep(n), c, parent)
    }

    /// After an undo or redo: where each take is now, and whether it is still kept as a file.
    fn check_takes(&mut self, conn: &Connection, p: &EProject) {
        for n in 0..self.view.takes.len() {
            // A restarted engine names its tracks afresh: the take's track is found by name then.
            let track = p.track(&self.view.takes[n].track).map(|t| t.id.clone()).or_else(|| p.tracks.iter().find(|t| t.name == self.view.takes[n].track_name && t.kind == "sample").map(|t| t.id.clone()));
            if let Some(t) = track {
                self.view.takes[n].track = t;
            }
            let tk = self.view.takes[n].clone();
            match p.clips_of(&tk.track).find(|c| c.start == tk.start && c.kind == "audio").map(|c| c.id.clone()) {
                Some(id) => {
                    let _ = self.send(conn, "clip.get_state", json!({"clip": id}), Req::Check(n));
                }
                None if !matches!(tk.state, TakeState::Gone(_)) => {
                    let t = &mut self.view.takes[n];
                    t.state = TakeState::Gone("is not in the project now (undone; Redo brings it back)".into());
                    t.memory_only = false;
                    self.bump();
                }
                None => {}
            }
        }
    }

    fn on_check(&mut self, n: usize, r: &Result<Value, LinkError>) {
        let Ok(v) = r else { return };
        let Some(tk) = self.view.takes.get_mut(n) else { return };
        let frames = v["frames"].as_i64().unwrap_or(0);
        let path = v["path"].as_str().unwrap_or("");
        tk.clip = v["clip"].as_str().unwrap_or(&tk.clip).to_string();
        tk.ui_clip = ui_id(&tk.clip);
        if frames > 0 {
            if matches!(tk.state, TakeState::Gone(_)) {
                tk.state = take_state(tk.frames, tk.peak_db);
                self.messages.push(format!("{}'s take at {} is in the project again", tk.track_name, engine_bar_beat(tk.start)));
            }
            tk.memory_only = path.is_empty();
            tk.file = (!path.is_empty()).then(|| path.to_string());
            if tk.memory_only {
                let line = format!("{}'s take is back (Redo) but held in memory only: the engine would leave it out of a save. Keep as file (Record panel) keeps it", tk.track_name);
                self.messages.push(line);
            }
        } else if !matches!(tk.state, TakeState::Gone(_)) {
            tk.state = TakeState::Gone("is not in its clip now (undone; Redo brings it back)".into());
            tk.memory_only = false;
        }
        self.stale_waves.push(tk.clip.clone());
        self.bump();
    }

    /// This UI asked the transport to stop (its Stop, Space, R): a running pass ends with it.
    pub fn stop_requested(&mut self) {
        if let Some(p) = self.plan.as_mut() {
            p.stop_asked = true;
        }
    }

    /// The pass could not start: say why; remove the shell clips already made (same history step).
    fn abort(&mut self, conn: &Connection, why: &str) {
        let Some(plan) = self.plan.take() else { return };
        for t in &plan.tracks {
            if let (Some(clip), Some(parent)) = (&t.clip, t.add) {
                let c = Change::ClipDelete { clip: clip.clone(), track: t.track.clone() };
                let _ = self.send_edit(conn, "clip.delete", json!({"clip": clip}), Req::Unmake, c, Some(parent));
            }
        }
        self.view.phase = Phase::Idle;
        self.messages.push(format!("Not recording: {why}. Nothing was recorded; the empty clips made for it are removed."));
        self.bump();
    }

    /// A reply, if it is one of this link's.
    pub fn on_completion(&mut self, c: &Completion, conn: &Connection) -> bool {
        let Some(req) = self.pending.remove(&c.id) else { return false };
        if self.edits.remove(&c.id) {
            self.outcomes.push((c.id, c.result.is_ok()));
        }
        match (&req, &c.result) {
            (Req::Devices, Ok(v)) => self.read_devices(v),
            (Req::Input, Ok(v)) => self.read_input(v),
            (Req::State, Ok(v)) => self.read_state(v),
            (Req::Meters, Ok(v)) => self.read_meters(v),
            (Req::Tracks, Ok(v)) => self.read_tracks(v),
            (Req::Remaining, Ok(v)) => {
                self.view.remaining_s = v["seconds"].as_f64();
                self.bump();
            }
            (Req::Offers, Ok(v)) => self.read_offers(v),
            (Req::Transport, Ok(v)) => {
                // Stopped meanwhile: the pass is over. Still playing: the transport link will show it
                // (its own "playing" is what says the pass ended, so it must have caught up first).
                if let Some(p) = self.plan.as_mut().filter(|_| v["playing"] != true) {
                    p.stop_asked = true;
                }
            }
            (Req::Arm { name, on }, Ok(v)) => {
                let file = v["file"].as_str().unwrap_or("");
                self.messages.push(if *on {
                    format!("{name} armed: the engine writes its input {} to a backup file as it arrives ({file}); Record makes the take", v["input_channel"].as_i64().map_or("?".into(), |c| (c + 1).to_string()))
                } else {
                    format!("{name} disarmed; its backup file stays on disk ({file})")
                });
                self.want.state = true;
                self.want.meters = true;
            }
            (Req::Monitor { track, name, mode }, Ok(_)) => {
                self.view.monitors.retain(|m| &m.0 != track);
                self.view.monitors.push((track.clone(), *mode));
                self.messages.push(format!("Monitoring of {name}: {} ({})", mode.label(), mode.sentence()));
                self.bump();
            }
            (Req::DeviceSet(d), Ok(v)) => {
                let next = v["applied"].as_str() == Some("next_start") || v["restart_required"] == true;
                self.view.next_device = Some(d.clone());
                self.want.devices = true;
                self.messages.push(if next {
                    format!("The engine will use {d} from its next start (it does not switch a running device). Engine > Restart Engine starts it again with the last SAVED file: save first")
                } else {
                    format!("The engine switched to {d}")
                });
                self.bump();
            }
            (Req::PairSet(l, r), Ok(_)) => {
                self.view.next_pair = Some((*l, *r));
                self.want.input = true;
                self.messages.push(format!("Inputs {}/{} apply from the engine's next start (the device is opened at start)", l + 1, r + 1));
                self.bump();
            }
            (Req::Place(take), Ok(v)) => {
                self.messages.push(format!("Recovered recording placed on a new track ({}): {} frames; the file is untouched at {take}", v["placed_track"].as_str().unwrap_or("?"), v["frames_recoverable"].as_i64().unwrap_or(0)));
                self.want.offers = true;
            }
            (Req::Dismiss(take), Ok(_)) => {
                self.messages.push(format!("No longer offered; the recording stays on disk at {take}"));
                self.want.offers = true;
            }
            (Req::ClipAdd(i), r) => self.on_clip_added(conn, *i, r),
            (Req::SetRecord(i), r) => self.on_clip_armed(conn, *i, r),
            (Req::Record, r) => self.on_record(conn, r),
            (Req::Unmake, _) => {}

            (Req::LandState(i), r) => self.on_land_state(conn, *i, r),
            (Req::LandPeaks(i), r) => self.on_land_peaks(conn, *i, r),
            (Req::Fit(i), r) => {
                let at = self.plan.as_ref().map_or(0, |p| p.at);
                let next = match (r, self.plan.as_mut().and_then(|p| p.tracks.get_mut(*i))) {
                    (Ok(_), Some(t)) => {
                        t.length = t.fit;
                        t.out.is_some() && !t.others.iter().any(|(a, b)| *a < at + t.fit && *b > at)
                    }
                    (Err(e), t) => {
                        self.messages.push(format!("The take's clip could not be fitted to its length: {}. The audio is kept whole in the clip", why(e)));
                        if let Some(t) = t {
                            t.done = true;
                        }
                        false
                    }
                    _ => false,
                };
                if next {
                    self.consolidate(conn, *i);
                } else if let Some(t) = self.plan.as_mut().and_then(|p| p.tracks.get_mut(*i)) {
                    t.done = true;
                }
                self.finish_if_landed();
            }
            (Req::Consolidate(i), r) => {
                if let Some(t) = self.plan.as_mut().and_then(|p| p.tracks.get_mut(*i)) {
                    match r {
                        Ok(v) => {
                            t.clip = v["clip"].as_str().map(String::from).or(t.clip.take());
                            t.file = v["path"].as_str().map(String::from);
                            t.length = t.fit;
                        }
                        Err(e) => {
                            let name = t.name.clone();
                            self.messages.push(format!("The take on {name} could not be written to a file ({}): it is kept in the project and saved with it", why(e)));
                        }
                    }
                    if let Some(t) = self.plan.as_mut().and_then(|p| p.tracks.get_mut(*i)) {
                        t.done = true;
                    }
                }
                self.finish_if_landed();
            }
            (Req::Check(n), r) => self.on_check(*n, r),
            (Req::KeepFit(n), Ok(_)) => {
                let n = *n;
                self.keep_file(conn, n);
            }
            (Req::Keep(n), r) => {
                let n = *n;
                if let Some(tk) = self.view.takes.get_mut(n) {
                    match r {
                        Ok(v) => {
                            tk.clip = v["clip"].as_str().unwrap_or(&tk.clip).to_string();
                            tk.ui_clip = ui_id(&tk.clip);
                            tk.file = v["path"].as_str().map(String::from);
                            tk.memory_only = false;
                            self.messages.push(format!("{}'s take is kept as {} again", tk.track_name, tk.file.clone().unwrap_or_default()));
                        }
                        Err(e) => self.messages.push(format!("The take could not be kept as a file: {}", why(e))),
                    }
                }
                self.stale_waves.extend(self.view.takes.get(n).map(|t| t.clip.clone()));
                self.bump();
            }
            (req, Err(e)) => {
                let what = match req {
                    Req::Arm { name, on } => format!("The engine refused to {} {name}: {}", if *on { "arm" } else { "disarm" }, why(e)),
                    Req::Monitor { name, .. } => format!("The engine refused the monitoring change on {name}: {}", why(e)),
                    Req::DeviceSet(d) => format!("The engine refused the device {d}: {}", why(e)),
                    Req::PairSet(..) => format!("The engine refused the input pair: {}", why(e)),
                    Req::Place(_) => format!("The recovered recording could not be placed: {}", why(e)),
                    Req::Dismiss(_) => format!("The offer could not be dismissed: {}", why(e)),
                    _ => format!("{}: {}", c.cmd, why(e)),
                };
                self.messages.push(what);
            }
        }
        true
    }

    fn on_clip_added(&mut self, conn: &Connection, i: usize, r: &Result<Value, LinkError>) {
        let Some(plan) = self.plan.as_mut() else { return };
        match r {
            Ok(v) => {
                let clip = v["id"].as_str().or(v["clip"].as_str()).unwrap_or("").to_string();
                let t = &mut plan.tracks[i];
                t.clip = Some(clip.clone());
                let (track, parent) = (t.track.clone(), t.add);
                let c = Change::ClipRecord { clip: clip.clone(), track, record: true };
                if let Err(e) = self.send_edit(conn, "clip.set_record", json!({"clip": clip, "record": true}), Req::SetRecord(i), c, parent) {
                    self.abort(conn, &e);
                }
            }
            Err(e) => {
                let name = plan.tracks[i].name.clone();
                self.abort(conn, &format!("the engine refused the take's clip on {name}: {}", why(e)));
            }
        }
    }

    fn on_clip_armed(&mut self, conn: &Connection, i: usize, r: &Result<Value, LinkError>) {
        let Some(plan) = self.plan.as_mut() else { return };
        match r {
            Ok(_) => {
                plan.tracks[i].armed = true;
                if plan.tracks.iter().all(|t| t.armed) {
                    if let Err(e) = self.send(conn, "transport.record", json!({}), Req::Record) {
                        self.abort(conn, &e);
                    }
                }
            }
            Err(e) => {
                let name = plan.tracks[i].name.clone();
                self.abort(conn, &format!("the engine refused to arm the take's clip on {name}: {}", why(e)));
            }
        }
    }

    fn on_record(&mut self, conn: &Connection, r: &Result<Value, LinkError>) {
        let Some(plan) = self.plan.as_mut() else { return };
        match r {
            Ok(v) if v["recording"] == true => {
                plan.started = Some(Instant::now());
                let names: Vec<String> = plan.tracks.iter().map(|t| t.name.clone()).collect();
                let at = plan.at;
                self.view.phase = Phase::Recording { at };
                self.messages.push(format!("Recording on {} from {}: R, Space or Stop ends it and the take lands in the clip", names.join(", "), engine_bar_beat(at)));
                self.bump();
            }
            Ok(v) => self.abort(conn, &format!("the engine did not start recording ({v})")),
            Err(e) => self.abort(conn, &format!("the engine refused to record: {}", why(e))),
        }
    }

    fn on_land_state(&mut self, conn: &Connection, i: usize, r: &Result<Value, LinkError>) {
        let Some(plan) = self.plan.as_mut() else { return };
        let t = &mut plan.tracks[i];
        match r {
            Ok(v) => {
                t.frames = v["frames"].as_i64().unwrap_or(0);
                t.rate = v["sample_rate"].as_i64().unwrap_or(0);
                t.channels = v["channels"].as_i64().unwrap_or(0);
                t.length = v["length"].as_i64().unwrap_or(t.length);
                if t.rate == 0 {
                    t.rate = 1; // read: no rate reported (an empty clip); do not ask again
                }
                if t.frames > 0 {
                    let clip = t.clip.clone().unwrap_or_default();
                    let _ = self.send(conn, "sample.peaks", json!({"clip": clip, "buckets": 256}), Req::LandPeaks(i));
                } else {
                    t.done = true;
                }
            }
            Err(e) => {
                let why = why(e);
                t.done = true;
                t.rate = 1;
                let name = t.name.clone();
                self.messages.push(format!("The take on {name} could not be read back: {why}"));
            }
        }
        self.finish_if_landed();
    }

    fn on_land_peaks(&mut self, conn: &Connection, i: usize, r: &Result<Value, LinkError>) {
        let Some(plan) = self.plan.as_mut() else { return };
        let at = plan.at;
        let t = &mut plan.tracks[i];
        if let Ok(v) = r {
            t.peak = v["base64"].as_str().and_then(|b| zene_link::b64::decode_f32le(b).ok()).and_then(|vals| peak_dbfs(&vals));
            t.fpt = v["frames_per_tick"].as_f64().unwrap_or(0.0);
        }
        if t.fpt <= 0.0 {
            t.done = true;
            self.finish_if_landed();
            return;
        }
        t.fit = fit_ticks(t.frames, t.fpt);
        let (fit, length) = (t.fit, t.length);
        let keep_file = t.out.is_some() && !t.others.iter().any(|(a, b)| *a < at + fit.max(length) && *b > at);
        if fit < length || (fit != length && !keep_file) {
            // The clip first fits the take (a consolidated region must hold whole clips).
            self.fit_clip(conn, i, fit);
        } else if keep_file {
            self.consolidate(conn, i);
        } else {
            t.done = true;
        }
        self.finish_if_landed();
    }

    fn fit_clip(&mut self, conn: &Connection, i: usize, len: i64) {
        let Some(t) = self.plan.as_ref().map(|p| p.tracks[i].clone()) else { return };
        let Some(clip) = t.clip.clone() else { return };
        let c = Change::ClipResize { clip: clip.clone(), track: t.track.clone(), length: len };
        if self.send_edit(conn, "clip.resize", json!({"clip": clip, "length": len}), Req::Fit(i), c, t.add).is_err() {
            if let Some(t) = self.plan.as_mut().map(|p| &mut p.tracks[i]) {
                t.done = true;
            }
        }
    }

    /// Keep plan track `i`'s take as a WAV file: its clip becomes one playing the file.
    fn consolidate(&mut self, conn: &Connection, i: usize) {
        let Some((at, t)) = self.plan.as_ref().map(|p| (p.at, p.tracks[i].clone())) else { return };
        let end = at + t.fit.max(1);
        let mut args = json!({"track": t.track, "start": at, "end": end});
        if let Some(o) = &t.out {
            args["out"] = json!(o);
        }
        let c = Change::ClipConsolidate { track: t.track.clone(), start: at, end };
        if self.send_edit(conn, "clip.consolidate", args, Req::Consolidate(i), c, t.add).is_err() {
            if let Some(t) = self.plan.as_mut().map(|p| &mut p.tracks[i]) {
                t.done = true;
            }
        }
    }

    fn read_devices(&mut self, v: &Value) {
        let i = self.view.input.get_or_insert_with(InputInfo::default);
        i.device = v["current"].as_str().unwrap_or("").to_string();
        i.configured = v["configured"].as_str().unwrap_or("").to_string();
        i.requested = v["requested"].as_str().unwrap_or("").to_string();
        i.fallback = v["fallback"].as_bool().unwrap_or(false);
        i.failure = v["failure_reason"].as_str().unwrap_or("").to_string();
        i.backends = v["devices"].as_array().map(|d| d.iter().filter_map(|x| x["name"].as_str().map(String::from)).collect()).unwrap_or_default();
        if self.view.next_device.as_deref().is_some_and(|d| d == i.device) || i.configured == i.device {
            self.view.next_device = None;
        } else if !i.configured.is_empty() {
            self.view.next_device = Some(i.configured.clone());
        }
        self.bump();
    }

    fn read_input(&mut self, v: &Value) {
        let i = self.view.input.get_or_insert_with(InputInfo::default);
        fill_input(i, v);
        self.bump();
    }

    fn read_state(&mut self, v: &Value) {
        if let Some(i) = self.view.input.as_mut() {
            fill_input(i, &v["input"]);
            i.route_count = v["route_count"].as_i64().unwrap_or(i.route_count);
            i.latency_frames = v["latency_frames"].as_i64().unwrap_or(0);
        }
        let routes = v["routes"].as_array().cloned().unwrap_or_default();
        let mut changed = false;
        for a in self.view.armed.iter_mut() {
            if let Some(r) = routes.iter().find(|r| r["route"].as_i64() == Some(a.route)) {
                let (file, frames, we, ov) = (r["file"].as_str().unwrap_or("").to_string(), r["frames_recorded"].as_i64().unwrap_or(0), r["write_errors"].as_i64().unwrap_or(0), r["overflow_frames"].as_i64().unwrap_or(0));
                if r["armed"] != true {
                    continue;
                }
                if we > a.write_errors {
                    self.notices.push(format!("The engine reports {we} write error(s) on {}'s backup file {file}: the disk may be full or failing. The take in the clip is held in memory until the project is saved", a.name));
                }
                changed |= (a.file != file) | (a.frames != frames) | (a.write_errors != we) | (a.overflow != ov);
                a.file = file;
                a.frames = frames;
                a.write_errors = we;
                a.overflow = ov;
            }
        }
        // Another set of routes is armed than the meters last named: they name the tracks.
        let armed_now = routes.iter().filter(|r| r["armed"] == true).count();
        if armed_now != self.view.armed.len() {
            self.want.meters = true;
        }
        if changed {
            self.bump();
        }
    }

    fn read_meters(&mut self, v: &Value) {
        let list = v["armed"].as_array().cloned().unwrap_or_default();
        let mut next = Vec::new();
        for m in &list {
            let track = m["track"].as_str().unwrap_or("").to_string();
            let route = m["route"].as_i64().unwrap_or(-1);
            let old = self.view.armed.iter().find(|a| a.route == route && a.track == track).cloned();
            let mut a = old.unwrap_or_default();
            a.ui = ui_id(&track);
            a.track = track;
            a.name = m["track_name"].as_str().unwrap_or("").to_string();
            a.route = route;
            a.input_channel = m["input_channel"].as_i64().unwrap_or(0);
            a.level_db = m["peak_db"].as_f64().unwrap_or(-120.0) as f32;
            a.clipped = m["clipped"].as_bool().unwrap_or(false);
            next.push(a);
        }
        let named_before: Vec<(String, i64)> = self.view.armed.iter().map(|a| (a.track.clone(), a.route)).collect();
        let named_now: Vec<(String, i64)> = next.iter().map(|a| (a.track.clone(), a.route)).collect();
        if named_before != named_now {
            self.want.state = true;
        }
        if let Some(i) = self.view.input.as_mut() {
            i.channel_count = v["channel_count"].as_i64().unwrap_or(0);
        }
        if next != self.view.armed {
            self.view.armed = next;
            self.bump();
        }
    }

    fn read_tracks(&mut self, v: &Value) {
        let mut m: Vec<(String, Monitor)> = v["tracks"].as_array().map(|ts| ts.iter().filter_map(|t| Some((t["id"].as_str()?.to_string(), Monitor::parse(t["monitor"].as_str()?)?))).collect()).unwrap_or_default();
        m.sort_by(|a, b| a.0.cmp(&b.0));
        if m != self.view.monitors {
            self.view.monitors = m;
            self.bump();
        }
        // A take whose clip is gone (deleted, or undone) is said once, not hidden.
        let ids: Vec<&str> = v["tracks"].as_array().map(|ts| ts.iter().filter_map(|t| t["id"].as_str()).collect()).unwrap_or_default();
        let mut changed = false;
        for t in self.view.takes.iter_mut() {
            if !ids.contains(&t.track.as_str()) && !matches!(t.state, TakeState::Gone(_)) {
                t.state = TakeState::Gone("its track is no longer in the project (Undo may bring it back)".into());
                changed = true;
            }
        }
        if changed {
            self.bump();
        }
    }

    fn read_offers(&mut self, v: &Value) {
        let offers: Vec<Offer> = v["takes"].as_array().map(|ts| ts.iter().map(|t| Offer {
            take: t["take"].as_str().unwrap_or("").to_string(),
            frames: t["frames_recoverable"].as_i64().unwrap_or(0),
            rate: t["sample_rate"].as_i64().unwrap_or(0),
            channels: t["channels"].as_i64().unwrap_or(0),
            updated: t["updated_utc"].as_str().unwrap_or("").to_string(),
        }).collect()).unwrap_or_default();
        if !offers.is_empty() && !self.seen_offers {
            self.notices.push(format!("{} interrupted recording(s) found on disk (a capture that did not stop cleanly): the Record panel offers each one", offers.len()));
        }
        self.seen_offers = true;
        if offers != self.view.offers {
            self.view.offers = offers;
            self.bump();
        }
    }
}

/// Where takes are kept as files: a folder beside the project file ("<name> takes"), or for a
/// project never saved `ZENE_RUNE_TAKES_DIR`, else `$XDG_STATE_HOME/zene-rune/takes` (never the
/// temporary folder: a take must outlive a reboot). `None` when no folder can be made (the engine
/// then picks its own place).
fn takes_dir(p: &EProject) -> Option<std::path::PathBuf> {
    use std::path::PathBuf;
    let dir = match p.file.as_deref().filter(|f| !f.is_empty()).map(PathBuf::from) {
        Some(f) => {
            let stem = f.file_stem().map(|s| s.to_string_lossy().into_owned()).unwrap_or_else(|| "project".into());
            f.parent()?.join(format!("{stem} takes"))
        }
        None => match std::env::var_os("ZENE_RUNE_TAKES_DIR") {
            Some(d) => PathBuf::from(d),
            None => std::env::var_os("XDG_STATE_HOME").map(PathBuf::from).or_else(|| std::env::var_os("HOME").map(|h| PathBuf::from(h).join(".local/state")))?.join("zene-rune/takes"),
        },
    };
    std::fs::create_dir_all(&dir).ok()?;
    Some(dir)
}

fn file_safe(name: &str) -> String {
    let s: String = name.chars().map(|c| if c.is_alphanumeric() || c == '-' || c == '_' { c } else { '_' }).collect();
    if s.is_empty() { "track".into() } else { s }
}

fn fill_input(i: &mut InputInfo, v: &Value) {
    if !v.is_object() {
        return;
    }
    i.capture_capable = v["capture_capable"].as_bool().unwrap_or(false);
    i.capture_open = v["capture_open"].as_bool().unwrap_or(false);
    i.capture_reason = v["capture_reason"].as_str().unwrap_or("").to_string();
    i.capture_device = v["capture_device"].as_str().unwrap_or("").to_string();
    i.capture_channels = v["capture_channels"].as_i64().unwrap_or(0);
    i.capture_rate = v["capture_rate"].as_i64().unwrap_or(0);
    i.staged = v["input_frames_staged"].as_i64().unwrap_or(0);
    i.wide_staged = v["wide_frames_staged"].as_i64().unwrap_or(0);
    i.recordable_channels = v["recordable_channels"].as_i64().unwrap_or(2);
    i.route_count = v["route_capacity"].as_i64().unwrap_or(i.route_count);
    i.pair = (v["configured"]["left"].as_i64().unwrap_or(0), v["configured"]["right"].as_i64().unwrap_or(1));
}
