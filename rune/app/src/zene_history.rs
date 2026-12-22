//! The engine's journal behind the UI's Undo and Redo (Q050-509).
//!
//! One UI step (an edit, a gesture, a split of three clips) can be several engine commands: a drag
//! of four clips is four `clip.move`s, because the engine has no command that moves a set of clips.
//! The engine journals each command as a step, except that it merges a run of the same command on
//! the same target inside 400 ms (`docs/UNDO-BOUNDS.md` in the engine tree: a burst of nudges is one
//! step). So the UI keeps, per step, the requests it sent ([`History::mark`]), and an Undo sends
//! `control.undo` until the engine reports (`undone_commands`) that it unwound as many commands as
//! the step's accepted requests; a Redo replays as many engine steps as that Undo took. If one engine
//! step unwound more than the UI step held (the engine merged it with the UI step before), the older
//! UI steps it covered are absorbed ([`History::take_absorbed`]) so they are not undone twice.
//!
//! Refused requests are not journalled by the engine and are not counted; an Undo whose requests are
//! still unanswered waits for them. Undo and redo travel as store edits (`Change::Undo`/`Redo`) with
//! the step's edits as hints, so the store knows what to reread beyond the clips their report states.

use std::collections::{HashMap, HashSet, VecDeque};

use serde_json::Value;
use zene_link::Connection;
use zene_link::store::{Change, ProjectStore};

/// Steps and outcomes kept (the oldest go first).
const MAX_STEPS: usize = 512;
const MAX_OUTCOMES: usize = 8192;

#[derive(Default)]
struct Step {
    reqs: Vec<(u64, Change)>,
    /// Engine steps the last undo of this step took (what a redo replays).
    engine_steps: u32,
    /// The UI's name for it (its Undo label).
    label: String,
}

struct Op {
    token: u64,
    redo: bool,
    label: String,
    /// Undo: commands to unwind; redo: engine steps to replay. `None` until known.
    want: Option<u32>,
    done: u32,
    calls: u32,
    in_flight: Option<u64>,
    first_command: Option<String>,
    /// Undo: the commands the step put in the engine's journal, as its events showed (Q050-512);
    /// more exact than the accepted requests (a request answered as refused or as a no-op can
    /// still have been journalled, and counting it short made an undo absorb an older step).
    commands: Option<u32>,
}

#[derive(Default)]
pub struct History {
    open: Vec<(u64, Change)>,
    steps: HashMap<u64, Step>,
    order: VecDeque<u64>,
    undone: HashSet<u64>,
    outcomes: HashMap<u64, bool>,
    outcome_order: VecDeque<u64>,
    next_token: u64,
    queue: VecDeque<Op>,
    absorbed: Vec<u64>,
    messages: Vec<String>,
    /// Undo and redo requests sent (for the measurements).
    pub journal_requests: u64,
    /// Undos and redos the engine finished: (token, redo, steps absorbed), for the journal mirror.
    finished: Vec<(u64, bool, Vec<u64>)>,
}

impl History {
    /// A request the UI sent as an edit.
    pub fn sent(&mut self, id: u64, c: Change) {
        if !matches!(c, Change::Undo { .. } | Change::Redo { .. }) {
            self.open.push((id, c));
        }
    }

    /// The UI step holding request `id` when none of its requests made an engine step (all refused or
    /// found not journalled, W4): nothing for Undo to unwind, so the App drops it.
    pub fn empty_step_of(&self, id: u64) -> Option<u64> {
        let (t, s) = self.steps.iter().find(|(_, s)| s.reqs.iter().any(|(r, _)| *r == id))?;
        s.reqs.iter().all(|(r, _)| self.outcomes.get(r) == Some(&false)).then_some(*t)
    }

    /// A follow-up the store sent for `parent` (a new clip's notes): same step as its parent.
    pub fn followed(&mut self, parent: u64, id: u64, c: Change) {
        if self.open.iter().any(|(r, _)| *r == parent) {
            self.open.push((id, c));
            return;
        }
        if let Some(s) = self.steps.values_mut().find(|s| s.reqs.iter().any(|(r, _)| *r == parent)) {
            s.reqs.push((id, c));
        }
    }

    pub fn outcome(&mut self, id: u64, ok: bool) {
        if self.outcome_order.len() >= MAX_OUTCOMES {
            if let Some(old) = self.outcome_order.pop_front() {
                self.outcomes.remove(&old);
            }
        }
        self.outcomes.insert(id, ok);
        self.outcome_order.push_back(id);
    }

    /// Close the UI step: everything sent since the last mark belongs to it.
    pub fn mark(&mut self) -> u64 {
        self.next_token += 1;
        let t = self.next_token;
        if self.order.len() >= MAX_STEPS {
            if let Some(old) = self.order.pop_front() {
                self.steps.remove(&old);
                self.undone.remove(&old);
            }
        }
        self.steps.insert(t, Step { reqs: std::mem::take(&mut self.open), engine_steps: 0, label: String::new() });
        self.order.push_back(t);
        t
    }

