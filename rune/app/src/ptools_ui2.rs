//! The Tools panel's drawn views (wave 3, W11): the loudness meter and auto-mastering, the masking
//! report, and a channel's hardware I/O with the surround panner pad and the downmix options.
//! Every value is the engine's answer as last read (`ptools_ui::read`); a reading the engine reports
//! as null is shown as "no measurement", never as a number.

use rune::{Cursor, Drag, El, Key, Phase, Tx, col, el, row};
use serde_json::{Value, json};

use crate::desk_ui::{btn, chip, column, note};
use crate::proj_ui::{field, path_field};
use crate::ptools::*;
use crate::ptools_ui::{pt, read};
use crate::state::*;
use crate::theme::*;
use crate::ui::label;

/// The meter's scale: -60 .. 0 LUFS (or dBTP).
const LO: f64 = -60.0;
const BAR_W: f32 = 260.0;
const PAD: f32 = 150.0;

/// A reading as words: "-14.2 LUFS", or "no measurement" for the engine's null.
pub fn reading(v: &Value, unit: &str) -> String {
    v.as_f64().map_or("no measurement".into(), |x| format!("{x:.1} {unit}"))
}

/// One drawn meter bar: the reading's share of the scale filled, the target marked.
fn bar(t: &Theme, key: &str, name: &str, v: &Value, unit: &str, target: Option<f64>) -> El {
    let words = reading(v, unit);
    let frac = v.as_f64().map_or(0.0, |x| ((x - LO) / -LO).clamp(0.0, 1.0)) as f32;
    let mut track = el().key(key.to_string()).size(BAR_W, 12.0).radius(3.0).fill(t.bg).border(1.0, t.line).role("meter").label(format!("{name}: {words}")).a11y_value(words.clone())
        .child(el().absolute(0.0, 0.0).size(BAR_W * frac, 12.0).radius(3.0).fill(if frac > 0.95 { t.mute } else { t.meter }).inert());
    if let Some(tg) = target {
        let x = (((tg - LO) / -LO).clamp(0.0, 1.0) as f32) * BAR_W;
        track = track.child(el().absolute(x - 1.0, -2.0).size(2.0, 16.0).fill(t.accent).inert());
    }
    row().gap(6.0).center_y().child(label(name, T_SMALL, t.text_dim).w(96.0)).child(track).child(label(words, T_NUM_SMALL, t.text).w(110.0))
}

pub fn loudness_view(s: &App, t: &Theme) -> El {
    let mut m = column(t, "pt-loudness", "Loudness meter (master)", Some(500.0));
    match read(s, "meter.get_state", &json!({})) {
        Err(e) => m = m.child(note(t, e)),
        Ok(v) => {
            let armed = v["armed"] == true;
            let live = &v["live"];
            let target = v["target"]["integrated_lufs"].as_f64();
            m = m.child(row().gap(4.0).center_y()
                .child(chip(t, "pt-arm-on".into(), "Armed", "Arm the loudness tap: starts a new measurement".into(), armed, pt(PtCmd::Arm(true))))
                .child(chip(t, "pt-arm-off".into(), "Off", "Disarm the tap (the last reading stays)".into(), !armed, pt(PtCmd::Arm(false)))))
                .child(bar(t, "pt-bar-m", "Momentary", &live["momentary_lufs"], "LUFS", target))
                .child(bar(t, "pt-bar-s", "Short-term", &live["short_term_lufs"], "LUFS", target))
                .child(bar(t, "pt-bar-i", "Integrated", &live["integrated_lufs"], "LUFS", target))
                .child(bar(t, "pt-bar-tp", "True peak", &live["true_peak_dbtp"], "dBTP", v["target"]["true_peak_ceiling_dbtp"].as_f64()))
                .child(note(t, format!("Loudest short-term {}; target {} LUFS-I (EBU R 128), streaming {} LUFS; {} periods measured. The tap is passive: it never changes a sample.",
                    reading(&live["short_term_max_lufs"], "LUFS"), target.map_or("?".into(), |x| x.to_string()), v["target"]["streaming_reference_lufs"], live["blocks_fed"].as_i64().unwrap_or(0))));
        }
    }
    let rf = read(s, "meter.set_reference", &json!({})).ok().and_then(|v| v["reference_dbfs"].as_f64());
    m = m.child(row().gap(4.0).center_y().child(label(format!("Reference: {} dBFS", rf.map_or("?".into(), |x| x.to_string())), T_SMALL, t.text_dim))
        .child(field(s, t, "pt.reference", "Reference level (dBFS)", "-30 .. 0", 90.0))
        .child(btn(t, "pt-reference".into(), "Set", "Set the studio's calibration reference (one undo step)".into(), pt(PtCmd::Reference))));
    m = m.child(path_field(s, t, "pt.measure", "File to measure", 230.0))
        .child(btn(t, "pt-measure".into(), "Measure File", "Measure a rendered file's loudness and true peak (reads it, writes nothing)".into(), pt(PtCmd::Measure(None))));
    row().h_full().gap(1.0).child(m).child(mastering(s, t))
}

