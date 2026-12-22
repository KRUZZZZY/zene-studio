//! The arrangement: ruler, track headers and clip lanes. Scroll and zoom are app state
//! (ticks and points), so the wheel mapping is exactly the one the rationale promises:
//! wheel scrolls tracks, Shift+wheel scrolls time, Ctrl+wheel zooms at the pointer,
//! middle-drag pans. Clip drags apply instantly; nothing here animates.

use rune::shape::LineCap;
use rune::{Cursor, Drag, El, MagnifyEvent, Phase, PointerButton, Shape, Tx, WheelEvent, canvas, col, el, icon, memo, row, text};

use crate::arrange_cmd::Tool;
use crate::command::Command;
use crate::demo;
use crate::icons;
use crate::model::*;
use crate::state::*;
use crate::theme::*;
use crate::ui::{hint, label, letter_toggle, on_cmd};

pub fn view(s: &App, t: &Theme) -> El {
    let lanes = s.project.lanes().count();
    let corner = row().center_y().w(HEADER_W).h(RULER_H).px(10.0).gap(6.0).fill(t.bar).border_sides([0.0, 1.0, 1.0, 0.0], t.line)
        .child(label("TRACKS", T_SECTION, t.text_faint))
        .child(label(format!("{lanes}"), T_NUM_SMALL, t.text_faint));
    let mut c = col().key("arrangement").role("region").label("Arrangement").grow(1.0).min_h(120.0).w_full()
        .child(row().w_full().h(RULER_H).child(corner).child(ruler(s, t)));
    // W8: the navigator strip, when shown.
    if let Some(n) = crate::nav_tools::navigator(s, t) {
        c = c.child(row().w_full().h(crate::nav_tools::NAV_H).child(el().w(HEADER_W).h_full().fill(t.bar)).child(n.grow(1.0).min_w(0.0)));
    }
    c.child(row().grow(1.0).min_h(0.0).w_full().child(headers(s, t)).child(lane_area(s, t)))
}

/// Wheel over the arrangement. Returns true: the timeline owns its scrolling.
fn wheel(s: &mut App, e: WheelEvent, x_in_lanes: Option<f32>) -> bool {
    if e.mods.cmd || e.mods.ctrl {
        s.zoom_about((e.dy * 0.004).exp().clamp(0.5, 2.0), x_in_lanes.unwrap_or(s.lanes_width() / 2.0));
    } else if e.mods.shift || e.dx.abs() > e.dy.abs() {
        let d = if e.dx.abs() > e.dy.abs() { e.dx } else { e.dy };
        s.set_scroll(s.scroll - d as f64 / s.px_per_tick());
    } else {
        s.set_scroll_y(s.scroll_y - e.dy);
    }
    true
}

fn ruler(s: &App, t: &Theme) -> El {
    let w = s.lanes_width();
    let metre = crate::metre::Metre::of(s.engine.arrange());
    let bar_px = metre.at(s.scroll as i64).bar_len() as f32 * s.px_per_tick() as f32;
    let step = [1i64, 2, 4, 8, 16].into_iter().find(|n| bar_px * *n as f32 >= 46.0).unwrap_or(16);
    let pos = s.seek_preview.unwrap_or_else(|| s.position());
    let mut e = el().key("ruler").grow(1.0).min_w(0.0).h(RULER_H).fill(t.bar).border_sides([0.0, 0.0, 1.0, 0.0], t.line).clip_rounded(0.0).cursor(Cursor::Pointer)
        .role("slider").label("Playhead position").a11y_value(format!("bar {} beat {}", pos / BAR + 1, (pos % BAR) / TPB + 1))
        .range_value(pos as f64, 0.0, s.project.length.max(BAR) as f64).focusable(true);
    // The loop region: a band across the top strip, its state written out as well as coloured.
    if let Some(l) = s.project.loop_region {
        let (x0, x1) = (s.tick_to_x(l.start as f64), s.tick_to_x(l.end as f64));
        let (fill, edge) = if l.enabled { (t.accent.alpha(0.35), t.accent) } else { (t.text_faint.alpha(0.18), t.text_faint) };
        let name = format!("Loop {}, {} to {}", if l.enabled { "on" } else { "off" }, bar_beat(l.start), bar_beat(l.end));
        e = e.child(el().key("loop-band").absolute(x0, 0.0).size((x1 - x0).max(2.0), LOOP_H).fill(fill).border_sides([0.0, 2.0, 0.0, 2.0], edge).help(name.clone()).label(name).inert());
    }
    // W8: bar lines and numbers follow the engine's time signature and tempo map (`metre.rs`).
    let (t0, t1) = (s.scroll.floor() as i64, s.x_to_tick(w).ceil() as i64);
    let bars = metre.bars(t0, t1);
    for (tick, n) in bars {
        let x = s.tick_to_x(tick as f64);
        let major = (n - 1) % step == 0;
        e = e.child(el().absolute(x.round(), if major { LOOP_H } else { RULER_H - 6.0 }).size(1.0, RULER_H).fill(if major { t.line } else { t.grid_bar }).inert());
        if major && x > -30.0 {
            e = e.child(text(format!("{n}")).font(T_NUM_SMALL).color(t.text_dim).absolute(x.round() + 5.0, LOOP_H + 4.0).inert());
        }
    }
    // The song's end.
    let end = s.tick_to_x(s.project.length as f64);
    if end < w {
        e = e.child(el().absolute(end.round(), 0.0).size(2.0, RULER_H).fill(t.text_faint).help("End of song"));
    }
    for m in crate::arrange_lane::ruler_marks(s, t) {
        e = e.child(m);
    }
    let head = el().key("playhead-cap").absolute(-5.0, RULER_H - 10.0).size(11.0, 10.0).corners([2.0, 2.0, 6.0, 6.0]).fill(t.accent).live_offset(&s.live.playhead).inert();
    hint(e.child(head), s, "Top strip: drag to set the loop region. Below: click or drag to move the playhead. Focused: Left/Right move it a grid step, Shift a bar")
        .on_drag(ruler_drag)
        .on_key(|s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| {
            let step = if ev.mods.shift { BAR } else { s.grid(false).max(TPB / 4) };
            let to = match ev.key {
                rune::Key::Left => (snap_floor(s.position() - 1, step)).max(0),
                rune::Key::Right => snap_floor(s.position(), step) + step,
                _ => return false,
            };
            s.run(Command::Seek(to));
            true
        })
        .on_wheel(|s: &mut App, e: WheelEvent, _tx: &mut Tx| wheel(s, e, Some(e.x)))
}

