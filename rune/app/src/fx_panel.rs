//! A strip's device chains in the inspector (Q050-511): insert from the engine's effect list,
//! reorder, bypass, remove, and a generic parameter list.
//!
//! Every action is a `Command` the engine carries out (one undo step each); the chain shown is the
//! engine's (`dsp.get_state`, followed through events and undo), never a UI copy. An effect the
//! engine cannot load is listed with its reason and cannot be picked; a refusal is said.
//!
//! **Seam for Q050-515.** [`params`] is the whole parameter view: it reads `DeviceView::params` and
//! sends `Command::SetParam`. The full parameter view (and native editor windows) replaces this one
//! function; nothing else here knows about parameters.

use rune::{Cursor, El, col, icon, row};

use crate::command::Command;
use crate::icons;
use crate::mixer_model::{ChainView, DeviceView, MixerView, param_step, param_text};
use crate::model::*;
use crate::state::*;
use crate::theme::*;
use crate::ui::{button, hint, icon_button, label, on_cmd, toggle};

fn small(t: &Theme, ic: &'static rune::Icon, what: &str, key: String, c: Command) -> El {
    on_cmd(icon_button(t, ic, what).key(key).w(TARGET).h(TARGET), c)
}

fn device(s: &App, t: &Theme, ch: &ChainView, i: usize, d: &DeviceView) -> El {
    let (target, id) = (ch.target.clone(), d.id.clone());
    let n = ch.devices.len();
    let open = s.fx_open.as_ref().is_some_and(|o| o.0 == target && o.1 == id);
    let state = if d.pending { "being inserted" } else if d.enabled { "on" } else { "bypassed" };
    let mut r = row().key(format!("fx-{target}-{id}")).role("group").label(format!("{} {}, slot {} of {n}, {state}", d.name, ch.title.to_lowercase(), i + 1)).center_y().gap(2.0).h(TARGET + 2.0)
        .child(label(format!("{}. {}", i + 1, d.name), T_LABEL, if d.enabled { t.text } else { t.text_faint }).truncate().grow(1.0).min_w(0.0));
    if d.pending {
        return r.child(label("adding...", T_SMALL, t.text_faint));
    }
    let on = on_cmd(toggle(t, d.enabled, t.accent).key(format!("fx-bypass-{id}")).w(34.0).px(0.0).label(format!("{} on", d.name)).help(if d.enabled { "On. Press to bypass it (one undo step)" } else { "Bypassed. Press to turn it on" })
        .child(label(if d.enabled { "On" } else { "Off" }, T_SMALL, if d.enabled { t.on_accent } else { t.text_dim })), Command::BypassEffect { target: target.clone(), plugin: id.clone(), bypass: d.enabled });
    r = r.child(on);
    if i > 0 {
        r = r.child(small(t, &icons::ARROW_UP, &format!("Move {} earlier in the chain", d.name), format!("fx-up-{id}"), Command::MoveEffect { target: target.clone(), plugin: id.clone(), position: i - 1 }));
    }
    if i + 1 < n {
        r = r.child(small(t, &icons::ARROW_DOWN, &format!("Move {} later in the chain", d.name), format!("fx-down-{id}"), Command::MoveEffect { target: target.clone(), plugin: id.clone(), position: i + 1 }));
    }
    let show = if open { None } else { Some((target.clone(), id.clone())) };
    r = r.child(small(t, &icons::SLIDERS_HORIZONTAL, &format!("{} parameters of {}", if open { "Hide the" } else { "Show the" }, d.name), format!("fx-params-{id}"), Command::ShowDevice(show)));
    r = r.child(small(t, &icons::X, &format!("Remove {}", d.name), format!("fx-remove-{id}"), Command::RemoveEffect { target: target.clone(), plugin: id.clone() }));
    let mut c = col().gap(2.0).child(r);
    if open {
        c = c.child(params(t, &target, d));
    }
    c
}

