//! W9: a built-in instrument's panel (the Qt instrument window's Plugin page) for the selected
//! instrument track: the engine's parameters of its instrument (`dsp.get_state`'s `inst`, through
//! the store), grouped and named from the engine's own names, each a drawn control: a knob (drag up
//! or down, Shift fine; arrows step by the engine's step; Enter types a value, checked against the
//! range and refused, never clamped), a switch for a boolean, a row of numbered choices for a small
//! integer selector (a wave shape: the engine names no choice), read-only values shown and never
//! written. A drag streams `plugin.param_set` and is one undo step (the Q050-515 path).
//!
//! Groups come from the names: parameters sharing a number token ("Osc 1 volume", "Modulation type
//! 1") form a group named by their commonest prefix ("Osc 1"); a unit token of a letter and a digit
//! ("Volume A1", "Panning A1") names its group ("A1"); otherwise a first word shared by two or more
//! parameters ("VCF Cutoff", "VCF Resonance": "VCF"); a tempo-sync "Numerator" / "Denominator"
//! stays with the parameter before it; a group of one and the rest are "General".
//!
//! The first column is the instrument itself: its name, and the file it opens (`plugin.open_file`:
//! a sample in the Audio File Processor, an .sfz in the SFZ Player; the engine refuses a file the
//! instrument does not open, in its words).
//!
//! The engine's parameter metadata carries no names for a selector's choices (a wave shape is 0..7)
//! and none of the instruments' drawn graphs (a wavetable, an envelope picture): the choices are
//! numbered and the graphs are not shown (W9 report).

use rune::{Cursor, Drag, El, Phase, Tx, canvas, el, row};

use crate::command::Command;
use crate::desk_ui::{column, note};
use crate::mixer_model::{DeviceView, ParamView, param_step, param_text};
use crate::plugins::PluginCmd;
use crate::state::*;
use crate::theme::*;
use crate::ui::{entry, label, on_cmd, toggle};

pub fn wants(_s: &App) -> Vec<(String, serde_json::Value)> {
    vec![("oop.get_state".to_string(), serde_json::json!({}))]
}

fn number_token(name: &str) -> Option<String> {
    name.split_whitespace().find(|w| w.chars().all(|c| c.is_ascii_digit())).map(String::from)
}

/// A unit named by a capital and a digit: the "A1" of "Volume A1".
fn unit_token(name: &str) -> Option<String> {
    name.split_whitespace().find(|w| { let c: Vec<char> = w.chars().collect(); c.len() == 2 && c[0].is_ascii_uppercase() && c[1].is_ascii_digit() }).map(String::from)
}

fn tempo_sync(name: &str) -> bool {
    name == "Numerator" || name == "Denominator"
}

/// The parameters in named groups, in first-appearance order.
pub fn groups(params: &[ParamView]) -> Vec<(String, Vec<ParamView>)> {
    let mut out: Vec<(String, Vec<ParamView>)> = Vec::new();
    let first = |n: &str| n.split_whitespace().next().unwrap_or("").to_string();
    let plain = |n: &str| number_token(n).is_none() && unit_token(n).is_none() && !tempo_sync(n);
    let mut last = "General".to_string();
    for p in params {
        let g = match number_token(&p.name) {
            _ if tempo_sync(&p.name) => last.clone(),
            None if unit_token(&p.name).is_some() => unit_token(&p.name).unwrap_or_default(),
            Some(num) => {
                // The commonest "<words> <num>" prefix among the parameters carrying that number.
                let mut best: Vec<(String, usize)> = Vec::new();
                for q in params.iter().filter(|q| number_token(&q.name).as_deref() == Some(num.as_str())) {
                    let words: Vec<&str> = q.name.split_whitespace().collect();
                    if let Some(i) = words.iter().position(|w| *w == num) {
                        let pre = words[..=i].join(" ");
                        match best.iter_mut().find(|b| b.0 == pre) { Some(b) => b.1 += 1, None => best.push((pre, 1)) }
                    }
                }
                best.sort_by(|a, b| b.1.cmp(&a.1));
                best.first().map_or(num, |b| b.0.clone())
            }
            None if params.iter().filter(|q| plain(&q.name) && first(&q.name) == first(&p.name)).count() >= 2 => first(&p.name),
            None => "General".to_string(),
        };
        last = g.clone();
        match out.iter_mut().find(|x| x.0 == g) {
            Some(x) => x.1.push(p.clone()),
            None => out.push((g, vec![p.clone()])),
        }
    }
    // A group of one says nothing: its parameter joins "General" (kept where General first stood,
    // or at the end).
    let (many, single): (Vec<_>, Vec<_>) = out.into_iter().partition(|g| g.1.len() > 1 || g.0 == "General");
    let mut out = many;
    let loose: Vec<ParamView> = single.into_iter().flat_map(|g| g.1).collect();
    if !loose.is_empty() {
        match out.iter_mut().find(|x| x.0 == "General") {
            Some(x) => { x.1.extend(loose); x.1.sort_by_key(|p| p.index); }
            None => out.push(("General".to_string(), loose)),
        }
    }
    out
}