fn mastering(s: &App, t: &Theme) -> El {
    let mut c = column(t, "pt-master", "Auto-Master", Some(430.0));
    let cat = s.engine.surface().and_then(|v| v.catalog());
    for (arg, title, cur, mk) in [("genre", "Genre", &s.ptools.genre, PtCmd::Genre as fn(String) -> PtCmd), ("delivery_target", "Delivery target", &s.ptools.target, PtCmd::Target)] {
        let mut r = row().role("radiogroup").label(title.to_string()).w_full().flex_wrap().gap(3.0).center_y().child(label(format!("{title}:"), T_SMALL, t.text_dim))
            .child(chip(t, format!("pt-{arg}-none"), "none", format!("{title}: none"), cur.is_none(), pt(mk(String::new()))));
        for v in crate::proj::choices(cat, "mastering.run", arg) {
            r = r.child(chip(t, format!("pt-{arg}-{v}"), &v, format!("{title}: {v}"), cur.as_deref() == Some(v.as_str()), pt(mk(v.clone()))));
        }
        c = c.child(r);
    }
    c = c.child(crate::proj_ui::path_field(s, t, "pt.master_dir", "Folder for the candidates", 230.0))
        .child(btn(t, "pt-master-run".into(), "Auto-Master", "Render the mix once and master every candidate into the folder (a background job)".into(), pt(PtCmd::Master)));
    match read(s, "mastering.get_state", &json!({})) {
        Err(e) => c = c.child(note(t, e)),
        Ok(v) => {
            let state = v["state"].as_str().unwrap_or("?");
            let words = match state {
                "running" => "Mastering: running in the engine (a background job; nothing waits for it)".to_string(),
                "failed" => format!("Mastering failed: {}", v["error"].as_str().unwrap_or("")),
                "completed" => format!("Mastering completed: {} candidate(s); the choice is yours (the engine names no best one)", v["candidates"].as_array().map_or(0, |a| a.len())),
                _ => "No mastering run in this session yet".into(),
            };
            c = c.child(label(words.clone(), T_SMALL, t.text).wrap().key("pt-master-state").role("status").label(words));
            for (i, k) in v["candidates"].as_array().cloned().unwrap_or_default().iter().enumerate() {
                let m = &k["metrics"];
                let pass = k["loudness_pass"] == true && k["true_peak_pass"] == true;
                let text = format!("{}: {} LUFS-I, {} dBTP, {}", k["name"].as_str().unwrap_or(""), m["lufs_i"].as_f64().map_or("?".into(), |x| format!("{x:.1}")), m["true_peak_dbtp"].as_f64().map_or("?".into(), |x| format!("{x:.1}")), if pass { "passes its target" } else { "misses its target" });
                let file = k["file"].as_str().unwrap_or("").to_string();
                c = c.child(row().gap(4.0).center_y().w_full().child(label(text.clone(), T_SMALL, t.text_dim).grow(1.0).min_w(0.0).truncate().key(format!("pt-cand-{i}")).label(text))
                    .child(btn(t, format!("pt-cand-measure-{i}"), "Measure", format!("Measure {file}"), pt(PtCmd::Measure(Some(file))))));
            }
        }
    }
    c.child(btn(t, "pt-release".into(), "Mastering Release...", "The release sequence: songs in order, each with its processing, fades and gap".into(), pt(PtCmd::List("release"))))
}

/// The channels as the engine's routing matrix lists them: (id, name).
fn channels(s: &App) -> Vec<(String, String)> {
    read(s, "routing.matrix", &json!({})).ok().and_then(|v| v["channels"].as_array().cloned()).unwrap_or_default().iter()
        .map(|c| (c["channel"].as_str().unwrap_or("").to_string(), c["name"].as_str().unwrap_or("").to_string())).collect()
}

