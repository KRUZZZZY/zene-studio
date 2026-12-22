//! W8: the Devices panel's "Instrument" view, the Qt instrument track window's and racks' remaining
//! workflows for the selected instrument track: its layer rack (`rack.layers`: layers with level,
//! mute and solo, add a catalogue instrument as a layer, remove), its MIDI output (`track.midi_out`:
//! the engine's writable port list from `midi.device_list`, read only; choosing a port is the user's
//! act - no test here opens one), MIDI controller mappings made from automation parameter ids
//! (`controller.map` / `controller.unmap`, a CC number stepped), and the modulators' formula and
//! note trigger (`modulator.formula_set`, `modulator.trigger_set`). W9 adds the layer rack's key and
//! velocity zones (`rack.layer_zone_add` / `_remove`, the zone form of `rack_ui.rs`). Reads and acts are the desk's.

use rune::{El, TextEdit, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::{DeskCmd, DeskView};
use crate::desk_ui::{act, btn, chip, column, note};
use crate::state::*;
use crate::theme::*;
use crate::ui::{entry, label};

#[derive(Default)]
pub struct InstrUi {
    pub cc: i64,
    pub formula: TextEdit,
}

fn track(s: &App) -> Option<(String, String)> {
    let id = s.focus_track()?;
    let t = s.project.track(id)?;
    (t.kind == crate::model::TrackKind::Instrument).then(|| (format!("trk-{id}"), t.name.clone()))
}

pub fn wants(s: &App) -> Vec<(String, Value)> {
    let mut w: Vec<(String, Value)> = ["midi.device_list", "midi.reconnect_status", "modulator.get_state", "controller.surface_state", "plugin.list"].iter().map(|c| (c.to_string(), json!({}))).collect();
    if let Some((t, _)) = track(s) {
        w.push(("rack.layers".into(), json!({"target": t})));
        w.push(("automation.get_state".into(), json!({"track": t})));
    }
    w.retain(|x| x.0 != "plugin.list");
    w.push(("plugin.list".into(), json!({"kind": "instrument"})));
    w.extend(crate::track_ui::wants(s));
    if let Some((t, _)) = track(s) {
        w.extend(crate::layer_ui::wants(s, &t));
    }
    w
}

fn layers_col(s: &App, t: &Theme, d: &DeskView, tr: &str, name: &str) -> El {
    let mut c = column(t, "ins-layers", &format!("Layer rack: {name}"), Some(300.0));
    let Some(v) = d.get("rack.layers", &json!({"target": tr})).cloned() else { return c.child(note(t, "Reading the layer rack...")) };
    for l in v["layers"].as_array().into_iter().flatten() {
        let id = l["id"].as_str().unwrap_or("").to_string();
        let lvl = l["level"].as_f64().unwrap_or(1.0);
        let mut r = row().gap(3.0).center_y().flex_wrap().role("listitem").label(format!("Layer {}: {}, level {lvl:.2}{}{}", id, l["display_name"].as_str().unwrap_or(""), if l["muted"] == true { ", muted" } else { "" }, if l["solo"] == true { ", solo" } else { "" }))
            .child(label(format!("{} {}", id, l["display_name"].as_str().unwrap_or("")), T_SMALL, t.text).w(130.0));
        // The track's own instrument's level is the track's volume (the engine refuses a layer level for it).
        if l["base"] != true {
            r = r.child(btn(t, format!("ins-lvl-down-{id}"), "-", format!("Layer {id} level down"), act("rack.layer_set", json!({"target": tr, "layer": id, "level": ((lvl - 0.1).max(0.0) * 100.0).round() / 100.0}), "Layer Level")))
                .child(label(format!("{lvl:.2}"), T_NUM_SMALL, t.text))
                .child(btn(t, format!("ins-lvl-up-{id}"), "+", format!("Layer {id} level up"), act("rack.layer_set", json!({"target": tr, "layer": id, "level": ((lvl + 0.1).min(2.0) * 100.0).round() / 100.0}), "Layer Level")));
        }
        r = r.child(chip(t, format!("ins-mute-{id}"), "M", format!("Mute layer {id}"), l["muted"] == true, act("rack.layer_set", json!({"target": tr, "layer": id, "muted": l["muted"] != true}), "Layer Mute")))
            .child(chip(t, format!("ins-solo-{id}"), "S", format!("Solo layer {id}"), l["solo"] == true, act("rack.layer_set", json!({"target": tr, "layer": id, "solo": l["solo"] != true}), "Layer Solo")));
        // W9: Open (the Qt layer rack's): a layer's instrument beside the rack, the base layer's panel
        // in the Synth view.
        let shown = crate::layer_ui::open(s).as_deref() == Some(id.as_str());
        let open = if l["base"] == true { Command::Desk(DeskCmd::View("synth")) } else { Command::Desk(DeskCmd::Choose { slot: "ins-layer-open".into(), value: if shown { String::new() } else { id.clone() } }) };
        r = r.child(chip(t, format!("ins-open-{id}"), "Open", format!("Show the instrument of layer {id}"), shown, open));
        if l["base"] != true {
            r = r.child(btn(t, format!("ins-rm-{id}"), "Remove", format!("Remove layer {id}"), act("rack.layer_remove", json!({"target": tr, "layer": id}), "Remove Layer")));
        }
        c = c.child(r);
    }
    let insts = d.get("plugin.list", &json!({"kind": "instrument"})).and_then(|v| v["plugins"].as_array().or(v["devices"].as_array()).cloned()).unwrap_or_default();
    let mut add = row().gap(3.0).flex_wrap().label("Layer an instrument");
    for p in insts.iter().filter(|p| p["loadable"] != false).take(8) {
        let dev = p["device"].as_str().or(p["id"].as_str()).unwrap_or("").to_string();
        let n = p["name"].as_str().unwrap_or(&dev).to_string();
        add = add.child(btn(t, format!("ins-add-{dev}"), &n, format!("Layer {n} on this track"), act("rack.layer_add", json!({"target": tr, "device": dev}), "Add Layer")));
    }
    c = c.child(label("Add a layer", T_SMALL, t.text_dim)).child(add);
    // W9: the key and velocity zones that pick which layers a note plays (the Qt layer rack's Zones).
    let zones = v["zones"].as_array().cloned().unwrap_or_default();
    c = c.child(crate::ui::section(t, "Zones")).child(crate::rack_ui::key_map(t, "ins-keymap", &zones, "layer"));
    let (_, lk, hk, lv, hv) = crate::rack_ui::zone_values(s);
    for z in &zones {
        let id = z["zone"].as_str().unwrap_or("").to_string();
        let ranges = json!({"target": tr, "zone": id, "low_key": lk, "high_key": hk, "low_velocity": lv, "high_velocity": hv});
        let what = format!("Change {id} to the ranges set below: keys {}..{}, velocities {lv}..{hv}; it keeps its layer and its place", crate::rack_ui::note_name(lk), crate::rack_ui::note_name(hk));
        let change = btn(t, format!("ins-zone-set-{id}"), "Change", what, act("rack.layer_zone_set", ranges, "Change Layer Zone"));
        c = c.child(crate::rack_ui::zone_row(t, format!("ins-zone-rm-{id}"), z, "layer", Some(change), act("rack.layer_zone_remove", json!({"target": tr, "zone": id}), "Remove Layer Zone")));
    }
    if zones.is_empty() {
        c = c.child(note(t, "No zones: every note plays every layer. A layer left with no zone plays no note once zones exist."));
    }
    let owners: Vec<(i64, String)> = v["layers"].as_array().into_iter().flatten().map(|l| (l["index"].as_i64().unwrap_or(0), l["id"].as_str().unwrap_or("").to_string())).collect();
    let tr2 = tr.to_string();
    c.child(crate::rack_ui::zone_form(s, t, "ins-zf", &owners, move |o, (lk, hk, lv, hv)| act("rack.layer_zone_add", json!({"target": tr2, "layer": format!("layer-{o}"), "low_key": lk, "high_key": hk, "low_velocity": lv, "high_velocity": hv}), "Add Layer Zone")))
}

fn midi_col(s: &App, t: &Theme, d: &DeskView, tr: &str) -> El {
    let mut c = column(t, "ins-midi", "MIDI and controllers", Some(320.0));
    let ports = d.get("midi.device_list", &json!({})).cloned().unwrap_or_default();
    c = c.child(note(t, format!("MIDI client: {}", ports["client"].as_str().unwrap_or("?"))));
    let mut out = row().gap(3.0).flex_wrap().label("Send the track's notes to a MIDI port");
    for p in ports["writable"].as_array().into_iter().flatten().filter_map(|p| p.as_str()) {
        out = out.child(btn(t, format!("ins-out-{p}"), p, format!("Send this track's notes to {p}"), act("track.midi_out", json!({"track": tr, "port": p, "enabled": true}), "MIDI Out")));
    }
    // W19: the keyboards this track hears (`midi.reconnect_set`): what it plays, records and enters step by step.
    let heard = d.get("midi.reconnect_status", &json!({})).and_then(|v| v["assignments"].as_array()).cloned().unwrap_or_default();
    let mut from = row().gap(3.0).flex_wrap().key("ins-in").role("group").label("MIDI inputs of the track");
    let readable: Vec<&str> = ports["readable"].as_array().into_iter().flatten().filter_map(|p| p.as_str()).collect();
    for p in &readable {
        let on = heard.iter().any(|a| a["port"] == tr && a["direction"] == "read" && a["name"] == *p);
        let mut a = json!({"port": tr, "name": p});
        if on { a["detach"] = json!(true); }
        from = from.child(chip(t, format!("ins-in-{p}"), p, format!("This track hears {p}"), on, act("midi.reconnect_set", a, if on { "MIDI In Off" } else { "MIDI In" })));
    }
    if readable.is_empty() {
        from = from.child(note(t, "The MIDI client lists no input."));
    }
    c = c.child(label("MIDI in", T_STRONG, t.text)).child(from);
    c = c.child(label("MIDI out", T_STRONG, t.text)).child(out)
        .child(btn(t, "ins-out-off".into(), "MIDI out off", "Stop sending this track's notes out".into(), act("track.midi_out", json!({"track": tr, "enabled": false}), "MIDI Out")));
    // Controller mappings from the track's automation parameter ids.
    let cc = s.desk.instr.cc.clamp(0, 127);
    c = c.child(label("Map a parameter to a MIDI controller", T_STRONG, t.text))
        .child(row().gap(3.0).center_y().child(label(format!("CC {cc}"), T_SMALL, t.text).w(60.0))
            .child(crate::ui::on_do(crate::ui::button(t).key("ins-cc-down").label("Controller number down").child(label("-", T_SMALL, t.text)), |s| s.desk.instr.cc = (s.desk.instr.cc - 1).max(0)))
            .child(crate::ui::on_do(crate::ui::button(t).key("ins-cc-up").label("Controller number up").child(label("+", T_SMALL, t.text)), |s| s.desk.instr.cc = (s.desk.instr.cc + 1).min(127))));
    let params = d.get("automation.get_state", &json!({"track": tr})).and_then(|v| v["tracks"][0]["parameters"].as_array().cloned()).unwrap_or_default();
    let mapped: Vec<String> = d.get("controller.surface_state", &json!({})).and_then(|v| v["controls"].as_array().cloned()).unwrap_or_default().iter().filter_map(|x| x["control"].as_str().map(String::from)).collect();
    for p in params.iter().take(12) {
        let id = p["id"].as_str().unwrap_or("").to_string();
        let n = p["name"].as_str().unwrap_or("").to_string();
        c = c.child(row().gap(3.0).center_y().role("listitem").label(format!("Parameter {n}")).child(label(n.clone(), T_SMALL, t.text).grow(1.0))
            .child(btn(t, format!("ins-map-{}", id.replace('/', "-")), "Map", format!("Map {n} to CC {cc}"), act("controller.map", json!({"track": tr, "parameter": id, "controller": cc}), "Map Controller")))
            .child(btn(t, format!("ins-unmap-{}", id.replace('/', "-")), "Unmap", format!("Remove {n}'s MIDI mapping"), act("controller.unmap", json!({"track": tr, "parameter": id}), "Unmap Controller"))));
    }
    c.child(note(t, format!("{} controller mapping(s)", mapped.len())))
}

fn mod_col(s: &App, t: &Theme, d: &DeskView, tr: &str) -> El {
    let mut c = column(t, "ins-mods", "Modulator formulas and triggers", Some(300.0))
        .child(row().gap(3.0).child(label("Formula", T_SMALL, t.text_dim)).child(entry(t, "ins-formula", "A formula of t (0..1 in the cycle) and x (cycles), like sin(t*2*pi)", 160.0, &s.desk.instr.formula, |s| &mut s.desk.instr.formula, |_s, _| true)));
    for m in d.get("modulator.get_state", &json!({})).and_then(|v| v["modulators"].as_array().cloned()).unwrap_or_default() {
        let id = m["id"].as_str().or(m["modulator"].as_str()).unwrap_or("").to_string();
        let f = s.desk.instr.formula.text.trim().to_string();
        c = c.child(row().gap(3.0).center_y().flex_wrap().role("listitem").label(format!("Modulator {id}: {}", m["formula"].as_str().unwrap_or(m["shape"].as_str().unwrap_or(""))))
            .child(label(format!("{id} {}", m["formula"].as_str().unwrap_or(m["shape"].as_str().unwrap_or(""))), T_SMALL, t.text).grow(1.0))
            .child(btn(t, format!("ins-formula-{id}"), "Set formula", format!("Run the typed formula on {id}"), act("modulator.formula_set", json!({"modulator": id, "formula": f}), "Modulator Formula")))
            .child(btn(t, format!("ins-trig-{id}"), "Note trigger", format!("Restart {id} on every note of the selected track"), act("modulator.trigger_set", json!({"modulator": id, "track": tr}), "Modulator Trigger")))
            .child(btn(t, format!("ins-free-{id}"), "Free run", format!("Let {id} run free"), act("modulator.trigger_set", json!({"modulator": id, "track": ""}), "Modulator Trigger"))));
    }
    c
}

pub fn view(s: &App, t: &Theme, d: &DeskView) -> El {
    let r = row().grow(1.0).min_w(0.0).h_full().gap(1.0).scroll_x();
    match track(s) {
        Some((tr, name)) => {
            // W9: the open layer's instrument, while the rack still has that layer.
            let layer = crate::layer_ui::open(s).and_then(|id| {
                let ls = d.get("rack.layers", &json!({"target": tr}))?["layers"].as_array()?.clone();
                ls.iter().find(|l| l["id"] == id.as_str()).map(|l| crate::layer_ui::layer_col(s, t, d, &tr, &id, l["display_name"].as_str().unwrap_or("")))
            });
            r.children(crate::track_ui::track_col(s, t, d)).child(layers_col(s, t, d, &tr, &name)).children(layer).child(midi_col(s, t, d, &tr)).child(mod_col(s, t, d, &tr))
        }
        // W9: a sample track has its own column (the Qt sample track window).
        None => match crate::track_ui::track_col(s, t, d) {
            Some(c) => r.child(c),
            None => r.child(column(t, "ins-none", "Instrument", None).child(note(t, "Select an instrument or sample track: its settings, layer rack, MIDI out, controller mappings and modulator triggers show here"))),
        },
    }
}
