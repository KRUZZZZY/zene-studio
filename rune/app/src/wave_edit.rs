//! The sample editor (W7), drawn: the selected audio clip's whole source as the engine's peaks
//! (`sample.peaks` over every source frame, at the width the panel has), the clip's window shaded
//! around, its transients (`clip.transients`) as ticks and its warp markers (`warp.list`) as a line
//! at the frame each pins with a flag where it lands; or its spectrogram (`sample.spectrogram`).
//!
//! Drag on the waveform to select source frames (nothing is sent); the range operations of the Qt
//! sample editor (`SampleEditorDialog.cpp`) act on it through `sample.edit_range` (gain, silence,
//! delete, reverse, fades, crop), and the whole-source bakes (normalize, amplify, fades, reverse,
//! mono, crop to the window, make unique) and Split Stereo act on the clip. Double-click pins a
//! warp marker where it plays now (`warp.add`); drag a flag to move where its frame lands
//! (`warp.move`, sent at the release); Delete on a focused flag removes it (`warp.remove`). Each
//! edit is one engine undo step, the bakes copy the buffer (an undo puts the old one back), and
//! every value shown is reread from the engine after it.

use rune::shape::LineCap;
use rune::{Cursor, Drag, El, Phase, Shape, Tx, canvas, col, el, row};
use serde_json::{Value, json};
use zene_link::store::Scope;

use crate::command::Command;
use crate::model::*;
use crate::state::*;
use crate::theme::*;
use crate::tools::{ToolAsk, ToolEdit};
use crate::ui::{button, label, on_cmd, toggle};
use crate::w7::{WKey, etrack};
use crate::w7_ui::{WCmd, got, key, why};

const WAVE_H: f32 = 112.0;

/// The range operations: (`sample.edit_range` op, title, what it does).
pub const OPS: &[(&str, &str, &str)] = &[
    ("gain", "Range Gain", "Change the selected frames' level by the gain beside it"),
    ("silence", "Silence Range", "Make the selected frames silent"),
    ("delete", "Delete Range", "Cut the selected frames out (the rest closes up)"),
    ("reverse", "Reverse Range", "Play the selected frames backwards"),
    ("fade_in", "Fade In Range", "Ramp the selected frames up from silence"),
    ("fade_out", "Fade Out Range", "Ramp the selected frames down to silence"),
    ("crop", "Crop to Range", "Keep only the selected frames"),
];

/// The whole-source commands: (id, title, what it does). `sample.fade:in` names a direction.
pub const WHOLE: &[(&str, &str, &str)] = &[
    ("sample.normalize", "Normalize", "Put the source's peak at 0 dBFS"),
    ("sample.amplify", "Amplify", "Change the whole source's level by the gain"),
    ("sample.fade:in", "Fade In All", "A linear fade over the whole source, up from silence"),
    ("sample.fade:out", "Fade Out All", "A linear fade over the whole source, down to silence"),
    ("sample.reverse", "Reverse All", "Reverse the whole source"),
    ("mono", "To Mono", "Every frame becomes (L + R) / 2 on both sides"),
    ("sample.crop", "Crop to Window", "Drop the source frames outside what the clip plays"),
    ("sample.make_unique", "Make Unique", "Give the clip its own copy of its source"),
];

fn cmd(c: WCmd) -> Command {
    Command::W7(c)
}

/// The buckets the waveform asks for: two points a bucket, in steps of 64 (a resize by a few
/// points rereads nothing).
pub fn buckets(s: &App) -> u32 {
    let w = wave_w(s).max(256.0) as u32 / 2;
    (w / 64).clamp(2, 64) * 64
}

/// The waveform's width: as laid out, or (before the first layout, as in a headless snapshot) the
/// dock's usual width at the default window.
fn wave_w(s: &App) -> f32 {
    if s.w7.wave_rect[2] > 1.0 { s.w7.wave_rect[2] } else { 860.0 }
}

fn frames(s: &App, c: ClipId) -> i64 {
    got(s, WKey::ClipState(c)).and_then(|v| v["frames"].as_i64()).unwrap_or(0)
}

/// The source frames in view: the zoom, kept inside the source (`None` before the frames are known).
pub fn span(s: &App, c: ClipId) -> Option<(i64, i64)> {
    let n = frames(s, c);
    if n <= 0 {
        return None;
    }
    Some(match s.w7.view {
        Some((a, b)) if b > a => (a.clamp(0, n - 1), b.clamp(1, n)),
        _ => (0, n),
    })
}

