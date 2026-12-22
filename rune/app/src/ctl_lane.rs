//! W8: the piano roll's drawn controller lane, a second lane under the note-property lane. It
//! shows one curve at a time: a CC lane, pitch bend or aftertouch of the clip
//! (`clip.controllers_get`/`_set`), or the selected note's own pitch curve (`note.pitch_curve_*`)
//! or its time-varying MPE pitch, pressure or timbre (`note.expression_stream_*`). Points are
//! focusable objects; a click on the lane adds one, a drag across the lane draws the curve (a value
//! at every grid step it crosses, as the Qt lane; Alt-drag erases), a drag on a point moves it, a
//! double-click, a right-click or Delete removes one, arrows move it a grid step or change its value. Each edit replaces the
//! curve with ONE engine command at the gesture's end (one undo step: the engine replaces the whole
//! lane); the edited curve is shown until the engine's read of it lands. Values are checked against
//! the range the engine states (127, 16383 for pitch bend, +-60 semitones, the stream's cents)
//! before sending; a refusal is said in the engine's words.

use rune::{Cursor, Drag, El, Key, Phase, Tx, canvas, el, text};
use serde_json::{Value, json};

use crate::model::*;
use crate::state::*;
use crate::theme::*;
use crate::tools::{ToolAsk, ToolEdit, ToolKey};
use crate::tools_ui::TCmd;
use crate::ui::hint;

/// Engine ticks per UI tick.
const TS: i64 = 10;
const DOT: f32 = 8.0;

/// What the controller lane shows.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Ctl {
    Cc(u8),
    PitchBend,
    Aftertouch,
    /// The selected note's own pitch curve (semitones).
    PitchCurve,
    /// The selected note's MPE stream axis: `pitch` (cents), `pressure` or `timbre`.
    Expr(&'static str),
}

/// The lanes offered in turn by "Controller Lane: Next" (the clip's own CC lanes come first).
pub const CYCLE: [Ctl; 11] = [Ctl::Cc(1), Ctl::Cc(7), Ctl::Cc(10), Ctl::Cc(11), Ctl::Cc(64), Ctl::Cc(74), Ctl::PitchBend, Ctl::Aftertouch, Ctl::PitchCurve, Ctl::Expr("pressure"), Ctl::Expr("timbre")];

impl Ctl {
    pub fn name(self) -> String {
        match self {
            Ctl::Cc(1) => "CC 1 mod wheel".into(),
            Ctl::Cc(7) => "CC 7 volume".into(),
            Ctl::Cc(10) => "CC 10 pan".into(),
            Ctl::Cc(11) => "CC 11 expression".into(),
            Ctl::Cc(64) => "CC 64 sustain".into(),
            Ctl::Cc(74) => "CC 74 brightness".into(),
            Ctl::Cc(n) => format!("CC {n}"),
            Ctl::PitchBend => "Pitch bend".into(),
            Ctl::Aftertouch => "Aftertouch".into(),
            Ctl::PitchCurve => "Note pitch curve".into(),
            Ctl::Expr(a) => format!("Note MPE {a}"),
        }
    }
    /// `clip.controllers_set`'s lane name.
    pub fn lane(self) -> String {
        match self {
            Ctl::Cc(n) => format!("cc:{n}"),
            Ctl::PitchBend => "pitchbend".into(),
            _ => "aftertouch".into(),
        }
    }
    pub fn per_note(self) -> bool {
        matches!(self, Ctl::PitchCurve | Ctl::Expr(_))
    }
    pub fn parse(s: &str) -> Option<Ctl> {
        match s {
            "pitchbend" => Some(Ctl::PitchBend),
            "aftertouch" => Some(Ctl::Aftertouch),
            "pitch_curve" => Some(Ctl::PitchCurve),
            "pitch" | "pressure" | "timbre" => Some(Ctl::Expr(match s { "pitch" => "pitch", "pressure" => "pressure", _ => "timbre" })),
            _ => s.strip_prefix("cc:").and_then(|n| n.parse::<u8>().ok()).filter(|n| *n < 128).map(Ctl::Cc),
        }
    }
    fn key(self, clip: ClipId, note: Option<NoteId>) -> Option<ToolKey> {
        match self {
            Ctl::PitchCurve => note.map(|n| ToolKey::PitchCurve(clip, n)),
            Ctl::Expr(_) => note.map(|n| ToolKey::ExprStream(clip, n)),
            _ => Some(ToolKey::Controllers(clip)),
        }
    }
}

