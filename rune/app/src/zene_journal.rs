//! The engine's journal as the Undo and Redo controls show it (Q050-512).
//!
//! The engine keeps one undo stack for every client (`control.undo_depth`: depth, redo depth, the
//! 100-step bound, evictions). It does not say whose each step is, so this mirror rebuilds the
//! order from the `project_changed` events (which arrive in the journal's order): an event that
//! matches a request this UI sent is the UI's step (named as the UI named it, and undone whole by
//! `zene_history.rs`), anything else is another connection's (named after its command, undone one
//! engine step at a time). A run the engine merges (same command, same target, inside its 400 ms
//! window, `docs/UNDO-BOUNDS.md`) is merged here too. The engine's own counts stay the authority:
//! Undo and Redo are offered when `can_undo`/`can_redo` say so. Counts read before the newest event or
//! completion are stale; until the next read the mirror decides, in both directions.
//!
//! Measured on `0.4.0-alpha.8818` (see `rune/README.md`) and decided here:
//! - `transport.seek` is a journal step: a ruler click is undoable, and is named as a play-head move.
//! - `project.save` is a file-level record on top of the journal: undoing a file's FIRST save is
//!   refused (`irreversible`, while `can_undo` still says true), and undoing a later save puts the
//!   previous revision back on disk, records that as a new step and leaves the session and its
//!   `modified: false` as they were. Neither undoes an edit, so Undo is not offered across a save:
//!   the UI says it stops there. Redo of steps undone before the save is unaffected.
//! - `project.open`/`project.new` empty the journal; an open over unsaved changes leaves one step
//!   that puts the displaced session back ("Undo Open"). `revisions.restore {reload: true}` always leaves one,
//!   which puts the file back too (measured on `688da601a9`).

use std::collections::{HashSet, VecDeque};
use std::time::{Duration, Instant};

use serde_json::{Value, json};
use zene_link::{Completion, Connection};

use crate::project_file::{HistoryInfo, UndoTarget};
use crate::zene_history::History;

/// Commands that replace the session (and so empty the engine's journal).
const REPLACES: &[&str] = &["project.open", "project.new", "project.new_document", "project.switch", "project.alternative_switch"];
/// File-level records the engine's undo does not undo as an edit.
const SAVES: &[&str] = &["project.save", "project.save_version"];

#[derive(Clone, Debug, PartialEq)]
enum What {
    /// This UI's requests (their ids), one UI step or part of one.
    Own(Vec<u64>),
    /// Another connection's step (or the engine interface's).
    Other,
    /// This UI's seek (a ruler click).
    Seek,
    Save,
}

#[derive(Clone, Debug)]
struct Entry {
    what: What,
    label: String,
    cmd: String,
    target: String,
    at: Instant,
}

/// The engine's own counts (`control.undo_depth`).
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Depth {
    pub depth: u32,
    pub redo_depth: u32,
    pub can_undo: bool,
    pub can_redo: bool,
    pub cap: u32,
    pub evicted: u32,
}

pub struct Journal {
    stack: Vec<Entry>,
    redo: Vec<Entry>,
    /// This UI's sent requests whose journal events are still to come: (command, target, request).
    expect: VecDeque<(String, String, u64)>,
    /// This UI's seeks still to be announced.
    seeks: u32,
    /// This UI's undo and redo calls whose events are still to come.
    own_moves: u32,
    /// Requests seen as journal steps (for "has this step reached the engine yet").
    seen: HashSet<u64>,
    pub depth: Option<Depth>,
    read: Option<u64>,
    /// Something changed after the read in flight was sent: its counts may predate it.
    read_stale: bool,
    dirty: bool,
    coalesce: Vec<String>,
    window: Duration,
    /// The session was replaced by an open: the step the engine may have kept for it is named so.
    /// The command whose replaced session may be the journal's one step.
    replaced_by: Option<&'static str>,
    /// Undone steps the engine holds that this mirror does not know (made before a reconnect or a
    /// jump), as its last counts said.
    redo_unknown: u32,
    /// `control.undo_depth` reads sent (measurements).
    pub reads: u64,
    /// Engine steps this UI sent outside its history (`sent_other`): (command, request, name).
    named: VecDeque<(String, u64, String)>,
}

