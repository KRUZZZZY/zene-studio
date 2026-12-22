//! W18: what the classic Qt piano roll (`src/gui/editors/PianoRoll.cpp`) has beside the note editor's
//! tools: the length tools (Fill, Cut Overlaps, Min and Max Length as Last), Reverse Notes, Glue, the Strum
//! tool, the drawn Pitch Bend tool and vertical zoom. As in Qt a length tool or Reverse acts on the
//! selected notes, or on every note of the clip when none is selected.
//!
//! Each edit is ONE engine command and undo step: `note.edit` for lengths and positions,
//! `note.pitch_curve_set` for a bend, `note.glue` for Glue. The rules are the Qt functions', with one difference that is
//! this roll's own rule: a note never ends past its clip, so Fill and Min Length stop at the clip's
//! end (Qt lets the note overhang).
//!
//! **Pitch Bend** draws a note's own curve on the note, a semitone per key row. A press puts a node at
//! the nearest grid step from the note's start (or picks up the one there) and the drag carries it;
//! Alt-drag erases the nodes it crosses, a right-click the one under it. The curve's first node always
//! exists and moves only up and down. With notes selected, all of them get the curve, the one nearest
//! the pointer leading; `note.pitch_curve_set` writes ONE curve per call, so when the selected notes'
//! curves differ only that note is bent and the tag beside it says so. Curves are read (one
//! `note.pitch_curve_get` a note: `note.list` does not say which notes have one) and drawn while this
//! tool is in force. By keyboard the same curve is the Note Pitch Curve lane's (`ctl_lane.rs`),
//! which Shift-click opens.
//!
//! Not here, because the engine has no command for it: clip import and export as `.xpt`.

use rune::shape::LineCap;
use rune::{El, Phase, Shape, canvas};
use serde_json::json;

use crate::command::Command;
use crate::ctl_lane::Ctl;
use crate::model::*;
use crate::roll_tools::{NoteTool, note_at};
use crate::state::*;
use crate::theme::*;
use crate::tools::{ToolAsk, ToolEdit, ToolKey};
use crate::tools_ui::TCmd;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ClassicCmd {
    Fill,
    CutOverlaps,
    MinLength,
    MaxLength,
    Reverse,
    /// Notes that touch or overlap on one key become one (`note.glue`).
    Glue,
    /// Taller (1) or shorter (-1) key rows, or the default height (0).
    Rows(i8),
}

/// The Qt editor's vertical zoom levels; `RollX::row_level` counts from the default, 100%.
const ROW_LEVELS: [f32; 8] = [0.25, 0.5, 1.0, 1.5, 2.0, 2.5, 3.0, 4.0];
const ROW_DEFAULT: i8 = 2;
/// Rows lower than this carry no text.
pub const TEXT_ROW: f32 = 12.0;
/// Notes whose curves are read for the Pitch Bend tool, at most (the selected ones first).
const MAX_CURVES: usize = 64;
/// The engine's limit (`note.pitch_curve_set`), in semitones.
const MAX_BEND: f64 = 60.0;

pub type Points = Vec<(i64, f64)>;

/// A stroke of the Pitch Bend tool.
#[derive(Clone, Debug)]
pub struct Bend {
    /// The note the pointer is measured from.
    lead: Note,
    /// The notes the curve is written to.
    notes: Vec<NoteId>,
    was: Points,
    /// The curve without the node being carried.
    rest: Points,
    /// The curve as drawn now.
    now: Points,
    /// The carried node may leave the note's start (the first node may not).
    free: bool,
    erase: Option<i64>,
    /// Only `lead` of the selected notes is bent (their curves differ): said beside the note.
    alone: bool,
}

/// A stroke of the Strum tool: the selected chords (low to high) and the pressed note's place in its.
#[derive(Clone, Debug)]
pub struct Strum {
    chords: Vec<Vec<Note>>,
    ratio: f32,
    from: [f32; 2],
}

