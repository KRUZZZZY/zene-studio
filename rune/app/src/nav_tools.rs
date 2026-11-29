//! W8: the arranger's remaining tools and views, as the Qt arranger offers them
//! (`arrangement.set_tool`'s audition, zoom and smart; the engine's own tool needs its window, so
//! the tool is Rune's): Audition plays from the pressed point while held, the pressed track alone
//! (`transport.audition_start` / `_stop`, not an edit); Zoom makes a dragged span fill the width (a
//! click zooms in at the pointer, Alt out); Smart draws a range over empty lanes and over a clip's
//! upper half, and moves a clip by its lower half. Also the navigator strip (the whole song in
//! miniature with the part on screen outlined: a click or drag scrolls there), transient marks on
//! audio clips while the engine's `show_transients` mode is on (`clip.transients`), exact track
//! heights for Fit Tracks, and the range's bounce (`range.bounce`) and render.

use rune::{Drag, El, Phase, Tx, el};

use crate::arrange_cmd::Tool;
use crate::arrange_model::{ArrOp, Range};
use crate::model::*;
use crate::state::*;
use crate::theme::*;

pub const NAV_H: f32 = 22.0;

fn lane_track(s: &App, y: f32) -> Option<TrackId> {
    let row = ((y + s.scroll_y) / s.track_height()).floor().max(0.0) as usize;
    s.project.lane_at(row).map(|t| t.id)
}

/// A press on the lanes with the Audition, Zoom or Smart tool (lanes coordinates). True when taken.
pub fn lane_drag(s: &mut App, d: &mut Drag, tx: &mut Tx) -> bool {
    match s.arr.tool {
        Tool::Audition => {
            audition(s, lane_track(s, d.y), d.x, d.phase);
            true
        }
        Tool::Zoom => {
            zoom(s, d, tx);
            true
        }
        Tool::Smart => {
            // Empty lanes: the Range tool's drag.
            s.arr.tool = Tool::Range;
            let r = crate::arrange_lane::lane_drag(s, d, tx);
            s.arr.tool = Tool::Smart;
            r
        }
        _ => false,
    }
}

fn audition(s: &mut App, track: Option<TrackId>, x: f32, phase: Phase) {
    match (phase, track) {
        (Phase::Down, Some(t)) => {
            let at = s.x_to_tick(x).max(0.0) as i64;
            match s.engine.audition(Some((t, at))) {
                Ok(()) => s.status = format!("Auditioning from {} on its track alone (the engine's audio device; nothing is heard on a silent one)", bar_beat(at)),
                Err(e) => s.status = format!("Audition not started: {e}"),
            }
        }
        (Phase::Up, _) => {
            let _ = s.engine.audition(None);
        }
        _ => {}
    }
}

fn zoom(s: &mut App, d: &mut Drag, tx: &mut Tx) {
    match d.phase {
        Phase::Down => s.arr.band = Some([d.x, d.y, d.x, d.y]),
        Phase::Move => {
            if let Some(b) = s.arr.band.as_mut() {
                b[2] = d.x;
                b[3] = d.y;
            }
        }
        Phase::Up => {
            let b = s.arr.band.take().unwrap_or([d.x, d.y, d.x, d.y]);
            if d.cancelled() {
                return;
            }
            if (b[2] - b[0]).abs() < 4.0 {
                let f = if tx.mods().alt { 0.5 } else { 2.0 };
                s.zoom_about(f, d.x);
                s.status = format!("Zoom {} at the pointer", if f > 1.0 { "in" } else { "out" });
            } else {
                let (a, z) = (s.x_to_tick(b[0].min(b[2])).max(0.0) as i64, s.x_to_tick(b[0].max(b[2])).max(0.0) as i64);
                s.zoom_to(a, z);
            }
        }
    }
    tx.instant();
}

/// A press on a clip with the Audition or Smart tool (clip coordinates). True when taken.
pub fn clip_drag(s: &mut App, id: ClipId, h: f32, d: &mut Drag, tx: &mut Tx) -> bool {
    let Some(c) = s.project.clip(id).cloned() else { return false };
    match s.arr.tool {
        Tool::Audition => {
            let x = s.tick_to_x(c.start as f64) + d.x;
            audition(s, Some(c.track), x, d.phase);
            true
        }
        Tool::Smart if d.phase == Phase::Down && d.y < h / 2.0 || s.arr.band.is_some() && s.arr.tool == Tool::Smart => {
            // The clip's upper half draws a range over its track.
            let x = s.tick_to_x(c.start as f64) + d.x;
            let g = s.grid(tx.mods().alt).max(1);
            let at = snap_to(s.x_to_tick(x).max(0.0) as i64, g);
            match d.phase {
                Phase::Down => s.arr.band = Some([x, 0.0, x, 0.0]),
                _ => {
                    let a = s.arr.band.map_or(x, |b| b[0]);
                    let st = snap_to(s.x_to_tick(a).max(0.0) as i64, g);
                    if at != st {
                        s.arr.range = Some(Range { start: st.min(at), end: st.max(at), tracks: vec![c.track] });
                    }
                    if d.phase == Phase::Up {
                        s.arr.band = None;
                    }
                }
            }
            tx.instant();
            true
        }
        _ => false,
    }
}

