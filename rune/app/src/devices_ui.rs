//! The dock's Devices panel (W3): the selected device's presets, A/B compare, delta listening,
//! replace and copy; the chain's presets, copy, bypass-all and clean; modulators (LFOs) and their
//! routes; MIDI controller mappings and templates; plug-in delay compensation; the plug-in scan
//! cache and its quarantine; and the selected channel's rack (parallel chains and macros). Values
//! are the engine's answers (`desk.rs`); every button is one engine command.

use rune::{El, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::*;
use crate::desk_ui::{act, btn, chip, column, note, selected_channel, value};
use crate::state::*;
use crate::theme::*;
use crate::ui::{label, section};

/// The device the inspector has open (`fx_open`), when it is an effect of the selected strip.
fn device(s: &App) -> Option<(String, String, String)> {
    let (t, p) = s.fx_open.clone()?;
    let name = s.engine.mixer_view().and_then(|m| m.device(&t, &p)).map(|d| d.name.clone()).unwrap_or_else(|| p.clone());
    Some((t, p, name))
}

pub fn wants(s: &App, ch: Option<String>) -> Vec<(String, Value)> {
    let mut w: Vec<(String, Value)> = ["chain.list", "modulator.get_state", "controller.surface_state", "controller.template_list", "pdc.report", "plugin.scan_cache_get_state", "plugin.scan_status"].iter().map(|c| (c.to_string(), json!({}))).collect();
    if let Some((t, p, _)) = device(s) {
        w.push(("plugin.preset_list".into(), json!({"target": t, "plugin": p})));
        w.push(("plugin.ab".into(), json!({"target": t, "plugin": p, "action": "get"})));
    }
    if let Some(ch) = ch {
        w.push(("rack.get_state".into(), json!({"channel": ch})));
    }
    if s.desk.choice("devices-view") == Some("control") {
        w.extend(crate::ctl_rack::wants(s));
    }
    w
}

pub fn view(s: &App, t: &Theme) -> El {
    let body = row().key("devices-panel").role("region").label("Devices").grow(1.0).min_h(0.0).w_full().gap(1.0).fill(t.line);
    let Some(d) = s.engine.desk() else {
        return body.child(rune::col().grow(1.0).padding(14.0).fill(t.panel).child(label(NO_DESK, T_BODY, t.text_dim).wrap()));
    };
    let v = s.desk.choice("devices-view").unwrap_or("device").to_string();
    let cols = row().grow(1.0).min_w(0.0).h_full().gap(1.0);
    if let Some(w9) = crate::devices_w9::view(s, t, d, &v) {
        return body.child(crate::desk_ui::views(t, "devices-view", &v, crate::devices_w9::VIEWS)).child(w9);
    }
    let cols = if v == "instrument" { cols.child(crate::instrument_ui::view(s, t, d)) } else if v == "control" { cols.child(crate::ctl_rack::view(s, t, d)).child(control_column(s, t, d)).child(system_column(s, t, d)) } else { cols.child(device_column(s, t, d)).child(modulator_column(s, t, d)) };
    body.child(crate::desk_ui::views(t, "devices-view", &v, crate::devices_w9::VIEWS)).child(cols)
}

fn device_column(s: &App, t: &Theme, d: &DeskView) -> El {
    let Some((tg, p, name)) = device(s) else {
        return column(t, "dev-device", "Device", None).child(note(t, "Open a device's parameters in the inspector (the sliders button beside an effect) to see its presets, A/B, delta, replace and copy here."));
    };
    let mut c = column(t, "dev-device", &format!("Device: {name}"), None);
    let dev = json!({"target": tg, "plugin": p});
    let with = |extra: Value| { let mut a = dev.clone(); for (k, v) in extra.as_object().unwrap() { a[k] = v.clone(); } a };
    let ab = d.get("plugin.ab", &json!({"target": tg, "plugin": p, "action": "get"}));
    let cur = ab.and_then(|v| v["current"].as_str()).unwrap_or("a");
    let (ha, hb) = (ab.is_some_and(|v| v["has_a"] == true), ab.is_some_and(|v| v["has_b"] == true));
    c = c.child(row().gap(3.0).center_y().key("dev-ab").role("group").label(format!("A/B compare: hearing {}, A {}, B {}", cur.to_uppercase(), if ha { "stored" } else { "empty" }, if hb { "stored" } else { "empty" }))
        .child(label(format!("A/B: hearing {}", cur.to_uppercase()), T_SMALL, t.text_dim).w(90.0))
        .child(btn(t, "ab-store-a".into(), "Store A", format!("Store {name}'s settings in slot A"), act("plugin.ab", with(json!({"action": "store", "slot": "a"})), "Store A")))
        .child(btn(t, "ab-store-b".into(), "Store B", format!("Store {name}'s settings in slot B"), act("plugin.ab", with(json!({"action": "store", "slot": "b"})), "Store B")))
        .child(btn(t, "ab-toggle".into(), "A/B", format!("Switch {name} between A and B"), act("plugin.ab", with(json!({"action": "toggle"})), "A/B Toggle"))));
    let delta_on = s.desk.choice(&format!("delta:{tg}:{p}")) == Some("on");
    c = c.child(chip(t, "dev-delta".into(), "Delta", format!("Hear only what {name} changes ({}; monitor state, no undo step)", if delta_on { "on" } else { "off" }), delta_on, act("plugin.delta", with(json!({"on": !delta_on})), if delta_on { "Delta Off" } else { "Delta On" })));
    c = c.child(section(t, "Presets"));
    let pl = d.get("plugin.preset_list", &dev);
    for pr in pl.and_then(|v| v["presets"].as_array()).into_iter().flatten() {
        let n = pr["name"].as_str().unwrap_or("").to_string();
        let factory = pr["factory"] == true;
        let mut r = row().gap(3.0).center_y().key(format!("preset-{n}")).role("group").label(format!("Preset {n}{}", if factory { " (factory)" } else { "" }))
            .child(label(n.clone(), T_SMALL, t.text).grow(1.0).truncate())
            .child(btn(t, format!("preset-load-{n}"), "Load", format!("Load preset {n} into {name}"), act("plugin.preset_load", with(json!({"name": n})), "Load Preset")));
        if !factory {
            r = r.child(btn(t, format!("preset-remove-{n}"), "x", format!("Delete preset {n}"), act("plugin.preset_remove", with(json!({"name": n})), "Delete Preset")));
        }
        c = c.child(r);
    }
    if pl.is_some_and(|v| v["count"] == 0) {
        c = c.child(note(t, "No presets for this device yet."));
    }
    c = c.child(btn(t, "preset-save".into(), "Save preset...", format!("Save {name}'s settings as a preset"), Command::Desk(DeskCmd::Edit(Some((format!("preset:{tg}:{p}"), name.clone()))))));
    if s.desk.editing.as_deref() == Some(&format!("preset:{tg}:{p}")) {
        c = c.child(value(s, t, format!("preset:{tg}:{p}"), "Preset name", String::new(), String::new(), 200.0));
    }
    c = c.child(section(t, "Replace with"));
    let mut rp = row().w_full().flex_wrap().gap(3.0);
    for e in s.engine.mixer_view().map(|m| m.catalog.clone()).unwrap_or_default().iter().filter(|e| e.problem.is_none()).take(12) {
        rp = rp.child(btn(t, format!("replace-{}", e.device), &e.name, format!("Replace {name} with {}", e.name), act("plugin.replace", with(json!({"device": e.device})), "Replace Device")));
    }
    c = c.child(rp).child(section(t, "Copy device to"));
    let mut cp = row().w_full().flex_wrap().gap(3.0);
    let mut chain = row().w_full().flex_wrap().gap(3.0);
    for (id, n) in s.engine.mixer_view().map(|m| m.channels.clone()).unwrap_or_default().into_iter().filter(|x| x.0 != tg) {
        cp = cp.child(btn(t, format!("copy-{id}"), &n, format!("Copy {name} to the end of {n}'s chain"), act("plugin.copy", with(json!({"to": id})), "Copy Device")));
        chain = chain.child(btn(t, format!("chain-copy-{id}"), &n, format!("Copy this whole chain to {n}, replacing its devices"), act("chain.copy", json!({"target": tg, "to": id, "replace": true}), "Copy Chain")));
    }
    c = c.child(cp).child(section(t, "Chain"))
        .child(row().gap(3.0).child(btn(t, "chain-bypass".into(), "Bypass all", "Bypass every device of this chain".into(), act("chain.bypass_all", json!({"target": tg}), "Bypass Chain")))
            .child(btn(t, "chain-on".into(), "All on", "Switch every device of this chain on".into(), act("chain.bypass_all", json!({"target": tg, "bypass": false}), "Chain On")))
            .child(btn(t, "chain-clean".into(), "Clean", "Remove every bypassed device of this chain".into(), act("chain.clean", json!({"target": tg}), "Clean Chain"))))
        .child(label("Copy chain to:", T_SMALL, t.text_dim)).child(chain);
    for pr in d.get("chain.list", &json!({})).and_then(|v| v["presets"].as_array()).into_iter().flatten() {
        let n = pr["name"].as_str().unwrap_or("").to_string();
        c = c.child(row().gap(3.0).center_y().key(format!("chainp-{n}")).role("group").label(format!("Chain preset {n}, {} devices", pr["device_count"]))
            .child(label(format!("{n} ({} devices)", pr["device_count"]), T_SMALL, t.text).grow(1.0).truncate())
            .child(btn(t, format!("chainp-apply-{n}"), "Apply", format!("Apply chain preset {n} here (replaces this chain)"), act("chain.apply", json!({"target": tg, "name": n}), "Apply Chain Preset")))
            .child(btn(t, format!("chainp-remove-{n}"), "x", format!("Delete chain preset {n}"), act("chain.remove", json!({"name": n}), "Delete Chain Preset"))));
    }
    c = c.child(btn(t, "chain-save".into(), "Save chain preset...", "Save this chain as a preset".into(), Command::Desk(DeskCmd::Edit(Some((format!("chain:{tg}"), "Chain".into()))))));
    if s.desk.editing.as_deref() == Some(&format!("chain:{tg}")) {
        c = c.child(value(s, t, format!("chain:{tg}"), "Chain preset name", String::new(), String::new(), 200.0));
    }
    c
}

fn modulator_column(s: &App, t: &Theme, d: &DeskView) -> El {
    let mut c = column(t, "dev-mods", "Modulators", None);
    let st = d.get("modulator.get_state", &json!({}));
    let shapes = d.choices("modulator.rate_set", "shape");
    let dev = device(s);
    for m in st.and_then(|v| v["modulators"].as_array()).into_iter().flatten() {
        let (id, n) = (m["id"].as_str().unwrap_or("").to_string(), m["name"].as_str().unwrap_or("").to_string());
        let src = &m["source"];
        let (rate, lo, hi) = (src["rate"].as_f64().unwrap_or(1.0), src["min_rate"].as_f64().unwrap_or(0.01), src["max_rate"].as_f64().unwrap_or(20.0));
        let shape = src["shape"].as_str().unwrap_or("");
        c = c.child(row().gap(3.0).center_y().key(format!("mod-{id}")).role("group").label(format!("Modulator {n}: {shape} at {rate} Hz"))
            .child(label(n.clone(), T_LABEL, t.text).grow(1.0).truncate())
            .child(btn(t, format!("mod-slower-{id}"), "-", format!("{n} slower (half the rate)"), act("modulator.rate_set", json!({"modulator": id, "rate": (rate / 2.0).max(lo)}), "Modulator Rate")))
            .child(value(s, t, format!("mod-rate:{id}:{lo}:{hi}"), &format!("{n} rate in Hz ({lo}..{hi})"), format!("{rate} Hz"), format!("{rate}"), 64.0))
            .child(btn(t, format!("mod-faster-{id}"), "+", format!("{n} faster (twice the rate)"), act("modulator.rate_set", json!({"modulator": id, "rate": (rate * 2.0).min(hi)}), "Modulator Rate")))
            .child(btn(t, format!("mod-remove-{id}"), "x", format!("Remove modulator {n} and its routes"), act("modulator.remove", json!({"modulator": id}), "Remove Modulator"))));
        let mut sh = row().w_full().flex_wrap().gap(2.0).key(format!("mod-shape-{id}")).role("radiogroup").label(format!("{n} shape"));
        for x in shapes.iter().filter(|x| !matches!(x.as_str(), "steps" | "formula")) {
            sh = sh.child(chip(t, format!("mod-shape-{id}-{x}"), x, format!("{n} shape {x}"), shape == x, act("modulator.rate_set", json!({"modulator": id, "shape": x}), "Modulator Shape")));
        }
        c = c.child(sh);
        for tg in m["targets"].as_array().into_iter().flatten() {
            let (ix, depth) = (tg["index"].as_i64().unwrap_or(0), tg["depth"].as_f64().unwrap_or(0.0));
            let what = format!("{} {} fx {}{}", tg["channel"].as_str().or(tg["target"].as_str()).unwrap_or(""), tg["parameter"].as_str().unwrap_or(""), tg["effect"], if tg["resolved"] == false { " (no longer resolves)" } else { "" });
            c = c.child(row().gap(3.0).center_y().key(format!("mod-route-{id}-{ix}")).role("group").label(format!("{n} drives {what} at depth {depth:.2}"))
                .child(label(what.clone(), T_SMALL, t.text_dim).grow(1.0).truncate())
                .child(btn(t, format!("mod-depth-down-{id}-{ix}"), "-", format!("Depth down 0.1 on {what}"), act("modulator.depth_set", json!({"modulator": id, "target": ix, "depth": (depth - 0.1).max(-1.0)}), "Modulation Depth")))
                .child(value(s, t, format!("mod-depth:{id}:{ix}"), &format!("Depth on {what} (-1..1)"), format!("{depth:.2}"), format!("{depth:.2}"), 50.0))
                .child(btn(t, format!("mod-depth-up-{id}-{ix}"), "+", format!("Depth up 0.1 on {what}"), act("modulator.depth_set", json!({"modulator": id, "target": ix, "depth": (depth + 0.1).min(1.0)}), "Modulation Depth")))
                .child(btn(t, format!("mod-unbind-{id}-{ix}"), "x", format!("Stop {n} driving {what}"), act("modulator.target_remove", json!({"modulator": id, "target": ix}), "Unbind Modulator"))));
        }
        if let Some((tg, p, dn)) = dev.as_ref().filter(|x| x.0.starts_with("ch-")) {
            let mv = s.engine.mixer_view();
            let fx = mv.and_then(|m| m.strips.values().flat_map(|x| x.chains.iter()).find(|ch| ch.target == *tg)).and_then(|ch| ch.devices.iter().position(|x| x.id == *p));
            let params = mv.and_then(|m| m.device(tg, p)).map(|x| x.params.clone()).unwrap_or_default();
            let mut b = row().w_full().flex_wrap().gap(2.0).child(label(format!("Bind to {dn}:"), T_SMALL, t.text_dim));
            for pa in params.iter().filter(|x| !x.boolean && !x.read_only).take(6) {
                b = b.child(btn(t, format!("mod-bind-{id}-{}", pa.index), &pa.name, format!("Let {n} drive {dn} {} (depth 0.5)", pa.name), act("modulator.target_set", json!({"modulator": id, "channel": tg, "effect": fx.unwrap_or(0), "parameter": pa.name, "depth": 0.5}), "Bind Modulator")));
            }
            c = c.child(b);
        }
    }
    if let Some(v) = st {
        c = c.child(note(t, format!("{} of {} modulators; {} route(s) driving.", v["modulator_count"], v["max_modulators"], v["driving"])));
    }
    c.child(btn(t, "mod-new".into(), "New LFO...", "Create a modulator (a timeline-locked LFO)".into(), Command::Desk(DeskCmd::Edit(Some(("mod-new".into(), "LFO".into()))))))
        .child(if s.desk.editing.as_deref() == Some("mod-new") { value(s, t, "mod-new".into(), "Modulator name", String::new(), String::new(), 200.0) } else { row() })
}

fn control_column(s: &App, t: &Theme, d: &DeskView) -> El {
    let mut c = column(t, "dev-ctrl", "MIDI controllers", None);
    let controls = d.get("controller.surface_state", &json!({})).and_then(|v| v["controls"].as_array()).cloned().unwrap_or_default();
    for (i, k) in controls.iter().enumerate() {
        let ctl = k["control"].as_str().unwrap_or("").to_string();
        let soft = k["soft_takeover"] == true;
        let what = format!("{} (CC {} ch {})", if ctl.is_empty() { "unnamed control" } else { ctl.as_str() }, k["controller"], k["channel"]);
        c = c.child(row().gap(3.0).center_y().key(format!("ctl-{i}")).role("group").label(format!("Mapped: {what}"))
            .child(label(what.clone(), T_SMALL, t.text).grow(1.0).truncate())
            .child(chip(t, format!("ctl-soft-{i}"), "Soft", format!("Soft takeover for {what}"), soft, act("controller.soft_takeover", json!({"control": ctl, "enabled": !soft}), "Soft Takeover")))
            // W16: Qt's LED feedback toggle beside Soft takeover (`MidiControllerMenu.cpp:57`).
            .child(chip(t, format!("ctl-led-{i}"), "LED", format!("LED feedback for {what}: the controller's lights and motor faders follow the parameter"), k["feedback"] == true, act("controller.feedback", json!({"control": ctl, "enabled": k["feedback"] != true}), "LED Feedback"))));
    }
    if controls.is_empty() {
        c = c.child(note(t, "No MIDI controller mappings in this project."));
    }
    c = c.child(btn(t, "midi-learn".into(), "MIDI learn", "Arm global MIDI learn".into(), act("midi.learn_toggle", json!({}), "MIDI Learn")));
    c = c.child(section(t, "Templates"));
    for tp in d.get("controller.template_list", &json!({})).and_then(|v| v["templates"].as_array()).into_iter().flatten() {
        let n = tp["name"].as_str().unwrap_or("").to_string();
        c = c.child(row().gap(3.0).center_y().key(format!("tmpl-{n}")).role("group").label(format!("Template {n}, {} bindings, {} resolve here", tp["bindings"], tp["resolvable"]))
            .child(label(format!("{n} ({} bindings)", tp["bindings"]), T_SMALL, t.text).grow(1.0).truncate())
            .child(btn(t, format!("tmpl-apply-{n}"), "Apply", format!("Apply mapping template {n}"), act("controller.template_apply", json!({"name": n}), "Apply Template")))
            .child(btn(t, format!("tmpl-delete-{n}"), "x", format!("Delete mapping template {n}"), act("controller.template_delete", json!({"name": n}), "Delete Template"))));
    }
    c = c.child(btn(t, "tmpl-save".into(), "Save template...", "Save this project's MIDI mappings as a template".into(), Command::Desk(DeskCmd::Edit(Some(("tmpl".into(), "Mappings".into()))))));
    if s.desk.editing.as_deref() == Some("tmpl") {
        c = c.child(value(s, t, "tmpl".into(), "Template name", String::new(), String::new(), 200.0));
    }
    // The selected channel's rack.
    if let Some((_, ch, name)) = selected_channel(s) {
        c = c.child(section(t, &format!("Rack of {name}")));
        if let Some(r) = d.get("rack.get_state", &json!({"channel": ch})) {
            let sel = r["selected"].as_i64().unwrap_or(-1);
            let mut chips = row().w_full().flex_wrap().gap(2.0).key("rack-chains").role("radiogroup").label("Rack chain routing")
                .child(chip(t, "rack-sel-par".into(), "Parallel", "Every chain runs and the outputs sum".into(), sel == -1, act("rack.set_selected", json!({"channel": ch, "chain": -1}), "Rack Chain")));
            for k in r["chains"].as_array().into_iter().flatten() {
                let n = k["chain"].as_i64().unwrap_or(0);
                chips = chips.child(chip(t, format!("rack-sel-{n}"), &format!("{n} ({})", k["devices"]), format!("Route the rack to chain {n} ({} devices)", k["devices"]), sel == n, act("rack.set_selected", json!({"channel": ch, "chain": n}), "Rack Chain")));
            }
            c = c.child(chips).child(row().gap(3.0).child(btn(t, "rack-add".into(), "Add chain", "Add an empty parallel chain".into(), act("rack.add_chain", json!({"channel": ch}), "Add Rack Chain")))
                .child(btn(t, "rack-macro".into(), "Add macro...", "Add a macro to this rack".into(), Command::Desk(DeskCmd::Edit(Some((format!("macro-new:{ch}"), "Macro".into())))))));
            if s.desk.editing.as_deref() == Some(&format!("macro-new:{ch}")) {
                c = c.child(value(s, t, format!("macro-new:{ch}"), "Macro name", String::new(), String::new(), 200.0));
            }
            for m in r["macros"].as_array().into_iter().flatten() {
                let (id, n, v) = (m["macro"].as_str().unwrap_or("").to_string(), m["name"].as_str().unwrap_or("").to_string(), m["value"].as_f64().unwrap_or(0.0));
                c = c.child(row().gap(3.0).center_y().key(format!("macro-{id}")).role("group").label(format!("Macro {n} at {v:.2}, {} targets", m["target_count"]))
                    .child(label(n.clone(), T_SMALL, t.text).grow(1.0))
                    .child(value(s, t, format!("macro:{ch}:{id}"), &format!("Macro {n} (0..1)"), format!("{v:.2}"), format!("{v:.2}"), 50.0))
                    .child(btn(t, format!("macro-remove-{id}"), "x", format!("Remove macro {n}"), act("rack.macro_remove", json!({"channel": ch, "macro": id}), "Remove Macro"))));
            }
        }
    }
    c
}

fn system_column(s: &App, t: &Theme, d: &DeskView) -> El {
    let mut c = column(t, "dev-system", "Latency and plug-ins", None);
    if let Some(p) = d.get("pdc.report", &json!({})) {
        c = c.child(note(t, format!("Delay line {} frames{}.", p["delay_line_capacity_frames"], if p["delay_line_clamped"] == true { ", CLAMPED" } else { "" })));
        for ch in p["channels"].as_array().into_iter().flatten() {
            c = c.child(label(format!("{}: chain {} frames, aligned at {} frames", ch["name"].as_str().unwrap_or(""), ch["chain_latency_frames"], ch["input_latency_frames"]), T_SMALL, t.text_dim).key(format!("pdc-{}", ch["id"].as_str().unwrap_or(""))));
        }
    }
    if let Some((_, ch, name)) = selected_channel(s) {
        c = c.child(row().gap(3.0).center_y().child(label(format!("Manual delay of {name}:"), T_SMALL, t.text_dim))
            .child(value(s, t, format!("pdc:{ch}"), &format!("Manual delay of {name} in samples (-8192..8192)"), "type samples".into(), "0".into(), 90.0)));
    }
    c = c.child(section(t, "Plug-in scan cache"));
    if let Some(sc) = d.get("plugin.scan_cache_get_state", &json!({})) {
        c = c.child(note(t, format!("{} records. Last scan: {}", sc["entry_count"], sc["last_scan"]["report"].as_str().unwrap_or("none"))));
        for q in sc["quarantine"].as_array().into_iter().flatten() {
            let path = q["path"].as_str().unwrap_or("").to_string();
            c = c.child(row().gap(3.0).center_y().key(format!("quar-{path}")).role("group").label(format!("Quarantined: {path} ({})", q["reason"].as_str().unwrap_or("")))
                .child(label(format!("{path} - {}", q["reason"].as_str().unwrap_or("")), T_SMALL, t.text).grow(1.0).truncate())
                .child(btn(t, format!("quar-remove-{path}"), "Release", format!("Take {path} out of quarantine (applies at the next scan)"), act("plugin.scan_cache_quarantine_remove", json!({"path": path}), "Release From Quarantine"))));
        }
    }
    c = c.child(row().gap(3.0).center_y().child(label("Quarantine a file:", T_SMALL, t.text_dim)).child(value(s, t, "quar".into(), "Plug-in file to quarantine (full path)", "type a path".into(), String::new(), 160.0)));
    let st = d.get("plugin.scan_status", &json!({}));
    let active = st.is_some_and(|v| v["active"] == true);
    c = c.child(note(t, st.map_or("Reading the scan status...".to_string(), |v| format!("Scan: {} ({} of {} files)", v["outcome"].as_str().unwrap_or(""), v["done_files"], v["total_files"]))))
        .child(if active { btn(t, "scan-cancel".into(), "Cancel scan", "Stop the plug-in scan at the next file".into(), act("plugin.scan_cancel", json!({}), "Cancel Scan")) } else { btn(t, "scan-start".into(), "Rescan plug-ins", "Scan the plug-in folders again in the background".into(), act("plugin.scan_start", json!({}), "Rescan Plug-ins")) });
    c
}
