//! The item lists of the other four canvases (wave 4, W16; the Qt sources are
//! `editors/ItemListAutomationSource.cpp`, `noteeditor/ItemListNoteSources.cpp` and
//! `ItemListSurfaceSources.cpp`): the shown automation lane's points, the piano roll's controller
//! lane's points, the take lanes' comp segments and the XY pad's two axes. Each edit is the
//! canvas's own: `automation.move_point`, one `clip.controllers_set` for the whole lane,
//! `comp.select`, `rack.macro_set`. These four need an engine (the demo has none of the canvases).

use serde_json::json;

use crate::arrange_model::ArrOp;
use crate::command::Command;
use crate::ctl_lane::Ctl;
use crate::item_list::{col, parse_int};
use crate::model::*;
use crate::state::*;
use crate::table::{Ask, Row, Table};
use crate::w7::WKey;

fn table(key: &'static str, title: String, columns: Vec<crate::table::Column>, rows: Vec<Row>, edits: bool) -> Table {
    Table { key, title, columns, rows, multi: edits, can_insert: edits, can_remove: edits, selected: None }
}

fn tick_of(row: &str) -> Result<i64, String> {
    row.parse::<i64>().map_err(|_| "that row is no longer in the list".to_string())
}

// ---- the shown automation lane's points -----------------------------------------------------------

const NO_LANE: &str = "No automation lane shown: select a track and one of its automated parameters in the Arrangement panel";

fn percent(l: &crate::auto_lanes::Lane, v: f64) -> i64 {
    if l.max > l.min { ((v - l.min) * 100.0 / (l.max - l.min)).round() as i64 } else { 0 }
}

fn stored(v: f64) -> String {
    if v.fract().abs() < 1e-9 { format!("{v:.0}") } else { format!("{v:.4}").trim_end_matches('0').to_string() }
}

/// Position, the value as a share of the parameter's range, and the stored value (read only).
pub fn auto_table(s: &App) -> Result<Table, String> {
    let l = s.focus_lane().ok_or(NO_LANE)?;
    let rows = l.points.iter().map(|p| Row { id: p.tick.to_string(), cells: vec![bar_beat(p.tick), format!("{} %", percent(&l, p.value)), stored(p.value)] }).collect();
    Ok(table("automation", format!("Automation points of {}", l.name), vec![col("position", "Position", true, 110.0), col("value", "Value", true, 90.0), col("stored", "Stored value", false, 120.0)], rows, false))
}

pub fn auto_ask(s: &mut App, a: Ask) -> Result<(), String> {
    let l = s.focus_lane().ok_or(NO_LANE)?;
    let (track, param) = (crate::auto_lanes::ui_id(&l.owner), l.param.clone());
    let at = |row: &str| tick_of(row).and_then(|t| l.point(t).cloned().ok_or_else(|| "that point is no longer on the lane".to_string()));
    let (tick, to, value) = match a {
        Ask::Set { row, col: 0, text } => (at(&row)?.tick, parse_position(&text)?, None),
        Ask::Set { row, text, .. } => (at(&row)?.tick, at(&row)?.tick, Some(l.min + (l.max - l.min) * parse_int(&text, 0, 100, true, "a share of the range")? as f64 / 100.0)),
        // A grid step for the position, one hundredth of the range for the value (the Qt list's steps).
        Ask::Step { row, col: 0, dir } => (at(&row)?.tick, at(&row)?.tick + dir as i64 * s.snap.ticks(), None),
        Ask::Step { row, dir, .. } => {
            let p = at(&row)?;
            let pc = percent(&l, p.value) + dir as i64;
            if !(0..=100).contains(&pc) {
                return Err(format!("the value runs 0 to 100 % ({} to {})", stored(l.min), stored(l.max)));
            }
            (p.tick, p.tick, Some(l.min + (l.max - l.min) * pc as f64 / 100.0))
        }
        Ask::Insert(_) | Ask::Remove(_) => return Err("points are added and removed on the lane itself (a click adds one, Delete removes one)".into()),
        Ask::Select(_) | Ask::Close => return Ok(()),
    };
    if to < 0 {
        return Err("a point cannot sit before bar 1".into());
    }
    if to != tick && l.point(to).is_some() {
        return Err("an automation point already exists at that position".into());
    }
    if s.arr_op(ArrOp::PointMove { track, param, tick, to, value }) { Ok(()) } else { Err(s.status.trim_start_matches("Nothing was sent: ").to_string()) }
}

