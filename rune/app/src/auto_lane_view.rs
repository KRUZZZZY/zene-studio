//! W8: drawn automation lanes. An automation track that follows a track (the engine's
//! `automation.lane_add` puts it right under its owner) is drawn in the arranger as its parameter's
//! curve, and the Arrangement panel's automation column draws the selected parameter's lane larger
//! (the Qt automation editor's view of one clip). Both are the same lane: points are focusable
//! objects (named with the parameter, bar, beat and value), dragged (one `automation.move_point` at
//! the drag's end), added by a click on the lane, removed by a double-click, a right-click or
//! Delete, moved from the keyboard (Left/Right a grid step, Up/Down a hundredth of the range, Shift a
//! tenth); each point's curve to the next is cycled with C and bent with `[` and `]` or by dragging
//! the handle half-way along the segment (`automation.set_curve`); the Draw tool draws one of the
//! engine's shapes between two pointer positions (`automation.draw_shape`). Owners fold their lanes
//! (`automation.lanes_set_collapsed`); a lane's header cycles its mode (`automation.mode_set`). Every
//! edit is one engine undo step through `arr_op`; values are range-checked by the engine and a
//! refusal is said in its words. A dragged point shows where it goes until the engine's next read.

use rune::{Cursor, Drag, El, Key, Phase, Tx, canvas, el, text};

use crate::arrange_cmd::{ArrCmd, Tool};
use crate::arrange_model::ArrOp;
use crate::auto_lanes::{Geo, Lane, Lanes};
use crate::command::Command;
use crate::model::*;
use crate::state::*;
use crate::theme::*;
use crate::ui::{hint, letter_toggle, on_cmd};

/// The panel's drawn editor size (points).
pub const ED_W: f32 = 496.0;
pub const ED_H: f32 = 150.0;
const DOT: f32 = 9.0;

/// Where a lane is drawn: under its owner in the arranger, or in the panel's editor.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum At {
    Arranger,
    Editor,
}

/// A point being dragged or a segment being bent: shown until committed.
#[derive(Clone, Debug, PartialEq)]
pub struct PointDrag {
    pub lane: String,
    pub from: i64,
    pub to: i64,
    pub value: f64,
}

#[derive(Clone, Debug, Default)]
pub struct AutoUi {
    pub drag: Option<PointDrag>,
    /// A committed move shown until the lanes are read again (the lanes' read count at the send).
    pub pending: Option<(PointDrag, u64)>,
    /// A bend being dragged: (lane, point, bend).
    pub bend: Option<(String, i64, f64)>,
    /// A click or Draw-tool sweep on a lane: (lane, x0, y0, x1, y1) in the lane's coordinates.
    pub sweep: Option<(String, f32, f32, f32, f32)>,
    /// The engine shape the Draw tool draws (the first of the engine's when unset).
    pub shape: Option<String>,
    /// Arranger paging while playing is off (it is on unless turned off: Navigate > Follow Playback).
    pub no_follow: bool,
}

fn eid(t: TrackId) -> String {
    format!("trk-{t}")
}

/// The lane a UI track draws, if it is an automation lane the engine reported.
pub fn lane_of<'a>(s: &'a App, t: TrackId) -> Option<&'a Lane> {
    s.engine.arrange().and_then(|v| v.lanes.by_lane.get(&eid(t)))
}

/// What decides the arranger's rows: which lane follows which owner and which owners are folded.
#[cfg_attr(not(unix), allow(dead_code))]
pub fn layout_key(l: &Lanes) -> Vec<(String, String, bool)> {
    let mut k: Vec<(String, String, bool)> = l.by_lane.values().map(|x| (x.lane.clone(), x.owner.clone(), l.folded(&x.owner))).collect();
    k.sort();
    k
}

