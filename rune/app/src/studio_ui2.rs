//! The Studio tab's other views (wave 3, W12): Controllers and OSC (the launcher's controller
//! bindings, bindings to commands and workflows, MPE input, controller re-connection, Mackie Control,
//! the OSC server), Ramps and Tuning (the automation switches, each automated parameter's precision,
//! per-sample modulation routes, the session tuning table), the accessibility check of Rune's own
//! tree, and Preferences > Folders (each plug-in format's folders).

use rune::{El, col, row};
use serde_json::{Value, json};

use crate::desk::DeskView;
use crate::desk_ui::{btn, column, note};
use crate::state::App;
use crate::studio::*;
use crate::studio_ui::{chips, field, get, outcome, pending, status, switch};
use crate::theme::*;
use crate::ui::label;

fn ch_text(c: &Value) -> String {
    match c.as_i64() {
        Some(n) if n >= 0 => format!("channel {}", n + 1),
        _ => "any channel".into(),
    }
}

fn bindings(s: &App, t: &Theme, d: &DeskView) -> El {
    let mut c = column(t, "bd-list", "Launcher controller bindings", Some(320.0));
    match get(d, "session.bindings") {
        None => c = c.child(pending(t, d, "session.bindings", &json!({}))),
        Some(v) => {
            c = c.child(note(t, format!("Controller {}. A bound note launches its cell or scene, or stops all.", if v["connected"] == true { "connected" } else { "not connected (choose its input below)" })));
            for b in v["bindings"].as_array().into_iter().flatten() {
                let (k, ch) = (b["key"].as_i64().unwrap_or(0), b["channel"].as_i64().unwrap_or(-1));
                let what = match b["action"].as_str().unwrap_or("") {
                    "slot" => format!("launches track {}, scene {}", b["track"].as_i64().unwrap_or(0) + 1, b["scene"].as_i64().unwrap_or(0) + 1),
                    "scene" => format!("launches scene {}", b["scene"].as_i64().unwrap_or(0) + 1),
                    _ => "stops all".to_string(),
                };
                let words = format!("{} ({}) {what}", crate::model::pitch_name(k.clamp(0, 127) as u8), ch_text(&b["channel"]));
                c = c.child(row().key(format!("bd-{k}-{ch}")).role("listitem").label(words.clone()).gap(4.0).center_y().w_full().child(label(words, T_SMALL, t.text).grow(1.0).min_w(0.0).truncate())
                    .child(btn(t, format!("bd-remove-{k}-{ch}"), "Remove", format!("Remove the binding on {}", crate::model::pitch_name(k.clamp(0, 127) as u8)), act("bind.remove", &format!("{k}:{ch}")))));
            }
        }
    }
    let actions = choices(s, "session.bind", "action");
    c.child(row().gap(4.0).child(field(s, t, "bd.key", "Note", "C3 or 48", 70.0)).child(field(s, t, "bd.ch", "MIDI channel", "any", 60.0))
        .child(field(s, t, "bd.track", "Track number", "track", 60.0)).child(field(s, t, "bd.scene", "Scene number", "scene", 60.0)))
        .child(chips(s, t, "bd.action", "Action", &actions, None))
        .child(row().gap(4.0).child(btn(t, "bd-add".into(), "Bind", "Bind the note to the action (replaces a binding on the same note)".into(), act("bind.add", "")))
            .child(btn(t, "bd-learn".into(), "Learn", "Bind the next note the connected controller plays to the action".into(), act("bind.learn", ""))))
        .child(outcome(s, t, "bind"))
}