/// What a press on the ruler started: a seek (below the top strip) or a loop drag (on it),
/// which moves one edge when pressed near it and draws a new region otherwise.
#[derive(Clone, Copy, PartialEq)]
enum RulerDrag {
    Seek,
    Loop { anchor: i64, edge: Option<bool> },
}

thread_local! {
    static RULER: std::cell::Cell<RulerDrag> = const { std::cell::Cell::new(RulerDrag::Seek) };
}

fn ruler_drag(s: &mut App, d: &mut Drag, tx: &mut Tx) {
    let grid = s.grid(tx.mods().alt).max(1);
    let tick = snap_to(s.x_to_tick(d.x).max(0.0) as i64, grid);
    if d.phase == Phase::Down {
        let mode = match s.project.loop_region.filter(|_| d.y < LOOP_H) {
            Some(l) => {
                let near = |t: i64| (s.tick_to_x(t as f64) - d.x).abs() <= 6.0;
                let edge = if near(l.end) { Some(true) } else if near(l.start) { Some(false) } else { None };
                s.begin_gesture("Set loop");
                RulerDrag::Loop { anchor: tick, edge }
            }
            None => RulerDrag::Seek,
        };
        RULER.with(|r| r.set(mode));
    }
    match RULER.with(|r| r.get()) {
        RulerDrag::Seek => {
            // Drawn at once, sent once: a seek is an undo step in the engine, so not per frame.
            s.seek_preview = Some(tick.clamp(0, s.project.length.max(s.project.loop_region.map_or(0, |l| l.end))));
            if d.phase == Phase::Up {
                if let Some(t) = s.seek_preview.take().filter(|_| !d.cancelled()) {
                    s.run(Command::Seek(t));
                }
            }
        }
        RulerDrag::Loop { anchor, edge } => {
            if let (Some(l), true) = (s.project.loop_region, d.phase != Phase::Up) {
                let (a, b) = match edge {
                    Some(true) => (l.start, tick.max(l.start + grid)),
                    Some(false) => (tick.min(l.end - grid).max(0), l.end),
                    None => (anchor.min(tick), anchor.max(tick)),
                };
                if b > a {
                    s.project.loop_region = Some(LoopRegion { start: a, end: b, ..l });
                }
            }
            if d.phase == Phase::Up {
                // Committed once, at the gesture's end (one undo step, one transport.loop_set).
                if d.cancelled() { s.cancel_gesture() } else { s.end_gesture() }
            }
        }
    }
    s.sync_live();
    if d.phase == Phase::Move && RULER.with(|r| r.get()) == RulerDrag::Seek {
        tx.live_only();
    } else {
        tx.instant();
    }
}

/// Everything a track's header or strip shows of it, hashed (f32 by bits).
pub fn track_hash(t: &Track) -> u64 {
    use std::hash::{Hash, Hasher};
    let mut h = std::collections::hash_map::DefaultHasher::new();
    (t.id, &t.name, t.kind as u8, t.color, t.volume_db.to_bits(), t.pan.to_bits(), t.mute, t.solo, t.output, &t.source, t.strip).hash(&mut h);
    h.finish()
}