/// The navigator strip: every lane's clips in miniature, the part on screen outlined.
pub fn navigator(s: &App, t: &Theme) -> Option<El> {
    if !s.arr.navigator {
        return None;
    }
    let w = s.lanes_width();
    let total = (s.project.length + 4 * BAR).max(BAR) as f32;
    let lanes: Vec<TrackId> = s.project.lanes().map(|x| x.id).collect();
    let n = lanes.len().max(1) as f32;
    let mut sh = rune::Shape::new();
    for c in &s.project.clips {
        let Some(i) = lanes.iter().position(|x| *x == c.track) else { continue };
        let (x0, x1) = (c.start as f32 / total * w, c.end() as f32 / total * w);
        let y = 2.0 + (NAV_H - 4.0) * i as f32 / n;
        let hh = ((NAV_H - 4.0) / n).max(1.0);
        sh = sh.fill(vec![[x0, y], [x1.max(x0 + 1.0), y], [x1.max(x0 + 1.0), y + hh], [x0, y + hh]], t.track(s.project.track(c.track).map_or(0, |x| x.color)).alpha(0.8));
    }
    let span = (w as f64 / s.px_per_tick()) as f32;
    let (vx, vw) = (s.scroll as f32 / total * w, (span / total * w).min(w));
    let name = format!("Navigator: the whole song; the view shows {} to {}", bar_beat(s.scroll as i64), bar_beat((s.scroll as f32 + span) as i64));
    Some(el().key("navigator").w_full().h(NAV_H).fill(t.bar).border_sides([0.0, 0.0, 1.0, 0.0], t.line).role("slider").label(name).focusable(true)
        .range_value(s.scroll, 0.0, total as f64)
        .child(rune::canvas(sh).absolute(0.0, 0.0).size(w, NAV_H).inert())
        .child(el().absolute(vx, 0.0).size(vw.max(6.0), NAV_H).border(1.5, t.accent).inert())
        .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| {
            let span = s.lanes_width() as f64 / s.px_per_tick();
            let at = d.x.max(0.0) as f64 / s.lanes_width() as f64 * total as f64;
            s.set_scroll(at - span / 2.0);
            tx.instant();
        })
        .on_key(|s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| {
            let step = s.lanes_width() as f64 / s.px_per_tick() / 2.0;
            match ev.key {
                rune::Key::Left => s.set_scroll(s.scroll - step),
                rune::Key::Right => s.set_scroll(s.scroll + step),
                _ => return false,
            }
            true
        }))
}

/// Transient marks over an audio clip `w` points wide, from the engine (shown while its mode is on).
pub fn transients(s: &App, t: &Theme, c: &Clip, w: f32, h: f32) -> Option<El> {
    let v = s.engine.arrange()?;
    if v.modes["show_transients"] != true {
        return None;
    }
    let ticks = v.transients.get(&format!("clip-{}", c.id))?;
    let mut sh = rune::Shape::new();
    for tk in ticks {
        let x = (*tk as f64 * s.px_per_tick()) as f32;
        if (0.0..=w).contains(&x) {
            sh = sh.line([x, 0.0], [x, h], 1.0, rune::shape::LineCap::Butt, t.select.alpha(0.8));
        }
    }
    Some(rune::canvas(sh).absolute(0.0, 0.0).size(w, h).inert().label(format!("{} transients", ticks.len())))
}

impl App {
    pub fn zoom_to(&mut self, a: i64, z: i64) {
        if z > a {
            self.ppb = (self.lanes_width() / ((z - a) as f32 / TPB as f32)).clamp(2.5, 160.0);
            self.set_scroll(a as f64);
            self.status = format!("Zoomed to {} - {}", bar_beat(a), bar_beat(z));
        }
    }
    /// Fit Tracks: the height that shows every lane (clamped 32..256, as the engine's `fit_tracks`).
    pub fn fit_tracks_exact(&mut self) {
        let n = self.project.lanes().count().max(1) as f32;
        let h = (self.lanes_rect[3] / n).floor().clamp(32.0, 256.0);
        self.density = Density::Fit(h as u16);
        self.set_scroll_y(0.0);
        self.status = format!("Track height {h} points: every track fits");
    }
    /// The range bounced to a new audio track (one undo step), or rendered through the export question.
    pub fn range_out(&mut self, render: bool) {
        let Some(r) = self.arr.range.clone() else { return self.status = "Set a range first (Range tool, or Range > Range from Loop)".into() };
        if render {
            // The export question renders whole bars: the range's bars, rounded outward.
            let (a, z) = (r.start / BAR + 1, (r.end + BAR - 1) / BAR);
            self.run(crate::command::Command::Export(crate::export::ExportCmd::Open));
            self.run(crate::command::Command::Export(crate::export::ExportCmd::Range(crate::export::RangeChoice::Bars)));
            self.run(crate::command::Command::Export(crate::export::ExportCmd::Bars(a.to_string(), z.max(a).to_string())));
            return;
        }
        let tracks: Vec<(&'static str, TrackId)> = r.tracks.iter().take(crate::arrange_extra::SET_KEYS.len()).enumerate().map(|(i, t)| (crate::arrange_extra::SET_KEYS[i], *t)).collect();
        let mut args = serde_json::json!({"start": r.start / 10, "end": r.end / 10});
        for (k, t) in &tracks {
            args[*k] = serde_json::json!(t);
        }
        if self.arr_op(ArrOp::Raw { cmd: "range.set", args, tracks, clips: vec![], label: "", edit: false, scopes: vec![] }) {
            self.arr_op(ArrOp::Raw { cmd: "range.bounce", args: serde_json::json!({"mute_sources": true}), tracks: vec![], clips: vec![], label: "Bounce Range", edit: true, scopes: vec![zene_link::store::Scope::Tracks, zene_link::store::Scope::Mixer] });
        }
    }
}
