//! W2 on the engine: the arrangement's views the store does not model (markers, sections, memory
//! locations, saved selections, the tempo map and time signature, the arranger's modes, the shown
//! clips' edit facts, folders, the inspected track's automation, the schema's enumerations) and
//! the arrangement edits (`arrange_model::ArrOp`).
//!
//! - **Edits are the engine's and go through the store** as `Change::Op`: one engine undo step
//!   each, in the UI's history and the journal mirror like every other edit; an edit answered with
//!   a `changes` report is applied from it (no clip list is reread). A refusal reverts with the
//!   engine's reason (the store says it).
//! - **Interface and session requests** (`range.set`, `arrangement.modes`, automation modes, marker
//!   and location jumps, `selection.apply`, transient steps) are sent beside the store, never
//!   journalled by this UI; their refusals are said here.
//! - **Views follow events**: a `project_changed` event of a group marks what it touches stale
//!   (`arrange_model::stale_by`), as does this UI's own confirmed edit (so a view never waits for
//!   its echo); each stale view is read once (bounded: at most 8 reads in flight). Idle, nothing is
//!   read. The 0.86 MB schema is read once per connection, only when a menu or the panel needs it.

use std::collections::{HashMap, HashSet};

use serde_json::{Value, json};
use zene_link::store::Change;
use zene_link::store::model::EProject;
use zene_link::{Completion, Connection, LinkError};

use crate::arrange_model::*;
use crate::model::*;
use crate::zene::ZeneEngine;

const MAX_READS: usize = 8;
/// The selected clips whose facts are read (the inspector shows the first; menus act on all).
const MAX_FACTS: usize = 8;

#[derive(Clone, Debug)]
enum Pend {
    Read(Want, Option<String>),
    Raw(&'static str, Value),
}

#[derive(Default)]
pub struct ArrangeLink {
    pub view: ArrangeView,
    pending: HashMap<u64, Pend>,
    want: HashSet<Want>,
    /// Engine ids of the clips whose facts are shown, and the track whose automation is.
    focus: Vec<String>,
    auto_track: Option<String>,
    enums_wanted: bool,
    /// W8: the extras' reads are made only while a menu or the panel shows them (`shown`); asked for
    /// while hidden, they wait (`extra_stale`) and are read when shown.
    extra_shown: bool,
    extra_stale: bool,
    /// W8: the audio clips on screen whose transients are drawn (engine ids).
    shown_audio: Vec<String>,
    /// This UI's edits in flight: (the command, its arguments), for what they make stale and for
    /// the lock and loop state the engine does not report back.
    edits: HashMap<u64, (&'static str, Value)>,
    messages: Vec<String>,
    /// Clips whose audio changed (a reverse): their waveform is read again.
    pub stale_waves: Vec<String>,
    /// Bumped when the arranger's lanes change shape (a folder collapsed or expanded).
    pub layout_version: u64,
    /// The clips a `selection.apply` brought back, for the UI to select.
    pub select: Option<Vec<String>>,
    pub requests: u64,
}

fn why(e: &LinkError) -> String {
    match e {
        LinkError::Remote { message, .. } => message.clone(),
        e => e.to_string(),
    }
}

impl ArrangeLink {
    pub fn take_messages(&mut self) -> Vec<String> {
        std::mem::take(&mut self.messages)
    }
    fn bump(&mut self) {
        self.view.version += 1;
    }
    /// Nothing is in flight or waiting to be read (tests wait on this).
    pub fn busy(&self) -> bool {
        !self.pending.is_empty() || !self.want.is_empty() || !self.edits.is_empty()
    }

    /// Whether a menu or the panel waits for the engine's enumerations (W1+W2: they come from the one
    /// catalogue the command surface reads, `give_enums`).
    pub fn wants_enums(&self) -> bool {
        self.want.contains(&Want::Enums)
    }
    /// The shared catalogue in the engine's reply shape (`None`: it could not be read).
    pub fn give_enums(&mut self, v: Option<&Value>) {
        self.want.remove(&Want::Enums);
        if let Some(v) = v {
            self.view.enums = parse_enums(v);
            self.view.version += 1;
        }
    }

    /// A new connection: every view is read again (the schema only when asked for).
    pub fn connected(&mut self) {
        self.pending.clear();
        self.edits.clear();
        self.want = [Want::Markers, Want::Sections, Want::Locations, Want::Selections, Want::Tempo, Want::Settings, Want::Modes, Want::Clips, Want::Automation, Want::Folders, Want::Lanes, Want::Extra, Want::Transients].into_iter().collect();
        self.view.enums = Enums::default();
        if self.enums_wanted {
            self.want.insert(Want::Enums);
        }
    }