fn secs(fr: i64, rate: i64) -> String {
    format!("{:.3} s", fr as f64 / rate.max(1) as f64)
}

pub fn side_text(s: &App) -> String {
    let Some(c) = s.sample_clip() else { return "Sample editor: select one audio clip".into() };
    let Some(v) = got(s, WKey::ClipState(c)) else { return "Sample editor: reading the clip".into() };
    let rate = v["sample_rate"].as_i64().unwrap_or(44_100);
    let name = s.project.clip(c).map(|c| c.name.clone()).filter(|n| !n.is_empty()).unwrap_or_else(|| format!("clip {c}"));
    format!("{name}: {} frames ({}), {} ch at {rate} Hz{}", v["frames"], secs(v["frames"].as_i64().unwrap_or(0), rate), v["channels"], match s.w7.sel {
        Some((a, b)) => format!(" · selected {} to {} ({})", secs(a, rate), secs(b, rate), secs(b - a, rate)),
        None => String::new(),
    })
}

/// x in the waveform of a source frame, and back, through the frames in view `(a, b)`.
fn x_of(s: &App, fr: i64, v: (i64, i64)) -> f32 {
    ((fr - v.0) as f64 / (v.1 - v.0).max(1) as f64) as f32 * wave_w(s)
}
fn frame_at(s: &App, x: f32, v: (i64, i64)) -> i64 {
    v.0 + ((x / wave_w(s)).clamp(0.0, 1.0) as f64 * (v.1 - v.0) as f64).round() as i64
}

