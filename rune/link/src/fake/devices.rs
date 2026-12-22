//! The fake engine's device tools (W3): presets, A/B, replace, copy, chain presets and chain
//! operations, modulators, MIDI controller templates and soft takeover, manual delay, the plug-in
//! scan cache's quarantine and racks, in the real engine's shapes (measured 2026-11-29 on
//! `0.4.0-alpha.8823`). Journalled with the project (`FDesk::devices`), as the engine journals them.
//! Copied engine behaviour: `midi.learn_toggle` is refused in serve mode (a GUI mode); `plugin.delta`
//! and the scan's start/cancel are monitor and task state (no journal step, no event); the scan
//! itself is not simulated (`plugin.scan_status` reports `never`).

use serde_json::{Value, json};

use super::project::{FProject, Reply};

#[derive(Clone, Debug, PartialEq)]
pub struct FMod {
    pub id: String,
    pub name: String,
    pub rate: f64,
    pub shape: String,
    /// (channel, effect, parameter, depth).
    pub targets: Vec<(String, i64, String, f64)>,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FDevices {
    /// (plugin key, preset name, parameter values).
    pub presets: Vec<(String, String, Vec<f64>)>,
    /// Per device "target/plugin": (current slot, A, B).
    pub ab: Vec<(String, String, Option<Vec<f64>>, Option<Vec<f64>>)>,
    /// Chain presets: (name, devices as plugin keys with values).
    pub chains: Vec<(String, Vec<(String, Vec<f64>)>)>,
    pub mods: Vec<FMod>,
    pub next_mod: u64,
    pub templates: Vec<String>,
    pub offsets: Vec<(String, i64)>,
    pub quarantine: Vec<(String, String)>,
    /// Per channel: (extra chains' device counts, selected, macros (id, name, value)).
    pub racks: Vec<(String, Vec<Vec<super::mixer::FDevice>>, i64, Vec<(String, String, f64)>)>,
    pub next_macro: u64,
    /// W9: zones, split, macro targets, layer zones and drum racks (`racks.rs`).
    pub rackx: super::racks::FRacks,
}

fn s(a: &Value, k: &str) -> String {
    a[k].as_str().unwrap_or("").to_string()
}

fn nf(m: String) -> (&'static str, String) {
    ("not_found", m)
}

fn device<'a>(p: &'a FProject, a: &Value) -> Result<&'a super::mixer::FDevice, (&'static str, String)> {
    let (t, id) = (s(a, "target"), s(a, "plugin"));
    p.chains.get(&t).and_then(|c| c.iter().find(|d| d.id == id)).ok_or_else(|| nf(format!("no device '{id}' on '{t}'")))
}

fn values(d: &super::mixer::FDevice) -> Vec<f64> {
    d.params.iter().map(|x| x.value).collect()
}

fn set_values(p: &mut FProject, a: &Value, v: &[f64]) {
    let (t, id) = (s(a, "target"), s(a, "plugin"));
    if let Some(d) = p.chains.get_mut(&t).and_then(|c| c.iter_mut().find(|d| d.id == id)) {
        for (x, y) in d.params.iter_mut().zip(v) {
            x.value = *y;
        }
    }
}

fn mods_json(p: &FProject) -> Value {
    let m = &p.desk.devices.mods;
    json!({"max_modulators": 16, "max_targets_per_modulator": 8, "modulator_count": m.len(), "driving": m.iter().map(|x| x.targets.len()).sum::<usize>(),
        "modulators": m.iter().map(|x| json!({"id": x.id, "name": x.name, "source": {"rate": x.rate, "shape": x.shape, "min_rate": 0.01, "max_rate": 20.0, "phase": 0, "active": true, "unipolar": false},
            "target_count": x.targets.len(), "targets": x.targets.iter().enumerate().map(|(i, t)| json!({"index": i, "channel": t.0, "chain": 0, "effect": t.1, "parameter": t.2, "depth": t.3, "per_sample": super::studio::per_sample(p, &x.id, i), "resolved": true})).collect::<Vec<_>>()})).collect::<Vec<_>>()})
}

