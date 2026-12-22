//! The engine side of `tools.rs` (wave 1, W4): reads the views the UI shows, keeps them current
//! from events and the UI's own edits, and sends the edits and commands it asks for.
//!
//! - **Reads** are sent without waiting, at most `MAX_READS` at a time, each view once until an
//!   event of one of its groups, an undo or redo, a replaced project or an own edit marks it stale.
//!   Views that move without an event (a launcher cell starting, the tuner) are polled while shown.
//! - **Edits** go through the store as `Change::Op` (the history counts them; the clip's notes
//!   are reread at the reply); a `select` first sends `note.select` (the engine's view state, not
//!   journalled: measured, `control.undo_depth` unchanged).
//! - **Commands the engine does not journal** go straight on the connection; their answer is kept
//!   (`ToolsView::last`) and a refusal is said in the engine's words.

use std::collections::{HashMap, HashSet};
use std::time::Instant;

use serde_json::{Value, json};
use zene_link::store::{Change, Scope};
use zene_link::{Completion, Connection};

use crate::tools::{Got, ToolAsk, ToolEdit, ToolKey, ToolsView};
use crate::zene::ZeneEngine;

const MAX_READS: usize = 6;

#[derive(Default)]
pub struct ToolsLink {
    pub view: ToolsView,
    want: Vec<ToolKey>,
    inflight: HashMap<u64, ToolKey>,
    read_at: HashMap<ToolKey, Instant>,
    /// Store edits (request id) and the views their reply makes stale.
    edits: HashMap<u64, (&'static str, Vec<ToolKey>)>,
    /// Plain commands in flight: (command, views to read again).
    dos: HashMap<u64, (&'static str, Vec<ToolKey>)>,
    selects: HashSet<u64>,
    /// `control.undo_depth` read just before and just after each edit (one connection runs requests
    /// in order): an edit the engine did not journal (it changed nothing: measured for transforms
    /// with nothing to do, though `groove.quantize` journals even then) must not count as a UI undo
    /// step. probe id -> (edit id, true for the read after).
    probes: HashMap<u64, (u64, bool)>,
    depths: HashMap<u64, (Option<i64>, Option<i64>)>,
    /// Edits found to have made no engine step (for the history and the journal mirror).
    noops: Vec<u64>,
    /// W14: edits that write inside an open undo step (a live take's later notes): no new step, yet a change.
    in_step: HashSet<u64>,
    /// W18: edits whose own answer said why nothing changed (`range.consolidate`).
    explained: HashSet<u64>,
    /// W14: edits answered in the same frame as their outcome (an edit that made no step is): the
    /// command of each, so its reply is still shown.
    settled: HashMap<u64, &'static str>,
    /// Edits the engine refused: their depth probes say nothing more (the refusal was said).
    refused: HashSet<u64>,
    messages: Vec<String>,
    pub requests: u64,
}

/// A short sentence of what an edit's reply reports (the counts the engine gives).
pub fn summary(cmd: &str, v: &Value) -> String {
    if let Some(s) = crate::w18_tools::said(cmd, v) {
        return s;
    }
    const COUNTS: &[(&str, &str)] = &[
        ("notes_changed", "notes changed"), ("edited", "notes edited"), ("added", "added"), ("removed", "removed"), ("inverted", "notes inverted"),
        ("moved", "notes moved"), ("changed", "changed"), ("created", "created"), ("count", "notes"), ("snapped", "notes moved into the scale"),
        ("quantised", "notes quantised"), ("selected", "selected"), ("generated", "notes generated"),
    ];
    let parts: Vec<String> = COUNTS.iter().filter_map(|(k, w)| v[*k].as_i64().map(|n| format!("{n} {w}"))).take(2).collect();
    if parts.is_empty() { format!("{cmd}: done") } else { format!("{cmd}: {}", parts.join(", ")) }
}

/// Remember an edit until its depth probes are answered (bounded: an edit that made a step never asks).
fn keep(set: &mut HashSet<u64>, id: u64) {
    if set.len() > 64 {
        set.clear();
    }
    set.insert(id);
}

impl ToolsLink {
    pub fn busy(&self) -> bool {
        !self.inflight.is_empty() || !self.edits.is_empty() || !self.dos.is_empty() || !self.selects.is_empty() || !self.probes.is_empty()
            || self.want.iter().any(|k| !self.view.errors.contains_key(k) && self.view.got.get(k).is_none_or(|g| g.stale))
    }
    pub fn take_messages(&mut self) -> Vec<String> {
        std::mem::take(&mut self.messages)
    }
    /// A new connection (a reconnect or another engine): every view is read again.
    pub fn connected(&mut self) {
        self.inflight.clear();
        self.edits.clear();
        self.dos.clear();
        self.selects.clear();
        self.probes.clear();
        self.depths.clear();
        self.in_step.clear();
        self.explained.clear();
        self.refused.clear();
        for g in self.view.got.values_mut() {
            g.stale = true;
        }
        self.view.errors.clear();
        self.view.version += 1;
    }
    fn stale(&mut self, keys: &[ToolKey]) {
        for k in keys {
            if let Some(g) = self.view.got.get_mut(k) {
                g.stale = true;
            }
            self.view.errors.remove(k);
        }
    }
    fn stale_where(&mut self, f: impl Fn(&ToolKey) -> bool) {
        let keys: Vec<ToolKey> = self.view.got.keys().chain(self.view.errors.keys()).filter(|k| f(k)).cloned().collect();
        self.stale(&keys);
    }
    /// Events: a project change of a view's groups, an undo or redo, a replaced project.
    pub fn on_events(&mut self, evs: &[Value]) {
        for ev in evs {
            let cmd = ev["command"].as_str().unwrap_or("");
            let kind = ev["event"].as_str().unwrap_or("");
            if kind != "project_changed" {
                continue;
            }
            let group = cmd.split('.').next().unwrap_or("");
            if matches!(cmd, "control.undo" | "control.redo" | "control.history_jump") || group == "project" || ev["kind"].as_str().is_some_and(|k| k != "edit") {
                self.stale_where(|k| !k.groups().is_empty());
            } else {
                self.stale_where(|k| k.groups().contains(&group));
            }
        }
    }
    /// A store edit was answered.
    pub fn outcome(&mut self, id: u64, err: Option<&str>) {
        if let Some((cmd, keys)) = self.edits.remove(&id) {
            self.stale(&keys);
            if err.is_none() {
                if self.settled.len() > 64 {
                    self.settled.clear();
                }
                self.settled.insert(id, cmd);
            }
            if err.is_some() {
                self.refused.insert(id);
                self.depths.remove(&id);
            }
        }
    }
    pub fn command_reply(&mut self, id: u64, v: &Value) {
        if let Some(cmd) = self.edits.get(&id).map(|e| e.0).or_else(|| self.settled.remove(&id)) {
            self.messages.push(summary(cmd, v));
            if matches!(cmd, "note.record_on" | "note.record_off") {
                keep(&mut self.in_step, id);
            }
            if cmd == "range.consolidate" {
                keep(&mut self.explained, id);
            }
            self.view.last.insert(cmd, v.clone());
            self.view.version += 1;
        }
    }
    /// Edits that made no engine step and were not refused (call after the frame's outcomes: a
    /// probe's answer can come in the same batch as the refusal it follows).
    pub fn take_noops(&mut self) -> Vec<u64> {
        let refused = std::mem::take(&mut self.refused);
        let mut out: Vec<u64> = std::mem::take(&mut self.noops).into_iter().filter(|id| !refused.contains(id)).collect();
        if !out.is_empty() {
            let inside = out.iter().all(|id| self.in_step.contains(id));
            let explained = out.iter().all(|id| self.explained.contains(id));
            if !explained {
                self.messages.push(if inside { "Written inside the take's undo step (no new step)" } else { "The engine changed nothing, so there is no undo step for it" }.into());
            }
        }
        // An edit's answer and its second depth probe can come in different frames, so only the
        // edits settled here are forgotten.
        for id in &out {
            self.in_step.remove(id);
            self.explained.remove(id);
        }
        // A refused edit made no step either: its UI step goes too (the refusal was said).
        out.extend(refused);
        out
    }
    pub fn on_completion(&mut self, c: &Completion) -> bool {
        if let Some((edit, after)) = self.probes.remove(&c.id) {
            let n = c.result.as_ref().ok().map(|v| v["depth"].as_i64().unwrap_or(0) + v["evicted"].as_i64().unwrap_or(0));
            let d = self.depths.entry(edit).or_default();
            if after { d.1 = n } else { d.0 = n }
            if let (Some(a), Some(b)) = *d {
                self.depths.remove(&edit);
                if a == b {
                    self.noops.push(edit);
                }
            } else if n.is_none() {
                self.depths.remove(&edit);
            }
            return true;
        }
        if let Some(k) = self.inflight.remove(&c.id) {
            match &c.result {
                Ok(v) => {
                    self.view.got.insert(k.clone(), Got { value: v.clone(), stale: false });
                    self.view.errors.remove(&k);
                }
                Err(e) => {
                    self.view.errors.insert(k, e.to_string());
                }
            }
            self.view.version += 1;
            return true;
        }
        if let Some((cmd, keys)) = self.dos.remove(&c.id) {
            match &c.result {
                Ok(v) => {
                    self.view.last.insert(cmd, v.clone());
                    // W14: what the single-note audition holds now, whichever of the two answered last.
                    if cmd.starts_with("note.audition_") {
                        self.view.last.insert("note.audition", v.clone());
                    }
                }
                Err(e) => {
                    self.messages.push(format!("The engine refused {cmd}: {e}"));
                    *self.view.refusals.entry(cmd).or_default() += 1;
                }
            }
            self.stale(&keys);
            self.view.version += 1;
            return true;
        }
        if self.selects.remove(&c.id) {
            if let Err(e) = &c.result {
                self.messages.push(format!("The engine refused note.select: {e}"));
            }
            return true;
        }
        false
    }
}

impl ZeneEngine {
    /// The request that reads `k` (engine ids), or why it cannot be sent yet.
    fn tool_request(&self, k: &ToolKey) -> Result<(&'static str, Value), String> {
        let clip = |c| self.engine_clip(c).filter(|id| !id.starts_with('~')).map(String::from).ok_or_else(|| "the clip is not named by the engine yet".to_string());
        let track = |t| self.engine_track(t).filter(|id| !id.starts_with('~')).map(String::from).ok_or_else(|| "the track is not named by the engine yet".to_string());
        Ok(match k {
            ToolKey::Schemas => ("control.commands_list", json!({})),
            ToolKey::NoteRows(c) => ("note.list", json!({"clip": clip(*c)?})),
            ToolKey::Scale(None) => ("scale.get_state", json!({})),
            ToolKey::Scale(Some(c)) => ("scale.get_state", json!({"clip": clip(*c)?})),
            ToolKey::ScaleList => ("scale.list", json!({})),
            ToolKey::ChordShapes => ("scale.list", json!({"include_chords": true})),
            ToolKey::Steps(c, st) => ("note.step_get_state", json!({"clip": clip(*c)?, "step_ticks": st})),
            ToolKey::KeyNames(t) => ("key_names.get", json!({"track": track(*t)?})),
            ToolKey::Controllers(c) => ("clip.controllers_get", json!({"clip": clip(*c)?})),
            ToolKey::PitchCurve(c, n) => ("note.pitch_curve_get", json!({"clip": clip(*c)?, "note": format!("note-{n}")})),
            ToolKey::Expression(c, n) => ("note.expression_get", json!({"clip": clip(*c)?, "note": format!("note-{n}")})),
            ToolKey::ExprStream(c, n) => ("note.expression_stream_get", json!({"clip": clip(*c)?, "note": format!("note-{n}")})),
            ToolKey::Chords => ("chord.get_state", json!({})),
            ToolKey::Progressions => ("chord.progression_list", json!({})),
            ToolKey::Grooves => ("groove.list", json!({})),
            ToolKey::Session => ("session.get_state", json!({})),
            ToolKey::Patterns => ("session.pattern_list", json!({})),
            ToolKey::Follow => ("session.follow_get_state", json!({})),
            ToolKey::Setlist => ("session.setlist", json!({})),
            ToolKey::Mts => ("mts.get_state", json!({})),
            ToolKey::Tuner => ("tuner.get_state", json!({})),
            ToolKey::W7(w) => return w.request(clip, track),
        })
    }

    /// Once a frame: read what is wanted and unknown, stale or due.
    pub fn pump_tools(&mut self, conn: &Connection) {
        self.tools.view.pending = self.tools.busy();
        let want = self.tools.want.clone();
        for k in want {
            if self.tools.inflight.len() >= MAX_READS {
                break;
            }
            if self.tools.inflight.values().any(|x| *x == k) || self.tools.view.errors.contains_key(&k) {
                continue;
            }
            let poll = k.poll_ms();
            let due = match self.tools.view.got.get(&k) {
                None => true,
                Some(g) if g.stale => true,
                Some(_) => poll > 0 && self.tools.read_at.get(&k).is_none_or(|t| t.elapsed().as_millis() as u64 >= poll),
            };
            if !due {
                continue;
            }
            if k == ToolKey::Schemas {
                // The one control.commands_list a connection reads is the command surface's (W1): the
                // argument schemas come from it, in the reply's shape (`Catalog::to_value`).
                let _ = self.surface.ask(crate::surface::SurfaceAsk::Catalog, |_| false);
                match &self.surface.view.catalog {
                    crate::surface::CatalogState::Ready(c) => {
                        self.tools.view.got.insert(k, crate::tools::Got { value: c.to_value(), stale: false });
                        self.tools.view.version += 1;
                    }
                    crate::surface::CatalogState::Failed(e) => {
                        self.tools.view.errors.insert(k, e.clone());
                    }
                    _ => {}
                }
                continue;
            }
            let Ok((cmd, args)) = self.tool_request(&k) else { continue };
            if let Ok(id) = conn.send(cmd, args) {
                self.tools.inflight.insert(id, k.clone());
                self.tools.read_at.insert(k, Instant::now());
                self.tools.requests += 1;
            }
        }
    }

    fn tool_edit(&mut self, conn: &Connection, mut e: ToolEdit) -> Result<String, String> {
        let named = |id: Option<&str>, what: &str| id.filter(|x| !x.starts_with('~')).map(String::from).ok_or(format!("the {what} is not named by the engine yet; try again in a moment"));
        let clip = match e.clip { Some(c) => Some(named(self.engine_clip(c), "clip")?), None => None };
        if !e.args.is_object() {
            e.args = json!({});
        }
        if let Some(c) = &clip {
            e.args["clip"] = json!(c);
        }
        if let Some(t) = e.track {
            e.args["track"] = json!(named(self.engine_track(t), "track")?);
        }
        let note_id = |n: u32| -> Result<String, String> { if n >= crate::zene::LOCAL_BASE { Err("that note is not named by the engine yet; try again in a moment".into()) } else { Ok(format!("note-{n}")) } };
        if let Some(n) = e.note {
            e.args["note"] = json!(note_id(n)?);
        }
        if let Some(ns) = &e.notes {
            e.args["notes"] = json!(ns.iter().map(|n| note_id(*n)).collect::<Result<Vec<_>, _>>()?);
        }
        if let (Some(sel), Some(c)) = (&e.select, &clip) {
            let ids = sel.iter().map(|n| note_id(*n)).collect::<Result<Vec<_>, _>>()?;
            let id = conn.send("note.select", json!({"clip": c, "notes": ids})).map_err(|x| format!("not sent: {x}"))?;
            self.tools.selects.insert(id);
        }
        let mut scopes = match (e.notes_of, &clip) {
            (Some(_), Some(c)) => vec![Scope::Notes(c.clone())],
            _ => Vec::new(),
        };
        scopes.extend(e.scopes.iter().cloned());
        let mut refresh = e.refresh.clone();
        if let Some(c) = e.notes_of {
            refresh.extend([ToolKey::NoteRows(c), ToolKey::Scale(Some(c))]);
            refresh.extend(self.tools.view.got.keys().filter(|k| matches!(k, ToolKey::Steps(x, _) | ToolKey::PitchCurve(x, _) | ToolKey::Expression(x, _) | ToolKey::ExprStream(x, _) | ToolKey::Controllers(x) if *x == c)).cloned().collect::<Vec<_>>());
        }
        let before = conn.send("control.undo_depth", json!({})).ok();
        let id = self.send_change(conn, Change::Op { cmd: e.cmd, args: e.args, report: false, scopes })?;
        let after = conn.send("control.undo_depth", json!({})).ok();
        if let (Some(b), Some(a)) = (before, after) {
            self.tools.probes.insert(b, (id, false));
            self.tools.probes.insert(a, (id, true));
        }
        self.tools.edits.insert(id, (e.cmd, refresh));
        self.tools.requests += 1;
        Ok(format!("{}: sent", e.cmd))
    }

    /// An ask from the UI (see `tools.rs`).
    pub fn tool_impl(&mut self, ask: ToolAsk) -> Result<String, String> {
        match ask {
            ToolAsk::Want(keys) => {
                self.tools.want = keys;
                Ok(String::new())
            }
            ToolAsk::Refresh(k) => {
                self.tools.stale(std::slice::from_ref(&k));
                Ok(String::new())
            }
            ToolAsk::Edit(e) => {
                let conn = self.session.connection().cloned().ok_or("the engine is not connected")?;
                self.tool_edit(&conn, e)
            }
            ToolAsk::Do { cmd, args, refresh } => {
                let conn = self.session.connection().cloned().ok_or("the engine is not connected")?;
                let id = conn.send(cmd, args).map_err(|x| format!("not sent: {x}"))?;
                self.tools.dos.insert(id, (cmd, refresh));
                self.tools.requests += 1;
                Ok(String::new())
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_note_inside_a_take_is_said_so_when_its_depth_probe_comes_a_frame_later() {
        let depth = |id| Completion { id, cmd: "control.undo_depth".into(), result: Ok(json!({"depth": 4, "evicted": 0})), elapsed: Default::default() };
        let mut t = ToolsLink::default();
        t.edits.insert(2, ("note.record_on", vec![]));
        t.probes.insert(1, (2, false));
        t.probes.insert(3, (2, true));
        assert!(t.on_completion(&depth(1)));
        t.outcome(2, None);
        t.command_reply(2, &json!({}));
        assert!(t.take_noops().is_empty(), "the probe after it is still under way");
        t.take_messages();
        assert!(t.on_completion(&depth(3)));
        assert_eq!(t.take_noops(), [2]);
        assert_eq!(t.take_messages(), ["Written inside the take's undo step (no new step)"]);
        assert!(t.in_step.is_empty(), "a settled edit is forgotten");
    }
}
