//! What the piano roll draws from the engine beyond the store (W4): keys outside the scale context
//! shaded and its root marked (`scale.get_state`), the track's key names on the keyboard
//! (`key_names.get`, a drum map's names), the notes of the track's other MIDI clips as ghosts, and
//! the lane under the notes showing pan, probability or release velocity (`note.list`'s fields),
//! where a drag sets the value of the notes under it: one `note.edit` at the drag's end.

use rune::shape::LineCap;
use rune::{Drag, El, Phase, Shape, Tx, canvas, el, text};
use serde_json::{Value, json};

use crate::model::*;
use crate::state::*;
use crate::theme::*;
use crate::tools::ToolKey;
use crate::tools_ui::{Lane, eid};

/// The scale context's pitch classes (`None`: no scale set, or not read yet), and its root.
pub fn scale_mask(s: &App) -> Option<([bool; 12], usize)> {
    let v = s.engine.tools()?.get(&ToolKey::Scale(s.pr_clip))?;
    if v["scale_set"] != true {
        return None;
    }
    let mut m = [false; 12];
    for pc in v["pitch_classes"].as_array()?.iter().filter_map(|x| x.as_u64()) {
        m[(pc % 12) as usize] = true;
    }
    Some((m, v["root"].as_u64().unwrap_or(0) as usize % 12))
}

/// The track's own name for a key (a drum map), if it has one.
pub fn key_name(s: &App, track: TrackId, pitch: u8) -> Option<String> {
    let v = s.engine.tools()?.get(&ToolKey::KeyNames(track))?;
    v["names"].as_array()?.iter().find(|n| n["key"].as_u64() == Some(pitch as u64)).and_then(|n| n["name"].as_str()).map(String::from)
}

/// Shade the rows outside the scale context and mark the root rows (drawn under the grid lines).
pub fn shade_scale(s: &App, t: &Theme, rows: Shape, w: f32, h: f32) -> Shape {
    let Some((mask, root)) = scale_mask(s) else { return rows };
    let mut rows = rows;
    for p in PITCH_LO..=PITCH_HI {
        let y = (PITCH_HI - p) as f32 * s.row_h() - s.pr_scroll_y;
        if y + s.row_h() < 0.0 || y > h {
            continue;
        }
        let pc = p as usize % 12;
        if !mask[pc] {
            rows = rows.fill(vec![[0.0, y], [w, y], [w, y + s.row_h()], [0.0, y + s.row_h()]], t.mute.alpha(0.07));
        } else if pc == root {
            rows = rows.line([0.0, y + s.row_h() - 1.0], [w, y + s.row_h() - 1.0], 1.0, LineCap::Butt, t.accent.alpha(0.35));
        }
    }
    rows
}

/// The notes of the open clip's track's other MIDI clips, where they fall on this clip's grid.
pub fn ghosts(s: &App, t: &Theme, rows: Shape, w: f32, h: f32) -> Shape {
    let Some(clip) = s.pr_clip.and_then(|c| s.project.clip(c)) else { return rows };
    let mut rows = rows;
    for other in s.project.clips.iter().filter(|c| c.track == clip.track && c.id != clip.id && c.is_midi()) {
        for n in other.notes() {
            let start = other.start + n.start - clip.start;
            let (x, nw) = (s.pr_tick_to_x(start as f64), (n.len as f64 * s.pr_px_per_tick()) as f32);
            let y = (PITCH_HI - n.pitch) as f32 * s.row_h() - s.pr_scroll_y;
            if x > w || x + nw < 0.0 || y + s.row_h() < 0.0 || y > h {
                continue;
            }
            rows = rows.fill(vec![[x, y + 2.0], [x + nw.max(3.0), y + 2.0], [x + nw.max(3.0), y + s.row_h() - 2.0], [x, y + s.row_h() - 2.0]], t.text.alpha(0.08));
        }
    }
    rows
}

/// A note's value in the lane as 0..1 of the lane's height.
fn lane_frac(lane: Lane, v: f64) -> f32 {
    let (_, lo, hi) = lane.field();
    (((v - lo) / (hi - lo)).clamp(0.0, 1.0)) as f32
}

fn lane_value(lane: Lane, frac: f32) -> Value {
    let (_, lo, hi) = lane.field();
    let v = lo + (hi - lo) * frac.clamp(0.0, 1.0) as f64;
    match lane {
        Lane::Probability => json!((v * 100.0).round() / 100.0),
        _ => json!(v.round() as i64),
    }
}