/// Carry out an action of the editor on clip `cid` (engine id `ec`).
pub fn act(s: &mut App, cid: ClipId, ec: String, c: WCmd) {
    let total = frames(s, cid);
    let track = s.project.clip(cid).and_then(|c| etrack(c.track));
    let scopes: Vec<Scope> = track.map(Scope::Clips).into_iter().collect();
    let views = vec![key(WKey::ClipState(cid)), key(WKey::Warp(cid)), key(WKey::Transients(cid))];
    let edit = |cmd: &'static str, args: Value| ToolAsk::Edit(ToolEdit { cmd, args, scopes: scopes.clone(), refresh: views.clone(), ..Default::default() });
    let (ask, label): (ToolAsk, &'static str) = match c {
        WCmd::SelectAll => {
            s.w7.sel = (total > 0).then_some((0, total));
            return;
        }
        WCmd::Zoom(dir) => {
            let (a, b) = span(s, cid).unwrap_or((0, total));
            s.w7.view = match (dir, s.w7.sel) {
                (0, _) => None,
                (1, Some((x, y))) if y - x >= 64 && (x, y) != (a, b) => Some((x, y)),
                (1, _) => Some((a + (b - a) / 4, b - (b - a) / 4)).filter(|(x, y)| y - x >= 64),
                _ => Some(((a - (b - a) / 2).max(0), (b + (b - a) / 2).min(total))).filter(|v| *v != (0, total)),
            }
            .or(if dir == 1 { Some((a, b)) } else { None });
            return;
        }
        WCmd::RangeOp(op) => {
            let Some((a, b)) = s.w7.sel else {
                s.status = "Select a range of the waveform first (drag across it)".into();
                return;
            };
            let title = OPS.iter().find(|o| o.0 == op).map_or("Edit Range", |o| o.1);
            let mut args = json!({"clip": ec, "op": op, "from": a, "to": b});
            if op == "gain" {
                args["gain_db"] = json!(s.w7.gain_db);
            }
            (edit("sample.edit_range", args), title)
        }
        WCmd::Whole(id) => {
            let title = WHOLE.iter().find(|o| o.0 == id).map_or("Edit Sample", |o| o.1);
            match id {
                "mono" => (edit("sample.edit_range", json!({"clip": ec, "op": "mono", "from": 0, "to": total})), title),
                "sample.fade:in" | "sample.fade:out" => {
                    let dir = if id.ends_with("in") { "in" } else { "out" };
                    (edit("sample.fade", json!({"clip": ec, "direction": dir})), title)
                }
                "sample.amplify" => (edit("sample.amplify", json!({"clip": ec, "gain_db": s.w7.gain_db})), title),
                "sample.normalize" => (edit("sample.normalize", json!({"clip": ec, "target_db": 0})), title),
                "sample.reverse" => (edit("sample.reverse", json!({"clip": ec})), title),
                "sample.crop" => (edit("sample.crop", json!({"clip": ec})), title),
                _ => (edit("sample.make_unique", json!({"clip": ec})), title),
            }
        }
        WCmd::SplitStereo => {
            let Some(dir) = crate::rec_extras::out_dir(s) else {
                s.status = "No folder to write the two files into (save the project first)".into();
                return;
            };
            let base = s.project.clip(cid).map(|c| c.name.clone()).filter(|n| !n.is_empty()).unwrap_or_else(|| format!("clip-{cid}"));
            let (l, r) = (crate::rec_extras::fresh(&dir, &format!("{base} - left"), "wav"), crate::rec_extras::fresh(&dir, &format!("{base} - right"), "wav"));
            s.w7_send(ToolAsk::Do { cmd: "sample.split_stereo", args: json!({"clip": ec, "left_path": l, "right_path": r}), refresh: vec![] }, None);
            s.status = format!("Writing {l} and {r}; the clip is unchanged");
            return;
        }
        WCmd::WarpAdd => {
            let Some((a, _)) = s.w7.sel else {
                s.status = "Select where the marker goes first (or double-click the waveform)".into();
                return;
            };
            let off = linear_offset(s, cid, a);
            (edit("warp.add", json!({"clip": ec, "source_frame": a, "offset_ticks": off})), "Add Warp Marker")
        }
        WCmd::WarpMove { frame, offset } => (edit("warp.move", json!({"clip": ec, "source_frame": frame, "offset_ticks": offset})), "Move Warp Marker"),
        WCmd::WarpRemove(frame) => (edit("warp.remove", json!({"clip": ec, "source_frame": frame})), "Remove Warp Marker"),
        WCmd::WarpQuantize => {
            let grid = (s.grid(false) / 10).clamp(1, 768);
            (edit("warp.quantize", json!({"clip": ec, "grid": grid, "strength": 1.0})), "Quantise Audio")
        }
        WCmd::StretchNext => {
            let modes = s.engine.tools().map(|v| v.choices("warp.stretch", "mode")).unwrap_or_default();
            let cur = got(s, WKey::Warp(cid)).and_then(|v| v["stretch"].as_str()).unwrap_or("").to_string();
            let modes: Vec<String> = modes.into_iter().filter(|m| m != "resample").collect();
            if modes.is_empty() {
                s.status = "The engine has not listed its stretch modes yet".into();
                return;
            }
            let next = modes.iter().position(|m| *m == cur).map_or(0, |i| (i + 1) % modes.len());
            (edit("warp.stretch", json!({"clip": ec, "mode": modes[next]})), "Stretch Mode")
        }
        WCmd::TempoMode => {
            let follow = got(s, WKey::Warp(cid)).and_then(|v| v["tempo_mode"].as_str()) != Some("source");
            (edit("warp.set", json!({"clip": ec, "mode": if follow { "source" } else { "follow" }})), "Warp Tempo Mode")
        }
        _ => return,
    };
    s.w7_send(ask, Some(label));
}

/// The clip-relative offset (engine ticks) at which a source frame plays now, unwarped.
fn linear_offset(s: &App, c: ClipId, frame: i64) -> i64 {
    let v = got(s, WKey::ClipState(c));
    let start = v.and_then(|v| v["start_frame"].as_i64()).unwrap_or(0);
    let fpt = peaks(s, c).and_then(|p| p["frames_per_tick"].as_f64()).filter(|f| *f > 0.0).unwrap_or(393.75);
    ((frame - start) as f64 / fpt).round() as i64
}

fn peaks(s: &App, c: ClipId) -> Option<&Value> {
    let (a, b) = span(s, c)?;
    got(s, WKey::Peaks(c, buckets(s), a, b))
}

