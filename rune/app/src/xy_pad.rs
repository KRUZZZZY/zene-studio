//! W9: the XY pad (Qt `XyPad.cpp`): two of the selected channel's rack macros on one drawn square,
//! X left to right and Y bottom to top. A pointer press or drag puts the point there; arrows move it
//! 1% (Shift 10%), Page Up/Down move Y 10%, Home/End put X at 0 or 1. Each move is one
//! `rack.macro_set_pair` (the engine merges a run on the same pair inside its 400 ms window into one
//! undo step); with X and Y on one macro, `rack.macro_set` with X only (the engine refuses a pair of
//! one macro). The point shown is the engine's two macro values, or the drag's while one is out; a
//! refusal is said in the engine's words and the point goes back to the engine's values.

use rune::{Cursor, Drag, El, Key, Phase, Tx, canvas, el, row};
use serde_json::{Value, json};

use crate::desk::DeskCmd;
use crate::desk_ui::{column, note};
use crate::state::*;
use crate::theme::*;
use crate::ui::{label, on_do, toggle};

const SIDE: f32 = 150.0;

/// (id, name, value) of each macro of a rack read.
pub fn macros(r: &Value) -> Vec<(String, String, f64)> {
    r["macros"].as_array().into_iter().flatten().map(|m| (m["macro"].as_str().unwrap_or("").to_string(), m["name"].as_str().unwrap_or("").to_string(), m["value"].as_f64().unwrap_or(0.0))).collect()
}

/// The two macros the pad drives: the chosen ones while they exist, else the first and second.
pub fn axes(s: &App, r: &Value) -> Option<(usize, usize)> {
    let ms = macros(r);
    if ms.is_empty() {
        return None;
    }
    let pick = |want: &Option<String>, dflt: usize| want.as_ref().and_then(|w| ms.iter().position(|m| m.0 == *w)).unwrap_or(dflt.min(ms.len() - 1));
    Some((pick(&s.desk.rack.xy_axes.0, 0), pick(&s.desk.rack.xy_axes.1, 1)))
}

/// The engine command for the point (x, y): the pair, or X alone when both axes are one macro.
pub fn command(ch: &str, x: (&str, f64), y: (&str, f64)) -> (String, Value) {
    let r = |v: f64| (v.clamp(0.0, 1.0) * 1000.0).round() / 1000.0;
    if x.0 == y.0 {
        ("rack.macro_set".into(), json!({"channel": ch, "macro": x.0, "value": r(x.1)}))
    } else {
        ("rack.macro_set_pair".into(), json!({"channel": ch, "x_macro": x.0, "x_value": r(x.1), "y_macro": y.0, "y_value": r(y.1)}))
    }
}

/// Send the point for the rack of `ch` as read in the desk.
fn send(s: &mut App, ch: &str, x: f64, y: f64) {
    let Some(r) = s.engine.desk().and_then(|d| d.get("rack.get_state", &json!({"channel": ch})).cloned()) else { return };
    let Some((ix, iy)) = axes(s, &r) else {
        s.status = "The rack has no macro: add one (Add macro...) to use the XY pad".into();
        return;
    };
    let ms = macros(&r);
    let (cmd, args) = command(ch, (&ms[ix].0, x), (&ms[iy].0, y));
    s.run(crate::command::Command::Desk(DeskCmd::Act { cmd, args, label: "XY Pad".into() }));
}

fn point(s: &App, r: &Value) -> Option<(f64, f64)> {
    let (ix, iy) = axes(s, r)?;
    let ms = macros(r);
    Some(s.desk.rack.xy.unwrap_or((ms[ix].2, ms[iy].2)))
}

fn on_key(s: &mut App, ch: &str, ev: &rune::KeyEvent) -> bool {
    if ev.mods.ctrl || ev.mods.cmd || ev.mods.alt || ev.mods.logo {
        return false;
    }
    let Some(r) = s.engine.desk().and_then(|d| d.get("rack.get_state", &json!({"channel": ch})).cloned()) else { return false };
    let Some((x, y)) = point(s, &r) else { return false };
    let step = if ev.mods.shift { 0.1 } else { 0.01 };
    let (nx, ny) = match ev.key {
        Key::Left => (x - step, y),
        Key::Right => (x + step, y),
        Key::Up => (x, y + step),
        Key::Down => (x, y - step),
        Key::PageUp => (x, y + 0.1),
        Key::PageDown => (x, y - 0.1),
        Key::Home => (0.0, y),
        Key::End => (1.0, y),
        _ => return false,
    };
    let (nx, ny) = (nx.clamp(0.0, 1.0), ny.clamp(0.0, 1.0));
    if (nx - x).abs() < 1e-9 && (ny - y).abs() < 1e-9 {
        s.status = "The XY pad's point is at the edge already".into();
        return true;
    }
    send(s, ch, nx, ny);
    true
}