/// The lane under the notes for a property other than velocity.
pub fn lane(s: &App, t: &Theme, cid: ClipId, w: f32) -> El {
    let l = s.tools.lane;
    let (field, _, _) = l.field();
    let rows = s.engine.tools().and_then(|v| v.get(&ToolKey::NoteRows(cid))).and_then(|v| v["notes"].as_array().cloned());
    let mut e = el().key("pr-velocity").grow(1.0).min_w(0.0).h(VEL_H).fill(t.bg).border_sides([1.0, 0.0, 0.0, 0.0], t.line).clip_rounded(0.0)
        .role("group").label(format!("{} lane", l.name()));
    let Some(rows) = rows else {
        return e.child(text(format!("Reading the notes' {}...", l.name().to_lowercase())).font(T_SMALL).color(t.text_faint).absolute(6.0, 4.0));
    };
    let mut bars = Shape::new();
    if l == Lane::Pan {
        bars = bars.line([0.0, VEL_H / 2.0], [w, VEL_H / 2.0], 1.0, LineCap::Butt, t.grid_bar);
    }
    let drag = s.tools_lane_drag();
    for n in s.pr_notes() {
        let x = s.pr_tick_to_x(n.start as f64);
        if x > w || x + 6.0 < 0.0 {
            continue;
        }
        let row = rows.iter().find(|r| r["note"].as_str() == Some(format!("note-{}", n.id).as_str()));
        let mut v = row.and_then(|r| r[field].as_f64()).unwrap_or(if l == Lane::Probability { 1.0 } else { 0.0 });
        if let Some((ids, val)) = &drag {
            if ids.contains(&n.id) {
                v = val.as_f64().unwrap_or(v);
            }
        }
        let f = lane_frac(l, v);
        let (y0, y1) = if l == Lane::Pan { let mid = VEL_H / 2.0; let y = VEL_H - 4.0 - f * (VEL_H - 8.0); (y.min(mid), y.max(mid)) } else { (VEL_H - 4.0 - f * (VEL_H - 8.0), VEL_H) };
        let sel = s.sel_notes.contains(&n.id);
        bars = bars.fill(vec![[x, y0], [x + 5.0, y0], [x + 5.0, y1.max(y0 + 2.0)], [x, y1.max(y0 + 2.0)]], if sel { t.select } else { t.accent.alpha(0.7) });
    }
    e = e.child(canvas(bars).absolute(0.0, 0.0).size(w, VEL_H).inert());
    e.on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| lane_drag(s, d, tx, cid))
}

fn lane_drag(s: &mut App, d: &mut Drag, tx: &mut Tx, _cid: ClipId) {
    let frac = 1.0 - (d.y - 4.0) / (VEL_H - 8.0);
    let l = s.tools.lane;
    match d.phase {
        Phase::Down => {
            s.pr_active = true;
            let tick = s.pr_x_to_tick(d.x) as i64;
            let reach = (10.0 / s.pr_px_per_tick()) as i64;
            let pick = s.pr_notes().iter().filter(|n| tick >= n.start - reach && tick < n.start + n.len.max(reach)).min_by_key(|n| ((n.start - tick).abs(), !s.sel_notes.contains(&n.id))).map(|n| n.id);
            let Some(id) = pick else { return };
            let ids = if s.sel_notes.contains(&id) { s.sel_notes.clone() } else { vec![id] };
            s.tools.lane_drag = Some((ids, lane_value(l, frac)));
        }
        Phase::Move => {
            if let Some(g) = s.tools.lane_drag.as_mut() {
                g.1 = lane_value(l, frac);
                s.pr_tag = Some(format!("{} {}", l.name(), g.1));
            }
        }
        Phase::Up => {
            s.pr_tag = None;
            let Some((ids, v)) = s.tools.lane_drag.take() else { return };
            if d.cancelled() {
                return;
            }
            let Some((clip, _, _)) = s.pr_geometry() else { return };
            let edits: Result<Vec<Value>, String> = ids.iter().map(|n| eid(*n).map(|id| json!({"note": id, l.field().0: v.clone()}))).collect();
            match edits {
                Ok(edits) => {
                    let e = crate::tools::ToolEdit::new("note.edit", json!({"edits": edits})).on_clip(clip);
                    s.run(crate::command::Command::Tools(crate::tools_ui::TCmd::Ask(crate::tools::ToolAsk::Edit(e), Some("Change note property"))));
                }
                Err(e) => s.status = e,
            }
        }
    }
    tx.instant();
}

impl App {
    pub fn tools_lane_drag(&self) -> Option<(Vec<NoteId>, Value)> {
        self.tools.lane_drag.clone()
    }
}