fn wave_drag(s: &mut App, d: &mut Drag, tx: &mut Tx, c: ClipId, v: (i64, i64)) {
    let at = frame_at(s, d.x, v);
    match d.phase {
        Phase::Down => {
            if d.clicks == 2 {
                s.w7.sel = Some((at, at + 1));
                let ec = format!("clip-{c}");
                let off = linear_offset(s, c, at);
                s.w7_send(ToolAsk::Edit(ToolEdit { cmd: "warp.add", args: json!({"clip": ec, "source_frame": at, "offset_ticks": off}), refresh: vec![key(WKey::Warp(c))], ..Default::default() }), Some("Add Warp Marker"));
                s.w7.sel = None;
                return;
            }
            s.w7.sel = Some((at, at));
        }
        Phase::Move => {
            if let Some(sel) = &mut s.w7.sel {
                sel.1 = at;
            }
        }
        Phase::Up => {
            let sel = s.w7.sel.map(|(a, b)| (a.min(b), a.max(b)));
            s.w7.sel = if d.cancelled() || d.dx.abs() < 3.0 { None } else { sel.filter(|(a, b)| b > a) };
        }
    }
    tx.instant();
}

fn flag_drag(s: &mut App, d: &mut Drag, tx: &mut Tx, c: ClipId, frame: i64, offset: i64) {
    let fpt = peaks(s, c).and_then(|p| p["frames_per_tick"].as_f64()).unwrap_or(393.75);
    let (a, b) = span(s, c).unwrap_or((0, 1));
    let per_px = (b - a) as f64 / wave_w(s) as f64;
    match d.phase {
        Phase::Down => s.w7.marker = Some((frame, offset)),
        Phase::Move => s.w7.marker = Some((frame, offset + (d.dx as f64 * per_px / fpt).round() as i64)),
        Phase::Up => {
            let to = s.w7.marker.take().map_or(offset, |m| m.1);
            if !d.cancelled() && to != offset {
                s.run(cmd(WCmd::WarpMove { frame, offset: to }));
            }
        }
    }
    tx.instant();
}

fn wave(s: &App, t: &Theme, c: ClipId) -> El {
    let total = frames(s, c);
    let v = span(s, c).unwrap_or((0, total.max(1)));
    let w = wave_w(s);
    let mut area = el().key("wave").w_full().h(WAVE_H).fill(t.bg).border(1.0, t.line).clip_rounded(3.0).cursor(Cursor::Crosshair)
        .role("group").label(format!("Waveform of the clip's source, {total} frames")).a11y_value(side_text(s))
        .on_layout(|s: &mut App, r: [f32; 4]| s.w7.wave_rect = r);
    let mid = WAVE_H / 2.0;
    let mut sh = Shape::new().line([0.0, mid], [w, mid], 1.0, LineCap::Butt, t.grid_beat);
    if s.w7.spectro {
        if let Some(sp) = got(s, WKey::Spectro(c)) {
            sh = spectrogram(sh, t, sp, w);
        } else {
            area = area.child(label(why(s, WKey::Spectro(c)), T_SMALL, t.text_dim).absolute(6.0, 6.0));
        }
    } else if let Some(p) = peaks(s, c) {
        let vals: Vec<f64> = p["values"].as_array().map(|a| a.iter().filter_map(|x| x.as_f64()).collect()).unwrap_or_default();
        let n = (vals.len() / 2).max(1);
        for i in 0..vals.len() / 2 {
            let x = (i as f32 + 0.5) * w / n as f32;
            let (lo, hi) = (vals[2 * i] as f32, vals[2 * i + 1] as f32);
            sh = sh.line([x, mid - hi.clamp(-1.0, 1.0) * (mid - 2.0)], [x, mid - lo.clamp(-1.0, 1.0) * (mid - 2.0) + 0.5], (w / n as f32).max(1.0), LineCap::Butt, t.accent.alpha(0.85));
        }
        // What the clip plays: outside its window is shaded.
        if let (Some(a), Some(b)) = (p["window"]["source_in"].as_i64(), p["window"]["source_out"].as_i64()) {
            let (xa, xb) = (x_of(s, a, v).clamp(0.0, w), x_of(s, b, v).clamp(0.0, w));
            sh = sh.fill(vec![[0.0, 0.0], [xa, 0.0], [xa, WAVE_H], [0.0, WAVE_H]], t.bar.alpha(0.6)).fill(vec![[xb, 0.0], [w, 0.0], [w, WAVE_H], [xb, WAVE_H]], t.bar.alpha(0.6));
        }
    } else {
        area = area.child(label(why(s, WKey::Peaks(c, buckets(s), v.0, v.1)), T_SMALL, t.text_dim).absolute(6.0, 6.0));
    }
    for tr in got(s, WKey::Transients(c)).and_then(|v| v["transients"].as_array()).into_iter().flatten() {
        let x = x_of(s, tr["frame"].as_i64().unwrap_or(0), v);
        if !(0.0..=w).contains(&x) {
            continue;
        }
        sh = sh.line([x, WAVE_H - 8.0], [x, WAVE_H], 1.5, LineCap::Butt, t.solo);
    }
    area = area.child(canvas(sh).absolute(0.0, 0.0).size(w, WAVE_H).inert());
    if let Some((a, b)) = s.w7.sel {
        let (xa, xb) = (x_of(s, a.min(b), v).clamp(0.0, w), x_of(s, a.max(b), v).clamp(0.0, w));
        area = area.child(el().key("wave-sel").absolute(xa, 0.0).size((xb - xa).max(1.0), WAVE_H).fill(t.select.alpha(0.18)).border(1.0, t.select).inert());
    }
    area = markers(s, t, c, v, area);
    area.on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| wave_drag(s, d, tx, c, v))
}

