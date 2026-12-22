//! The mixer (Q050-511): the dock's strips and the mixer commands.
//!
//! - **Strips are the engine's channels.** Volume, pan, mute and solo are UI-model fields synced to
//!   the engine (`zene_sync`: faders and pans stream, at most one request in flight per control, and
//!   the engine merges a drag into one undo step); everything else a strip shows (its channel, the
//!   clip light and held peak, the device chain, whether another track's solo silences it) is the
//!   engine's own report (`Engine::mixer_view`, `EngineSnapshot::peaks`).
//! - **One command path.** The strip's M and S and the track header's are `Command::SetMute` and
//!   `Command::SetSolo`; channel, routing and device actions are `Command`s carried out by the engine
//!   (`engine::Intent::Mixer`), one UI step each, undone through the engine's journal.
//! - **Accessible.** The mixer is a named region (F6 reaches it), each strip a named group, a fader
//!   says its value with its unit ("-6.0 dB"), mute and solo carry the strip's name and pressed
//!   state, the clip light says the held peak.

use rune::{Cursor, Drag, El, Phase, Tx, col, el, icon, row};

use crate::command::Command;
use crate::icons;
use crate::mixer_model::{MixerIntent, StripInfo};
use crate::model::*;
use crate::state::*;
use crate::theme::*;
use crate::ui::{hint, label, letter_toggle, on_cmd};

pub const STRIP_W: f32 = 76.0;
const THUMB_H: f32 = 12.0;
/// More strips than this and only those near the visible part of the mixer are built (U8: a
/// 200-track project built and laid out 201 strips every frame of a clip drag).
const STRIPS_ALWAYS_BUILT: usize = 48;

/// A fader's value as text and speech: "-6.0 dB", "0.0 dB", "-inf dB" (silent).
pub fn fader_text(db: f32) -> String {
    if db <= -60.0 { "-inf dB (silent)".into() } else { format!("{:.1} dB", if db.abs() < 0.05 { 0.0 } else { db }) }
}

/// What the volume entry shows while it is not being edited.
pub fn volume_entry_text(db: f32) -> String {
    if db <= -60.0 { "-inf".into() } else { format!("{:.1}", if db.abs() < 0.05 { 0.0 } else { db }) }
}

/// A typed volume: decibels (`-6`, `-6.5 dB`, `+3`, `-inf`), -60..+6 (the engine's 0..2 gain).
/// Out of range or not a number: refused with the reason; never clamped behind the user's back.
pub fn parse_db(text: &str) -> Result<f32, String> {
    let t = text.trim().trim_end_matches("dB").trim_end_matches("db").trim();
    if matches!(t, "-inf" | "-infinity" | "inf") {
        return Ok(-60.0);
    }
    let v: f32 = t.parse().map_err(|_| format!("\"{}\" is not a volume: type decibels, e.g. -6 or -6.5 (-inf for silence)", text.trim()))?;
    if !v.is_finite() || !(-60.0..=6.02).contains(&v) {
        return Err(format!("{t} dB was not applied: the fader goes from -inf (-60) to +6 dB (the engine's gain 0..2)"));
    }
    Ok(v.min(6.0))
}

/// A typed pan: `C`, `30L`, `30R`, or -100..100 (negative left). Out of range: refused.
pub fn parse_pan(text: &str) -> Result<f32, String> {
    let t = text.trim().to_uppercase();
    let bad = || format!("\"{}\" is not a pan position: type C, 30L, 30R or -100..100", text.trim());
    let v: f32 = if t == "C" || t == "0" {
        0.0
    } else if let Some(n) = t.strip_suffix('L') {
        -n.trim().parse::<f32>().map_err(|_| bad())?
    } else if let Some(n) = t.strip_suffix('R') {
        n.trim().parse::<f32>().map_err(|_| bad())?
    } else {
        t.parse::<f32>().map_err(|_| bad())?
    };
    if !(-100.0..=100.0).contains(&v) {
        return Err(format!("{} was not applied: pan goes from 100L to 100R", text.trim()));
    }
    Ok(v / 100.0)
}

