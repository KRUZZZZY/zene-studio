//! Take lanes and comping (W7), drawn: the selected track's take lanes from `comp.get_state`, each
//! a row with its takes (the clips tagged with the lane, placed where they sit in the song) and the
//! part of the composite it supplies; above them the composite strip, its segments coloured by
//! lane, with a handle on every boundary between two takes.
//!
//! Gestures, as the Qt app's comp strip (`CompSwipeStrip.cpp`): drag along a lane to comp that range
//! from it (`comp.select`, sent once at the release, snapped to the grid; Alt bypasses the grid),
//! double-click to cycle the take there (`comp.cycle`), drag a boundary handle to move it
//! (`comp.move_edge`). Keys on the focused strip: Up/Down choose the lane, Left/Right move a beat
//! (Shift: a bar), M marks a start, Enter comps the marked range on the lane, N/P cycle the take
//! at the cursor. Each is one engine undo step; Escape during a drag sends nothing. Lane headers:
//! audition (the lane's takes play whole, every other lane silent: monitoring state, no undo step),
//! put the selected clip on the lane (`comp.assign`), remove the lane.

use rune::{Cursor, Drag, El, Phase, Shape, Tx, canvas, col, el, row, text};
use serde_json::Value;

use crate::command::Command;
use crate::model::*;
use crate::state::*;
use crate::theme::*;
use crate::ui::{button, label, on_cmd, toggle};
use crate::w7::WKey;
use crate::w7_ui::{WCmd, got, why};

const HEAD: f32 = 168.0;
const ROW: f32 = 30.0;
const COMP_H: f32 = 22.0;
const BAR_E: i64 = 192;

fn cmd(c: WCmd) -> Command {
    Command::W7(c)
}

fn comp(s: &App) -> Option<&Value> {
    s.takes_track().and_then(|t| got(s, WKey::Comp(t)))
}

/// The take lanes' indices, in the engine's order.
pub fn lanes(s: &App) -> Vec<i64> {
    comp(s).and_then(|v| v["lanes"].as_array()).map(|a| a.iter().filter_map(|l| l["lane"].as_i64()).collect()).unwrap_or_default()
}

fn segments(v: &Value) -> Vec<(i64, i64, i64)> {
    v["composite"]["segments"].as_array().map(|a| a.iter().map(|g| (g["begin"].as_i64().unwrap_or(0), g["end"].as_i64().unwrap_or(0), g["lane"].as_i64().unwrap_or(0))).collect()).unwrap_or_default()
}

/// The lane the composite plays at `tick`.
fn playing_at(v: &Value, tick: i64) -> Option<i64> {
    segments(v).into_iter().find(|(b, e, _)| tick >= *b && tick < *e).map(|x| x.2)
}

/// The takes of a lane as song spans in engine ticks: (clip, begin, end).
fn takes(s: &App, lane: &Value) -> Vec<(ClipId, i64, i64)> {
    lane["takes"].as_array().into_iter().flatten().filter_map(|c| c.as_str()?.strip_prefix("clip-")?.parse::<ClipId>().ok())
        .filter_map(|id| s.project.clip(id).map(|c| (id, c.start / 10, c.end() / 10))).collect()
}

/// The span shown: every take and the composite, padded to whole bars.
fn span(s: &App, v: &Value) -> (i64, i64) {
    let mut lo = i64::MAX;
    let mut hi = 0;
    for l in v["lanes"].as_array().into_iter().flatten() {
        for (_, b, e) in takes(s, l) {
            lo = lo.min(b);
            hi = hi.max(e);
        }
    }
    for (b, e, _) in segments(v) {
        lo = lo.min(b);
        hi = hi.max(e);
    }
    if hi <= 0 || lo == i64::MAX {
        return (0, 4 * BAR_E);
    }
    ((lo / BAR_E) * BAR_E, ((hi + BAR_E - 1) / BAR_E).max(lo / BAR_E + 1) * BAR_E)
}