fn rack_json(p: &FProject, ch: &str) -> Value {
    let r = p.desk.devices.racks.iter().find(|r| r.0 == ch);
    let own = p.chains.get(ch).cloned().unwrap_or_default();
    let listed = |(i, l): (usize, &Vec<super::mixer::FDevice>)| json!({"chain": i, "devices": l.len(), "device_list": l.iter().enumerate().map(|(i, d)| super::mixer::device_json(d, i)).collect::<Vec<_>>()});
    let chains: Vec<Value> = std::iter::once(&own).chain(r.iter().flat_map(|r| r.1.iter())).enumerate().map(listed).collect();
    let macros: Vec<Value> = r.map(|r| r.3.iter().map(|m| json!({"macro": m.0, "name": m.1, "value": m.2, "target_count": 0, "targets": []})).collect()).unwrap_or_default();
    let mut v = json!({"channel": ch, "chain_count": chains.len(), "chains": chains, "selected": r.map_or(-1, |r| r.2), "macro_count": macros.len(), "macros": macros, "zone_count": 0, "zones": []});
    super::racks::extend(p, ch, &mut v);
    v
}

pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if let Some(r) = super::racks::read(p, cmd, a) {
        return Some(r);
    }
    let d = &p.desk.devices;
    Some(Ok(match cmd {
        "plugin.preset_list" => match device(p, a) {
            Ok(dev) => {
                let list: Vec<Value> = d.presets.iter().filter(|x| x.0 == dev.plugin).map(|x| json!({"name": x.1, "factory": false, "bytes": 511})).collect();
                json!({"plugin": dev.plugin, "count": list.len(), "presets": list})
            }
            Err(e) => return Some(Err(e)),
        },
        "plugin.ab" if a["action"] == "get" => {
            let k = format!("{}/{}", s(a, "target"), s(a, "plugin"));
            let e = d.ab.iter().find(|x| x.0 == k);
            json!({"current": e.map_or("a".to_string(), |x| x.1.clone()), "has_a": e.is_some_and(|x| x.2.is_some()), "has_b": e.is_some_and(|x| x.3.is_some())})
        }
        "chain.list" => json!({"count": d.chains.len(), "presets": d.chains.iter().map(|c| json!({"name": c.0, "device_count": c.1.len()})).collect::<Vec<_>>()}),
        "modulator.get_state" => mods_json(p),
        "controller.template_list" => json!({"count": d.templates.len(), "templates": d.templates.iter().map(|t| json!({"name": t, "bindings": 0, "resolvable": 0, "missing": []})).collect::<Vec<_>>()}),
        "plugin.scan_cache_get_state" => json!({"entry_count": 80, "last_scan": {"report": "plugin-scan: 80 file(s), 0 quarantined"}, "quarantine_count": d.quarantine.len(),
            "quarantine": d.quarantine.iter().map(|q| json!({"path": q.0, "reason": q.1, "file_exists": false})).collect::<Vec<_>>()}),
        "plugin.scan_status" => json!({"active": false, "outcome": "never", "done_files": 0, "total_files": 0, "progress": 0}),
        "rack.get_state" => rack_json(p, &s(a, "channel")),
        _ => return None,
    }))
}

/// Monitor and GUI-mode commands (no journal step, no event).
pub fn interface(cmd: &str, a: &Value) -> Option<Reply> {
    Some(match cmd {
        "plugin.delta" => Ok(json!({"on": a["on"].as_bool().unwrap_or(true), "plugin": a["plugin"], "target": a["target"]})),
        "midi.learn_toggle" => Err(("refused", "MIDI learn is a GUI mode and this instance was started without a GUI: there is no Edit > MIDI Learn action to arm.".into())),
        "plugin.scan_start" => Ok(json!({"started": true, "task_id": 1})),
        "plugin.scan_cancel" => Err(("refused", "no plug-in scan is running".into())),
        _ => return None,
    })
}

pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if let Some(r) = super::racks::edit(p, cmd, a) {
        return Some(r);
    }
    Some(match cmd {
        "plugin.preset_save" => device(p, a).map(|dev| (dev.plugin.clone(), values(dev))).map(|(k, v)| {
            let n = s(a, "name");
            p.desk.devices.presets.retain(|x| !(x.0 == k && x.1 == n));
            p.desk.devices.presets.push((k.clone(), n.clone(), v));
            json!({"name": format!("{n}.xpf"), "plugin": k})
        }),
        "plugin.preset_load" | "plugin.preset_remove" => device(p, a).map(|d| d.plugin.clone()).and_then(|k| {
            let n = s(a, "name");
            let found = p.desk.devices.presets.iter().find(|x| x.0 == k && x.1 == n).map(|x| x.2.clone()).ok_or_else(|| nf(format!("no preset '{n}' for {k}")))?;
            if cmd == "plugin.preset_load" {
                set_values(p, a, &found);
                Ok(json!({"plugin": k, "restored": true}))
            } else {
                p.desk.devices.presets.retain(|x| !(x.0 == k && x.1 == n));
                Ok(json!({"removed": n}))
            }
        }),
        "plugin.ab" => ab(p, a),
        "plugin.replace" => replace(p, a),
        "plugin.copy" => device(p, a).cloned().and_then(|d| {
            let to = s(a, "to");
            let id = p.next_id("fx");
            p.chains.entry(to.clone()).or_default().push(super::mixer::FDevice { id: id.clone(), ..d });
            Ok(json!({"to": to, "plugins": [id], "count": 1, "copies": [{"to": to, "plugins": [id]}]}))
        }),
        "chain.save" => {
            let list: Vec<(String, Vec<f64>)> = p.chains.get(&s(a, "target")).map(|c| c.iter().map(|d| (d.plugin.clone(), values(d))).collect()).unwrap_or_default();
            let n = s(a, "name");
            p.desk.devices.chains.retain(|x| x.0 != n);
            p.desk.devices.chains.push((n.clone(), list.clone()));
            Ok(json!({"name": n, "device_count": list.len()}))
        }
        "chain.apply" => {
            let n = s(a, "name");
            match p.desk.devices.chains.iter().find(|x| x.0 == n).cloned() {
                None => Err(nf(format!("no chain preset '{n}'"))),
                Some((_, list)) => {
                    let t = s(a, "target");
                    let old = p.chains.remove(&t).unwrap_or_default();
                    let src: Vec<super::mixer::FDevice> = p.chains.values().flatten().chain(old.iter()).cloned().collect();
                    let mut new = Vec::new();
                    for (k, v) in &list {
                        let Some(base) = src.iter().find(|d| d.plugin == *k).cloned() else { continue };
                        let mut d = super::mixer::FDevice { id: p.next_id("fx"), ..base };
                        for (x, y) in d.params.iter_mut().zip(v) { x.value = *y; }
                        new.push(d);
                    }
                    let count = new.len();
                    p.chains.insert(t.clone(), new);
                    Ok(json!({"name": n, "target": t, "device_count": count, "replaced": old.len()}))
                }
            }
        }
        // W19, measured on `build/zene-w8`: a file of the store under another name.
        "chain.rename" => {
            let (n, to) = (s(a, "name"), s(a, "to"));
            let list = &mut p.desk.devices.chains;
            let count = list.len();
            if to.is_empty() || to == ".." || to.contains('/') {
                return Some(Err(("invalid_args", format!("'{to}' is not a preset name: a bare file name without path separators is required"))));
            }
            if to != n && list.iter().any(|x| x.0 == to) {
                return Some(Err(("invalid_args", format!("the store already holds a chain preset called '{to}'; remove it or rename it first"))));
            }
            match list.iter_mut().find(|x| x.0 == n) {
                None => Err(nf(format!("no chain preset '{n}' in the store (/fake/workspace/presets/chainpresets/ holds {count})"))),
                Some(x) => {
                    x.0 = to.clone();
                    Ok(json!({"device_count": x.1.len(), "dir": "/fake/workspace/presets/chainpresets/", "name": n, "path": format!("/fake/workspace/presets/chainpresets/{to}.zcp"), "renamed_to": to}))
                }
            }
        }
        "chain.remove" => {
            let n = s(a, "name");
            let b = p.desk.devices.chains.len();
            p.desk.devices.chains.retain(|x| x.0 != n);
            if b == p.desk.devices.chains.len() { Err(nf(format!("no chain preset '{n}'"))) } else { Ok(json!({"removed": n, "remaining": p.desk.devices.chains.len()})) }
        }
        "chain.copy" => {
            let src = p.chains.get(&s(a, "target")).cloned().unwrap_or_default();
            let to = s(a, "to");
            let mut ids = Vec::new();
            let mut list = if a["replace"] == true { Vec::new() } else { p.chains.get(&to).cloned().unwrap_or_default() };
            for d in src {
                let id = p.next_id("fx");
                ids.push(id.clone());
                list.push(super::mixer::FDevice { id, ..d });
            }
            p.chains.insert(to.clone(), list);
            Ok(json!({"to": to, "plugins": ids, "count": ids.len()}))
        }
        "chain.bypass_all" | "chain.clean" => {
            let on = a["bypass"].as_bool().unwrap_or(true);
            let c = p.chains.entry(s(a, "target")).or_default();
            if cmd == "chain.clean" {
                let b = c.len();
                c.retain(|d| d.enabled);
                Ok(json!({"removed": b - c.len()}))
            } else {
                c.iter_mut().for_each(|d| d.enabled = !on);
                Ok(json!({"bypassed": on, "devices": c.len()}))
            }
        }
        "modulator.create" => {
            let id = format!("modulator-{}", p.desk.devices.next_mod);
            p.desk.devices.next_mod += 1;
            p.desk.devices.mods.push(FMod { id: id.clone(), name: a["name"].as_str().unwrap_or("LFO").into(), rate: a["rate"].as_f64().unwrap_or(1.0), shape: a["shape"].as_str().unwrap_or("sine").into(), targets: Vec::new() });
            let mut v = mods_json(p);
            v["modulator"] = json!(id);
            Ok(v)
        }
        c if c.starts_with("modulator.") => modulator(p, c, a),
        "controller.template_save" => {
            let n = s(a, "name");
            if !p.desk.devices.templates.contains(&n) { p.desk.devices.templates.push(n.clone()); }
            Ok(json!({"name": n, "bindings": 0}))
        }
        "controller.template_apply" => if p.desk.devices.templates.contains(&s(a, "name")) { Ok(json!({"name": s(a, "name"), "bound": 0, "skipped": 0, "missing": []})) } else { Err(nf(format!("no mapping template '{}'", s(a, "name")))) },
        "controller.template_delete" => {
            let n = s(a, "name");
            let had = p.desk.devices.templates.contains(&n);
            p.desk.devices.templates.retain(|x| *x != n);
            Ok(json!({"name": n, "removed": had}))
        }
        "pdc.set_offset" => {
            let (t, v) = (s(a, "target"), a["offset_samples"].as_i64().unwrap_or(0));
            if !(-8192..=8192).contains(&v) { return Some(Err(("invalid_args", format!("offset_samples {v} is outside -8192..8192")))); }
            p.desk.devices.offsets.retain(|x| x.0 != t);
            p.desk.devices.offsets.push((t.clone(), v));
            Ok(json!({"target": t, "offset_samples": v}))
        }
        "plugin.scan_cache_quarantine_add" => {
            let path = s(a, "path");
            p.desk.devices.quarantine.retain(|q| q.0 != path);
            p.desk.devices.quarantine.push((path.clone(), s(a, "reason")));
            Ok(json!({"action": "added", "path": path, "quarantined": true, "note": "a quarantine entry takes effect on the NEXT scan: run plugin.rescan"}))
        }
        "plugin.scan_cache_quarantine_remove" => {
            let path = s(a, "path");
            p.desk.devices.quarantine.retain(|q| q.0 != path);
            Ok(json!({"action": "removed", "path": path, "quarantined": false}))
        }
        c if c.starts_with("rack.") => rack(p, c, a)?,
        _ => return None,
    })
}

