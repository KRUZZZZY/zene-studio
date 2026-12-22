//! W2 in the arranger's lanes and ruler: markers, sections and the time range drawn on the ruler,
//! the range and a rubber band drawn on the lanes, the tools (Select's band, Draw, Knife, Range),
//! the left-edge trim grip, Ctrl+drag copies and the context menus; and, once a frame, what the UI
//! shows told to the engine link (`follow`).

use rune::{Cursor, Drag, El, Phase, Tx, el, text};

use crate::arrange_cmd::{ArrCmd, Tool};
use crate::arrange_model::{ArrOp, Range};
use crate::command::Command;
use crate::model::*;
use crate::state::*;
use crate::theme::*;

/// Once a frame: tell the engine what is shown (the selected clips, the inspected track, whether the
/// enumerations are needed), select what a recalled selection brought back. Returns the version of
/// the engine's arrangement views (`SHOWN_SEEN`: a reply that changes no store model re-runs the view).
pub fn follow(s: &mut App) -> u64 {
    let clips = s.sel.clips().to_vec();
    let track = s.focus_track();
    // W8: drawn automation lanes cycle the engine's modes and curves, so they need the enumerations too.
    let lanes = s.engine.arrange().is_some_and(|v| !v.lanes.by_lane.is_empty());
    let enums = lanes || (s.show_dock && s.dock_tab == DockTab::Arrange) || matches!(s.menu, Some(MenuId::Clip | MenuId::Track | MenuId::Range));
    s.engine.arrange_focus(&clips, track, enums);
    // W8: a committed point move is shown until the lanes are read again.
    if let (Some((_, reads)), Some(v)) = (s.arr.auto.pending.as_ref(), s.engine.arrange()) {
        if v.lanes.reads > *reads {
            s.arr.auto.pending = None;
        }
    }
    if let Some(sel) = s.engine.take_arrange_select() {
        let sel: Vec<ClipId> = sel.into_iter().filter(|id| s.project.clip(*id).is_some()).collect();
        s.status = format!("Selected {} clip(s) of the saved selection", sel.len());
        s.sel = if sel.is_empty() { Selection::None } else { Selection::Clips(sel) };
    }
    s.engine.arrange().map_or(0, |v| v.version)
}

/// The transport's metre readout: the engine's time signature (W2), the demo's 4/4. The grid itself
/// still draws four beats a bar (the UI model has no metre: a known limit, see the README).
pub fn metre(s: &App) -> String {
    s.engine.arrange().and_then(|v| v.sig).map_or("4/4".into(), |(n, d)| format!("{n}/{d}"))
}

/// Markers (flags with names), sections (a band at the ruler's foot) and the time range.
pub fn ruler_marks(s: &App, t: &Theme) -> Vec<El> {
    let mut out = Vec::new();
    let w = s.lanes_width();
    if let Some(r) = &s.arr.range {
        let (a, b) = (s.tick_to_x(r.start as f64), s.tick_to_x(r.end as f64));
        let name = format!("Range {} to {}", bar_beat(r.start), bar_beat(r.end));
        out.push(el().key("range-band").absolute(a, RULER_H - 5.0).size((b - a).max(2.0), 5.0).fill(t.select.alpha(0.7)).label(name.clone()).help(name).inert());
    }
    let Some(v) = s.engine.arrange() else { return out };
    for x in &v.sections {
        let (a, b) = (s.tick_to_x(x.start as f64), s.tick_to_x(x.end as f64));
        if b < 0.0 || a > w {
            continue;
        }
        let name = format!("Section {}, {} to {}", x.name, bar_beat(x.start), bar_beat(x.end));
        out.push(el().key(format!("section-{}", x.id)).absolute(a, RULER_H - 9.0).size((b - a).max(2.0), 4.0).fill(t.text_faint.alpha(0.45)).label(name.clone()).help(name).inert());
    }
    for m in &v.markers {
        let x = s.tick_to_x(m.tick as f64);
        if x < -40.0 || x > w {
            continue;
        }
        let name = format!("Marker {} at {}", if m.name.is_empty() { "(unnamed)" } else { &m.name }, bar_beat(m.tick));
        out.push(el().key(format!("marker-{}", m.id)).absolute(x, LOOP_H).size(2.0, RULER_H - LOOP_H).fill(t.solo).label(name.clone()).help(name).inert());
        out.push(text(m.name.clone()).font(T_SMALL).color(t.solo).absolute(x + 3.0, LOOP_H).inert());
    }
    out
}

