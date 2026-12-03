//! W8: the Routing panel's "Console" view, the mixer channel menu's remaining Qt workflows for the
//! selected channel and the mixer as a whole: the strip settings (`mixer.set_strip`: trim, polarity,
//! mono, swap, solo safe, pan mode and meter mode from the engine's schema), the Console section
//! (`mixer.console_strip`: trim, three-band EQ, drive, glue), post-fader inserts
//! (`mixer.post_inserts`, effects added to `ch-<n>/post` from the engine's list), route many
//! (`mixer.send_many`: the channels ticked here sent or routed to the selected one), Unmute All and
//! Clear Solos (`mixer.set_many {all}`), the mixer's view options (`window.mixer_view`: strip width,
//! meter scale, falloff, peak hold, sections shown), the loudness meter (`meter.get_state`, armed by
//! `meter.arm`) and the peak watch (`meter.set_peak_watch`), the VCA groups' nesting, links, phase
//! lock and edit set (`vca.*`), and each device's hosting mode (`oop.set_mode`). Reads and acts are
//! the desk's (`zene_desk`: read while shown, acts sent and named, refusals in the engine's words).

use rune::{El, col, row};
use serde_json::{Value, json};

use crate::desk::DeskView;
use crate::desk_ui::{act, btn, chip, column, note, selected_channel};
use crate::state::*;
use crate::theme::*;
use crate::ui::label;

/// The reads the Console view needs while shown.
pub fn wants(s: &App) -> Vec<(String, Value)> {
    let mut w: Vec<(String, Value)> = ["window.mixer_view", "meter.get_state", "oop.get_state", "vca.list", "routing.matrix"].iter().map(|c| (c.to_string(), json!({}))).collect();
    if let Some((_, ch, _)) = selected_channel(s) {
        for c in ["mixer.strip_get", "mixer.console_strip", "mixer.post_inserts"] {
            w.push((c.into(), json!({"channel": ch})));
        }
    }
    w.extend(crate::w15_more::wants(s, selected_channel(s).as_ref().map(|x| x.1.as_str())));
    w
}

fn num(v: &Value, k: &str) -> f64 {
    v[k].as_f64().unwrap_or(0.0)
}

fn flag(t: &Theme, key: String, text: &str, on: bool, cmd: &str, args: Value, lbl: &str) -> El {
    chip(t, key, text, format!("{text}: {}", if on { "on" } else { "off" }), on, act(cmd, args, lbl))
}

/// A setting stepped by `by` (shown with its unit), sent as an absolute value.
fn step(t: &Theme, key: &str, name: &str, v: f64, by: f64, unit: &str, cmd: &str, base: &Value, field: &str) -> El {
    let with = |x: f64| {
        let mut a = base.clone();
        a[field] = json!((x * 100.0).round() / 100.0);
        a
    };
    row().gap(3.0).center_y().child(label(format!("{name} {v:.1}{unit}"), T_SMALL, t.text).w(120.0))
        .child(btn(t, format!("{key}-down"), "-", format!("{name} down {by}{unit}"), act(cmd, with(v - by), name)))
        .child(btn(t, format!("{key}-up"), "+", format!("{name} up {by}{unit}"), act(cmd, with(v + by), name)))
}

