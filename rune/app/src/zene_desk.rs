//! The engine side of the desk panels (wave 1, W3); what they show and why is `desk.rs`.
//!
//! - **Reads** are asked for by the panels on screen (`want`, once a frame, from `desk_ui::wants`):
//!   each is sent once, kept as last answered, and asked again only when it went stale. Nothing is
//!   read for a panel that is not shown. At most [`MAX_READS`] are in flight.
//! - **Stale**: any `project_changed` event (this UI's, another connection's, an undo or redo) and
//!   any answered act make every read stale; the old answer stays on screen until the new one comes,
//!   so nothing flickers. Monitor reads (`mixer.send_meters`, `plugin.scan_status`) are also asked
//!   again on a timer while shown ([`PERIODIC`]).
//! - **Acts** are sent in the frame they are made, never waited for; the reply (or the engine's
//!   refusal, said in its own words) is reported once. A journalled act is named in the journal
//!   (`Journal::sent_other`), so Undo shows the panel's name for it.
//! - **A knob being turned** (W19, [`DeskLink::stream`]) sends its values while it moves, as the mixer's
//!   faders do: one request in flight, the newest value waiting and taking the place of an older one. Its
//!   requests are the UI's own step (`zene.rs`: `register_knob`), so a turn that stood still for longer than the
//!   engine's merge window is still undone whole.
//! - **Schemas**: one `control.commands_list` per connection, when a panel first needs it; the
//!   enumerations of the desk's commands are taken from it (`DeskView::choices`).

use std::time::{Duration, Instant};

use serde_json::{Value, json};
use zene_link::{Completion, Connection, LinkError};

use crate::desk::{DeskView, GROUPS, UNJOURNALLED, rkey};

pub const MAX_READS: usize = 8;
/// Monitor reads asked again while shown: (command, period).
/// W9: `pdc.report` too: a chain's latency settles in the engine after the edit that changed it
/// (measured: an impulse response loaded, the report 256 frames later), with no event.
/// What shows knobs a MIDI controller may move.
const KNOB_READS: [&str; 4] = ["track.param_list ", "rack.get_state ", "dsp.get_state ", "songcontroller.list "];

pub const PERIODIC: &[(&str, Duration)] = &[("mixer.send_meters", Duration::from_millis(200)), ("plugin.scan_status", Duration::from_millis(500)), ("pdc.report", Duration::from_millis(1000)),
    // W19: a learn ends with the next controller moved.
    ("midi.learn_get_state", Duration::from_millis(500)),
    // W12: the Studio tab's live states (schedule counters, Link peers, the clock, OSC counters, peers).
    ("livecode.get_state", Duration::from_millis(500)), ("link.get_state", Duration::from_millis(500)), ("clock.get_state", Duration::from_millis(500)),
    ("osc.get_state", Duration::from_millis(1000)), ("collab.get_state", Duration::from_millis(1000)), ("surface.mcu_state", Duration::from_millis(1000)),
    // W16: a running controller script's counters (the Workspace tab's Scripts view).
    ("controller.script_state", Duration::from_millis(1000)),
    // W16: the launcher recorders' and the link audio stream's counters (the Workspace tab's Launcher and Sync views).
    ("session.record_slot_status", Duration::from_millis(1000)), ("session.arrangement_record_status", Duration::from_millis(1000)), ("link.audio_get_state", Duration::from_millis(1000)),
    // W18: another client's time range (measured: `range.set` sends no event), while the Arrange tab's View view is shown.
    ("range.get", Duration::from_millis(1000))];

/// W10: the task indicator's `task.list` is read again on this period only while the last answer had a
/// task running (the engine sends no task event; idle, nothing is polled).
pub const TASK_POLL: Duration = Duration::from_millis(1000);

#[derive(Clone, Copy, Debug, PartialEq)]
enum Fresh {
    Stale,
    InFlight { stale: bool },
    Fresh,
}