fn strip_w(s: &App) -> f32 {
    (if s.w7.takes_rect[2] > 1.0 { s.w7.takes_rect[2] } else { 860.0 } - HEAD).max(120.0)
}

/// Engine tick under an x inside a lane strip, and back.
pub fn tick_at(s: &App, x: f32) -> i64 {
    let Some(v) = comp(s) else { return 0 };
    let (a, b) = span(s, v);
    a + ((x / strip_w(s)).clamp(0.0, 1.0) as f64 * (b - a) as f64).round() as i64
}
fn x_of(s: &App, v: &Value, tick: i64) -> f32 {
    let (a, b) = span(s, v);
    ((tick - a) as f64 / (b - a).max(1) as f64) as f32 * strip_w(s)
}

fn snap(s: &App, tick: i64, alt: bool) -> i64 {
    let g = (s.grid(alt) / 10).max(1);
    ((tick + g / 2) / g) * g
}

pub fn side_text(s: &App) -> String {
    let Some(t) = s.takes_track().and_then(|t| s.project.track(t)) else { return "Take lanes: select an audio or instrument track".into() };
    match comp(s) {
        Some(v) => format!("{}: {} take lanes, {} takes, comp of {} segments{}", t.name, v["lane_count"], v["take_count"], v["composite"]["count"], if v["play_all_takes"] == true { ", every take plays" } else { "" }),
        None => format!("{}: reading its take lanes", t.name),
    }
}

/// What the keyboard cursor says (the strip's value for assistive technology).
fn cursor_text(s: &App, v: &Value, rows: &[i64]) -> String {
    let Some(lane) = rows.get(s.w7.lane_row) else { return "No take lanes".into() };
    let at = bar_beat(s.w7.cursor * 10);
    let base = match s.w7.anchor {
        Some(a) => format!("Lane {}, {} to {} marked", lane + 1, bar_beat(a.min(s.w7.cursor) * 10), bar_beat(a.max(s.w7.cursor) * 10)),
        None => format!("Lane {}, at {at}", lane + 1),
    };
    match playing_at(v, s.w7.cursor) {
        Some(p) => format!("{base}; the comp plays lane {} here", p + 1),
        None => format!("{base}; no comp here"),
    }
}

fn composite_row(s: &App, t: &Theme, v: &Value) -> El {
    let w = strip_w(s);
    let mut strip = el().key("comp-strip").w(w).h(COMP_H).fill(t.bg).border(1.0, t.line).clip_rounded(2.0).role("group").label(format!("Composite: {}", comp_words(v)));
    let segs = segments(v);
    for (i, (b, e, lane)) in segs.iter().enumerate() {
        let (x0, x1) = (x_of(s, v, *b), x_of(s, v, *e));
        strip = strip.child(row().key(format!("comp-seg-{i}")).absolute(x0, 1.0).size((x1 - x0).max(1.0), COMP_H - 2.0).fill(t.track(*lane as usize).alpha(0.75)).px(3.0).center_y()
            .child(text(format!("L{}", lane + 1)).font(T_SMALL).color(t.on_accent_for(t.track(*lane as usize)))).inert());
    }
    // A handle on each boundary between two takes: drag it to move the cut.
    for w2 in segs.windows(2) {
        let (edge, next) = (w2[0].1, w2[1].0);
        if edge != next {
            continue;
        }
        let shown = match s.w7.edge { Some((from, to)) if from == edge => to, _ => edge };
        let x = x_of(s, v, shown);
        strip = strip.child(el().key(format!("comp-edge-{edge}")).absolute((x - 4.0).max(0.0), 0.0).size(8.0, COMP_H).fill(t.select.alpha(0.6)).cursor(Cursor::ResizeColumn)
            .role("slider").label(format!("Comp boundary at {}: drag to move it", bar_beat(shown * 10))).focusable(true)
            .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| edge_drag(s, d, tx, edge)));
    }
    row().gap(0.0).child(label("Comp", T_STRONG, t.text).w(HEAD)).child(strip)
}