/// Everything a clip element shows, hashed: the clip, its place and size on screen, its selection,
/// its lane's audibility and name, the zoom, the theme and (audio) the waveforms the engine gave.
fn clip_version(s: &App, c: &Clip, tr: &Track, x: f32, y: f32, w: f32, th: f32, audible: bool) -> u64 {
    use std::hash::{Hash, Hasher};
    let mut h = std::collections::hash_map::DefaultHasher::new();
    (c.id, c.track, c.start, c.len, &c.name, c.gain_db.to_bits(), c.muted).hash(&mut h);
    match &c.kind {
        ClipKind::Audio { peaks, offset } => {
            (0u8, std::sync::Arc::as_ptr(&peaks.0) as *const u8 as usize, peaks.0.len(), *offset, s.engine.waves_version()).hash(&mut h);
        }
        ClipKind::Midi { notes } => {
            1u8.hash(&mut h);
            for n in notes {
                (n.id, n.start, n.len, n.pitch, n.vel).hash(&mut h);
            }
        }
        ClipKind::Other { kind } => (2u8, kind).hash(&mut h),
    }
    if let Some(v) = s.engine.arrange() {
        (v.modes["show_transients"] == true, v.transients.get(&format!("clip-{}", c.id)).map_or(0, |x| x.len())).hash(&mut h);
    }
    (s.sel.has_clip(c.id), x.to_bits(), y.to_bits(), w.to_bits(), th.to_bits(), tr.color, &tr.name, audible, s.ppb.to_bits(), s.lanes_width().to_bits(), s.theme).hash(&mut h);
    h.finish()
}

fn kind_icon(k: TrackKind) -> &'static rune::Icon {
    match k {
        TrackKind::Audio => &icons::AUDIO_LINES,
        TrackKind::Instrument => &icons::PIANO,
        TrackKind::Bus => &icons::LAYERS,
        TrackKind::Master => &icons::VOLUME_2,
        TrackKind::Pattern | TrackKind::Automation | TrackKind::Other => &icons::LAYERS,
    }
}