// ---- the length tools --------------------------------------------------------------------

/// Notes with new lengths or starts, by Qt's rules: `picked` are changed, `all` are the clip's.
pub fn shaped(cmd: ClassicCmd, picked: &[Note], all: &[Note], last_len: i64, clen: i64, bar_end: impl Fn(i64) -> i64) -> Vec<Note> {
    let next = |at: i64, own: bool| all.iter().map(|n| n.start).filter(|s| if own { *s > at } else { *s >= at }).min();
    let end = |n: &Note| n.start + n.len;
    let (first, last) = (picked.iter().map(|n| n.start).min().unwrap_or(0), picked.iter().map(end).max().unwrap_or(0));
    picked.iter().map(|n| {
        let mut n = *n;
        // Never past the clip's end, and never shorter for it than the note was.
        let longer = |n: &Note, len: i64| len.min(clen - n.start).max(n.len);
        match cmd {
            // To the next note that starts at or after its end; the last ones to the end of the last bar.
            ClassicCmd::Fill => n.len = longer(&n, next(end(&n), false).unwrap_or_else(|| bar_end(last)) - n.start),
            // To the next start after its own: a chord's notes do not cut one another.
            ClassicCmd::CutOverlaps => n.len = next(n.start, true).map_or(n.len, |s| n.len.min(s - n.start)),
            ClassicCmd::MinLength => n.len = longer(&n, last_len),
            ClassicCmd::MaxLength => n.len = n.len.min(last_len),
            // Mirrored in time inside the span the notes cover.
            ClassicCmd::Reverse => n.start = last - (n.start - first) - n.len,
            ClassicCmd::Glue | ClassicCmd::Rows(_) => {}
        }
        n
    }).collect()
}

/// Chords as the Strum tool sees them: notes that overlap in time, each chord sorted low to high.
fn chords(mut notes: Vec<Note>) -> Vec<Vec<Note>> {
    notes.sort_by_key(|n| (n.start, std::cmp::Reverse(n.pitch)));
    let mut out: Vec<Vec<Note>> = Vec::new();
    let mut until = i64::MIN;
    for n in notes {
        if n.start >= until || out.is_empty() {
            out.push(Vec::new());
        }
        until = until.max(n.start + n.len);
        out.last_mut().unwrap().push(n);
    }
    for c in &mut out {
        c.sort_by_key(|n| n.pitch);
    }
    out
}

/// How far a note at height `h` (0..1 up its chord) moves when the pressed one, at `r`, moves by 1.
fn strum_ratio(h: f32, r: f32) -> f32 {
    if h == r { 1.0 } else if h < r { h / r } else { (1.0 - h) / (1.0 - r) }
}

impl App {
    /// The height of a key's row in the piano roll.
    pub fn row_h(&self) -> f32 {
        NOTE_H * ROW_LEVELS[(ROW_DEFAULT + self.rollx.row_level) as usize]
    }

    /// Step the row height (0: the default), keeping the pitch at `anchor` (the grid's y) in place.
    pub fn zoom_rows(&mut self, by: i8, anchor: f32) {
        let row = (self.pr_scroll_y + anchor) / self.row_h();
        self.rollx.row_level = if by == 0 { 0 } else { (self.rollx.row_level + by.signum()).clamp(-ROW_DEFAULT, ROW_LEVELS.len() as i8 - 1 - ROW_DEFAULT) };
        self.pr_set_scroll_y(row * self.row_h() - anchor);
        self.status = format!("Key rows at {:.0}% height", self.row_h() / NOTE_H * 100.0);
    }

