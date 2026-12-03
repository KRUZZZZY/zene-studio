//! W2's dock panel, "Arrangement": the selected clip's edits (fades and their shapes, transpose,
//! slip, loop, lock, polarity), the selected track's look and folder, markers, sections, memory
//! locations and saved selections, the tempo map and time signature, the inspected track's
//! automation (lanes, points, curves, shapes, modes) and the arranger's modes and tool. Every
//! value is the engine's (`arrange_model::ArrangeView`); typed values are checked before sending
//! and a refusal keeps the text and says why.

use rune::{El, col, row};

use crate::arrange_cmd::{ArrCmd, Tool};
use crate::arrange_model::*;
use crate::command::Command;
use crate::model::*;
use crate::state::*;
use crate::theme::*;
use crate::ui::{button, entry, label, on_cmd, section, toggle};

fn column(t: &Theme, key: &str, title: &str, w: f32) -> El {
    col().key(key.to_string()).w(w).h_full().min_h(0.0).padding(10.0).gap(5.0).fill(t.panel).scroll(rune::ScrollSpec { stick_bottom: false }).child(section(t, title))
}

fn btn(t: &Theme, key: String, name: String, c: Command) -> El {
    on_cmd(button(t).key(key).label(name.clone()).help(name.clone()).child(label(name, T_SMALL, t.text)), c)
}

fn op(o: ArrOp) -> Command {
    Command::Arr(ArrCmd::Op(o))
}

fn chip(t: &Theme, key: String, name: &str, on: bool, c: Command) -> El {
    on_cmd(toggle(t, on, t.accent).key(key).label(name.to_string()).child(label(name.to_string(), T_SMALL, if on { t.on_accent } else { t.text })), c)
}

fn line(t: &Theme, text: String) -> El {
    label(text, T_SMALL, t.text_dim).wrap()
}

/// The words beside the dock's tabs.
pub fn side_text(s: &App) -> String {
    match s.engine.arrange() {
        None => NO_ENGINE.into(),
        Some(v) => format!(
            "{} markers, {} sections, {} locations; tool {}; {}",
            v.markers.len(),
            v.sections.len(),
            v.locations.len(),
            s.arr.tool.name(),
            s.arr.range.as_ref().map_or("no range".to_string(), |r| format!("range {} to {}", bar_beat(r.start), bar_beat(r.end)))
        ),
    }
}

pub fn view(s: &App, t: &Theme) -> El {
    let body = row().key("arrange-panel").role("region").label("Arrangement").grow(1.0).min_h(0.0).w_full().gap(1.0).fill(t.line).scroll_x();
    // W13: the view chooser, and the chosen W13 view in place of the panel's columns.
    let body = if s.engine.arrange().is_some() { body.child(crate::arr13::chooser(s, t)) } else { body };
    if let Some(e) = crate::arr13::view(s, t) {
        return body.child(e);
    }
    let Some(v) = s.engine.arrange() else {
        return body.child(col().grow(1.0).h_full().padding(14.0).fill(t.panel).child(label(NO_ENGINE, T_BODY, t.text_dim).wrap()));
    };
    body.child(clip_column(s, v, t)).child(track_column(s, v, t)).child(marks_column(s, v, t)).child(tempo_column(s, v, t)).child(auto_column(s, v, t)).child(modes_column(s, v, t)).child(crate::arrange_extra::column(s, v, t))
}

/// The panel's typed entries: what they parse to, or why not (the text is kept).
fn beats(text: &str) -> Result<i64, String> {
    let b: f64 = text.trim().parse().map_err(|_| format!("\"{text}\" is not a number of beats"))?;
    if !(0.0..=1024.0).contains(&b) {
        return Err(format!("{b} beats is outside 0..1024"));
    }
    Ok((b * TPB as f64).round() as i64)
}

fn on_clip(s: &mut App, f: impl Fn(ClipId, i64) -> ArrOp, text: &str, parse: fn(&str) -> Result<i64, String>) -> bool {
    let Some(c) = s.sel.clips().first().copied() else {
        s.status = "Select a clip first".into();
        return false;
    };
    match parse(text) {
        Ok(v) => s.arr_op(f(c, v)),
        Err(e) => {
            s.status = e;
            false
        }
    }
}