fn command_bindings(s: &App, t: &Theme, d: &DeskView) -> El {
    let mut c = column(t, "cb-list", "Controller bindings to commands and workflows", Some(330.0));
    match get(d, "session.command_bindings") {
        None => c = c.child(pending(t, d, "session.command_bindings", &json!({}))),
        Some(v) => {
            for b in v["targets"].as_array().into_iter().flatten() {
                let trig = b["trigger"].as_str().unwrap_or("note");
                let n = if trig == "cc" { b["controller"].as_i64().unwrap_or(0) } else { b["key"].as_i64().unwrap_or(0) };
                let ch = b["channel"].as_i64().unwrap_or(-1);
                let src = if trig == "cc" { format!("CC {n}") } else { crate::model::pitch_name(n.clamp(0, 127) as u8) };
                let words = format!("{src} ({}) runs {} {}{}", ch_text(&b["channel"]), b["target"].as_str().unwrap_or("command"), b["name"].as_str().unwrap_or(""), if b["resolved"] == false { " (not found now)" } else { "" });
                c = c.child(row().key(format!("cb-{trig}-{n}-{ch}")).role("listitem").label(words.clone()).gap(4.0).center_y().w_full().child(label(words, T_SMALL, t.text).grow(1.0).min_w(0.0).truncate())
                    .child(btn(t, format!("cb-remove-{trig}-{n}-{ch}"), "Remove", format!("Remove the binding on {src}"), act("cbind.remove", &format!("{trig}:{n}:{ch}")))));
            }
        }
    }
    let triggers = choices(s, "session.bind_command", "trigger");
    c.child(chips(s, t, "cb.trigger", "Trigger", &triggers, None))
        .child(row().gap(4.0).child(field(s, t, "cb.num", "Note or controller number", "C3 / 20", 80.0)).child(field(s, t, "cb.ch", "MIDI channel", "any", 60.0)))
        .child(row().gap(4.0).child(field(s, t, "cb.cmd", "Command id (needs no arguments)", "transport.play", 150.0)).child(field(s, t, "cb.wf", "or a workflow's name", "workflow", 120.0)))
        .child(btn(t, "cb-add".into(), "Bind", "Run the command or workflow once each time the note or controller is played".into(), act("cbind.add", "")))
        .child(outcome(s, t, "cbind"))
}

fn ports(v: Option<&Value>, k: &str) -> Vec<String> {
    v.and_then(|v| v[k].as_array()).into_iter().flatten().filter_map(|x| x.as_str().map(String::from)).collect()
}

fn surfaces(s: &App, t: &Theme, d: &DeskView) -> El {
    let p = get(d, "surface.mcu_ports");
    let (ins, outs) = (ports(p, "inputs"), ports(p, "outputs"));
    let mut c = column(t, "mcu", "Mackie Control surface", Some(320.0));
    match get(d, "surface.mcu_state") {
        None => c = c.child(pending(t, d, "surface.mcu_state", &json!({}))),
        Some(v) if v["connected"] == true => {
            let bank = v["bank"].as_i64().unwrap_or(0);
            c = c.child(status(t, "mcu-status", format!("Connected: in {}, out {}; strips show the tracks from {}; {} event(s) in, {} out", v["input"].as_str().unwrap_or(""), v["output"].as_str().unwrap_or(""), bank + 1, v["events_in"], v["events_out"])))
                .child(row().gap(4.0).child(btn(t, "mcu-bank-down".into(), "Bank -8", "Show the eight tracks before".into(), act("mcu.bank", &(bank - 8).max(0).to_string())))
                    .child(btn(t, "mcu-bank-up".into(), "Bank +8", "Show the next eight tracks".into(), act("mcu.bank", &(bank + 8).to_string())))
                    .child(btn(t, "mcu-disconnect".into(), "Disconnect", "Disconnect the control surface".into(), run("mcu", "surface.mcu_disconnect", json!({}), "Disconnect Surface"))));
        }
        Some(_) => c = c.child(status(t, "mcu-status", "Not connected. Faders set volume, V-pots pan, the buttons mute, solo, arm, select and run the transport; motor faders and LEDs follow (the strip LCD is not sent).")),
    }
    c.child(chips(s, t, "mcu.in", "Surface input", &ins, None)).child(chips(s, t, "mcu.out", "Surface output", &outs, None))
        .child(btn(t, "mcu-connect".into(), "Connect", "Connect the surface on the chosen ports".into(), act("mcu.connect", "")))
        .child(chips(s, t, "ctl.in", "Launcher controller input", &ins, None))
        .child(btn(t, "ctl-connect".into(), "Open controller", "Open the chosen port for the launcher's bindings".into(), act("ctl.connect", "")))
        .child(outcome(s, t, "mcu"))
}