/// The lanes of an owner whose lanes are folded leave the arranger's rows (they still play).
#[cfg_attr(not(unix), allow(dead_code))]
pub fn apply_fold(l: &Lanes, p: &mut Project) {
    for x in l.by_lane.values().filter(|x| l.folded(&x.owner)) {
        if let Some(t) = p.tracks.iter_mut().find(|t| eid(t.id) == x.lane) {
            t.hidden = true;
        }
    }
}

/// The engine accepted a curve this UI set: remember it (the engine does not report it back).
#[cfg_attr(not(unix), allow(dead_code))]
pub fn confirmed_curve(l: &mut Lanes, args: &serde_json::Value) {
    let (owner, param) = (args["track"].as_str().unwrap_or(""), args["parameter"].as_str().unwrap_or(""));
    let Some(lane) = l.by_lane.values().find(|x| x.owner == owner && x.param == param).map(|x| x.lane.clone()) else { return };
    let tick = args["ticks"].as_i64().unwrap_or(0) * 10;
    crate::auto_lanes::remember_curve(l, &lane, tick, args["curve"].as_str().unwrap_or(""), args["bend"].as_f64());
}

/// The lane as shown: the engine's, with a drag or a committed move not read back yet.
fn shown(s: &App, l: &Lane) -> Lane {
    let mut out = l.clone();
    let a = &s.arr.auto;
    let moving = a.drag.clone().or_else(|| a.pending.as_ref().map(|p| p.0.clone()));
    if let Some(d) = moving.filter(|d| d.lane == l.lane) {
        if let Some(p) = out.points.iter_mut().find(|p| p.tick == d.from) {
            p.tick = d.to;
            p.value = d.value;
        }
        out.points.sort_by_key(|p| p.tick);
    }
    if let Some((lane, tick, b)) = a.bend.as_ref().filter(|b| b.0 == l.lane) {
        let _ = lane;
        if let Some(p) = out.points.iter_mut().find(|p| p.tick == *tick) {
            p.curve = Some("bend".into());
            p.bend = Some(*b);
        }
    }
    out
}

/// The geometry of a lane where it is drawn.
pub fn geo(s: &App, l: &Lane, at: At) -> Geo {
    match at {
        At::Arranger => Geo { t0: s.scroll, px_per_tick: s.px_per_tick(), w: s.lanes_width(), h: s.track_height() - 1.0, min: l.min, max: l.max },
        At::Editor => {
            let span = (s.lanes_width() as f64 / s.px_per_tick()).max(TPB as f64);
            Geo { t0: s.scroll, px_per_tick: ED_W as f64 / span, w: ED_W, h: ED_H, min: l.min, max: l.max }
        }
    }
}

fn owner_ui(l: &Lane) -> TrackId {
    crate::auto_lanes::ui_id(&l.owner)
}

fn val_text(v: f64) -> String {
    if v.fract().abs() < 1e-9 { format!("{v:.0}") } else { format!("{v:.2}") }
}

/// Send one lane edit; select the owner and the parameter so the panel shows the same lane.
fn op(s: &mut App, l: &Lane, o: ArrOp) -> bool {
    s.arr.param = Some(l.param.clone());
    s.arr_op(o)
}

fn point_name(l: &Lane, i: usize) -> String {
    let p = &l.points[i];
    let curve = match (&p.curve, p.as_set_here) {
        (Some(c), true) => format!(", curve {c} (as set here: the engine does not report it)"),
        (Some(c), false) => format!(", curve {c}"),
        (None, _) => format!(", curve: the clip's ({})", l.progression),
    };
    format!("{} point {} of {}: bar {} beat {}, value {}{curve}", l.name, i + 1, l.points.len(), p.tick / BAR + 1, (p.tick % BAR) / TPB + 1, val_text(p.value))
}