fn on_drag(s: &mut App, ch: &str, d: &mut Drag, tx: &mut Tx) {
    let at = ((d.x / d.w.max(1.0)) as f64, 1.0 - (d.y / d.h.max(1.0)) as f64);
    let at = (at.0.clamp(0.0, 1.0), at.1.clamp(0.0, 1.0));
    match d.phase {
        Phase::Up => {
            let last = s.desk.rack.xy.take();
            if !d.cancelled() {
                if let Some((x, y)) = last.or(Some(at)) {
                    send(s, ch, x, y);
                }
            }
        }
        _ => {
            // A step of 1% (as Qt sends only a changed pixel): the newest point goes, the engine merges.
            let prev = s.desk.rack.xy;
            s.desk.rack.xy = Some(at);
            if prev.is_none_or(|p| (p.0 - at.0).abs() >= 0.01 || (p.1 - at.1).abs() >= 0.01) {
                send(s, ch, at.0, at.1);
            }
        }
    }
    tx.instant();
}

fn axis_chips(s: &App, t: &Theme, ms: &[(String, String, f64)], which: usize, on: usize) -> El {
    let name = if which == 0 { "X macro" } else { "Y macro" };
    let mut r = row().w_full().flex_wrap().gap(2.0).key(format!("xy-axis-{which}")).role("radiogroup").label(name).child(label(if which == 0 { "X:" } else { "Y:" }, T_SMALL, t.text_dim));
    for (i, m) in ms.iter().enumerate() {
        let id = m.0.clone();
        r = r.child(on_do(toggle(t, i == on, t.accent).key(format!("xy-{which}-{}", m.0)).label(format!("{name}: {}", m.1)).child(label(m.1.clone(), T_SMALL, if i == on { t.on_accent } else { t.text_dim })), move |s: &mut App| {
            if which == 0 { s.desk.rack.xy_axes.0 = Some(id.clone()) } else { s.desk.rack.xy_axes.1 = Some(id.clone()) }
        }));
    }
    let _ = s;
    r
}

/// The XY pad column of the Rack view.
pub fn pad_column(s: &App, t: &Theme, ch: &str, r: &Value) -> El {
    let mut c = column(t, "xy", "XY pad", Some(230.0));
    let ms = macros(r);
    let Some((ix, iy)) = axes(s, r) else {
        return c.child(note(t, "The XY pad drives two of the rack's macros: add one with Add macro... (Macros)."));
    };
    let (x, y) = point(s, r).unwrap_or((0.0, 0.0));
    c = c.child(axis_chips(s, t, &ms, 0, ix)).child(axis_chips(s, t, &ms, 1, iy));
    let (px, py) = (x as f32 * SIDE, (1.0 - y as f32) * SIDE);
    let sh = rune::Shape::new().stroke(vec![[SIDE / 2.0, 0.0], [SIDE / 2.0, SIDE]], 1.0, t.grid_beat).stroke(vec![[0.0, SIDE / 2.0], [SIDE, SIDE / 2.0]], 1.0, t.grid_beat);
    let value = format!("X {} {:.0} %, Y {} {:.0} %", ms[ix].1, x * 100.0, ms[iy].1, y * 100.0);
    let (ck, cd) = (ch.to_string(), ch.to_string());
    let pad = el().key("xy-pad").size(SIDE, SIDE).fill(t.control).border(1.0, t.line).role("slider").label("XY pad").a11y_value(value.clone()).focusable(true).focus_ring(2.0, 1.0, t.accent).cursor(Cursor::Crosshair)
        .help(format!("{value}. Drag, or arrows (Shift: 10%), Page Up/Down, Home/End"))
        .child(canvas(sh).absolute(0.0, 0.0).size(SIDE, SIDE).inert())
        .child(el().absolute(px - 7.0, py - 7.0).size(14.0, 14.0).radius(7.0).fill(t.accent).inert())
        .on_key(move |s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| on_key(s, &ck, ev))
        .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| on_drag(s, &cd, d, tx));
    c = c.child(pad).child(label(value, T_NUM_SMALL, t.text_dim));
    if ix == iy {
        c = c.child(note(t, "X and Y name the same macro: only left-right moves it."));
    }
    c
}

#[cfg(test)]
mod tests {
    use super::command;

    #[test]
    fn the_pad_sends_a_pair_or_one_macro_and_never_leaves_the_range() {
        let (c, a) = command("ch-1", ("macro-0", 0.25), ("macro-1", 1.4));
        assert_eq!(c, "rack.macro_set_pair");
        assert_eq!((a["x_value"].as_f64(), a["y_value"].as_f64()), (Some(0.25), Some(1.0)));
        let (c, a) = command("ch-1", ("macro-0", 0.5), ("macro-0", 0.9));
        assert_eq!((c.as_str(), a["value"].as_f64()), ("rack.macro_set", Some(0.5)));
    }
}