    pub fn classic_cmd(&mut self, c: ClassicCmd) {
        if let ClassicCmd::Rows(by) = c {
            return self.zoom_rows(by, self.pr_rect[3] / 2.0);
        }
        let Some((clip, cstart, clen)) = self.pr_geometry() else {
            self.status = "Open a MIDI clip first".into();
            return;
        };
        let (what, did, none) = match c {
            ClassicCmd::Fill => ("Fill", "lengthened", "no note has room before the next"),
            ClassicCmd::CutOverlaps => ("Cut overlaps", "shortened", "no note reaches past the next one's start"),
            ClassicCmd::MinLength => ("Min length as last", "lengthened", "no note is shorter than the last one's length"),
            ClassicCmd::MaxLength => ("Max length as last", "shortened", "no note is longer than the last one's length"),
            _ => ("Reverse notes", "moved", "the notes read the same backwards"),
        };
        let all = self.pr_notes().to_vec();
        let picked = Some(self.selected_notes()).filter(|n| !n.is_empty()).unwrap_or_else(|| all.clone());
        // The end of the bar a tick of the clip falls in, by the clip's own bars as in Qt.
        if c == ClassicCmd::Glue {
            return self.glue(clip, picked);
        }
        let bar = crate::metre::Metre::of(self.engine.arrange()).at(cstart).bar_len().max(1);
        let new = shaped(c, &picked, &all, self.last_note_len, clen, |t| (t + bar - 1).div_euclid(bar) * bar);
        let changed = new.iter().filter(|n| !picked.contains(n)).count();
        self.pr_active = true;
        if changed == 0 {
            self.status = format!("{what}: {none}; nothing was changed");
            return;
        }
        self.edit(what, |p| {
            for n in p.clip_mut(clip).and_then(|c| c.notes_mut()).into_iter().flatten() {
                if let Some(x) = new.iter().find(|x| x.id == n.id) {
                    *n = *x;
                }
            }
        });
        self.status = format!("{what}: {changed} note{} {did} (one undo step)", if changed == 1 { "" } else { "s" });
    }

    fn glue(&mut self, clip: ClipId, mut notes: Vec<Note>) {
        self.pr_active = true;
        notes.sort_by_key(|n| (n.pitch, n.start));
        if !notes.windows(2).any(|w| w[0].pitch == w[1].pitch && w[1].start <= w[0].start + w[0].len) {
            self.status = "Glue: no two notes on one key touch or overlap; nothing was changed".into();
            return;
        }
        let mut e = ToolEdit::new("note.glue", json!({})).on_clip(clip);
        e.notes = Some(notes.iter().map(|n| n.id).collect());
        self.run(Command::Tools(TCmd::Ask(ToolAsk::Edit(e), Some("Glue notes"))));
    }

    // ---- the Strum tool ------------------------------------------------------------------

    pub fn strum(&mut self, phase: Phase, x: f32, y: f32, cancelled: bool, warp: bool) {
        match phase {
            Phase::Down => {
                let Some(n) = note_at(self, x, y).filter(|n| self.sel_notes.contains(&n.id)) else {
                    self.status = "Strum: select the chords first, then drag one of their notes".into();
                    return;
                };
                let chords = chords(self.selected_notes());
                let own = chords.iter().find(|c| c.iter().any(|m| m.id == n.id)).cloned().unwrap_or_default();
                if own.len() < 2 {
                    self.status = "Strum: that note stands alone; select the whole chord".into();
                    return;
                }
                let ratio = own.iter().position(|m| m.id == n.id).unwrap_or(0) as f32 / (own.len() - 1) as f32;
                self.begin_note_gesture("Strum notes");
                self.rollx.strum = Some(Strum { chords, ratio, from: [x, y] });
            }
            Phase::Move => {
                let (Some(st), Some((clip, cstart, clen))) = (self.rollx.strum.clone(), self.pr_geometry()) else { return };
                let by = (x - st.from[0]) as f64 / self.pr_px_per_tick();
                let power = 10f32.powf(0.01 * (y - st.from[1]));
                let mut to = Vec::new();
                for c in st.chords.iter().filter(|c| c.len() > 1) {
                    for (i, n) in c.iter().enumerate() {
                        let r = strum_ratio(i as f32 / (c.len() - 1) as f32, st.ratio);
                        let r = if warp { r.powf(power) } else { r };
                        let d = (by * r as f64) as i64 / ENGINE_TICK * ENGINE_TICK;
                        to.push((n.id, (n.start + d).min(clen - n.len).max(0)));
                    }
                }
                for n in self.project.clip_mut(clip).and_then(|c| c.notes_mut()).into_iter().flatten() {
                    if let Some(t) = to.iter().find(|t| t.0 == n.id) {
                        n.start = t.1;
                    }
                }
                let lead = self.sel_notes.first().and_then(|id| self.pr_notes().iter().find(|n| n.id == *id)).copied();
                self.pr_tag = lead.map(|n| note_tag(&n, cstart));
            }
            Phase::Up => {
                if self.rollx.strum.take().is_some() {
                    if cancelled { self.cancel_gesture() } else { self.end_gesture() }
                }
            }
        }
    }