/// The lane's UI state (in `ToolsUi`).
#[derive(Clone, Debug, Default)]
pub struct CtlUi {
    pub kind: Option<Ctl>,
    /// A point being dragged: (index, UI tick from the curve's origin, value).
    pub drag: Option<(usize, i64, f64)>,
    /// A committed curve shown until the engine's read lands: (view, points, the tools' version then).
    pub pending: Option<(ToolKey, Vec<(i64, f64)>, u64)>,
    /// Keyboard step input (`step_input.rs`): on, the cursor (UI ticks in the clip) and the octave shift.
    pub step: bool,
    pub cursor: i64,
    pub octave: i32,
    /// W19: what the engine knows of the mode, for the notes of a MIDI keyboard.
    pub midi: crate::step_input::StepLink,
    /// A stroke on the lane (as the Qt lane: a drag draws a value at every grid step it crosses,
    /// Alt erases): (erasing, UI tick from the origin -> value, the last tick reached).
    pub paint: Option<(bool, std::collections::BTreeMap<i64, f64>, i64)>,
}

/// The curve as the engine has it: points (UI ticks from the origin, value), the range and the
/// origin (the clip's start, or the note's start for a note's curve).
pub struct Curve {
    pub key: ToolKey,
    pub note: Option<NoteId>,
    pub origin: i64,
    pub points: Vec<(i64, f64)>,
    pub lo: f64,
    pub hi: f64,
    pub hold: bool,
}

fn pts(v: &Value, val: &str) -> Vec<(i64, f64)> {
    v.as_array().into_iter().flatten().map(|p| (p["tick"].as_i64().unwrap_or(0) * TS, p[val].as_f64().unwrap_or(0.0))).collect()
}

/// The curve shown for `kind` on the open clip, or why there is none yet.
pub fn curve(s: &App, kind: Ctl) -> Result<Curve, String> {
    let (cid, _, _) = s.pr_geometry().ok_or("Open a MIDI clip")?;
    let note = s.sel_notes.first().copied();
    if kind.per_note() && note.is_none() {
        return Err(format!("{}: select a note; its curve shows here", kind.name()));
    }
    let key = kind.key(cid, note).ok_or("select a note")?;
    let view = s.engine.tools().ok_or(crate::tools::NO_TOOLS)?;
    if let Some(e) = view.errors.get(&key) {
        return Err(format!("The engine refused to read {}: {e}", kind.name()));
    }
    let v = view.get(&key).ok_or(format!("Reading {}...", kind.name()))?;
    let origin = note.filter(|_| kind.per_note()).and_then(|n| s.pr_notes().iter().find(|x| x.id == n)).map_or(0, |n| n.start);
    let (points, lo, hi) = match kind {
        Ctl::PitchCurve => {
            let p = pts(&v["points"], "semitones");
            let m = p.iter().fold(12.0f64, |m, x| m.max(x.1.abs().ceil()));
            (p, -m.min(60.0), m.min(60.0))
        }
        Ctl::Expr(a) => {
            let max = if a == "pitch" { v["max_pitch_cents"].as_f64().unwrap_or(4800.0) } else { 127.0 };
            (pts(&v[a], "value"), if a == "pitch" { -max } else { 0.0 }, max)
        }
        _ => {
            let lane = v["lanes"].as_array().into_iter().flatten().find(|l| l["lane"] == kind.lane());
            let max = lane.and_then(|l| l["maximum"].as_f64()).unwrap_or(if kind == Ctl::PitchBend { 16383.0 } else { 127.0 });
            (lane.map(|l| pts(&l["points"], "value")).unwrap_or_default(), 0.0, max)
        }
    };
    Ok(Curve { key, note: note.filter(|_| kind.per_note()), origin, points, lo, hi, hold: false })
}

/// The curve before a drag: the engine's, or a committed edit not read back yet.
pub fn base(s: &App, c: &Curve) -> Vec<(i64, f64)> {
    match &s.tools.ctl.pending {
        Some((k, p, _)) if *k == c.key => p.clone(),
        _ => c.points.clone(),
    }
}

/// The curve as shown: `base` with a drag or a stroke applied.
fn shown(s: &App, c: &Curve) -> Vec<(i64, f64)> {
    let u = &s.tools.ctl;
    let mut p = base(s, c);
    if let Some((erase, m, _)) = &u.paint {
        if let (Some(lo), Some(hi)) = (m.keys().next(), m.keys().next_back()) {
            if m.len() > 1 || *erase {
                p.retain(|x| x.0 < *lo || x.0 > *hi);
                if !erase {
                    p.extend(m.iter().map(|(t, v)| (*t, *v)));
                }
                p.sort_by_key(|x| x.0);
            }
        }
    }
    if let Some((i, t, v)) = u.drag {
        if let Some(x) = p.get_mut(i) {
            *x = (t, v);
        }
    }
    p
}