fn submit_fade_in(s: &mut App, text: String) -> bool {
    let shape = s.arr.shape.clone();
    on_clip(s, |c, v| ArrOp::Fade { clip: c, fade_in: Some(v), fade_out: None, in_shape: shape.clone(), out_shape: None }, &text, beats)
}
fn submit_fade_out(s: &mut App, text: String) -> bool {
    let shape = s.arr.shape.clone();
    on_clip(s, |c, v| ArrOp::Fade { clip: c, fade_in: None, fade_out: Some(v), in_shape: None, out_shape: shape.clone() }, &text, beats)
}
fn submit_slip(s: &mut App, text: String) -> bool {
    on_clip(s, |c, v| ArrOp::Slip { clip: c, offset: v }, &text, |x| {
        let b: f64 = x.trim().parse().map_err(|_| format!("\"{x}\" is not a number of beats (negative slips the other way)"))?;
        Ok((b * TPB as f64).round() as i64)
    })
}
fn submit_loop(s: &mut App, text: String) -> bool {
    on_clip(s, |c, v| ArrOp::Loop { clip: c, length: v }, &text, beats)
}
fn submit_icon(s: &mut App, text: String) -> bool {
    match s.focus_track() {
        Some(t) => s.arr_op(ArrOp::Icon { track: t, icon: text.trim().to_string() }),
        None => {
            s.status = "Select a track first".into();
            false
        }
    }
}
fn submit_name(_s: &mut App, _text: String) -> bool {
    true
}
fn submit_sig(s: &mut App, text: String) -> bool {
    match parse_sig(&text) {
        Ok((n, d)) => s.arr_op(ArrOp::TimeSig { num: n, den: d }),
        Err(e) => {
            s.status = e;
            false
        }
    }
}

/// "3/4" (numerator 1..32, denominator a power of two up to 32).
pub fn parse_sig(text: &str) -> Result<(i64, i64), String> {
    let (n, d) = text.trim().split_once('/').ok_or(format!("\"{text}\" is not a time signature like 3/4"))?;
    let (n, d): (i64, i64) = (n.trim().parse().map_err(|_| format!("\"{n}\" is not a number"))?, d.trim().parse().map_err(|_| format!("\"{d}\" is not a number"))?);
    if !(1..=32).contains(&n) || ![1, 2, 4, 8, 16, 32].contains(&d) {
        return Err(format!("{n}/{d} is not a time signature the engine takes (1..32 over 1, 2, 4, 8, 16 or 32)"));
    }
    Ok((n, d))
}

/// "140", "3/4" or "140 3/4": a tempo-map event at the play head.
fn submit_tempo(s: &mut App, text: String) -> bool {
    let (mut bpm, mut sig) = (None, None);
    for part in text.split_whitespace() {
        if part.contains('/') {
            match parse_sig(part) {
                Ok(x) => sig = Some(x),
                Err(e) => return s.say(e),
            }
        } else {
            match part.parse::<i64>() {
                Ok(b) if (10..=999).contains(&b) => bpm = Some(b),
                _ => return s.say(format!("\"{part}\" is not a whole tempo in 10..999 bpm (the engine takes whole bpm)")),
            }
        }
    }
    if bpm.is_none() && sig.is_none() {
        return s.say("Type a tempo (140), a time signature (3/4) or both".into());
    }
    let here = s.position();
    s.arr_op(ArrOp::TempoAdd { tick: here, bpm, sig })
}