    /// What the UI shows: the selected clips (engine ids), the inspected track, and whether a menu
    /// or the panel needs the engine's enumerations.
    /// W8: the audio clips on screen (their transients are drawn while the engine's mode is on).
    pub fn set_shown_audio(&mut self, clips: Vec<String>) {
        let clips: Vec<String> = clips.into_iter().filter(|c| !c.starts_with('~')).take(32).collect();
        if clips != self.shown_audio {
            if clips.iter().any(|c| !self.view.transients.contains_key(c)) {
                self.want.insert(Want::Transients);
            }
            self.shown_audio = clips;
        }
    }

    pub fn set_focus(&mut self, clips: Vec<String>, track: Option<String>, enums: bool) {
        let clips: Vec<String> = clips.into_iter().filter(|c| !c.starts_with('~')).take(MAX_FACTS).collect();
        if clips != self.focus {
            if clips.iter().any(|c| !self.view.clips.contains_key(c)) {
                self.want.insert(Want::Clips);
            }
            self.focus = clips;
        }
        let track = track.filter(|t| !t.starts_with('~'));
        if track != self.auto_track {
            self.auto_track = track;
            self.want.extend([Want::Automation, Want::Extra]);
        }
        self.extra_shown = enums;
        if enums && self.extra_stale {
            self.extra_stale = false;
            self.want.insert(Want::Extra);
        }
        if enums && !self.enums_wanted {
            self.enums_wanted = true;
            self.want.insert(Want::Enums);
        }
    }

    pub fn on_events(&mut self, evs: &[Value]) {
        for ev in evs {
            if ev["kind"].as_str().is_some_and(|k| k != "edit") {
                self.want.extend([Want::Markers, Want::Sections, Want::Locations, Want::Selections, Want::Tempo, Want::Settings, Want::Clips, Want::Automation, Want::Folders, Want::Lanes, Want::Extra]);
                continue;
            }
            let cmd = ev["command"].as_str().unwrap_or("");
            self.want.extend(stale_by(cmd).iter().copied());
            // W8: a lane's points can follow its owner's clips (arrangement.modes), so clip and range
            // edits make the lanes stale too, when there are any.
            if !self.view.lanes.by_lane.is_empty() && matches!(cmd.split('.').next(), Some("clip" | "range")) {
                self.want.insert(Want::Lanes);
            }
            if cmd == "sample.reverse" {
                self.stale_waves.extend(ev["args"]["clip"].as_str().map(String::from));
            }
        }
    }

    /// The store's answer to one of this UI's edits.
    pub fn on_outcome(&mut self, id: u64, ok: bool) {
        let Some((cmd, args)) = self.edits.remove(&id) else { return };
        if !ok {
            return;
        }
        self.want.extend(stale_by(cmd).iter().copied());
        if !self.view.lanes.by_lane.is_empty() && matches!(cmd.split('.').next(), Some("clip" | "range")) {
            self.want.insert(Want::Lanes);
        }
        let flag = |k: &str| args[k].as_bool().unwrap_or(false);
        match cmd {
            "clip.set_locked" | "clip.set_loop" => {
                if let Some(f) = args["clip"].as_str().map(|c| self.view.clips.entry(c.to_string()).or_default()) {
                    if cmd == "clip.set_locked" { f.locked = Some(flag("locked")) } else { f.looped = args["length"].as_i64().map(|l| l * 10) }
                }
            }
            "track.set_locked" => {
                self.view.locked_tracks.insert(args["track"].as_str().unwrap_or("").to_string(), flag("locked"));
            }
            "sample.reverse" => self.stale_waves.extend(args["clip"].as_str().map(String::from)),
            "automation.set_curve" => crate::auto_lane_view::confirmed_curve(&mut self.view.lanes, &args),
            _ => {}
        }
        self.bump();
    }

    /// Remember an edit this UI sent through the store.
    pub fn sent_edit(&mut self, id: u64, cmd: &'static str, args: Value) {
        self.edits.insert(id, (cmd, args));
    }

    /// Send a request that is not journalled by this UI (interface or session state).
    pub fn send_raw(&mut self, conn: &Connection, cmd: &'static str, args: Value) -> Result<u64, String> {
        let id = conn.send(cmd, args.clone()).map_err(|e| format!("not sent: {e}"))?;
        self.requests += 1;
        self.pending.insert(id, Pend::Raw(cmd, args));
        Ok(id)
    }

