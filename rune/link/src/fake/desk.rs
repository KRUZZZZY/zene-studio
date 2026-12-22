//! The fake engine's routing and groups (W3): sends with level, pan, tap and switch, returns,
//! sidechains, the routing matrix, solo mode, pan law, snapshots, the channel EQ, VCA groups and
//! `pdc.report`, answered in the real engine's shapes (measured 2026-11-29 on `0.4.0-alpha.8823`,
//! probes in the W3 scratch directory). Interface state (the listen bus) is `FDeskUi`, never
//! journalled; the rest is project state in `FDesk`, journalled with the project.
//!
//! Copied engine behaviour: every non-master channel routes to the master at unity (a send of its
//! own that can be removed); a send into a bus (a return) is pre-fader unless asked otherwise; a
//! loop-closing send is refused with the engine's sentence; `mixer.channel_eq` CLAMPS out-of-range
//! bands to +-18 dB silently; `mixer.get_state` lists sends without their switch or pan, and only
//! `routing.matrix` has the switch; no read reports a send's pan.

use serde_json::{Value, json};

use super::project::{FProject, Reply};

#[derive(Clone, Debug, PartialEq)]
pub struct FSend {
    pub from: String,
    pub to: String,
    pub amount: f64,
    pub pre_fader: bool,
    pub enabled: bool,
    pub pan: f64,
}

#[derive(Clone, Debug, PartialEq)]
pub struct FVca {
    pub id: String,
    pub name: String,
    pub volume: f64,
    pub muted: bool,
    pub soloed: bool,
    pub members: Vec<String>,
}

/// Journalled desk state.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct FDesk {
    /// Explicit sends. A channel's master route is implicit unless listed in `unrouted`.
    pub sends: Vec<FSend>,
    pub unrouted: Vec<String>,
    pub buses: Vec<String>,
    /// (from, to, amount, tap).
    pub sidechains: Vec<(String, String, f64, String)>,
    pub solo_mode: Option<String>,
    pub pan_law: Option<String>,
    pub snapshots: Vec<(String, Value)>,
    pub eq: Vec<(String, [f64; 4])>,
    pub vcas: Vec<FVca>,
    pub next_vca: u64,
    pub devices: super::devices::FDevices,
    /// W15: the crossfader.
    pub w15: super::w15_mix::FMix,
}

/// Interface state: the listen bus, MIDI-learn, delta switches, a background scan.
#[derive(Clone, Debug, Default)]
pub struct FDeskUi {
    pub listen_mode: Option<String>,
    pub listening: Vec<String>,
    /// W19: MIDI learn: what the next controller is mapped to (the request, its full name), and the last mapping made.
    pub learn: Option<(Value, String)>,
    pub learned: Value,
    /// W19: step input from the track's MIDI input: the clip, its cursor, step and length in engine ticks.
    pub steps: FSteps,
}

/// The clip that takes the notes a MIDI keyboard plays, a step at a time.
#[derive(Clone, Debug, Default)]
pub struct FSteps {
    pub clip: String,
    pub on: bool,
    pub cursor: i64,
    pub step: i64,
    pub length: i64,
    /// The keys down since the last step: (key, velocity).
    pub held: Vec<(i64, i64)>,
}

fn learn_json(ui: &FDeskUi) -> Value {
    json!({"control": ui.learn.as_ref().map_or("", |l| &l.1), "last": ui.learned, "learning": ui.learn.is_some(), "refusal": ""})
}

fn steps_json(ui: &FDeskUi, asked: &str) -> Value {
    // One clip at a time; the step and the length are the mode's, whichever clip is asked.
    let x = &ui.steps;
    let mine = asked.is_empty() || x.clip == asked;
    let (step, length) = if x.step == 0 { (12, 12) } else { (x.step, x.length) };
    json!({"clip": if mine { &x.clip } else { asked }, "cursor": if mine { x.cursor } else { 0 }, "enabled": mine && x.on, "length": length, "step": step})
}