fn strip_col(t: &Theme, d: &DeskView, ch: &str, name: &str) -> El {
    let mut c = column(t, "mx-strip", &format!("Strip settings: {name}"), Some(260.0));
    let a = json!({"channel": ch});
    let Some(st) = d.get("mixer.strip_get", &a).cloned() else { return c.child(note(t, "Reading the channel's settings...")) };
    let b = |k: &str| st[k].as_bool().unwrap_or(false);
    c = c.child(step(t, "mx-trim", "Trim", num(&st, "trim_db"), 1.0, " dB", "mixer.set_strip", &a, "trim_db"))
        .child(step(t, "mx-width", "Width", num(&st, "width"), 0.1, "", "mixer.set_strip", &a, "width"));
    let mut flags = row().gap(3.0).flex_wrap();
    for (k, text) in [("polarity_left", "Polarity L"), ("polarity_right", "Polarity R"), ("mono", "Mono"), ("swap", "Swap L/R"), ("input_mono", "Mono input"), ("solo_safe", "Solo safe")] {
        let mut x = a.clone();
        x[k] = json!(!b(k));
        flags = flags.child(flag(t, format!("mx-{k}"), text, b(k), "mixer.set_strip", x, text));
    }
    c = c.child(flags);
    for (arg, what) in [("meter_mode", "Meter"), ("pan_mode", "Pan mode")] {
        let mut r = row().gap(3.0).flex_wrap().role("radiogroup").label(what).child(label(format!("{what}:"), T_SMALL, t.text_dim));
        for x in d.choices("mixer.set_strip", arg) {
            let mut args = a.clone();
            args[arg] = json!(x);
            r = r.child(chip(t, format!("mx-{arg}-{x}"), &x, format!("{what}: {x}"), st[arg] == x.as_str(), act("mixer.set_strip", args, what)));
        }
        c = c.child(r);
    }
    // The Console section.
    if let Some(cs) = d.get("mixer.console_strip", &a).cloned() {
        c = c.child(label("Console section", T_STRONG, t.text))
            .child(step(t, "mx-c-low", "EQ low", num(&cs, "eq_low_db"), 1.0, " dB", "mixer.console_strip", &a, "eq_low_db"))
            .child(step(t, "mx-c-mid", "EQ mid", num(&cs, "eq_mid_db"), 1.0, " dB", "mixer.console_strip", &a, "eq_mid_db"))
            .child(step(t, "mx-c-high", "EQ high", num(&cs, "eq_high_db"), 1.0, " dB", "mixer.console_strip", &a, "eq_high_db"))
            .child(step(t, "mx-c-drive", "Drive", num(&cs, "drive"), 10.0, " %", "mixer.console_strip", &a, "drive"));
        let mut g = a.clone();
        g["glue"] = json!(cs["glue"] != true);
        c = c.child(flag(t, "mx-c-glue".into(), "Glue compressor", cs["glue"] == true, "mixer.console_strip", g, "Glue"));
    }
    // Post-fader inserts.
    if let Some(pi) = d.get("mixer.post_inserts", &a).cloned() {
        let target = pi["target"].as_str().unwrap_or("").to_string();
        c = c.child(label("Post-fader inserts", T_STRONG, t.text));
        for dv in pi["devices"].as_array().into_iter().flatten() {
            let id = dv["id"].as_str().or(dv["plugin"].as_str()).unwrap_or("").to_string();
            c = c.child(row().gap(3.0).center_y().role("listitem").label(format!("Post-fader insert {}", dv["name"].as_str().unwrap_or(&id)))
                .child(label(dv["name"].as_str().unwrap_or(&id).to_string(), T_SMALL, t.text).grow(1.0))
                .child(btn(t, format!("mx-post-rm-{id}"), "Remove", format!("Remove post-fader insert {id}"), act("plugin.unload", json!({"target": target, "plugin": id}), "Remove Post-Fader Insert"))));
        }
        c = c.child(crate::ui::on_do(crate::ui::button(t).key("mx-post-add").label("Add a post-fader insert (the effect list)").child(label("Add post-fader insert", T_SMALL, t.text)), move |s| {
            s.fx_picker = Some(target.clone());
            s.show_inspector = true;
            s.status = "Pick an effect in the inspector's effect list: it goes after this channel's fader".into();
        }));
    }
    c
}

