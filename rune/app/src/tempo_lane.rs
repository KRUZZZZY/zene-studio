//! W8: the tempo lane, drawn in the Arrangement panel's tempo column over the arranger's time span:
//! the engine's tempo-map events as points (bpm on the height), holds as steps and ramps
//! (`transport.tempo_map_add {ramp}`) as slopes to the next tempo. A click adds an event (whole bpm,
//! the engine takes no fraction), a vertical drag changes its tempo (`tempo_map_add` on its tick: the
//! engine replaces that half, one undo step), a horizontal drag moves it (remove and add: one UI step
//! of two engine steps), a double-click or right-click or Delete removes it; focused, Up/Down change
//! it 1 bpm (Shift 10), Left/Right move it a grid step, R switches its ramp. The map's time-signature
//! changes are drawn as labels (the arranger's bars follow them, `metre.rs`). SMF import and export of
//! the map (`interchange.smf_import` / `smf_export`) take a typed path.

use rune::{Cursor, Drag, El, Key, Phase, Tx, canvas, el, text};

use crate::arrange_model::{ArrOp, TempoEvent, TempoMap};
use crate::model::*;
use crate::state::*;
use crate::theme::*;
use crate::ui::hint;

pub const W: f32 = 210.0;
pub const H: f32 = 96.0;
const DOT: f32 = 9.0;

/// The span and the bpm range drawn: (t0, ticks per point, lowest bpm, highest bpm).
fn geo(s: &App, m: &TempoMap) -> (f64, f64, f64, f64) {
    let span = (s.lanes_width() as f64 / s.px_per_tick()).max(TPB as f64);
    let bpms: Vec<f64> = m.events.iter().filter_map(|e| e.bpm).map(|b| b as f64).chain([s.project.tempo as f64]).collect();
    let lo = bpms.iter().cloned().fold(f64::MAX, f64::min);
    let hi = bpms.iter().cloned().fold(f64::MIN, f64::max);
    let pad = ((hi - lo) * 0.15).max(10.0);
    (s.scroll, span / W as f64, (lo - pad).max(10.0), (hi + pad).min(999.0))
}

fn x_of(g: (f64, f64, f64, f64), t: i64) -> f32 {
    ((t as f64 - g.0) / g.1) as f32
}
fn y_of(g: (f64, f64, f64, f64), bpm: f64) -> f32 {
    4.0 + (1.0 - ((bpm - g.2) / (g.3 - g.2).max(1.0)).clamp(0.0, 1.0) as f32) * (H - 8.0)
}
fn bpm_of(g: (f64, f64, f64, f64), y: f32) -> i64 {
    (g.2 + (1.0 - ((y - 4.0) / (H - 8.0)).clamp(0.0, 1.0) as f64) * (g.3 - g.2)).round().clamp(10.0, 999.0) as i64
}

fn map(s: &App) -> Option<TempoMap> {
    s.engine.arrange().map(|v| v.tempo.clone())
}

fn event(s: &App, tick: i64) -> Option<TempoEvent> {
    map(s)?.events.into_iter().find(|e| e.tick == tick)
}

/// Move or retempo the event at `tick` (`to`, `bpm`), keeping its other half and its ramp.
fn change(s: &mut App, tick: i64, to: i64, bpm: i64) -> bool {
    let Some(e) = event(s, tick) else { return false };
    if to != tick && event(s, to).is_some() {
        s.status = "There is a tempo-map event there already".into();
        return false;
    }
    s.arr_op(ArrOp::TempoSet { from: tick, tick: to, bpm: Some(bpm), sig: e.sig, ramp: e.ramp })
}

fn key(s: &mut App, tick: i64, ev: &rune::KeyEvent) -> bool {
    let Some(e) = event(s, tick) else { return false };
    let bpm = e.bpm.unwrap_or(s.project.tempo.round() as i64);
    match &ev.key {
        Key::Up | Key::Down => {
            let d = if ev.mods.shift { 10 } else { 1 } * if ev.key == Key::Up { 1 } else { -1 };
            change(s, tick, tick, (bpm + d).clamp(10, 999));
        }
        Key::Left | Key::Right => {
            let to = s.grid_step(tick, if ev.key == Key::Left { -1 } else { 1 });
            change(s, tick, to, bpm);
        }
        Key::Delete | Key::Backspace => {
            s.arr_op(ArrOp::TempoRemove { tick });
        }
        Key::Text(c) if c.eq_ignore_ascii_case("r") => {
            s.arr_op(ArrOp::TempoSet { from: tick, tick, bpm: e.bpm, sig: e.sig, ramp: !e.ramp });
        }
        _ => return false,
    }
    true
}

fn drag(s: &mut App, tick: i64, d: &mut Drag, tx: &mut Tx) {
    let Some(m) = map(s) else { return };
    let Some(e) = event(s, tick) else { return };
    let g = geo(s, &m);
    let bpm0 = e.bpm.unwrap_or(s.project.tempo.round() as i64);
    let grid = s.grid(tx.mods().alt).max(1);
    let to = snap_to((tick as f64 + d.dx as f64 * g.1).max(0.0) as i64, grid);
    let bpm = bpm_of(g, y_of(g, bpm0 as f64) + d.dy);
    match d.phase {
        Phase::Down | Phase::Move => s.arr.tempo_drag = Some((tick, to, bpm)),
        Phase::Up => {
            s.arr.tempo_drag = None;
            if d.cancelled() {
                return;
            }
            if to != tick || bpm != bpm0 {
                change(s, tick, to, bpm);
            } else if d.clicks == 2 {
                s.arr_op(ArrOp::TempoRemove { tick });
            }
        }
    }
    tx.instant();
}