/// A point's keys: move it, change its value, remove it, cycle or bend its curve.
fn point_key(s: &mut App, lane: &str, tick: i64, ev: &rune::KeyEvent) -> bool {
    let Some(l) = s.engine.arrange().and_then(|v| v.lanes.by_lane.get(lane)).cloned() else { return false };
    let Some(p) = l.point(tick).cloned() else { return false };
    let (t, par) = (owner_ui(&l), l.param.clone());
    let mv = |to: i64, v: f64| ArrOp::PointMove { track: t, param: par.clone(), tick, to, value: Some(v) };
    let o = match &ev.key {
        Key::Left | Key::Right => {
            let to = s.grid_step(tick, if ev.key == Key::Left { -1 } else { 1 });
            if to == tick || l.point(to).is_some() {
                s.status = "Another point is there, or the point is at the start".into();
                return true;
            }
            mv(to, p.value)
        }
        Key::Up | Key::Down => {
            let d = l.step(ev.mods.shift) * if ev.key == Key::Up { 1.0 } else { -1.0 };
            let v = l.clamp(p.value + d);
            if v == p.value {
                s.status = format!("{} is at the end of its range {}..{}", l.name, val_text(l.min), val_text(l.max));
                return true;
            }
            mv(tick, v)
        }
        Key::Delete | Key::Backspace => ArrOp::PointRemove { track: t, param: par, tick },
        Key::Text(c) if c == "c" || c == "C" => {
            let curves = s.engine.arrange().map(|v| v.enums.curves.clone()).unwrap_or_default();
            let plain: Vec<&String> = curves.iter().filter(|c| c.as_str() != "bend").collect();
            if plain.is_empty() {
                s.status = "The engine's curves are still being read; try again in a moment".into();
                return true;
            }
            let next = p.curve.as_ref().and_then(|c| plain.iter().position(|x| *x == c)).map_or(0, |i| (i + 1) % plain.len());
            ArrOp::Curve { track: t, param: par, tick, curve: plain[next].clone() }
        }
        Key::Text(c) if c == "[" || c == "]" => {
            let b = (p.bend.unwrap_or(0.0) + if c == "]" { 0.25 } else { -0.25 }).clamp(-1.0, 1.0);
            ArrOp::Bend { track: t, param: par, tick, bend: b }
        }
        _ => return false,
    };
    op(s, &l, o);
    true
}

/// Start, follow or finish a point drag (`at` says which geometry the pointer is in).
fn point_drag(s: &mut App, lane: &str, tick: i64, at: At, d: &mut Drag, tx: &mut Tx) {
    let Some(l) = s.engine.arrange().and_then(|v| v.lanes.by_lane.get(lane)).cloned() else { return };
    let Some(p) = l.point(tick).cloned() else { return };
    let g = geo(s, &l, at);
    match d.phase {
        Phase::Down => {
            s.arr.param = Some(l.param.clone());
            s.arr.auto.drag = Some(PointDrag { lane: lane.into(), from: tick, to: tick, value: p.value });
        }
        Phase::Move => {
            let grid = s.grid(tx.mods().alt).max(1);
            let to = snap_to((tick as f64 + d.dx as f64 / g.px_per_tick).max(0.0) as i64, grid);
            let value = g.value(g.y(p.value) + d.dy);
            s.arr.auto.drag = Some(PointDrag { lane: lane.into(), from: tick, to, value });
        }
        Phase::Up => {
            let dr = s.arr.auto.drag.take();
            match dr {
                Some(x) if !d.cancelled() && (x.to != tick || (x.value - p.value).abs() > 1e-9) => {
                    if x.to != tick && l.point(x.to).is_some() {
                        s.status = format!("{} already has a point at bar {} beat {}: the point stays", l.name, x.to / BAR + 1, (x.to % BAR) / TPB + 1);
                    } else if op(s, &l, ArrOp::PointMove { track: owner_ui(&l), param: l.param.clone(), tick, to: x.to, value: Some(x.value) }) {
                        let reads = s.engine.arrange().map_or(0, |v| v.lanes.reads);
                        s.arr.auto.pending = Some((x, reads));
                    }
                }
                _ if d.clicks == 2 && !d.cancelled() => {
                    op(s, &l, ArrOp::PointRemove { track: owner_ui(&l), param: l.param.clone(), tick });
                }
                _ => {}
            }
        }
    }
    tx.instant();
}