fn strip(s: &App, t: &Theme, o: &crate::mixer_opts::MixerOpts, tr: &Track, info: Option<&StripInfo>, peak: Option<(f32, bool)>) -> El {
    let id = tr.id;
    // W15: the strip is drawn with the engine's mixer view options (`mixer_opts.rs`).
    let sw = o.width;
    let p = db_to_fader(tr.volume_db);
    let travel = STRIP_METER_H - THUMB_H;
    let zero = (1.0 - db_to_fader(0.0)) * travel + THUMB_H / 2.0;
    let fader = el().key(format!("fader-{id}")).size(26.0, STRIP_METER_H).cursor(Cursor::ResizeRow)
        .role("slider").label(format!("{} volume", tr.name)).a11y_value(fader_text(tr.volume_db)).range_value(tr.volume_db as f64, -60.0, 6.0).range_step(1.0).focusable(true)
        .child(el().absolute(11.0, 0.0).size(4.0, STRIP_METER_H).radius(2.0).fill(t.bg).border(1.0, t.line))
        .child(el().absolute(4.0, zero).size(18.0, 1.0).fill(t.text_faint))
        .child(el().absolute(2.0, (1.0 - p) * travel).size(22.0, THUMB_H).radius(3.0).fill(t.text_dim).border(1.0, t.bg)
            .child(el().absolute(3.0, THUMB_H / 2.0 - 1.0).size(16.0, 2.0).fill(t.bg)))
        .on_step(move |s: &mut App, steps: i32, _tx: &mut Tx| {
            // Arrows: 1 dB a step (fine values: Shift-drag or the typed entry).
            let db = s.project.track(id).map_or(0.0, |t| t.volume_db);
            let next = if db <= -60.0 && steps > 0 { -59.0 } else { ((db + steps as f32) * 10.0).round() / 10.0 };
            s.run(Command::SetVolume(id, next.clamp(-60.0, 6.0)));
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
    let pan = el().key(format!("pan-{id}")).size(56.0, 14.0).cursor(Cursor::ResizeColumn).role("slider").label(format!("{} pan", tr.name)).a11y_value(pan_speech(tr.pan)).range_value((tr.pan * 100.0).round() as f64, -100.0, 100.0).range_step(5.0).focusable(true)
        .child(el().absolute(0.0, 5.0).size(56.0, 4.0).radius(2.0).fill(t.bg).border(1.0, t.line))
        .child(el().absolute(27.5, 3.0).size(1.0, 8.0).fill(t.text_faint))
        .child(el().absolute(28.0 + tr.pan * 25.0 - 3.0, 2.0).size(6.0, 10.0).radius(2.0).fill(t.text_dim))
        .on_step(move |s: &mut App, steps: i32, _tx: &mut Tx| {
            let pan = s.project.track(id).map_or(0.0, |t| t.pan);
            s.run(Command::SetPan(id, ((pan + steps as f32 * 0.05).clamp(-1.0, 1.0) * 100.0).round() / 100.0));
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
                    let k = if tx.mods().shift { 0.25 } else { 1.0 };
                    let v = ((d.data + d.dx * k / 50.0).clamp(-1.0, 1.0) * 100.0).round() / 100.0;
                    if let Some(t) = s.project.track_mut(id) { t.pan = if v.abs() < 0.04 && k == 1.0 { 0.0 } else { v }; }
                }
                Phase::Up => {
                    if d.cancelled() { s.cancel_gesture() } else { s.end_gesture() }
                }
            }
            tx.instant();
        });
    let out = match (tr.kind, info.and_then(|i| i.feeds.as_ref())) {
        (TrackKind::Master, _) => "Output".to_string(),
        (_, Some((_, name))) if tr.kind.is_lane() => name.clone(),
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
    let by_solo = info.is_some_and(|i| i.by_solo);
    let devices: Vec<&crate::mixer_model::DeviceView> = info.into_iter().flat_map(|i| i.chains.iter()).flat_map(|c| c.devices.iter()).collect();
    let off = devices.iter().filter(|d| !d.enabled).count();
    let fx = match (devices.len(), off) {
        (0, _) => String::new(),
        (n, 0) => format!(" · {n} FX"),
        (n, o) => format!(" · {n} FX, {o} off"),
    };
    let audible = s.project.audible(tr) && !by_solo;
    let mute_name = if by_solo { format!("Mute {} (now silenced by the solo of {})", tr.name, soloists(s)) } else { format!("Mute {}", tr.name) };
    // W15: a narrow strip is not as wide as mute, solo and the clip light side by side: they wrap.
    let mut toggles = row().gap(2.0).flex_wrap().justify_center().max_w(sw)
        .child(on_cmd(letter_toggle(t, "M", tr.mute, t.mute, if tr.mute { "Unmute" } else { "Mute" }).label(mute_name).description("").key(format!("strip-mute-{id}")), Command::SetMute(id, !tr.mute)))
        .child(if tr.kind == TrackKind::Master { el().size(TARGET, TARGET) } else {
            on_cmd(letter_toggle(t, "S", tr.solo, t.solo, if tr.solo { "Unsolo" } else { "Solo" }).label(format!("Solo {}", tr.name)).description("").key(format!("strip-solo-{id}")), Command::SetSolo(id, !tr.solo))
        });
    if let Some((db, clipped)) = peak {
        let what = format!("Clip light, {}: {}; held peak {}. Press to clear every clip light and held peak", tr.name, if clipped { "clipped" } else { "not clipped" }, if db <= -119.0 { "none".to_string() } else { format!("{db:.1} dB") });
        let lamp = el().key(format!("cliplight-{id}")).size(16.0, TARGET).radius(3.0).role("button").label(what.clone()).help(what).focusable(true).cursor(Cursor::Pointer)
            .fill(if clipped { t.meter_hot } else { t.bg }).border(1.0, if clipped { t.meter_hot } else { t.line })
            .child(label("C", T_SMALL, if clipped { t.on_accent } else { t.text_faint }).absolute(4.0, 5.0));
        toggles = toggles.child(on_cmd(lamp, Command::ClearClips));
    }
    let name_color = if audible { t.text } else { t.text_faint };
    let mut e = col().key(format!("strip-{id}")).role("group").label(format!("{} channel strip", tr.name)).help(crate::devices_w9::strip_tip(s, info, &tr.name)).w(sw).h_full().items_center().gap(3.0).pt(0.0).pb(4.0)
        .border_sides([0.0, 1.0, 0.0, 0.0], t.line)
        .child(el().w_full().h(if selected { 5.0 } else { 3.0 }).fill(t.track(tr.color)))
        .child(on_cmd(row().key(format!("strip-name-{id}")).role("button").label(format!("Select {}", tr.name)).focusable(true).cursor(Cursor::Pointer).max_w(sw - 8.0)
            .child(label(tr.name.clone(), T_LABEL, name_color).truncate()), Command::SelectTrack(id)));
    if o.number {
        let n = info.and_then(|i| i.channel.as_deref()).and_then(|c| s.engine.mixer_view().and_then(|m| m.channels.iter().position(|x| x.0 == c)));
        e = e.child(label(n.map_or("-".to_string(), |n| format!("#{n}")), T_SMALL, t.text_faint).key(format!("strip-number-{id}")));
    }
    // W19: in MIDI learn the pan and the fader have their buttons (`learn.rs`).
    let learn = |key: &str, param: &str| {
        let place = crate::learn::Place::own(info?.channel.as_deref()?, param);
        crate::learn::buttons(s, t, &format!("{key}-{id}"), &format!("{} {param}", tr.name), &place).map(|b| b.flex_wrap().justify_center().max_w(sw - 4.0))
    };
    if o.pan {
        e = e.child(row().center_y().gap(4.0).child(hint(pan, s, "Pan. Drag sideways (Shift for fine moves); double-click to centre; arrows when focused")))
            .children(learn("pan", "pan"));
    }
    let kind_line = if by_solo { "BY SOLO".to_string() } else if o.inserts { format!("{kind}{fx}") } else { kind.to_string() };
    // W17: a bus's kind line opens its menu (Freeze / Unfreeze), as a right-click on the strip does.
    let bus = crate::bus_menu::bus(s, id);
    let frozen = bus.as_ref().is_some_and(|b| b.1);
    let kind_line = label(if frozen { format!("FROZEN{fx}") } else { kind_line }, T_SMALL, if by_solo { t.solo } else if frozen { t.accent } else { t.text_faint }).truncate().max_w(sw - 8.0).key(format!("strip-kind-{id}"));
    if bus.is_some() {
        e = e.on_secondary_press(move |s: &mut App, p, _tx: &mut Tx| crate::bus_menu::open(s, id, Some([p.x, p.y])));
    }
    e = e.child(if bus.is_some() { crate::bus_menu::opener(t, id, &tr.name, frozen, kind_line) } else { kind_line })
        .child(row().gap(6.0).child(meter).child(hint(fader, s, "Volume fader. Drag (Shift for fine moves); double-click for 0 dB; arrows when focused (1 dB a step); type a value in the inspector")))
        .child(label(fader_text(tr.volume_db).replace(" (silent)", ""), T_NUM_SMALL, t.text).key(format!("db-{id}")))
        .children(learn("fader", "volume"));
    if o.meter_info {
        // The Qt strip's meter line: the held pre-fader peak (the engine's reading).
        let pk = peak.map_or("pk -".to_string(), |(db, _)| if db <= -119.0 { "pk -inf".into() } else { format!("pk {db:.1}") });
        e = e.child(label(pk, T_NUM_SMALL, t.text_faint).key(format!("strip-meterline-{id}")));
    }
    e = e.child(toggles);
    if o.sends {
        let sends: Vec<String> = info.map(|i| i.sends.iter().map(|x| x.to.clone()).collect()).unwrap_or_default();
        let text = if sends.is_empty() { "no sends".to_string() } else { format!("to {}", sends.join(", ")) };
        e = e.child(label(text.clone(), T_SMALL, t.text_faint).truncate().max_w(sw - 6.0).key(format!("strip-sends-{id}")).help(format!("Sends of {}: {text}", tr.name)));
    }
    if !o.compact {
        e = e.child(row().center_y().gap(3.0).child(icon(&icons::ARROW_RIGHT, 10.0).color(t.text_faint)).child(label(out, T_SMALL, t.text_dim).truncate().max_w(sw - 22.0)));
    }
    if selected {
        e = e.fill(t.control);
    }
    if matches!(tr.kind, TrackKind::Bus | TrackKind::Master) {
        e = e.fill(if selected { t.control } else { t.bar });
    }
    e
}

/// "pan 20% left", "pan centre": what a screen reader says for a pan control.
pub fn pan_speech(pan: f32) -> String {
    let p = (pan * 100.0).round() as i32;
    match p {
        0 => "pan centre".into(),
        p if p < 0 => format!("pan {}% left", -p),
        p => format!("pan {p}% right"),
    }
}

fn soloists(s: &App) -> String {
    let names = s.engine.mixer_view().map(|m| m.soloists.clone()).unwrap_or_default();
    if names.is_empty() { "another track".into() } else { names.join(", ") }
}

pub fn view(s: &App, t: &Theme) -> El {
    let view = s.mixer_view.clone();
    let mut strips = row().key("mixer").role("region").label("Mixer").grow(1.0).min_h(0.0).w_full().scroll_x()
        .on_scroll_offset(move |at: rune::ScrollPos| view.set((at.offset[0], at.viewport[0])));
    let mv = s.engine.mixer_view();
    // W15: the engine's mixer view options: the strip width, the sections, and which channels show.
    let o = crate::mixer_opts::of(s);
    let sw = o.width;
    let shown = |tr: &Track| o.shows(mv.and_then(|m| m.strip(tr.id)).and_then(|i| i.channel.as_deref()));
    let n = s.project.tracks.iter().filter(|t| ((t.kind.is_lane() && t.strip) || matches!(t.kind, TrackKind::Bus | TrackKind::Master)) && shown(t)).count();
    // The strips in [lo, hi) are built; the others are spacers of their width (the scroll range,
    // and where each strip is, stay as if all were there).
    let (off, vw) = s.mixer_view.get();
    let (lo, hi) = if n <= STRIPS_ALWAYS_BUILT { (0, usize::MAX) } else {
        let vw = if vw > 0.0 { vw } else { 1600.0 };
        (((off - vw) / sw).floor().max(0.0) as usize, ((off + 2.0 * vw) / sw).ceil() as usize)
    };
    let peaks = &s.engine.snapshot().peaks;
    // U8: a strip is rebuilt only when what it shows changed, not on every frame of a clip drag.
    let memo_strip = |tr: &Track| {
        let out = tr.output.and_then(|b| s.project.track(b)).map(|b| b.name.clone());
        let info = mv.and_then(|m| m.strip(tr.id));
        let peak = peaks.iter().find(|p| p.0 == tr.id).map(|p| (p.1, p.2));
        let pk = peak.map(|(db, c)| ((db * 10.0).round() as i32, c));
        let ver = (crate::timeline::track_hash(tr), s.sel == Selection::Track(tr.id), s.project.audible(tr), out, s.theme, s.meter(tr.id).is_some(), info.map(info_hash), pk, mv.map(|m| m.soloists.len()),
            // W9: the tooltip's delay compensation (`pdc.report`) is part of what the strip shows.
            crate::devices_w9::strip_tip(s, info, &tr.name), format!("{o:?}{:?}{}", crate::bus_menu::bus(s, tr.id), crate::learn::version(s)));
        rune::memo(format!("strip-{}", tr.id), ver, || strip(s, t, &o, tr, info, peak))
    };
    // Lane strips, a separator (`None`), then buses and the master.
    let order: Vec<Option<&Track>> = s.project.tracks.iter().filter(|t| t.kind.is_lane() && t.strip && shown(t)).map(Some)
        .chain(std::iter::once(None))
        .chain(s.project.tracks.iter().filter(|t| matches!(t.kind, TrackKind::Bus | TrackKind::Master) && shown(t)).map(Some))
        .collect();
    let (mut index, mut skipped) = (0usize, 0usize);
    for item in order {
        let Some(tr) = item else {
            if skipped > 0 {
                strips = strips.child(el().w(skipped as f32 * sw).h_full());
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
            strips = strips.child(el().w(skipped as f32 * sw).h_full());
            skipped = 0;
        }
        strips = strips.child(memo_strip(tr));
    }
    if skipped > 0 {
        strips = strips.child(el().w(skipped as f32 * sw).h_full());
    }
    if mv.is_some() {
        let add = col().key("mixer-add-channel").w(44.0).h(64.0).mx(8.0).my(8.0).center().gap(2.0).radius(4.0).border(1.0, t.line).role("button").label("Add mixer channel").focusable(true).cursor(Cursor::Pointer).hover(t.control_hover)
            .child(icon(&icons::PLUS, 14.0).color(t.text_dim)).child(label("Add", T_SMALL, t.text_dim));
        strips = strips.child(hint(on_cmd(add, Command::AddChannel), s, "Add an empty mixer channel (a bus). Route tracks into it from the inspector. One undo step"));
    }
    // W19: MIDI learn for the faders and pans; its line is there only in the mode.
    let Some(d) = s.engine.desk().filter(|_| mv.is_some()) else { return strips };
    let strips = strips.child(col().mx(4.0).my(8.0).child(crate::learn::toggle(s, t, "mixer-learn".into())));
    if !crate::learn::on(s) {
        return strips;
    }
    col().grow(1.0).min_h(0.0).w_full().child(row().w_full().px(8.0).child(crate::learn::bar(t, d))).child(strips)
}

fn info_hash(i: &StripInfo) -> u64 {
    use std::hash::{Hash, Hasher};
    let mut h = std::collections::hash_map::DefaultHasher::new();
    format!("{i:?}").hash(&mut h);
    h.finish()
}

// ---- commands ---------------------------------------------------------------------------------

impl App {
    /// The mixer and device commands (Q050-511). Each engine action is one UI step; a refusal before
    /// anything is sent, or the engine's own, is said in the status line.
    pub fn run_mixer(&mut self, c: Command) {
        let Some(mv) = self.engine.mixer_view().cloned() else {
            if !matches!(c, Command::EffectPicker(None) | Command::ShowDevice(None)) {
                self.status = "Mixer channels and effects are the engine's: the demo's simulation has none (start with --engine-bin)".into();
            }
            return;
        };
        let name = |s: &App, id: TrackId| s.project.track(id).map_or(String::new(), |t| t.name.clone());
        match c {
            Command::OwnChannel(id) => {
                let Some(tr) = self.project.track(id).cloned() else { return };
                if !tr.kind.is_editable_lane() {
                    self.status = format!("\"{}\" has no mixer channel to change: only instrument and audio tracks feed one", tr.name);
                    return;
                }
                if tr.strip {
                    self.status = format!("\"{}\" already has a mixer channel of its own", tr.name);
                    return;
                }
                let local = self.project.fresh_id();
                self.mixer_intent(MixerIntent::OwnChannel { track: id, local }, "Give track its own channel", format!("Giving \"{}\" a mixer channel of its own (two engine steps, one Undo)", tr.name));
            }
            Command::AddChannel => {
                let local = self.project.fresh_id();
                self.mixer_intent(MixerIntent::AddChannel { local }, "Add mixer channel", "Adding a mixer channel".into());
            }
            Command::RemoveChannel(strip) => {
                let Some(ch) = mv.strip(strip).and_then(|i| i.channel.clone()) else {
                    self.status = "That strip has no channel the engine named".into();
                    return;
                };
                let what = name(self, strip);
                self.mixer_intent(MixerIntent::RemoveChannel { channel: ch }, "Remove mixer channel", format!("Removing the channel \"{what}\" (its tracks go to the master; Undo brings it back)"));
            }
            Command::RouteTrack { track, channel } => {
                let to = mv.channels.iter().find(|c| c.0 == channel).map(|c| c.1.clone()).unwrap_or(channel.clone());
                let what = name(self, track);
                self.mixer_intent(MixerIntent::RouteTrack { track, channel }, "Route track", format!("\"{what}\" now feeds {to}"));
            }
            Command::RouteTrackStep(track, dir) => {
                let cur = mv.strip(track).and_then(|i| i.feeds.as_ref()).map(|f| f.0.clone());
                let i = cur.and_then(|c| mv.channels.iter().position(|x| x.0 == c));
                let n = mv.channels.len() as i64;
                if n == 0 {
                    return;
                }
                let next = i.map_or(0, |i| (i as i64 + dir as i64).rem_euclid(n)) as usize;
                let channel = mv.channels[next].0.clone();
                self.run_mixer(Command::RouteTrack { track, channel });
            }
            Command::ClearClips => {
                self.engine.clear_clips();
                self.status = "Clip lights and held peaks cleared (meter state: nothing to undo)".into();
            }
            Command::InsertEffect { target, device } => {
                let Some(e) = mv.catalog.iter().find(|e| e.device == device || e.name == device).cloned() else {
                    self.status = format!("No effect \"{device}\" in the engine's list{}", mv.catalog_note.as_deref().map(|n| format!(" ({n})")).unwrap_or_default());
                    return;
                };
                if let Some(p) = &e.problem {
                    self.status = format!("{} was not inserted: {p}", e.name);
                    return;
                }
                let local = self.project.fresh_id();
                self.fx_picker = None;
                self.mixer_intent(MixerIntent::Insert { target, device: e.device.clone(), name: e.name.clone(), local }, "Insert effect", format!("Inserting {}", e.name));
            }
            Command::RemoveEffect { target, plugin } => {
                let what = mv.device(&target, &plugin).map_or(plugin.clone(), |d| d.name.clone());
                if self.fx_open.as_ref().is_some_and(|o| o.1 == plugin) {
                    self.fx_open = None;
                }
                self.mixer_intent(MixerIntent::Remove { target, plugin }, "Remove effect", format!("Removing {what} (Undo puts it back with its settings)"));
            }
            Command::BypassEffect { target, plugin, bypass } => {
                let what = mv.device(&target, &plugin).map_or(plugin.clone(), |d| d.name.clone());
                self.mixer_intent(MixerIntent::Bypass { target, plugin, bypass }, if bypass { "Bypass effect" } else { "Turn effect on" }, format!("{what} {}", if bypass { "bypassed" } else { "on" }));
            }
            Command::MoveEffect { target, plugin, position } => {
                let what = mv.device(&target, &plugin).map_or(plugin.clone(), |d| d.name.clone());
                self.mixer_intent(MixerIntent::Move { target, plugin, position }, "Move effect", format!("{what} moved to slot {}", position + 1));
            }
            Command::SetParam { target, plugin, index, value } => {
                if let Some(p) = mv.device(&target, &plugin).and_then(|d| d.params.iter().find(|p| p.index == index)) {
                    if !(p.min..=p.max).contains(&value) {
                        self.status = format!("{} was not changed: {value} is outside its range {}..{}", p.name, p.min, p.max);
                        return;
                    }
                }
                self.mixer_intent(MixerIntent::Param { target, plugin, index, value }, "Change effect parameter", String::new());
            }
            Command::EffectPicker(target) => self.fx_picker = target,
            Command::ShowDevice(d) => self.fx_open = d,
            _ => {}
        }
    }

    fn mixer_intent(&mut self, m: MixerIntent, label: &'static str, ok: String) {
        match self.engine.intent(&self.project, &crate::engine::Intent::Mixer(m)) {
            Some(Ok(())) => {
                self.record_engine_step(label);
                if !ok.is_empty() {
                    self.status = ok;
                }
            }
            Some(Err(e)) => self.status = format!("Not done: {e}"),
            None => self.status = "This engine has no mixer actions".into(),
        }
    }
}