/// "bar.beat value": an automation point on the shown parameter.
fn submit_point(s: &mut App, text: String) -> bool {
    let (Some(track), Some(param)) = (s.focus_track(), s.arr.param.clone()) else {
        return s.say("Select a track and one of its parameters first".into());
    };
    let Some((pos, val)) = text.trim().split_once(' ') else { return s.say("Type a position and a value, like 2.1 50".into()) };
    let tick = match parse_position(pos) {
        Ok(t) => t,
        Err(e) => return s.say(e),
    };
    let range = s.engine.arrange().and_then(|v| v.automation.as_ref()).and_then(|a| a.1.iter().find(|p| p.id == param).map(|p| (p.min, p.max)));
    match (val.trim().parse::<f64>(), range) {
        (Ok(x), Some((lo, hi))) if x < lo || x > hi => s.say(format!("{x} is outside this parameter's range {lo}..{hi}")),
        (Ok(x), _) => s.arr_op(ArrOp::PointAdd { track, param, tick, value: x }),
        _ => s.say(format!("\"{val}\" is not a number")),
    }
}

impl App {
    fn say(&mut self, e: String) -> bool {
        self.status = e;
        false
    }
}

fn clip_column(s: &App, v: &ArrangeView, t: &Theme) -> El {
    let mut c = column(t, "arr-clip", "Clip", 250.0);
    let Some(clip) = s.sel.clips().first().and_then(|id| s.project.clip(*id)) else {
        return c.child(line(t, "Select a clip: its fades, transpose, slip, loop, lock and polarity show here; the Clip menu (or a right-click) has every clip command".into()));
    };
    let Some(f) = v.clips.get(&format!("clip-{}", clip.id)) else {
        return c.child(line(t, format!("{}: reading its state from the engine ...", clip.name)));
    };
    c = c.child(line(t, format!("{} ({}), offset {} beats", if clip.name.is_empty() { "untitled" } else { &clip.name }, f.kind, f.offset as f64 / TPB as f64)))
        .child(line(t, format!("Fade in {} beats ({}), fade out {} beats ({})", f.fade_in as f64 / TPB as f64, f.fade_in_shape, f.fade_out as f64 / TPB as f64, f.fade_out_shape)))
        .child(row().gap(4.0).child(label("In", T_SMALL, t.text_dim)).child(entry(t, "arr-fade-in", "Fade in, beats", 60.0, &s.arr.fade_in_edit, |s| &mut s.arr.fade_in_edit, submit_fade_in))
            .child(label("Out", T_SMALL, t.text_dim)).child(entry(t, "arr-fade-out", "Fade out, beats", 60.0, &s.arr.fade_out_edit, |s| &mut s.arr.fade_out_edit, submit_fade_out)));
    let mut shapes = row().gap(3.0).flex_wrap().role("radiogroup").label("Fade shape");
    for sh in &v.enums.fade_shapes {
        shapes = shapes.child(chip(t, format!("chip-fade-{sh}"), sh, s.arr.shape.as_deref() == Some(sh.as_str()), Command::Arr(ArrCmd::FadeShape(Some(sh.clone())))));
    }
    if v.enums.fade_shapes.is_empty() {
        shapes = shapes.child(line(t, "Fade shapes: open this panel again once the engine's schema is read".into()));
    }
    let lock = match f.locked { Some(true) => "locked", Some(false) => "unlocked", None => "lock state not reported by the engine" };
    c.child(shapes)
        .child(row().gap(4.0).child(btn(t, "arr-tr-down".into(), "Transpose -1".into(), Command::Arr(ArrCmd::Transpose(-1)))).child(label(format!("{:+} st", f.transpose), T_NUM, t.text)).child(btn(t, "arr-tr-up".into(), "Transpose +1".into(), Command::Arr(ArrCmd::Transpose(1)))))
        .child(row().gap(4.0).child(label("Slip", T_SMALL, t.text_dim)).child(entry(t, "arr-slip", "Slip, beats", 60.0, &s.arr.slip_edit, |s| &mut s.arr.slip_edit, submit_slip))
            .child(label("Loop", T_SMALL, t.text_dim)).child(entry(t, "arr-loop", "Loop length, beats (0 stops)", 60.0, &s.arr.loop_edit, |s| &mut s.arr.loop_edit, submit_loop)))
        .child(row().gap(4.0).child(btn(t, "arr-lock".into(), "Lock / Unlock".into(), Command::Arr(ArrCmd::ToggleLock))).child(btn(t, "arr-polarity".into(), if f.inverted { "Polarity: inverted".into() } else { "Polarity: normal".into() }, Command::Arr(ArrCmd::Polarity))))
        .child(line(t, format!("Lock: {lock}{}", f.looped.map_or(String::new(), |l| format!("; loops {} beats (as set here)", l as f64 / TPB as f64)))))
}