fn markers(s: &App, t: &Theme, c: ClipId, v: (i64, i64), mut area: El) -> El {
    let start = got(s, WKey::ClipState(c)).and_then(|v| v["start_frame"].as_i64()).unwrap_or(0);
    let fpt = peaks(s, c).and_then(|p| p["frames_per_tick"].as_f64()).unwrap_or(393.75);
    for m in got(s, WKey::Warp(c)).and_then(|v| v["markers"].as_array()).into_iter().flatten() {
        let frame = m["source_frame"].as_i64().unwrap_or(0);
        let off0 = m["offset_ticks"].as_i64().unwrap_or(0);
        let off = match s.w7.marker { Some((f, o)) if f == frame => o, _ => off0 };
        let (x, xl) = (x_of(s, frame, v), x_of(s, start + (off as f64 * fpt) as i64, v));
        if !(0.0..=wave_w(s)).contains(&x) {
            continue;
        }
        area = area.child(el().absolute(x, 12.0).size(1.5, WAVE_H - 12.0).fill(t.select).inert());
        area = area.child(el().key(format!("warp-{frame}")).absolute((xl - 5.0).max(0.0), 0.0).size(10.0, 12.0).radius(2.0).fill(t.select).cursor(Cursor::ResizeColumn)
            .role("slider").focusable(true).label(format!("Warp marker: source frame {frame} lands at {} ticks into the clip", off)).a11y_value(format!("{off} ticks"))
            .help("Drag to move where this frame of the audio lands; Delete removes the marker")
            .on_key(move |s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| {
                if matches!(ev.key, rune::Key::Delete | rune::Key::Backspace) {
                    s.run(cmd(WCmd::WarpRemove(frame)));
                    return true;
                }
                false
            })
            .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| flag_drag(s, d, tx, c, frame, off0)));
    }
    area
}

fn spectrogram(mut sh: Shape, t: &Theme, sp: &Value, w: f32) -> Shape {
    let rows: Vec<&Vec<Value>> = sp["rows"].as_array().map(|a| a.iter().filter_map(|r| r.as_array()).collect()).unwrap_or_default();
    let n = rows.len().max(1) as f32;
    for (i, r) in rows.iter().enumerate() {
        let bands = r.len().max(1) as f32;
        for (j, db) in r.iter().enumerate() {
            let a = ((db.as_f64().unwrap_or(-120.0) + 100.0) / 100.0).clamp(0.0, 1.0) as f32;
            if a <= 0.02 {
                continue;
            }
            let (x0, x1) = (i as f32 * w / n, (i + 1) as f32 * w / n);
            let (y1, y0) = (WAVE_H - j as f32 * WAVE_H / bands, WAVE_H - (j + 1) as f32 * WAVE_H / bands);
            sh = sh.fill(vec![[x0, y0], [x1, y0], [x1, y1], [x0, y1]], t.accent.alpha(a));
        }
    }
    sh
}

fn tool_button(t: &Theme, k: &str, title: &str, help: &str, c: WCmd) -> El {
    on_cmd(button(t).key(k.to_string()).h(22.0).px(6.0).label(format!("{title}: {help}")).help(help.to_string()).border(1.0, t.line).child(label(title, T_SMALL, t.text)), cmd(c))
}