fn comp_words(v: &Value) -> String {
    let segs = segments(v);
    if segs.is_empty() {
        return "no comp yet: drag along a lane to comp a range from it".into();
    }
    segs.iter().map(|(b, e, l)| format!("{} to {}: lane {}", bar_beat(b * 10), bar_beat(e * 10), l + 1)).collect::<Vec<_>>().join(", ")
}

fn edge_drag(s: &mut App, d: &mut Drag, tx: &mut Tx, edge: i64) {
    let ppt = {
        let Some(v) = comp(s) else { return };
        let (a, b) = span(s, v);
        strip_w(s) as f64 / (b - a).max(1) as f64
    };
    match d.phase {
        Phase::Down => s.w7.edge = Some((edge, edge)),
        Phase::Move => s.w7.edge = Some((edge, snap(s, edge + (d.dx as f64 / ppt).round() as i64, tx.mods().alt).max(0))),
        Phase::Up => {
            let to = s.w7.edge.take().map_or(edge, |e| e.1);
            if !d.cancelled() && to != edge {
                s.run(cmd(WCmd::MoveEdge { tick: edge, to }));
            }
        }
    }
    tx.instant();
}

fn lane_drag(s: &mut App, d: &mut Drag, tx: &mut Tx, row_i: usize, lane: i64) {
    let at = tick_at(s, d.x);
    match d.phase {
        Phase::Down => {
            s.w7.swipe = Some((row_i, at, at));
            s.w7.lane_row = row_i;
        }
        Phase::Move => {
            if let Some(sw) = &mut s.w7.swipe {
                sw.2 = at;
            }
        }
        Phase::Up => {
            let Some((_, from, to)) = s.w7.swipe.take() else { return };
            if d.cancelled() {
                s.status = "Comp cancelled: nothing was sent".into();
            } else if d.dx.abs() >= 3.0 {
                let alt = tx.mods().alt;
                let (b, e) = (snap(s, from.min(to), alt), snap(s, from.max(to), alt));
                s.run(cmd(WCmd::Comp { lane, begin: b, end: e }));
            } else {
                s.w7.cursor = snap(s, at, tx.mods().alt);
                if d.clicks == 2 {
                    s.run(cmd(WCmd::CycleHere("next")));
                }
            }
        }
    }
    tx.instant();
}