// ---- the piano roll's controller lane -------------------------------------------------------------

const NO_CTL: &str = "No controller lane chosen: open a MIDI clip and choose a lane in the piano roll (Notes > Controller Lane: Next)";

fn ctl_curve(s: &App) -> Result<(Ctl, crate::ctl_lane::Curve, i64), String> {
    let kind = s.tools.ctl.kind.ok_or(NO_CTL)?;
    let cstart = s.pr_geometry().ok_or(NO_CTL)?.1;
    let c = crate::ctl_lane::curve(s, kind)?;
    Ok((kind, c, cstart))
}

fn ctl_value(kind: Ctl, v: f64) -> String {
    if kind == Ctl::PitchCurve { format!("{v:.2}") } else { format!("{v:.0}") }
}

pub fn ctl_table(s: &App) -> Result<Table, String> {
    let (kind, c, cstart) = ctl_curve(s)?;
    let rows = crate::ctl_lane::base(s, &c).iter().map(|(t, v)| Row { id: t.to_string(), cells: vec![bar_beat(cstart + c.origin + t), ctl_value(kind, *v)] }).collect();
    Ok(table("controller", format!("Points of {}", kind.name()), vec![col("tick", "Position", true, 110.0), col("value", "Value", true, 100.0)], rows, true))
}

/// The value the lane has at `tick` (the engine's rule, `MidiClipControllers.cpp:63`): the nearest
/// point's outside the curve, a straight line between two points.
fn ctl_at(p: &[(i64, f64)], tick: i64, mid: f64) -> f64 {
    match p.iter().position(|x| x.0 > tick) {
        _ if p.is_empty() => mid,
        Some(0) => p[0].1,
        None => p[p.len() - 1].1,
        Some(i) => p[i - 1].1 + (p[i].1 - p[i - 1].1) * (tick - p[i - 1].0) as f64 / (p[i].0 - p[i - 1].0) as f64,
    }
}

pub fn ctl_ask(s: &mut App, a: Ask) -> Result<(), String> {
    let (kind, c, cstart) = ctl_curve(s)?;
    let mut p = crate::ctl_lane::base(s, &c);
    let ix = |p: &[(i64, f64)], row: &str| tick_of(row).and_then(|t| p.iter().position(|x| x.0 == t).ok_or_else(|| "that point is no longer on the lane".to_string()));
    let range = |v: f64| if v < c.lo || v > c.hi { Err(format!("{} runs {} to {}", kind.name(), ctl_value(kind, c.lo), ctl_value(kind, c.hi))) } else { Ok(v) };
    let free = |p: &[(i64, f64)], t: i64, but: Option<usize>| match p.iter().position(|x| x.0 == t) {
        _ if t < 0 => Err(format!("a point cannot sit before {}", bar_beat(cstart + c.origin))),
        Some(j) if Some(j) != but => Err("a controller point already exists at that position".to_string()),
        _ => Ok(t),
    };
    let grid = s.snap.ticks().max(ENGINE_TICK);
    let label = match a {
        Ask::Set { row, col, text } => {
            let i = ix(&p, &row)?;
            if col == 0 {
                p[i].0 = free(&p, parse_position(&text)? - cstart - c.origin, Some(i))?;
            } else {
                p[i].1 = range(text.trim().parse::<f64>().map_err(|_| format!("\"{}\" is not a number", text.trim()))?)?;
            }
            "Edit Controller Point"
        }
        Ask::Step { row, col, dir } => {
            let i = ix(&p, &row)?;
            if col == 0 {
                p[i].0 = free(&p, p[i].0 + dir as i64 * grid, Some(i))?;
            } else {
                p[i].1 = range(p[i].1 + dir as f64)?;
            }
            "Edit Controller Point"
        }
        Ask::Insert(after) => {
            let t = match after {
                Some(r) => p[ix(&p, &r)?].0 + grid,
                None => 0,
            };
            let v = ctl_at(&p, free(&p, t, None)?, ((c.lo + c.hi + 1.0) / 2.0).floor());
            p.push((t, if kind == Ctl::PitchCurve { v } else { v.round() }));
            "Add Controller Point"
        }
        Ask::Remove(rows) => {
            let gone: Vec<i64> = rows.iter().filter_map(|r| r.parse().ok()).collect();
            p.retain(|x| !gone.contains(&x.0));
            "Remove Controller Points"
        }
        Ask::Select(_) | Ask::Close => return Ok(()),
    };
    crate::ctl_lane::commit(s, kind, &c, p, label);
    Ok(())
}