/// W19: MIDI learn and step input from a MIDI keyboard: the editor's state, no undo step (measured).
fn midi(ui: &mut FDeskUi, p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    Some(match cmd {
        "midi.learn_start" => super::w17::parameter(p, a).map(|(_, name)| {
            ui.learn = Some((a.clone(), name));
            learn_json(ui)
        }),
        "midi.learn_cancel" => {
            let was = ui.learn.take().is_some();
            let mut v = learn_json(ui);
            v["cancelled"] = json!(was);
            Ok(v)
        }
        "midi.learn_get_state" => Ok(learn_json(ui)),
        "note.step_input_get" | "note.step_input_set" => {
            let c = s(a, "clip");
            if !c.is_empty() && !p.clips.iter().any(|x| x.id == c) {
                return Some(Err(err("not_found", format!("no clip {c} (the song has {})", p.clips.len()))));
            }
            if cmd == "note.step_input_set" {
                let was = steps_json(ui, &c);
                // `length` follows a new `step` unless given.
                let n = |k: &str| a[k].as_i64().or(was[k].as_i64()).unwrap_or(0);
                let on = a["enabled"].as_bool().unwrap_or(was["enabled"] == true);
                if on || ui.steps.clip == c {
                    let length = a["length"].as_i64().or(a["step"].as_i64()).unwrap_or(n("length"));
                    ui.steps = FSteps { cursor: a["position"].as_i64().unwrap_or(was["cursor"].as_i64().unwrap_or(0)), step: n("step"), length, on, clip: c.clone(), held: if on && was["enabled"] == true { std::mem::take(&mut ui.steps.held) } else { Vec::new() } };
                }
            }
            Ok(steps_json(ui, &c))
        }
        _ => return None,
    })
}

fn err(kind: &'static str, m: String) -> (&'static str, String) {
    (kind, m)
}

fn s(a: &Value, k: &str) -> String {
    a[k].as_str().unwrap_or("").to_string()
}

fn master(p: &FProject) -> String {
    p.channels.iter().find(|c| c.master).map(|c| c.id.clone()).unwrap_or_else(|| "ch-0".into())
}

/// Every send of every channel in order: the master route first, then the explicit ones.
pub fn routes(p: &FProject) -> Vec<FSend> {
    let m = master(p);
    let mut out = Vec::new();
    for c in p.channels.iter().filter(|c| !c.master) {
        if !p.desk.unrouted.contains(&c.id) {
            out.push(FSend { from: c.id.clone(), to: m.clone(), amount: 1.0, pre_fader: false, enabled: true, pan: 0.0 });
        }
        out.extend(p.desk.sends.iter().filter(|x| x.from == c.id).cloned());
    }
    out
}

fn reaches(p: &FProject, from: &str, to: &str) -> bool {
    let r = routes(p);
    let mut todo = vec![from.to_string()];
    let mut seen = Vec::new();
    while let Some(x) = todo.pop() {
        if x == to {
            return true;
        }
        if seen.contains(&x) {
            continue;
        }
        seen.push(x.clone());
        todo.extend(r.iter().filter(|e| e.from == x).map(|e| e.to.clone()));
    }
    false
}

/// `mixer.get_state`'s sends of a channel (no switch, no pan: as the engine).
pub fn sends_json(p: &FProject, ch: &str) -> Value {
    json!(routes(p).iter().filter(|x| x.from == ch).map(|x| json!({"to": x.to, "amount": x.amount, "pre_fader": x.pre_fader})).collect::<Vec<_>>())
}

pub fn is_bus(p: &FProject, ch: &str) -> bool {
    p.desk.buses.iter().any(|b| b == ch)
}

fn channel_ok(p: &FProject, ch: &str) -> Result<(), (&'static str, String)> {
    if p.channels.iter().any(|c| c.id == ch) { Ok(()) } else { Err(err("not_found", format!("no mixer channel '{ch}'"))) }
}

pub(super) fn vca_json(v: &FVca) -> Value {
    let gain = if v.muted { 0.0 } else { v.volume };
    json!({"id": v.id, "name": v.name, "volume": v.volume, "gain": gain, "muted": v.muted, "soloed": v.soloed, "phase_locked": true,
        "member_count": v.members.len(), "members": v.members.iter().map(|m| json!({"channel": m, "gain_for_member": gain})).collect::<Vec<_>>(),
        "track_count": 0, "tracks": [], "missing_count": 0, "missing_tracks": []})
}