    fn read(&mut self, conn: &Connection, want: Want, cmd: &str, args: Value, key: Option<String>) -> bool {
        match conn.send(cmd, args) {
            Ok(id) => {
                self.requests += 1;
                self.pending.insert(id, Pend::Read(want, key));
                true
            }
            Err(_) => false,
        }
    }

    /// Once a frame: read what is stale (bounded). `p` is the engine's project as the store has it.
    pub fn pump(&mut self, conn: &Connection, p: &EProject) {
        let wants: Vec<Want> = self.want.iter().copied().collect();
        for w in wants {
            if self.pending.len() >= MAX_READS {
                break;
            }
            if self.pending.values().any(|x| matches!(x, Pend::Read(r, _) if *r == w)) {
                continue;
            }
            self.want.remove(&w);
            match w {
                Want::Markers => { self.read(conn, w, "marker.list", json!({}), None); }
                Want::Sections => { self.read(conn, w, "section.list", json!({}), None); }
                Want::Locations => { self.read(conn, w, "location.list", json!({}), None); }
                Want::Selections => { self.read(conn, w, "selection.list", json!({}), None); }
                Want::Tempo => { self.read(conn, w, "transport.tempo_map_get", json!({}), None); }
                Want::Settings => { self.read(conn, w, "project.settings", json!({}), None); }
                Want::Modes => { self.read(conn, w, "arrangement.modes", json!({}), None); }
                Want::Enums => { self.read(conn, w, "control.commands_list", json!({}), None); }
                Want::Lanes => { self.read(conn, w, "automation.get_state", json!({"automated_only": true}), None); }
                Want::Transients => {
                    if self.view.modes["show_transients"] == true {
                        let shown = self.shown_audio.clone();
                        self.view.transients.retain(|k, _| shown.contains(k));
                        for c in shown.iter().filter(|c| p.clip(c).is_some()) {
                            self.read(conn, w, "clip.transients", json!({"clip": c}), Some(c.clone()));
                        }
                    }
                }
                Want::Extra if !self.extra_shown => self.extra_stale = true,
                Want::Extra => {
                    let t = self.auto_track.clone().filter(|t| p.track(t).is_some_and(|x| x.kind == "instrument"));
                    for (name, cmd, per_track) in crate::arrange_extra::READS {
                        match (per_track, &t) {
                            (false, _) => { self.read(conn, w, cmd, json!({}), Some(name.to_string())); }
                            (true, Some(t)) => { self.read(conn, w, cmd, json!({"track": t}), Some(name.to_string())); }
                            (true, None) => { self.view.extra.remove(name); }
                        }
                    }
                }
                Want::Clips => {
                    // Facts of clips no longer shown are dropped (they are read again when shown).
                    let focus = self.focus.clone();
                    self.view.clips.retain(|k, _| focus.contains(k));
                    for c in focus.iter().filter(|c| p.clip(c).is_some()) {
                        self.read(conn, w, "clip.get_state", json!({"clip": c}), Some(c.clone()));
                    }
                }
                Want::Automation => match self.auto_track.clone().filter(|t| p.track(t).is_some()) {
                    Some(t) => { self.read(conn, w, "automation.get_state", json!({"track": t}), Some(t)); }
                    None => {
                        if self.view.automation.take().is_some() { self.bump(); }
                    }
                },
                Want::Folders => {
                    let folders: Vec<String> = p.tracks.iter().filter(|t| t.kind == "folder").map(|t| t.id.clone()).collect();
                    let before = self.view.folders.len();
                    self.view.folders.retain(|k, _| folders.contains(k));
                    if self.view.folders.len() != before { self.layout_version += 1; }
                    for f in folders {
                        self.read(conn, w, "track.get_state", json!({"track": f}), Some(f));
                    }
                }
            }
        }
    }

    pub fn on_completion(&mut self, c: &Completion) -> bool {
        let Some(p) = self.pending.remove(&c.id) else { return false };
        match (p, &c.result) {
            (Pend::Read(w, key), Ok(v)) => self.apply_read(w, key, v),
            (Pend::Read(w, key), Err(e)) => {
                // A clip or track gone meanwhile is not an error worth saying; the rest is.
                if !matches!(w, Want::Clips | Want::Folders | Want::Automation | Want::Lanes | Want::Extra | Want::Transients) {
                    self.messages.push(format!("The engine did not answer {}: {}", c.cmd, why(e)));
                }
                if let (Want::Clips, Some(k)) = (w, key) {
                    self.view.clips.remove(&k);
                }
            }
            (Pend::Raw(cmd, args), r) => self.raw_reply(cmd, &args, r),
        }
        self.bump();
        true
    }

