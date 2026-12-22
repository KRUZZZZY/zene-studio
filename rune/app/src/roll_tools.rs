//! W14: the piano roll's tools and its single-note audition.
//!
//! **Tools** are the Qt note editor's seven (`NoteCanvasInput.cpp`, named as `window.note_editor_set`
//! names them): draw, select, slice, erase, audition, paint and mute. Draw and Select are the roll's
//! own gestures (`roll.rs`); the others are strokes over the grid, each committed ONCE at the
//! release as one engine command and one undo step, as every note gesture is:
//! - erase: every note the stroke crosses, one `note.remove_many`;
//! - mute: every note it crosses (and the selection, when the first is selected) set to the opposite
//!   of the first note's state, one `note.edit`;
//! - slice: the notes on the rows the line spans that its end falls strictly inside, cut there, one
//!   `note.slice` (nothing is sent when it crosses none);
//! - paint: a note on every grid cell the stroke crosses, at most a grid step long, one `note.add_many`;
//! - audition: the key under the pointer sounds while held; dragging moves to the next key.
//!
//! Escape during a stroke cancels it: nothing is sent.
//!
//! **Audition** is the engine's `note.audition_start {track, key, velocity}` and `note.audition_stop`
//! (not journalled: no undo step, no event; measured). A press on the roll's keyboard, on a note, on
//! an empty cell with the Draw tool, or anywhere with the Audition tool holds the key until the
//! release; Notes > Sound Selected Note presses it for half a second (`duration_ms`). What is held is
//! the engine's answer (`held`), shown on the keyboard. Nothing here claims a sound: on a silent
//! audio device the engine plays into nothing, and the demo has no engine to ask.

use serde_json::json;

use crate::command::Command;
use crate::model::*;
use crate::state::*;
use crate::tools::{NO_TOOLS, ToolAsk, ToolEdit, ToolKey};
use crate::tools_ui::{TCmd, eid};

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum NoteTool {
    #[default]
    Draw,
    Select,
    Slice,
    Erase,
    Audition,
    Paint,
    Mute,
    /// The classic piano roll's own (`roll_classic.rs`).
    Strum,
    Bend,
}

impl NoteTool {
    /// In the engine's order (`window.tool_menu`'s entries).
    pub const ALL: [NoteTool; 7] = [NoteTool::Draw, NoteTool::Select, NoteTool::Slice, NoteTool::Erase, NoteTool::Audition, NoteTool::Paint, NoteTool::Mute];
    /// The classic piano roll's tools: in the Notes menu, not in the tool menu, which is the engine's
    /// note-editor list.
    pub const CLASSIC: [NoteTool; 2] = [NoteTool::Strum, NoteTool::Bend];
    /// The engine's name for the tool.
    pub fn id(self) -> &'static str {
        match self {
            NoteTool::Draw => "draw",
            NoteTool::Select => "select",
            NoteTool::Slice => "slice",
            NoteTool::Erase => "erase",
            NoteTool::Audition => "audition",
            NoteTool::Paint => "paint",
            NoteTool::Mute => "mute",
            NoteTool::Strum => "strum",
            NoteTool::Bend => "bend",
        }
    }
    pub fn of(id: &str) -> Option<NoteTool> {
        NoteTool::ALL.into_iter().find(|t| t.id() == id)
    }
    /// The Qt toolbar's names (`NoteEditorToolbar.cpp`).
    pub fn title(self) -> &'static str {
        match self {
            NoteTool::Draw => "Draw",
            NoteTool::Select => "Select",
            NoteTool::Slice => "Slice",
            NoteTool::Erase => "Delete",
            NoteTool::Audition => "Play",
            NoteTool::Paint => "Paint",
            NoteTool::Mute => "Mute",
            NoteTool::Strum => "Strum",
            NoteTool::Bend => "Pitch Bend",
        }
    }
    pub fn help(self) -> &'static str {
        match self {
            NoteTool::Draw => "Click an empty cell to add a note, drag a note to move it",
            NoteTool::Select => "Drag on empty cells to select the notes in a box",
            NoteTool::Slice => "Drag a line down across notes to cut them in two where it ends",
            NoteTool::Erase => "Drag across notes to delete them",
            NoteTool::Audition => "Hold a key or a note to hear it through the engine",
            NoteTool::Paint => "Drag to lay a note on every grid cell crossed",
            NoteTool::Mute => "Drag across notes to mute them (or unmute, when the first is muted)",
            NoteTool::Strum => "Drag a note of a selected chord to spread the chord's starts (Shift and up or down curves the spread)",
            NoteTool::Bend => "Drag on a note to draw its pitch curve, a semitone a row; Alt-drag or right-click removes nodes, Shift-click opens the curve lane",
        }
    }
    /// A stroke tool takes every press on the grid, on a note or not.
    pub fn strokes(self) -> bool {
        !matches!(self, NoteTool::Draw | NoteTool::Select)
    }
}