fn pdc(p: &FProject) -> Value {
    let r = routes(p);
    let chans: Vec<Value> = p.channels.iter().enumerate().map(|(i, c)| {
        let sc: Vec<Value> = p.desk.sidechains.iter().filter(|x| x.0 == c.id).map(|x| json!({"from": x.0, "to": x.1, "amount": x.2, "tap_point": x.3, "compensation_frames": 0, "deferred": false})).collect();
        json!({"id": c.id, "index": i, "name": c.name, "is_master": c.master, "is_bus": is_bus(p, &c.id), "chain_latency_frames": 0, "input_latency_frames": 0,
            "sends": r.iter().filter(|x| x.from == c.id).map(|x| json!({"from": x.from, "to": x.to, "amount": x.amount, "pre_fader": x.pre_fader, "compensation_frames": 0})).collect::<Vec<_>>(),
            "sidechain_sends": sc})
    }).collect();
    let sc: Vec<Value> = p.desk.sidechains.iter().map(|x| json!({"from": x.0, "to": x.1, "amount": x.2, "tap_point": x.3, "compensation_frames": 0, "deferred": false})).collect();
    json!({"channel_count": chans.len(), "channels": chans, "delay_line_capacity_frames": 16384, "delay_line_clamped": false,
        "sidechain": {"count": sc.len(), "routes": sc, "supported": true, "tap_points": ["post_fader", "pre_fx", "pre_fader", "post_fader_no_gain"]}})
}

/// A read this module answers, or `None`.
pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if let Some(r) = super::devices::read(p, cmd, a) {
        return Some(r);
    }
    Some(Ok(match cmd {
        // `control.commands_list` is the shared fake catalogue (`surface.rs`, `commands.json`): it holds the
        // real schemas of the desk commands whose enumerations the panels read.
        "routing.matrix" => {
            let r = routes(p);
            json!({"channels": p.channels.iter().enumerate().map(|(i, c)| json!({"channel": c.id, "index": i, "name": c.name,
                "sends": r.iter().filter(|x| x.from == c.id).map(|x| json!({"to": x.to, "amount": x.amount, "enabled": x.enabled, "pre_fader": x.pre_fader})).collect::<Vec<_>>()})).collect::<Vec<_>>()})
        }
        "pdc.report" => pdc(p),
        "mixer.solo_mode" if a.get("mode").is_none() => json!({"mode": p.desk.solo_mode.clone().unwrap_or_else(|| "exclusive".into())}),
        "mixer.options" if a.get("pan_law").is_none() => json!({"pan_law": p.desk.pan_law.clone().unwrap_or_else(|| "balance".into())}),
        "mixer.snapshot_list" => {
            let list: Vec<Value> = p.desk.snapshots.iter().map(|(n, v)| json!({"name": n, "channels": v.as_array().map_or(0, |a| a.len())})).collect();
            let mut v = json!({"count": list.len(), "limit": 64, "snapshots": list});
            if let Some(n) = a["name"].as_str() {
                match p.desk.snapshots.iter().find(|x| x.0 == n) {
                    Some(x) => v["channels"] = x.1.clone(),
                    None => return Some(Err(err("not_found", format!("no mixer snapshot '{n}'")))),
                }
            }
            v
        }
        "mixer.channel_eq" if ["low", "mid", "mid_freq", "high"].iter().all(|k| a.get(*k).is_none()) => {
            let ch = s(a, "channel");
            if let Err(e) = channel_ok(p, &ch) {
                return Some(Err(e));
            }
            let e = p.desk.eq.iter().find(|x| x.0 == ch).map_or([0.0, 0.0, 1000.0, 0.0], |x| x.1);
            json!({"channel": ch, "low": e[0], "mid": e[1], "mid_freq": e[2], "high": e[3]})
        }
        "mixer.send_meters" => json!({"sends": routes(p).iter().filter(|x| a["channel"].as_str().is_none_or(|c| c == x.from)).map(|x| json!({"from": x.from, "to": x.to, "left_db": -120, "right_db": -120})).collect::<Vec<_>>()}),
        "vca.list" => json!({"count": p.desk.vcas.len(), "groups": p.desk.vcas.iter().map(vca_json).collect::<Vec<_>>()}),
        "vca.get_state" => match p.desk.vcas.iter().find(|v| v.id == s(a, "group")) {
            Some(v) => vca_json(v),
            None => return Some(Err(err("not_found", format!("no VCA group '{}'", s(a, "group"))))),
        },
        _ => return None,
    }))
}