fn track_column(s: &App, v: &ArrangeView, t: &Theme) -> El {
    let mut c = column(t, "arr-track", "Track", 220.0);
    let Some(tr) = s.focus_track().and_then(|id| s.project.track(id)) else {
        return c.child(line(t, "Select a track: its colour, icon, lock and folder show here; the Track menu has the rest".into()));
    };
    let mut sw = row().gap(3.0).role("radiogroup").label("Track colour");
    for (i, hex) in TRACK_HEX.iter().enumerate() {
        let name = TRACK_COLOR_NAMES[i];
        sw = sw.child(on_cmd(toggle(t, tr.color == i, t.track(i)).key(format!("color-{i}")).w(22.0).label(format!("Colour {name}")).help(name).fill(t.track(i)), op(ArrOp::Color { track: tr.id, color: hex.to_string() })));
    }
    let key = format!("trk-{}", tr.id);
    let lock = match v.locked_tracks.get(&key) { Some(true) => "locked (as set here)", Some(false) => "unlocked (as set here)", None => "lock state not reported by the engine" };
    c = c.child(label(tr.name.clone(), T_STRONG, t.text)).child(sw)
        .child(row().gap(4.0).child(label("Icon", T_SMALL, t.text_dim)).child(entry(t, "arr-icon", "Track icon name", 110.0, &s.arr.icon_edit, |s| &mut s.arr.icon_edit, submit_icon)))
        .child(line(t, format!("Lock: {lock}")))
        .child(row().gap(4.0).child(btn(t, "arr-hide".into(), "Hide".into(), Command::Arr(ArrCmd::HideTrack))).child(btn(t, "arr-show-all".into(), "Show all".into(), Command::Arr(ArrCmd::ShowAll))));
    if let Some(collapsed) = v.folders.get(&key) {
        c = c.child(line(t, format!("Folder, {}", if *collapsed { "collapsed" } else { "expanded" }))).child(btn(t, "arr-collapse".into(), if *collapsed { "Expand".into() } else { "Collapse".into() }, Command::Arr(ArrCmd::Collapse)));
    }
    c
}