/// The roll's tool state and what a stroke has gathered so far.
#[derive(Clone, Debug, Default)]
pub struct RollX {
    pub tool: NoteTool,
    /// Erase and mute: the notes the stroke crossed.
    pub stroke: Vec<NoteId>,
    /// Mute: what the stroke sets (decided by the first note crossed).
    pub mute_to: Option<bool>,
    /// Paint: (pitch, start in the clip) of every cell crossed.
    pub painted: Vec<(u8, i64)>,
    /// Slice: the line from the press to the pointer, in the grid's points.
    pub line: Option<[f32; 4]>,
    last: [f32; 2],
    /// The key this window's press holds on the engine: (track, key).
    pub sounding: Option<(TrackId, u8)>,
    /// The clip whose `note.list` rows stay wanted (mute states) once the Mute tool was used on it.
    pub rows_for: Option<ClipId>,
    /// The pointer anywhere in the window (the tool menu opens there) and the window's size.
    pub pointer: Option<[f32; 2]>,
    pub window: [f32; 2],
    /// W18 (`roll_classic.rs`): the row height, the stroke in progress, and the curve last sent.
    pub row_level: i8,
    pub strum: Option<crate::roll_classic::Strum>,
    pub bend: Option<crate::roll_classic::Bend>,
    pub bent: Option<(Vec<NoteId>, crate::roll_classic::Points, u64)>,
    /// Ctrl+wheel over the keyboard, gathered up to a step of the row height.
    pub wheel: f32,
    /// W14 (`key_marks.rs`): the marked keys and the keyboard's menu.
    pub marks: crate::key_marks::Marks,
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum RollCmd {
    Tool(NoteTool),
    /// Press the lead selected note's key for half a second (the keyboard's way to hear a note).
    Sound,
    Marks(crate::key_marks::MarkCmd),
    Classic(crate::roll_classic::ClassicCmd),
}

/// The note under a point of the grid (the grid's own points).
pub fn note_at(s: &App, x: f32, y: f32) -> Option<Note> {
    let (t, p) = (s.pr_x_to_tick(x), crate::roll::pitch_at(s, y));
    s.pr_notes().iter().rev().find(|n| n.pitch == p && t >= n.start as f64 && t < (n.start + n.len) as f64).copied()
}

/// The tools the menus offer: the engine's own list when it publishes one (`window.note_editor_set`'s
/// `tool`), each with the tool Rune has for it (`None`: a tool this build does not know).
pub fn offered(s: &App) -> Vec<(String, Option<NoteTool>)> {
    let live = s.engine.tools().map(|v| v.choices("window.note_editor_set", "tool")).unwrap_or_default();
    if live.is_empty() {
        return NoteTool::ALL.iter().map(|t| (t.id().to_string(), Some(*t))).collect();
    }
    live.into_iter().map(|id| (id.clone(), NoteTool::of(&id))).collect()
}

/// Views the tools need beside the roll's own.
pub fn wants(s: &App) -> Vec<ToolKey> {
    match (s.pr_clip, s.rollx.rows_for) {
        (Some(c), Some(r)) if c == r => vec![ToolKey::NoteRows(c)],
        (Some(c), _) if s.rollx.tool == NoteTool::Mute => vec![ToolKey::NoteRows(c)],
        _ => Vec::new(),
    }
}

/// Whether the engine reports a note muted (`None`: its rows are not read).
pub fn muted(s: &App, clip: ClipId, note: NoteId) -> Option<bool> {
    s.engine.tools()?.note_row(clip, note).map(|r| r["muted"] == true)
}

/// The keys the engine's audition holds on the open clip's track, as it last answered.
pub fn held(s: &App) -> Vec<u8> {
    let Some(v) = s.engine.tools().and_then(|v| v.last.get("note.audition")) else { return Vec::new() };
    let track = s.pr_clip.and_then(|c| s.project.clip(c)).and_then(|c| s.engine_track_id(c.track));
    if v["track"].as_str() != track.as_deref() {
        return Vec::new();
    }
    v["held"].as_array().into_iter().flatten().filter_map(|k| k.as_u64().map(|k| k as u8)).collect()
}

impl App {
    pub fn roll_cmd(&mut self, c: RollCmd) {
        match c {
            RollCmd::Tool(t) => {
                self.rollx.tool = t;
                if t == NoteTool::Mute {
                    self.rollx.rows_for = self.pr_clip;
                }
                self.status = format!("Piano roll tool: {}. {}", t.title(), t.help());
            }
            RollCmd::Sound => self.sound_selected(),
            RollCmd::Marks(m) => self.mark_cmd(m),
            RollCmd::Classic(c) => self.classic_cmd(c),
        }
    }