/// The listen bus (interface state, no journal step, no event), or `None`.
pub fn interface(ui: &mut FDeskUi, p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if let Some(r) = super::devices::interface(cmd, a).or_else(|| midi(ui, p, cmd, a)) {
        return Some(r);
    }
    match cmd {
        "mixer.listen" => {
            let ch = s(a, "channel");
            if let Err(e) = channel_ok(p, &ch) {
                return Some(Err(e));
            }
            if a["exclusive"] == true {
                ui.listening.clear();
            }
            ui.listening.retain(|x| *x != ch);
            if a["on"].as_bool().unwrap_or(true) {
                ui.listening.push(ch);
            }
        }
        "mixer.listen_mode" => {
            if let Some(m) = a["mode"].as_str() {
                ui.listen_mode = Some(m.to_string());
            }
            if a["clear"] == true {
                ui.listening.clear();
            }
        }
        _ => return None,
    }
    Some(Ok(json!({"active": !ui.listening.is_empty(), "listening": ui.listening, "mode": ui.listen_mode.clone().unwrap_or_else(|| "afl".into())})))
}

fn send_args(p: &FProject, a: &Value) -> Result<(String, String), (&'static str, String)> {
    let (ch, to) = (s(a, "channel"), s(a, "to"));
    channel_ok(p, &ch)?;
    channel_ok(p, &to)?;
    Ok((ch, to))
}

fn find_send<'a>(p: &'a mut FProject, ch: &str, to: &str) -> Result<&'a mut FSend, (&'static str, String)> {
    p.desk.sends.iter_mut().find(|x| x.from == ch && x.to == to).ok_or_else(|| err("not_found", format!("no send from {ch} to {to}")))
}

/// Make the implicit master route of `ch` explicit, so it can be edited like any send.
fn own_master_route(p: &mut FProject, ch: &str, to: &str) {
    if to == master(p) && !p.desk.unrouted.iter().any(|x| x == ch) && !p.desk.sends.iter().any(|x| x.from == ch && x.to == to) {
        p.desk.unrouted.push(ch.to_string());
        p.desk.sends.insert(0, FSend { from: ch.into(), to: to.into(), amount: 1.0, pre_fader: false, enabled: true, pan: 0.0 });
    }
}

/// An edit this module carries out, or `None`.
pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if let Some(r) = super::devices::edit(p, cmd, a) {
        return Some(r);
    }
    Some(match cmd {
        "mixer.send_to" => send_to(p, a),
        "mixer.send_pan" | "mixer.send_enable" => send_get(p, a).and_then(|(ch, to)| {
            own_master_route(p, &ch, &to);
            let x = find_send(p, &ch, &to)?;
            if cmd == "mixer.send_pan" {
                x.pan = a["pan"].as_f64().unwrap_or(0.0).clamp(-1.0, 1.0);
                Ok(json!({"from": ch, "to": to, "pan": x.pan}))
            } else {
                x.enabled = a["enabled"].as_bool().unwrap_or(true);
                Ok(json!({"from": ch, "to": to, "enabled": x.enabled, "amount": x.amount}))
            }
        }),
        "mixer.route_remove" => send_get(p, a).and_then(|(ch, to)| {
            let sc = a["sidechain"] == true;
            let n = if sc { p.desk.sidechains.len() } else { routes(p).len() };
            if sc {
                p.desk.sidechains.retain(|x| !(x.0 == ch && x.1 == to));
            } else {
                if to == master(p) && !p.desk.unrouted.contains(&ch) {
                    p.desk.unrouted.push(ch.clone());
                }
                p.desk.sends.retain(|x| !(x.from == ch && x.to == to));
            }
            let after = if sc { p.desk.sidechains.len() } else { routes(p).len() };
            if after == n {
                return Err(err("not_found", format!("no {} from {ch} to {to}", if sc { "sidechain send" } else { "send" })));
            }
            Ok(json!({"from": ch, "to": to, "removed": true, "sidechain": sc}))
        }),
        "mixer.create_return" => {
            let ch = s(a, "channel");
            if let Err(e) = channel_ok(p, &ch) {
                return Some(Err(e));
            }
            let name = a["name"].as_str().unwrap_or("Return").to_string();
            let id = p.add_channel(&name);
            p.desk.buses.push(id.clone());
            p.desk.sends.push(FSend { from: ch.clone(), to: id.clone(), amount: a["amount"].as_f64().unwrap_or(1.0), pre_fader: a["pre_fader"] == true, enabled: true, pan: 0.0 });
            Ok(json!({"channel": id, "from": ch, "name": name}))
        }
        "mixer.sidechain_to" => send_args(p, a).map(|(ch, to)| {
            let (amount, tap) = (a["amount"].as_f64().unwrap_or(1.0), a["tap_point"].as_str().unwrap_or("post_fader").to_string());
            let created = !p.desk.sidechains.iter().any(|x| x.0 == ch && x.1 == to);
            p.desk.sidechains.retain(|x| !(x.0 == ch && x.1 == to));
            p.desk.sidechains.push((ch.clone(), to.clone(), amount, tap.clone()));
            json!({"from": ch, "to": to, "amount": amount, "tap_point": tap, "created": created, "deferred": false})
        }),
        "mixer.solo_mode" => {
            p.desk.solo_mode = Some(s(a, "mode"));
            Ok(json!({"mode": s(a, "mode")}))
        }
        "mixer.options" => {
            p.desk.pan_law = Some(s(a, "pan_law"));
            Ok(json!({"pan_law": s(a, "pan_law")}))
        }
        "mixer.snapshot_store" => snapshot_store(p, a),
        "mixer.snapshot_recall" => snapshot_recall(p, a),
        "mixer.snapshot_remove" => {
            let n = s(a, "name");
            let before = p.desk.snapshots.len();
            p.desk.snapshots.retain(|x| x.0 != n);
            if before == p.desk.snapshots.len() {
                return Some(Err(err("not_found", format!("no mixer snapshot '{n}'"))));
            }
            Ok(json!({"removed": n, "snapshots": p.desk.snapshots.iter().map(|x| json!({"name": x.0})).collect::<Vec<_>>()}))
        }
        "mixer.channel_eq" => channel_eq(p, a),
        _ if cmd.starts_with("vca.") => vca(p, cmd, a)?,
        _ => return None,
    })
}