pub fn view(s: &App, t: &Theme) -> El {
    let body = col().key("sample-panel").role("region").label("Sample editor").grow(1.0).min_h(0.0).w_full().padding(8.0).gap(4.0).scroll(rune::ScrollSpec { stick_bottom: false });
    let Some(c) = s.sample_clip() else {
        return body.child(label("Select one audio clip (or Clip > Open in Sample Editor): its source is drawn here to select, edit and warp.", T_LABEL, t.text_dim).wrap());
    };
    if got(s, WKey::ClipState(c)).is_none() {
        return body.child(label(why(s, WKey::ClipState(c)), T_LABEL, t.text_dim).wrap());
    }
    let mut ops = row().gap(4.0).center_y().flex_wrap().child(label("Range", T_SMALL, t.text_faint))
        .child(on_cmd(button(t).key("wave-gain-down").h(22.0).w(22.0).label("Gain 1 dB down").child(label("-", T_SMALL, t.text)), cmd(WCmd::Gain(-1.0))))
        .child(label(format!("{:+.1} dB", s.w7.gain_db), T_NUM_SMALL, t.text).key("wave-gain"))
        .child(on_cmd(button(t).key("wave-gain-up").h(22.0).w(22.0).label("Gain 1 dB up").child(label("+", T_SMALL, t.text)), cmd(WCmd::Gain(1.0))));
    for (op, title, help) in OPS {
        ops = ops.child(tool_button(t, &format!("wave-op-{op}"), title, help, WCmd::RangeOp(op)));
    }
    let mut whole = row().gap(4.0).center_y().flex_wrap().child(label("Whole", T_SMALL, t.text_faint));
    for (id, title, help) in WHOLE {
        whole = whole.child(tool_button(t, &format!("wave-whole-{}", id.replace(['.', ':'], "-")), title, help, WCmd::Whole(id)));
    }
    whole = whole.child(tool_button(t, "wave-split-stereo", "Split Stereo", "Write the left and right channels as two mono WAV files; the clip is unchanged", WCmd::SplitStereo));
    let wv = got(s, WKey::Warp(c));
    let warp_line = wv.map_or("Warp: reading".to_string(), |v| format!("Warp: {} markers, tempo {}{}, stretch {}", v["marker_count"], v["tempo_mode"].as_str().unwrap_or("?"), v["source_tempo"].as_f64().filter(|x| *x > 0.0).map_or(String::new(), |x| format!(" ({x} bpm source)")), v["stretch"].as_str().unwrap_or("?")));
    let warp = row().gap(4.0).center_y().flex_wrap().child(label(warp_line, T_SMALL, t.text_dim).key("wave-warp-line"))
        .child(tool_button(t, "wave-warp-add", "Add Marker", "Pin the selection's start where it plays now (double-click the waveform does the same)", WCmd::WarpAdd))
        .child(tool_button(t, "wave-warp-quantize", "Quantise to Grid", "Turn the transients into markers moved onto the grid", WCmd::WarpQuantize))
        .child(tool_button(t, "wave-warp-stretch", "Next Stretch Mode", "How the rate change renders (the engine's modes)", WCmd::StretchNext))
        .child(tool_button(t, "wave-warp-tempo", "Tempo Mode", "Follow the project tempo, or lead with the clip's source tempo", WCmd::TempoMode))
        .child(tool_button(t, "wave-select-all", "Select All", "Select every source frame", WCmd::SelectAll))
        .child(tool_button(t, "wave-zoom-in", "Zoom In", "Show the selection (else the middle half) across the waveform", WCmd::Zoom(1)))
        .child(tool_button(t, "wave-zoom-out", "Zoom Out", "Show twice as many frames", WCmd::Zoom(-1)))
        .child(tool_button(t, "wave-zoom-fit", "Whole Source", "Show every source frame", WCmd::Zoom(0)))
        .child(on_cmd(toggle(t, s.w7.spectro, t.accent).key("wave-spectro").h(22.0).label(format!("Spectrogram: {}", if s.w7.spectro { "on" } else { "off" })).child(label("Spectrogram", T_SMALL, if s.w7.spectro { t.on_accent } else { t.text_dim })), cmd(WCmd::Spectro)));
    let view = span(s, c).map_or(String::new(), |(a, b)| format!("Showing frames {a} to {b}"));
    body.child(ops).child(whole).child(warp).child(wave(s, t, c)).child(label(format!("{} · {view}", side_text(s)), T_SMALL, t.text_dim).key("wave-info").truncate())
        .child(crate::tool_form::groups(s, t, &["Sample range"]))
}