fn osc(s: &App, t: &Theme, d: &DeskView) -> El {
    let mut c = column(t, "osc", "OSC control server", Some(300.0));
    match get(d, "osc.get_state") {
        None => c = c.child(pending(t, d, "osc.get_state", &json!({}))),
        Some(v) if v["running"] == true => {
            c = c.child(status(t, "osc-status", format!("Listening on {}:{} ({} scope): {} request(s), {} ran, {} refused. A message to {}<command-id> runs that command.", v["address"].as_str().unwrap_or(""), v["port"], v["scope"].as_str().unwrap_or(""), v["received"], v["succeeded"], v["errors"], v["prefix"].as_str().unwrap_or("/zene/"))))
                .child(btn(t, "osc-stop".into(), "Stop", "Stop the OSC server and close its port".into(), run("osc", "osc.stop", json!({}), "Stop OSC Server")));
        }
        Some(v) => c = c.child(status(t, "osc-status", if v["available"] == false { v["reason"].as_str().unwrap_or("unavailable").to_string() } else { "Off. 127.0.0.1 is this machine only; another address lets the network reach it (the remote scope then).".into() })),
    }
    let scopes = choices(s, "osc.start", "scope");
    c.child(row().gap(4.0).child(field(s, t, "osc.addr", "Address (an IP literal)", "127.0.0.1", 100.0)).child(field(s, t, "osc.port", "UDP port (0: any free port)", "9000", 70.0)))
        .child(chips(s, t, "osc.scope", "Scope", &scopes, None))
        .child(btn(t, "osc-start".into(), "Start", "Start the OSC server on the address and port".into(), act("osc.start", "")))
        .child(outcome(s, t, "osc"))
}

fn inputs(s: &App, t: &Theme, d: &DeskView) -> El {
    let mut c = column(t, "midi-in", "MIDI input", Some(300.0));
    if let Some(v) = get(d, "device.mpe_get_state") {
        let on = v["enabled"] == true;
        c = c.child(switch(t, "mpe-input", "MPE input (a member channel's bend, pressure and CC74 are that note's expression)", on, run("mpe", "device.mpe_set", json!({"enabled": !on}), "MPE Input")))
            .child(note(t, v["applies_to"].as_str().unwrap_or("")));
    }
    match get(d, "midi.reconnect_status") {
        None => c = c.child(pending(t, d, "midi.reconnect_status", &json!({}))),
        Some(v) => {
            let on = v["enabled"] == true;
            c = c.child(switch(t, "reconnect", "Re-connect controllers that come back (by their name, not their address)", on, run("mpe", "midi.reconnect_arm", json!({"enabled": !on}), "Controller Re-connection")))
                .child(note(t, format!("{} remembered assignment(s), {} live, {} lost; {} re-connection(s) so far", v["assignment_count"], v["live_count"], v["lost_count"], v["reconnects"])));
            for a in v["assignments"].as_array().into_iter().flatten() {
                c = c.child(note(t, format!("{} -> {} ({})", a["identity"].as_str().unwrap_or(""), a["port"].as_str().unwrap_or(""), a["state"].as_str().unwrap_or(""))));
            }
        }
    }
    c.child(outcome(s, t, "mpe"))
}

pub fn control(s: &App, t: &Theme, d: &DeskView) -> El {
    crate::studio_ui::columns(vec![bindings(s, t, d), command_bindings(s, t, d), surfaces(s, t, d), osc(s, t, d), inputs(s, t, d)])
}