    // ---- the Pitch Bend tool -------------------------------------------------------------

    /// The notes whose curves the Pitch Bend tool needs: the selected ones, then those in view.
    fn bend_notes(&self) -> Vec<NoteId> {
        let (w, h, rh) = (self.pr_rect[2].max(100.0), self.pr_rect[3].max(40.0), self.row_h());
        let mut ids: Vec<NoteId> = self.selected_notes().iter().map(|n| n.id).collect();
        for n in self.pr_notes() {
            let (x0, x1) = (self.pr_tick_to_x(n.start as f64), self.pr_tick_to_x((n.start + n.len) as f64));
            let y = (PITCH_HI - n.pitch) as f32 * rh - self.pr_scroll_y;
            if x1 >= 0.0 && x0 <= w && y + rh >= 0.0 && y <= h && !ids.contains(&n.id) {
                ids.push(n.id);
            }
        }
        ids.truncate(MAX_CURVES);
        ids
    }

    pub fn bend_wants(&self) -> Vec<ToolKey> {
        match self.pr_clip {
            Some(c) if self.rollx.tool == NoteTool::Bend => self.bend_notes().into_iter().map(|n| ToolKey::PitchCurve(c, n)).collect(),
            _ => Vec::new(),
        }
    }

    /// A note's curve: an edit just sent until the engine's read of it lands, else what the engine
    /// answered (`None`: not read).
    pub fn bend_of(&self, note: NoteId) -> Option<Points> {
        let v = self.engine.tools()?;
        if let Some((ids, p, version)) = &self.rollx.bent {
            if ids.contains(&note) && (v.pending || v.version <= *version) {
                return Some(p.clone());
            }
        }
        let p = v.get(&ToolKey::PitchCurve(self.pr_clip?, note))?["points"].as_array()?;
        Some(p.iter().map(|p| (p["tick"].as_i64().unwrap_or(0) * ENGINE_TICK, p["semitones"].as_f64().unwrap_or(0.0))).collect())
    }

    /// The selected note whose curve is nearest a point of the grid.
    fn bend_lead(&self, x: f32, y: f32) -> Option<Note> {
        let t = self.pr_x_to_tick(x) as i64;
        let key = PITCH_HI as f64 + 0.5 - ((y + self.pr_scroll_y) / self.row_h()) as f64;
        let score = |n: &Note| {
            let p = self.bend_of(n.id).unwrap_or_default();
            let dy = (key - n.pitch as f64 - value_at(&p, t - n.start)).abs() * self.row_h() as f64;
            let end = p.last().map_or(0, |l| l.0).max(n.len);
            let dx = (t - n.start - end).max(0) as f64 * self.pr_px_per_tick();
            dx * dx + dy * dy
        };
        self.selected_notes().into_iter().filter(|n| t >= n.start).min_by(|a, b| score(a).total_cmp(&score(b)))
    }