fn headers(s: &App, t: &Theme) -> El {
    let th = s.track_height();
    let mut e = el().key("headers").w(HEADER_W).h_full().fill(t.panel).border_sides([0.0, 1.0, 0.0, 0.0], t.line).clip_rounded(0.0)
        .on_wheel(|s: &mut App, e: WheelEvent, _tx: &mut Tx| wheel(s, e, None));
    for (i, tr) in s.project.lanes().enumerate() {
        let y = i as f32 * th - s.scroll_y;
        if y + th < 0.0 || y > s.lanes_rect[3] + th {
            continue;
        }
        let selected = s.focus_track() == Some(tr.id);
        let audible = s.project.audible(tr);
        let id = tr.id;
        let n_clips = s.project.clips.iter().filter(|c| c.track == id).count();
        // U8: a header is rebuilt only when what it shows changed (not on every frame of a drag).
        let out_name = tr.output.and_then(|b| s.project.track(b)).map(|b| b.name.clone());
        let armed = s.engine.recording().map(|r| r.armed_track(id).is_some());
        let ver = (track_hash(tr), selected, audible, y.to_bits(), th.to_bits(), n_clips, out_name, s.theme, s.meter(id).is_some(), armed, crate::auto_lane_view::header_ver(s, id));
        e = e.child(memo(format!("track-{id}"), ver, || {
        let name_c = if audible { t.text } else { t.text_faint };
        let mut info = col().grow(1.0).min_w(0.0).justify_center().gap(if th < 48.0 { 2.0 } else { 5.0 })
            .child(row().center_y().gap(6.0)
                .child(crate::track_window::header_icon(t, id, tr.kind, &tr.name, icon(kind_icon(tr.kind), 13.0).color(t.text_dim)))
                .child(label(tr.name.clone(), T_STRONG, name_c).truncate().grow(1.0).min_w(0.0)));
        if let Some(m) = s.meter(id) {
            let meter = el().size(HEADER_METER_W, HEADER_METER_H).radius(2.0).fill(t.control).clip_rounded(2.0)
                .child(el().absolute(0.0, 0.0).size(HEADER_METER_W, HEADER_METER_H).fill(t.meter).live_rect(&m.header));
            if tr.strip {
                info = info.child(row().center_y().gap(7.0).child(meter).child(label(format!("{} dB", db_text(tr.volume_db)), T_NUM_SMALL, t.text_faint)));
            } else if th >= 48.0 {
                // No mixer channel of its own (it feeds the master or a shared channel): no fader to show.
                let to = tr.output.and_then(|b| s.project.track(b)).map_or("Master", |b| b.name.as_str());
                let what = if tr.kind.is_editable_lane() { format!("on {to}") } else { "read-only".to_string() };
                info = info.child(label(what, T_SMALL, t.text_faint).truncate());
            }
        }
        let kind = match tr.kind { TrackKind::Audio => "audio", TrackKind::Instrument => "instrument", TrackKind::Pattern => "pattern, read-only", TrackKind::Automation => "automation, read-only", _ => "read-only" };
        let state = format!("{}{}", if tr.mute { ", muted" } else { "" }, if tr.solo { ", soloed" } else { "" });
        let mut h = row().key(format!("track-{id}")).absolute(0.0, y).size(HEADER_W - 1.0, th).center_y().gap(6.0).pr(8.0)
            .border_sides([0.0, 0.0, 1.0, 0.0], t.line).role("row").label(format!("Track {}, {kind}, {n_clips} clip{}{state}", tr.name, if n_clips == 1 { "" } else { "s" })).cursor(Cursor::Pointer)
            .focusable(true).focus_selected(selected).focus_ring(2.0, -2.0, t.accent)
            .on_key(move |s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| {
                // S5 defect 2: a track row takes focus and is selected from the keyboard.
                if ev.key == rune::Key::Enter {
                    s.run(Command::SelectTrack(id));
                    return true;
                }
                false
            })
            .child(el().w(if selected { 6.0 } else { 4.0 }).h_full().fill(t.track(tr.color)))
            .child(info.pl(4.0))
            .child(on_cmd(letter_toggle(t, "M", tr.mute, t.mute, if tr.mute { "Unmute track" } else { "Mute track" }).label(format!("Mute {}", tr.name)).description("").key(format!("mute-{id}")), Command::SetMute(id, !tr.mute)))
            .child(on_cmd(letter_toggle(t, "S", tr.solo, t.solo, if tr.solo { "Unsolo track" } else { "Solo track" }).label(format!("Solo {}", tr.name)).description("").key(format!("solo-{id}")), Command::SetSolo(id, !tr.solo)));
        // Q050-514: R arms an audio track for recording (engine only).
        if let Some(arm) = crate::record_ui::arm_toggle(s, t, tr) {
            h = h.child(arm);
        }
        // W8: an owner's fold button for its automation lanes; a lane's automation mode.
        if let Some(x) = crate::auto_lane_view::header_extra(s, t, tr) {
            h = h.child(x);
        }
        // Selection is a filled row plus a wider colour bar and an outline, not a hue change.
        h = if selected { h.fill(t.control).outline(1.0, -1.0, t.text_faint) } else { h.hover(t.bar) };
        hint(h, s, "Click (or focus it and press Enter) to select the track; right-click for the Track menu. M mutes, S solos; the bar is its level meter").on_press(move |s: &mut App| s.run(Command::SelectTrack(id)))
            .on_secondary_press(move |s: &mut App, _p, _tx: &mut Tx| {
                s.run(Command::SelectTrack(id));
                s.run(Command::OpenMenu(MenuId::Track));
            })
        }));
    }
    e
}

/// Vertical strokes for a clip's synthesised overview: one box per column, visible part only.
fn waveform(c: &Clip, x0: f32, w: f32, h: f32, px_per_tick: f64, vis: (f32, f32), color: rune::Color) -> Shape {
    let mut sh = Shape::new();
    let (from, to) = ((vis.0 - x0).max(0.0), (vis.1 - x0).min(w));
    let mid = h / 2.0;
    let gain = 10f32.powf(c.gain_db / 20.0);
    let mut x = (from / 3.0).floor() * 3.0;
    while x < to {
        // The loudest sample in this column, so hits never fall between columns.
        let (a, b) = ((x as f64 / px_per_tick) as i64, ((x + 3.0) as f64 / px_per_tick) as i64);
        let stride = ((b - a) / 6).max(1);
        let mut peak = 0f32;
        let mut tick = a;
        while tick <= b {
            peak = peak.max(c.peak_at(tick));
            tick += stride;
        }
        let half = (peak * gain).min(1.0) * (mid - 1.0);
        if half > 0.4 {
            sh = sh.line([x + 1.0, mid - half], [x + 1.0, mid + half], 2.0, LineCap::Butt, color);
        }
        x += 3.0;
    }
    sh
}