fn tuning(s: &App, t: &Theme, d: &DeskView) -> El {
    let mut c = column(t, "mts", "Session Tuning", Some(340.0));
    match get(d, "mts.get_state") {
        None => c = c.child(pending(t, d, "mts.get_state", &json!({}))),
        Some(v) => {
            let mut words = if v["active"] != true { "12-TET (no session table)".to_string() } else if let Some(sc) = v["scale"].as_str().filter(|x| !x.is_empty()) { format!("Scale: {sc}") } else { format!("Session table active ({})", v["source"].as_str().unwrap_or("")) };
            if let Some(k) = v["keymap"].as_str().filter(|x| !x.is_empty()) {
                words.push_str(&format!(", keymap: {k}"));
            }
            if v["mts_master"] == true {
                words.push_str(", published over MTS-ESP");
            }
            let master = v["mts_master"] == true;
            c = c.child(status(t, "mts-status", words))
                .child(switch(t, "mts-master", "Publish as MTS-ESP Master", master, run("tuning", "mts.master_set", json!({"enabled": !master}), "MTS-ESP Master")))
                .child(note(t, format!("MTS-ESP library: {}", v["mts_library"].as_str().unwrap_or("unknown"))));
        }
    }
    c.child(row().gap(4.0).child(field(s, t, "mts.scale", "Scala scale (.scl)", "full path of a .scl file", 200.0)).child(btn(t, "mts-scale".into(), "Load Scala Scale", "Activate the session table from the scale".into(), act("mts.scale", ""))))
        .child(row().gap(4.0).child(field(s, t, "mts.keymap", "Keymap (.kbm)", "full path of a .kbm file", 200.0)).child(btn(t, "mts-keymap".into(), "Load Keymap", "Rebuild the table with the keymap".into(), act("mts.keymap", ""))))
        .child(btn(t, "mts-reset".into(), "Reset to 12-TET", "Put the session table back to 12-TET and switch it off".into(), run("tuning", "mts.reset", json!({}), "Reset Tuning")))
        .child(btn(t, "tempo-map".into(), "Tempo Map...", "The tempo map's events, its Active switch, add, remove and clear: the Arrangement panel's tempo lane".into(), crate::command::Command::Arr(crate::arrange_cmd::ArrCmd::ShowPanel)))
        .child(outcome(s, t, "tuning"))
}

fn ramp_rows(s: &App, t: &Theme, d: &DeskView, mut c: El) -> El {
    let args = json!({"include_block_mode": true});
    let Some(v) = d.get("automation.ramp_get", &args) else { return c.child(pending(t, d, "automation.ramp_get", &args)) };
    let modes = choices(s, "automation.ramp_set", "mode");
    if v["parameters"].as_array().is_none_or(|a| a.is_empty()) {
        c = c.child(note(t, "No automated parameter: add an automation lane first (the Arrangement panel, or a parameter's Automate)."));
    }
    for p in v["parameters"].as_array().into_iter().flatten() {
        let (track, param) = (p["track"].as_str().unwrap_or(""), p["parameter"].as_str().unwrap_or(""));
        let mode = p["mode"].as_str().unwrap_or("");
        let words = format!("{}: {mode} precision ({}){}", p["clip"].as_str().unwrap_or(param), if p["mode_source"] == "explicit" { "set" } else { "the default" }, if p["moves_inside_block"] == true { "; moving inside the block" } else { "" });
        let mut r = row().key(format!("ramp-{track}-{param}")).role("listitem").label(words.clone()).gap(4.0).center_y().w_full().child(label(words, T_SMALL, t.text).grow(1.0).min_w(0.0).truncate());
        for m in &modes {
            r = r.child(crate::desk_ui::chip(t, format!("ramp-{track}-{param}-{m}"), m, format!("{} at {m} precision", p["clip"].as_str().unwrap_or(param)), mode == m, act("ramp.set", &format!("{track}|{param}|{m}"))));
        }
        c = c.child(r);
    }
    c
}

