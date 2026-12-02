//! W9: clip effects (Qt `ClipEffectsDialog.cpp`): the selected audio clip's own realtime effect
//! chain, which processes this clip only, before the track's effects. Read with `dsp.get_state
//! {target: clip-<n>}`; each device numbered with On/Off (`plugin.bypass`), up/down (`plugin.move`),
//! remove (`plugin.unload`) and its parameters (typed as in the Qt dialog, or steps of the engine's step; a value outside the
//! engine's range is refused, never clamped); Add effect opens the engine's effect list (`plugin.load`). Reached from
//! the Clip menu (Clip Effects...) and the Devices panel's Clip FX view.

use rune::{El, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::{DeskCmd, DeskView};
use crate::desk_ui::{act, btn, chip, column, note};
use crate::model::ClipKind;
use crate::state::*;
use crate::theme::*;
use crate::ui::label;

/// The selected audio clip's engine id and name.
pub fn clip(s: &App) -> Option<(String, String)> {
    let Selection::Clips(v) = &s.sel else { return None };
    let c = s.project.clip(*v.first()?)?;
    matches!(c.kind, ClipKind::Audio { .. }).then(|| (format!("clip-{}", c.id), c.name.clone()))
}

pub fn wants(s: &App) -> Vec<(String, Value)> {
    clip(s).map(|(c, _)| vec![("dsp.get_state".to_string(), json!({"target": c}))]).unwrap_or_default()
}

fn num(v: f64) -> String {
    crate::plugins::num(v)
}

/// A device's parameters as rows of steps (`kp` prefixes the keys; `step_name` names the undo step):
/// used for a clip effect and for a layer's instrument (`layer_ui.rs`).
#[allow(clippy::too_many_arguments)]
pub fn params(s: &App, t: &Theme, kp: &str, step_name: &'static str, c: &str, fx: &str, dn: &str, ps: &[Value]) -> El {
    let mut col = rune::col().gap(2.0).pl(12.0).key(format!("{kp}-params-{fx}")).role("group").label(format!("Parameters of {dn}"));
    for p in ps {
        let (ix, n, v) = (p["index"].as_i64().unwrap_or(0), p["name"].as_str().unwrap_or("").to_string(), p["value"].as_f64().unwrap_or(0.0));
        let (lo, hi, st) = (p["min"].as_f64().unwrap_or(0.0), p["max"].as_f64().unwrap_or(1.0), p["step"].as_f64().filter(|x| *x > 0.0).unwrap_or(0.01));
        let set = |x: f64| {
            if x < lo - 1e-9 || x > hi + 1e-9 {
                Command::Desk(DeskCmd::Say(format!("{n} is {}..{}: {} is outside it", num(lo), num(hi), num(x))))
            } else {
                act("plugin.param_set", json!({"target": c, "plugin": fx, "index": ix, "value": (x / st).round() * st}), step_name)
            }
        };
        let mut r = row().gap(3.0).center_y().role("group").label(format!("{n} of {dn}: {}", num(v))).child(label(n.clone(), T_SMALL, t.text_dim).w(120.0).truncate());
        // W15: the value is typed as in the Qt dialog (a number box over the engine's range); a switch is pressed.
        r = if p["type"] == "boolean" { r.child(label(num(v), T_NUM_SMALL, t.text).w(54.0)) } else { r.child(crate::desk_ui::value(s, t, crate::w15_fields::param_key(c, fx, ix, lo, hi), &format!("{n} of {dn} ({} to {})", num(lo), num(hi)), num(v), num(v), 54.0)) };
        if p["type"] == "boolean" {
            r = r.child(chip(t, format!("{kp}-sw-{fx}-{ix}"), if v >= 0.5 { "On" } else { "Off" }, format!("{n} of {dn}"), v >= 0.5, set(if v >= 0.5 { 0.0 } else { 1.0 })));
        } else {
            for (txt, by) in [("--", -10.0), ("-", -1.0), ("+", 1.0), ("++", 10.0)] {
                r = r.child(btn(t, format!("{kp}-p-{fx}-{ix}-{txt}"), txt, format!("{n} of {dn} {} {} step(s)", if by < 0.0 { "down" } else { "up" }, (by as f64).abs()), set(v + by * st)));
            }
        }
        col = col.child(r);
    }
    col
}

pub fn view(s: &App, t: &Theme, d: &DeskView) -> El {
    let r0 = row().grow(1.0).min_w(0.0).h_full().gap(1.0);
    let Some((c, name)) = clip(s) else {
        return r0.child(column(t, "clipfx-none", "Clip effects", None).child(note(t, "Select an audio clip: its own effects (which process this clip only, before the track's effects) show here.")));
    };
    let mut col = column(t, "clipfx", &format!("Clip effects: {name}"), None)
        .child(note(t, "These effects process this clip only, before the track's own effects."))
        .child(btn(t, "clipfx-add".into(), "Add effect...", format!("Add an effect to {name}"), Command::Desk(DeskCmd::Choose { slot: "insert".into(), value: format!("{c};0;") })));
    let Some(v) = d.get("dsp.get_state", &json!({"target": c})) else {
        return r0.child(col.child(note(t, d.failure("dsp.get_state", &json!({"target": c})).unwrap_or("Reading the clip's effects..."))));
    };
    let devs = v["chains"][0]["devices"].as_array().cloned().unwrap_or_default();
    let open = s.desk.choice("clipfx-open").unwrap_or("").to_string();
    for (i, dv) in devs.iter().enumerate() {
        let (fx, dn, on) = (dv["id"].as_str().unwrap_or("").to_string(), dv["display_name"].as_str().unwrap_or("").to_string(), dv["enabled"] != false);
        let dev = json!({"target": c, "plugin": fx});
        let with = |k: &str, x: Value| { let mut a = dev.clone(); a[k] = x; a };
        let mut r = row().gap(3.0).center_y().key(format!("clipfx-dev-{fx}")).role("listitem").label(format!("{}. {dn}, {}", i + 1, if on { "on" } else { "bypassed" }))
            .child(label(format!("{}. {dn}", i + 1), T_LABEL, t.text).grow(1.0))
            .child(chip(t, format!("clipfx-on-{fx}"), if on { "On" } else { "Off" }, format!("{dn} on (press to bypass)"), on, act("plugin.bypass", with("bypass", json!(on)), if on { "Bypass Clip Effect" } else { "Clip Effect On" })));
        if i > 0 {
            r = r.child(btn(t, format!("clipfx-up-{fx}"), "Up", format!("Move {dn} up"), act("plugin.move", with("position", json!(i - 1)), "Move Clip Effect")));
        }
        if i + 1 < devs.len() {
            r = r.child(btn(t, format!("clipfx-down-{fx}"), "Down", format!("Move {dn} down"), act("plugin.move", with("position", json!(i + 1)), "Move Clip Effect")));
        }
        r = r.child(btn(t, format!("clipfx-open-{fx}"), "Params", format!("Show or hide {dn}'s parameters"), Command::Desk(DeskCmd::Choose { slot: "clipfx-open".into(), value: if open == fx { String::new() } else { fx.clone() } })))
            .child(btn(t, format!("clipfx-rm-{fx}"), "Remove", format!("Remove {dn} from the clip"), act("plugin.unload", dev.clone(), "Remove Clip Effect")));
        col = col.child(r);
        if open == fx {
            col = col.child(params(s, t, "clipfx", "Clip Effect Parameter", &c, &fx, &dn, dv["parameters"].as_array().map(Vec::as_slice).unwrap_or(&[])));
        }
    }
    if devs.is_empty() {
        col = col.child(note(t, "No clip effects."));
    }
    let r0 = r0.child(col);
    match s.desk.choice("insert").filter(|x| !x.is_empty()) {
        Some(at) => r0.child(crate::cards_ui::picker(s, t, at)),
        None => r0,
    }
}