/// A selector the engine leaves unnamed: an integer step over at most 12 values.
fn selector(p: &ParamView) -> bool {
    p.step >= 1.0 && p.min.fract() == 0.0 && (p.max - p.min) <= 11.0 && p.max > p.min && !p.boolean
}

/// Drawn as a knob: not read-only, not a switch, not a named selector (a wave shape, a type, a mode).
fn is_knob(p: &ParamView) -> bool {
    !p.read_only && !p.boolean && !(selector(p) && p.name.to_lowercase().split_whitespace().any(|w| matches!(w, "shape" | "type" | "mode" | "wave" | "waveform" | "model" | "pattern")))
}

fn arc(cx: f32, cy: f32, r: f32, a0: f32, a1: f32) -> Vec<[f32; 2]> {
    (0..=24).map(|k| { let a = a0 + (a1 - a0) * k as f32 / 24.0; [cx + r * a.cos(), cy + r * a.sin()] }).collect()
}

fn knob(s: &App, t: &Theme, tg: &str, d: &DeviceView, p: &ParamView) -> El {
    let shown = s.plugins.drag.as_ref().filter(|x| x.target == tg && x.plugin == d.id && x.index == p.index).map_or(p.value, |x| x.value);
    let pv = ParamView { value: shown, ..p.clone() };
    let text = param_text(&pv);
    let frac = if p.max > p.min { ((shown - p.min) / (p.max - p.min)).clamp(0.0, 1.0) as f32 } else { 0.0 };
    let (a0, a1) = (0.75 * std::f32::consts::PI, 2.25 * std::f32::consts::PI);
    let sh = rune::Shape::new().stroke(arc(20.0, 20.0, 15.0, a0, a1), 3.0, t.line).stroke(arc(20.0, 20.0, 15.0, a0, a0 + (a1 - a0) * frac), 3.0, t.accent);
    let (tg1, id1, tg2, id2, pv2, ix) = (tg.to_string(), d.id.clone(), tg.to_string(), d.id.clone(), pv.clone(), p.index);
    let k = el().key(format!("synth-knob-{}", p.index)).size(40.0, 40.0).role("slider").label(format!("{} of {}", p.name, d.name)).a11y_value(text.clone())
        .range_value(shown, p.min, p.max).range_step(if p.step > 0.0 { p.step } else { (p.max - p.min) / 100.0 }).focusable(true).focus_ring(2.0, 1.0, t.accent).cursor(Cursor::ResizeRow)
        .help(format!("{}: {text} ({} to {}). Drag up or down (Shift: fine), arrows step, Enter types a value", p.name, crate::plugins::num(p.min), crate::plugins::num(p.max)))
        .child(canvas(sh).absolute(0.0, 0.0).size(40.0, 40.0).inert())
        .on_step(move |s: &mut App, steps: i32, _tx: &mut Tx| {
            let cur = s.param_of(&tg1, &id1, ix).unwrap_or_else(|| pv2.clone());
            let v = param_step(&cur, steps as f64);
            if v == cur.value { s.status = format!("{} is at the end of its range", cur.name); return; }
            s.run(Command::SetParam { target: tg1.clone(), plugin: id1.clone(), index: ix, value: v });
        })
        .on_key({ let (tg, id) = (tg.to_string(), d.id.clone()); move |s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| {
            if ev.key != rune::Key::Enter { return false; }
            s.run(Command::Plugin(PluginCmd::EditValue(Some((tg.clone(), id.clone(), ix)))));
            true
        } })
        .on_drag(move |s: &mut App, g: &mut Drag, tx: &mut Tx| {
            let span = pv.max - pv.min;
            match g.phase {
                Phase::Down => s.run(Command::Plugin(PluginCmd::Drag { target: tg2.clone(), plugin: id2.clone(), index: ix, value: pv.value, begin: true })),
                Phase::Move => {
                    let from = s.plugins.drag.as_ref().map_or(pv.value, |d| d.from);
                    let per = if tx.mods().shift { 600.0 } else { 150.0 };
                    let mut v = (from - g.dy as f64 / per * span).clamp(pv.min, pv.max);
                    if pv.step > 0.0 { v = pv.min + ((v - pv.min) / pv.step).round() * pv.step; }
                    s.run(Command::Plugin(PluginCmd::Drag { target: tg2.clone(), plugin: id2.clone(), index: ix, value: v.clamp(pv.min, pv.max), begin: false }));
                }
                Phase::Up => s.run(Command::Plugin(PluginCmd::DragEnd { cancel: g.cancelled() })),
            }
            tx.instant();
        });
    let editing = s.plugins.editing.as_ref().is_some_and(|e| e.0 == tg && e.1 == d.id && e.2 == p.index);
    let val: El = if editing {
        entry(t, "synth-entry", &format!("Type a value for {} ({} to {})", p.name, crate::plugins::num(p.min), crate::plugins::num(p.max)), 64.0, &s.plugins.edit, |s| &mut s.plugins.edit, |s, text| {
            let Some((tg, pl, ix)) = s.plugins.editing.clone() else { return true };
            s.typed_param(&tg, &pl, ix, &text)
        })
    } else {
        label(text, T_NUM_SMALL, t.text_dim)
    };
    rune::col().w(72.0).gap(1.0).child(k).child(label(short(&p.name), T_SMALL, t.text).truncate().w(70.0)).child(val)
}