pub fn masking_view(s: &App, t: &Theme) -> El {
    let mut c = column(t, "pt-mask-ch", "Channels", Some(330.0));
    for (id, name) in channels(s) {
        let on = s.ptools.ticked.contains(&id);
        let mut r = row().gap(3.0).center_y().w_full().child(chip(t, format!("pt-tick-{id}"), &name, format!("Compare {name}"), on, pt(PtCmd::Tick(id.clone()))).role("checkbox").checked(on));
        if on {
            for p in ["front", "middle", "back"] {
                r = r.child(chip(t, format!("pt-prio-{id}-{p}"), p, format!("Priority of {name}: {p}"), s.ptools.priority_of(&id) == p, pt(PtCmd::Priority(id.clone(), p.into()))));
            }
        }
        c = c.child(r);
    }
    c = c.child(row().gap(4.0).center_y().child(field(s, t, "pt.threshold", "Threshold (dB)", "12 (3 .. 40)", 90.0))
        .child(btn(t, "pt-report".into(), "Report", "Compare the ticked channels' audio; changes no EQ".into(), pt(PtCmd::Report))));
    let mut r = column(t, "pt-clashes", "Clashes", Some(440.0));
    match s.clashes() {
        None if s.ptools.report.is_some() => r = r.child(note(t, "Reporting ...")),
        None => r = r.child(note(t, "Tick two or more channels and press Report.")),
        Some(v) if v.is_empty() => r = r.child(note(t, "No clashes between these channels.")),
        Some(v) => {
            let name = |id: &Value| channels(s).into_iter().find(|c| Some(c.0.as_str()) == id.as_str()).map_or(id.as_str().unwrap_or("").to_string(), |c| c.1);
            for (i, k) in v.iter().enumerate() {
                // The clash in the row; the engine's reason under it (wrapped: it is a sentence).
                let head = format!("{} / {}: {:.0}-{:.0} Hz, {} dB on {}", name(&k["a"]), name(&k["b"]), k["low_hz"].as_f64().unwrap_or(0.0), k["high_hz"].as_f64().unwrap_or(0.0), k["cut_db"], name(&k["target"]));
                let why = k["reason"].as_str().unwrap_or("");
                r = r.child(chip(t, format!("pt-clash-{i}"), &head, format!("{head} ({why})"), s.ptools.clash == Some(i), pt(PtCmd::Clash(i))).role("option").w_full());
                if !why.is_empty() {
                    r = r.child(note(t, why).key(format!("pt-clash-why-{i}")));
                }
            }
            r = r.child(btn(t, "pt-apply".into(), "Apply", "Write the selected clash's proposed cut to the target channel's strip EQ (one undo step)".into(), pt(PtCmd::Apply)));
        }
    }
    row().h_full().gap(1.0).child(c).child(r)
}

/// The pad's drag: shown where it goes, sent once at the release.
fn pad_drag(s: &mut App, d: &mut Drag, _tx: &mut Tx) {
    let to = |x: f32, y: f32| (((x / PAD) * 2.0 - 1.0).clamp(-1.0, 1.0) as f64, (1.0 - (y / PAD) * 2.0).clamp(-1.0, 1.0) as f64);
    match d.phase {
        Phase::Down | Phase::Move => s.ptools.pad = Some(to(d.x, d.y)),
        Phase::Up => {
            if let Some((x, y)) = s.ptools.pad.filter(|_| !d.cancelled()) {
                s.run(pt(PtCmd::Pan(x, y)));
            }
            s.ptools.pad = None;
        }
    }
}

fn pad(s: &App, t: &Theme, pan: &Value) -> El {
    let (x, y) = s.ptools.pad.unwrap_or((pan["x"].as_f64().unwrap_or(0.0), pan["y"].as_f64().unwrap_or(0.0)));
    let on = pan["enabled"] == true;
    let words = format!("Surround position: left-right {x:.2}, back-front {y:.2}{} (arrow keys move it)", if on { "" } else { ", panner off" });
    let (px, py) = (((x + 1.0) / 2.0) as f32 * PAD, ((1.0 - y) / 2.0) as f32 * PAD);
    el().key("pt-pad").size(PAD, PAD).radius(4.0).fill(t.bg).border(1.0, t.line).role("slider").label(words.clone()).a11y_value(format!("{x:.2}, {y:.2}")).focusable(true).focus_ring(2.0, -2.0, t.accent).cursor(Cursor::Crosshair)
        .child(el().absolute(PAD / 2.0, 0.0).size(1.0, PAD).fill(t.line).inert())
        .child(el().absolute(0.0, PAD / 2.0).size(PAD, 1.0).fill(t.line).inert())
        .child(el().absolute(px - 5.0, py - 5.0).size(10.0, 10.0).radius(5.0).fill(if on { t.accent } else { t.text_faint }).inert())
        .on_key(move |s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| {
            let step = if ev.mods.shift { 0.25 } else { 0.1 };
            let (dx, dy) = match ev.key { Key::Left => (-step, 0.0), Key::Right => (step, 0.0), Key::Up => (0.0, step), Key::Down => (0.0, -step), _ => return false };
            s.run(pt(PtCmd::Pan((x + dx).clamp(-1.0, 1.0), (y + dy).clamp(-1.0, 1.0))));
            true
        })
        .on_drag(pad_drag)
}