fn lane_row(s: &App, t: &Theme, v: &Value, row_i: usize, l: &Value) -> El {
    let lane = l["lane"].as_i64().unwrap_or(0);
    let name = l["name"].as_str().filter(|n| !n.is_empty()).map_or(format!("Lane {}", lane + 1), String::from);
    let hue = t.track(lane as usize);
    let audition = s.engine.tools().and_then(|tv| tv.last.get("comp.audition")).and_then(|a| a["auditioning"].as_i64());
    let on = audition == Some(lane);
    let head = row().w(HEAD).h(ROW).gap(3.0).center_y().px(2.0)
        .child(label(format!("{} {name}", lane + 1), T_SMALL, t.text).truncate().grow(1.0).min_w(0.0))
        .child(on_cmd(toggle(t, on, t.accent).key(format!("take-audition-{lane}")).h(20.0).label(format!("Audition {name}: {}", if on { "on, its takes play whole" } else { "off" })).child(label("Solo", T_SMALL, if on { t.on_accent } else { t.text_dim })), cmd(WCmd::Audition(if on { None } else { Some(lane) }))))
        .child(on_cmd(button(t).key(format!("take-assign-{lane}")).h(20.0).px(4.0).label(format!("Put the selected clip on {name}")).child(label("Put", T_SMALL, t.text)), cmd(WCmd::Assign(lane))))
        .child(on_cmd(button(t).key(format!("take-remove-{lane}")).h(20.0).px(4.0).label(format!("Remove {name} (its takes stay on the track)")).child(label("x", T_SMALL, t.text_dim)), cmd(WCmd::RemoveLane(lane))));
    let w = strip_w(s);
    let mut strip = el().key(format!("take-lane-{lane}")).w(w).h(ROW).fill(if row_i == s.w7.lane_row { t.control } else { t.bg }).border(1.0, t.line).clip_rounded(2.0)
        .cursor(Cursor::Crosshair).role("group").label(format!("{name}: {} takes", l["take_count"]))
        // W14 (a11y-canvas): where the lane's takes lie, in words, since they are drawn.
        .a11y_value(takes(s, l).iter().map(|(_, b, e)| format!("take {} to {}", bar_beat(b * 10), bar_beat(e * 10))).collect::<Vec<_>>().join(", "));
    let mut shape = Shape::new();
    for (_, b, e) in takes(s, l) {
        let (x0, x1) = (x_of(s, v, b), x_of(s, v, e));
        shape = shape.fill(vec![[x0, 4.0], [x1, 4.0], [x1, ROW - 4.0], [x0, ROW - 4.0]], hue.alpha(0.25));
    }
    // The parts of the composite this lane supplies, bright.
    for (b, e, sl) in segments(v) {
        if sl == lane {
            let (x0, x1) = (x_of(s, v, b), x_of(s, v, e));
            shape = shape.fill(vec![[x0, 4.0], [x1, 4.0], [x1, ROW - 4.0], [x0, ROW - 4.0]], hue.alpha(0.8));
        }
    }
    strip = strip.child(canvas(shape).absolute(0.0, 0.0).size(w, ROW).inert());
    if let Some((r, a, b)) = s.w7.swipe.filter(|x| x.0 == row_i) {
        let _ = r;
        let (x0, x1) = (x_of(s, v, a.min(b)), x_of(s, v, a.max(b)));
        strip = strip.child(el().key("take-swipe").absolute(x0, 0.0).size((x1 - x0).max(1.0), ROW).fill(t.select.alpha(0.2)).border(1.0, t.select).inert());
    }
    if row_i == s.w7.lane_row {
        let x = x_of(s, v, s.w7.cursor);
        strip = strip.child(el().absolute(x, 0.0).size(1.5, ROW).fill(t.text).inert());
    }
    let strip = strip.on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| lane_drag(s, d, tx, row_i, lane));
    row().gap(0.0).child(head).child(strip)
}

/// The passes of each loop recording (a recorded take group): which plays, and Use for the others.
fn take_groups(t: &Theme, v: &Value) -> El {
    let mut c = col().gap(3.0).key("take-groups");
    for g in v["take_groups"].as_array().into_iter().flatten() {
        let gid = g["group"].as_i64().unwrap_or(0);
        let active = g["active_lane"].as_i64();
        let mut r = row().gap(4.0).center_y().flex_wrap().child(label(format!("Loop recording {gid}: lane {} plays{}", active.map_or("?".into(), |a| (a + 1).to_string()), if g["user_chosen"] == true { " (chosen)" } else { "" }), T_SMALL, t.text_dim));
        for tk in g["takes"].as_array().into_iter().flatten() {
            let (lane, clip) = (tk["lane"].as_i64().unwrap_or(0), tk["clip"].as_str().unwrap_or("").to_string());
            let on = active == Some(lane);
            r = r.child(on_cmd(toggle(t, on, t.accent).key(format!("take-use-{gid}-{lane}")).h(20.0).label(format!("Loop recording {gid}: play the pass on lane {}{}", lane + 1, if on { " (playing)" } else { "" })).child(label(format!("Pass {}", lane + 1), T_SMALL, if on { t.on_accent } else { t.text_dim })), cmd(WCmd::UseTake { clip, lane })));
        }
        c = c.child(r);
    }
    c
}