fn y_of(c: &Curve, v: f64) -> f32 {
    let u = ((v - c.lo) / (c.hi - c.lo).max(1e-9)).clamp(0.0, 1.0) as f32;
    4.0 + (1.0 - u) * (VEL_H - 8.0)
}

fn v_of(c: &Curve, y: f32) -> f64 {
    let u = (1.0 - (y - 4.0) / (VEL_H - 8.0)).clamp(0.0, 1.0) as f64;
    c.lo + u * (c.hi - c.lo)
}

/// Round a value the way the engine takes it: integers, except a pitch curve's semitones (1/100).
fn round(kind: Ctl, v: f64) -> f64 {
    if kind == Ctl::PitchCurve { (v * 100.0).round() / 100.0 } else { v.round() }
}

/// Replace the curve with `p` (sorted, one point a tick): ONE engine command and undo step.
pub fn commit(s: &mut App, kind: Ctl, c: &Curve, mut p: Vec<(i64, f64)>, label: &'static str) {
    p.sort_by_key(|x| x.0);
    p.dedup_by_key(|x| x.0);
    if let Some(bad) = p.iter().find(|x| x.0 < 0 || x.1 < c.lo || x.1 > c.hi) {
        s.status = format!("{} at {} is outside {}: {}..{}", val_text(bad.1), bad.0 / TS, kind.name(), val_text(c.lo), val_text(c.hi));
        return;
    }
    let Some((cid, _, _)) = s.pr_geometry() else { return };
    let arr = |val: &str| json!(p.iter().map(|(t, v)| json!({"tick": t / TS, val: if kind == Ctl::PitchCurve { json!(v) } else { json!(*v as i64) }})).collect::<Vec<_>>());
    let edit = match kind {
        Ctl::PitchCurve => ToolEdit { note: c.note, ..ToolEdit::new("note.pitch_curve_set", json!({"points": arr("semitones")})) },
        Ctl::Expr(a) => {
            let mut args = json!({});
            args[a] = arr("value");
            ToolEdit { note: c.note, ..ToolEdit::new("note.expression_stream_set", args) }
        }
        _ => ToolEdit::new("clip.controllers_set", json!({"lane": kind.lane(), "points": arr("value")})),
    };
    let version = s.engine.tools().map_or(0, |v| v.version);
    s.tools.ctl.pending = Some((c.key.clone(), p, version));
    s.run(crate::command::Command::Tools(TCmd::Ask(ToolAsk::Edit(edit.on_clip(cid).refreshing(vec![c.key.clone()])), Some(label))));
}

fn val_text(v: f64) -> String {
    if v.fract().abs() < 1e-9 { format!("{v:.0}") } else { format!("{v:.2}") }
}

fn point_key(s: &mut App, kind: Ctl, i: usize, ev: &rune::KeyEvent) -> bool {
    let Ok(c) = curve(s, kind) else { return false };
    let mut p = base(s, &c);
    let Some(&(t, v)) = p.get(i) else { return false };
    match ev.key {
        Key::Left | Key::Right => {
            let to = s.grid_step(c.origin + t, if ev.key == Key::Left { -1 } else { 1 }) - c.origin;
            if to < 0 || p.iter().any(|x| x.0 == to) {
                s.status = "Another point is there, or the curve's start".into();
                return true;
            }
            p[i].0 = to;
        }
        Key::Up | Key::Down => {
            let step = (c.hi - c.lo) / if ev.mods.shift { 10.0 } else { 100.0 };
            p[i].1 = round(kind, (v + if ev.key == Key::Up { step } else { -step }).clamp(c.lo, c.hi));
        }
        Key::Delete | Key::Backspace => {
            p.remove(i);
        }
        _ => return false,
    }
    commit(s, kind, &c, p, "Edit Controller Point");
    true
}