fn send_get(p: &FProject, a: &Value) -> Result<(String, String), (&'static str, String)> {
    send_args(p, a)
}

fn send_to(p: &mut FProject, a: &Value) -> Reply {
    let (ch, to) = send_args(p, a)?;
    let exists = routes(p).iter().any(|x| x.from == ch && x.to == to);
    if !exists && (ch == to || reaches(p, &to, &ch)) {
        return Err(err("refused", format!("routing {ch} to {to} would close a feedback path (the mixer refuses it; feedback.enable turns on the cycle-permitted submode, which accepts the loop WITH PDC suspended for it)")));
    }
    own_master_route(p, &ch, &to);
    let bus = is_bus(p, &to);
    let created = !p.desk.sends.iter().any(|x| x.from == ch && x.to == to);
    if created {
        p.desk.sends.push(FSend { from: ch.clone(), to: to.clone(), amount: 1.0, pre_fader: bus, enabled: true, pan: 0.0 });
    }
    let x = find_send(p, &ch, &to)?;
    if let Some(v) = a["amount"].as_f64() {
        x.amount = v.max(0.0);
    }
    if let Some(v) = a["pre_fader"].as_bool() {
        x.pre_fader = v;
    }
    Ok(json!({"from": ch, "to": to, "amount": x.amount, "pre_fader": x.pre_fader, "created": created, "feedback": false, "pdc_suspended": false, "warning": ""}))
}

fn snapshot_store(p: &mut FProject, a: &Value) -> Reply {
    let n = s(a, "name");
    let r = routes(p);
    let chans: Vec<Value> = p.channels.iter().map(|c| json!({"channel": c.id, "volume": c.volume, "pan": c.pan, "muted": c.muted, "soloed": c.soloed,
        "sends": r.iter().filter(|x| x.from == c.id).map(|x| json!({"to": x.to, "amount": x.amount, "enabled": x.enabled, "pan": x.pan})).collect::<Vec<_>>()})).collect();
    let replaced = p.desk.snapshots.iter().any(|x| x.0 == n);
    p.desk.snapshots.retain(|x| x.0 != n);
    p.desk.snapshots.push((n.clone(), json!(chans)));
    Ok(json!({"name": n, "channels": chans.len(), "replaced": replaced, "snapshots": p.desk.snapshots.iter().map(|x| json!({"name": x.0})).collect::<Vec<_>>()}))
}