fn marks_column(s: &App, v: &ArrangeView, t: &Theme) -> El {
    let mut c = column(t, "arr-marks", "Markers, sections, locations", 300.0)
        .child(row().gap(4.0).child(label("Name", T_SMALL, t.text_dim)).child(entry(t, "arr-name", "Name for the next marker, section, location or selection", 150.0, &s.arr.name_edit, |s| &mut s.arr.name_edit, submit_name)))
        .child(row().gap(3.0).flex_wrap()
            .child(btn(t, "arr-add-marker".into(), "Add marker".into(), Command::Arr(ArrCmd::AddMarker)))
            .child(btn(t, "arr-add-section".into(), "Section from range".into(), Command::Arr(ArrCmd::SectionFromRange)))
            .child(btn(t, "arr-save-location".into(), "Save location".into(), Command::Arr(ArrCmd::SaveLocation)))
            .child(btn(t, "arr-save-selection".into(), "Save selection".into(), Command::Arr(ArrCmd::SaveSelection))));
    for m in &v.markers {
        c = c.child(row().gap(4.0).center_y().role("listitem").label(format!("Marker {} at {}", m.name, bar_beat(m.tick)))
            .child(label(format!("{} {}", bar_beat(m.tick), if m.name.is_empty() { "(unnamed)" } else { &m.name }), T_SMALL, t.text).grow(1.0))
            .child(btn(t, format!("arr-jump-{}", m.id), "Go".into(), op(ArrOp::MarkerJump { id: Some(m.id.clone()), dir: None })))
            .child(btn(t, format!("arr-rm-{}", m.id), "Remove".into(), op(ArrOp::MarkerRemove { id: m.id.clone() }))));
    }
    for x in &v.sections {
        c = c.child(row().gap(4.0).center_y().role("listitem").label(format!("Section {} from {} to {}", x.name, bar_beat(x.start), bar_beat(x.end)))
            .child(label(format!("{} {}-{}", x.name, bar_beat(x.start), bar_beat(x.end)), T_SMALL, t.text).grow(1.0))
            .child(btn(t, format!("arr-sel-{}", x.id), "Range".into(), Command::Arr(ArrCmd::Op(ArrOp::Range { op: "noop".into(), range: Range { start: x.start, end: x.end, tracks: Vec::new() }, at: None }))))
            .child(btn(t, format!("arr-rm-{}", x.id), "Remove".into(), op(ArrOp::SectionRemove { id: x.id.clone() }))));
    }
    for l in &v.locations {
        c = c.child(row().gap(4.0).center_y().role("listitem").label(format!("Location {} at {}", l.name, bar_beat(l.tick)))
            .child(label(format!("@{} {}", bar_beat(l.tick), l.name), T_SMALL, t.text).grow(1.0))
            .child(btn(t, format!("arr-recall-{}", l.name), "Recall".into(), op(ArrOp::LocationRecall { name: l.name.clone() })))
            .child(btn(t, format!("arr-rmloc-{}", l.name), "Remove".into(), op(ArrOp::LocationRemove { name: l.name.clone() }))));
    }
    for x in &v.selections {
        c = c.child(row().gap(4.0).center_y().role("listitem").label(format!("Saved selection {}, {} clips", x.name, x.clips.len()))
            .child(label(format!("{} ({} clips)", x.name, x.clips.len()), T_SMALL, t.text).grow(1.0))
            .child(btn(t, format!("arr-apply-{}", x.name), "Select".into(), op(ArrOp::SelectionApply { name: x.name.clone() })))
            .child(btn(t, format!("arr-rmsel-{}", x.name), "Remove".into(), op(ArrOp::SelectionRemove { name: x.name.clone() }))));
    }
    c
}

fn tempo_column(s: &App, v: &ArrangeView, t: &Theme) -> El {
    let tm = &v.tempo;
    let sig = v.sig.map_or("?".into(), |(n, d)| format!("{n}/{d}"));
    let mut c = column(t, "arr-tempo", "Tempo and metre", 230.0)
        .child(line(t, format!("Time signature {sig}; at the play head {}", if tm.sig_here.is_empty() { "?" } else { &tm.sig_here })))
        .child(row().gap(4.0).child(label("Metre", T_SMALL, t.text_dim)).child(entry(t, "arr-sig", "Time signature, like 3/4", 60.0, &s.arr.sig_edit, |s| &mut s.arr.sig_edit, submit_sig)))
        .child(chip(t, "arr-map-active".into(), if tm.active { "Tempo map: on" } else { "Tempo map: off" }, tm.active, op(ArrOp::TempoActive { on: !tm.active })))
        .child(row().gap(4.0).child(label("Add", T_SMALL, t.text_dim)).child(entry(t, "arr-tempo-add", "Tempo map event at the play head: 140, 3/4 or both", 90.0, &s.arr.tempo_edit, |s| &mut s.arr.tempo_edit, submit_tempo)));
    for e in &tm.events {
        let what = format!("{}{}{}", e.bpm.map_or(String::new(), |b| format!("{b} bpm ")), e.sig.map_or(String::new(), |(n, d)| format!("{n}/{d} ")), if e.ramp { "ramp" } else { "" });
        c = c.child(row().gap(4.0).center_y().role("listitem").label(format!("Tempo event at {}: {what}", bar_beat(e.tick)))
            .child(label(format!("{} {what}", bar_beat(e.tick)), T_SMALL, t.text).grow(1.0))
            .child(btn(t, format!("arr-rmtempo-{}", e.tick), "Remove".into(), op(ArrOp::TempoRemove { tick: e.tick }))));
    }
    if !tm.events.is_empty() {
        c = c.child(btn(t, "arr-tempo-clear".into(), "Clear map".into(), op(ArrOp::TempoClear)));
    }
    // W8: the tempo lane drawn (points dragged and keyed, ramps), and the map to and from a MIDI file.
    c.child(line(t, format!("{} of {} events", tm.events.len(), tm.max)))
        .child(crate::tempo_lane::lane(s, t, tm))
        .child(row().gap(4.0).child(label("MIDI file", T_SMALL, t.text_dim)).child(entry(t, "arr-smf", "Tempo map MIDI file path (.mid)", 120.0, &s.arr.smf_edit, |s| &mut s.arr.smf_edit, crate::tempo_lane::submit_smf)))
        .child(row().gap(3.0).child(btn(t, "arr-smf-import".into(), "Import tempo map".into(), Command::Arr(ArrCmd::SmfImport))).child(btn(t, "arr-smf-export".into(), "Export tempo map".into(), Command::Arr(ArrCmd::SmfExport))))
}

