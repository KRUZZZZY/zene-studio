//! The UI side of the W4 tools: form state, the one command they go through (`Command::Tools`),
//! turning a form into the engine's arguments (refused with the reason before anything is sent,
//! never clamped), and the views each panel asks the engine for once a frame.

use std::collections::HashMap;

use serde_json::{Map, Value, json};

use crate::model::*;
use crate::state::App;
use crate::tool_table::{Field, Kind, Src, Target, Tool, tool};
use crate::tools::{ToolAsk, ToolEdit, ToolKey, ToolsView};

/// UI ticks per engine tick (480 / 48).
pub const TS: i64 = 10;

/// What the piano roll's lane under the notes shows and edits.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Lane {
    #[default]
    Velocity,
    Pan,
    Probability,
    Release,
}

impl Lane {
    pub const ALL: [Lane; 4] = [Lane::Velocity, Lane::Pan, Lane::Probability, Lane::Release];
    pub fn name(self) -> &'static str {
        match self {
            Lane::Velocity => "Velocity",
            Lane::Pan => "Pan",
            Lane::Probability => "Probability",
            Lane::Release => "Release velocity",
        }
    }
    /// `note.edit`'s field, its range, and the lane's bottom and top.
    pub fn field(self) -> (&'static str, f64, f64) {
        match self {
            Lane::Velocity => ("velocity", 0.0, 200.0),
            Lane::Pan => ("pan", -100.0, 100.0),
            Lane::Probability => ("probability", 0.0, 1.0),
            Lane::Release => ("release_velocity", -1.0, 200.0),
        }
    }
}

/// The W4 dock panels.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Panel {
    Launcher,
    Steps,
    Harmony,
    /// W7: take lanes and comping (`takes_view.rs`), the sample editor (`wave_edit.rs`), audio tools (`audio_view.rs`).
    Takes,
    Sample,
    Audio,
    /// W7: the Record menu's options, MIDI recording, captures, input level (`rec_extras.rs`).
    Capture,
}

#[derive(Default)]
pub struct ToolsUi {
    /// Form values typed or stepped, by (command, field); absent: the field's default.
    pub values: HashMap<(&'static str, &'static str), String>,
    /// The field being typed into, and its text.
    pub editing: Option<(&'static str, &'static str)>,
    pub edit: rune::TextEdit,
    /// The form shown open in a panel (one at a time).
    pub open: Option<&'static str>,
    pub lane: Lane,
    /// The launcher cell picked for the cell editor: (column, scene).
    pub cell: Option<(usize, usize)>,
    /// The step grid's column size in engine ticks (12 = a sixteenth).
    pub step_ticks: i64,
    /// A `note.select_where` answered: take the engine's selection of this clip once its rows are read.
    pub adopt: Option<ClipId>,
    /// A drag in a property lane: the notes it sets and the value under the pointer (sent at its end).
    pub lane_drag: Option<(Vec<NoteId>, Value)>,
    /// W8: the drawn controller lane and keyboard step input (`ctl_lane.rs`, `step_input.rs`).
    pub ctl: crate::ctl_lane::CtlUi,
    /// W8: follow-action chain drafts and Perform Mode (`follow_ui.rs`, `perform.rs`).
    pub follow: crate::follow_ui::FollowUi,
    /// W18: a note tool runs on every selected clip (`note.across`).
    pub across: bool,
}