    /// The open clip's track, when the engine can be asked to play its keyboard.
    fn sound_track(&self) -> Option<(TrackId, String)> {
        let track = self.pr_clip.and_then(|c| self.project.clip(c)).map(|c| c.track)?;
        self.engine.tools()?;
        Some((track, self.engine_track_id(track)?))
    }

    /// Hold `key` on the open clip's track (`note.audition_start`) until `sound_off`. `say`: the
    /// press was made to hear the key (the keyboard, the Audition tool), so the status says what
    /// was asked; a press that edits leaves the status to the edit.
    pub fn sound_on(&mut self, key: u8, vel: u8, say: bool) {
        let Some((track, id)) = self.sound_track() else {
            if say {
                self.status = if self.pr_clip.is_none() { "Open a MIDI clip first".into() } else { NO_TOOLS.into() };
            }
            return;
        };
        if self.rollx.sounding == Some((track, key)) {
            return;
        }
        self.sound_off();
        match self.engine.tool(ToolAsk::Do { cmd: "note.audition_start", args: json!({"track": id, "key": key, "velocity": vel.clamp(1, 127)}), refresh: vec![] }) {
            Ok(_) => {
                self.rollx.sounding = Some((track, key));
                if say {
                    self.status = format!("Asked the engine to sound {} (its audio device; a silent device plays nothing)", pitch_name(key));
                }
            }
            Err(e) => self.status = format!("Audition not started: {e}"),
        }
    }

    /// Release the key this window holds (`note.audition_stop`).
    pub fn sound_off(&mut self) {
        let Some((track, key)) = self.rollx.sounding.take() else { return };
        let Some(id) = self.engine_track_id(track) else { return };
        if let Err(e) = self.engine.tool(ToolAsk::Do { cmd: "note.audition_stop", args: json!({"track": id, "key": key}), refresh: vec![] }) {
            self.status = format!("Audition not stopped: {e}");
        }
    }

    fn sound_selected(&mut self) {
        let Some((_, id)) = self.sound_track() else {
            self.status = if self.pr_clip.is_none() { "Open a MIDI clip first".into() } else { NO_TOOLS.into() };
            return;
        };
        let (key, vel) = self.selected_notes().first().map_or((60, self.last_vel), |n| (n.pitch, n.vel));
        self.status = match self.engine.tool(ToolAsk::Do { cmd: "note.audition_start", args: json!({"track": id, "key": key, "velocity": vel.clamp(1, 127), "duration_ms": 500}), refresh: vec![] }) {
            Ok(_) => format!("Asked the engine to sound {} for half a second (its audio device; a silent device plays nothing)", pitch_name(key)),
            Err(e) => format!("Audition not started: {e}"),
        };
    }