// ---- the take lanes' comp segments ----------------------------------------------------------------

/// (begin, end, lane) of each comp segment, engine ticks, and the lanes the track has.
fn comp(s: &App) -> Result<(Vec<(i64, i64, i64)>, Vec<i64>), String> {
    let tr = s.takes_track().ok_or("No take lanes: select an audio or instrument track")?;
    let v = crate::w7_ui::got(s, WKey::Comp(tr)).ok_or_else(|| crate::w7_ui::why(s, WKey::Comp(tr)))?;
    let n = |g: &serde_json::Value, k: &str| g[k].as_i64().unwrap_or(0);
    let segs = v["composite"]["segments"].as_array().into_iter().flatten().map(|g| (n(g, "begin"), n(g, "end"), n(g, "lane"))).collect();
    Ok((segs, crate::takes_view::lanes(s)))
}

pub fn comp_table(s: &App) -> Result<Table, String> {
    let (segs, _) = comp(s)?;
    let name = s.takes_track().and_then(|t| s.project.track(t)).map_or(String::new(), |t| t.name.clone());
    let rows = segs.iter().map(|(b, e, l)| Row { id: b.to_string(), cells: vec![bar_beat(b * ENGINE_TICK), bar_beat(e * ENGINE_TICK), (l + 1).to_string()] }).collect();
    Ok(table("comp", format!("Comp segments of {name}"), vec![col("begin", "From", true, 110.0), col("end", "To", true, 110.0), col("lane", "Lane", true, 80.0)], rows, true))
}