#[derive(Clone, Debug, PartialEq)]
pub enum TCmd {
    /// Run a form's command with its values.
    Run(&'static str),
    /// Step a numeric or choice field by `by` (a choice cycles), or flip a switch.
    Step { tool: &'static str, field: &'static str, by: i32 },
    /// Type into a field (`None`: stop typing).
    EditField(Option<(&'static str, &'static str)>),
    /// Set a field's text (scripts, and the typed entry's submit).
    Set { tool: &'static str, field: &'static str, value: String },
    /// Show or hide one form.
    Open(Option<&'static str>),
    /// Send an ask built by a panel; `Some(label)`: a journalled edit, recorded as one UI step.
    Ask(ToolAsk, Option<&'static str>),
    /// The lane under the notes.
    Lane(Lane),
    /// Show a W4 dock panel.
    Show(Panel),
    /// Pick a launcher cell for its editor.
    Cell(Option<(usize, usize)>),
    StepTicks(i64),
    /// Transpose in key by scale degrees (the selection, else the clip).
    Key(i32),
    StopAll,
    BackToArrangement,
    LaunchScene(usize),
    /// W8: the controller lane (`None`: the next one in turn), off, and keyboard step input.
    CtlLane(Option<crate::ctl_lane::Ctl>),
    CtlOff,
    StepInput,
    /// W18: run the note tools on the selected clips, or on the open one again.
    Across,
    /// W8: Perform Mode on or off (the Launcher tab's Perform view).
    Perform,
}

pub fn eid(n: NoteId) -> Result<String, String> {
    if n >= 10_000_000 { Err("that note is not named by the engine yet; try again in a moment".into()) } else { Ok(format!("note-{n}")) }
}

fn put(args: &mut Map<String, Value>, name: &str, v: Value) {
    match name.split_once('.') {
        Some((a, b)) => {
            let o = args.entry(a.to_string()).or_insert_with(|| json!({}));
            if let Some(o) = o.as_object_mut() {
                o.insert(b.to_string(), v);
            }
        }
        None => {
            args.insert(name.to_string(), v);
        }
    }
}

fn check_range(view: Option<&ToolsView>, cmd: &str, name: &str, label: &str, x: f64) -> Result<(), String> {
    let (lo, hi) = view.map_or((None, None), |v| v.range(cmd, name.rsplit('.').next().unwrap_or(name)));
    match (lo, hi) {
        (Some(lo), _) if x < lo => Err(format!("{label}: {x} is below the engine's minimum {lo} (not sent)")),
        (_, Some(hi)) if x > hi => Err(format!("{label}: {x} is above the engine's maximum {hi} (not sent)")),
        _ => Ok(()),
    }
}

/// One field's text as the engine's argument (`None`: left out).
pub fn field_value(s: &App, tl: &Tool, fd: &Field, text: &str) -> Result<Option<Value>, String> {
    let text = text.trim();
    if text.is_empty() && !matches!(fd.kind, Kind::Pos | Kind::ClipPos) {
        return Ok(None);
    }
    let view = s.engine.tools();
    let label = fd.label;
    let num = |t: &str| t.parse::<f64>().map_err(|_| format!("{label}: \"{t}\" is not a number (not sent)"));
    let v = match fd.kind {
        Kind::Int => {
            let x = num(text)?;
            if x.fract() != 0.0 {
                return Err(format!("{label}: {x} is not a whole number (not sent, not rounded)"));
            }
            check_range(view, tl.cmd, fd.name, label, x)?;
            json!(x as i64)
        }
        Kind::Num => {
            let x = num(text)?;
            check_range(view, tl.cmd, fd.name, label, x)?;
            json!(x)
        }
        Kind::Bool => json!(matches!(text, "true" | "on" | "yes" | "1")),
        Kind::Text | Kind::Choice(_) => json!(text),
        Kind::RootIndex => {
            let i = ROOTS.iter().position(|r| r.eq_ignore_ascii_case(text)).map(|i| i as i64).or_else(|| text.parse().ok().filter(|i| (0..12).contains(i)));
            json!(i.ok_or(format!("{label}: \"{text}\" is not a key (C, C#, ... B or 0..11)"))?)
        }
        Kind::Ticks | Kind::SignedTicks => {
            let (neg, body) = match text.strip_prefix('-') { Some(b) if fd.kind == Kind::SignedTicks => (true, b), _ => (false, text) };
            let t = crate::roll_edit::parse_length(body).map_err(|e| format!("{label}: {e}"))? / TS;
            json!(if neg { -t } else { t })
        }
        Kind::Key => json!(crate::roll_edit::parse_pitch(text).map_err(|e| format!("{label}: {e}"))?),
        Kind::Pos => json!(if text.is_empty() { s.position() } else { parse_position(text).map_err(|e| format!("{label}: {e}"))? } / TS),
        Kind::ClipPos => {
            let (_, cstart, clen) = s.pr_geometry().ok_or("Open a MIDI clip in the piano roll first")?;
            let at = if text.is_empty() { s.position() } else { parse_position(text).map_err(|e| format!("{label}: {e}"))? };
            if at < cstart || at >= cstart + clen {
                return Err(format!("{label}: {} is outside the open clip ({} to {}); not sent", bar_beat(at), bar_beat(cstart), bar_beat(cstart + clen)));
            }
            json!((at - cstart) / TS)
        }
        Kind::Points(vk) => {
            let mut pts = Vec::new();
            for p in text.split(',').map(str::trim).filter(|p| !p.is_empty()) {
                let (a, b) = p.split_once(':').ok_or(format!("{label}: \"{p}\" is not tick:value"))?;
                let (a, b) = (num(a.trim())?, num(b.trim())?);
                pts.push(json!({"tick": a as i64, vk: b}));
            }
            json!(pts)
        }
        Kind::Paths => json!(text.split(';').map(str::trim).filter(|p| !p.is_empty()).collect::<Vec<_>>()),
        Kind::Ints => json!(text.split([',', ' ']).filter(|p| !p.is_empty()).map(|p| p.parse::<i64>().map_err(|_| format!("{label}: \"{p}\" is not a whole number (not sent)"))).collect::<Result<Vec<_>, _>>()?),
    };
    if let (Some(x), Kind::Ticks | Kind::SignedTicks | Kind::Key | Kind::Pos | Kind::ClipPos) = (v.as_f64(), fd.kind) {
        check_range(view, tl.cmd, fd.name, label, x)?;
    }
    Ok(Some(v))
}

pub const ROOTS: [&str; 12] = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];

impl App {
    /// The W4 panel the dock shows, if it shows one.
    pub fn w4_panel(&self) -> Option<Panel> {
        match self.dock_tab {
            crate::state::DockTab::W4(p) if self.show_dock => Some(p),
            _ => None,
        }
    }
    /// Show a W4 panel in the dock (again: hide the dock), as the other tabs do.
    pub fn show_w4(&mut self, p: Panel) {
        let tab = crate::state::DockTab::W4(p);
        if self.show_dock && self.dock_tab == tab {
            self.show_dock = false;
        } else {
            self.show_dock = true;
            self.dock_tab = tab;
        }
    }

    /// A field's current text (typed or stepped, else its default).
    pub fn tool_text(&self, cmd: &'static str, fd: &Field) -> String {
        self.tools.values.get(&(cmd, fd.name)).cloned().unwrap_or_else(|| fd.default.to_string())
    }

    /// The values a choice field cycles through.
    pub fn tool_choices(&self, tl: &Tool, fd: &Field) -> Vec<String> {
        let Some(v) = self.engine.tools() else { return Vec::new() };
        let names = |k: &ToolKey, list: &str, key: &str| -> Vec<String> {
            v.get(k).and_then(|x| x[list].as_array()).map(|a| a.iter().filter_map(|e| if key.is_empty() { e.as_str().map(String::from) } else { e[key].as_str().map(String::from) }).collect()).unwrap_or_default()
        };
        match fd.kind {
            Kind::Choice(Src::Schema) => v.choices(tl.cmd, fd.name.rsplit('.').next().unwrap_or(fd.name)),
            Kind::Choice(Src::Scales) => names(&ToolKey::ScaleList, "scales", "name"),
            Kind::Choice(Src::Roots) | Kind::RootIndex => ROOTS.iter().map(|r| r.to_string()).collect(),
            Kind::Choice(Src::Chords) => names(&ToolKey::Progressions, "chords", ""),
            Kind::Choice(Src::Grooves) => names(&ToolKey::Grooves, "templates", "name"),
            Kind::Choice(Src::NoteTracks) => crate::w18_tools::note_tracks(self),
            Kind::Choice(Src::Buses | Src::Targets) => crate::w7_ui::choices(self, fd.kind),
            _ => Vec::new(),
        }
    }

    /// A form as the engine's request, or why it cannot be sent.
    pub fn tool_ask(&self, tl: &'static Tool) -> Result<ToolAsk, String> {
        let mut args = Map::new();
        for fd in tl.fields {
            if let Some(v) = field_value(self, tl, fd, &self.tool_text(tl.cmd, fd))? {
                put(&mut args, fd.name, v);
            }
        }
        let clip = self.pr_geometry().map(|g| g.0);
        let mut e = ToolEdit::new(tl.cmd, Value::Object(args));
        match tl.target {
            Target::Project => {}
            Target::Clip | Target::Note => {
                let c = clip.ok_or("Open a MIDI clip in the piano roll first")?;
                e = e.on_clip(c);
                if tl.target == Target::Note {
                    let [n] = self.sel_notes[..] else { return Err(format!("{}: select one note first", tl.title)) };
                    e.note = Some(n);
                } else if self.engine.tools().and_then(|v| v.arg(tl.cmd, "scope")).is_some() || tl.cmd == "note.lyrics" {
                    if self.sel_notes.is_empty() {
                        e.args["scope"] = json!("clip");
                    } else {
                        e.args["scope"] = json!("selection");
                        e.select = Some(self.sel_notes.clone());
                    }
                }
            }
            Target::Cell | Target::Scene => {
                let (col, scene) = self.tools.cell.ok_or("Pick a cell in the launcher first")?;
                e.args["scene"] = json!(scene);
                if tl.target == Target::Cell {
                    e.args["track"] = json!(col);
                }
                if let Some(f) = e.args.as_object_mut().and_then(|o| o.remove("follow")) {
                    if f["type"].as_str().is_some_and(|x| !x.is_empty()) {
                        e.args["follow_actions"] = json!([f]);
                    }
                }
            }
            Target::Track => {
                let c = clip.and_then(|c| self.project.clip(c)).ok_or("Open a MIDI clip in the piano roll first (its track is the one changed)")?;
                e.track = Some(c.track);
            }
            Target::SelTrack | Target::SelTarget | Target::AudioClip => crate::w7_ui::target(self, tl, &mut e)?,
        }
        crate::w7_ui::complete(self, tl, &mut e)?;
        crate::w18_tools::complete(self, tl, &mut e)?;
        if tl.cmd.starts_with("chord.") || tl.cmd.starts_with("scale.") {
            e.refresh.extend([ToolKey::Chords, ToolKey::Scale(clip)]);
        }
        if tl.cmd.starts_with("session.") {
            e.refresh.extend([ToolKey::Session, ToolKey::Setlist, ToolKey::Follow]);
        }
        if tl.cmd.starts_with("mts.") {
            e.refresh.push(ToolKey::Mts);
        }
        if tl.cmd.starts_with("groove.") {
            e.refresh.push(ToolKey::Grooves);
        }
        if tl.cmd.starts_with("key_names.") {
            e.refresh.extend(e.track.map(ToolKey::KeyNames));
        }
        if tl.journal {
            return Ok(ToolAsk::Edit(e));
        }
        // A read or view state: sent as it is (the clip id added here, there is no store edit).
        let mut args = e.args;
        if let Some(c) = e.clip.and_then(|c| self.engine_clip_id(c)) {
            args["clip"] = json!(c);
        }
        if let Some(sel) = &e.select {
            let _ = sel;
        }
        let mut refresh = e.refresh;
        refresh.extend(e.notes_of.map(ToolKey::NoteRows));
        if tl.cmd.starts_with("tuner.") {
            refresh.push(ToolKey::Tuner);
        }
        Ok(ToolAsk::Do { cmd: tl.cmd, args, refresh })
    }

    /// The engine id of a clip for a plain command (`clip-<n>`; a clip the engine has not named is refused).
    pub fn engine_clip_id(&self, c: ClipId) -> Option<String> {
        (c < 10_000_000).then(|| format!("clip-{c}"))
    }
    pub fn engine_track_id(&self, t: TrackId) -> Option<String> {
        (t < 5_000_000).then(|| format!("trk-{t}"))
    }

    fn send_ask(&mut self, ask: ToolAsk, label: Option<&'static str>) {
        match self.engine.tool(ask) {
            Ok(m) => {
                if let Some(l) = label {
                    self.record_engine_step(l);
                    self.status = format!("{l} (one undo step)");
                } else if !m.is_empty() {
                    self.status = m;
                }
            }
            Err(e) => self.status = format!("Not sent: {e}"),
        }
    }

    pub fn run_tool(&mut self, c: TCmd) {
        match c {
            TCmd::Run(cmd) => {
                let Some(tl) = tool(cmd) else {
                    self.status = format!("No tool {cmd}");
                    return;
                };
                match self.tool_ask(tl) {
                    Ok(ask) => {
                        if tl.cmd == "note.select_where" {
                            self.tools.adopt = self.pr_geometry().map(|g| g.0);
                        }
                        crate::w14_tools::before(self, tl);
                        self.send_ask(ask, tl.journal.then_some(tl.title));
                        if tl.cmd == "note.move_to_track" {
                            // The selection leaves this clip with its notes.
                            self.sel_notes.clear();
                        }
                    }
                    Err(e) => self.status = e,
                }
            }
            TCmd::Step { tool: cmd, field, by } => {
                let Some((tl, fd)) = tool(cmd).and_then(|t| t.fields.iter().find(|f| f.name == field).map(|f| (t, f))) else { return };
                let cur = self.tool_text(cmd, fd);
                let next = match fd.kind {
                    Kind::Bool => (!matches!(cur.as_str(), "true" | "on" | "yes" | "1")).to_string(),
                    Kind::Choice(_) | Kind::RootIndex => {
                        let list = self.tool_choices(tl, fd);
                        if list.is_empty() {
                            self.status = format!("{}: the engine has not listed its choices yet", fd.label);
                            return;
                        }
                        let i = list.iter().position(|x| *x == cur || (fd.kind == Kind::RootIndex && cur.parse::<usize>().ok() == Some(list.iter().position(|y| y == x).unwrap_or(99))));
                        let n = list.len() as i32;
                        list[((i.map_or(-1, |i| i as i32) + by).rem_euclid(n)) as usize].clone()
                    }
                    Kind::Int | Kind::Num => {
                        let x: f64 = cur.trim().parse().unwrap_or(0.0);
                        let step = if fd.kind == Kind::Num { 0.1 } else { 1.0 };
                        let y = ((x + by as f64 * step) * 1000.0).round() / 1000.0;
                        if check_range(self.engine.tools(), cmd, fd.name, fd.label, y).is_err() { cur } else { format!("{y}") }
                    }
                    _ => cur,
                };
                self.tools.values.insert((cmd, field), next);
            }
            TCmd::EditField(k) => {
                let text = k.and_then(|(c, f)| tool(c).and_then(|t| t.fields.iter().find(|x| x.name == f)).map(|fd| self.tool_text(c, fd))).unwrap_or_default();
                self.tools.edit = rune::TextEdit::new(&text);
                self.tools.edit.focused = k.is_some();
                self.tools.editing = k;
            }
            TCmd::Set { tool: cmd, field, value } => {
                self.tools.values.insert((cmd, field), value);
                self.tools.editing = None;
            }
            TCmd::Open(o) => self.tools.open = o,
            TCmd::Ask(ask, label) => self.send_ask(ask, label),
            TCmd::CtlLane(None) => self.next_ctl_lane(),
            TCmd::CtlLane(k) => self.set_ctl_lane(k),
            TCmd::CtlOff => self.set_ctl_lane(None),
            TCmd::StepInput => self.toggle_step_input(),
            TCmd::Across => {
                self.tools.across = !self.tools.across;
                self.status = if self.tools.across { "The note tools run on the open clip and every selected MIDI clip" } else { "The note tools run on the open clip" }.into();
            }
            TCmd::Perform => self.toggle_perform(),
            TCmd::Lane(l) => {
                self.tools.lane = l;
                self.status = format!("The lane under the notes shows {}", l.name().to_lowercase());
            }
            TCmd::Show(p) => self.show_w4(p),
            TCmd::Cell(c) => self.tools.cell = c,
            TCmd::StepTicks(t) => self.tools.step_ticks = t.clamp(3, 192),
            TCmd::Key(by) => {
                self.tools.values.insert(("note.transpose_in_key", "steps"), by.to_string());
                self.run_tool(TCmd::Run("note.transpose_in_key"));
            }
            TCmd::StopAll => self.send_ask(ToolAsk::Do { cmd: "session.stop_all", args: json!({}), refresh: vec![ToolKey::Session] }, None),
            TCmd::BackToArrangement => self.send_ask(ToolAsk::Do { cmd: "session.back_to_arrangement", args: json!({}), refresh: vec![ToolKey::Session] }, None),
            TCmd::LaunchScene(n) => self.send_ask(ToolAsk::Do { cmd: "session.launch_scene", args: json!({"scene": n}), refresh: vec![ToolKey::Session] }, None),
        }
    }

    /// Script lines: `tools.run CMD`, `tools.set CMD FIELD VALUE...`, `tools.lane NAME`, `view.launcher`,
    /// `view.steps`, `view.harmony`.
    pub fn tools_wants(&self) -> Vec<ToolKey> {
        let mut w = Vec::new();
        let clip = self.pr_clip.filter(|c| self.project.clip(*c).is_some_and(|c| c.is_midi()));
        let note_tools = self.notes_active() && self.show_inspector;
        if note_tools || self.w4_panel().is_some() || clip.is_some() || crate::w7_ui::needs_schemas(self) {
            w.push(ToolKey::Schemas);
        }
        if let Some(c) = clip {
            w.push(ToolKey::Scale(Some(c)));
            if let Some(t) = self.project.clip(c).map(|c| c.track) {
                w.push(ToolKey::KeyNames(t));
            }
            if self.tools.lane != Lane::Velocity || note_tools || self.tools.adopt.is_some() {
                w.push(ToolKey::NoteRows(c));
            }
            if note_tools {
                w.extend([ToolKey::Grooves, ToolKey::Controllers(c)]);
            }
        }
        w.extend(crate::w7_ui::wants(self));
        if self.show_dock {
            match self.w4_panel() {
                Some(Panel::Launcher) => w.extend([ToolKey::Session, ToolKey::Patterns, ToolKey::Follow, ToolKey::Setlist]),
                Some(Panel::Steps) => {
                    if let Some(c) = clip {
                        w.push(ToolKey::Steps(c, self.tools.step_ticks.max(3)));
                    }
                }
                Some(Panel::Harmony) => w.extend([ToolKey::ScaleList, ToolKey::Chords, ToolKey::Progressions, ToolKey::Mts, ToolKey::Tuner, ToolKey::Grooves]),
                Some(Panel::Takes | Panel::Sample | Panel::Audio | Panel::Capture) | None => {}
            }
        }
        if note_tools {
            w.extend([ToolKey::ScaleList, ToolKey::Progressions]);
        }
        w.extend(self.ctl_wants());
        // W16: the comp list (the Lists tab) reads the take lanes too.
        w.extend(crate::w16::tool_wants(self));
        // W14: mute states for the Mute tool; the engine's chords while the key-marker menu is open.
        w.extend(crate::roll_tools::wants(self));
        w.extend(self.bend_wants());
        w.extend(crate::key_marks::wants(self));
        // W12: launcher changes are spoken while the transport plays (`speech.rs`).
        w.extend(crate::speech::tools_wants(self));
        w.sort();
        w.dedup();
        w
    }

    /// How soon the window must take another frame for the tools (`None`: not for them): while
    /// answers are awaited, and while a view that moves without an event (a launcher cell starting,
    /// the tuner) is shown.
    pub fn tools_wake_ms(&self) -> Option<u64> {
        let v = self.engine.tools()?;
        let polled = self.tools_wants().iter().map(|k| k.poll_ms()).filter(|ms| *ms > 0).min();
        if v.pending { Some(30) } else { polled }
    }

    /// Once a frame: tell the engine what is shown; take an engine selection that was asked for.
    pub fn follow_tools(&mut self) -> bool {
        if self.engine.tools().is_none() {
            return false;
        }
        let want = self.tools_wants();
        let _ = self.engine.tool(ToolAsk::Want(want));
        self.ctl_settle();
        if crate::w7_ui::layout_changed(self) {
            return true;
        }
        if let Some(c) = self.tools.adopt {
            let rows = self.engine.tools().and_then(|v| v.got.get(&ToolKey::NoteRows(c)).filter(|g| !g.stale).map(|g| g.value.clone()));
            if let Some(rows) = rows {
                if self.engine.idle() {
                    self.tools.adopt = None;
                    self.sel_notes = rows["notes"].as_array().into_iter().flatten().filter(|n| n["selected"] == true).filter_map(|n| n["note"].as_str().and_then(|x| x.strip_prefix("note-")).and_then(|x| x.parse().ok())).collect();
                    self.status = format!("{} notes selected by the engine's filter", self.sel_notes.len());
                    return true;
                }
            }
        }
        false
    }
}