impl Default for Journal {
    fn default() -> Self {
        Journal {
            stack: Vec::new(),
            redo: Vec::new(),
            expect: VecDeque::new(),
            seeks: 0,
            own_moves: 0,
            seen: HashSet::new(),
            depth: None,
            read: None,
            read_stale: false,
            dirty: true,
            coalesce: ["clip.move", "clip.resize", "mixer.set_pan", "mixer.set_volume", "plugin.param_set", "arrangement.nudge", "chord.set", "mixer.console_strip", "rack.macro_set", "rack.macro_set_pair"].map(String::from).to_vec(),
            window: Duration::from_millis(400),
            replaced_by: None,
            redo_unknown: 0,
            reads: 0,
            named: VecDeque::new(),
        }
    }
}

/// The object a command acts on, as its arguments name it.
fn target(args: &Value) -> String {
    ["clip", "track", "channel", "target"].iter().find_map(|k| args[*k].as_str()).unwrap_or("").to_string()
}

/// A command as a step's name.
pub fn humanize(cmd: &str) -> String {
    let known = match cmd {
        "track.add" => "Add Track",
        "track.remove" => "Delete Track",
        "track.rename" => "Rename Track",
        "track.set_mute" => "Mute Track",
        "track.set_solo" => "Solo Track",
        "track.set_color" => "Track Colour",
        "track.set_mixer_channel" => "Route Track",
        "clip.add" => "Add Clip",
        "clip.move" => "Move Clip",
        "clip.resize" => "Resize Clip",
        "clip.trim" => "Trim Clip",
        "clip.split" => "Split Clip",
        "clip.duplicate" => "Duplicate Clip",
        "clip.delete" => "Delete Clip",
        "clip.rename" => "Rename Clip",
        "clip.set_gain" => "Clip Gain",
        "clip.set_mute" => "Mute Clip",
        "clip.import_file" => "Import Audio",
        "note.add" | "note.add_many" => "Add Notes",
        "note.edit" => "Edit Notes",
        "note.remove" | "note.remove_many" => "Delete Notes",
        "transport.set_tempo" => "Set Tempo",
        "transport.loop_set" => "Set Loop",
        "transport.seek" => "Play-Head Move",
        "mixer.set_volume" => "Set Volume",
        "mixer.set_pan" => "Set Pan",
        "mixer.set_many" => "Mixer Mute/Solo",
        "mixer.add_channel" => "Add Mixer Channel",
        "mixer.remove_channel" => "Remove Mixer Channel",
        "mixer.rename_channel" => "Rename Channel",
        "plugin.load" => "Insert Effect",
        "plugin.unload" => "Remove Effect",
        "plugin.bypass" => "Bypass Effect",
        "plugin.move" => "Move Effect",
        "plugin.param_set" => "Set Effect Parameter",
        "browser.load" => "Load Preset",
        "export.preset_apply" => "Render Preset",
        "project.open" => "Open (puts back the session it replaced)",
        "revisions.restore" => "Restore Revision (puts back the file, and the session a reopen replaced)",
        "project.restore_revision" => "Restore Revision (file on disk)",
        _ => "",
    };
    if known.is_empty() { cmd.to_string() } else { known.to_string() }
}

fn pending_unconfirmed(own_top: Option<u64>, history: &History, j: &Journal) -> bool {
    own_top.is_some_and(|t| history.unconfirmed(t, |id| j.was_seen(id)))
}

