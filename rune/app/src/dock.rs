//! The bottom dock: two labelled tabs, the mixer and the piano roll.

use rune::{Cursor, Drag, El, Phase, Tx, col, el, icon, row};

use crate::command::Command;
use crate::icons;
use crate::model::*;
use crate::state::*;
use crate::theme::*;
use crate::ui::{hint, icon_button, label, letter_toggle, on_cmd};

pub const DOCK_H: f32 = 256.0;
const TABS_H: f32 = 30.0;
const STRIP_W: f32 = 76.0;
const THUMB_H: f32 = 12.0;

pub fn view(s: &App, t: &Theme) -> El {
    let tab = |name: &str, ic: &'static rune::Icon, which: DockTab, key: &str| {
        let on = s.dock_tab == which;
        let b = row().key(key).center().gap(6.0).h(TABS_H).px(12.0).role("tab").checked(on).focusable(true).cursor(Cursor::Pointer)
            .child(icon(ic, 14.0).color(if on { t.text } else { t.text_faint }))
            .child(label(name, if on { T_STRONG } else { T_BODY }, if on { t.text } else { t.text_dim }));
        // The open tab is bold and underlined; colour is not what marks it.
        let b = if on { b.border_sides([0.0, 0.0, 2.0, 0.0], t.accent).fill(t.panel) } else { b.hover(t.control_hover) };
        on_cmd(b, if which == DockTab::Mixer { Command::ShowMixer } else { Command::ShowPianoRoll })
    };
    let side = match s.dock_tab {
        DockTab::Mixer => label(s.engine.meters_note(), T_SMALL, t.text_faint),
        DockTab::PianoRoll => match crate::roll::side_text(s) {
            Some(text) => label(text, T_SMALL, t.text_dim).key("pr-side"),
            None => label("No clip open", T_SMALL, t.text_faint),
        },
    };
    let tabs = row().center_y().w_full().h(TABS_H).fill(t.bar).border_sides([1.0, 0.0, 1.0, 0.0], t.line)
        .child(tab("Mixer", &icons::SLIDERS_VERTICAL, DockTab::Mixer, "tab-mixer"))
        .child(tab("Piano Roll", &icons::PIANO, DockTab::PianoRoll, "tab-piano-roll"))
        .child(row().grow(1.0).min_w(0.0).px(12.0).child(side.truncate().grow(1.0).min_w(0.0)))
        .child(on_cmd(icon_button(t, &icons::CHEVRON_DOWN, "Hide the dock").key("dock-hide").h(22.0).fill(rune::Color::TRANSPARENT).mr(6.0), Command::ToggleDock));
    let body = match s.dock_tab {
        DockTab::Mixer => mixer(s, t),
        DockTab::PianoRoll => crate::roll::view(s, t),
    };
    col().key("dock").w_full().h(DOCK_H).fill(t.panel).child(tabs).child(body)
}

// ---- mixer -----------------------------------------------------------------------------