fn strip_key(s: &mut App, ev: &rune::KeyEvent) -> bool {
    use rune::Key;
    let bar = ev.mods.shift;
    let c = match &ev.key {
        Key::Up => WCmd::LaneRow(-1),
        Key::Down => WCmd::LaneRow(1),
        Key::Left => WCmd::Cursor(if bar { -BAR_E } else { -48 }),
        Key::Right => WCmd::Cursor(if bar { BAR_E } else { 48 }),
        Key::Enter => WCmd::CompMarked,
        Key::Text(t) if t.eq_ignore_ascii_case("m") => WCmd::Mark,
        Key::Text(t) if t.eq_ignore_ascii_case("n") => WCmd::CycleHere("next"),
        Key::Text(t) if t.eq_ignore_ascii_case("p") => WCmd::CycleHere("previous"),
        _ => return false,
    };
    s.run(cmd(c));
    true
}

pub fn view(s: &App, t: &Theme) -> El {
    let mut body = col().key("takes-panel").role("region").label("Take lanes").grow(1.0).min_h(0.0).w_full().padding(8.0).gap(4.0)
        .on_layout(|s: &mut App, r: [f32; 4]| s.w7.takes_rect = [r[0], r[1], r[2] - 16.0, r[3]]);
    let Some(tr) = s.takes_track().and_then(|t| s.project.track(t)) else {
        return body.child(label("Select an audio or instrument track: its take lanes are drawn here (record takes, or put clips on lanes, then drag along a lane to comp).", T_LABEL, t.text_dim).wrap());
    };
    let Some(v) = comp(s).cloned() else {
        return body.child(label(why(s, WKey::Comp(tr.id)), T_LABEL, t.text_dim).wrap());
    };
    let play_all = v["play_all_takes"] == true;
    let bar = row().gap(6.0).center_y().flex_wrap()
        .child(label(format!("{} take lanes", tr.name), T_STRONG, t.text))
        .child(on_cmd(button(t).key("takes-add").label("Add a take lane").child(label("Add lane", T_SMALL, t.text)), cmd(WCmd::AddLane)))
        .child(on_cmd(toggle(t, play_all, t.accent).key("takes-play-all").label(format!("Play all takes together: {}", if play_all { "on" } else { "off" })).child(label("Play all takes", T_SMALL, if play_all { t.on_accent } else { t.text_dim })), cmd(WCmd::PlayAll(!play_all))))
        .child(on_cmd(button(t).key("takes-split").label("Split the selected loop-recorded clip into one take per pass").child(label("Split passes", T_SMALL, t.text)), cmd(WCmd::SplitPasses)))
        .child(on_cmd(button(t).key("takes-rebuild").label("Rebuild the comp: merge neighbouring segments of one take").child(label("Rebuild", T_SMALL, t.text)), cmd(WCmd::Rebuild)))
        .child(on_cmd(button(t).key("takes-consolidate").label("Consolidate the comp into one clip playing a new file").child(label("Consolidate comp", T_SMALL, t.text)), cmd(WCmd::Consolidate)));
    body = body.child(bar);
    let rows = lanes(s);
    let lanes_v: Vec<Value> = v["lanes"].as_array().cloned().unwrap_or_default();
    if lanes_v.is_empty() {
        body = body.child(label("This track has no take lanes yet. Add one, put clips on it, then drag along a lane to comp.", T_SMALL, t.text_faint).wrap());
    }
    let mut area = col().key("takes-strip").gap(2.0).role("grid").label(format!("Take lanes of {}", tr.name)).a11y_value(cursor_text(s, &v, &rows))
        .help("Drag along a lane to comp that range from it; double-click cycles the take there; drag a boundary in the comp strip to move it. Keys: Up/Down lane, Left/Right a beat (Shift a bar), M marks, Enter comps, N/P cycle")
        .focusable(true).on_key(|s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| strip_key(s, ev))
        .child(composite_row(s, t, &v));
    for (i, l) in lanes_v.iter().enumerate() {
        area = area.child(lane_row(s, t, &v, i, l));
    }
    body = body.child(col().grow(1.0).min_h(0.0).w_full().scroll(rune::ScrollSpec { stick_bottom: false }).child(area).child(take_groups(t, &v)));
    body.child(label(cursor_text(s, &v, &rows), T_SMALL, t.text_dim).key("takes-cursor"))
}