    fn apply_read(&mut self, w: Want, key: Option<String>, v: &Value) {
        let vw = &mut self.view;
        match w {
            Want::Markers => vw.markers = parse_markers(v),
            Want::Sections => vw.sections = parse_sections(v),
            Want::Locations => vw.locations = parse_locations(v),
            Want::Selections => vw.selections = parse_selections(v),
            Want::Tempo => vw.tempo = parse_tempo(v),
            Want::Settings => vw.sig = v["numerator"].as_i64().zip(v["denominator"].as_i64()),
            Want::Modes => vw.modes = v.clone(),
            Want::Enums => vw.enums = parse_enums(v),
            Want::Transients => {
                if let Some(k) = key {
                    let ticks = v["transients"].as_array().into_iter().flatten().filter_map(|x| x["tick"].as_i64()).map(|t| t * 10).collect();
                    vw.transients.insert(k, ticks);
                }
            }
            Want::Extra => {
                if let Some(k) = key.and_then(|k| crate::arrange_extra::READS.iter().find(|r| r.0 == k).map(|r| r.0)) {
                    vw.extra.insert(k, v.clone());
                }
            }
            Want::Lanes => {
                let lanes = crate::auto_lanes::parse_lanes(v, &vw.lanes);
                if crate::auto_lane_view::layout_key(&lanes) != crate::auto_lane_view::layout_key(&vw.lanes) {
                    self.layout_version += 1;
                }
                vw.lanes = lanes;
            }
            Want::Clips => {
                if let Some(k) = key {
                    let old = vw.clips.get(&k).cloned().unwrap_or_default();
                    vw.clips.insert(k, ClipFacts { locked: old.locked, looped: old.looped, ..parse_clip(v) });
                }
            }
            Want::Automation => vw.automation = key.map(|k| (k, parse_automation(v))),
            Want::Folders => {
                if let Some(k) = key {
                    let on = v["collapsed"].as_bool().unwrap_or(false);
                    if vw.folders.insert(k, on) != Some(on) {
                        self.layout_version += 1;
                    }
                }
            }
        }
    }

    fn raw_reply(&mut self, cmd: &'static str, args: &Value, r: &Result<Value, LinkError>) {
        let v = match r {
            Ok(v) => v,
            Err(e) => {
                self.messages.push(format!("The engine refused {cmd}: {}", why(e)));
                return;
            }
        };
        match cmd {
            "arrangement.modes" => {
                if v["show_transients"] != self.view.modes["show_transients"] {
                    self.want.insert(Want::Transients);
                }
                self.view.modes = v.clone();
            }
            "automation.mode_set" => {
                self.want.extend([Want::Automation, Want::Lanes]);
                self.messages.push(format!("Automation mode of {}: {} (runtime state: not saved, no undo)", args["parameter"].as_str().unwrap_or(""), v["mode"].as_str().unwrap_or("")));
            }
            "marker.jump" => self.messages.push(format!("Play head at marker {} (bar {})", v["name"].as_str().unwrap_or(""), v["tick"].as_i64().unwrap_or(0) / 192 + 1)),
            "location.recall" => self.messages.push(format!("Recalled location {}: {}", args["name"].as_str().unwrap_or(""), v["restored"].as_array().map(|a| a.iter().filter_map(|x| x.as_str()).collect::<Vec<_>>().join(", ")).unwrap_or_default())),
            "selection.apply" => {
                self.select = Some(v["clips"].as_array().into_iter().flatten().filter_map(|c| c.as_str().map(String::from)).collect());
                if let Some(n) = v["missing"].as_i64().filter(|n| *n > 0) {
                    self.messages.push(format!("{n} clip(s) of that selection are no longer in the project"));
                }
            }
            "arrangement.next_transient" => self.messages.push("Play head at the next transient".into()),
            "interchange.smf_export" => self.messages.push(format!("Tempo map written to {} ({} events)", args["path"].as_str().unwrap_or(""), v["events"].as_i64().or(v["event_count"].as_i64()).unwrap_or(0))),
            _ => {}
        }
    }

