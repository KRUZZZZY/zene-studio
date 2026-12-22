//! The fake engine's W8 mixer and instrument extras: strip settings and the Console section, post-
//! fader inserts, Unmute All / Clear Solos, route many, the mixer's view options, the loudness tap
//! and peak watch, VCA nesting / links / phase lock / edit sets, device hosting, the layer rack,
//! the MIDI port list (the dummy client: no ports), controller maps and modulator formulas and
//! triggers, in the shapes the real engine answered (probed 2026-11-29 on `0.4.0-alpha.8823`,
//! `~/.cache/zene-tmp/rune-w8/p11.py`). A fixture for the deterministic tests.

use std::collections::BTreeMap;

use serde_json::{Value, json};

use super::project::{FProject, Reply};

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FConsole {
    pub strips: BTreeMap<String, Value>,
    pub consoles: BTreeMap<String, Value>,
    pub view: Option<Value>,
    pub armed: bool,
    pub peak_watch: bool,
    pub peak_threshold: Option<f64>,
    /// VCA id -> (parent, links, phase lock, edit-set tracks).
    pub vca: BTreeMap<String, (String, Value, bool, Vec<String>)>,
    pub layers: BTreeMap<String, Vec<Value>>,
    /// The track or channel, the parameter id (or a track's own knob), the controller and its channel.
    pub maps: Vec<(String, String, i64, i64)>,
    /// W19: the mapped controls with soft takeover on, by control name.
    pub soft: Vec<(String, String)>,
    /// W19: the MIDI inputs a track hears (`midi.reconnect_set`): track, port.
    pub inputs: Vec<(String, String)>,
    pub formulas: BTreeMap<String, String>,
    pub triggers: BTreeMap<String, String>,
    /// W16: the mapped controls with LED feedback on (`controller.feedback`).
    pub feedback: Vec<(String, String)>,
}

fn strip0(ch: &str) -> Value {
    json!({"channel": ch, "input_mono": false, "meter_mode": "default", "mono": false, "note": "", "pan": 0, "pan_mode": "balance", "pan_right": 0, "polarity_left": false, "polarity_right": false, "solo_safe": false, "swap": false, "trim_db": 0, "width": 1,
        "meters": {"clipped": false, "pre_peak_left": 0, "pre_peak_right": 0, "rms_left": 0, "rms_right": 0}})
}
fn console0(ch: &str) -> Value {
    json!({"channel": ch, "console": false, "drive": null, "eq_high_db": 0, "eq_low_db": 0, "eq_mid_db": 0, "eq_mid_freq": 1000, "glue": null, "polarity_left": false, "polarity_right": false, "trim_db": 0})
}
fn view0() -> Value {
    json!({"density": "expanded", "filter": "all", "meter_falloff": "fast", "meter_mode": "peak", "meter_scale": "db42", "peak_hold": "1.5s", "show_console": false, "show_inserts": true, "show_meter_info": true, "show_number": true, "show_pan": true, "show_sends": true, "strip_width": "normal", "view": "mix"})
}
fn links0() -> Value {
    json!({"gain": true, "mute": true, "solo": true, "suspended": false})
}

fn chan_ok(p: &FProject, a: &Value) -> Result<String, (&'static str, String)> {
    let c = a["channel"].as_str().unwrap_or("").to_string();
    if p.channels.iter().any(|x| x.id == c) { Ok(c) } else { Err(("not_found", format!("no mixer channel '{c}'"))) }
}

fn merged(base: Value, a: &Value) -> Value {
    let mut v = base;
    for (k, x) in a.as_object().into_iter().flatten().filter(|(k, _)| k.as_str() != "channel") {
        v[k] = x.clone();
    }
    v
}

fn base_layer() -> Value {
    json!({"base": true, "display_name": "TripleOscillator", "id": "layer-0", "index": 0, "level": 1, "muted": false, "plugin": "tripleoscillator", "solo": false})
}

/// The track's own instrument (layer-0, as set) and the layers added on it.
fn layers(p: &FProject, t: &str) -> Vec<Value> {
    let own = p.arr.console.layers.get(t).cloned().unwrap_or_default();
    let mut v = vec![own.iter().find(|l| l["id"] == "layer-0").cloned().unwrap_or_else(base_layer)];
    v.extend(own.into_iter().filter(|l| l["id"] != "layer-0"));
    v
}

pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let x = &p.arr.console;
    Some(match cmd {
        "mixer.strip_get" => chan_ok(p, a).map(|c| x.strips.get(&c).cloned().unwrap_or_else(|| strip0(&c))),
        "mixer.console_strip" if a.as_object().is_some_and(|o| o.len() == 1) => chan_ok(p, a).map(|c| x.consoles.get(&c).cloned().unwrap_or_else(|| console0(&c))),
        "mixer.post_inserts" => chan_ok(p, a).map(|c| json!({"channel": c, "devices": [], "latency_frames": 0, "target": format!("{c}/post")})),
        "window.mixer_view" if a.as_object().is_none_or(|o| o.is_empty()) => Ok(super::w15::mixer_view(p, x.view.clone().unwrap_or_else(view0))),
        // As the engine (W8 probe p11): no parent and no links are reported, only the lock and the edit set.
        "vca.list" => Ok(json!({"count": p.desk.vcas.len(), "groups": p.desk.vcas.iter().map(|v| {
            let mut j = super::desk::vca_json(v);
            let (_, _, lock, tracks) = x.vca.get(&v.id).cloned().unwrap_or((String::new(), links0(), true, Vec::new()));
            j["phase_locked"] = json!(lock);
            j["track_count"] = json!(tracks.len());
            j["tracks"] = json!(tracks);
            j
        }).collect::<Vec<_>>()})),
        "oop.get_state" => Ok(super::hosting::state(p)),
        "rack.layers" => {
            let t = a["target"].as_str().unwrap_or("");
            Ok(json!({"target": t, "layers": layers(p, t), "layer_count": x.layers.get(t).map_or(0, |l| l.iter().filter(|y| y["id"] != "layer-0").count()), "max_layers": 8, "zones": super::racks::layer_zones(p, t)}))
        }
        "controller.surface_state" => Ok(json!({"count": x.maps.len(), "controls": x.maps.iter().map(|m| mapping(p, m)).collect::<Vec<_>>()})),
        _ => return None,
    })
}

/// One row of `controller.surface_state` (measured): `track` with a device's `parameter`, or with the `param` of a track's own
/// knob or a mixer channel's volume or pan, or `index` and `param` of a song controller's own; the song's tempo, pitch and
/// volume have no place, only their name.
fn mapping(p: &FProject, (t, par, cc, ch): &(String, String, i64, i64)) -> Value {
    let x = &p.arr.console;
    let (name, me) = (super::w17::full_name(p, t, par), (t.clone(), par.clone()));
    let mut v = json!({"captured": false, "channel": ch, "control": name, "controller": cc, "display_name": name.rsplit('>').next().unwrap_or(""), "feedback": x.feedback.contains(&me),
        "output_events_offered": 0, "output_events_written": 0, "soft_takeover": x.soft.contains(&me), "takeover_target": 0, "value": super::w17::value_of(p, t, par)});
    if let (Some(v), Value::Object(at)) = (v.as_object_mut(), super::w17::place(p, t, par)) {
        v.extend(at);
    }
    v
}

pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    Some(match cmd {
        "mixer.set_strip" => chan_ok(p, a).map(|c| {
            let v = merged(p.arr.console.strips.get(&c).cloned().unwrap_or_else(|| strip0(&c)), a);
            p.arr.console.strips.insert(c, v.clone());
            v
        }),
        "mixer.console_strip" => chan_ok(p, a).map(|c| {
            let v = merged(p.arr.console.consoles.get(&c).cloned().unwrap_or_else(|| console0(&c)), a);
            p.arr.console.consoles.insert(c, v.clone());
            v
        }),
        "mixer.set_many" if a["all"] == true => {
            for c in p.channels.iter_mut().filter(|c| !c.master) {
                if let Some(m) = a["muted"].as_bool() { c.muted = m; }
                if let Some(s) = a["soloed"].as_bool() { c.soloed = s; }
            }
            Ok(json!({"ok": true, "all": true}))
        }
        "mixer.send_many" => {
            let to = a["to"].as_str().unwrap_or("").to_string();
            let chans: Vec<String> = a["channels"].as_array().into_iter().flatten().filter_map(|c| c.as_str().map(String::from)).collect();
            if chans.is_empty() { return Some(Err(("invalid_args", "'channels' names no channel".into()))); }
            for c in &chans {
                let r = p.edit("mixer.send_to", &json!({"channel": c, "to": to, "amount": a["amount"].as_f64().unwrap_or(1.0)}));
                if let Err(e) = r { return Some(Err(e)); }
            }
            Ok(json!({"to": to, "channels": chans}))
        }
        "window.mixer_view" => {
            let v = merged(p.arr.console.view.clone().unwrap_or_else(view0), a);
            p.arr.console.view = Some(v.clone());
            Ok(super::w15::mixer_view(p, v))
        }
        "meter.arm" => { p.arr.console.armed = a["enabled"].as_bool().unwrap_or(true); Ok(json!({"armed": p.arr.console.armed})) }
        // W12: the threshold is kept too (the engine's -60..0, -6 until set), as `speech.rs` reads it.
        "meter.set_peak_watch" => match a["threshold_dbfs"].as_f64() {
            Some(t) if !(-60.0..=0.0).contains(&t) => Err(("invalid_args", format!("threshold_dbfs {t} is outside -60..0"))),
            t => {
                let (prev, prev_t) = (p.arr.console.peak_watch, p.arr.console.peak_threshold.unwrap_or(-6.0));
                p.arr.console.peak_watch = a["enabled"].as_bool().unwrap_or(prev);
                p.arr.console.peak_threshold = t.or(p.arr.console.peak_threshold);
                // The engine's reply (`ControlCommandsMeterSpeech.cpp`, handlePeakWatch): both previous values.
                Ok(json!({"enabled": p.arr.console.peak_watch, "previous_enabled": prev, "threshold_dbfs": p.arr.console.peak_threshold.unwrap_or(-6.0), "previous_threshold_dbfs": prev_t}))
            }
        },
        "vca.set_parent" | "vca.set_links" | "vca.set_phase_lock" | "vca.track_add" | "vca.track_remove" => vca(p, cmd, a),
        "oop.set_mode" => return super::hosting::edit(p, cmd, a),
        "rack.layer_add" => {
            let t = a["target"].as_str().unwrap_or("").to_string();
            let n = p.arr.console.layers.get(&t).map_or(0, |l| l.iter().filter(|x| x["id"] != "layer-0").count()) + 1;
            let l = json!({"base": false, "display_name": a["device"], "id": format!("layer-{n}"), "index": n, "level": 1, "muted": false, "plugin": a["device"], "solo": false});
            p.arr.console.layers.entry(t.clone()).or_default().push(l.clone());
            Ok(json!({"target": t, "layer": l}))
        }
        "rack.layer_set" | "rack.layer_remove" => {
            let t = a["target"].as_str().unwrap_or("").to_string();
            let id = a["layer"].as_str().unwrap_or("").to_string();
            let ls = p.arr.console.layers.entry(t.clone()).or_default();
            if id == "layer-0" && !ls.iter().any(|l| l["id"] == "layer-0") {
                ls.push(base_layer());
            }
            if cmd == "rack.layer_remove" {
                ls.retain(|l| l["id"] != id.as_str());
            } else if id == "layer-0" && a.get("level").is_some() {
                return Some(Err(("refused", "layer-0 is the track's own instrument: its level is the track's volume (mixer.set_volume)".into())));
            } else if let Some(l) = ls.iter_mut().find(|l| l["id"] == id.as_str()) {
                for k in ["level", "muted", "solo"] { if let Some(v) = a.get(k) { l[k] = v.clone(); } }
            } else {
                return Some(Err(("not_found", format!("no layer '{id}'"))));
            }
            Ok(json!({"target": t, "layer": id}))
        }
        "track.midi_out" if a["enabled"] != false => Err(("not_found", format!("no writable MIDI port '{}'", a["port"].as_str().unwrap_or("")))),
        "track.midi_out" => Ok(json!({"track": a["track"], "enabled": false})),
        "controller.map" => {
            let ((t, par), name) = match super::w17::parameter(p, a) { Ok(x) => x, Err(e) => return Some(Err(e)) };
            let (cc, ch) = (a["controller"].as_i64().unwrap_or(0), a["channel"].as_i64().unwrap_or(1));
            // As the engine: a parameter follows one source, so a song controller's connection goes.
            p.w17.wires.remove(&(t.clone(), par.clone()));
            p.arr.console.maps.retain(|m| !(m.0 == t && m.1 == par));
            let me = (t.clone(), par.clone());
            p.arr.console.maps.push((t, par, cc, ch));
            for (on, list) in [(a["feedback"] == true, &mut p.arr.console.feedback), (a["soft_takeover"] == true, &mut p.arr.console.soft)] {
                list.retain(|x| *x != me);
                if on { list.push(me.clone()); }
            }
            Ok(json!({"channel": ch, "control": name, "controller": cc}))
        }
        "midi.reconnect_set" => {
            let (t, n) = (a["port"].as_str().unwrap_or("").to_string(), a["name"].as_str().unwrap_or("").to_string());
            if !p.tracks.iter().any(|x| x.id == t && x.kind == "instrument") {
                return Some(Err(("refused", format!("track '{t}' has no MIDI port to bind: only an instrument track carries one"))));
            }
            let (inputs, off) = (&mut p.arr.console.inputs, a["detach"] == true);
            let me = (t.clone(), n.clone());
            let held = inputs.contains(&me);
            if off && !held {
                return Some(Err(("refused", format!("'{n}' is not bound to {t} in the read direction: there is nothing to detach"))));
            }
            if !super::prefs::INPUTS.contains(&n.as_str()) {
                return Some(Err(("not_found", format!("'{n}' is not a port the running client lists: see midi.clients_list for the names that exist right now"))));
            }
            inputs.retain(|x| *x != me);
            if !off { inputs.push(me); }
            Ok(json!({"address": "", "changed": off || !held, "detached": off, "direction": "read", "held_before": held, "identity": n, "live": true, "name": n, "port": t, "track": t}))
        }
        "controller.unmap" => {
            let ((t, par), name) = match super::w17::parameter(p, a) { Ok(x) => x, Err(e) => return Some(Err(e)) };
            let before = p.arr.console.maps.len();
            p.arr.console.maps.retain(|m| !(m.0 == t && m.1 == par));
            if before == p.arr.console.maps.len() { return Some(Err(("not_found", "that parameter has no MIDI mapping".into()))); }
            Ok(json!({"control": name}))
        }
        // W16: the refusals are the real engine's (measured, `rune-w16/probe/p16.out`); the reply of a
        // bound control was not measured (binding one on a real engine listens on the machine's MIDI inputs).
        "controller.feedback" | "controller.soft_takeover" => {
            // By its place, or by its name when only one has it.
            let c = a["control"].as_str().unwrap_or("").to_string();
            let maps: Vec<_> = p.arr.console.maps.iter().map(|m| (m.0.clone(), m.1.clone())).collect();
            let me = if a.get("track").is_some() || a.get("index").is_some() {
                match super::w17::parameter(p, a) {
                    Err(e) => return Some(Err(e)),
                    Ok((me, _)) if maps.contains(&me) => me,
                    Ok((_, name)) => return Some(Err(("not_found", format!("'{name}' is not driven by a MIDI controller")))),
                }
            } else {
                if maps.is_empty() { return Some(Err(("not_found", "this project has no MIDI-bound control: bind one with MIDI learn (midi.learn_toggle), or name one through controller.template_apply".into()))); }
                let mut found = maps.iter().filter(|m| super::w17::full_name(p, &m.0, &m.1) == c);
                match (found.next(), found.next()) {
                    (Some(m), None) => m.clone(),
                    (Some(_), Some(_)) => return Some(Err(("refused", format!("'{c}' names 2 MIDI-bound controls, so which one to change is not answerable; nothing was changed")))),
                    _ => return Some(Err(("not_found", format!("no model in this project is named '{c}'")))),
                }
            };
            let c = super::w17::full_name(p, &me.0, &me.1);
            let on = a["enabled"] != false;
            let led = cmd == "controller.feedback";
            let list = if led { &mut p.arr.console.feedback } else { &mut p.arr.console.soft };
            list.retain(|x| *x != me);
            if on { list.push(me); }
            Ok(json!({"control": c, if led { "feedback" } else { "soft_takeover" }: on}))
        }
        "modulator.formula_set" | "modulator.trigger_set" => {
            let m = a["modulator"].as_str().unwrap_or("").to_string();
            if !p.desk.devices.mods.iter().any(|x| x.id == m) { return Some(Err(("not_found", format!("no modulator '{m}'")))); }
            if cmd == "modulator.formula_set" {
                p.arr.console.formulas.insert(m.clone(), a["formula"].as_str().unwrap_or("").into());
                if let Some(x) = p.desk.devices.mods.iter_mut().find(|x| x.id == m) { x.shape = "formula".into(); }
            } else {
                p.arr.console.triggers.insert(m.clone(), a["track"].as_str().unwrap_or("").into());
            }
            Ok(json!({"modulator": m}))
        }
        _ => return None,
    })
}