fn ab(p: &mut FProject, a: &Value) -> Reply {
    let cur = values(device(p, a)?);
    let k = format!("{}/{}", s(a, "target"), s(a, "plugin"));
    let ab = &mut p.desk.devices.ab;
    if !ab.iter().any(|x| x.0 == k) {
        ab.push((k.clone(), "a".into(), None, None));
    }
    let e = ab.iter_mut().find(|x| x.0 == k).unwrap();
    let mut recall = None;
    match a["action"].as_str().unwrap_or("") {
        "store" => if a["slot"] == "b" { e.3 = Some(cur) } else { e.2 = Some(cur) },
        "recall" => recall = if a["slot"] == "b" { e.3.clone() } else { e.2.clone() },
        "toggle" => {
            if e.1 == "a" { e.2 = Some(cur.clone()); e.1 = "b".into(); recall = e.3.clone(); if e.3.is_none() { e.3 = Some(cur); } }
            else { e.3 = Some(cur.clone()); e.1 = "a".into(); recall = e.2.clone(); }
        }
        x => return Err(("invalid_args", format!("action '{x}' is not get, store, recall or toggle"))),
    }
    let r = json!({"current": e.1, "has_a": e.2.is_some(), "has_b": e.3.is_some()});
    if let Some(v) = recall { set_values(p, a, &v); }
    Ok(r)
}