fn strip(s: &App, t: &Theme, tr: &Track) -> El {
    let id = tr.id;
    let p = db_to_fader(tr.volume_db);
    let travel = STRIP_METER_H - THUMB_H;
    let zero = (1.0 - db_to_fader(0.0)) * travel + THUMB_H / 2.0;
    let fader = el().key(format!("fader-{id}")).size(26.0, STRIP_METER_H).cursor(Cursor::ResizeRow)
        .role("slider").label(format!("{} volume", tr.name)).a11y_value(format!("{} dB", db_text(tr.volume_db))).range_value(tr.volume_db as f64, -60.0, 6.0).range_step(1.0).focusable(true)
        .child(el().absolute(11.0, 0.0).size(4.0, STRIP_METER_H).radius(2.0).fill(t.bg).border(1.0, t.line))
        .child(el().absolute(4.0, zero).size(18.0, 1.0).fill(t.text_faint))
        .child(el().absolute(2.0, (1.0 - p) * travel).size(22.0, THUMB_H).radius(3.0).fill(t.text_dim).border(1.0, t.bg)
            .child(el().absolute(3.0, THUMB_H / 2.0 - 1.0).size(16.0, 2.0).fill(t.bg)))
        .on_step(move |s: &mut App, steps: i32, _tx: &mut Tx| {
            let db = s.project.track(id).map_or(0.0, |t| t.volume_db);
            s.run(Command::SetVolume(id, (db + steps as f32).round()));
        })
        .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| {
            match d.phase {
                Phase::Down => {
                    s.begin_gesture("Change volume");
                    d.data = db_to_fader(s.project.track(id).map_or(0.0, |t| t.volume_db));
                    if d.clicks == 2 {
                        if let Some(t) = s.project.track_mut(id) { t.volume_db = 0.0; }
                    }
                }
                Phase::Move => {
                    // Shift slows the fader for fine moves.
                    let k = if tx.mods().shift { 0.25 } else { 1.0 };
                    let db = (fader_to_db(d.data - d.dy * k / (STRIP_METER_H - THUMB_H)) * 10.0).round() / 10.0;
                    if let Some(t) = s.project.track_mut(id) { t.volume_db = db; }
                }
                Phase::Up => {
                    if d.cancelled() { s.cancel_gesture() } else { s.end_gesture() }
                }
            }
            tx.instant();
        });
    let mut meter = el().size(STRIP_METER_W, STRIP_METER_H).radius(2.0).fill(t.bg).border(1.0, t.line).clip_rounded(2.0);
    if let Some(m) = s.meter(id) {
        meter = meter
            .child(el().absolute(0.0, 0.0).size(STRIP_METER_W, STRIP_METER_H).fill(t.meter).live_rect(&m.strip))
            .child(el().absolute(0.0, 0.0).size(STRIP_METER_W, 1.5).fill(t.text).live_rect(&m.hold));
    }
    let pan = el().key(format!("pan-{id}")).size(56.0, 14.0).cursor(Cursor::ResizeColumn).role("slider").label(format!("{} pan", tr.name)).a11y_value(pan_text(tr.pan)).range_value((tr.pan * 100.0).round() as f64, -100.0, 100.0).range_step(5.0).focusable(true)
        .child(el().absolute(0.0, 5.0).size(56.0, 4.0).radius(2.0).fill(t.bg).border(1.0, t.line))
        .child(el().absolute(27.5, 3.0).size(1.0, 8.0).fill(t.text_faint))
        .child(el().absolute(28.0 + tr.pan * 25.0 - 3.0, 2.0).size(6.0, 10.0).radius(2.0).fill(t.text_dim))
        .on_step(move |s: &mut App, steps: i32, _tx: &mut Tx| {
            let pan = s.project.track(id).map_or(0.0, |t| t.pan);
            s.run(Command::SetPan(id, ((pan + steps as f32 * 0.05) * 100.0).round() / 100.0));
        })
        .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| {
            match d.phase {
                Phase::Down => {
                    s.begin_gesture("Change pan");
                    d.data = s.project.track(id).map_or(0.0, |t| t.pan);
                    if d.clicks == 2 {
                        if let Some(t) = s.project.track_mut(id) { t.pan = 0.0; }
                    }
                }
                Phase::Move => {
                    let v = ((d.data + d.dx / 50.0).clamp(-1.0, 1.0) * 100.0).round() / 100.0;
                    if let Some(t) = s.project.track_mut(id) { t.pan = if v.abs() < 0.04 { 0.0 } else { v }; }
                }
                Phase::Up => {
                    if d.cancelled() { s.cancel_gesture() } else { s.end_gesture() }
                }
            }
            tx.instant();
        });
    let out = match tr.kind {
        TrackKind::Master => "Output".to_string(),
        _ => tr.output.and_then(|b| s.project.track(b)).map_or("Master".to_string(), |b| b.name.clone()),
    };
    let selected = s.sel == Selection::Track(id);
    let kind = match tr.kind {
        TrackKind::Bus => "BUS",
        TrackKind::Master => "MASTER",
        TrackKind::Audio => "AUDIO",
        TrackKind::Instrument => "INST",
        TrackKind::Pattern => "PATTERN",
        TrackKind::Automation => "AUTO",
        TrackKind::Other => "TRACK",
    };
    let mut e = col().key(format!("strip-{id}")).role("group").label(format!("{} channel strip", tr.name)).w(STRIP_W).h_full().items_center().gap(3.0).pt(0.0).pb(4.0)
        .border_sides([0.0, 1.0, 0.0, 0.0], t.line)
        .child(el().w_full().h(if selected { 5.0 } else { 3.0 }).fill(t.track(tr.color)))
        .child(label(tr.name.clone(), T_LABEL, if s.project.audible(tr) { t.text } else { t.text_faint }).truncate().max_w(STRIP_W - 8.0)
            .cursor(Cursor::Pointer).on_press(move |s: &mut App| s.run(Command::SelectTrack(id))))
        .child(row().center_y().gap(4.0).child(hint(pan, s, "Pan. Drag sideways; double-click to centre")))
        .child(label(format!("{kind} · {}", pan_text(tr.pan)), T_SMALL, t.text_faint))
        .child(row().gap(6.0).child(meter).child(hint(fader, s, "Volume fader. Drag (Shift for fine moves); double-click for 0 dB; arrows when focused")))
        .child(label(format!("{} dB", db_text(tr.volume_db)), T_NUM_SMALL, t.text).key(format!("db-{id}")))
        .child(row().gap(4.0)
            .child(on_cmd(letter_toggle(t, "M", tr.mute, t.mute, if tr.mute { "Unmute" } else { "Mute" }).label(format!("Mute {}", tr.name)).description("").key(format!("strip-mute-{id}")), Command::SetMute(id, !tr.mute)))
            .child(if tr.kind == TrackKind::Master { el().size(TARGET, TARGET) } else {
                on_cmd(letter_toggle(t, "S", tr.solo, t.solo, if tr.solo { "Unsolo" } else { "Solo" }).label(format!("Solo {}", tr.name)).description("").key(format!("strip-solo-{id}")), Command::SetSolo(id, !tr.solo))
            }))
        .child(row().center_y().gap(3.0).child(icon(&icons::ARROW_RIGHT, 10.0).color(t.text_faint)).child(label(out, T_SMALL, t.text_dim).truncate().max_w(STRIP_W - 22.0)));
    if selected {
        e = e.fill(t.control);
    }
    if matches!(tr.kind, TrackKind::Bus | TrackKind::Master) {
        e = e.fill(if selected { t.control } else { t.bar });
    }
    e
}