impl Journal {
    /// A request this UI sent as an edit (its events will name it).
    pub fn sent(&mut self, id: u64, cmd: &str, args: &Value) {
        if self.expect.len() >= 4096 {
            self.expect.pop_front();
        }
        self.expect.push_back((cmd.to_string(), target(args), id));
        self.touch();
    }
    /// A request this UI sent that the engine journals but the UI's own history does not hold (a
    /// render preset, Q050-513): its step is undone one engine step at a time, named `label`.
    pub fn sent_other(&mut self, id: u64, cmd: &str, label: &str) {
        if self.named.len() >= 64 {
            self.named.pop_front();
        }
        self.named.push_back((cmd.to_string(), id, label.to_string()));
        self.touch();
    }
    /// The engine refused a request named with `sent_other`: its name goes (W3, the desk panels).
    pub fn unname(&mut self, id: u64) {
        self.named.retain(|n| n.1 != id);
    }
    /// The engine refused request `id`: no journal step will come for it.
    pub fn refused(&mut self, id: u64) {
        self.expect.retain(|e| e.2 != id);
    }
    /// This UI sent a seek.
    pub fn seek_sent(&mut self) {
        self.seeks += 1;
    }
    /// This UI sent `n` undo or redo calls.
    pub fn moves_sent(&mut self, n: u32) {
        self.own_moves += n;
        if n > 0 {
            self.touch();
        }
    }
    /// Something may have changed the journal: read the engine's counts again (once in flight).
    pub fn touch(&mut self) {
        self.dirty = true;
        self.read_stale |= self.read.is_some();
    }
    /// The link may have missed events (a reconnect): the order is no longer known.
    pub fn forget(&mut self) {
        *self = Journal { coalesce: std::mem::take(&mut self.coalesce), reads: self.reads, ..Journal::default() };
    }
    /// The mirror in words (diagnostics and test messages): newest last.
    pub fn describe(&self) -> String {
        let one = |e: &Entry| format!("{:?}:{}", e.what, if e.label.is_empty() { e.cmd.as_str() } else { e.label.as_str() });
        format!("undo [{}] redo [{}] engine {:?} expect {}", self.stack.iter().map(one).collect::<Vec<_>>().join(", "), self.redo.iter().map(one).collect::<Vec<_>>().join(", "), self.depth, self.expect.len())
    }
    pub fn was_seen(&self, req: u64) -> bool {
        self.seen.contains(&req)
    }

    /// A new step was made: the engine dropped every undone one.
    fn drop_redo(&mut self) {
        self.redo.clear();
        self.redo_unknown = 0;
    }

    fn push(&mut self, e: Entry) {
        if e.what != What::Save {
            self.drop_redo();
        }
        if let Some(top) = self.stack.last_mut() {
            let same = top.cmd == e.cmd && top.target == e.target && self.coalesce.contains(&e.cmd) && e.at.duration_since(top.at) < self.window;
            match (&mut top.what, &e.what) {
                (What::Own(a), What::Own(b)) if same || a.is_empty() => {
                    a.extend(b.iter().copied());
                    top.at = e.at;
                    return;
                }
                (What::Other, What::Other) if same => {
                    top.at = e.at;
                    return;
                }
                _ => {}
            }
        }
        if self.stack.len() >= 512 {
            self.stack.remove(0);
        }
        self.stack.push(e);
    }