fn short(name: &str) -> String {
    let w: Vec<&str> = name.split_whitespace().collect();
    if let Some(u) = unit_token(name).filter(|_| w.len() > 1) {
        return w.iter().filter(|x| **x != u).copied().collect::<Vec<_>>().join(" ");
    }
    match w.iter().position(|x| x.chars().all(|c| c.is_ascii_digit())) {
        Some(i) if i + 1 < w.len() => w[i + 1..].join(" "),
        _ => name.to_string(),
    }
}

fn choices(t: &Theme, tg: &str, d: &DeviceView, p: &ParamView) -> El {
    let mut r = row().gap(2.0).flex_wrap().key(format!("synth-sel-{}", p.index)).role("radiogroup").label(format!("{} of {} (the engine names no choice)", p.name, d.name)).child(label(short(&p.name), T_SMALL, t.text).w(90.0));
    let mut v = p.min;
    while v <= p.max + 1e-9 {
        let on = (p.value - v).abs() < 1e-6;
        r = r.child(on_cmd(toggle(t, on, t.accent).key(format!("synth-sel-{}-{}", p.index, v as i64)).label(format!("{} {}", p.name, v as i64)).child(label(format!("{}", v as i64), T_SMALL, if on { t.on_accent } else { t.text_dim })), Command::SetParam { target: tg.into(), plugin: d.id.clone(), index: p.index, value: v }));
        v += p.step.max(1.0);
    }
    r
}

fn control(s: &App, t: &Theme, tg: &str, d: &DeviceView, p: &ParamView) -> El {
    if p.read_only {
        return label(format!("{}: {} (read-only)", short(&p.name), param_text(p)), T_SMALL, t.text_faint).key(format!("synth-ro-{}", p.index));
    }
    if p.boolean {
        let on = p.value >= 0.5;
        return on_cmd(toggle(t, on, t.accent).key(format!("synth-switch-{}", p.index)).label(format!("{} of {}", p.name, d.name)).child(label(format!("{} {}", short(&p.name), if on { "on" } else { "off" }), T_SMALL, if on { t.on_accent } else { t.text_dim })), Command::SetParam { target: tg.into(), plugin: d.id.clone(), index: p.index, value: if on { 0.0 } else { 1.0 } });
    }
    if !is_knob(p) {
        return choices(t, tg, d, p);
    }
    knob(s, t, tg, d, p)
}