/// The `comp.select` an edit of the list means, as the Qt list decides it: a boundary moved
/// outwards takes the span for the segment's lane, moved inwards gives it to the neighbour's;
/// Insert splits a segment, its second half on the next lane; Delete gives a segment to its
/// neighbour's lane. (begin, end, lane), engine ticks.
pub fn comp_edit(segs: &[(i64, i64, i64)], lanes: &[i64], a: &Ask, grid: i64) -> Result<Vec<(i64, i64, i64)>, String> {
    let ix = |row: &str| tick_of(row).and_then(|b| segs.iter().position(|x| x.0 == b).ok_or_else(|| "that segment is no longer in the comp".to_string()));
    let boundary = |i: usize, start: bool, value: i64| {
        let (b, e, lane) = segs[i];
        let old = if start { b } else { e };
        let grows = if start { value < old } else { value > old };
        let span = (value.min(old), value.max(old));
        match (value == old, grows, if start { i.checked_sub(1) } else { Some(i + 1).filter(|n| *n < segs.len()) }) {
            (true, _, _) => Ok(vec![]),
            (_, true, _) => Ok(vec![(span.0, span.1, lane)]),
            (_, _, Some(n)) => Ok(vec![(span.0, span.1, segs[n].2)]),
            _ => Err("the comp's own start and end move only outwards".to_string()),
        }
    };
    match a {
        Ask::Set { row, col: 2, text } => {
            let (i, top) = (ix(row)?, lanes.len() as i64);
            let lane = parse_int(text, 1, top.max(1), false, "a take lane")? - 1;
            if !lanes.contains(&lane) {
                return Err(format!("there is no take lane {}", lane + 1));
            }
            Ok(vec![(segs[i].0, segs[i].1, lane)])
        }
        Ask::Set { row, col, text } => boundary(ix(row)?, *col == 0, parse_position(text)? / ENGINE_TICK),
        Ask::Step { row, col: 2, dir } => {
            let i = ix(row)?;
            let at = lanes.iter().position(|l| *l == segs[i].2).unwrap_or(0) as i64 + *dir as i64;
            let lane = *lanes.get(usize::try_from(at).map_err(|_| "that is the first take lane".to_string())?).ok_or("that is the last take lane")?;
            Ok(vec![(segs[i].0, segs[i].1, lane)])
        }
        Ask::Step { row, col, dir } => {
            let i = ix(row)?;
            boundary(i, *col == 0, if *col == 0 { segs[i].0 } else { segs[i].1 } + *dir as i64 * grid)
        }
        Ask::Insert(after) => {
            let i = ix(after.as_deref().ok_or("choose the segment to split")?)?;
            let (b, e, lane) = segs[i];
            if e - b < 2 {
                return Err("the segment has no interior tick boundary to split at".into());
            }
            let next = lanes.iter().position(|l| *l == lane).and_then(|p| lanes.get(p + 1)).or(lanes.first()).copied().unwrap_or(lane);
            Ok(vec![(b + (e - b) / 2, e, next)])
        }
        Ask::Remove(_) if segs.len() < 2 => Err("the comp's only segment cannot go".into()),
        Ask::Remove(rows) => rows.iter().map(|r| ix(r).map(|i| (segs[i].0, segs[i].1, segs[if i > 0 { i - 1 } else { i + 1 }].2))).collect(),
        Ask::Select(_) | Ask::Close => Ok(vec![]),
    }
}

pub fn comp_ask(s: &mut App, a: Ask) -> Result<(), String> {
    let (segs, lanes) = comp(s)?;
    for (begin, end, lane) in comp_edit(&segs, &lanes, &a, (s.snap.ticks() / ENGINE_TICK).max(1))? {
        if end <= begin {
            return Err("the range is empty".into());
        }
        s.run(Command::W7(crate::w7_ui::WCmd::Comp { lane, begin, end }));
    }
    Ok(())
}

// ---- the XY pad's axes ----------------------------------------------------------------------------

/// The selected channel, and the pad's two macros as (id, name, value).
fn xy(s: &App) -> Result<(String, [(String, String, f64); 2]), String> {
    let (_, ch, _) = crate::desk_ui::selected_channel(s).ok_or("No XY pad: select a track whose channel has a rack (Devices > Rack)")?;
    let d = s.engine.desk().ok_or("The XY pad needs an engine")?;
    let args = json!({"channel": ch});
    let r = d.get("rack.get_state", &args).ok_or_else(|| d.failure("rack.get_state", &args).unwrap_or("Reading the rack...").to_string())?;
    let (ix, iy) = crate::xy_pad::axes(s, r).ok_or("The rack has no macro: add one (Devices > Rack > Add macro...) to use the XY pad")?;
    let ms = crate::xy_pad::macros(r);
    Ok((ch, [ms[ix].clone(), ms[iy].clone()]))
}

pub fn xy_table(s: &App) -> Result<Table, String> {
    let (_, axes) = xy(s)?;
    let rows = ["x", "y"].iter().zip(["X (left-right)", "Y (up-down)"]).zip(&axes).map(|((id, word), m)| Row { id: id.to_string(), cells: vec![word.to_string(), m.1.clone(), format!("{:.0} %", m.2 * 100.0)] }).collect();
    Ok(table("xy", "XY pad axes".into(), vec![col("axis", "Axis", false, 130.0), col("macro", "Macro", false, 160.0), col("value", "Value", true, 90.0)], rows, false))
}