fn replace(p: &mut FProject, a: &Value) -> Reply {
    let (t, old) = (s(a, "target"), s(a, "plugin"));
    let pos = p.chains.get(&t).and_then(|c| c.iter().position(|d| d.id == old)).ok_or_else(|| nf(format!("no device '{old}' on '{t}'")))?;
    let r = super::mixer::edit(p, "plugin.load", &json!({"target": t, "device": a["device"]})).unwrap_or_else(|| Err(nf("no plugin.load".into())))?;
    let c = p.chains.get_mut(&t).unwrap();
    let new = c.pop().unwrap();
    let id = new.id.clone();
    c[pos] = new;
    let _ = r;
    Ok(json!({"target": t, "plugin": id, "device": a["device"], "index": pos}))
}

fn modulator(p: &mut FProject, cmd: &str, a: &Value) -> Reply {
    let id = s(a, "modulator");
    let m = p.desk.devices.mods.iter_mut().find(|m| m.id == id).ok_or_else(|| nf(format!("no modulator '{id}'")))?;
    let ix = a["target"].as_i64().unwrap_or(-1);
    match cmd {
        "modulator.rate_set" => {
            if let Some(r) = a["rate"].as_f64() {
                if !(0.01..=20.0).contains(&r) { return Err(("invalid_args", format!("rate {r} is outside 0.01..20 Hz"))); }
                m.rate = r;
            }
            if let Some(sh) = a["shape"].as_str() { m.shape = sh.into(); }
        }
        "modulator.target_set" => m.targets.push((s(a, "channel"), a["effect"].as_i64().unwrap_or(0), s(a, "parameter"), a["depth"].as_f64().unwrap_or(0.5))),
        "modulator.depth_set" => match m.targets.get_mut(ix.max(0) as usize).filter(|_| ix >= 0) {
            Some(t) => t.3 = a["depth"].as_f64().unwrap_or(0.0).clamp(-1.0, 1.0),
            None => return Err(nf(format!("no target {ix} on {id}"))),
        },
        "modulator.target_remove" if ix >= 0 && (ix as usize) < m.targets.len() => { m.targets.remove(ix as usize); }
        "modulator.target_remove" => return Err(nf(format!("no target {ix} on {id}"))),
        "modulator.remove" => p.desk.devices.mods.retain(|m| m.id != id),
        _ => return Err(nf(format!("no command '{cmd}'"))),
    }
    Ok(mods_json(p))
}

fn rack(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let ch = s(a, "channel");
    if !p.channels.iter().any(|c| c.id == ch) {
        return Some(Err(nf(format!("no mixer channel '{ch}'"))));
    }
    if !p.desk.devices.racks.iter().any(|r| r.0 == ch) {
        p.desk.devices.racks.push((ch.clone(), Vec::new(), -1, Vec::new()));
    }
    let next = p.desk.devices.next_macro;
    let r = p.desk.devices.racks.iter_mut().find(|r| r.0 == ch).unwrap();
    match cmd {
        "rack.add_chain" => r.1.push(Vec::new()),
        "rack.set_selected" => r.2 = a["chain"].as_i64().unwrap_or(-1),
        "rack.macro_add" => { r.3.push((format!("macro-{next}"), s(a, "name"), a["value"].as_f64().unwrap_or(0.0))); p.desk.devices.next_macro += 1; }
        "rack.macro_set" => match r.3.iter_mut().find(|m| m.0 == s(a, "macro")) {
            Some(m) => m.2 = a["value"].as_f64().unwrap_or(0.0).clamp(0.0, 1.0),
            None => return Some(Err(nf(format!("no macro '{}'", s(a, "macro"))))),
        },
        "rack.macro_remove" => r.3.retain(|m| m.0 != s(a, "macro")),
        _ => return None,
    }
    Some(Ok(rack_json(p, &ch)))
}