/// The time range and a rubber band, over the lanes.
pub fn lane_marks(s: &App, t: &Theme, h: f32) -> Vec<El> {
    let mut out = Vec::new();
    if let Some(r) = &s.arr.range {
        let (a, b) = (s.tick_to_x(r.start as f64), s.tick_to_x(r.end as f64));
        let th = s.track_height();
        if r.tracks.is_empty() {
            out.push(el().key("range-lanes").absolute(a, 0.0).size((b - a).max(1.0), h).fill(t.select.alpha(0.12)).border(1.0, t.select.alpha(0.6)).inert());
        } else {
            for tr in &r.tracks {
                if let Some(i) = s.project.lane_index(*tr) {
                    out.push(el().absolute(a, i as f32 * th - s.scroll_y).size((b - a).max(1.0), th).fill(t.select.alpha(0.14)).border(1.0, t.select.alpha(0.6)).inert());
                }
            }
        }
    }
    if let Some([x0, y0, x1, y1]) = s.arr.band {
        out.push(el().key("rubber-band").absolute(x0.min(x1), y0.min(y1)).size((x1 - x0).abs(), (y1 - y0).abs()).fill(t.accent.alpha(0.12)).border(1.0, t.accent).border_dash(4.0, 3.0).inert());
    }
    out
}

/// The clips a band in lane points touches.
fn band_clips(s: &App, b: [f32; 4]) -> Vec<ClipId> {
    let th = s.track_height();
    let (x0, x1, y0, y1) = (b[0].min(b[2]), b[0].max(b[2]), b[1].min(b[3]), b[1].max(b[3]));
    s.project.clips.iter().filter(|c| {
        let Some(i) = s.project.lane_index(c.track) else { return false };
        let (cy0, cy1) = (i as f32 * th - s.scroll_y, (i + 1) as f32 * th - s.scroll_y);
        let (cx0, cx1) = (s.tick_to_x(c.start as f64), s.tick_to_x(c.end() as f64));
        cx1 >= x0 && cx0 <= x1 && cy1 >= y0 && cy0 <= y1
    }).map(|c| c.id).collect()
}

fn lane_tracks(s: &App, y0: f32, y1: f32) -> Vec<TrackId> {
    let th = s.track_height();
    let (a, b) = (((y0.min(y1) + s.scroll_y) / th).floor().max(0.0) as usize, ((y0.max(y1) + s.scroll_y) / th).floor().max(0.0) as usize);
    (a..=b).filter_map(|i| s.project.lane_at(i).map(|t| t.id)).collect()
}

/// A drag on an empty part of the lanes (left button). True when the tool took it.
pub fn lane_drag(s: &mut App, d: &mut Drag, tx: &mut Tx) -> bool {
    let tool = s.arr.tool;
    match (tool, d.phase) {
        (Tool::Draw, Phase::Down) => {
            let lane = ((d.y + s.scroll_y) / s.track_height()).floor().max(0.0) as usize;
            if let Some(tr) = s.project.lane_at(lane).filter(|t| t.kind == TrackKind::Instrument).map(|t| t.id) {
                let tick = snap_floor(s.x_to_tick(d.x).max(0.0) as i64, BAR);
                s.run(Command::NewMidiClip { track: tr, tick });
            } else {
                s.status = "The Draw tool makes MIDI clips on instrument lanes".into();
            }
            true
        }
        (Tool::Range, _) | (Tool::Select, Phase::Move | Phase::Up) if s.arr.band.is_some() || tool == Tool::Range => {
            if d.phase == Phase::Down {
                s.arr.band = Some([d.x, d.y, d.x, d.y]);
            } else if let Some(b) = s.arr.band.as_mut() {
                b[2] = d.x;
                b[3] = d.y;
            }
            let Some(b) = s.arr.band else { return true };
            if tool == Tool::Range {
                let g = s.grid(tx.mods().alt).max(1);
                let (a, z) = (snap_to(s.x_to_tick(b[0].min(b[2])).max(0.0) as i64, g), snap_to(s.x_to_tick(b[0].max(b[2])).max(0.0) as i64, g));
                if z > a {
                    s.arr.range = Some(Range { start: a, end: z, tracks: lane_tracks(s, b[1], b[3]) });
                }
            } else {
                let ids = band_clips(s, b);
                s.sel = if ids.is_empty() { Selection::None } else { Selection::Clips(ids) };
            }
            if d.phase == Phase::Up {
                s.arr.band = None;
                if tool == Tool::Select {
                    s.status = format!("{} clip(s) selected by the band", s.sel.clips().len());
                }
            }
            tx.instant();
            true
        }
        (Tool::Select, Phase::Down) => {
            // A band starts; the lane's own press (select its track, a double-click's clip) runs too.
            s.arr.band = Some([d.x, d.y, d.x, d.y]);
            false
        }
        _ => false,
    }
}