    fn mark_stroke(&mut self, n: Option<Note>) {
        let Some(n) = n else { return };
        if self.rollx.tool == NoteTool::Mute && self.rollx.mute_to.is_none() {
            let was = self.pr_clip.and_then(|c| muted(self, c, n.id)).unwrap_or(false);
            self.rollx.mute_to = Some(!was);
        }
        if !self.rollx.stroke.contains(&n.id) {
            self.rollx.stroke.push(n.id);
        }
    }

    fn paint_cell(&mut self, x: f32, y: f32, alt: bool) {
        let Some((_, cstart, clen)) = self.pr_geometry() else { return };
        let g = self.grid(alt).max(ENGINE_TICK);
        let start = snap_floor(cstart + self.pr_x_to_tick(x).max(0.0) as i64, g) - cstart;
        let cell = (crate::roll::pitch_at(self, y), start);
        if start >= 0 && start < clen && !self.rollx.painted.contains(&cell) {
            self.rollx.painted.push(cell);
        }
    }

    /// Every 2 points of the pointer's travel since the last event, so a fast stroke misses nothing.
    fn along(&mut self, x: f32, y: f32, mut f: impl FnMut(&mut App, f32, f32)) {
        let [x0, y0] = self.rollx.last;
        let n = (((x - x0).abs().max((y - y0).abs()) / 2.0).ceil() as i32).max(1);
        for i in 1..=n {
            let k = i as f32 / n as f32;
            f(self, x0 + (x - x0) * k, y0 + (y - y0) * k);
        }
        self.rollx.last = [x, y];
    }

    /// A press, move or release of a stroke tool at a point of the grid. False with the Draw or
    /// Select tool: the roll's own gestures take it.
    pub fn tool_stroke(&mut self, phase: rune::Phase, x: f32, y: f32, cancelled: bool, mods: rune::Mods) -> bool {
        let (tool, alt) = (self.rollx.tool, mods.alt);
        if !tool.strokes() {
            return false;
        }
        self.pr_active = true;
        match tool {
            NoteTool::Strum => self.strum(phase, x, y, cancelled, mods.shift),
            NoteTool::Bend => self.bend(phase, x, y, cancelled, mods),
            _ => self.sweep(tool, phase, x, y, cancelled, alt),
        }
        true
    }

    fn sweep(&mut self, tool: NoteTool, phase: rune::Phase, x: f32, y: f32, cancelled: bool, alt: bool) {
        match phase {
            rune::Phase::Down => {
                self.rollx.stroke.clear();
                self.rollx.painted.clear();
                self.rollx.mute_to = None;
                self.rollx.last = [x, y];
                match tool {
                    NoteTool::Erase | NoteTool::Mute => self.mark_stroke(note_at(self, x, y)),
                    NoteTool::Slice => self.rollx.line = Some([x, y, x, y]),
                    NoteTool::Paint => self.paint_cell(x, y, alt),
                    _ => self.audition_at(x, y),
                }
            }
            rune::Phase::Move => match tool {
                NoteTool::Erase | NoteTool::Mute => self.along(x, y, |s, x, y| s.mark_stroke(note_at(s, x, y))),
                NoteTool::Slice => {
                    if let Some(l) = &mut self.rollx.line {
                        (l[2], l[3]) = (x, y);
                    }
                }
                NoteTool::Paint => self.along(x, y, |s, x, y| s.paint_cell(x, y, alt)),
                _ => self.audition_at(x, y),
            },
            rune::Phase::Up => {
                if !cancelled {
                    self.commit_stroke(tool, alt);
                } else if tool != NoteTool::Audition {
                    self.status = "Cancelled: nothing was changed".into();
                }
                self.sound_off();
                self.rollx.stroke.clear();
                self.rollx.painted.clear();
                self.rollx.line = None;
            }
        }
    }

    fn audition_at(&mut self, x: f32, y: f32) {
        match note_at(self, x, y) {
            Some(n) => self.sound_on(n.pitch, n.vel, true),
            None => self.sound_on(crate::roll::pitch_at(self, y), self.last_vel, true),
        }
    }