/// More strips than this and only those near the visible part of the mixer are built (U8: a
/// 200-track project built and laid out 201 strips every frame of a clip drag).
const STRIPS_ALWAYS_BUILT: usize = 48;

fn mixer(s: &App, t: &Theme) -> El {
    let view = s.mixer_view.clone();
    let mut strips = row().key("mixer").grow(1.0).min_h(0.0).w_full().scroll_x()
        .on_scroll_offset(move |at: rune::ScrollPos| view.set((at.offset[0], at.viewport[0])));
    let n = s.project.tracks.iter().filter(|t| (t.kind.is_lane() && t.strip) || matches!(t.kind, TrackKind::Bus | TrackKind::Master)).count();
    // The strips in [lo, hi) are built; the others are spacers of their width (the scroll range,
    // and where each strip is, stay as if all were there).
    let (off, vw) = s.mixer_view.get();
    let (lo, hi) = if n <= STRIPS_ALWAYS_BUILT { (0, usize::MAX) } else {
        let vw = if vw > 0.0 { vw } else { 1600.0 };
        (((off - vw) / STRIP_W).floor().max(0.0) as usize, ((off + 2.0 * vw) / STRIP_W).ceil() as usize)
    };
    // U8: a strip is rebuilt only when its track changed, not on every frame of a clip drag.
    let memo_strip = |tr: &Track| {
        let out = tr.output.and_then(|b| s.project.track(b)).map(|b| b.name.clone());
        let ver = (crate::timeline::track_hash(tr), s.sel == Selection::Track(tr.id), s.project.audible(tr), out, s.theme, s.meter(tr.id).is_some());
        rune::memo(format!("strip-{}", tr.id), ver, || strip(s, t, tr))
    };
    // Lane strips, a separator (`None`), then buses and the master.
    let order: Vec<Option<&Track>> = s.project.tracks.iter().filter(|t| t.kind.is_lane() && t.strip).map(Some)
        .chain(std::iter::once(None))
        .chain(s.project.tracks.iter().filter(|t| matches!(t.kind, TrackKind::Bus | TrackKind::Master)).map(Some))
        .collect();
    let (mut index, mut skipped) = (0usize, 0usize);
    for item in order {
        let Some(tr) = item else {
            if skipped > 0 {
                strips = strips.child(el().w(skipped as f32 * STRIP_W).h_full());
                skipped = 0;
            }
            strips = strips.child(el().w(10.0).h_full().border_sides([0.0, 1.0, 0.0, 0.0], t.line));
            continue;
        };
        let i = index;
        index += 1;
        if i < lo || i >= hi {
            skipped += 1;
            continue;
        }
        if skipped > 0 {
            strips = strips.child(el().w(skipped as f32 * STRIP_W).h_full());
            skipped = 0;
        }
        strips = strips.child(memo_strip(tr));
    }
    if skipped > 0 {
        strips = strips.child(el().w(skipped as f32 * STRIP_W).h_full());
    }
    strips
}