pub fn hardware_view(s: &App, t: &Theme) -> El {
    let mut pick = column(t, "pt-hw-ch", "Channel", Some(150.0));
    for (id, name) in channels(s) {
        pick = pick.child(chip(t, format!("pt-ch-{id}"), &name, format!("Show {name}'s hardware and surround"), s.ptools.channel.as_deref() == Some(id.as_str()), pt(PtCmd::Channel(id.clone()))));
    }
    let Some(ch) = s.ptools.channel.clone() else {
        return row().h_full().gap(1.0).child(pick).child(column(t, "pt-hw", "Hardware I/O", Some(380.0)).child(note(t, "Pick a mixer channel.")));
    };
    row().h_full().gap(1.0).child(pick).child(hardware(s, t, &ch)).child(surround(s, t, &ch))
}

fn hardware(s: &App, t: &Theme, ch: &str) -> El {
    let mut c = column(t, "pt-hw", "Hardware I/O", Some(380.0));
    let Ok(v) = read(s, "mixer.hardware_get", &json!({"channel": ch})).map(|v| v["channels"][0].clone()) else { return c.child(note(t, read(s, "mixer.hardware_get", &json!({"channel": ch})).err().unwrap_or_default())) };
    let out = &v["output"];
    let cur = if out["default"] == true { "default".to_string() } else { out["channels"].as_str().unwrap_or("").to_string() };
    let mut o = row().role("radiogroup").label("Output").w_full().flex_wrap().gap(3.0).center_y().child(label("Output:", T_SMALL, t.text_dim));
    let mut outs = vec![("default".to_string(), "Default".to_string()), ("none".to_string(), "None".to_string())];
    for b in read(s, "audio.io_list", &json!({})).ok().and_then(|x| x["outputs"]["buses"].as_array().cloned()).unwrap_or_default() {
        let pair = b["channels"].as_str().unwrap_or("").to_string();
        outs.push((pair.clone(), format!("{} ({pair}){}", b["name"].as_str().unwrap_or(""), if b["available"] == false { " - not open" } else { "" })));
    }
    for (val, text) in outs {
        o = o.child(chip(t, format!("pt-out-{val}"), &text, format!("Hardware output: {text}"), cur == val, pt(PtCmd::Output(val.clone()))));
    }
    c = c.child(o).child(note(t, format!("Status: {} ({})", out["status"].as_str().unwrap_or("?"), out["label"].as_str().unwrap_or(""))));
    let ins = &v["insert"];
    let on = ins["enabled"] == true;
    c = c.child(row().gap(4.0).center_y().child(label("Insert:", T_SMALL, t.text_dim))
        .child(chip(t, "pt-ins-on".into(), "On", "Hardware insert on".into(), on, pt(PtCmd::Insert(Some(true)))))
        .child(chip(t, "pt-ins-off".into(), "Off", "Hardware insert off".into(), !on, pt(PtCmd::Insert(Some(false))))))
        .child(note(t, format!("Send {} ({}), return {} ({}), mix {}, latency {} frames, ping {}{}", ins["send"]["channels"].as_str().unwrap_or("?"), ins["send"]["status"].as_str().unwrap_or("?"),
            ins["return"]["channels"].as_str().unwrap_or("?"), ins["return"]["status"].as_str().unwrap_or("?"), ins["mix"], ins["latency"], ins["ping"].as_str().unwrap_or("?"),
            ins["measured"].as_i64().filter(|m| *m >= 0).map_or(String::new(), |m| format!(", measured {m}")))))
        .child(row().gap(3.0).flex_wrap().child(field(s, t, "pt.send", "Insert send", "3/4", 60.0)).child(field(s, t, "pt.return", "Insert return", "3/4", 60.0))
            .child(field(s, t, "pt.mix", "Insert mix", "0..1", 50.0)).child(field(s, t, "pt.latency", "Latency (frames)", "frames", 70.0))
            .child(btn(t, "pt-ins-apply".into(), "Apply", "Send the insert's send, return, mix and latency (one undo step)".into(), pt(PtCmd::Insert(None)))))
        .child(btn(t, "pt-ping".into(), "Measure Insert Latency", if on { "Send one click out of the send and time its return".to_string() } else { "The insert must be on to measure it".into() }, pt(PtCmd::Ping)));
    for (i, e) in ENTRIES.iter().enumerate().filter(|(_, e)| matches!(e.cmd, "render.realtime" | "mixer.cue_master" | "audio.io_setup")) {
        c = c.child(btn(t, format!("pt-hw-entry-{i}"), e.label, e.help.to_string(), pt(PtCmd::Entry(i))));
    }
    c
}