/// A press on a clip with the Knife tool: split it there (snapped). True when it did.
pub fn knife(s: &mut App, id: ClipId, x_in_clip: f32, tx: &Tx) -> bool {
    if s.arr.tool != Tool::Knife {
        return false;
    }
    let Some(c) = s.project.clip(id).cloned() else { return true };
    let at = snap_to(c.start + (x_in_clip as f64 / s.px_per_tick()) as i64, s.grid(tx.mods().alt).max(1));
    if at <= c.start || at >= c.end() {
        s.status = "The knife cuts inside a clip, away from its edges".into();
        return true;
    }
    let local = s.project.fresh_id();
    match s.engine.intent(&s.project, &crate::engine::Intent::Split { parts: vec![(id, local)], at }) {
        Some(Ok(())) => {
            s.record_engine_step("Split clip");
            s.status = format!("Split at {}", bar_beat(at));
        }
        Some(Err(e)) => s.status = format!("Nothing was split: {e}"),
        None => s.status = crate::arrange_model::NO_ENGINE.into(),
    }
    true
}

/// The end of a Ctrl+drag: the clips stay where they were and copies land where they were dragged
/// (the engine's `clip.duplicate`, which copies onto the clip's own track).
pub fn finish_copy_drag(s: &mut App) {
    let Some((origin, _)) = s.gesture.clone() else { return };
    let ids = s.sel.clips().to_vec();
    let mut parts = Vec::new();
    let mut moved_lane = false;
    for id in &ids {
        let (Some(o), Some(n)) = (origin.clip(*id), s.project.clip(*id)) else { continue };
        moved_lane |= o.track != n.track;
        if o.start != n.start || o.track != n.track {
            parts.push((*id, n.start));
        }
    }
    s.cancel_gesture();
    if parts.is_empty() {
        return;
    }
    let parts: Vec<(ClipId, u32, i64)> = parts.into_iter().map(|(id, at)| (id, s.project.fresh_id(), at)).collect();
    let made: Vec<ClipId> = parts.iter().map(|p| p.1).collect();
    match s.engine.intent(&s.project, &crate::engine::Intent::Duplicate { parts }) {
        Some(Ok(())) => {
            s.record_engine_step("Copy clips");
            s.sel = Selection::Clips(made);
            s.status = if moved_lane { "Copied; the engine copies a clip onto its own track, so the copies are on the originals' tracks".into() } else { "Copied the clips where they were dropped".into() };
        }
        Some(Err(e)) => s.status = format!("Nothing was copied: {e}"),
        None => s.status = crate::arrange_model::NO_ENGINE.into(),
    }
}

/// The left-edge grip: a drag moves the clip's start (the end stays), committed once as
/// `clip.trim` at the drag's end.
pub fn start_grip(s: &App, t: &Theme, id: ClipId, h: f32) -> El {
    let selected = s.sel.has_clip(id);
    el().key(format!("clip-start-{id}")).absolute(0.0, 0.0).size(7.0, h).cursor(Cursor::ResizeColumn).hit()
        .child(el().absolute(2.0, h / 2.0 - 7.0).size(2.0, 14.0).radius(1.0).fill(if selected { t.select } else { rune::Color::TRANSPARENT }))
        .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| {
            match d.phase {
                Phase::Down => {
                    if !s.sel.has_clip(id) {
                        s.select_clip(id, false);
                    }
                    s.begin_gesture("Trim clip");
                }
                Phase::Move => {
                    let Some(o) = s.gesture.as_ref().and_then(|g| g.0.clip(id)).cloned() else { return };
                    let g = s.grid(tx.mods().alt).max(1);
                    let start = snap_to(o.start + (d.dx as f64 / s.px_per_tick()) as i64, g).clamp(0, o.end() - g.min(o.len - 1).max(1));
                    if let Some(c) = s.project.clip_mut(id) {
                        c.start = start;
                        c.len = o.end() - start;
                    }
                }
                Phase::Up => {
                    let start = s.project.clip(id).map(|c| c.start);
                    let changed = s.gesture.as_ref().and_then(|g| g.0.clip(id)).map(|o| o.start) != start;
                    s.cancel_gesture();
                    if let (Some(start), true, false) = (start, changed, d.cancelled()) {
                        s.run(Command::Arr(ArrCmd::Op(ArrOp::Trim { clip: id, start, end: None })));
                    }
                }
            }
            tx.instant();
        })
}