fn point_drag(s: &mut App, kind: Ctl, i: usize, d: &mut Drag, tx: &mut Tx) {
    let Ok(c) = curve(s, kind) else { return };
    let p = base(s, &c);
    let Some(&(t, v)) = p.get(i) else { return };
    match d.phase {
        Phase::Down => s.tools.ctl.drag = Some((i, t, v)),
        Phase::Move => {
            let g = s.grid(tx.mods().alt).max(1);
            let to = (snap_to(c.origin + t + (d.dx as f64 / s.pr_px_per_tick()) as i64, g) - c.origin).max(0);
            let val = round(kind, v_of(&c, y_of(&c, v) + d.dy));
            s.tools.ctl.drag = Some((i, to, val));
            s.pr_tag = Some(format!("{} {}", kind.name(), val_text(val)));
        }
        Phase::Up => {
            s.pr_tag = None;
            let dr = s.tools.ctl.drag.take();
            let mut q = p.clone();
            match dr {
                Some((_, to, val)) if !d.cancelled() && (to != t || val != v) => {
                    if q.iter().enumerate().any(|(j, x)| j != i && x.0 == to) {
                        s.status = "Another point is there: the point stays".into();
                        return;
                    }
                    q[i] = (to, val);
                    commit(s, kind, &c, q, "Move Controller Point");
                }
                _ if d.clicks == 2 && !d.cancelled() => {
                    q.remove(i);
                    commit(s, kind, &c, q, "Remove Controller Point");
                }
                _ => {}
            }
        }
    }
    tx.instant();
}

fn body_drag(s: &mut App, kind: Ctl, d: &mut Drag, tx: &mut Tx) {
    let Ok(c) = curve(s, kind) else { return };
    let g = s.grid(false).max(ENGINE_TICK);
    let t = (snap_to(s.pr_x_to_tick(d.x) as i64, g) - c.origin).max(0);
    let v = round(kind, v_of(&c, d.y));
    match d.phase {
        Phase::Down => {
            let mut m = std::collections::BTreeMap::new();
            m.insert(t, v);
            s.tools.ctl.paint = Some((tx.mods().alt, m, t));
        }
        Phase::Move => {
            if let Some((_, m, last)) = s.tools.ctl.paint.as_mut() {
                // Every grid step between the last position and this one, on the line between them.
                let from = m.get(last).copied().unwrap_or(v);
                let (a, b) = ((*last).min(t), (*last).max(t));
                let mut x = a;
                while x <= b {
                    let u = if t == *last { 1.0 } else { (x - *last) as f64 / (t - *last) as f64 };
                    m.insert(x, round(kind, from + (v - from) * u));
                    x += g;
                }
                *last = t;
            }
        }
        Phase::Up => {
            let Some((erase, m, _)) = s.tools.ctl.paint.take() else { return };
            if d.cancelled() {
                return;
            }
            stroke_done(s, kind, &c, erase, m, t, v);
        }
    }
    tx.instant();
}

/// A click adds one point; a stroke replaces the points under it with what it drew (Alt: removes them).
fn stroke_done(s: &mut App, kind: Ctl, c: &Curve, erase: bool, m: std::collections::BTreeMap<i64, f64>, t: i64, v: f64) {
    let mut p = base(s, c);
    let (lo, hi) = (m.keys().next().copied().unwrap_or(t), m.keys().next_back().copied().unwrap_or(t));
    if m.len() <= 1 && !erase {
        if p.iter().any(|x| x.0 == t) {
            s.status = "There is a point there already: drag it".into();
            return;
        }
        p.push((t, v));
        return commit(s, kind, c, p, "Add Controller Point");
    }
    p.retain(|x| x.0 < lo || x.0 > hi);
    if !erase {
        p.extend(m);
    }
    commit(s, kind, c, p, if erase { "Erase Controller Points" } else { "Draw Controller Curve" });
}

/// The lane row (header and curve), or `None` when no controller lane is chosen.
pub fn row(s: &App, t: &Theme, w: f32) -> Option<El> {
    let kind = s.tools.ctl.kind?;
    let head = rune::col().center().w(KEYS_W).h(VEL_H).fill(t.panel).border_sides([1.0, 1.0, 0.0, 0.0], t.line)
        .child(crate::ui::label(kind.name(), T_SMALL, t.text_dim).truncate());
    let head = crate::ui::on_do(head.key("ctl-lane-head").role("button").label(format!("Controller lane: {} (press for the next)", kind.name())).focusable(true).cursor(Cursor::Pointer), |s| s.next_ctl_lane());
    Some(rune::row().w_full().h(VEL_H).child(head).child(body(s, t, kind, w)))
}

