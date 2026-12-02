//! The fake engine's plug-in hosting (`oop.get_state`, `oop.set_mode`, `oop.restart`; wave 3, W9), as
//! measured on the real engine (`0.4.0-alpha.8831`, W9 probes p32, p33 and `repro_hosting_mode.py`):
//!
//! - `oop.get_state` lists every chain: a channel's or track's effects under `devices` (each
//!   `{device: fx-<n>, plugin, label, hosting}`) and an instrument track's instrument under
//!   `instrument` (`device: inst`).
//! - Of the built-ins only ZynAddSubFX ships a client executable: it can choose its mode
//!   (`can_choose_mode`, `can_restart`). `oop.set_mode` to `separate-process` starts the client (one
//!   undo step, `changed: true`; the same mode again `changed: false` and no step); back to
//!   `in-process` the engine reports the state `client-exited` (not `in-process`: mirrored).
//!   `oop.restart` restarts a running client (`restarted: true`, a new process id; no undo step) and
//!   answers `restarted: false` when none runs.
//! - Every other device is refused, in the engine's sentence.

use serde_json::{Value, json};

use super::project::{FProject, Reply};

const ZYN: &str = "zynaddsubfx";
const ZYN_WHY: &str = "this build ships BOTH implementations for this family - the in-process synth (LocalZynAddSubFx, the default) and the client executable RemoteZynAddSubFx - so running an instance in a separate process is a per-instance choice (the `separateprocess` attribute, driven by oop.set_mode)";

fn no_client(plugin: &str) -> String {
    format!("'{plugin}' is not in this build's out-of-process family table and ships no client executable, so an instance of it runs in this process")
}

/// The hosting object of a device of `plugin`; `host`: its (state, client process id) when chosen.
fn hosting(plugin: &str, host: Option<&(String, String, i64)>) -> Value {
    if plugin == ZYN {
        let (state, pid) = host.map_or(("in-process".to_string(), 0), |h| (h.1.clone(), h.2));
        return json!({"can_choose_mode": true, "can_restart": true, "client": "RemoteZynAddSubFx", "client_process_id": pid, "refused": false, "refused_reason": "", "state": state,
            "family": {"availability": "client-available", "client": "RemoteZynAddSubFx", "key": ZYN, "label": "ZynAddSubFx", "reason": ZYN_WHY}});
    }
    json!({"can_choose_mode": false, "can_restart": false, "client": "", "client_process_id": 0, "refused": true, "refused_reason": no_client(plugin), "state": "refused-no-client",
        "family": {"availability": "no-client", "client": "", "key": plugin, "label": plugin, "reason": no_client(plugin)}})
}

fn host<'a>(p: &'a FProject, key: &str) -> Option<&'a (String, String, i64)> {
    p.desk.devices.rackx.hosted.iter().find(|h| h.0 == key)
}

pub fn state(p: &FProject) -> Value {
    let devices = |t: &str| -> Vec<Value> {
        p.chains.get(t).into_iter().flatten().map(|d| json!({"device": d.id, "kind": "effect", "label": d.name, "plugin": d.plugin, "target": t, "hosting": hosting(&d.plugin, None)})).collect()
    };
    let mut chains = Vec::new();
    for t in p.tracks.iter().filter(|t| t.kind == "instrument" || p.chains.get(&t.id).is_some_and(|c| !c.is_empty())) {
        let devs = devices(&t.id);
        let mut c = json!({"id": t.id, "kind": "track", "type": t.kind, "count": devs.len(), "devices": devs});
        if t.kind == "instrument" {
            let (plugin, label) = p.instruments.get(&t.id).map_or(("tripleoscillator".to_string(), "TripleOscillator".to_string()), |i| (i.plugin.clone(), i.name.clone()));
            c["instrument"] = json!({"device": "inst", "kind": "instrument", "label": label, "plugin": plugin, "target": t.id, "hosting": hosting(&plugin, host(p, &t.id))});
        }
        chains.push(c);
    }
    for ch in p.channels.iter().filter(|c| p.chains.get(&c.id).is_some_and(|x| !x.is_empty())) {
        let devs = devices(&ch.id);
        chains.push(json!({"id": ch.id, "kind": "channel", "type": "channel", "count": devs.len(), "devices": devs}));
    }
    json!({"bounds": {"max_crashes_per_client": 3}, "chains": chains})
}

/// The addressed device: (key for the chosen-host list, plug-in, label), or the engine's refusal.
fn device(p: &FProject, a: &Value) -> Result<(String, String, String), (&'static str, String)> {
    let (t, id) = (a["target"].as_str().unwrap_or("").to_string(), a["plugin"].as_str().unwrap_or("").to_string());
    if id == "inst" {
        let i = p.instruments.get(&t).ok_or(("not_found", format!("target {t} carries no instrument")))?;
        return Ok((t, i.plugin.clone(), i.name.clone()));
    }
    let d = p.chains.get(&t).and_then(|c| c.iter().find(|d| d.id == id)).ok_or(("not_found", format!("no device '{id}' on '{t}'")))?;
    Ok((format!("{t}/{id}"), d.plugin.clone(), d.name.clone()))
}

pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if !matches!(cmd, "oop.set_mode" | "oop.restart") {
        return None;
    }
    let (key, plugin, label) = match device(p, a) {
        Ok(x) => x,
        Err(e) => return Some(Err(e)),
    };
    let at = format!("{}/{}", a["target"].as_str().unwrap_or(""), a["plugin"].as_str().unwrap_or(""));
    if plugin != ZYN {
        return Some(Err(("refused", format!("{cmd}: {label} ({at}) cannot run in a separate process in this build: {}. The device keeps running in this process - nothing was changed", no_client(&plugin)))));
    }
    let running = host(p, &key).is_some_and(|h| h.1 == "separate-process");
    let pid = host(p, &key).map_or(4200, |h| h.2.max(4200));
    let list = &mut p.desk.devices.rackx.hosted;
    Some(if cmd == "oop.restart" {
        if running {
            list.retain(|h| h.0 != key);
            list.push((key.clone(), "separate-process".into(), pid + 1));
        }
        Ok(json!({"device": a["plugin"], "restarted": running, "hosting": hosting(&plugin, list.iter().find(|h| h.0 == key))}))
    } else {
        let mode = a["mode"].as_str().unwrap_or("");
        if !["in-process", "separate-process"].contains(&mode) {
            return Some(Err(("invalid_args", format!("oop.set_mode: 'mode' must be 'in-process' or 'separate-process' (got '{mode}')"))));
        }
        let want = mode == "separate-process";
        if want != running {
            list.retain(|h| h.0 != key);
            list.push(if want { (key.clone(), "separate-process".into(), pid + 1) } else { (key.clone(), "client-exited".into(), 0) });
        }
        Ok(json!({"changed": want != running, "device": a["plugin"], "hosting": hosting(&plugin, list.iter().find(|h| h.0 == key))}))
    })
}