fn mixer_col(s: &App, t: &Theme, d: &DeskView, ch: Option<&str>) -> El {
    let mut c = column(t, "mx-console", "Mixer", Some(300.0))
        .child(row().gap(3.0).child(btn(t, "mx-unmute-all".into(), "Unmute all", "Unmute every channel".into(), act("mixer.set_many", json!({"all": true, "muted": false}), "Unmute All")))
            .child(btn(t, "mx-clear-solos".into(), "Clear solos", "Clear every channel's solo".into(), act("mixer.set_many", json!({"all": true, "soloed": false}), "Clear Solos"))));
    // Route many: the ticked channels to the selected one.
    // Every channel but the master (the matrix's first, index 0).
    let chans: Vec<(String, String)> = d.get("routing.matrix", &json!({})).and_then(|m| m["channels"].as_array().cloned()).unwrap_or_default().iter().filter(|x| x["index"].as_i64() != Some(0)).map(|x| (x["channel"].as_str().unwrap_or("").to_string(), x["name"].as_str().unwrap_or("").to_string())).collect();
    if let Some(to) = ch {
        let picked: Vec<String> = s.desk.choice("route-many").map(|x| x.split(',').filter(|y| !y.is_empty()).map(String::from).collect()).unwrap_or_default();
        let mut r = row().gap(3.0).flex_wrap().label("Channels to send");
        for (id, n) in chans.iter().filter(|x| x.0 != to) {
            let on = picked.contains(id);
            let next: Vec<String> = if on { picked.iter().filter(|x| *x != id).cloned().collect() } else { picked.iter().cloned().chain([id.clone()]).collect() };
            r = r.child(chip(t, format!("mx-many-{id}"), n, format!("Include {n} in route many"), on, crate::command::Command::Desk(crate::desk::DeskCmd::Choose { slot: "route-many".into(), value: next.join(",") })));
        }
        c = c.child(label("Route many to the selected channel", T_STRONG, t.text)).child(r)
            .child(row().gap(3.0).child(btn(t, "mx-many-send".into(), "Send", "Send the ticked channels to the selected one (aux sends at 0 dB)".into(), act("mixer.send_many", json!({"channels": picked, "to": to, "amount": 1.0}), "Send Many")))
                .child(btn(t, "mx-many-route".into(), "Route", "Route the ticked channels' outputs to the selected one".into(), act("mixer.send_many", json!({"channels": picked, "to": to, "route": true}), "Route Many"))));
    }
    // View options.
    if let Some(mv) = d.get("window.mixer_view", &json!({})).cloned() {
        c = c.child(label("View options", T_STRONG, t.text));
        // W15: every choice of the Qt Mixer View menu (Show Channels, Meter and View were missing).
        for (arg, what) in [("view", "View"), ("density", "Density"), ("strip_width", "Strip width"), ("filter", "Show channels"), ("meter_mode", "Meter"), ("meter_scale", "Meter scale"), ("meter_falloff", "Meter falloff"), ("peak_hold", "Peak hold")] {
            let mut r = row().gap(3.0).flex_wrap().role("radiogroup").label(what).child(label(format!("{what}:"), T_SMALL, t.text_dim));
            for x in d.choices("window.mixer_view", arg) {
                r = r.child(chip(t, format!("mx-view-{arg}-{x}"), &x, format!("{what}: {x}"), mv[arg] == x.as_str(), act("window.mixer_view", json!({ arg: x }), what)));
            }
            c = c.child(r);
            if arg == "meter_mode" && mv[arg] == "peak" {
                c = c.child(note(t, "Peak: the engine reports no post-fader peak, so the bars show its RMS reading raised by 3 dB (exact for a sine only)").key("mx-view-peak-note".to_string()));
            }
        }
        let mut shows = row().gap(3.0).flex_wrap();
        for (k, text) in [("show_sends", "Sends"), ("show_inserts", "Inserts"), ("show_pan", "Pan"), ("show_console", "Console"), ("show_meter_info", "Meter info"), ("show_number", "Numbers"), ("show_macros", "Macro knobs"), ("follow_selection", "Follow arranger selection")] {
            shows = shows.child(flag(t, format!("mx-view-{k}"), text, mv[k] == true, "window.mixer_view", json!({ k: mv[k] != true }), text));
        }
        c = c.child(shows);
        // W15: the manual set the "selected" filter shows (the Qt strip's toggle), for the selected channel.
        if let Some(to) = ch {
            let inside = mv["selected_channels"].as_array().is_some_and(|a| a.iter().any(|x| x == to));
            c = c.child(flag(t, "mx-view-selected".into(), "In the selected set", inside, "window.mixer_view", json!({"selected_channels": crate::mixer_opts::toggled(&mv, to)}), "Selected Channels"));
        }
    }
    // Loudness and peak watch.
    if let Some(m) = d.get("meter.get_state", &json!({})).cloned() {
        let l = &m["live"];
        let f = |k: &str| l[k].as_f64().map_or("-".to_string(), |x| format!("{x:.1}"));
        c = c.child(label("Loudness (master)", T_STRONG, t.text))
            .child(note(t, format!("{}: integrated {} LUFS, short-term {}, momentary {}, true peak {} dBTP", if m["armed"] == true { "armed" } else { "not armed" }, f("integrated_lufs"), f("short_term_lufs"), f("momentary_lufs"), f("true_peak_dbtp"))))
            .child(row().gap(3.0).child(flag(t, "mx-loud-arm".into(), "Loudness meter", m["armed"] == true, "meter.arm", json!({"enabled": m["armed"] != true}), "Loudness Meter"))
                .child(btn(t, "mx-peak-watch".into(), "Peak watch on", "Speak when the master's peak rises over -6 dBFS".into(), act("meter.set_peak_watch", json!({"enabled": true}), "Peak Watch")))
                .child(btn(t, "mx-peak-watch-off".into(), "off", "Peak watch off".into(), act("meter.set_peak_watch", json!({"enabled": false}), "Peak Watch"))));
    }
    c
}