    /// The UI asked to undo (or redo) step `token` (0: a step this UI did not make).
    pub fn request(&mut self, token: u64, redo: bool, label: &str) {
        self.request_counted(token, redo, label, None);
    }
    /// As `request`, with the number of journal commands the step is known to hold.
    pub fn request_counted(&mut self, token: u64, redo: bool, label: &str, commands: Option<u32>) {
        self.queue.push_back(Op { token, redo, label: label.to_string(), want: None, done: 0, calls: 0, in_flight: None, first_command: None, commands });
    }

    pub fn name(&mut self, token: u64, label: &str) {
        if let Some(s) = self.steps.get_mut(&token) {
            s.label = label.to_string();
        }
    }
    pub fn label(&self, token: u64) -> Option<&str> {
        self.steps.get(&token).map(|s| s.label.as_str())
    }
    /// The step a request belongs to: `Some(Some(token))`, `Some(None)` while its step is still
    /// open (a gesture in progress), `None` when it is not this UI's.
    pub fn token_of(&self, req: u64) -> Option<Option<u64>> {
        if self.open.iter().any(|(r, _)| *r == req) {
            return Some(None);
        }
        self.steps.iter().find(|(_, s)| s.reqs.iter().any(|(r, _)| *r == req)).map(|(t, _)| Some(*t))
    }
    /// Step `token` has not fully reached the engine's journal: a request is unanswered, or an
    /// accepted one has not been seen (`seen`) as a journal step yet.
    pub fn unconfirmed(&self, token: u64, seen: impl Fn(u64) -> bool) -> bool {
        let Some(s) = self.steps.get(&token) else { return false };
        s.reqs.iter().any(|(id, _)| match self.outcomes.get(id) {
            None => true,
            Some(true) => !seen(*id),
            Some(false) => false,
        })
    }
    /// Every request of step `token` was answered and the engine took none (refused, or changed
    /// nothing): it is no engine step, and its Undo says so instead of undoing an older one.
    pub fn empty_step(&self, token: u64) -> bool {
        self.accepted(token).is_some_and(|v| v.is_empty())
    }
    /// The newest step not undone (what the UI's Undo would name if the engine has not seen it yet).
    pub fn newest(&self) -> Option<u64> {
        self.order.iter().rev().find(|t| !self.undone.contains(t)).copied()
    }
    pub fn take_finished(&mut self) -> Vec<(u64, bool, Vec<u64>)> {
        std::mem::take(&mut self.finished)
    }

    pub fn take_absorbed(&mut self) -> Vec<u64> {
        std::mem::take(&mut self.absorbed)
    }
    pub fn take_messages(&mut self) -> Vec<String> {
        std::mem::take(&mut self.messages)
    }
    /// An undo or redo is queued or in flight.
    pub fn busy(&self) -> bool {
        !self.queue.is_empty()
    }

    /// The last thing asked for step `token` is an undo the engine has not finished.
    pub fn undo_queued(&self, token: u64) -> bool {
        self.queue.iter().rev().find(|o| o.token == token).is_some_and(|o| !o.redo)
    }
    /// The newest request is an undo of one engine step (not a step of this UI): its name.
    pub fn engine_undo_queued(&self) -> Option<&str> {
        self.queue.back().filter(|o| o.token == 0 && !o.redo).map(|o| o.label.as_str())
    }
    /// The step a redo acts on once the queued undos are done (the newest are undone first).
    pub fn next_redo_queued(&self) -> Option<u64> {
        self.queue.iter().map(|o| o.token).filter(|t| *t != 0 && self.undo_queued(*t)).min()
    }

    /// The step's accepted requests, or `None` while some are unanswered.
    fn accepted(&self, token: u64) -> Option<Vec<Change>> {
        let s = self.steps.get(&token)?;
        let mut out = Vec::new();
        for (id, c) in &s.reqs {
            match self.outcomes.get(id) {
                Some(true) => out.push(c.clone()),
                Some(false) => {}
                None => return None,
            }
        }
        Some(out)
    }

    /// Send the next undo or redo call if one is due. Never waits.
    pub fn pump(&mut self, store: &mut ProjectStore, conn: &Connection) {
        loop {
            let Some(op) = self.queue.front() else { return };
            if op.in_flight.is_some() {
                return;
            }
            let (token, redo) = (op.token, op.redo);
            let hints = if token == 0 { Some(Vec::new()) } else { self.accepted(token) };
            let Some(hints) = hints else { return }; // its requests are still unanswered
            if op.want.is_none() {
                let want = match (token, redo) {
                    (0, _) => 1,
                    (_, false) => op.commands.filter(|n| *n > 0).unwrap_or(hints.len() as u32),
                    (t, true) => self.steps.get(&t).map_or(0, |s| s.engine_steps),
                };
                self.queue.front_mut().unwrap().want = Some(want);
                if want == 0 {
                    let op = self.queue.pop_front().unwrap();
                    self.messages.push(format!("Nothing to {} in the engine for \"{}\": it sent the engine no edit", if redo { "redo" } else { "undo" }, op.label));
                    continue;
                }
            }
            let change = if redo { Change::Redo { hints } } else { Change::Undo { hints } };
            match store.send(conn, change) {
                Ok(id) => {
                    self.journal_requests += 1;
                    self.queue.front_mut().unwrap().in_flight = Some(id);
                }
                Err(_) => return, // backpressure or a dropped connection: again next frame
            }
            return;
        }
    }