    /// One `project_changed` event (in the engine's order). `history` names this UI's steps.
    pub fn on_event(&mut self, ev: &Value, history: &History) {
        if ev["event"] != "project_changed" {
            return;
        }
        self.touch();
        let cmd = ev["command"].as_str().unwrap_or("").to_string();
        let kind = ev["kind"].as_str().unwrap_or("edit");
        if kind == "undo" || kind == "redo" {
            if self.own_moves > 0 {
                self.own_moves -= 1;
            } else if kind == "undo" {
                // Another connection undid the newest step.
                if let Some(e) = self.stack.pop() {
                    self.redo.push(e);
                }
            } else if let Some(e) = self.redo.pop() {
                self.stack.push(e);
            } else {
                self.redo_unknown = self.redo_unknown.saturating_sub(1);
            }
            return;
        }
        // Edit events that are no journal step (one rule for every path: `step_rules`).
        if !crate::step_rules::event_is_step(&cmd) {
            return;
        }
        let restore = cmd == "revisions.restore" && ev["args"]["reload"] == true;
        if restore || REPLACES.contains(&cmd.as_str()) {
            self.stack.clear();
            self.drop_redo();
            self.expect.clear();
            self.replaced_by = match cmd.as_str() {
                "project.open" | "project.alternative_switch" => Some("project.open"),
                _ => restore.then_some("revisions.restore"),
            };
            return;
        }
        let at = Instant::now();
        let tgt = target(&ev["args"]);
        if SAVES.contains(&cmd.as_str()) {
            let file = ev["args"]["path"].as_str().map(|p| std::path::Path::new(p).file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default());
            let label = file.filter(|f| !f.is_empty()).map_or("Save".to_string(), |f| format!("Save ({f})"));
            self.push(Entry { what: What::Save, label, cmd, target: tgt, at });
            return;
        }
        if cmd == "transport.seek" && self.seeks > 0 {
            self.seeks -= 1;
            self.push(Entry { what: What::Seek, label: humanize(&cmd), cmd, target: tgt, at });
            return;
        }
        if let Some(i) = self.expect.iter().position(|(c, t, _)| *c == cmd && (t.is_empty() || tgt.is_empty() || *t == tgt)) {
            // Requests sent before this one whose events never came (refused, a no-op) are dropped.
            let (_, _, id) = self.expect.remove(i).unwrap();
            self.expect.drain(..i);
            self.seen.insert(id);
            if self.seen.len() > 8192 {
                self.seen.clear();
                self.seen.insert(id);
            }
            let label = match history.token_of(id) {
                Some(Some(t)) => history.label(t).unwrap_or("").to_string(),
                _ => String::new(),
            };
            // Requests of the same UI step are one entry, whatever the engine merged.
            if let Some(top) = self.stack.last_mut() {
                if let What::Own(reqs) = &mut top.what {
                    let same_step = reqs.first().is_some_and(|r| history.token_of(*r) == history.token_of(id));
                    if same_step {
                        reqs.push(id);
                        top.at = at;
                        self.drop_redo();
                        return;
                    }
                }
            }
            self.push(Entry { what: What::Own(vec![id]), label, cmd, target: tgt, at });
            return;
        }
        if let Some(i) = self.named.iter().position(|(c, _, _)| *c == cmd) {
            let (_, _, label) = self.named.remove(i).unwrap();
            self.push(Entry { what: What::Other, label, cmd, target: tgt, at });
            return;
        }
        let by = if ev["source"] == "journal" { "the engine's interface" } else { "another connection" };
        self.push(Entry { what: What::Other, label: format!("{} ({by})", humanize(&cmd)), cmd, target: tgt, at });
    }

    /// An undo or redo this UI asked for has finished (`token` 0: one engine step).
    pub fn on_finished(&mut self, token: u64, redo: bool, absorbed: &[u64], history: &History) {
        self.touch();
        let owns = |e: &Entry, t: u64| matches!(&e.what, What::Own(r) if r.first().is_some_and(|id| history.token_of(*id) == Some(Some(t))));
        if redo {
            let i = if token == 0 { self.redo.len().checked_sub(1) } else { self.redo.iter().rposition(|e| owns(e, token)) };
            if let Some(i) = i {
                let e = self.redo.remove(i);
                self.stack.push(e);
            } else {
                self.redo_unknown = self.redo_unknown.saturating_sub(1);
            }
            return;
        }
        let i = if token == 0 { self.stack.iter().rposition(|e| e.what != What::Save) } else { self.stack.iter().rposition(|e| owns(e, token)) };
        if let Some(i) = i {
            let e = self.stack.remove(i);
            self.redo.push(e);
        }
        for t in absorbed {
            if let Some(i) = self.stack.iter().rposition(|e| owns(e, *t)) {
                self.stack.remove(i);
            }
        }
    }

