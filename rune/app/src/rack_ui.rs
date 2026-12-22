//! W9: the Devices panel's "Rack" view, the Qt mixer channel menu's Rack submenu for the selected
//! channel (`RackMenu.cpp`, `ShellCommandMenus.cpp` Rack items): the rack's status and routing
//! (`rack.set_selected`: parallel or one chain), adding and removing parallel chains, wrapping the
//! channel's devices into a chain (`rack.wrap`), the input split (`rack.split`, its modes from the
//! engine's schema, crossovers typed for bands), receiving another channel into the chain
//! (`chain.receive`), the key/velocity zones (`rack.zone_add` / `rack.zone_remove`, the Qt zone list
//! and its form: keys and velocities stepped, never clamped by the UI - the engine refuses), the
//! macros with their targets (`rack.macro_target_add` / `_remove`, the Qt "Bind to" / "Unbind"
//! menus) and the XY pad (`xy_pad.rs`). Reads and acts are the desk's (`zene_desk`).

use rune::{El, TextEdit, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::{DeskCmd, DeskView};
use crate::desk_ui::{act, btn, chip, column, note, selected_channel, value};
use crate::state::*;
use crate::theme::*;
use crate::ui::{entry, label, on_do, section};

/// The rack views' own UI state: the zone form, the XY pad's axes, the picker's filter, the drum
/// rack's selected pad and typed sample path, the canvas's cable in progress.
#[derive(Default)]
pub struct RackUi {
    /// Zone form: (chain or layer index, low key, high key, low velocity, high velocity).
    pub zone: (i64, i64, i64, i64, i64),
    pub zone_set: bool,
    pub crossovers: TextEdit,
    pub find: TextEdit,
    pub pfind: TextEdit,
    pub path: TextEdit,
    pub pad: Option<String>,
    pub pad_name: TextEdit,
    /// The XY pad's position while a drag is out (x, y), and the macros it drives.
    pub xy: Option<(f64, f64)>,
    pub xy_axes: (Option<String>, Option<String>),
    /// The canvas's cable being drawn from this node (keyboard: C then Enter on the target).
    pub cable_from: Option<String>,
    /// The canvas's selected cable (from, to) and node (0: the input).
    pub cable: Option<(String, String)>,
    pub node: Option<usize>,
}

impl RackUi {
    pub fn zone_form(&mut self) -> &mut (i64, i64, i64, i64, i64) {
        if !self.zone_set {
            self.zone = (0, 0, 127, 0, 200);
            self.zone_set = true;
        }
        &mut self.zone
    }
}

pub fn wants(s: &App) -> Vec<(String, Value)> {
    let mut w = Vec::new();
    if let Some((_, ch, _)) = selected_channel(s) {
        w.push(("rack.get_state".into(), json!({"channel": ch})));
        w.push(("dsp.get_state".into(), json!({"target": ch})));
    }
    w
}

pub fn note_name(k: i64) -> String {
    crate::model::pitch_name(k.clamp(0, 127) as u8)
}

fn rack_col(s: &App, t: &Theme, d: &DeskView, ch: &str, name: &str, r: &Value) -> El {
    let mut c = column(t, "rk-rack", &format!("Rack of {name}"), Some(300.0));
    let n = r["chain_count"].as_i64().unwrap_or(1);
    let sel = r["selected"].as_i64().unwrap_or(-1);
    c = c.child(note(t, if n <= 1 { "1 chain (the channel's own)".to_string() } else { format!("{n} chains, routed to {}", if sel < 0 { "parallel".to_string() } else { format!("chain {sel}") }) }));
    let mut route = row().w_full().flex_wrap().gap(2.0).key("rk-route").role("radiogroup").label("Route the rack to")
        .child(chip(t, "rk-route-par".into(), "Parallel", "Parallel: every chain runs, the outputs summed".into(), sel < 0, act("rack.set_selected", json!({"channel": ch, "chain": -1}), "Rack Routing")));
    for k in r["chains"].as_array().into_iter().flatten() {
        let i = k["chain"].as_i64().unwrap_or(0);
        let what = if i == 0 { "the channel's own".to_string() } else { format!("{} devices", k["devices"]) };
        route = route.child(chip(t, format!("rk-route-{i}"), &format!("Chain {i}"), format!("Route the rack to chain {i} only ({what})"), sel == i, act("rack.set_selected", json!({"channel": ch, "chain": i}), "Rack Routing")));
    }
    c = c.child(route).child(row().gap(3.0).flex_wrap()
        .child(btn(t, "rk-add-chain".into(), "Add chain", "Add an empty parallel chain".into(), act("rack.add_chain", json!({"channel": ch}), "Add Parallel Chain")))
        .child(btn(t, "rk-wrap".into(), "Wrap the chain", "Move every device of the channel's chain into a new parallel chain".into(), act("rack.wrap", json!({"channel": ch}), "Wrap Into Rack Chain"))));
    for k in r["chains"].as_array().into_iter().flatten().filter(|k| k["chain"].as_i64().unwrap_or(0) > 0) {
        let i = k["chain"].as_i64().unwrap_or(0);
        c = c.child(row().gap(3.0).center_y().role("listitem").label(format!("Parallel chain {i}: {} devices", k["devices"]))
            .child(label(format!("Chain {i}: {} devices", k["devices"]), T_SMALL, t.text).grow(1.0))
            .child(btn(t, format!("rk-rm-chain-{i}"), "Remove", format!("Remove parallel chain {i} and its devices"), act("rack.remove_chain", json!({"channel": ch, "chain": i}), "Remove Parallel Chain"))));
    }
    // The split, its modes from the engine's schema.
    let mode = r["split"]["mode"].as_str().unwrap_or("none").to_string();
    c = c.child(section(t, "Split the input"));
    let mut sp = row().w_full().flex_wrap().gap(2.0).key("rk-split").role("radiogroup").label("Split the input between the chains");
    for m in d.choices("rack.split", "mode") {
        let lbl = match m.as_str() { "none" => "None", "bands" => "Bands", "mid_side" => "Mid/side", "left_right" => "Left/right", x => x };
        let c2 = if m != "none" && n <= 1 { Command::Desk(DeskCmd::Say("A split divides the input between the rack's chains: add a parallel chain first".into())) } else { act("rack.split", json!({"channel": ch, "mode": m}), "Split Input") };
        sp = sp.child(chip(t, format!("rk-split-{m}"), lbl, format!("Split: {lbl}"), mode == m, c2));
    }
    c = c.child(sp);
    if mode == "bands" {
        let xo: Vec<String> = r["split"]["crossovers"].as_array().into_iter().flatten().filter_map(Value::as_f64).map(|x| format!("{x}")).collect();
        c = c.child(row().gap(3.0).center_y().child(label(format!("Crossovers: {} Hz", if xo.is_empty() { "-".into() } else { xo.join(", ") }), T_SMALL, t.text_dim))
            .child(entry(t, "rk-crossovers", "Crossovers in Hz, comma-separated (Enter sends them)", 120.0, &s.desk.rack.crossovers, |s| &mut s.desk.rack.crossovers, submit_crossovers)));
    }
    if r["split"]["applies"] == false && mode != "none" {
        c = c.child(note(t, "The split applies only while the rack routes in parallel."));
    }
    // Receive another channel here.
    c = c.child(section(t, "Receive a channel here"));
    let mut rx = row().w_full().flex_wrap().gap(2.0).label("Receive a channel into this chain");
    for (id, n2) in s.engine.mixer_view().map(|m| m.channels.clone()).unwrap_or_default().into_iter().filter(|x| x.0 != ch) {
        rx = rx.child(btn(t, format!("rk-recv-{id}"), &n2, format!("Receive {n2} into {name}'s chain (a Receiver device and a send)"), act("chain.receive", json!({"target": ch, "from": id}), "Receive Channel")));
    }
    c.child(rx)
}

fn submit_crossovers(s: &mut App, text: String) -> bool {
    let Some((_, ch, _)) = selected_channel(s) else { return true };
    let mut xo = Vec::new();
    for part in text.split(',').map(str::trim).filter(|p| !p.is_empty()) {
        match part.trim_end_matches("Hz").trim().parse::<f64>() {
            Ok(v) if v.is_finite() && v > 0.0 => xo.push(v),
            _ => {
                s.status = format!("'{part}' is not a frequency in Hz: nothing was sent");
                return false;
            }
        }
    }
    s.run(act("rack.split", json!({"channel": ch, "mode": "bands", "crossovers": xo}), "Split Crossovers"));
    true
}

/// One stepped number of the zone form: `-`/`+` by 1 and by `big`, said with its unit.
fn stepped(t: &Theme, key: &str, name: &str, v: i64, big: i64, shown: String, f: fn(&mut (i64, i64, i64, i64, i64)) -> &mut i64) -> El {
    let b = |k: String, txt: &'static str, by: i64| on_do(crate::ui::button(t).key(k).h(TARGET).label(format!("{name} {}{}", if by < 0 { "down " } else { "up " }, by.abs())).child(label(txt, T_SMALL, t.text)), move |s: &mut App| *f(s.desk.rack.zone_form()) += by);
    row().gap(2.0).center_y().role("group").label(format!("{name}: {shown}"))
        .child(label(format!("{name} {shown}"), T_SMALL, t.text).w(96.0))
        .child(b(format!("{key}-dd"), "--", -big)).child(b(format!("{key}-d"), "-", -1)).child(b(format!("{key}-u"), "+", 1)).child(b(format!("{key}-uu"), "++", big))
        .child(label(format!("({v})"), T_NUM_SMALL, t.text_faint))
}

/// The zone form shared by rack zones and layer zones: chain/layer chips, keys and velocities.
/// What the zone form holds: owner, low and high key, low and high velocity.
pub fn zone_values(s: &App) -> (i64, i64, i64, i64, i64) {
    if s.desk.rack.zone_set { s.desk.rack.zone } else { (0, 0, 127, 0, 200) }
}

pub fn zone_form(s: &App, t: &Theme, kp: &str, owners: &[(i64, String)], add: impl Fn(i64, (i64, i64, i64, i64)) -> Command) -> El {
    let (o, lk, hk, lv, hv) = zone_values(s);
    let mut who = row().w_full().flex_wrap().gap(2.0).key(format!("{kp}-owner")).role("radiogroup").label("The zone plays");
    for (i, n) in owners {
        let i = *i;
        who = who.child(on_do(crate::ui::toggle(t, o == i, t.accent).key(format!("{kp}-owner-{i}")).label(format!("The zone plays {n}")).child(label(n.clone(), T_SMALL, if o == i { t.on_accent } else { t.text_dim })), move |s: &mut App| s.desk.rack.zone_form().0 = i));
    }
    rune::col().gap(2.0).child(who)
        .child(stepped(t, &format!("{kp}-lk"), "Low key", lk, 12, note_name(lk), |z| &mut z.1))
        .child(stepped(t, &format!("{kp}-hk"), "High key", hk, 12, note_name(hk), |z| &mut z.2))
        .child(stepped(t, &format!("{kp}-lv"), "Low velocity", lv, 10, format!("{lv}"), |z| &mut z.3))
        .child(stepped(t, &format!("{kp}-hv"), "High velocity", hv, 10, format!("{hv}"), |z| &mut z.4))
        .child(crate::ui::on_cmd(crate::ui::button(t).key(format!("{kp}-add")).h(TARGET).label(format!("Add a zone: keys {}..{}, velocities {lv}..{hv}", note_name(lk), note_name(hk))).child(label("Add zone", T_SMALL, t.text)), add(o, (lk, hk, lv, hv))))
}

/// The drawn key map of a list of zones: one bar per zone over the 128 keys (a picture; the list
/// beside it is what is operated).
pub fn key_map(t: &Theme, key: &str, zones: &[Value], who: &str) -> El {
    const W: f32 = 256.0;
    let h = 8.0 + 10.0 * zones.len().max(1) as f32;
    let mut sh = rune::Shape::new();
    for oct in 0..=10 {
        let x = oct as f32 * 12.0 / 128.0 * W;
        sh = sh.stroke(vec![[x, 0.0], [x, h]], 1.0, t.grid_beat);
    }
    for (i, z) in zones.iter().enumerate() {
        let (a, b) = (z["low_key"].as_i64().unwrap_or(0) as f32, z["high_key"].as_i64().unwrap_or(127) as f32 + 1.0);
        let y = 4.0 + i as f32 * 10.0;
        sh = sh.fill(vec![[a / 128.0 * W, y], [b / 128.0 * W, y], [b / 128.0 * W, y + 7.0], [a / 128.0 * W, y + 7.0]], t.accent.alpha(0.55));
    }
    let desc: Vec<String> = zones.iter().map(|z| format!("{} {}..{} {} {}", z["zone"].as_str().unwrap_or(""), note_name(z["low_key"].as_i64().unwrap_or(0)), note_name(z["high_key"].as_i64().unwrap_or(127)), who, z[who].as_str().map(String::from).unwrap_or_else(|| z[who].to_string()))).collect();
    rune::el().key(key.to_string()).size(W, h).fill(t.bg).border(1.0, t.line).role("img")
        .label(if zones.is_empty() { "Key map: no zones (every note plays every chain)".to_string() } else { format!("Key map: {}", desc.join("; ")) })
        .child(rune::canvas(sh).absolute(0.0, 0.0).size(W, h).inert())
}

/// A zone row of the list: its ranges and what it plays, with Remove.
/// `change`: the button that gives the zone the form's ranges, for a list whose zones the engine changes in place.
pub fn zone_row(t: &Theme, key: String, z: &Value, who: &str, change: Option<El>, remove: Command) -> El {
    let id = z["zone"].as_str().unwrap_or("").to_string();
    let what = format!("{id}: keys {}..{}, velocity {}..{}, {who} {}", note_name(z["low_key"].as_i64().unwrap_or(0)), note_name(z["high_key"].as_i64().unwrap_or(127)), z["low_velocity"], z["high_velocity"], z[who].as_str().map(String::from).unwrap_or_else(|| z[who].to_string()));
    row().gap(3.0).center_y().role("listitem").label(what.clone())
        .child(label(what.clone(), T_SMALL, t.text).grow(1.0).wrap())
        .children(change)
        .child(btn(t, key, "Remove", format!("Remove zone {id}"), remove))
}

fn zones_col(s: &App, t: &Theme, ch: &str, r: &Value) -> El {
    let mut c = column(t, "rk-zones", "Zones", Some(320.0));
    let zones = r["zones"].as_array().cloned().unwrap_or_default();
    c = c.child(key_map(t, "rk-keymap", &zones, "chain"));
    for z in &zones {
        let id = z["zone"].as_str().unwrap_or("").to_string();
        c = c.child(zone_row(t, format!("rk-zone-rm-{id}"), z, "chain", None, act("rack.zone_remove", json!({"channel": ch, "zone": id}), "Remove Zone")));
    }
    if zones.is_empty() {
        c = c.child(note(t, "No zones: every note reaches every chain. A note uses the first zone that matches it."));
    }
    let owners: Vec<(i64, String)> = r["chains"].as_array().into_iter().flatten().map(|k| { let i = k["chain"].as_i64().unwrap_or(0); (i, format!("Chain {i}")) }).collect();
    let ch2 = ch.to_string();
    c.child(section(t, "Add a zone")).child(zone_form(s, t, "rk-zf", &owners, move |o, (lk, hk, lv, hv)| act("rack.zone_add", json!({"channel": ch2, "chain": o, "low_key": lk, "high_key": hk, "low_velocity": lv, "high_velocity": hv}), "Add Zone")))
}

fn macros_col(s: &App, t: &Theme, d: &DeskView, ch: &str, r: &Value) -> El {
    let mut c = column(t, "rk-macros", "Macros", Some(320.0));
    let devices = d.get("dsp.get_state", &json!({"target": ch})).and_then(|v| v["chains"][0]["devices"].as_array().cloned()).unwrap_or_default();
    let open = s.desk.choice("rk-bind").filter(|x| !x.is_empty()).map(String::from);
    for m in r["macros"].as_array().into_iter().flatten() {
        let (id, n, v) = (m["macro"].as_str().unwrap_or("").to_string(), m["name"].as_str().unwrap_or("").to_string(), m["value"].as_f64().unwrap_or(0.0));
        c = c.child(row().gap(3.0).center_y().role("group").label(format!("Macro {n} at {v:.2}, {} targets", m["target_count"]))
            .child(label(n.clone(), T_LABEL, t.text).grow(1.0))
            .child(value(s, t, format!("macro:{ch}:{id}"), &format!("Macro {n} (0..1)"), format!("{v:.2}"), format!("{v:.2}"), 50.0))
            .child(btn(t, format!("rk-bind-{id}"), "Bind...", format!("Let {n} drive a device parameter"), Command::Desk(DeskCmd::Choose { slot: "rk-bind".into(), value: if open.as_deref() == Some(&id) { String::new() } else { id.clone() } })))
            .child(btn(t, format!("macro-remove-{id}"), "x", format!("Remove macro {n}"), act("rack.macro_remove", json!({"channel": ch, "macro": id}), "Remove Macro"))));
        for tg in m["targets"].as_array().into_iter().flatten() {
            let ix = tg["index"].as_i64().unwrap_or(0);
            let dn = devices.get(tg["effect"].as_u64().unwrap_or(0) as usize).and_then(|x| x["display_name"].as_str()).unwrap_or("device");
            let what = format!("chain {}: {dn} {}", tg["chain"], tg["parameter"].as_str().unwrap_or(""));
            c = c.child(row().gap(3.0).center_y().role("listitem").label(format!("{n} drives {what}")).pl(10.0)
                .child(label(what.clone(), T_SMALL, t.text_dim).grow(1.0).truncate())
                .child(btn(t, format!("rk-unbind-{id}-{ix}"), "Unbind", format!("Stop {n} driving {what}"), act("rack.macro_target_remove", json!({"channel": ch, "macro": id, "target": ix}), "Unbind Macro"))));
        }
        if open.as_deref() == Some(&id) {
            for (fx, dv) in devices.iter().enumerate() {
                let dn = dv["display_name"].as_str().unwrap_or("").to_string();
                let mut b = row().w_full().flex_wrap().gap(2.0).pl(10.0).child(label(format!("{dn}:"), T_SMALL, t.text_dim));
                for p in dv["parameters"].as_array().into_iter().flatten().filter(|p| p["type"] != "boolean") {
                    let pn = p["name"].as_str().unwrap_or("").to_string();
                    b = b.child(btn(t, format!("rk-bindp-{id}-{fx}-{}", p["index"]), &pn, format!("Let {n} drive {dn} {pn} over its whole range"), act("rack.macro_target_add", json!({"channel": ch, "macro": id, "chain": 0, "effect": fx, "parameter": pn, "low": 0, "high": 1}), "Bind Macro")));
                }
                c = c.child(b);
            }
            if devices.is_empty() {
                c = c.child(note(t, "The channel's own chain has no device to bind."));
            }
        }
    }
    c = c.child(btn(t, "rack-macro".into(), "Add macro...", "Add a macro to this rack".into(), Command::Desk(DeskCmd::Edit(Some((format!("macro-new:{ch}"), "Macro".into()))))));
    if s.desk.editing.as_deref() == Some(&format!("macro-new:{ch}")) {
        c = c.child(value(s, t, format!("macro-new:{ch}"), "Macro name", String::new(), String::new(), 200.0));
    }
    c
}

pub fn view(s: &App, t: &Theme, d: &DeskView) -> El {
    let r0 = row().grow(1.0).min_w(0.0).h_full().gap(1.0).scroll_x();
    let Some((_, ch, name)) = selected_channel(s) else {
        return r0.child(column(t, "rk-none", "Rack", None).child(note(t, "Select a strip (or a track with a channel of its own): its rack shows here.")));
    };
    let Some(r) = d.get("rack.get_state", &json!({"channel": ch})).cloned() else {
        return r0.child(column(t, "rk-wait", "Rack", None).child(note(t, d.failure("rack.get_state", &json!({"channel": ch})).unwrap_or("Reading the rack..."))));
    };
    r0.child(rack_col(s, t, d, &ch, &name, &r)).child(crate::xy_pad::pad_column(s, t, &ch, &r)).child(macros_col(s, t, d, &ch, &r)).child(zones_col(s, t, &ch, &r))
}