pub fn xy_ask(s: &mut App, a: Ask) -> Result<(), String> {
    let (ch, axes) = xy(s)?;
    let axis = |row: &str| if row == "y" { &axes[1] } else { &axes[0] };
    let (m, pc) = match &a {
        Ask::Set { row, text, .. } => (axis(row), parse_int(text, 0, 100, true, "a share")?),
        Ask::Step { row, dir, .. } => (axis(row), (axis(row).2 * 100.0).round() as i64 + *dir as i64),
        Ask::Insert(_) | Ask::Remove(_) => return Err("the pad has its two axes; choose their macros on the pad".into()),
        Ask::Select(_) | Ask::Close => return Ok(()),
    };
    if !(0..=100).contains(&pc) {
        return Err("a macro runs 0 to 100 %".into());
    }
    s.run(Command::Desk(crate::desk::DeskCmd::Act { cmd: "rack.macro_set".into(), args: json!({"channel": ch, "macro": m.0, "value": pc as f64 / 100.0}), label: "XY Pad".into() }));
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn set(row: &str, col: usize, text: &str) -> Ask {
        Ask::Set { row: row.into(), col, text: text.into() }
    }

    #[test]
    fn a_comp_list_edit_is_the_comp_select_the_qt_list_sends() {
        // Bars 1-2 on lane 0, bars 3-4 on lane 1 (engine ticks: 192 a bar).
        let (segs, lanes) = (vec![(0, 384, 0), (384, 768, 1)], vec![0, 1]);
        let e = |a: Ask| comp_edit(&segs, &lanes, &a, 48);
        assert_eq!(e(set("0", 2, "2")), Ok(vec![(0, 384, 1)]), "the lane is typed as the panel numbers it");
        assert!(e(set("0", 2, "3")).unwrap_err().contains("1 to 2"));
        assert_eq!(e(set("0", 1, "4")), Ok(vec![(384, 576, 0)]), "an end moved outwards takes the span for its own lane");
        assert_eq!(e(set("0", 1, "2")), Ok(vec![(192, 384, 1)]), "moved inwards, the neighbour's lane gets it");
        assert_eq!(e(set("384", 0, "2")), Ok(vec![(192, 384, 1)]), "a start moved outwards");
        assert_eq!(e(set("0", 0, "2")), Err("the comp's own start and end move only outwards".to_string()));
        assert_eq!(e(set("0", 0, "1")), Ok(vec![]), "nothing to do");
        assert_eq!(e(Ask::Step { row: "384".into(), col: 0, dir: 1 }), Ok(vec![(384, 432, 0)]), "a grid step");
        assert_eq!(e(Ask::Step { row: "0".into(), col: 2, dir: 1 }), Ok(vec![(0, 384, 1)]));
        assert!(e(Ask::Step { row: "0".into(), col: 2, dir: -1 }).is_err());
        assert_eq!(e(Ask::Insert(Some("384".into()))), Ok(vec![(576, 768, 0)]), "the second half on the next lane, wrapping");
        assert!(e(Ask::Insert(None)).is_err());
        assert_eq!(e(Ask::Remove(vec!["0".into()])), Ok(vec![(0, 384, 1)]), "the first goes to the second's lane");
        assert_eq!(e(Ask::Remove(vec!["384".into()])), Ok(vec![(384, 768, 0)]));
        assert!(comp_edit(&segs[..1], &lanes, &Ask::Remove(vec!["0".into()]), 48).is_err());
        // The controller lane's value between two points is the straight line; outside, the nearest.
        let p = [(0, 0.0), (480, 100.0)];
        assert_eq!((ctl_at(&p, 240, 64.0), ctl_at(&p, 960, 64.0), ctl_at(&[], 0, 64.0)), (50.0, 100.0, 64.0));
    }
}