fn body_press(s: &mut App, d: &mut Drag, tx: &mut Tx) {
    if d.phase != Phase::Up || d.cancelled() {
        return;
    }
    let Some(m) = map(s) else { return };
    let g = geo(s, &m);
    let tick = snap_to((g.0 + d.x as f64 * g.1).max(0.0) as i64, s.grid(tx.mods().alt).max(1));
    if m.events.iter().any(|e| e.tick == tick) {
        s.status = "There is a tempo-map event there already: drag it".into();
        return;
    }
    s.arr_op(ArrOp::TempoAdd { tick, bpm: Some(bpm_of(g, d.y)), sig: None });
}

/// The drawn tempo lane.
pub fn lane(s: &App, t: &Theme, m: &TempoMap) -> El {
    let g = geo(s, m);
    let mut evs: Vec<TempoEvent> = m.events.clone();
    if let Some((from, to, bpm)) = s.arr.tempo_drag {
        if let Some(e) = evs.iter_mut().find(|e| e.tick == from) {
            e.tick = to;
            e.bpm = Some(bpm);
        }
        evs.sort_by_key(|e| e.tick);
    }
    let tempos: Vec<&TempoEvent> = evs.iter().filter(|e| e.bpm.is_some()).collect();
    let base = s.project.tempo as f64;
    let mut line = vec![[0.0f32, y_of(g, tempos.first().filter(|e| e.tick <= g.0 as i64).and_then(|e| e.bpm).map_or(base, |b| b as f64))]];
    for (i, e) in tempos.iter().enumerate() {
        let (x, b) = (x_of(g, e.tick), e.bpm.unwrap_or(0) as f64);
        let prev = line.last().copied().unwrap_or([0.0, y_of(g, base)]);
        line.push([x, prev[1]]);
        line.push([x, y_of(g, b)]);
        if let (true, Some(n)) = (e.ramp, tempos.get(i + 1)) {
            line.push([x_of(g, n.tick), y_of(g, n.bpm.unwrap_or(0) as f64)]);
        }
    }
    let last_y = line.last().map_or(y_of(g, base), |p| p[1]);
    line.push([W, last_y]);
    let name = format!("Tempo lane: {} tempo events, {}..{} bpm shown", tempos.len(), g.2.round(), g.3.round());
    let mut e = el().key("tempo-lane").size(W, H).fill(t.bg).border(1.0, t.line).clip_rounded(0.0).role("group").label(name)
        .child(canvas(rune::Shape::new().stroke(line, 1.6, t.accent)).absolute(0.0, 0.0).size(W, H).inert())
        .on_drag(body_press);
    for (i, ev) in evs.iter().enumerate() {
        let x = x_of(g, ev.tick);
        if !(-DOT..=W + DOT).contains(&x) {
            continue;
        }
        if let Some((n, d)) = ev.sig {
            e = e.child(text(format!("{n}/{d}")).font(T_SMALL).color(t.text_dim).absolute(x + 2.0, H - 14.0).inert());
        }
        let Some(b) = ev.bpm else { continue };
        // A point being dragged is drawn where it goes but answers for the engine's event.
        let tick = s.arr.tempo_drag.filter(|d| d.1 == ev.tick && Some(d.2) == ev.bpm).map_or(ev.tick, |d| d.0);
        let what = format!("Tempo event at {}: {b} bpm{}", bar_beat(ev.tick), if ev.ramp { ", ramp to the next" } else { "" });
        let dot = el().key(format!("tempo-pt-{i}")).absolute(x - DOT / 2.0, y_of(g, b as f64) - DOT / 2.0).size(DOT, DOT).radius(2.0).fill(if ev.ramp { t.select } else { t.accent }).border(1.0, t.bg)
            .role("listitem").label(what).a11y_value(format!("{b} bpm")).focusable(true).focus_ring(2.0, 1.0, t.select).cursor(Cursor::Grab)
            .on_key(move |s: &mut App, k: &rune::KeyEvent, _tx: &mut Tx| key(s, tick, k))
            .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| drag(s, tick, d, tx))
            .on_secondary_press(move |s: &mut App, _p, _tx: &mut Tx| { s.arr_op(ArrOp::TempoRemove { tick }); });
        e = e.child(hint(dot, s, "Drag up/down for the tempo, sideways to move it; double-click or right-click removes it. Focused: Up/Down 1 bpm (Shift 10), Left/Right move, R ramp, Delete"));
    }
    e
}

/// The panel's SMF path field: Enter exports (the buttons say which).
pub fn submit_smf(s: &mut App, _text: String) -> bool {
    s.smf(false)
}

impl App {
    /// Export (`import` false) or import the tempo map as a Standard MIDI File at the typed path.
    pub fn smf(&mut self, import: bool) -> bool {
        let p = self.arr.smf_edit.text.trim().to_string();
        if p.is_empty() || !p.to_lowercase().ends_with(".mid") {
            self.status = "Type the path of a .mid file first (Rune has no file dialog yet)".into();
            return false;
        }
        self.arr_op(if import { ArrOp::SmfImport { path: p } } else { ArrOp::SmfExport { path: p } })
    }
}