pub fn view(s: &App, t: &Theme) -> El {
    let r0 = row().grow(1.0).min_w(0.0).h_full().gap(1.0).scroll_x();
    let found = s.focus_track().and_then(|id| { let tg = crate::devices_w9::trk(id); s.engine.plugins().and_then(|p| p.instrument(&tg)).cloned().map(|d| (tg, d)) });
    let Some((tg, d)) = found else {
        return r0.child(column(t, "synth-none", "Instrument panel", None).child(note(t, "Select an instrument track: its instrument's controls show here.")));
    };
    let f = crate::drum_ui::chosen(s);
    let hosting = s.engine.desk().and_then(|dk| crate::devices_w9::hosting_of(dk, &tg, "inst"));
    let mut r0 = r0.child(column(t, "synth-head", &d.name, Some(250.0))
        .child(note(t, format!("{} parameters in {} groups.", d.params.len(), groups(&d.params).len())))
        .child(crate::ui::section(t, "Hosting"))
        .children(hosting.map(|h| crate::devices_w9::hosting_row(t, "synth-host", &tg, "inst", &h)))
        .child(crate::ui::section(t, "File"))
        .child(crate::drum_ui::file_row(s, t, "synth"))
        .child(crate::desk_ui::btn(t, "synth-open-file".into(), "Open in instrument", format!("Open the chosen file in {} (a sample, a soundfont, an .sfz)", d.name), crate::desk_ui::act("plugin.open_file", serde_json::json!({"target": tg, "path": f}), "Open File in Instrument"))));
    for (g, ps) in groups(&d.params) {
        let mut c = column(t, &format!("synth-group-{g}"), &format!("{}: {g}", d.name), Some(if ps.len() > 6 { 330.0 } else { 250.0 }));
        let (sel, rest): (Vec<&ParamView>, Vec<&ParamView>) = ps.iter().partition(|p| !is_knob(p));
        let mut knobs = row().w_full().flex_wrap().gap(4.0);
        for p in rest {
            knobs = knobs.child(control(s, t, &tg, &d, p));
        }
        c = c.child(knobs);
        for p in sel {
            c = c.child(control(s, t, &tg, &d, p));
        }
        r0 = r0.child(c);
    }
    r0
}

#[cfg(test)]
mod tests {
    use super::*;

    fn p(name: &str) -> ParamView {
        ParamView { index: 0, name: name.into(), value: 0.0, min: 0.0, max: 1.0, step: 0.1, boolean: false, read_only: false }
    }

    #[test]
    fn parameters_group_by_their_engine_names() {
        let g = groups(&[p("Osc 1 volume"), p("Osc 1 panning"), p("Modulation type 1"), p("Osc 2 volume"), p("VCF Cutoff"), p("VCF Resonance"), p("Distortion")]);
        let names: Vec<&str> = g.iter().map(|x| x.0.as_str()).collect();
        assert_eq!(names, vec!["Osc 1", "VCF", "General"], "a group of one (Osc 2) joins General");
        assert_eq!(g[0].1.len(), 3, "the modulation type of oscillator 1 joins its group");
        assert_eq!(short("Osc 1 wave shape"), "wave shape");
        // Watsyn's units, and a tempo-sync pair that stays with its parameter.
        let g = groups(&[p("Volume A1"), p("Volume B1"), p("Panning A1"), p("Panning B1"), p("A-B Mix envelope attack"), p("Numerator"), p("Denominator"), p("A-B Mix")]);
        let names: Vec<&str> = g.iter().map(|x| x.0.as_str()).collect();
        assert_eq!(names, vec!["A1", "B1", "A-B"]);
        assert_eq!(g[2].1.len(), 4);
        assert_eq!(short("Volume A1"), "Volume");
    }
}