/// Drag the handle half-way along a segment: the first point's bend (-1..1), one set_curve at the end.
fn bend_drag(s: &mut App, lane: &str, tick: i64, at: At, d: &mut Drag, tx: &mut Tx) {
    let Some(l) = s.engine.arrange().and_then(|v| v.lanes.by_lane.get(lane)).cloned() else { return };
    let g = geo(s, &l, at);
    let start = l.point(tick).and_then(|p| p.bend).unwrap_or(0.0);
    let up = l.points.iter().find(|p| p.tick > tick).is_some_and(|n| n.value >= l.point(tick).map_or(0.0, |p| p.value));
    let b = (start + (if up { -1.0 } else { 1.0 }) * d.dy as f64 / (g.h as f64 / 2.0).max(1.0)).clamp(-1.0, 1.0);
    match d.phase {
        Phase::Up => {
            s.arr.auto.bend = None;
            if !d.cancelled() && d.dy.abs() > 1.0 {
                op(s, &l, ArrOp::Bend { track: owner_ui(&l), param: l.param.clone(), tick, bend: (b * 100.0).round() / 100.0 });
            }
        }
        _ => s.arr.auto.bend = Some((lane.into(), tick, b)),
    }
    tx.instant();
}

/// The curve, the points and (selected) the bend handles of one lane, in a box `g` wide and high.
pub fn lane_body(s: &App, t: &Theme, l: &Lane, at: At, key: String, selected: bool, y_off: f32) -> El {
    let g = geo(s, l, at);
    // A point being moved is shown where it goes but keeps answering for the engine's point.
    let moving = s.arr.auto.drag.clone().or_else(|| s.arr.auto.pending.as_ref().map(|p| p.0.clone())).filter(|d| d.lane == l.lane);
    let engine_tick = |t: i64| moving.as_ref().filter(|d| d.to == t).map_or(t, |d| d.from);
    let l = shown(s, l);
    let hue = t.accent;
    let pts = g.polyline(&l);
    let mut fill = pts.clone();
    fill.push([fill.last().map_or(g.w, |p| p[0]), g.h]);
    fill.push([fill.first().map_or(0.0, |p| p[0]), g.h]);
    let sh = rune::Shape::new().fill(fill, hue.alpha(0.12)).stroke(pts, 1.6, hue);
    let name = format!("Automation lane {} of {}, mode {}, {} point{}", l.name, l.owner_name, if l.mode.is_empty() { "?" } else { &l.mode }, l.points.len(), if l.points.len() == 1 { "" } else { "s" });
    let lane_id = l.lane.clone();
    let lane_d = l.lane.clone();
    let mut e = el().key(key.clone()).size(g.w, g.h).clip_rounded(0.0).role("group").label(name).focusable(true).focus_ring(2.0, -2.0, t.accent)
        .child(canvas(sh).absolute(0.0, 0.0).size(g.w, g.h).inert())
        .on_key(move |s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| {
            // Enter on the lane: a point at the play head, on the curve's value there.
            if ev.key != Key::Enter { return false; }
            let Some(l) = s.engine.arrange().and_then(|v| v.lanes.by_lane.get(&lane_id)).cloned() else { return false };
            let here = s.position();
            if l.point(here).is_some() { s.status = "There is a point at the play head already".into(); return true; }
            op(s, &l, ArrOp::PointAdd { track: owner_ui(&l), param: l.param.clone(), tick: here, value: l.value_at(here as f64) });
            true
        })
        .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| body_drag(s, &lane_d, at, y_off, d, tx));
    if let Some((_, x0, y0, x1, y1)) = s.arr.auto.sweep.as_ref().filter(|w| w.0 == l.lane) {
        e = e.child(el().absolute(x0.min(*x1), y0.min(*y1)).size((x1 - x0).abs().max(1.0), (y1 - y0).abs().max(2.0)).fill(t.accent.alpha(0.18)).border(1.0, t.accent).inert());
    }
    let (vis0, vis1) = (g.tick(-DOT), g.tick(g.w + DOT));
    for (i, p) in l.points.iter().enumerate().filter(|(_, p)| (p.tick as f64) >= vis0 && (p.tick as f64) <= vis1).take(512) {
        let (x, y) = (g.x(p.tick as f64), g.y(p.value));
        let (lane, tick) = (l.lane.clone(), engine_tick(p.tick));
        let (lane2, lane3) = (lane.clone(), lane.clone());
        let dot = el().key(format!("{key}-pt-{i}")).absolute(x - DOT / 2.0, y - DOT / 2.0).size(DOT, DOT).radius(2.0).fill(hue).border(1.0, t.bg)
            .role("listitem").label(point_name(&l, i)).a11y_value(val_text(p.value)).focusable(true).focus_ring(2.0, 1.0, t.select).cursor(Cursor::Grab)
            .on_key(move |s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| point_key(s, &lane, tick, ev))
            .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| point_drag(s, &lane2, tick, at, d, tx))
            .on_secondary_press(move |s: &mut App, _p, _tx: &mut Tx| {
                if let Some(l) = s.engine.arrange().and_then(|v| v.lanes.by_lane.get(&lane3)).cloned() {
                    op(s, &l, ArrOp::PointRemove { track: owner_ui(&l), param: l.param.clone(), tick });
                }
            });
        e = e.child(hint(dot, s, "Drag to move the point (Alt bypasses snap); double-click or right-click removes it. Focused: arrows move it, Delete removes, C cycles its curve, [ and ] bend it"));
        if let (true, Some(n)) = (selected, l.points.get(i + 1)) {
            let mx = (x + g.x(n.tick as f64)) / 2.0;
            let my = g.y(crate::auto_lanes::seg_value(p, n, &l.progression, (p.tick + n.tick) as f64 / 2.0));
            if (0.0..=g.w).contains(&mx) && g.x(n.tick as f64) - x > 3.0 * DOT {
                let lane = l.lane.clone();
                let tick = engine_tick(p.tick);
                e = e.child(el().key(format!("{key}-bend-{i}")).absolute(mx - 4.0, my - 4.0).size(8.0, 8.0).radius(4.0).border(1.5, hue).cursor(Cursor::ResizeRow).hit()
                    .help("Drag up or down to bend this segment (the point's curve becomes bend)")
                    .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| bend_drag(s, &lane, tick, at, d, tx)));
            }
        }
    }
    e
}