fn vca_col(t: &Theme, d: &DeskView, track: Option<String>) -> El {
    let mut c = column(t, "mx-vca", "VCA nesting, links, edit sets", Some(300.0));
    let groups = d.get("vca.list", &json!({})).and_then(|v| v["groups"].as_array().cloned()).unwrap_or_default();
    if groups.is_empty() {
        return c.child(note(t, "No VCA groups (the VCA groups view makes one)"));
    }
    let ids: Vec<String> = groups.iter().filter_map(|g| g["id"].as_str().map(String::from)).collect();
    for g in &groups {
        let id = g["id"].as_str().unwrap_or("").to_string();
        let parent = g["parent"].as_str().unwrap_or("").to_string();
        // The engine reports neither a group's parent nor its links (W8 gap, repro_vca_readback.py):
        // they are set from here, and shown only when the engine reports them.
        let nesting = if g.get("parent").is_none() { " (nesting not reported by the engine)".to_string() } else if parent.is_empty() { String::new() } else { format!(" inside {parent}") };
        let mut r = col().gap(2.0).role("group").label(format!("VCA group {}", g["name"].as_str().unwrap_or("")))
            .child(label(format!("{} ({id}){nesting}", g["name"].as_str().unwrap_or("")), T_SMALL, t.text));
        let mut nest = row().gap(3.0).flex_wrap().child(btn(t, format!("vca-top-{id}"), "Top level", format!("Take {id} out of its parent"), act("vca.set_parent", json!({"group": id, "parent": ""}), "VCA Nesting")));
        for p in ids.iter().filter(|p| **p != id) {
            nest = nest.child(btn(t, format!("vca-into-{id}-{p}"), &format!("into {p}"), format!("Put {id} inside {p}"), act("vca.set_parent", json!({"group": id, "parent": p}), "VCA Nesting")));
        }
        let links = &g["links"];
        let mut lk = row().gap(3.0).flex_wrap();
        for k in ["gain", "mute", "solo", "suspended"] {
            match links[k].as_bool() {
                Some(on) => lk = lk.child(flag(t, format!("vca-link-{id}-{k}"), &format!("link {k}"), on, "vca.set_links", json!({"group": id, k: !on}), "VCA Links")),
                None => {
                    lk = lk.child(btn(t, format!("vca-link-{id}-{k}"), &format!("{k} on"), format!("Link {k} on for {id} (the engine reports no link state)"), act("vca.set_links", json!({"group": id, k: true}), "VCA Links")))
                        .child(btn(t, format!("vca-unlink-{id}-{k}"), "off", format!("Link {k} off for {id}"), act("vca.set_links", json!({"group": id, k: false}), "VCA Links")));
                }
            }
        }
        lk = lk.child(flag(t, format!("vca-lock-{id}"), "phase lock", g["phase_locked"] == true, "vca.set_phase_lock", json!({"group": id, "locked": g["phase_locked"] != true}), "VCA Phase Lock"));
        r = r.child(nest).child(lk);
        if let Some(tr) = &track {
            let member = g["tracks"].as_array().is_some_and(|a| a.iter().any(|x| x == tr.as_str()));
            r = r.child(flag(t, format!("vca-edit-{id}"), "selected track in the edit set", member, if member { "vca.track_remove" } else { "vca.track_add" }, json!({"group": id, "track": tr}), "VCA Edit Set"));
        }
        c = c.child(r);
    }
    c
}

fn hosting_col(t: &Theme, d: &DeskView) -> El {
    let mut c = column(t, "mx-hosting", "Device hosting", Some(260.0));
    for ch in d.get("oop.get_state", &json!({})).and_then(|v| v["chains"].as_array().cloned()).unwrap_or_default() {
        let target = ch["id"].as_str().unwrap_or("").to_string();
        // W9: the instrument too (the one device of this build that can choose: ZynAddSubFX).
        let inst = ch["instrument"].is_object().then(|| ch["instrument"].clone());
        for dv in ch["devices"].as_array().into_iter().flatten().chain(inst.iter()) {
            let p = dv["device"].as_str().or(dv["id"].as_str()).unwrap_or("").to_string();
            c = c.child(crate::devices_w9::hosting_row(t, "oop", &target, &p, dv));
        }
    }
    c
}

/// The Console view of the Routing panel.
pub fn view(s: &App, t: &Theme, d: &DeskView) -> El {
    let sel = selected_channel(s);
    let track = s.focus_track().and_then(|id| s.engine.arrange().map(|_| format!("trk-{id}")));
    let mut r = row().grow(1.0).min_w(0.0).h_full().gap(1.0).scroll_x();
    r = match &sel {
        Some((_, ch, name)) => r.child(strip_col(t, d, ch, name)),
        None => r.child(col().w(220.0).padding(8.0).fill(t.panel).child(note(t, "Select a strip or a track with a channel of its own: its strip settings show here"))),
    };
    r.child(mixer_col(s, t, d, sel.as_ref().map(|x| x.1.as_str()))).child(crate::w15_more::tools_col(s, t, d, sel.as_ref().map(|x| x.1.as_str()))).child(vca_col(t, d, track)).child(hosting_col(t, d))
}