fn auto_column(s: &App, v: &ArrangeView, t: &Theme) -> El {
    let mut c = column(t, "arr-auto", "Automation", 520.0);
    let (Some(track), Some((_, params))) = (s.focus_track(), v.automation.as_ref()) else {
        return c.child(line(t, "Select an instrument or audio track: its automatable parameters show here".into()));
    };
    let mut list: Vec<&AutoParam> = params.iter().collect();
    list.sort_by_key(|p| !p.automated);
    let mut names = row().gap(3.0).flex_wrap().role("radiogroup").label("Parameter");
    for p in list.iter().take(24) {
        let on = s.arr.param.as_deref() == Some(p.id.as_str());
        names = names.child(chip(t, format!("chip-param-{}", p.id.replace('/', "-")), &format!("{}{}", p.name, if p.automated { " *" } else { "" }), on, Command::Arr(ArrCmd::Param(Some(p.id.clone())))));
    }
    c = c.child(names);
    let Some(p) = s.arr.param.as_ref().and_then(|id| params.iter().find(|p| &p.id == id)) else {
        return c.child(line(t, "Pick a parameter (* has automation)".into()));
    };
    let mut modes = row().gap(3.0).role("radiogroup").label("Automation mode");
    for m in &v.enums.auto_modes {
        modes = modes.child(chip(t, format!("chip-mode-{m}"), m, p.mode == *m, op(ArrOp::AutoMode { track, param: p.id.clone(), mode: m.clone() })));
    }
    c = c.child(line(t, format!("{}: {} ({}..{}), mode {}, {}", p.name, p.value, p.min, p.max, p.mode, if p.automated { format!("{} points", p.points.len()) } else { "no lane".into() })))
        .child(modes)
        .child(row().gap(3.0).child(btn(t, "arr-lane-add".into(), "Add lane".into(), op(ArrOp::LaneAdd { track, param: p.id.clone() }))).child(btn(t, "arr-auto-clear".into(), "Clear points".into(), op(ArrOp::AutoClear { track, param: p.id.clone() }))))
        .child(row().gap(4.0).child(label("Point", T_SMALL, t.text_dim)).child(entry(t, "arr-point", "Add a point: position and value, like 2.1 50", 110.0, &s.arr.point_edit, |s| &mut s.arr.point_edit, submit_point)));
    // W8: the lane drawn (the arranger's time span), its points dragged and keyed; the Draw tool's shape.
    if let Some(ed) = crate::auto_lane_view::editor(s, t, track, &p.id) {
        let mut sh = row().gap(3.0).flex_wrap().role("radiogroup").label("Shape the Draw tool draws on a lane");
        for x in &v.enums.shapes {
            sh = sh.child(chip(t, format!("chip-drawshape-{x}"), x, s.arr.auto.shape.as_deref().unwrap_or(v.enums.shapes[0].as_str()) == x, Command::Arr(ArrCmd::DrawShape(Some(x.clone())))));
        }
        c = c.child(ed).child(line(t, "Click the lane: a point. Drag a point; double-click or right-click removes it; Tab to a point, then arrows, Delete, C (curve), [ ] (bend). Draw tool (2): drag across a lane for a shape".into())).child(sh)
            .child(row().gap(3.0).flex_wrap()
                .child(btn(t, "arr-fold-lanes".into(), "Fold / unfold lanes".into(), Command::Arr(ArrCmd::FoldLanes(Some(track)))))
                .child(btn(t, "arr-flip-v".into(), "Flip vertically".into(), Command::Arr(ArrCmd::FlipLane(true))))
                .child(btn(t, "arr-flip-h".into(), "Flip horizontally".into(), Command::Arr(ArrCmd::FlipLane(false))))
                .child(btn(t, "arr-thin".into(), "Thin points".into(), Command::Arr(ArrCmd::ThinLane))));
    }
    let span = s.arr.range.as_ref().map(|r| (r.start, r.end)).or(s.project.loop_region.map(|l| (l.start, l.end)));
    if let Some((a, b)) = span {
        let mut sh = row().gap(3.0).flex_wrap().label("Draw a shape over the range (or the loop)");
        for x in &v.enums.shapes {
            sh = sh.child(btn(t, format!("arr-shape-{x}"), x.clone(), op(ArrOp::Shape { track, param: p.id.clone(), start: a, end: b, shape: x.clone(), cycles: 2 })));
        }
        c = c.child(sh);
    }
    for (tick, val) in &p.points {
        let mut r = row().gap(3.0).center_y().role("listitem").label(format!("Point at {}: {val}", bar_beat(*tick))).child(label(format!("{} = {val:.2}", bar_beat(*tick)), T_SMALL, t.text).grow(1.0));
        for cv in v.enums.curves.iter().filter(|c| c.as_str() != "bend").take(4) {
            r = r.child(btn(t, format!("arr-curve-{tick}-{cv}"), cv.clone(), op(ArrOp::Curve { track, param: p.id.clone(), tick: *tick, curve: cv.clone() })));
        }
        c = c.child(r.child(btn(t, format!("arr-rmpt-{tick}"), "Remove".into(), op(ArrOp::PointRemove { track, param: p.id.clone(), tick: *tick }))));
    }
    c
}