fn vca(p: &mut FProject, cmd: &str, a: &Value) -> Reply {
    let g = a["group"].as_str().unwrap_or("").to_string();
    if !p.desk.vcas.iter().any(|v| v.id == g) { return Err(("not_found", format!("no VCA group '{g}'"))); }
    let e = p.arr.console.vca.entry(g.clone()).or_insert_with(|| (String::new(), links0(), true, Vec::new()));
    match cmd {
        "vca.set_parent" => {
            let par = a["parent"].as_str().unwrap_or("").to_string();
            if par == g { return Err(("refused", "a group cannot be its own parent".into())); }
            e.0 = par;
        }
        "vca.set_links" => { for k in ["gain", "mute", "solo", "suspended"] { if let Some(v) = a.get(k) { e.1[k] = v.clone(); } } }
        "vca.set_phase_lock" => e.2 = a["locked"].as_bool().unwrap_or(true),
        "vca.track_add" => { let t = a["track"].as_str().unwrap_or("").to_string(); if !e.3.contains(&t) { e.3.push(t); } }
        _ => {
            let t = a["track"].as_str().unwrap_or("");
            if !e.3.iter().any(|x| x == t) { return Err(("refused", format!("{t} is not in {g}'s edit set"))); }
            e.3.retain(|x| x != t);
        }
    }
    Ok(json!({"group": g}))
}