/// The generic parameter list (the seam Q050-515 replaces): each parameter's value in the engine's
/// own range and units, stepped by the engine's step (Shift-free; arrows on the focused buttons).
pub fn params(t: &Theme, target: &str, d: &DeviceView) -> El {
    let mut list = col().key(format!("fx-param-list-{}", d.id)).role("group").label(format!("Parameters of {}", d.name)).gap(2.0).pl(10.0).max_h(170.0).scroll(rune::ScrollSpec { stick_bottom: false });
    if d.params.is_empty() {
        return list.child(label("The engine reports no parameters for it yet", T_SMALL, t.text_faint));
    }
    for p in &d.params {
        let set = |v: f64| Command::SetParam { target: target.to_string(), plugin: d.id.clone(), index: p.index, value: v };
        let mut r = row().center_y().gap(2.0).h(22.0)
            .child(label(p.name.clone(), T_SMALL, t.text_dim).truncate().grow(1.0).min_w(0.0))
            .child(label(param_text(p), T_NUM_SMALL, t.text).key(format!("fx-value-{}-{}", d.id, p.index)));
        if !p.read_only {
            let (lo, hi) = (param_step(p, -1.0), param_step(p, 1.0));
            r = r.child(on_cmd(icon_button(t, &icons::MINUS, &format!("Lower {} of {} (now {})", p.name, d.name, param_text(p))).key(format!("fx-dec-{}-{}", d.id, p.index)).w(20.0).h(20.0), set(lo)))
                .child(on_cmd(icon_button(t, &icons::PLUS, &format!("Raise {} of {} (now {})", p.name, d.name, param_text(p))).key(format!("fx-inc-{}-{}", d.id, p.index)).w(20.0).h(20.0), set(hi)));
        }
        list = list.child(r);
    }
    list
}

fn picker(s: &App, t: &Theme, mv: &MixerView, target: &str) -> El {
    let mut list = col().key(format!("fx-picker-{target}")).role("list").label("Effects the engine can insert").gap(2.0).max_h(160.0).scroll(rune::ScrollSpec { stick_bottom: false });
    if mv.catalog.is_empty() {
        list = list.child(label(mv.catalog_note.clone().unwrap_or_else(|| "The engine lists no effects".into()), T_SMALL, t.text_faint).wrap());
    }
    for e in &mv.catalog {
        let item = match &e.problem {
            Some(why) => row().key(format!("fx-pick-{}", e.device)).role("listitem").label(format!("{} (cannot be inserted: {why})", e.name)).h(22.0).center_y()
                .child(label(format!("{} - unavailable", e.name), T_SMALL, t.text_faint).truncate().grow(1.0).min_w(0.0)).help(why.clone()),
            None => on_cmd(row().key(format!("fx-pick-{}", e.device)).role("button").label(format!("Insert {}", e.name)).focusable(true).cursor(Cursor::Pointer).hover(t.control_hover).h(22.0).px(4.0).radius(3.0).center_y()
                .child(label(e.name.clone(), T_LABEL, t.text).truncate().grow(1.0).min_w(0.0)), Command::InsertEffect { target: target.to_string(), device: e.device.clone() }),
        };
        list = list.child(item);
    }
    let _ = s;
    col().gap(4.0).child(list).child(on_cmd(button(t).key(format!("fx-picker-close-{target}")).child(label("Close the list", T_SMALL, t.text_dim)), Command::EffectPicker(None)))
}

/// The device chains of strip (or track) `id`: the track's own effects and its channel's inserts.
pub fn chains(s: &App, t: &Theme, id: TrackId) -> El {
    let mut e = col().key("fx-chains").gap(4.0);
    let Some(mv) = s.engine.mixer_view() else {
        return e.child(label("Effects are the engine's: the demo's simulation has none.", T_SMALL, t.text_faint).wrap());
    };
    let Some(info) = mv.strip(id) else { return e };
    if !mv.chains_known {
        return e.child(label("Reading the engine's device chains...", T_SMALL, t.text_faint));
    }
    for ch in &info.chains {
        let open = s.fx_picker.as_deref() == Some(ch.target.as_str());
        e = e.child(row().center_y().justify_between().h(22.0)
            .child(label(format!("{} ({})", ch.title, if ch.devices.is_empty() { "none".to_string() } else { ch.devices.len().to_string() }), T_LABEL, t.text_dim))
            .child(hint(on_cmd(button(t).key(format!("fx-add-{}", ch.target)).label(format!("Add an effect to the {}", ch.title.to_lowercase())).child(icon(&icons::PLUS, 12.0).color(t.text)).child(label("Add", T_SMALL, t.text)),
                Command::EffectPicker(if open { None } else { Some(ch.target.clone()) })), s, "Insert an effect from the engine's list at the end of this chain. One undo step")));
        for (i, d) in ch.devices.iter().enumerate() {
            e = e.child(device(s, t, ch, i, d));
        }
        if open {
            e = e.child(picker(s, t, mv, &ch.target));
        }
    }
    e
}
