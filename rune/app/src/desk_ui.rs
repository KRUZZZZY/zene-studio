//! The dock's Routing panel (W3): the selected channel's sends (level, pan, pre/post, on/off,
//! remove, meters), returns and sidechains; the routing matrix; solo and listen modes, the pan law,
//! mixer snapshots, the channel EQ and clearing the clip lights; VCA groups. Every value shown is
//! the engine's answer to a read (`desk.rs`); every button is one engine command.

use rune::{El, col, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::*;
use crate::model::TrackId;
use crate::state::*;
use crate::theme::*;
use crate::ui::{button, label, on_cmd, section, toggle};

pub fn act(cmd: &str, args: Value, label: &str) -> Command {
    Command::Desk(DeskCmd::Act { cmd: cmd.to_string(), args, label: label.to_string() })
}

/// A labelled button that runs `c`; `name` is its accessible name.
pub fn btn(t: &Theme, key: String, text: &str, name: String, c: Command) -> El {
    on_cmd(button(t).key(key).h(TARGET).label(name.clone()).help(name).child(label(text, T_SMALL, t.text)), c)
}

/// A choice chip (radio-like): lit when `on`.
pub fn chip(t: &Theme, key: String, text: &str, name: String, on: bool, c: Command) -> El {
    on_cmd(toggle(t, on, t.accent).key(key).label(name.clone()).help(name).child(label(text, T_SMALL, if on { t.on_accent } else { t.text_dim })), c)
}

/// A value that is typed into when pressed: field `key`, shown as `shown`, edited from `start`.
pub fn value(s: &App, t: &Theme, key: String, name: &str, shown: String, start: String, w: f32) -> El {
    if s.desk.editing.as_deref() == Some(key.as_str()) {
        return crate::ui::entry(t, &format!("edit-{key}"), name, w, &s.desk.edit, |s| &mut s.desk.edit, |s, _| {
            let k = s.desk.editing.clone().unwrap_or_default();
            s.run(Command::Desk(DeskCmd::Submit(k)));
            s.desk.editing.is_none()
        });
    }
    on_cmd(button(t).key(key.clone()).w(w).h(22.0).label(format!("{name}: {shown}")).help(format!("{name}: {shown}. Press to type a value")).child(label(shown, T_NUM_SMALL, t.text)), Command::Desk(DeskCmd::Edit(Some((key, start)))))
}

pub fn column(t: &Theme, key: &str, title: &str, w: Option<f32>) -> El {
    let c = col().key(key.to_string()).role("group").label(title.to_string()).h_full().min_h(0.0).padding(8.0).gap(4.0).fill(t.panel).scroll(rune::ScrollSpec { stick_bottom: false }).child(section(t, title));
    match w {
        Some(w) => c.w(w),
        None => c.grow(1.0).min_w(0.0),
    }
}

pub fn note(t: &Theme, text: impl Into<String>) -> El {
    label(text, T_SMALL, t.text_faint).wrap()
}

/// The engine channel of the selected strip, with its name.
pub fn selected_channel(s: &App) -> Option<(TrackId, String, String)> {
    let id = s.focus_track()?;
    let ch = s.engine.mixer_view()?.strip(id)?.channel.clone()?;
    let name = s.project.track(id).map(|t| t.name.clone()).unwrap_or_else(|| ch.clone());
    Some((id, ch, name))
}

/// The reads the shown desk panel needs (none while it is hidden).
pub fn wants(s: &App) -> Vec<(String, Value)> {
    // W19: MIDI learn's reads, with the dock's and the inspector's.
    let mut w = shown_wants(s);
    if s.engine.desk().is_some() {
        w.extend(crate::learn::wants(s));
        w.extend(crate::step_input::wants(s));
    }
    w
}

fn shown_wants(s: &App) -> Vec<(String, Value)> {
    // W6: the Preferences window is modal; while it is open its page's reads are the ones wanted.
    if let Some(w) = crate::prefs_engine_ui::wants(s).filter(|_| s.engine.desk().is_some()) {
        return w;
    }
    if !s.show_dock || s.engine.desk().is_none() {
        return Vec::new();
    }
    let ch = selected_channel(s).map(|c| c.1);
    match s.dock_tab {
        DockTab::Routing if s.desk.choice("routing-view") == Some("console") => crate::mixer_extra::wants(s),
        DockTab::Routing => {
            let mut w: Vec<(String, Value)> = ["routing.matrix", "pdc.report", "mixer.solo_mode", "mixer.listen_mode", "mixer.options", "mixer.snapshot_list", "vca.list"].iter().map(|c| (c.to_string(), json!({}))).collect();
            if let Some(ch) = ch {
                w.push(("mixer.channel_eq".into(), json!({"channel": ch})));
                w.push(("mixer.send_meters".into(), json!({"channel": ch})));
            }
            w
        }
        // W9: the strips' tooltips say each channel's delay compensation (the Qt strip tooltip).
        // W15: and the strips are drawn with the engine's mixer view options.
        // W17: which of them are buses, and frozen (`bus_menu.rs`).
        DockTab::Mixer => vec![("pdc.report".to_string(), json!({})), ("window.mixer_view".to_string(), json!({})), ("bus.list".to_string(), json!({}))],
        DockTab::Devices if s.desk.choice("devices-view") == Some("instrument") => crate::instrument_ui::wants(s),
        DockTab::Devices if crate::devices_w9::wants(s).is_some() => crate::devices_w9::wants(s).unwrap_or_default(),
        DockTab::Devices => crate::devices_ui::wants(s, ch),
        DockTab::Studio => crate::studio::wants(s),
        DockTab::Arrange => crate::arr13::wants(s),
        _ => Vec::new(),
    }
}

pub fn side_text(s: &App) -> String {
    let Some(d) = s.engine.desk() else { return NO_DESK.into() };
    let sel = selected_channel(s).map_or("no channel selected (select a strip or track)".to_string(), |c| format!("channel: {}", c.2));
    let last = match &d.last {
        Some((l, Some(why))) => format!("; {l} refused: {why}"),
        Some((l, None)) => format!("; done: {l}"),
        None => String::new(),
    };
    format!("{sel}{}{last}", if d.pending.is_empty() { String::new() } else { format!("; sending: {}", d.pending.join(", ")) })
}

fn channels(d: &DeskView) -> Vec<(String, String, Vec<Value>)> {
    d.get("routing.matrix", &json!({})).and_then(|m| m["channels"].as_array()).into_iter().flatten()
        .map(|c| (c["channel"].as_str().unwrap_or("").to_string(), c["name"].as_str().unwrap_or("").to_string(), c["sends"].as_array().cloned().unwrap_or_default())).collect()
}

fn name_of(chs: &[(String, String, Vec<Value>)], id: &str) -> String {
    chs.iter().find(|c| c.0 == id).map_or(id.to_string(), |c| c.1.clone())
}

pub fn view(s: &App, t: &Theme) -> El {
    let body = row().key("routing-panel").role("region").label("Routing").grow(1.0).min_h(0.0).w_full().gap(1.0).fill(t.line);
    let Some(d) = s.engine.desk() else {
        return body.child(col().grow(1.0).padding(14.0).fill(t.panel).child(label(NO_DESK, T_BODY, t.text_dim).wrap()));
    };
    let chs = channels(d);
    let v = s.desk.choice("routing-view").unwrap_or("channel").to_string();
    let cols = match v.as_str() {
        "matrix" => row().grow(1.0).min_w(0.0).h_full().gap(1.0).scroll_x().child(matrix_column(t, d, &chs)),
        "groups" => row().grow(1.0).min_w(0.0).h_full().gap(1.0).child(vca_column(s, t, d, &chs)),
        "console" => crate::mixer_extra::view(s, t, d),
        _ => row().grow(1.0).min_w(0.0).h_full().gap(1.0).child(sends_column(s, t, d, &chs)).child(mixer_column(s, t, d, &chs)),
    };
    body.child(views(t, "routing-view", &v, &[("channel", "Channel"), ("matrix", "Matrix"), ("groups", "VCA groups"), ("console", "Console")])).child(cols)
}

/// The panel's view chooser: one Tab stop, a radio group of the views.
pub fn views(t: &Theme, slot: &str, on: &str, list: &[(&str, &str)]) -> El {
    let mut c = col().key(format!("{slot}-chooser")).role("radiogroup").label("Panel view").w(96.0).h_full().min_h(0.0).padding(6.0).gap(4.0).fill(t.panel).scroll(rune::ScrollSpec { stick_bottom: false });
    for (id, name) in list {
        c = c.child(chip(t, format!("{slot}-{id}"), name, format!("Show {name}"), on == *id, Command::Desk(DeskCmd::Choose { slot: slot.to_string(), value: id.to_string() })));
    }
    c
}

fn sends_column(s: &App, t: &Theme, d: &DeskView, chs: &[(String, String, Vec<Value>)]) -> El {
    let Some((_, ch, name)) = selected_channel(s) else {
        return column(t, "desk-sends", "Sends", None).child(note(t, "Select a strip (or a track with a channel of its own) to see and edit its sends."));
    };
    let mut c = column(t, "desk-sends", &format!("Sends of {name}"), None);
    let meters = d.get("mixer.send_meters", &json!({"channel": ch})).and_then(|m| m["sends"].as_array()).cloned().unwrap_or_default();
    let sends = chs.iter().find(|x| x.0 == ch).map(|x| x.2.clone()).unwrap_or_default();
    if d.get("routing.matrix", &json!({})).is_none() {
        c = c.child(note(t, "Reading the engine's routing..."));
    }
    for sd in &sends {
        let to = sd["to"].as_str().unwrap_or("").to_string();
        let tn = name_of(chs, &to);
        let (amount, on, pre) = (sd["amount"].as_f64().unwrap_or(0.0), sd["enabled"].as_bool().unwrap_or(true), sd["pre_fader"].as_bool().unwrap_or(false));
        let level = meters.iter().find(|m| m["to"] == to.as_str()).map(|m| format!("{:.0} dB", m["left_db"].as_f64().unwrap_or(-120.0).max(m["right_db"].as_f64().unwrap_or(-120.0)))).unwrap_or_else(|| "-".into());
        let k = format!("{ch}-{to}");
        let base = json!({"channel": ch, "to": to});
        let with = |extra: Value| { let mut a = base.clone(); for (k, v) in extra.as_object().unwrap() { a[k] = v.clone(); } a };
        c = c.child(row().key(format!("send-{k}")).role("group").label(format!("Send to {tn}, {}, {}, {}", db_text(amount), if pre { "pre-fader" } else { "post-fader" }, if on { "on" } else { "off" })).center_y().gap(3.0)
            .child(label(tn.clone(), T_LABEL, if on { t.text } else { t.text_faint }).truncate().w(70.0))
            .child(btn(t, format!("send-down-{k}"), "-", format!("Send to {tn} down 1 dB"), act("mixer.send_to", with(json!({"amount": gain_step(amount, -1.0)})), "Send Level")))
            .child(value(s, t, format!("send:{ch}:{to}"), &format!("Send to {tn} level"), db_text(amount), format!("{:.1}", 20.0 * amount.max(1e-6).log10()), 62.0))
            .child(btn(t, format!("send-up-{k}"), "+", format!("Send to {tn} up 1 dB"), act("mixer.send_to", with(json!({"amount": gain_step(amount, 1.0)})), "Send Level")))
            .child(chip(t, format!("send-pre-{k}"), if pre { "Pre" } else { "Post" }, format!("Send to {tn} is {}; press for {}", if pre { "pre-fader" } else { "post-fader" }, if pre { "post-fader" } else { "pre-fader" }), pre, act("mixer.send_to", with(json!({"amount": amount, "pre_fader": !pre})), "Send Pre/Post")))
            .child(chip(t, format!("send-on-{k}"), if on { "On" } else { "Off" }, format!("Send to {tn} {}", if on { "on; press to switch it off (it keeps its level)" } else { "off; press to switch it on" }), on, act("mixer.send_enable", with(json!({"enabled": !on})), "Send On/Off")))
            .child(btn(t, format!("send-remove-{k}"), "x", format!("Remove the send to {tn}"), act("mixer.route_remove", base.clone(), "Remove Send"))));
        c = c.child(row().gap(4.0).center_y().child(label(format!("meter {level}"), T_SMALL, t.text_faint).w(80.0))
            .child(value(s, t, format!("span:{ch}:{to}"), &format!("Send to {tn} pan (-100 left .. 100 right)"), "pan: type".into(), "0".into(), 80.0)));
    }
    c = c.child(note(t, "The engine reports no send pan (only sets it): the pan field takes a typed value."));
    let present: Vec<String> = sends.iter().filter_map(|x| x["to"].as_str().map(String::from)).collect();
    let mut add = row().w_full().flex_wrap().gap(3.0);
    for (id, n, _) in chs.iter().filter(|x| x.0 != ch && !present.contains(&x.0)) {
        add = add.child(btn(t, format!("send-add-{id}"), n, format!("Add a send from {name} to {n}"), act("mixer.send_to", json!({"channel": ch, "to": id}), "Add Send")));
    }
    c = c.child(label("Add a send to:", T_SMALL, t.text_dim)).child(add)
        .child(btn(t, "send-return".into(), "New return...", format!("Make a return channel fed by {name}"), Command::Desk(DeskCmd::Edit(Some((format!("return:{ch}"), "Return".into()))))));
    if s.desk.editing.as_deref() == Some(&format!("return:{ch}")) {
        c = c.child(value(s, t, format!("return:{ch}"), "Return name", String::new(), String::new(), 200.0));
    }
    // Sidechains: pdc.report lists them (mixer.get_state and routing.matrix do not).
    let taps = d.choices("mixer.sidechain_to", "tap_point");
    let tap = s.desk.choice("tap").map(String::from).or_else(|| taps.first().cloned());
    let sc: Vec<Value> = d.get("pdc.report", &json!({})).and_then(|p| p["sidechain"]["routes"].as_array()).into_iter().flatten().filter(|r| r["from"] == ch.as_str()).cloned().collect();
    c = c.child(section(t, "Sidechains"));
    for r in &sc {
        let to = r["to"].as_str().unwrap_or("").to_string();
        let tn = name_of(chs, &to);
        c = c.child(row().gap(4.0).center_y().key(format!("sc-{ch}-{to}")).role("group").label(format!("Sidechain to {tn}, {}, tapped {}", db_text(r["amount"].as_f64().unwrap_or(0.0)), r["tap_point"].as_str().unwrap_or("")))
            .child(label(format!("{tn} ({}, {})", db_text(r["amount"].as_f64().unwrap_or(0.0)), r["tap_point"].as_str().unwrap_or("")), T_SMALL, t.text).grow(1.0))
            .child(btn(t, format!("sc-remove-{to}"), "x", format!("Remove the sidechain to {tn}"), act("mixer.route_remove", json!({"channel": ch, "to": to, "sidechain": true}), "Remove Sidechain"))));
    }
    let mut tp = row().w_full().flex_wrap().gap(3.0).child(label("Tap:", T_SMALL, t.text_dim));
    for x in &taps {
        tp = tp.child(chip(t, format!("tap-{x}"), x, format!("Tap the sidechain {x}"), tap.as_deref() == Some(x.as_str()), Command::Desk(DeskCmd::Choose { slot: "tap".into(), value: x.clone() })));
    }
    let mut to = row().w_full().flex_wrap().gap(3.0).child(label("Sidechain to:", T_SMALL, t.text_dim));
    for (id, n, _) in chs.iter().filter(|x| x.0 != ch) {
        let mut a = json!({"channel": ch, "to": id});
        if let Some(tap) = &tap { a["tap_point"] = json!(tap); }
        to = to.child(btn(t, format!("sc-add-{id}"), n, format!("Sidechain {name} into {n}"), act("mixer.sidechain_to", a, "Add Sidechain")));
    }
    c.child(tp).child(to)
}

fn matrix_column(t: &Theme, d: &DeskView, chs: &[(String, String, Vec<Value>)]) -> El {
    // W8: as wide as its channels need (the row around it scrolls sideways instead of clipping).
    let mut c = column(t, "desk-matrix", "Routing matrix (rows send to columns)", Some(96.0 + 46.0 * chs.len() as f32));
    let mut head = row().gap(2.0).child(label("", T_SMALL, t.text_faint).w(80.0));
    for (_, n, _) in chs {
        head = head.child(label(n.clone(), T_SMALL, t.text_dim).truncate().w(44.0));
    }
    c = c.child(head);
    for (from, fname, sends) in chs {
        let mut r = row().gap(2.0).center_y().child(label(fname.clone(), T_SMALL, t.text).truncate().w(80.0));
        for (to, tname, _) in chs {
            if to == from {
                r = r.child(label("", T_SMALL, t.text_faint).w(44.0));
                continue;
            }
            let send = sends.iter().find(|x| x["to"] == to.as_str());
            let cell = match send {
                Some(x) => {
                    let txt = format!("{:.0}", 20.0 * x["amount"].as_f64().unwrap_or(0.0).max(1e-6).log10());
                    let on = x["enabled"].as_bool().unwrap_or(true);
                    on_cmd(toggle(t, on, t.accent).key(format!("mx-{from}-{to}")).w(44.0).label(format!("{fname} to {tname}: send at {}, {}; press to remove it", db_text(x["amount"].as_f64().unwrap_or(0.0)), if on { "on" } else { "off" }))
                        .child(label(txt, T_NUM_SMALL, if on { t.on_accent } else { t.text_dim })), act("mixer.route_remove", json!({"channel": from, "to": to}), "Remove Send"))
                }
                None => on_cmd(toggle(t, false, t.accent).key(format!("mx-{from}-{to}")).w(44.0).label(format!("{fname} to {tname}: no send; press to add one")).child(label(".", T_SMALL, t.text_faint)),
                    act("mixer.send_to", json!({"channel": from, "to": to}), "Add Send")),
            };
            r = r.child(cell);
        }
        c = c.child(r);
    }
    if chs.is_empty() {
        c = c.child(note(t, d.failure("routing.matrix", &json!({})).map_or("Reading the engine's routing...".to_string(), |f| format!("The routing could not be read: {f}"))));
    }
    c
}

fn chips_for(t: &Theme, d: &DeskView, cmd: &str, arg: &str, current: Option<&str>, key: &str, what: &str, label_: &str) -> El {
    let mut r = row().w_full().flex_wrap().gap(3.0).key(format!("{key}-group")).role("radiogroup").label(what.to_string()).child(label(format!("{what}:"), T_SMALL, t.text_dim));
    for x in d.choices(cmd, arg) {
        r = r.child(chip(t, format!("{key}-{x}"), &x, format!("{what}: {x}"), current == Some(x.as_str()), act(cmd, json!({ arg: x }), label_)));
    }
    r
}

fn mixer_column(s: &App, t: &Theme, d: &DeskView, chs: &[(String, String, Vec<Value>)]) -> El {
    let mut c = column(t, "desk-mixer", "Mixer", None);
    let mode = d.get("mixer.solo_mode", &json!({})).and_then(|v| v["mode"].as_str());
    c = c.child(chips_for(t, d, "mixer.solo_mode", "mode", mode, "solo-mode", "Solo mode", "Solo Mode"));
    let pan = d.get("mixer.options", &json!({})).and_then(|v| v["pan_law"].as_str());
    c = c.child(chips_for(t, d, "mixer.options", "pan_law", pan, "pan-law", "Pan law", "Pan Law"));
    let lm = d.get("mixer.listen_mode", &json!({}));
    let listening: Vec<String> = lm.and_then(|v| v["listening"].as_array()).into_iter().flatten().filter_map(|x| x.as_str().map(String::from)).collect();
    c = c.child(chips_for(t, d, "mixer.listen_mode", "mode", lm.and_then(|v| v["mode"].as_str()), "listen-mode", "Listen bus", "Listen Mode"));
    let names: Vec<String> = listening.iter().map(|x| name_of(chs, x)).collect();
    let mut lr = row().gap(3.0).center_y().child(label(if names.is_empty() { "Nothing on the listen bus".to_string() } else { format!("Listening: {}", names.join(", ")) }, T_SMALL, t.text_dim).grow(1.0));
    if let Some((_, ch, name)) = selected_channel(s) {
        let on = listening.contains(&ch);
        lr = lr.child(chip(t, "listen-sel".into(), "Listen", format!("Listen to {name} {}", if on { "(on; press to take it off)" } else { "(off)" }), on, act("mixer.listen", json!({"channel": ch, "on": !on}), "Listen")));
    }
    c = c.child(lr.child(btn(t, "listen-clear".into(), "Clear", "Take every channel off the listen bus".into(), act("mixer.listen_mode", json!({"clear": true}), "Clear Listen"))))
        .child(btn(t, "desk-clear-clips".into(), "Clear clip lights", "Clear every channel's clip light and held peak (meter state, no undo step)".into(), Command::ClearClips));
    // The channel EQ of the selected channel.
    if let Some((_, ch, name)) = selected_channel(s) {
        c = c.child(section(t, &format!("EQ of {name}")));
        if let Some(eq) = d.get("mixer.channel_eq", &json!({"channel": ch})) {
            for (band, what, lo, hi, step) in [("low", "Low shelf (100 Hz), dB", -18.0, 18.0, 1.0), ("mid", "Mid bell, dB", -18.0, 18.0, 1.0), ("mid_freq", "Mid frequency, Hz", 100.0, 10000.0, 100.0), ("high", "High shelf (8 kHz), dB", -18.0, 18.0, 1.0)] {
                let v = eq[band].as_f64().unwrap_or(0.0);
                let nb = |dv: f64| { let n = v + dv; if (lo..=hi).contains(&n) { act("mixer.channel_eq", json!({"channel": ch, band: n}), "Channel EQ") } else { Command::Desk(DeskCmd::Say(format!("{what}: {n} is outside {lo}..{hi}; not sent"))) } };
                c = c.child(row().gap(3.0).center_y().child(label(what, T_SMALL, t.text_dim).w(130.0))
                    .child(btn(t, format!("eq-down-{band}"), "-", format!("{what} down"), nb(-step)))
                    .child(value(s, t, format!("eq:{ch}:{band}"), what, format!("{v:.0}"), format!("{v:.0}"), 54.0))
                    .child(btn(t, format!("eq-up-{band}"), "+", format!("{what} up"), nb(step))));
            }
        }
    }
    // Snapshots.
    c = c.child(section(t, "Snapshots"));
    for sn in d.get("mixer.snapshot_list", &json!({})).and_then(|v| v["snapshots"].as_array()).into_iter().flatten() {
        let n = sn["name"].as_str().unwrap_or("").to_string();
        c = c.child(row().gap(3.0).center_y().key(format!("snap-{n}")).role("group").label(format!("Snapshot {n}, {} channels", sn["channels"]))
            .child(label(n.clone(), T_SMALL, t.text).grow(1.0).truncate())
            .child(btn(t, format!("snap-recall-{n}"), "Recall", format!("Recall snapshot {n} (every part)"), act("mixer.snapshot_recall", json!({"name": n}), "Recall Snapshot")))
            .child(btn(t, format!("snap-levels-{n}"), "Levels", format!("Recall only the faders of snapshot {n}"), act("mixer.snapshot_recall", json!({"name": n, "parts": ["volume"]}), "Recall Snapshot Levels")))
            .child(btn(t, format!("snap-remove-{n}"), "x", format!("Remove snapshot {n}"), act("mixer.snapshot_remove", json!({"name": n}), "Remove Snapshot"))));
    }
    let count = d.get("mixer.snapshot_list", &json!({})).and_then(|v| v["count"].as_u64()).unwrap_or(0);
    c = c.child(btn(t, "snap-store".into(), "Store snapshot...", "Store the whole mixer as a named snapshot".into(), Command::Desk(DeskCmd::Edit(Some(("snap-store".into(), format!("Snapshot {}", count + 1)))))));
    if s.desk.editing.as_deref() == Some("snap-store") {
        c = c.child(value(s, t, "snap-store".into(), "Snapshot name", String::new(), String::new(), 200.0));
    }
    c
}

fn vca_column(s: &App, t: &Theme, d: &DeskView, chs: &[(String, String, Vec<Value>)]) -> El {
    let mut c = column(t, "desk-vca", "VCA groups", None);
    let sel = selected_channel(s);
    let groups = d.get("vca.list", &json!({})).and_then(|v| v["groups"].as_array()).cloned().unwrap_or_default();
    for g in &groups {
        let (id, n) = (g["id"].as_str().unwrap_or("").to_string(), g["name"].as_str().unwrap_or("").to_string());
        let (vol, muted, soloed) = (g["volume"].as_f64().unwrap_or(1.0), g["muted"].as_bool().unwrap_or(false), g["soloed"].as_bool().unwrap_or(false));
        let members: Vec<String> = g["members"].as_array().into_iter().flatten().filter_map(|m| m["channel"].as_str().map(String::from)).collect();
        let mut r = row().gap(3.0).center_y().key(format!("vca-{id}")).role("group").label(format!("VCA group {n}, fader {}, {}{}", db_text(vol), if muted { "muted" } else { "not muted" }, if soloed { ", soloed" } else { "" }))
            .child(value(s, t, format!("vca-name:{id}"), &format!("Name of group {n}"), n.clone(), n.clone(), 70.0))
            .child(btn(t, format!("vca-down-{id}"), "-", format!("Group {n} fader down 1 dB"), act("vca.set_gain", json!({"group": id, "gain": gain_step(vol, -1.0)}), "VCA Fader")))
            .child(value(s, t, format!("vca-gain:{id}"), &format!("Group {n} fader"), db_text(vol), format!("{:.1}", 20.0 * vol.max(1e-6).log10()), 60.0))
            .child(btn(t, format!("vca-up-{id}"), "+", format!("Group {n} fader up 1 dB"), act("vca.set_gain", json!({"group": id, "gain": gain_step(vol, 1.0).min(2.0)}), "VCA Fader")))
            .child(chip(t, format!("vca-mute-{id}"), "M", format!("Mute group {n}"), muted, act("vca.set_mute", json!({"group": id, "muted": !muted}), "VCA Mute")))
            .child(chip(t, format!("vca-solo-{id}"), "S", format!("Solo group {n}"), soloed, act("vca.set_solo", json!({"group": id, "soloed": !soloed}), "VCA Solo")))
            .child(btn(t, format!("vca-remove-{id}"), "x", format!("Delete group {n}"), act("vca.remove", json!({"group": id}), "Delete VCA Group")));
        c = c.child(r);
        r = row().gap(3.0).center_y().child(label(format!("Members: {}", if members.is_empty() { "none".into() } else { members.iter().map(|m| name_of(chs, m)).collect::<Vec<_>>().join(", ") }), T_SMALL, t.text_dim).grow(1.0).truncate());
        if let Some((_, ch, name)) = &sel {
            r = r.child(if members.contains(ch) {
                btn(t, format!("vca-unassign-{id}"), "Remove sel.", format!("Take {name} out of group {n}"), act("vca.unassign", json!({"group": id, "channel": ch}), "VCA Unassign"))
            } else {
                btn(t, format!("vca-assign-{id}"), "Add sel.", format!("Put {name} in group {n}"), act("vca.assign", json!({"group": id, "channel": ch}), "VCA Assign"))
            });
        }
        c = c.child(r);
    }
    c = c.child(btn(t, "vca-new".into(), "New group...", "Create a VCA group".into(), Command::Desk(DeskCmd::Edit(Some(("vca-new".into(), format!("Group {}", groups.len() + 1)))))));
    if s.desk.editing.as_deref() == Some("vca-new") {
        c = c.child(value(s, t, "vca-new".into(), "Group name", String::new(), String::new(), 200.0));
    }
    c
}