    pub fn pump(&mut self, conn: &Connection) {
        if self.dirty && self.read.is_none() {
            if let Ok(id) = conn.send("control.undo_depth", json!({})) {
                self.read = Some(id);
                self.dirty = false;
                self.reads += 1;
            }
        }
    }

    pub fn on_completion(&mut self, c: &Completion) -> bool {
        if self.read != Some(c.id) {
            return false;
        }
        self.read = None;
        if std::mem::take(&mut self.read_stale) {
            // Counts from before the newest change: read again rather than trim by them.
            self.dirty = true;
            return true;
        }
        if let Ok(v) = &c.result {
            let n = |k: &str| v[k].as_u64().unwrap_or(0) as u32;
            let d = Depth { depth: n("depth"), redo_depth: n("redo_depth"), can_undo: v["can_undo"] == true, can_redo: v["can_redo"] == true, cap: n("cap_steps"), evicted: n("evicted") };
            if let Some(list) = v["coalescing"]["commands"].as_array() {
                self.coalesce = list.iter().filter_map(|c| c.as_str().map(String::from)).collect();
            }
            if let Some(ms) = v["coalescing"]["window_ms"].as_u64() {
                self.window = Duration::from_millis(ms);
            }
            self.reconcile(d);
            self.depth = Some(d);
        }
        true
    }

    /// The journal commands this UI's step `token` holds, as its events showed (undo side).
    pub fn commands_of(&self, token: u64, history: &History) -> Option<u32> {
        self.stack.iter().rev().find(|e| Self::own_token(e, history) == Some(token)).and_then(|e| match &e.what {
            What::Own(r) => Some(r.len() as u32),
            _ => None,
        })
    }

    /// The engine's counts are the authority, but they may run ahead of the events still to come,
    /// so the mirror drops only what the engine says it dropped: the oldest steps its bound evicted,
    /// and the redo steps when it has none.
    fn reconcile(&mut self, d: Depth) {
        if let Some(cmd) = self.replaced_by.take().filter(|_| self.stack.is_empty() && d.depth == 1) {
            self.stack.push(Entry { what: What::Other, label: humanize(cmd), cmd: cmd.into(), target: String::new(), at: Instant::now() });
        }
        let before = self.depth.map_or(d.evicted, |p| p.evicted);
        for _ in before..d.evicted {
            match self.stack.iter().position(|e| e.what != What::Save) {
                Some(i) => {
                    self.stack.remove(i);
                }
                None => break,
            }
        }
        if !d.can_redo && d.redo_depth == 0 && self.own_moves == 0 {
            self.redo.clear();
        }
        if self.redo.is_empty() {
            self.redo_unknown = d.redo_depth;
        }
    }

    /// The engine's counts were read before something that may have changed them.
    fn counts_stale(&self) -> bool {
        self.dirty || self.read.is_some()
    }

    /// The UI's newest step is on its way to the engine, which will drop the undone steps for it.
    fn edit_coming(&self, history: &History) -> bool {
        history.newest().is_some_and(|t| !history.undo_queued(t) && history.unconfirmed(t, |id| self.was_seen(id) || !self.expect.iter().any(|e| e.2 == id)))
    }

    fn own_token(e: &Entry, history: &History) -> Option<u64> {
        match &e.what {
            What::Own(r) => r.first().and_then(|id| history.token_of(*id)).flatten(),
            _ => None,
        }
    }

    fn blocked(e: &Entry) -> String {
        format!("Undo stops at the last {}: the engine's undo of a save does not undo an edit (it refuses a file's first save, and for a later one puts the previous file back on disk while the project stays as it is). Edits made after the save can be undone.", e.label.to_lowercase())
    }