fn per_sample(t: &Theme, d: &DeskView, mut c: El) -> El {
    let Some(v) = get(d, "modulator.get_state") else { return c.child(pending(t, d, "modulator.get_state", &json!({}))) };
    if v["modulators"].as_array().is_none_or(|a| a.is_empty()) {
        return c.child(note(t, "No modulator: make one in Devices > Control."));
    }
    for m in v["modulators"].as_array().into_iter().flatten() {
        let id = m["id"].as_str().unwrap_or("");
        for x in m["targets"].as_array().into_iter().flatten() {
            let i = x["index"].as_i64().unwrap_or(0);
            let on = x["per_sample"] == true;
            let name = format!("{} -> {} {} parameter {}: per-sample", m["name"].as_str().unwrap_or(id), x["channel"].as_str().unwrap_or(""), x["effect"], x["parameter"].as_str().unwrap_or(""));
            c = c.child(switch(t, &format!("ps-{id}-{i}"), &name, on, act("ps.set", &format!("{id}|{i}|{}", if on { "off" } else { "on" }))));
        }
    }
    c
}

pub fn ramps(s: &App, t: &Theme, d: &DeskView) -> El {
    let mut sw = group(t, "auto-switches", "Automation switches");
    if let Some(v) = get(d, "automation.switches") {
        for (k, name) in [("read", "Read automation (off: every control keeps its manual value)"), ("write", "Write automation (off: no control records)"), ("punched_writes", "Write only inside the punch region")] {
            let on = v[k] == true;
            sw = sw.child(switch(t, &format!("auto-{k}"), name, on, run("ramps", "automation.switches", json!({k: !on}), "Automation Switches")));
        }
    } else {
        sw = sw.child(pending(t, d, "automation.switches", &json!({})));
    }
    let rp = ramp_rows(s, t, d, group(t, "auto-ramps", "Automation precision (sample: inside each audio block; block: once a block)"));
    let ps = per_sample(t, d, group(t, "auto-per-sample", "Per-sample modulation (a fast LFO does not zipper)"));
    let left = column(t, "auto", "Automation", Some(460.0)).child(sw).child(rp.child(outcome(s, t, "ramps"))).child(ps);
    crate::studio_ui::columns(vec![left, tuning(s, t, d)])
}

/// A titled group inside a column.
fn group(t: &Theme, key: &str, title: &str) -> El {
    col().key(key.to_string()).role("group").label(title.to_string()).w_full().gap(4.0).child(crate::ui::section(t, title))
}

pub fn access(s: &App, t: &Theme) -> El {
    let mut c = column(t, "a11y-check", "Accessibility check of this window", Some(640.0))
        .child(note(t, "Walks Rune's own accessibility tree: controls a screen reader would announce with no name, controls that act but whose role says nothing, switches and sliders with no state or value, and controls Tab cannot reach."))
        .child(btn(t, "a11y-run".into(), "Run Check", "Check every control now on screen".into(), cmd(StudioCmd::Audit)));
    match &s.studio.audit {
        None if s.studio.audit_asked => c = c.child(note(t, "Checking at the next frame ...")),
        None => c = c.child(note(t, "Not run yet.")),
        Some(r) => {
            c = c.child(status(t, "a11y-summary", r.summary()));
            for (i, f) in r.findings.iter().take(50).enumerate() {
                c = c.child(label(f.clone(), T_SMALL, t.text_dim).wrap().key(format!("a11y-finding-{i}")).role("listitem"));
            }
        }
    }
    crate::studio_ui::columns(vec![c])
}

/// The Qt Settings dialog's Paths entries: (the engine's configuration key, the Qt label).
pub const PATHS: [(&str, &str); 8] = [("paths/workingdir", "Zene Studio working directory"), ("paths/vstdir", "VST plugins directory"), ("paths/ladspadir", "LADSPA plugins directories"), ("paths/sf2dir", "SF2 directory"),
    ("paths/defaultsf2", "Default SF2"), ("paths/gigdir", "GIG directory"), ("paths/theme", "Theme directory"), ("paths/backgroundtheme", "Background artwork")];