fn snapshot_recall(p: &mut FProject, a: &Value) -> Reply {
    let n = s(a, "name");
    let snap = p.desk.snapshots.iter().find(|x| x.0 == n).map(|x| x.1.clone()).ok_or_else(|| err("not_found", format!("no mixer snapshot '{n}'")))?;
    let parts: Vec<String> = a["parts"].as_array().map(|x| x.iter().filter_map(|v| v.as_str().map(String::from)).collect()).unwrap_or_else(|| ["volume", "pan", "mute", "solo", "sends"].map(String::from).to_vec());
    let (mut missing, mut done) = (0, 0);
    for c in snap.as_array().into_iter().flatten() {
        let Some(ch) = p.channels.iter_mut().find(|x| x.id == c["channel"].as_str().unwrap_or("")) else {
            missing += 1;
            continue;
        };
        done += 1;
        let has = |k: &str| parts.iter().any(|x| x == k);
        if has("volume") { ch.volume = c["volume"].as_f64().unwrap_or(1.0); }
        if has("pan") { ch.pan = c["pan"].as_f64().unwrap_or(0.0); }
        if has("mute") { ch.muted = c["muted"] == true; }
        if has("solo") { ch.soloed = c["soloed"] == true; }
    }
    Ok(json!({"name": n, "channels": done, "missing_channels": missing, "missing_sends": 0}))
}

fn channel_eq(p: &mut FProject, a: &Value) -> Reply {
    let ch = s(a, "channel");
    channel_ok(p, &ch)?;
    let mut e = p.desk.eq.iter().find(|x| x.0 == ch).map_or([0.0, 0.0, 1000.0, 0.0], |x| x.1);
    for (i, k) in ["low", "mid", "mid_freq", "high"].iter().enumerate() {
        if let Some(v) = a[*k].as_f64() {
            // As the engine (measured): out-of-range values are clamped without a word.
            e[i] = if *k == "mid_freq" { v.clamp(100.0, 10000.0) } else { v.clamp(-18.0, 18.0) };
        }
    }
    p.desk.eq.retain(|x| x.0 != ch);
    p.desk.eq.push((ch.clone(), e));
    Ok(json!({"channel": ch, "low": e[0], "mid": e[1], "mid_freq": e[2], "high": e[3]}))
}

fn vca(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if cmd == "vca.create" {
        let id = format!("vca-{}", p.desk.next_vca);
        p.desk.next_vca += 1;
        let v = FVca { id: id.clone(), name: a["name"].as_str().unwrap_or("Group").to_string(), volume: 1.0, muted: false, soloed: false, members: Vec::new() };
        let mut r = vca_json(&v);
        r["group"] = json!(id);
        p.desk.vcas.push(v);
        return Some(Ok(r));
    }
    let g = s(a, "group");
    let m = master(p);
    if !matches!(cmd, "vca.assign" | "vca.unassign" | "vca.set_gain" | "vca.set_mute" | "vca.set_solo" | "vca.rename" | "vca.remove") {
        return None;
    }
    let Some(i) = p.desk.vcas.iter().position(|v| v.id == g) else { return Some(Err(err("not_found", format!("no VCA group '{g}'")))) };
    let ch = s(a, "channel");
    let elsewhere = p.desk.vcas.iter().any(|v| v.id != g && v.members.contains(&ch));
    let known = p.channels.iter().any(|c| c.id == ch);
    let v = &mut p.desk.vcas[i];
    Some(Ok(match cmd {
        "vca.assign" if ch == m => return Some(Err(err("refused", "the master channel cannot be in a group".into()))),
        "vca.assign" if !known => return Some(Err(err("not_found", format!("no mixer channel '{ch}'")))),
        "vca.assign" if v.members.contains(&ch) || elsewhere => return Some(Err(err("refused", format!("{ch} is already in a group")))),
        "vca.assign" => { v.members.push(ch); vca_json(v) }
        "vca.unassign" if !v.members.contains(&ch) => return Some(Err(err("refused", format!("{ch} is not a member of {g}")))),
        "vca.unassign" => { v.members.retain(|x| *x != ch); vca_json(v) }
        "vca.set_gain" => { v.volume = a["gain"].as_f64().unwrap_or(1.0).clamp(0.0, 2.0); vca_json(v) }
        "vca.set_mute" => { v.muted = a["muted"] == true; vca_json(v) }
        "vca.set_solo" => { v.soloed = a["soloed"] == true; vca_json(v) }
        "vca.rename" if s(a, "name").is_empty() => return Some(Err(err("invalid_args", "a group's name cannot be empty".into()))),
        "vca.rename" => { v.name = s(a, "name"); vca_json(v) }
        _ => { let n = v.name.clone(); p.desk.vcas.remove(i); json!({"removed": g, "name": n, "group_count": p.desk.vcas.len()}) }
    }))
}