    /// The pointer as a node of `n`'s curve: ticks from its start on the grid, and semitones.
    fn bend_point(&self, n: &Note, x: f32, y: f32) -> (i64, f64) {
        let t = snap_to(self.pr_x_to_tick(x) as i64 - n.start, self.bend_step());
        let k = PITCH_HI as i32 - ((y + self.pr_scroll_y) / self.row_h()).floor() as i32 - n.pitch as i32;
        (t.max(0), (k as f64).clamp(-MAX_BEND, MAX_BEND))
    }
    fn bend_step(&self) -> i64 {
        self.grid(false).max(ENGINE_TICK)
    }

    pub fn bend(&mut self, phase: Phase, x: f32, y: f32, cancelled: bool, mods: rune::Mods) {
        match phase {
            Phase::Down => self.bend_start(x, y, mods.alt, mods.shift),
            Phase::Move => {
                let Some(b) = self.rollx.bend.clone() else { return };
                let (t, v) = self.bend_point(&b.lead, x, y);
                let now = match b.erase {
                    Some(from) => without(&b.now, from.min(t), from.max(t)),
                    None => with_node(&b.rest, if b.free { t.max(self.bend_step()) } else { 0 }, v, self.bend_step()),
                };
                let what = if b.erase.is_some() { format!("{} nodes", now.len()) } else { format!("{v:+} semitones") };
                self.pr_tag = Some(what + if b.alone { ", this note alone: the selected curves differ" } else { "" });
                if let Some(b) = &mut self.rollx.bend {
                    b.now = now;
                    b.erase = b.erase.map(|_| t);
                }
            }
            Phase::Up => {
                self.pr_tag = None;
                let Some(b) = self.rollx.bend.take() else { return };
                if cancelled {
                    self.status = "Cancelled: nothing was changed".into();
                } else {
                    self.bend_commit(b);
                }
            }
        }
    }

    fn bend_start(&mut self, x: f32, y: f32, erase: bool, lane: bool) {
        self.rollx.bend = None;
        let hit = note_at(self, x, y);
        if let (true, Some(n)) = (lane, hit) {
            self.sel_notes = vec![n.id];
            self.set_ctl_lane(Some(Ctl::PitchCurve));
            return;
        }
        if let (true, Some(n)) = (self.selected_notes().is_empty(), hit) {
            self.sel_notes = vec![n.id];
            // As in Qt: the click that selects a note with a curve does not also change the curve.
            if self.bend_of(n.id).is_some_and(|p| !p.is_empty()) {
                self.status = format!("{} selected: drag its nodes, or press again to add one", pitch_name(n.pitch));
                return;
            }
        }
        let Some(lead) = self.bend_lead(x, y) else {
            self.status = "Pitch bend: press on a note, or select notes and draw after their start".into();
            return;
        };
        let Some(was) = self.bend_of(lead.id) else {
            self.status = if self.engine.tools().is_none() { crate::tools::NO_TOOLS.into() } else { "Reading the note's pitch curve; press again".into() };
            return;
        };
        let picked = self.selected_notes();
        let same = picked.iter().all(|n| self.bend_of(n.id).as_ref() == Some(&was));
        let notes = if same { picked.iter().map(|n| n.id).collect() } else { vec![lead.id] };
        let (t, v) = self.bend_point(&lead, x, y);
        let full = if was.is_empty() { vec![(0, 0.0)] } else { was.clone() };
        let rest: Points = full.iter().filter(|p| p.0 != t || erase).copied().collect();
        let now = if erase { without(&full, t, t) } else { with_node(&rest, t, v, self.bend_step()) };
        self.rollx.bend = Some(Bend { lead, notes, was, rest, now, free: t != 0, erase: erase.then_some(t), alone: !same });
    }

    /// A right-click with the tool: the node of the nearest curve under it goes.
    pub fn bend_remove_at(&mut self, x: f32, y: f32) {
        self.bend_start(x, y, true, false);
        if let Some(b) = self.rollx.bend.take() {
            self.bend_commit(b);
        }
    }