/// An audio clip's real waveform from the engine's peaks (`zene_wave`): per 2-point column, the
/// min and max of the buckets under it; only the visible part.
fn real_waveform(wave: &Wave, x0: f32, w: f32, h: f32, px_per_tick: f64, vis: (f32, f32), gain_db: f32, color: rune::Color) -> Shape {
    let mut sh = Shape::new();
    let (from, to) = ((vis.0 - x0).max(0.0), (vis.1 - x0).min(w));
    let mid = h / 2.0;
    let gain = 10f32.powf(gain_db / 20.0);
    let mut x = (from / 2.0).floor() * 2.0;
    while x < to {
        let (a, b) = (x as f64 / px_per_tick, (x + 2.0) as f64 / px_per_tick);
        if let Some((lo, hi)) = wave.range(a, b) {
            let (top, bot) = ((hi * gain).clamp(-1.0, 1.0), (lo * gain).clamp(-1.0, 1.0));
            let (y0, y1) = (mid - top * (mid - 1.0), (mid - bot * (mid - 1.0)).max(mid - top * (mid - 1.0) + 0.8));
            sh = sh.line([x + 1.0, y0], [x + 1.0, y1], 1.5, LineCap::Butt, color);
        }
        x += 2.0;
    }
    sh
}

/// A MIDI clip's notes as short bars across its pitch range.
fn mini_notes(c: &Clip, w: f32, h: f32, px_per_tick: f64, color: rune::Color) -> Shape {
    let mut sh = Shape::new();
    let notes = c.notes();
    let (lo, hi) = notes.iter().fold((127u8, 0u8), |(lo, hi), n| (lo.min(n.pitch), hi.max(n.pitch)));
    let span = (hi.saturating_sub(lo)).max(6) as f32;
    for n in notes.iter().filter(|n| n.start < c.len) {
        let x = (n.start as f64 * px_per_tick) as f32;
        let x2 = ((((n.start + n.len).min(c.len)) as f64 * px_per_tick) as f32 - 1.0).max(x + 1.5).min(w);
        let y = 2.0 + (1.0 - (n.pitch - lo) as f32 / span) * (h - 5.0);
        sh = sh.line([x, y], [x2, y], 2.0, LineCap::Butt, color);
    }
    sh
}