#[derive(Default)]
pub struct DeskLink {
    view: DeskView,
    wanted: Vec<(String, Value)>,
    /// Per read key: its freshness and when it was last answered.
    state: Vec<(String, Fresh, Option<Instant>)>,
    reads: Vec<(u64, String)>,
    acts: Vec<(u64, String, String)>,
    queued: Vec<(String, Value, String)>,
    schema_req: Option<u64>,
    schema_gen: Option<u64>,
    /// The enumerations are wanted from the shared catalogue (integration of W1 and W3).
    schema_shared: bool,
    messages: Vec<String>,
    /// Journalled acts sent this frame: (request, command, label), for `Journal::sent_other`.
    steps: Vec<(u64, String, String)>,
    /// Acts the engine refused: their journal names go.
    refused: Vec<u64>,
    /// W19: a turned knob: its value waiting for the answer to the last, the requests in flight, those the UI's
    /// history has not been told of yet, and what became of the answered ones (false: no engine step).
    knob_wait: Option<(&'static str, Value, String)>,
    knob_out: Vec<u64>,
    knob_sent: Vec<(u64, &'static str, Value)>,
    knob_done: Vec<(u64, bool)>,
    /// Requests sent (measurement).
    pub sent: u64,
}

fn sentence(e: &LinkError) -> String {
    match e {
        LinkError::Remote { message, .. } => message.clone(),
        e => e.to_string(),
    }
}

/// The enumerations of the desk's commands in a `control.commands_list` answer.
fn enums_of(v: &Value) -> Vec<(String, Vec<String>)> {
    let mut out = Vec::new();
    for c in v["commands"].as_array().into_iter().flatten() {
        let id = c["id"].as_str().unwrap_or("");
        if !GROUPS.contains(&id.split('.').next().unwrap_or("")) {
            continue;
        }
        for (arg, p) in c["args_schema"]["properties"].as_object().into_iter().flatten() {
            let list = p["enum"].as_array().or(p["items"]["enum"].as_array());
            let vals: Vec<String> = list.into_iter().flatten().filter_map(|x| x.as_str().map(String::from)).collect();
            if !vals.is_empty() {
                out.push((format!("{id}.{arg}"), vals));
            }
        }
    }
    out
}

impl DeskLink {
    pub fn on_new_connection(&mut self) {
        self.reads.clear();
        self.acts.clear();
        self.knob_wait = None;
        self.knob_done.extend(self.knob_out.drain(..).map(|id| (id, false)));
        self.schema_req = None;
        self.schema_shared = false;
        for s in &mut self.state {
            s.1 = Fresh::Stale;
        }
        self.view.pending.clear();
        self.view.version += 1;
    }

    pub fn want(&mut self, wanted: &[(String, Value)]) {
        if self.wanted.as_slice() != wanted {
            self.wanted = wanted.to_vec();
        }
    }

    pub fn act(&mut self, cmd: &str, args: &Value, label: &str) -> Result<(), String> {
        if let Some(why) = crate::desk::refuse(cmd) {
            return Err(why);
        }
        self.queued.push((cmd.to_string(), args.clone(), label.to_string()));
        self.view.pending.push(label.to_string());
        self.view.version += 1;
        Ok(())
    }

    /// W19: a value of a knob being turned (`last`: the turn is over and this value goes at once).
    pub fn stream(&mut self, conn: &Connection, cmd: &'static str, args: Value, label: &str, last: bool) -> Result<(), String> {
        if last || self.knob_out.is_empty() {
            self.knob_wait = None;
            return self.send_knob(conn, cmd, args, label.to_string());
        }
        self.knob_wait = Some((cmd, args, label.to_string()));
        Ok(())
    }

    /// The turn is over: a value still waiting goes now, whatever is in flight.
    pub fn end_stream(&mut self, conn: &Connection) -> Result<(), String> {
        self.knob_wait.take().map_or(Ok(()), |(cmd, args, label)| self.send_knob(conn, cmd, args, label))
    }

    fn send_knob(&mut self, conn: &Connection, cmd: &'static str, args: Value, label: String) -> Result<(), String> {
        let id = conn.send(cmd, args.clone()).map_err(|e| format!("{label}: not sent ({e})"))?;
        self.sent += 1;
        self.view.pending.push(label.clone());
        self.view.version += 1;
        self.acts.push((id, cmd.to_string(), label));
        self.knob_out.push(id);
        self.knob_sent.push((id, cmd, args));
        Ok(())
    }

    pub fn take_knob_sent(&mut self) -> Vec<(u64, &'static str, Value)> {
        std::mem::take(&mut self.knob_sent)
    }
    pub fn take_knob_done(&mut self) -> Vec<(u64, bool)> {
        std::mem::take(&mut self.knob_done)
    }

    /// Everything shown may have changed: ask again (the old answers stay until the new come).
    pub fn invalidate(&mut self) {
        for s in &mut self.state {
            s.1 = match s.1 {
                Fresh::InFlight { .. } => Fresh::InFlight { stale: true },
                _ => Fresh::Stale,
            };
        }
        self.mark();
    }

    /// W17: name the reads that are not fresh in the view (`DeskView::settled`).
    fn mark(&mut self) {
        self.view.rereading = self.state.iter().filter(|s| s.1 != Fresh::Fresh).map(|s| s.0.clone()).collect();
    }

    pub fn on_event(&mut self, ev: &Value) {
        match ev["event"].as_str() {
            Some("project_changed") => self.invalidate(),
            // W19: a MIDI controller moved a knob: what shows knobs is asked again.
            Some("parameter_moved") => {
                for s in self.state.iter_mut().filter(|s| KNOB_READS.iter().any(|c| s.0.starts_with(c))) {
                    s.1 = if matches!(s.1, Fresh::InFlight { .. }) { Fresh::InFlight { stale: true } } else { Fresh::Stale };
                }
                self.mark();
            }
            _ => {}
        }
    }

    fn tasks_running(&self) -> bool {
        self.view.get("task.list", &json!({})).and_then(|v| v["active"].as_i64()).unwrap_or(0) > 0
    }

    /// W10: the library index is followed the same way while its scan runs (`browser.index_status`).
    fn index_running(&self, cmd: &str) -> bool {
        cmd == "browser.index_status" && self.view.get(cmd, &json!({})).is_some_and(|v| v["running"] == true)
    }

    /// W19: a Neural Amp's model loads on a thread of its own and no event says when it is there.
    fn model_loading(&self, key: &str, cmd: &str) -> bool {
        matches!(cmd, "rack.get_state" | "dsp.get_state") && self.view.reads.iter().find(|r| r.0 == key).is_some_and(|r| crate::card_more::loading(&r.1))
    }

    fn due(&self, key: &str, cmd: &str) -> bool {
        let Some(s) = self.state.iter().find(|s| s.0 == key) else { return true };
        match s.1 {
            Fresh::InFlight { .. } => false,
            Fresh::Stale => true,
            Fresh::Fresh => PERIODIC.iter().any(|(c, p)| *c == cmd && s.2.is_none_or(|t| t.elapsed() >= *p)) || ((cmd == "task.list" && self.tasks_running() || self.index_running(cmd) || self.model_loading(key, cmd)) && s.2.is_none_or(|t| t.elapsed() >= TASK_POLL)),
        }
    }

    fn set(&mut self, key: &str, f: Fresh, answered: bool) {
        let at = if answered { Some(Instant::now()) } else { self.state.iter().find(|s| s.0 == key).and_then(|s| s.2) };
        self.state.retain(|s| s.0 != key);
        self.state.push((key.to_string(), f, at));
        self.mark();
    }

    /// Once a frame: send the acts made since the last frame, then the reads that are due.
    pub fn pump(&mut self, conn: &Connection, generation: u64) {
        if self.knob_out.is_empty() {
            if let Err(e) = self.end_stream(conn) {
                self.messages.push(e);
            }
        }
        for (cmd, args, label) in std::mem::take(&mut self.queued) {
            match conn.send(&cmd, args) {
                Ok(id) => {
                    self.sent += 1;
                    if !UNJOURNALLED.contains(&cmd.as_str()) && !cmd.ends_with("get_state") {
                        self.steps.push((id, cmd.clone(), label.clone()));
                    }
                    self.acts.push((id, cmd, label));
                }
                Err(e) => {
                    self.view.pending.retain(|p| *p != label);
                    self.messages.push(format!("{label}: not sent ({e})"));
                }
            }
        }
        // W10's plain reads (time format, ui keys, tasks, record time left) and the Mixer tab's own (the
        // strips' tooltips, view options and which are buses) need no enumerations: the catalogue is read only once a panel wants more.
        let panel = self.wanted.iter().any(|w| !["pdc.report", "window.mixer_view", "bus.list"].contains(&w.0.as_str()) && !crate::w10::PLAIN.contains(&w.0.as_str()));
        if panel && self.schema_gen != Some(generation) && !self.schema_shared {
            // The enumerations, from the engine's catalogue (~0.9 MB) only once a panel is shown. The
            // catalogue is read once, by the generic command surface (W1), and shared: `give_schema`.
            self.schema_shared = true;
            self.schema_gen = Some(generation);
        }
        for (cmd, args) in self.wanted.clone() {
            if self.reads.len() >= MAX_READS {
                break;
            }
            let key = rkey(&cmd, &args);
            if !self.due(&key, &cmd) {
                continue;
            }
            if let Ok(id) = conn.send(&cmd, args) {
                self.sent += 1;
                self.reads.push((id, key.clone()));
                self.set(&key, Fresh::InFlight { stale: false }, false);
            }
        }
    }

    /// Whether the panels wait for the catalogue's enumerations.
    pub fn wants_schema(&self) -> bool {
        self.schema_shared
    }
    /// The shared catalogue answered (`None`: it could not be read; asked again on the next connection).
    pub fn give_schema(&mut self, cat: Option<&crate::surface_model::Catalog>) {
        self.schema_shared = false;
        match cat {
            Some(c) => {
                let v = c.to_value();
                self.view.enums = enums_of(&v);
                self.view.commands = v["commands"].as_array().into_iter().flatten().filter_map(|c| c["id"].as_str().map(String::from)).collect();
            }
            None => self.schema_gen = None,
        }
        self.view.version += 1;
    }

    /// A reply that is this module's; false otherwise.
    pub fn on_completion(&mut self, c: &Completion) -> bool {
        if self.schema_req == Some(c.id) {
            self.schema_req = None;
            match &c.result {
                Ok(v) => self.view.enums = enums_of(v),
                Err(_) => self.schema_gen = None,
            }
            self.view.version += 1;
            return true;
        }
        if let Some(i) = self.reads.iter().position(|r| r.0 == c.id) {
            let (_, key) = self.reads.remove(i);
            let was_stale = matches!(self.state.iter().find(|s| s.0 == key).map(|s| s.1), Some(Fresh::InFlight { stale: true }));
            self.set(&key, if was_stale { Fresh::Stale } else { Fresh::Fresh }, true);
            self.view.reads.retain(|r| r.0 != key);
            self.view.failed.retain(|r| r.0 != key);
            match &c.result {
                Ok(v) => self.view.reads.push((key, v.clone())),
                Err(e) => self.view.failed.push((key, sentence(e))),
            }
            self.view.version += 1;
            return true;
        }
        let Some(i) = self.acts.iter().position(|a| a.0 == c.id) else { return false };
        let (id, _, label) = self.acts.remove(i);
        if let Some(p) = self.view.pending.iter().position(|p| *p == label) {
            self.view.pending.remove(p);
        }
        let knob = self.knob_out.iter().position(|k| *k == id).map(|k| self.knob_out.remove(k)).is_some();
        if knob {
            // The value it has already is answered `changed: false` and is no step of the engine's.
            self.knob_done.push((id, c.result.as_ref().is_ok_and(|v| v["changed"] != false)));
        }
        match &c.result {
            // W19: the step input's cursor kept in step says nothing: the mode's own line stays.
            Ok(_) if knob || label == crate::step_input::LABEL => self.view.last = Some((label, None)),
            Ok(v) => {
                self.messages.push(summary(&label, v));
                self.view.last = Some((label, None));
            }
            Err(e) => {
                let why = sentence(e);
                self.messages.push(format!("{label}: the engine refused it: {why}"));
                self.view.last = Some((label, Some(why)));
                self.refused.push(id);
            }
        }
        self.invalidate();
        self.view.version += 1;
        true
    }

    pub fn take_messages(&mut self) -> Vec<String> {
        std::mem::take(&mut self.messages)
    }
    pub fn take_steps(&mut self) -> Vec<(u64, String, String)> {
        std::mem::take(&mut self.steps)
    }
    pub fn take_refused(&mut self) -> Vec<u64> {
        std::mem::take(&mut self.refused)
    }

    pub fn view(&self) -> &DeskView {
        &self.view
    }

    /// Acts unanswered, the schemas, and reads of something not shown yet (a monitor read of a
    /// value already shown is not waited for: it repeats while its panel is open).
    pub fn busy(&self) -> bool {
        let first = |k: &String| !self.view.reads.iter().any(|r| r.0 == *k) && !self.view.failed.iter().any(|r| r.0 == *k);
        !self.acts.is_empty() || self.knob_wait.is_some() || !self.queued.is_empty() || self.schema_req.is_some() || self.schema_shared || self.reads.iter().any(|r| first(&r.1) || !PERIODIC.iter().any(|(c, _)| r.1.starts_with(c)))
    }
}

/// The status line for an answered act: its name and what the engine said that matters.
fn summary(label: &str, v: &Value) -> String {
    let mut s = label.to_string();
    if v["warning"].as_str().is_some_and(|w| !w.is_empty()) {
        s.push_str(&format!(": {}", v["warning"].as_str().unwrap_or("")));
    }
    let missing = v["missing_channels"].as_i64().unwrap_or(0) + v["missing_sends"].as_i64().unwrap_or(0);
    if missing > 0 {
        s.push_str(&format!(" ({missing} channel(s) or send(s) no longer exist and were skipped)"));
    }
    // W9: a Recorder's take (`plugin.record`): the only place the engine says whether it records.
    if let (Some(rec), Some(take)) = (v["recording"].as_bool(), v["take"].as_str()) {
        s.push_str(&if rec { format!(": recording to {take}") } else { format!(": stopped, {} frames in {take}", v["frames"]) });
    }
    if let Some(n) = v["note"].as_str().filter(|n| n.contains("NEXT scan")) {
        s.push_str(&format!(". {}", n.split(':').next().unwrap_or(n)));
    }
    s
}