    fn bend_commit(&mut self, b: Bend) {
        let Some(clip) = self.pr_clip else { return };
        // A lone node of 0 semitones is no curve to the engine.
        if b.now == b.was || (b.was.is_empty() && b.now == [(0, 0.0)]) {
            self.status = if b.erase.is_some() { "No node there but the first, which stays".into() } else { "The curve is unchanged".into() };
            return;
        }
        let points: Vec<_> = b.now.iter().map(|(t, v)| json!({"tick": t / ENGINE_TICK, "semitones": v})).collect();
        let mut e = ToolEdit::new("note.pitch_curve_set", json!({"points": points})).on_clip(clip).refreshing(b.notes.iter().map(|n| ToolKey::PitchCurve(clip, *n)).collect());
        e.notes = Some(b.notes.clone());
        let version = self.engine.tools().map_or(0, |v| v.version);
        self.rollx.bent = Some((b.notes, b.now, version));
        self.run(Command::Tools(TCmd::Ask(ToolAsk::Edit(e), Some("Bend notes"))));
    }
}

/// A curve's value at `t`: linear between nodes, level outside them (0 without nodes).
fn value_at(p: &Points, t: i64) -> f64 {
    match p.iter().position(|x| x.0 > t) {
        None => p.last().map_or(0.0, |x| x.1),
        Some(0) => p[0].1,
        Some(i) => p[i - 1].1 + (p[i].1 - p[i - 1].1) * (t - p[i - 1].0) as f64 / (p[i].0 - p[i - 1].0) as f64,
    }
}

/// `p` with a node at `t`, which replaces one there and any inside the grid step it starts.
fn with_node(p: &Points, t: i64, v: f64, step: i64) -> Points {
    let mut out: Points = p.iter().filter(|x| x.0 < t || x.0 >= t + step).copied().collect();
    out.push((t, v));
    out.sort_by_key(|x| x.0);
    out
}

/// `p` without the nodes from `a` to `b`; the first, at the note's start, stays.
fn without(p: &Points, a: i64, b: i64) -> Points {
    p.iter().filter(|x| x.0 == 0 || x.0 < a || x.0 > b).copied().collect()
}