fn clip_el(s: &App, t: &Theme, c: &Clip, color: usize, x: f32, y: f32, w: f32, h: f32, lane_audible: bool) -> El {
    let id = c.id;
    let selected = s.sel.has_clip(id);
    let hue = t.track(color);
    let dim = c.muted || !lane_audible;
    let ink = if t.dark { t.bg.mix(hue, 0.25).mix(rune::Color::WHITE, 0.82) } else { t.bg.mix(hue, 0.6).mix(rune::Color::BLACK, 0.55) };
    let name_h = if h >= 34.0 { 15.0 } else { 0.0 };
    let body_h = h - name_h - 2.0;
    let vis = (0.0, s.lanes_width());
    let pxt = s.px_per_tick();
    let content = match &c.kind {
        ClipKind::Audio { .. } if s.engine.real_waves() => match s.engine.wave(id, wave_buckets(w)) {
            Some(wave) => canvas(real_waveform(&wave, x, w, body_h, pxt, vis, c.gain_db, ink)).label(if wave.warped { "waveform (warped: drawn without its warp markers)" } else { "waveform from the engine's peaks" }),
            // Honest placeholder: no demo art stands in for audio the engine has not described yet.
            None => {
                let why = s.engine.wave_failure(id).map_or("Reading waveform...".to_string(), |e| format!("No waveform: {e}"));
                el().child(el().absolute(0.0, body_h / 2.0).size(w, 1.0).fill(ink.alpha(0.35)))
                    .child(text(why).font(T_SMALL).color(ink.alpha(0.8)).absolute(4.0, (body_h / 2.0 - 14.0).max(0.0)).w((w - 8.0).max(0.0)).truncate())
            }
        },
        ClipKind::Audio { .. } => canvas(waveform(c, x, w, body_h, pxt, vis, ink)),
        ClipKind::Midi { .. } => canvas(mini_notes(c, w, body_h, pxt, ink)),
        ClipKind::Other { kind } => text(format!("{kind} clip (not editable here yet)")).font(T_SMALL).color(ink).truncate().w(w.max(0.0)),
    }
    .absolute(0.0, name_h + 1.0).size(w, body_h);
    // W8: the engine's transients over an audio clip while its show_transients mode is on.
    let content = match crate::nav_tools::transients(s, t, c, w, body_h) {
        Some(m) => el().absolute(0.0, name_h + 1.0).size(w, body_h).child(content.absolute(0.0, 0.0)).child(m),
        None => content,
    };
    let kind = match &c.kind { ClipKind::Midi { .. } => "MIDI", ClipKind::Audio { .. } => "Audio", ClipKind::Other { .. } => "Read-only" };
    let track_name = s.project.track(c.track).map_or("", |t| t.name.as_str());
    // S5 defect 3: a clip is a named, focusable object with its kind, track, start, length and
    // state; Enter selects it (Shift+Enter adds it), and the Edit menu's keys act on the selection.
    let name = format!("{kind} clip {}, on {track_name}, bar {} beat {}, {}{}{}", if c.name.is_empty() { "untitled" } else { &c.name }, c.start / BAR + 1, (c.start % BAR) / TPB + 1, length_text(c.len), if c.muted { ", muted" } else { "" }, if selected { ", selected" } else { "" });
    let mut e = el().key(format!("clip-{id}")).absolute(x, y).size(w, h).radius(4.0).clip_rounded(4.0)
        .fill(t.track_wash(color, if selected { 0.52 } else { 0.34 }))
        .role("listitem").label(name).focusable(true).focus_selected(selected).focus_ring(2.0, 1.0, t.accent)
        .on_key(move |s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| {
            if ev.key == rune::Key::Enter {
                s.run(Command::SelectClip(id, ev.mods.shift));
                return true;
            }
            false
        })
        .cursor(Cursor::Grab)
        .child(content);
    if name_h > 0.0 {
        let title = if c.muted { format!("Muted: {}", c.name) } else { c.name.clone() };
        e = e.child(el().absolute(0.0, 0.0).size(w, name_h).fill(hue.alpha(if selected { 0.95 } else { 0.7 })))
            .child(text(title).font(T_SMALL).color(t.on_accent_for(hue)).absolute(5.0 + (-x).clamp(0.0, (w - 40.0).max(0.0)), 0.5).w((w - 10.0).max(0.0)).truncate());
    }
    // Selected: a bright outline and a visible resize grip, as well as the stronger fill.
    e = if selected { e.border(2.0, t.select) } else { e.border(1.0, hue.alpha(0.8)) };
    if dim {
        e = e.opacity(0.42);
    }
    let grip = el().key(format!("clip-end-{id}")).absolute(w - 8.0, 0.0).size(8.0, h).cursor(Cursor::ResizeColumn).hit()
        .child(el().absolute(4.0, h / 2.0 - 7.0).size(2.0, 14.0).radius(1.0).fill(if selected { t.select } else { rune::Color::TRANSPARENT }))
        .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| {
            match d.phase {
                Phase::Down => {
                    if !s.sel.has_clip(id) {
                        s.select_clip(id, false);
                    }
                    s.begin_gesture("Resize clip");
                }
                Phase::Move => {
                    let dt = (d.dx as f64 / s.px_per_tick()) as i64;
                    s.drag_clip_end(id, dt, s.grid(tx.mods().alt));
                }
                Phase::Up => {
                    if d.cancelled() { s.cancel_gesture() } else { s.finish_clip_gesture() }
                }
            }
            tx.instant();
        });
    let e = e.child(crate::arrange_lane::start_grip(s, t, id, h));
    hint(e.child(grip), s, "Drag to move (Alt bypasses snap, Ctrl copies), drag either edge to trim, double-click a MIDI clip to edit its notes, right-click for the Clip menu")
        .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| {
            // W8: the Audition and Smart tools take a press on a clip first.
            let w8_tool = match d.phase {
                Phase::Down => matches!(s.arr.tool, Tool::Audition | Tool::Smart),
                _ => s.arr.tool == Tool::Audition || (s.arr.tool == Tool::Smart && s.arr.band.is_some()),
            };
            if w8_tool && crate::nav_tools::clip_drag(s, id, h, d, tx) {
                return;
            }
            match d.phase {
                Phase::Down => {
                    if crate::arrange_lane::knife(s, id, d.x, tx) {
                        return;
                    }
                    s.arr.copy_drag = tx.mods().ctrl || tx.mods().cmd;
                    let additive = tx.mods().shift;
                    if additive || !s.sel.has_clip(id) {
                        s.select_clip(id, additive);
                    } else if let Selection::Clips(v) = &mut s.sel {
                        // The pressed clip leads the drag: it is the one that snaps.
                        v.retain(|c| *c != id);
                        v.insert(0, id);
                    }
                    if s.sel.has_clip(id) {
                        s.begin_gesture("Move clip");
                    }
                }
                Phase::Move => {
                    let dt = (d.dx as f64 / s.px_per_tick()) as i64;
                    let dl = (d.dy / s.track_height()).round() as i32;
                    s.drag_clips(dt, dl, s.grid(tx.mods().alt));
                }
                Phase::Up => {
                    let moved = s.gesture.as_ref().is_some_and(|(before, _)| *before != s.project);
                    if d.cancelled() {
                        s.cancel_gesture()
                    } else if std::mem::take(&mut s.arr.copy_drag) && moved {
                        crate::arrange_lane::finish_copy_drag(s)
                    } else {
                        s.finish_clip_gesture()
                    }
                    if d.clicks == 2 && !moved {
                        s.run(Command::OpenPianoRoll(id));
                    }
                }
            }
            tx.instant();
        })
        .on_secondary_press(move |s: &mut App, _p, _tx: &mut Tx| {
            if !s.sel.has_clip(id) {
                s.select_clip(id, false);
            }
            s.run(Command::OpenMenu(MenuId::Clip));
        })
}