fn surround(s: &App, t: &Theme, ch: &str) -> El {
    let mut c = column(t, "pt-surround", "Surround", Some(360.0));
    let Ok(v) = read(s, "mixer.surround_get", &json!({"channel": ch})) else { return c.child(note(t, read(s, "mixer.surround_get", &json!({"channel": ch})).err().unwrap_or_default())) };
    let me = &v["channels"][0];
    let fmt = me["format"].as_str().unwrap_or("stereo").to_string();
    let mut f = row().role("radiogroup").label("Speaker format").w_full().flex_wrap().gap(3.0).center_y().child(label("Format:", T_SMALL, t.text_dim));
    let all: Vec<String> = crate::proj::choices(s.engine.surface().and_then(|x| x.catalog()), "mixer.channel_format", "format");
    // The named layouts and the first discrete ones on chips; the wider discrete layouts are typed (pt.format).
    for name in all.iter().filter(|n| !n.starts_with("discrete-") || n[9..].parse::<u32>().is_ok_and(|k| k <= 8)) {
        f = f.child(chip(t, format!("pt-fmt-{name}"), name, format!("Speaker format {name}"), fmt == *name, pt(PtCmd::Format(name.clone()))));
    }
    c = c.child(f).child(note(t, format!("{} channel(s): {}", me["channels"], me["channel_roles"].as_array().map(|r| r.iter().filter_map(|x| x.as_str()).collect::<Vec<_>>().join(" ")).unwrap_or_default())));
    let pan = &me["pan"];
    let into = me["surround_sends"].as_array().map_or(0, |a| a.len());
    c = c.child(row().gap(8.0).child(pad(s, t, pan)).child(col().gap(3.0)
        .child(field(s, t, "pt.lfe", "LFE send (0..1)", &format!("{}", pan["lfe"]), 70.0)).child(field(s, t, "pt.spread", "Spread (0..1)", &format!("{}", pan["spread"]), 70.0))
        .child(btn(t, "pt-pan-off".into(), "Panner Off", "Turn the surround panner off (L/R go to the receiver's L/R)".into(), pt(PtCmd::PanOff)))))
        .child(note(t, if into == 0 { "This channel sends into no surround channel: route it into one (LCR, quad, 5.1 or 7.1) for the panner to act.".to_string() } else { format!("Pans into {into} surround channel(s).") }));
    let d = &v["downmix"];
    c.child(label(format!("Downmix: centre {:.1} dB, surround {:.1} dB, LFE {}", d["center_db"].as_f64().unwrap_or(0.0), d["surround_db"].as_f64().unwrap_or(0.0), if d["lfe"] == true { format!("kept at {} dB", d["lfe_db"]) } else { "dropped".into() }), T_SMALL, t.text_dim).wrap().key("pt-downmix"))
        .child(row().gap(3.0).flex_wrap().child(field(s, t, "pt.center", "Centre (dB)", "-60..6", 60.0)).child(field(s, t, "pt.surround", "Surround (dB)", "-60..6", 60.0))
            .child(field(s, t, "pt.keep_lfe", "Keep LFE (on/off)", "on/off", 60.0)).child(field(s, t, "pt.lfe_db", "LFE (dB)", "-60..12", 60.0)))
        .child(row().gap(3.0).child(btn(t, "pt-downmix-set".into(), "Set Downmix", "How surround folds into fewer speakers and every export (one undo step)".into(), pt(PtCmd::Downmix(false))))
            .child(btn(t, "pt-downmix-reset".into(), "Defaults", "ITU-R BS.775: centre and surround -3 dB, LFE dropped".into(), pt(PtCmd::Downmix(true)))))
}