/// The curves over the notes, while the Pitch Bend tool is in force.
pub fn curves(s: &App, t: &Theme, w: f32, h: f32) -> Option<El> {
    if s.rollx.tool != NoteTool::Bend {
        return None;
    }
    let rh = s.row_h();
    let mut sh = Shape::new();
    let mut count = 0;
    for id in s.bend_notes() {
        let Some(n) = s.pr_notes().iter().find(|n| n.id == id) else { continue };
        let drawn = s.rollx.bend.as_ref().filter(|b| b.notes.contains(&id)).map(|b| b.now.clone());
        let Some(p) = drawn.or_else(|| s.bend_of(id)).filter(|p| !p.is_empty()) else { continue };
        count += 1;
        let at = |x: &(i64, f64)| [s.pr_tick_to_x((n.start + x.0) as f64), ((PITCH_HI - n.pitch) as f32 + 0.5 - x.1 as f32) * rh - s.pr_scroll_y];
        let color = if s.sel_notes.contains(&id) { t.select } else { t.text };
        for q in p.windows(2) {
            sh = sh.line(at(&q[0]), at(&q[1]), 1.5, LineCap::Butt, color);
        }
        // The last value holds to the note's end.
        let l = p[p.len() - 1];
        if l.0 < n.len {
            sh = sh.line(at(&l), at(&(n.len, l.1)), 1.5, LineCap::Butt, color);
        }
        for q in &p {
            let [x, y] = at(q);
            sh = sh.fill(vec![[x, y - 3.5], [x + 3.5, y], [x, y + 3.5], [x - 3.5, y]], color);
        }
    }
    Some(canvas(sh).key("pr-curves").absolute(0.0, 0.0).size(w, h).label(format!("Pitch curves of {count} notes")).inert())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn n(id: u32, start: i64, len: i64, pitch: u8) -> Note {
        Note { id, start, len, pitch, vel: 100 }
    }
    fn lens(v: &[Note]) -> Vec<(i64, i64)> {
        v.iter().map(|n| (n.start, n.len)).collect()
    }

    #[test]
    fn the_length_tools_follow_the_qt_rules() {
        let bar = |t: i64| (t + 1919) / 1920 * 1920;
        // A chord of two (the longer one overlaps the third note), then a note with a gap before the last.
        let all = [n(1, 0, 480, 60), n(2, 0, 960, 64), n(3, 480, 240, 67), n(4, 960, 240, 72)];
        let run = |c, picked: &[Note], last| lens(&shaped(c, picked, &all, last, 3840, bar));
        assert_eq!(run(ClassicCmd::CutOverlaps, &all, 0), [(0, 480), (0, 480), (480, 240), (960, 240)], "a chord does not cut itself");
        assert_eq!(run(ClassicCmd::Fill, &all, 0), [(0, 480), (0, 960), (480, 480), (960, 960)], "the last note to the bar's end");
        assert_eq!(run(ClassicCmd::Fill, &all[2..3], 0), [(480, 480)], "every note of the clip is a neighbour, selected or not");
        assert_eq!(run(ClassicCmd::MinLength, &all, 480), [(0, 480), (0, 960), (480, 480), (960, 480)]);
        assert_eq!(run(ClassicCmd::MaxLength, &all, 480), [(0, 480), (0, 480), (480, 240), (960, 240)]);
        assert_eq!(run(ClassicCmd::Reverse, &all, 0), [(720, 480), (240, 960), (480, 240), (0, 240)]);
        // A note never ends past its clip, and is not shortened by that.
        assert_eq!(lens(&shaped(ClassicCmd::MinLength, &all[3..], &all, 960, 1300, bar)), [(960, 340)]);
        assert_eq!(lens(&shaped(ClassicCmd::MinLength, &all[3..], &all, 960, 1000, bar)), [(960, 240)]);
    }

    #[test]
    fn a_strum_groups_overlapping_notes_and_keeps_the_far_ends_of_the_chord() {
        let c = chords(vec![n(1, 0, 480, 60), n(2, 0, 480, 67), n(3, 0, 480, 64), n(4, 480, 480, 62)]);
        assert_eq!(c.iter().map(|c| c.iter().map(|n| n.id).collect::<Vec<_>>()).collect::<Vec<_>>(), [vec![1, 3, 2], vec![4]]);
        // Pressed at the top: the bottom stays. Pressed in the middle: both ends stay.
        assert_eq!([strum_ratio(0.0, 1.0), strum_ratio(0.5, 1.0), strum_ratio(1.0, 1.0)], [0.0, 0.5, 1.0]);
        assert_eq!([strum_ratio(0.0, 0.5), strum_ratio(0.5, 0.5), strum_ratio(1.0, 0.5)], [0.0, 1.0, 0.0]);
        assert_eq!([strum_ratio(0.0, 0.0), strum_ratio(1.0, 0.0)], [1.0, 0.0]);
    }

    #[test]
    fn a_curves_first_node_stays_and_a_node_replaces_what_its_step_covers() {
        let p = vec![(0, 0.0), (240, 2.0), (360, 1.0), (480, 4.0)];
        assert_eq!(without(&p, 0, 360), [(0, 0.0), (480, 4.0)]);
        assert_eq!(with_node(&p, 240, 5.0, 240), [(0, 0.0), (240, 5.0), (480, 4.0)]);
        assert_eq!([value_at(&p, 120), value_at(&p, 900), value_at(&vec![], 5)], [1.0, 4.0, 0.0]);
    }
}