    /// What Undo or Redo acts on now (see `Engine::undo_target`).
    pub fn target(&self, redo: bool, own_top: Option<u64>, history: &History) -> UndoTarget {
        let d = self.depth.unwrap_or_default();
        if !redo {
            // The UI's newest step may not have reached the journal yet: it will be on top.
            if let Some(t) = own_top.filter(|t| history.unconfirmed(*t, |id| self.was_seen(id)) || history.empty_step(*t)) {
                return UndoTarget::Own(t);
            }
            return match self.stack.last() {
                Some(e) if e.what == What::Save => UndoTarget::Blocked(Self::blocked(e)),
                // Counts read before the mirror's newest step say nothing of it: the step is there.
                _ if !d.can_undo && !(self.counts_stale() && !self.stack.is_empty()) => UndoTarget::Nothing,
                // This UI's own steps (and its seeks) are unwound by its own step bookkeeping, as
                // since Q050-509, so an undo and its redo stay symmetric; only another
                // connection's step goes one engine step at a time.
                Some(e) if matches!(e.what, What::Own(_) | What::Seek) => match own_top.or_else(|| Self::own_token(e, history)) {
                    Some(t) => UndoTarget::Own(t),
                    None => UndoTarget::Engine(e.label.clone()),
                },
                Some(e) => UndoTarget::Engine(if e.label.is_empty() { humanize(&e.cmd) } else { e.label.clone() }),
                None => UndoTarget::Engine("the engine's last step".into()),
            };
        }
        if self.edit_coming(history) {
            return UndoTarget::Nothing;
        }
        // An undo still on its way: the redo queues behind it.
        if let Some(label) = history.engine_undo_queued() {
            return UndoTarget::Engine(label.to_string());
        }
        if let Some(t) = own_top.map_or_else(|| history.next_redo_queued(), |t| Some(t).filter(|t| history.undo_queued(*t))) {
            return UndoTarget::Own(t);
        }
        // Counts read before the newest undo, redo or edit say nothing of it: this mirror does.
        let offered = if self.counts_stale() { !self.redo.is_empty() || self.redo_unknown > 0 } else { d.can_redo };
        if !offered {
            return UndoTarget::Nothing;
        }
        match self.redo.last() {
            Some(e) if matches!(e.what, What::Own(_) | What::Seek) => match own_top.or_else(|| Self::own_token(e, history)) {
                Some(t) => UndoTarget::Own(t),
                None => UndoTarget::Engine(e.label.clone()),
            },
            Some(e) => UndoTarget::Engine(if e.label.is_empty() { humanize(&e.cmd) } else { e.label.clone() }),
            None => UndoTarget::Engine("the engine's last undone step".into()),
        }
    }

    pub fn info(&self, own_top: Option<u64>, history: &History) -> HistoryInfo {
        let d = self.depth.unwrap_or_default();
        let name = |t: UndoTarget| match t {
            UndoTarget::Own(t) => Some(history.label(t).unwrap_or("").to_string()).filter(|l| !l.is_empty()),
            UndoTarget::Engine(l) => Some(l),
            _ => None,
        };
        let undo = self.target(false, own_top, history);
        let redo = self.target(true, None, history);
        let acts = |t: &UndoTarget| matches!(t, UndoTarget::Own(_) | UndoTarget::Engine(_));
        HistoryInfo {
            // The controls offer what a press would do now, not what the last counts said.
            can_undo: d.can_undo || acts(&undo),
            can_redo: acts(&redo),
            undo_blocked: match &undo {
                UndoTarget::Blocked(w) => Some(w.clone()),
                _ => None,
            },
            // What the engine undoes next: a seek on top is named as one even though this UI's
            // step bookkeeping carries it.
            undo_label: match self.stack.last() {
                Some(e) if e.what == What::Seek && !pending_unconfirmed(own_top, history, self) => Some(e.label.clone()),
                _ => name(undo),
            },
            redo_label: name(redo),
            depth: d.depth,
            redo_depth: d.redo_depth,
            cap: d.cap,
            evicted: d.evicted,
        }
    }
}