/// An automation lane's row in the arranger: the curve over the lane, its points and handles.
pub fn arranger_lane(s: &App, t: &Theme, tr: &Track, y: f32) -> Option<El> {
    let l = lane_of(s, tr.id)?;
    let selected = s.focus_track() == Some(tr.id) || (s.focus_track() == Some(owner_ui(l)) && s.arr.param.as_deref() == Some(l.param.as_str()));
    Some(lane_body(s, t, l, At::Arranger, format!("auto-lane-{}", tr.id), selected, y).absolute(0.0, y))
}

/// A press on an empty part of a lane (lane coordinates). A click adds a point there; with the Draw
/// tool a drag draws the engine's shape between the two positions (its extremes the drag's heights),
/// one undo step either way. In the arranger the Range and Knife tools keep their own meaning.
fn body_drag(s: &mut App, lane: &str, at: At, y_off: f32, d: &mut Drag, tx: &mut Tx) {
    if at == At::Arranger && !matches!(s.arr.tool, Tool::Select | Tool::Draw) {
        d.y += y_off;
        crate::arrange_lane::lane_drag(s, d, tx);
        d.y -= y_off;
        return;
    }
    let Some(l) = s.engine.arrange().and_then(|v| v.lanes.by_lane.get(lane)).cloned() else { return };
    let h = geo(s, &l, at).h;
    match d.phase {
        Phase::Down => {
            s.select_track(owner_ui(&l));
            s.arr.param = Some(l.param.clone());
            s.arr.auto.sweep = Some((l.lane.clone(), d.x, d.y, d.x, d.y));
        }
        Phase::Move => {
            if let Some(w) = s.arr.auto.sweep.as_mut() {
                w.3 = d.x;
                w.4 = d.y.clamp(0.0, h);
            }
        }
        Phase::Up => {
            if let Some((_, x0, y0, x1, y1)) = s.arr.auto.sweep.take().filter(|_| !d.cancelled()) {
                sweep_done(s, &l, at, (x0, y0, x1, y1), tx.mods().alt);
            }
        }
    }
    tx.instant();
}