    /// Children of collapsed folders (at any depth) leave the arranger's lanes, as do the automation
    /// lanes of a track whose lanes are folded (W8).
    pub fn apply_layout(&self, p: &mut Project, e: &EProject) {
        crate::auto_lane_view::apply_fold(&self.view.lanes, p);
        let collapsed = |f: &str| self.view.folders.get(f).copied().unwrap_or(false);
        let parent: HashMap<&str, &str> = e.tracks.iter().filter(|t| !t.folder.is_empty()).map(|t| (t.id.as_str(), t.folder.as_str())).collect();
        for t in &e.tracks {
            let mut at = parent.get(t.id.as_str()).copied();
            let mut hide = false;
            for _ in 0..64 {
                let Some(f) = at else { break };
                hide |= collapsed(f);
                at = parent.get(f).copied();
            }
            if hide {
                if let Some(tr) = p.tracks.iter_mut().find(|x| x.id == crate::zene_view::ui_id(&t.id)) {
                    tr.hidden = true;
                }
            }
        }
    }
}

impl ZeneEngine {
    /// Carry out an arrangement op after the UI's earlier edits. `Ok` names the undo step the UI
    /// records (`None` when nothing journalled was sent) and what to say.
    pub(crate) fn arrange_op_impl(&mut self, ui: &Project, op: &ArrOp) -> Result<(Option<&'static str>, String), String> {
        let conn = self.session.connection().cloned().ok_or("the engine is not connected")?;
        if !self.ready_for_edits() {
            return Err("the engine's project is still being read".into());
        }
        self.sync_ui(&conn, ui);
        let clip = |id: ClipId| -> Result<String, String> {
            let name = ui.clip(id).map(|c| c.name.clone()).unwrap_or_default();
            self.engine_clip(id).filter(|e| !e.starts_with('~')).map(String::from).ok_or(format!("clip \"{name}\" is not named by the engine yet; try again in a moment"))
        };
        let track = |id: TrackId| -> Result<String, String> { self.engine_track(id).filter(|e| !e.starts_with('~')).map(String::from).ok_or("that track is not named by the engine yet; try again in a moment".to_string()) };
        if let ArrOp::RemoveTrack { track: t } = op {
            // The store's own removal: the track and its clips leave its model at once.
            let id = track(*t)?;
            self.send_change(&conn, Change::TrackRemove { track: id.clone() })?;
            return Ok((Some("Remove Track"), format!("Removing the track ({id})")));
        }
        let mut reqs = request(op, &clip, &track)?;
        // W8: a VCA group edit or a section move moves clips on many tracks: their clip lists are read again.
        for r in reqs.iter_mut().filter(|r| r.cmd.starts_with("vca.edit_") || r.cmd == "section.move") {
            r.scopes.extend(self.store.base().tracks.iter().map(|t| zene_link::store::Scope::Clips(t.id.clone())));
        }
        let mut label = None;
        for r in reqs {
            if r.edit {
                let id = self.send_change(&conn, Change::Op { cmd: r.cmd, args: r.args.clone(), report: r.report, scopes: r.scopes })?;
                self.arrange.sent_edit(id, r.cmd, r.args);
                label = Some(r.label);
            } else {
                if matches!(r.cmd, "marker.jump" | "location.recall" | "arrangement.next_transient") {
                    // Measured: a jump moves the play head through transport.seek, a journal step
                    // ("Play-Head Move"), like a ruler click.
                    self.journal.seek_sent();
                }
                self.arrange.send_raw(&conn, r.cmd, r.args)?;
            }
        }
        Ok((label, label.map_or_else(|| "Asked the engine".to_string(), |l| format!("{l}: sent to the engine"))))
    }

    /// Once a frame (after the frame's edits): the arrangement link's reads.
    pub(crate) fn pump_arrange(&mut self, conn: &Connection) {
        let before = self.arrange.requests;
        self.arrange.pump(conn, self.store.base());
        self.count_requests((self.arrange.requests - before) as u32);
        let msgs = self.arrange.take_messages();
        self.push_messages(msgs);
        for c in std::mem::take(&mut self.arrange.stale_waves) {
            self.waves.forget(&c);
        }
    }

    pub(crate) fn arrange_focus_impl(&mut self, clips: &[ClipId], track: Option<TrackId>, enums: bool) {
        let ids: Vec<String> = clips.iter().filter_map(|c| self.engine_clip(*c).map(String::from)).collect();
        let t = track.and_then(|t| self.engine_track(t).map(String::from));
        self.arrange.set_focus(ids, t, enums);
    }

    pub(crate) fn take_arrange_select_impl(&mut self) -> Option<Vec<ClipId>> {
        self.arrange.select.take().map(|v| v.iter().map(|e| crate::zene_view::ui_id(e)).collect())
    }
}