fn lane_area(s: &App, t: &Theme) -> El {
    let th = s.track_height();
    let (w, h) = (s.lanes_width(), s.lanes_rect[3].max(60.0));
    let lanes = s.project.lanes().count();
    let mut e = el().key("lanes").grow(1.0).min_w(0.0).h_full().fill(t.bg).clip_rounded(0.0)
        .on_layout(|s: &mut App, r: [f32; 4]| {
            s.lanes_rect = r;
            s.set_scroll(s.scroll);
            s.set_scroll_y(s.scroll_y);
        });
    // Grid: bars always; beats and finer lines appear as the zoom makes room for them.
    let mut grid = Shape::new();
    let beat_px = s.ppb;
    let sub = if s.snap_on && s.snap.ticks() < TPB && beat_px * s.snap.ticks() as f32 / TPB as f32 >= 9.0 { s.snap.ticks() } else if beat_px >= 9.0 { TPB } else { BAR };
    let content_h = (lanes as f32 * th - s.scroll_y).min(h);
    // W8: bars and beats from the engine's time signature and tempo map (`metre.rs`); finer snap lines
    // at the snap value.
    let metre = crate::metre::Metre::of(s.engine.arrange());
    let (t0, t1) = (s.scroll.floor() as i64, s.x_to_tick(w).ceil() as i64);
    let bar_ticks: std::collections::HashSet<i64> = metre.bars(t0, t1).into_iter().map(|b| b.0).collect();
    let lines: Vec<(i64, bool)> = if sub == BAR {
        metre.bars(t0, t1).into_iter().map(|b| (b.0, true)).collect()
    } else if sub == TPB {
        metre.beats(t0, t1)
    } else {
        let mut v = Vec::new();
        let mut tick = snap_floor(t0, sub);
        while tick <= t1 && v.len() < 4096 {
            v.push((tick, bar_ticks.contains(&tick)));
            tick += sub;
        }
        v
    };
    for (tick, is_bar) in lines {
        let x = s.tick_to_x(tick as f64).round() + 0.5;
        if (0.0..=w).contains(&x) {
            grid = grid.line([x, 0.0], [x, content_h], 1.0, LineCap::Butt, if is_bar { t.grid_bar } else { t.grid_beat });
        }
    }
    e = e.child(canvas(grid).absolute(0.0, 0.0).size(w, h));
    // Clips by lane, once per view (U8: not a scan of every clip for every lane).
    let mut by_track: std::collections::HashMap<TrackId, Vec<&Clip>> = std::collections::HashMap::new();
    for c in &s.project.clips {
        by_track.entry(c.track).or_default().push(c);
    }
    for (i, tr) in s.project.lanes().enumerate() {
        let y = i as f32 * th - s.scroll_y;
        if y + th < 0.0 || y > h {
            continue;
        }
        e = e.child(el().absolute(0.0, y + th - 1.0).size(w, 1.0).fill(t.line));
        if s.focus_track() == Some(tr.id) {
            e = e.child(el().absolute(0.0, y).size(w, th - 1.0).fill(t.text.alpha(0.035)));
        }
        let audible = s.project.audible(tr);
        // W8: an automation lane draws its parameter's curve and points instead of its clip box.
        if let Some(lane) = crate::auto_lane_view::arranger_lane(s, t, tr, y) {
            e = e.child(lane);
            continue;
        }
        for c in by_track.get(&tr.id).into_iter().flatten() {
            let x = s.tick_to_x(c.start as f64);
            let cw = (c.len as f64 * s.px_per_tick()) as f32;
            if x + cw < 0.0 || x > w {
                continue;
            }
            // U8: a clip is rebuilt only when it or its place on screen changed; a drag rebuilds the
            // dragged clips, not every clip of the arrangement.
            let ver = clip_version(s, c, tr, x, y, cw, th, audible);
            e = e.child(memo(format!("clip-{}", c.id), ver, || clip_el(s, t, c, tr.color, x, y + 2.0, cw.max(4.0), th - 5.0, audible)));
        }
    }
    // Past the song's end.
    let end = s.tick_to_x(s.project.length as f64);
    if end < w {
        e = e.child(el().absolute(end, 0.0).size(w - end, h).fill(t.bar.alpha(0.55)));
    }
    // Where a dragged browser item would land.
    if let Some(g) = s.item_drag.as_ref().filter(|d| d.lib).and_then(|d| crate::browser_engine::lane_ghost(s, t, d, lanes, th)) {
        e = e.child(g);
    } else if let Some(d) = s.item_drag.as_ref().filter(|d| !d.lib) {
        let it = &demo::LIBRARY[d.item];
        if let Some(tg) = d.target {
            let lane = tg.track.and_then(|id| s.project.lane_index(id)).unwrap_or(lanes);
            let y = lane as f32 * th - s.scroll_y;
            let gw = (it.beats as f32 * s.ppb).max(24.0);
            e = e.child(row().key("drop-ghost").absolute(s.tick_to_x(tg.tick as f64), y + 2.0).size(gw, th - 5.0).radius(4.0).px(6.0).center_y().gap(5.0)
                .fill(t.accent.alpha(0.22)).border(2.0, t.accent).border_dash(5.0, 3.0)
                .child(icon(&icons::PLUS, 12.0).color(t.text))
                .child(label(if tg.track.is_none() { format!("New track: {}", it.name) } else { it.name.to_string() }, T_SMALL, t.text).truncate().grow(1.0).min_w(0.0)));
        }
    }
    let below = lanes as f32 * th - s.scroll_y;
    if below < h {
        e = e.child(row().absolute(10.0, below + 6.0).gap(6.0).center_y()
            .child(icon(&icons::PLUS, 12.0).color(t.text_faint))
            .child(label("Drag a browser item here to add a track", T_SMALL, t.text_faint)));
    }
    for m in crate::arrange_lane::lane_marks(s, t, h) {
        e = e.child(m);
    }
    // The playhead: a live value, so playback never re-runs this view.
    e = e.child(el().key("playhead").absolute(0.0, 0.0).size(1.5, h).fill(t.accent).live_offset(&s.live.playhead).inert());
    // Scroll position indicators (the wheel and middle-drag do the scrolling).
    let total = s.project.length as f64 + 4.0 * BAR as f64;
    let (fx, fw) = ((s.scroll / total) as f32, (w as f64 / s.px_per_tick() / total).min(1.0) as f32);
    if fw < 0.999 {
        e = e.child(el().absolute(fx * w, h - 4.0).size((fw * w).max(24.0), 3.0).radius(1.5).fill(t.text_faint.alpha(0.7)).inert());
    }
    let content = lanes as f32 * th + 28.0;
    if content > h {
        e = e.child(el().absolute(w - 4.0, s.scroll_y / content * h).size(3.0, (h / content * h).max(24.0)).radius(1.5).fill(t.text_faint.alpha(0.7)).inert());
    }
    // W10: the pointer over the lanes (the tool menu opens there) and the engine's cross-hair cursor.
    let e = crate::w10_more::lanes(e, s, t, w, h);
    hint(e, s, "Wheel: scroll tracks. Shift+wheel: scroll time. Ctrl+wheel: zoom at the pointer. Middle-drag: pan")
        .pointer_buttons([PointerButton::Middle])
        .on_wheel(|s: &mut App, e: WheelEvent, _tx: &mut Tx| wheel(s, e, Some(e.x)))
        .on_magnify(|s: &mut App, e: MagnifyEvent, _tx: &mut Tx| {
            s.zoom_about((1.0 + e.delta).clamp(0.5, 2.0), e.x);
            true
        })
        .on_drag(|s: &mut App, d: &mut Drag, tx: &mut Tx| {
            if tx.button() == PointerButton::Middle {
                match d.phase {
                    Phase::Down => s.pan_origin = (s.scroll, s.scroll_y),
                    Phase::Move => {
                        s.set_scroll(s.pan_origin.0 - d.dx as f64 / s.px_per_tick());
                        s.set_scroll_y(s.pan_origin.1 - d.dy);
                    }
                    Phase::Up => {}
                }
                tx.instant();
                return;
            }
            if crate::nav_tools::lane_drag(s, d, tx) || crate::arrange_lane::lane_drag(s, d, tx) {
                return;
            }
            if d.phase != Phase::Down {
                return;
            }
            // An empty part of a lane: select its track; a double-click on an instrument
            // lane makes a clip there.
            let lane = ((d.y + s.scroll_y) / s.track_height()).floor().max(0.0) as usize;
            match s.project.lane_at(lane).map(|t| (t.id, t.kind)) {
                Some((id, kind)) => {
                    s.select_track(id);
                    if d.clicks == 2 {
                        if kind == TrackKind::Instrument {
                            let tick = snap_floor(s.x_to_tick(d.x).max(0.0) as i64, BAR);
                            s.run(Command::NewMidiClip { track: id, tick });
                        } else {
                            s.status = "Audio tracks take clips from the browser. Double-click an instrument lane for a new MIDI clip".into();
                        }
                    }
                }
                None => s.clear_selection(),
            }
        })
}