fn modes_column(s: &App, v: &ArrangeView, t: &Theme) -> El {
    let mut tools = row().gap(3.0).role("radiogroup").label("Tool");
    for tl in [Tool::Select, Tool::Draw, Tool::Knife, Tool::Range, Tool::Audition, Tool::Zoom, Tool::Smart] {
        tools = tools.child(chip(t, format!("chip-tool-{}", tl.name().to_lowercase()), tl.name(), s.arr.tool == tl, Command::Arr(ArrCmd::Tool(tl))));
    }
    let m = &v.modes;
    col().key("arr-modes").w(230.0).h_full().padding(10.0).gap(5.0).fill(t.panel).child(section(t, "Arranger"))
        .child(tools)
        .child(btn(t, "arr-overlap".into(), format!("Overlap: {}", m["overlap"].as_str().unwrap_or("?")), Command::Arr(ArrCmd::CycleMode("overlap"))))
        .child(btn(t, "arr-ripple".into(), format!("Ripple: {}", m["ripple"].as_str().unwrap_or("?")), Command::Arr(ArrCmd::CycleMode("ripple"))))
        .child(chip(t, "arr-snap-edges".into(), "Snap to clip edges", m["snap_to_edges"].as_bool().unwrap_or(false), Command::Arr(ArrCmd::ToggleMode("snap_to_edges"))))
        .child(chip(t, "arr-transients".into(), "Show transients", m["show_transients"].as_bool().unwrap_or(false), Command::Arr(ArrCmd::ToggleMode("show_transients"))))
        .child(chip(t, "arr-navigator".into(), "Navigator", s.arr.navigator, Command::Arr(ArrCmd::Navigator)))
        .child(line(t, s.arr.range.as_ref().map_or("No range: use the Range tool or Range > Range from Loop".into(), |r| format!("Range {} to {} on {}", bar_beat(r.start), bar_beat(r.end), if r.tracks.is_empty() { "every track".to_string() } else { format!("{} tracks", r.tracks.len()) }))))
}