/// A click adds a point; a Draw-tool sweep draws the engine's shape between its two heights.
fn sweep_done(s: &mut App, l: &Lane, at: At, (x0, y0, x1, y1): (f32, f32, f32, f32), alt: bool) {
    let g = geo(s, l, at);
    let grid = s.grid(alt).max(1);
    let (a, b) = (snap_to(g.tick(x0.min(x1)).max(0.0) as i64, grid), snap_to(g.tick(x0.max(x1)).max(0.0) as i64, grid));
    if (x1 - x0).abs() < 4.0 || s.arr.tool != Tool::Draw {
        if l.point(a).is_some() {
            s.status = format!("{} has a point there already: drag it to change it", l.name);
        } else {
            op(s, l, ArrOp::PointAdd { track: owner_ui(l), param: l.param.clone(), tick: a, value: g.value(y0) });
        }
    } else if b > a {
        draw_shape(s, l, a, b, g.value(y0), g.value(y1));
    }
}

fn draw_shape(s: &mut App, l: &Lane, a: i64, b: i64, v0: f64, v1: f64) {
    let shapes = s.engine.arrange().map(|v| v.enums.shapes.clone()).unwrap_or_default();
    let Some(shape) = s.arr.auto.shape.clone().or_else(|| shapes.first().cloned()) else {
        s.status = "The engine's shapes are still being read; try again in a moment".into();
        return;
    };
    let cycles = ((b - a) / BAR).max(1);
    op(s, l, ArrOp::ShapeIn { track: owner_ui(l), param: l.param.clone(), start: a, end: b, shape, cycles, min: v0.min(v1), max: v0.max(v1) });
}

/// The extra controls of a track header: an owner's fold button, a lane's mode.
pub fn header_extra(s: &App, t: &Theme, tr: &Track) -> Option<El> {
    let v = s.engine.arrange()?;
    if let Some(l) = v.lanes.by_lane.get(&eid(tr.id)) {
        let mode = if l.mode.is_empty() { "?".to_string() } else { l.mode.clone() };
        let name = format!("Automation mode of {}: {mode} (press for the next)", l.name);
        return Some(on_cmd(crate::ui::button(t).key(format!("auto-mode-{}", tr.id)).h(TARGET).px(5.0).label(name.clone()).help(name).child(text(mode).font(T_SMALL).color(t.text_dim)), Command::Arr(ArrCmd::LaneMode(Some(tr.id)))));
    }
    let owner = eid(tr.id);
    if v.lanes.of_owner(&owner).next().is_none() {
        return None;
    }
    let folded = v.lanes.folded(&owner);
    let name = if folded { format!("Unfold the automation lanes of {}", tr.name) } else { format!("Fold the automation lanes of {}", tr.name) };
    Some(on_cmd(letter_toggle(t, "A", !folded, t.accent, &name).key(format!("auto-fold-{}", tr.id)), Command::Arr(ArrCmd::FoldLanes(Some(tr.id)))))
}

/// What a header shows of the lanes (its memo key).
pub fn header_ver(s: &App, tr: TrackId) -> (String, bool, bool) {
    let Some(v) = s.engine.arrange() else { return (String::new(), false, false) };
    let owner = eid(tr);
    (v.lanes.by_lane.get(&owner).map_or(String::new(), |l| l.mode.clone()), v.lanes.folded(&owner), v.lanes.of_owner(&owner).next().is_some())
}