    /// The reply to an undo or redo request.
    pub fn on_result(&mut self, id: u64, result: &Result<Value, String>) {
        let Some(op) = self.queue.front_mut().filter(|o| o.in_flight == Some(id)) else { return };
        op.in_flight = None;
        op.calls += 1;
        let what = if op.redo { "Redo" } else { "Undo" };
        let v = match result {
            Ok(v) => v,
            Err(e) => {
                let op = self.queue.pop_front().unwrap();
                self.messages.push(format!("{what} of \"{}\" failed in the engine: {e}", op.label));
                return;
            }
        };
        let did = if op.redo { v["redone"] == true } else { v["undone"] == true };
        if op.first_command.is_none() {
            op.first_command = v["undone_command"].as_str().map(String::from);
        }
        if !did {
            let op = self.queue.pop_front().unwrap();
            self.messages.push(format!("Nothing to {} in the engine (\"{}\")", what.to_lowercase(), op.label));
            return;
        }
        op.done += if op.redo { 1 } else { v["undone_commands"].as_u64().unwrap_or(1) as u32 };
        let want = op.want.unwrap_or(1);
        if op.done < want {
            return; // the next call goes out with the next pump
        }
        let op = self.queue.pop_front().unwrap();
        let absorbed_before = self.absorbed.len();
        if op.redo {
            self.undone.remove(&op.token);
        } else {
            if let Some(s) = self.steps.get_mut(&op.token) {
                s.engine_steps = op.calls;
            }
            self.undone.insert(op.token);
            self.absorb(op.token, op.done.saturating_sub(want));
        }
        self.finished.push((op.token, op.redo, self.absorbed[absorbed_before..].to_vec()));
        let detail = if op.calls > 1 || op.done > 1 { format!(" ({} commands in {} engine steps)", op.done.max(op.calls), op.calls) } else { String::new() };
        let cmd = op.first_command.map(|c| format!(", {c}")).unwrap_or_default();
        self.messages.push(format!("{what} in the engine: {}{cmd}{detail}", op.label));
    }

    /// One engine step unwound `extra` commands more than step `token` held: the engine had merged
    /// it with the UI's earlier steps. Those are undone now; say so, so the UI does not undo them again.
    fn absorb(&mut self, token: u64, mut extra: u32) {
        let Some(pos) = self.order.iter().position(|t| *t == token) else { return };
        for t in self.order.iter().take(pos).rev().copied().collect::<Vec<_>>() {
            if extra == 0 {
                break;
            }
            if self.undone.contains(&t) {
                continue;
            }
            let n = self.accepted(t).map_or(0, |v| v.len() as u32);
            if n == 0 || n > extra {
                break;
            }
            extra -= n;
            self.undone.insert(t);
            self.absorbed.push(t);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_step_counts_only_its_accepted_requests_and_waits_for_unanswered_ones() {
        let mut h = History::default();
        let mv = |c: &str| Change::ClipMove { clip: c.into(), track: "trk-1".into(), to: None, start: 0 };
        h.sent(1, mv("clip-1"));
        h.sent(2, mv("clip-2"));
        h.sent(3, mv("clip-3"));
        let t = h.mark();
        h.outcome(1, true);
        h.outcome(2, false);
        assert_eq!(h.accepted(t), None, "request 3 is unanswered");
        h.outcome(3, true);
        assert_eq!(h.accepted(t).map(|v| v.len()), Some(2), "the refused move is not in the engine's journal");
    }

    #[test]
    fn an_engine_step_that_merged_earlier_ui_steps_absorbs_them() {
        let mut h = History::default();
        let nudge = Change::ClipMove { clip: "clip-1".into(), track: "trk-1".into(), to: None, start: 48 };
        let mut tokens = Vec::new();
        for id in 1..=3 {
            h.sent(id, nudge.clone());
            h.outcome(id, true);
            tokens.push(h.mark());
        }
        h.request(tokens[2], false, "Nudge clips");
        h.queue.front_mut().unwrap().want = Some(1);
        h.queue.front_mut().unwrap().in_flight = Some(99);
        // The engine merged the three nudges (same command, same clip, inside its window): one step.
        h.on_result(99, &Ok(serde_json::json!({"undone": true, "undone_commands": 3, "undone_command": "clip.move"})));
        assert_eq!(h.take_absorbed(), vec![tokens[1], tokens[0]]);
        assert!(h.take_messages()[0].contains("Undo in the engine: Nudge clips"));
    }
}
