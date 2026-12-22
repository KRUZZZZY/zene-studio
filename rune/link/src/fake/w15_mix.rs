//! W15 (wave 4): the mixer commands the Console view's "Mixer tools" column sends, each as the real
//! engine was measured to answer (`0.4.0-alpha.8838`, `probe6.py` / `probe7.py` in the lane's
//! scratch directory).
//!
//! - `bus.create` takes no argument and names the bus `Bus <index>`; `bus.list` lists the buses;
//!   `bus.remove` refuses a channel that is no bus and is NOT reversible (announced, no undo step).
//! - `mixer.route_to` adds (or resets to unity) the send from a channel to another: pre-fader into a
//!   bus unless `pre_fader` says otherwise; a channel to itself is `invalid_args`, a loop `refused`.
//! - `mixer.adjust` turns every named channel up or down by `volume_db` and adds `pan` (clamped to
//!   -1..1): one step, or none when neither is given (`adjusted: 0`).
//! - `mixer.crossfader`: `position` clamped to -1..1; `channel` + `side` (A, B, none) puts a channel
//!   on a side; with neither it is a read (`channel` alone answers that channel's side). A value
//!   sent again is still a step.
//! - `mixer.eq_compare` (read): both channels' strip EQ, B minus A, and `points` (2..128, 31 by
//!   default) frequencies from 20 Hz to 20 kHz. The fake's curve is a coarse three-band estimate,
//!   not the engine's filter response.
//! - `routing.usage` (read): the tracks playing into a channel, who sends into it, where it sends.
//! - `oop.list_families` (read) and `oop.reset_crashes` (announced, no undo step): the fake starts no client,
//!   so nothing is ever cleared.

use serde_json::{Value, json};

use super::desk::{FSend, is_bus, routes};
use super::project::FProject;

type Reply = Result<Value, (&'static str, String)>;

/// The crossfader: its position and the channels put on a side.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct FMix {
    pub position: f64,
    pub sides: Vec<(String, String)>,
}

/// A valid edit that changed nothing: no undo step and no event.
pub fn noop(cmd: &str, r: &Value) -> bool {
    cmd == "mixer.adjust" && r["adjusted"] == 0
}

/// Edits the engine announces (an edit event) without an undo step.
pub fn announced(cmd: &str) -> bool {
    matches!(cmd, "bus.remove" | "oop.reset_crashes")
}

fn chan(p: &FProject, a: &Value, k: &str) -> Result<String, (&'static str, String)> {
    let ch = a[k].as_str().unwrap_or("").to_string();
    if p.channels.iter().any(|c| c.id == ch) { Ok(ch) } else { Err(("not_found", format!("no mixer channel {ch} (the mixer has {})", p.channels.len()))) }
}

fn eq_of(p: &FProject, ch: &str) -> [f64; 4] {
    p.desk.eq.iter().find(|x| x.0 == ch).map_or([0.0, 0.0, 1000.0, 0.0], |x| x.1)
}

fn response(e: &[f64; 4], hz: f64) -> f64 {
    let near = |f: f64| 1.0 / (1.0 + (hz / f).log2().powi(2));
    e[0] * (1.0 / (1.0 + (hz / 100.0).powi(2))) + e[1] * near(e[2]) + e[3] * (1.0 / (1.0 + (8000.0 / hz).powi(2)))
}

fn family() -> Value {
    let record = json!({"client": "", "crashes": 0, "exits": 0, "last_exit_code": 0, "last_exit_was_crash": false, "last_process_id": 0, "last_state": "", "restarts": 0, "starts": 0});
    json!([{"availability": "client-available", "client": "RemoteZynAddSubFx", "hostable": true, "key": "zynaddsubfx", "label": "ZynAddSubFx", "reason": "this build ships both implementations for this family", "record": record, "refused": false, "refused_reason": ""},
        {"availability": "always-separate", "client": "RemoteVstPlugin", "hostable": true, "key": "vestige", "label": "VeSTige (VST2 instrument)", "reason": "VST2 has no in-process path in this tree", "record": record, "refused": false, "refused_reason": ""}])
}

pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    Some(match cmd {
        "bus.list" => {
            let buses: Vec<Value> = p.channels.iter().enumerate().filter(|(_, c)| is_bus(p, &c.id)).map(|(i, c)| {
                let sends: Vec<Value> = routes(p).iter().filter(|x| x.from == c.id).map(|x| json!({"amount": x.amount, "compensation_frames": 0, "from": x.from, "pre_fader": x.pre_fader, "to": x.to})).collect();
                json!({"id": c.id, "index": i, "is_bus": true, "is_master": false, "muted": c.muted, "name": c.name, "send_count": sends.len(), "sends": sends, "volume": c.volume, "frozen": p.w17.frozen.contains(&c.id), "frozen_audio": "", "frozen_audio_ready": p.w17.frozen.contains(&c.id)})
            }).collect();
            Ok(json!({"buses": buses, "channel_count": p.channels.len(), "count": buses.len()}))
        }
        "mixer.crossfader" if a.get("position").is_none() && a.get("side").is_none() => match a.get("channel") {
            None => Ok(json!({"position": p.desk.w15.position})),
            Some(_) => chan(p, a, "channel").map(|ch| json!({"position": p.desk.w15.position, "side": p.desk.w15.sides.iter().find(|x| x.0 == ch).map_or("none", |x| x.1.as_str())})),
        },
        "mixer.eq_compare" => (|| {
            let (ca, cb) = (chan(p, a, "a")?, chan(p, a, "b")?);
            let (ea, eb) = (eq_of(p, &ca), eq_of(p, &cb));
            let n = a["points"].as_i64().unwrap_or(31).clamp(2, 128);
            let curve: Vec<Value> = (0..n).map(|i| {
                let hz = 20.0 * 1000f64.powf(i as f64 / (n - 1) as f64);
                json!({"hz": hz, "a_db": response(&ea, hz), "b_db": response(&eb, hz)})
            }).collect();
            let j = |c: &str, e: &[f64; 4]| json!({"channel": c, "low": e[0], "mid": e[1], "mid_freq": e[2], "high": e[3]});
            Ok(json!({"a": j(&ca, &ea), "b": j(&cb, &eb), "curve": curve, "difference": {"low": eb[0] - ea[0], "mid": eb[1] - ea[1], "mid_freq": eb[2] - ea[2], "high": eb[3] - ea[3]}}))
        })(),
        "routing.usage" => chan(p, a, "channel").map(|ch| {
            let r = routes(p);
            let master = p.channels.iter().find(|c| c.id == ch).is_some_and(|c| c.master);
            let tracks: Vec<&str> = p.tracks.iter().filter(|t| t.channel.as_deref() == Some(ch.as_str()) || (master && t.channel.is_none())).map(|t| t.id.as_str()).collect();
            json!({"channel": ch, "tracks": tracks, "receives_from": r.iter().filter(|x| x.to == ch).map(|x| x.from.clone()).collect::<Vec<_>>(), "sends_to": r.iter().filter(|x| x.from == ch).map(|x| x.to.clone()).collect::<Vec<_>>()})
        }),
        "oop.list_families" => Ok(json!({"bounds": {"max_crashes_per_client": 3}, "clients": [], "families": family()})),
        _ => return None,
    })
}

fn reaches(p: &FProject, from: &str, to: &str) -> bool {
    let r = routes(p);
    let (mut todo, mut seen) = (vec![from.to_string()], Vec::new());
    while let Some(x) = todo.pop() {
        if x == to {
            return true;
        }
        if !seen.contains(&x) {
            todo.extend(r.iter().filter(|s| s.from == x).map(|s| s.to.clone()));
            seen.push(x);
        }
    }
    false
}