/// The panel's drawn editor of the selected parameter's lane (the Qt automation editor's view).
pub fn editor(s: &App, t: &Theme, owner: TrackId, param: &str) -> Option<El> {
    let v = s.engine.arrange()?;
    let owner = eid(owner);
    let l = v.lanes.of_owner(&owner).find(|l| l.param == param)?;
    Some(lane_body(s, t, l, At::Editor, "auto-editor".into(), true, 0.0).fill(t.bg).border(1.0, t.line))
}

impl App {
    /// The lane of the selected track's shown parameter (the panel's choice).
    pub fn focus_lane(&self) -> Option<Lane> {
        let (t, p) = (self.focus_track()?, self.arr.param.as_deref()?);
        self.engine.arrange()?.lanes.of_owner(&eid(t)).find(|l| l.param == p).cloned()
    }

    /// W8 lane commands (fold, mode, shape choice, follow playback).
    pub fn run_lanes(&mut self, c: &ArrCmd) {
        match c {
            ArrCmd::FoldLanes(t) => {
                let Some(id) = t.or(self.focus_track()) else { return self.status = "Select a track first".into() };
                let Some(v) = self.engine.arrange() else { return self.status = crate::arrange_model::NO_ENGINE.into() };
                if v.lanes.of_owner(&eid(id)).next().is_none() {
                    return self.status = "That track has no automation lanes (the Arrangement panel's Add lane makes one)".into();
                }
                let folded = v.lanes.folded(&eid(id));
                self.arr_op(ArrOp::LanesCollapse { track: id, on: !folded });
            }
            ArrCmd::LaneMode(t) => {
                let lane = t.or(self.focus_track()).and_then(|t| lane_of(self, t).cloned()).or_else(|| self.focus_lane());
                let Some(l) = lane else { return self.status = "Select an automation lane (or its track and parameter) first".into() };
                let modes = self.engine.arrange().map(|v| v.enums.auto_modes.clone()).unwrap_or_default();
                if modes.is_empty() {
                    return self.status = "The engine's modes are still being read; try again in a moment".into();
                }
                let next = modes.iter().position(|m| *m == l.mode).map_or(0, |i| (i + 1) % modes.len());
                self.arr_op(ArrOp::AutoMode { track: owner_ui(&l), param: l.param.clone(), mode: modes[next].clone() });
            }
            ArrCmd::DrawShape(sh) => {
                self.status = format!("The Draw tool draws {} on automation lanes (drag across a lane)", sh.as_deref().unwrap_or("the engine's first shape"));
                self.arr.auto.shape = sh.clone();
            }
            ArrCmd::FollowPlayback => {
                self.arr.auto.no_follow = !self.arr.auto.no_follow;
                self.status = if self.arr.auto.no_follow { "Follow playback off: the arranger stays where it is while playing".into() } else { "Follow playback on: the arranger pages with the play head".into() };
            }
            ArrCmd::FlipLane(_) | ArrCmd::ThinLane => self.lane_tool(c),
            _ => {}
        }
    }

    fn lane_tool(&mut self, c: &ArrCmd) {
        let Some(l) = self.focus_lane() else { return self.status = "Select a track and one of its automated parameters (the Arrangement panel) first".into() };
        let (Some(first), Some(last)) = (l.points.first(), l.points.last()) else { return self.status = format!("{} has no points", l.name) };
        let span = self.arr.range.as_ref().map(|r| (r.start, r.end)).unwrap_or((first.tick, last.tick));
        let o = match c {
            ArrCmd::FlipLane(v) => ArrOp::Transform { track: owner_ui(&l), param: l.param.clone(), start: span.0, end: span.1, value_scale: if *v { -1.0 } else { 1.0 }, time_scale: if *v { 1.0 } else { -1.0 } },
            _ => ArrOp::Thin { track: owner_ui(&l), param: l.param.clone(), tolerance: l.step(false) },
        };
        op(self, &l, o);
    }
}