    fn commit_stroke(&mut self, tool: NoteTool, alt: bool) {
        let Some((clip, cstart, clen)) = self.pr_geometry() else { return };
        match tool {
            NoteTool::Erase => {
                let ids = std::mem::take(&mut self.rollx.stroke);
                if ids.is_empty() {
                    return;
                }
                self.sel_notes.retain(|n| !ids.contains(n));
                self.edit("Erase notes", |p| {
                    if let Some(notes) = p.clip_mut(clip).and_then(|c| c.notes_mut()) {
                        notes.retain(|n| !ids.contains(&n.id));
                    }
                });
                self.status = format!("Erased {} note{} (one undo step)", ids.len(), if ids.len() == 1 { "" } else { "s" });
            }
            NoteTool::Mute => self.commit_mute(clip),
            NoteTool::Slice => self.commit_slice(clip, cstart, alt),
            NoteTool::Paint => {
                let cells = std::mem::take(&mut self.rollx.painted);
                let len = self.last_note_len.min(self.grid(alt)).max(ENGINE_TICK);
                let vel = self.last_vel;
                let mut made = Vec::new();
                self.edit("Paint notes", |p| {
                    let mut next = p.next_id;
                    let Some(notes) = p.clip_mut(clip).and_then(|c| c.notes_mut()) else { return };
                    for (pitch, start) in &cells {
                        next += 1;
                        made.push(next);
                        notes.push(Note { id: next, start: *start, len: len.min(clen - start), pitch: *pitch, vel });
                    }
                    p.next_id = next;
                });
                if !made.is_empty() {
                    self.status = format!("Painted {} note{} (one undo step)", made.len(), if made.len() == 1 { "" } else { "s" });
                    self.sel_notes = made;
                }
            }
            _ => {}
        }
    }

    fn commit_mute(&mut self, clip: ClipId) {
        let mut ids = std::mem::take(&mut self.rollx.stroke);
        let Some(to) = self.rollx.mute_to.take() else { return };
        // As the Qt tool: a stroke that starts on a selected note takes the selection with it.
        if ids.first().is_some_and(|n| self.sel_notes.contains(n)) {
            for n in self.sel_notes.clone() {
                if !ids.contains(&n) {
                    ids.push(n);
                }
            }
        }
        let edits: Result<Vec<_>, String> = ids.iter().map(|n| eid(*n).map(|id| json!({"note": id, "muted": to}))).collect();
        match edits {
            Ok(edits) => {
                self.rollx.rows_for = Some(clip);
                let e = ToolEdit::new("note.edit", json!({"edits": edits})).on_clip(clip);
                self.run(Command::Tools(TCmd::Ask(ToolAsk::Edit(e), Some(if to { "Mute notes" } else { "Unmute notes" }))));
            }
            Err(e) => self.status = e,
        }
    }

    fn commit_slice(&mut self, clip: ClipId, cstart: i64, alt: bool) {
        let Some([_, y0, x1, y1]) = self.rollx.line.take() else { return };
        let g = self.grid(alt).max(ENGINE_TICK);
        let at = snap_to(cstart + self.pr_x_to_tick(x1) as i64, g) - cstart;
        let at = at - at.rem_euclid(ENGINE_TICK);
        let (hi, lo) = (crate::roll::pitch_at(self, y0.min(y1)), crate::roll::pitch_at(self, y0.max(y1)));
        let ids: Vec<NoteId> = self.pr_notes().iter().filter(|n| (lo..=hi).contains(&n.pitch) && n.start < at && n.start + n.len > at).map(|n| n.id).collect();
        if ids.is_empty() {
            self.status = format!("The slice line at {} crosses no note: nothing was cut", bar_beat(cstart + at));
            return;
        }
        let mut e = ToolEdit::new("note.slice", json!({"at": at / ENGINE_TICK})).on_clip(clip);
        e.notes = Some(ids);
        self.run(Command::Tools(TCmd::Ask(ToolAsk::Edit(e), Some("Slice notes"))));
    }
}