fn route_to(p: &mut FProject, a: &Value) -> Reply {
    let (ch, to) = (chan(p, a, "channel")?, chan(p, a, "to")?);
    if ch == to {
        return Err(("invalid_args", "a channel cannot route to itself".into()));
    }
    let old = routes(p).into_iter().find(|x| x.from == ch && x.to == to);
    if old.is_none() && reaches(p, &to, &ch) {
        return Err(("refused", format!("routing {ch} to {to} would close a feedback path (the mixer refuses it; feedback.enable turns on the cycle-permitted submode, which accepts the loop WITH PDC suspended for it)")));
    }
    let pre = a["pre_fader"].as_bool().unwrap_or_else(|| old.as_ref().map_or(is_bus(p, &to), |x| x.pre_fader));
    let master = p.channels.iter().find(|c| c.id == to).is_some_and(|c| c.master);
    if master {
        p.desk.unrouted.retain(|x| *x != ch);
    } else {
        p.desk.sends.retain(|x| !(x.from == ch && x.to == to));
        p.desk.sends.push(FSend { from: ch.clone(), to: to.clone(), amount: 1.0, pre_fader: pre, enabled: true, pan: 0.0 });
    }
    let pre = pre && !master;
    Ok(json!({"amount": 1, "created": old.is_none(), "feedback": false, "from": ch, "to": to, "pdc_suspended": false, "pre_fader": pre, "warning": "",
        "route": {"amount": 1, "compensation_frames": 0, "from": ch, "pre_fader": pre, "to": to}}))
}

fn adjust(p: &mut FProject, a: &Value) -> Reply {
    let names: Vec<String> = a["channels"].as_array().into_iter().flatten().filter_map(|c| c.as_str().map(String::from)).collect();
    if names.is_empty() {
        return Err(("invalid_args", "name the 'channels'".into()));
    }
    for n in &names {
        chan(p, &json!({"c": n}), "c")?;
    }
    let (db, pan) = (a["volume_db"].as_f64(), a["pan"].as_f64());
    if db.is_none() && pan.is_none() {
        return Ok(json!({"adjusted": 0}));
    }
    for c in p.channels.iter_mut().filter(|c| names.contains(&c.id)) {
        c.volume = (c.volume * 10f64.powf(db.unwrap_or(0.0) / 20.0)).clamp(0.0, 2.0);
        c.pan = (c.pan + pan.unwrap_or(0.0)).clamp(-1.0, 1.0);
    }
    Ok(json!({"adjusted": names.len()}))
}

pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    Some(match cmd {
        "bus.create" => {
            if let Some(k) = a.as_object().and_then(|o| o.keys().next()) {
                return Some(Err(("invalid_args", format!("args: unexpected property '{k}'"))));
            }
            let name = format!("Bus {}", p.channels.len());
            let id = p.add_channel(&name);
            p.desk.buses.push(id.clone());
            Ok(json!({"channel": id, "count": p.channels.len(), "index": p.channels.len() - 1, "is_bus": true, "name": name}))
        }
        "bus.remove" => chan(p, a, "channel").and_then(|ch| {
            if !is_bus(p, &ch) {
                return Err(("refused", format!("'{ch}' is not a bus (it has no is_bus flag); remove an ordinary channel with mixer.remove_channel")));
            }
            p.channels.retain(|c| c.id != ch);
            p.desk.buses.retain(|b| *b != ch);
            p.desk.sends.retain(|x| x.from != ch && x.to != ch);
            p.desk.w15.sides.retain(|x| x.0 != ch);
            p.chains.remove(&ch);
            Ok(json!({"count": p.channels.len(), "removed": ch}))
        }),
        "mixer.route_to" => route_to(p, a),
        "mixer.adjust" => adjust(p, a),
        "mixer.crossfader" => (|| {
            if let Some(x) = a["position"].as_f64() {
                p.desk.w15.position = x.clamp(-1.0, 1.0);
            }
            let mut r = json!({"position": p.desk.w15.position});
            if let Some(side) = a["side"].as_str() {
                if !["none", "A", "B"].contains(&side) {
                    return Err(("invalid_args", "side: value not in the allowed set".to_string()));
                }
                let ch = chan(p, a, "channel")?;
                p.desk.w15.sides.retain(|x| x.0 != ch);
                if side != "none" {
                    p.desk.w15.sides.push((ch, side.to_string()));
                }
                r["side"] = json!(side);
            }
            Ok(r)
        })(),
        "oop.reset_crashes" => Ok(json!({"after": [], "before": [], "bounds": {"max_crashes_per_client": 3}, "cleared": [], "cleared_count": 0, "client": a["client"].as_str().unwrap_or("")})),
        _ => return None,
    })
}