fn body(s: &App, t: &Theme, kind: Ctl, w: f32) -> El {
    let e = el().key("ctl-lane").grow(1.0).min_w(0.0).h(VEL_H).fill(t.bg).border_sides([1.0, 0.0, 0.0, 0.0], t.line).clip_rounded(0.0).role("group");
    let c = match curve(s, kind) {
        Ok(c) => c,
        Err(why) => return e.label(format!("{} lane", kind.name())).child(text(why).font(T_SMALL).color(t.text_faint).absolute(6.0, 4.0)),
    };
    let p = shown(s, &c);
    let x = |tick: i64| s.pr_tick_to_x((c.origin + tick) as f64);
    let mut line: Vec<[f32; 2]> = Vec::new();
    if let Some(f) = p.first() {
        line.push([0.0f32.min(x(f.0)), y_of(&c, f.1)]);
    }
    for (i, (tk, v)) in p.iter().enumerate() {
        if c.hold && i > 0 {
            line.push([x(*tk), y_of(&c, p[i - 1].1)]);
        }
        line.push([x(*tk), y_of(&c, *v)]);
    }
    if let Some(l) = p.last() {
        line.push([w.max(x(l.0)), y_of(&c, l.1)]);
    }
    let mid = if c.lo < 0.0 { rune::Shape::new().line([0.0, y_of(&c, 0.0)], [w, y_of(&c, 0.0)], 1.0, rune::shape::LineCap::Butt, t.grid_bar) } else { rune::Shape::new() };
    let mut e = e.label(format!("{} lane, {} points, {}..{}", kind.name(), p.len(), val_text(c.lo), val_text(c.hi)))
        .child(canvas(mid.stroke(line, 1.5, t.accent)).absolute(0.0, 0.0).size(w, VEL_H).inert())
        .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| body_drag(s, kind, d, tx));
    for (i, (tk, v)) in p.iter().enumerate() {
        let px = x(*tk);
        if px < -DOT || px > w + DOT {
            continue;
        }
        let name = format!("{} point {} of {}: beat {:.2}, value {}", kind.name(), i + 1, p.len(), *tk as f64 / TPB as f64 + 1.0, val_text(*v));
        let dot = el().key(format!("ctl-pt-{i}")).absolute(px - DOT / 2.0, y_of(&c, *v) - DOT / 2.0).size(DOT, DOT).radius(DOT / 2.0).fill(t.accent).border(1.0, t.bg)
            .role("listitem").label(name).a11y_value(val_text(*v)).focusable(true).focus_ring(2.0, 1.0, t.select).cursor(Cursor::Grab)
            .on_key(move |s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| point_key(s, kind, i, ev))
            .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| point_drag(s, kind, i, d, tx))
            .on_secondary_press(move |s: &mut App, _p, _tx: &mut Tx| {
                if let Ok(c) = curve(s, kind) {
                    let mut q = base(s, &c);
                    if i < q.len() {
                        q.remove(i);
                        commit(s, kind, &c, q, "Remove Controller Point");
                    }
                }
            });
        e = e.child(hint(dot, s, "Drag the point (Alt bypasses snap); double-click or right-click removes it. Focused: arrows move it, Delete removes"));
    }
    e
}

impl App {
    /// The next controller lane: the clip's own CC lanes not in the list first, then the list, then off.
    pub fn next_ctl_lane(&mut self) {
        let own: Vec<Ctl> = self.pr_geometry().and_then(|(c, _, _)| self.engine.tools().and_then(|v| v.get(&ToolKey::Controllers(c)).cloned()))
            .and_then(|v| v["lanes"].as_array().cloned()).unwrap_or_default().iter().filter_map(|l| l["lane"].as_str().and_then(Ctl::parse)).filter(|k| !CYCLE.contains(k)).collect();
        let all: Vec<Ctl> = own.into_iter().chain(CYCLE).collect();
        let next = match self.tools.ctl.kind {
            None => all.first().copied(),
            Some(k) => all.iter().position(|x| *x == k).and_then(|i| all.get(i + 1)).copied(),
        };
        self.set_ctl_lane(next);
    }
    pub fn set_ctl_lane(&mut self, k: Option<Ctl>) {
        self.tools.ctl.kind = k;
        self.tools.ctl.drag = None;
        self.status = k.map_or("Controller lane off".into(), |k| format!("Controller lane: {}", k.name()));
    }
    /// The views the controller lane needs this frame (added to the tools' wants).
    pub fn ctl_wants(&self) -> Vec<ToolKey> {
        let (Some(kind), Some((cid, _, _))) = (self.tools.ctl.kind, self.pr_geometry()) else { return Vec::new() };
        let mut w = vec![ToolKey::Controllers(cid)];
        w.extend(kind.key(cid, self.sel_notes.first().copied()));
        w
    }
    /// Drop a committed curve once the engine's read after it landed (or the edit was answered).
    pub fn ctl_settle(&mut self) {
        let Some((_, _, v0)) = self.tools.ctl.pending else { return };
        if let Some(v) = self.engine.tools() {
            if !v.pending && v.version > v0 {
                self.tools.ctl.pending = None;
            }
        }
    }
}