/// Preferences > Folders: each hosted format's own folders (searched first), the format's usual places
/// and what a scan reads now; a change is read at the next rescan (LV2: the next start).
pub fn folders(s: &App, t: &Theme, d: &DeskView) -> El {
    let Some(v) = get(d, "plugin.paths_get") else { return pending(t, d, "plugin.paths_get", &json!({})) };
    let mut c = col().key("prefs-folders").w_full().gap(8.0).child(note(t, "Plug-in folders are kept in the engine's configuration, not the project; each change is one undo step."));
    for f in v["formats"].as_array().into_iter().flatten() {
        let fmt = f["format"].as_str().unwrap_or("");
        let mut g = col().key(format!("folders-{fmt}")).role("group").label(format!("{} folders", fmt.to_uppercase())).w_full().gap(3.0)
            .child(label(format!("{}: read at the {}", fmt.to_uppercase(), if f["applies"] == "next_start" { "next start" } else { "next rescan" }), T_LABEL, t.text));
        for dir in f["dirs"].as_array().into_iter().flatten().filter_map(|x| x.as_str()) {
            g = g.child(row().key(format!("folder-{fmt}-{dir}")).role("listitem").label(format!("Your folder {dir}")).gap(4.0).center_y().w_full().child(label(dir.to_string(), T_SMALL, t.text).grow(1.0).min_w(0.0).truncate())
                .child(btn(t, format!("folder-remove-{fmt}-{dir}"), "Remove", format!("Stop searching {dir}"), act("paths.remove", &format!("{fmt}|{dir}")))));
        }
        let defaults: Vec<&str> = f["defaults"].as_array().into_iter().flatten().filter_map(|x| x.as_str()).collect();
        g = g.child(note(t, format!("Usual places: {}", defaults.join(", "))))
            .child(row().gap(4.0).child(field(s, t, &format!("pa.{fmt}"), &format!("A {} folder to add", fmt.to_uppercase()), "full path of a folder", 220.0))
                .child(btn(t, format!("folder-add-{fmt}"), "Add", format!("Search this folder for {} plug-ins first", fmt.to_uppercase()), act("paths.add", fmt))));
        c = c.child(g);
    }
    let midi = get(d, "midi.device_list");
    let configured = midi.and_then(|m| m["configured"].as_str()).filter(|x| !x.is_empty()).unwrap_or("the default");
    let lw = json!({"key": "import/loopwarp"});
    c = c.child(label("Import", T_LABEL, t.text));
    c = match d.get("settings.get", &lw) {
        None => c.child(pending(t, d, "settings.get", &lw)),
        Some(v) => {
            let on = v["value"] == "follow_project";
            c.child(switch(t, "loopwarp", "Auto-Warp Dropped Loops (a dropped audio loop follows the project's tempo and key; off, it keeps its own speed and pitch)", on, act("import.loopwarp", if on { "off" } else { "on" })))
                .child(outcome(s, t, "import"))
        }
    };
    // The Qt Settings dialog's Paths page: shown as the engine has them. Not editable here: the engine's
    // settings.set answers for a paths/ key but keeps the old value (measured on 0.4.0-alpha.8831).
    let mut g = col().key("folders-engine").role("group").label("The engine's folders").w_full().gap(2.0).child(label("The engine's folders (shown only: the engine does not take a change to them over its control socket)", T_LABEL, t.text).wrap());
    for (key, title) in PATHS {
        let words = match d.get("settings.get", &json!({"key": key})) {
            Some(v) => format!("{title}: {}", v["value"].as_str().filter(|x| !x.is_empty()).unwrap_or("(not set)")),
            None => format!("{title}: reading ..."),
        };
        g = g.child(label(words.clone(), T_SMALL, t.text_dim).wrap().key(format!("path-{}", key.replace('/', "-"))).role("listitem").label(words));
    }
    c = c.child(g);
    c.child(label("MIDI interface", T_LABEL, t.text))
        .child(note(t, format!("Running: {}; the configuration selects {configured}. Shown only: the engine lists the audio devices it offers but not its MIDI interfaces, so there is nothing to choose from here.", midi.and_then(|m| m["client"].as_str()).unwrap_or("reading ..."))))
        .child(outcome(s, t, "paths"))
}
