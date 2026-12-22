//! The fake engine's racks beyond W3's chains and macros (wave 3, W9): key/velocity zones, the input
//! split, wrapping devices into a parallel chain, removing a chain, macro targets and the macro pair
//! (the XY pad's command), a channel received into a chain, the chain's patcher state, the
//! instrument layer rack's zones, and drum racks. Every shape and every refusal below was measured
//! on the real engine (`0.4.0-alpha.8831+d3a1a8e`, W9 probes p1, p6, p8, p9 in the W9 scratch folder):
//!
//! - A zone's velocity range is 0..200, its keys 0..127; zones are addressed by position
//!   (`zone-<i>`, renumbered on removal); a zone names a chain of the rack.
//! - `rack.split` refuses a rack of one chain; `bands` keeps one crossover fewer than the chains;
//!   the split applies only while the rack routes in parallel (`selected` -1).
//! - `rack.macro_set_pair` refuses one macro named twice; macros are 0..1.
//! - `patcher.get_state` / `patcher.set_wiring`: see `patcher.rs`.
//! - A drum pad's default key is `min(127, 36 + pads)`, so it may repeat a key (measured).

use serde_json::{Value, json};

use super::project::{FProject, Reply};

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FRacks {
    /// Per channel: its zones' states, in order.
    pub zones: Vec<(String, Vec<Value>)>,
    /// Per channel: (mode, crossovers).
    pub split: Vec<(String, String, Vec<f64>)>,
    /// Per (channel, macro): its targets.
    pub targets: Vec<(String, String, Vec<Value>)>,
    /// Per instrument track: its layer zones.
    pub layer_zones: Vec<(String, Vec<Value>)>,
    /// Drum racks: (folder, name, bus, pads).
    pub drums: Vec<(String, String, String, Vec<Value>)>,
    /// Folded device cards ("target/plugin").
    pub folded: Vec<String>,
    /// W9 device options, instrument note delays and opened instrument files (`options.rs`).
    pub options: Vec<super::options::FOptions>,
    pub delays: Vec<(String, i64)>,
    pub files: Vec<(String, String)>,
    /// Layer instruments whose parameters were set: (track/layer, device) (`layers.rs`).
    pub layer_devs: Vec<(String, super::mixer::FDevice)>,
    /// Devices whose hosting was chosen: (key, state, client process id) (`hosting.rs`).
    pub hosted: Vec<(String, String, i64)>,
    /// Authored chain wirings (`patcher.rs`).
    pub wirings: Vec<super::patcher::FWiring>,
}

pub const NOT_ROUTED: &str = "this chain does not render through its routing graph, so there is no wiring to replace: the graph is built for a chain whose effects have no audio-ports model, and it is empty when the chain has no effects, when the block size is not known yet, or when a device routes its own audio ports (an audio-plugin device) - such a chain keeps its plain effect loop (EffectChain::rebuildRoutingGraph)";

fn s(a: &Value, k: &str) -> String {
    a[k].as_str().unwrap_or("").to_string()
}

fn bad(m: String) -> (&'static str, String) {
    ("invalid_args", m)
}

fn entry<'a, T: Default>(v: &'a mut Vec<(String, T)>, k: &str) -> &'a mut T {
    if !v.iter().any(|x| x.0 == k) {
        v.push((k.to_string(), T::default()));
    }
    &mut v.iter_mut().find(|x| x.0 == k).unwrap().1
}

fn racks(p: &FProject) -> &FRacks {
    &p.desk.devices.rackx
}

/// The number of chains of a channel's rack (its own chain and the parallel ones).
fn chain_count(p: &FProject, ch: &str) -> usize {
    1 + p.desk.devices.racks.iter().find(|r| r.0 == ch).map_or(0, |r| r.1.len())
}

/// The parts of `rack.get_state` this module owns: zones, split, routed and macro targets.
pub fn extend(p: &FProject, ch: &str, v: &mut Value) {
    let zones = racks(p).zones.iter().find(|z| z.0 == ch).map(|z| z.1.clone()).unwrap_or_default();
    let n = chain_count(p, ch);
    let sel = v["selected"].as_i64().unwrap_or(-1);
    let (mode, xo) = racks(p).split.iter().find(|x| x.0 == ch).map_or(("none".to_string(), Vec::new()), |x| (x.1.clone(), x.2.clone()));
    v["zone_count"] = json!(zones.len());
    v["zones"] = json!(zones);
    v["routed"] = if n < 2 { json!([]) } else if sel < 0 { json!((0..n).collect::<Vec<_>>()) } else { json!([sel]) };
    v["split"] = json!({"mode": mode, "crossovers": xo, "applies": mode != "none" && sel < 0 && n > 1});
    for m in v["macros"].as_array_mut().into_iter().flatten() {
        let id = m["macro"].as_str().unwrap_or("").to_string();
        let t = racks(p).targets.iter().find(|x| x.0 == ch && x.1 == id).map(|x| x.2.clone()).unwrap_or_default();
        m["target_count"] = json!(t.len());
        m["targets"] = json!(t);
    }
}

fn range(a: &Value, lo: &str, hi: &str, max: i64, what: &str) -> Result<(i64, i64), (&'static str, String)> {
    let (l, h) = (a[lo].as_i64().unwrap_or(0), a[hi].as_i64().unwrap_or(max));
    for (k, v) in [(lo, l), (hi, h)] {
        if v > max {
            return Err(bad(format!("{k}: {v} is above the maximum {max}")));
        }
        if v < 0 {
            return Err(bad(format!("{k}: {v} is below the minimum 0")));
        }
    }
    if l > h {
        return Err(bad(format!("{what} range {l}..{h} is not inside 0..{max}")));
    }
    Ok((l, h))
}

fn zone_add(p: &mut FProject, a: &Value) -> Reply {
    let ch = s(a, "channel");
    let n = chain_count(p, &ch);
    let c = a["chain"].as_i64().unwrap_or(-1);
    if c < 0 || c as usize >= n {
        return Err(bad(format!("'chain' {c} is not a chain of this rack (0..{})", n - 1)));
    }
    let (lk, hk) = range(a, "low_key", "high_key", 127, "key")?;
    let (lv, hv) = range(a, "low_velocity", "high_velocity", 200, "velocity")?;
    let zones = entry(&mut p.desk.devices.rackx.zones, &ch);
    let id = format!("zone-{}", zones.len());
    let z = json!({"zone": id, "chain": c, "low_key": lk, "high_key": hk, "low_velocity": lv, "high_velocity": hv, "sample": a["sample"].as_str().unwrap_or(""), "sample_frames": 0, "sample_loaded": false});
    zones.push(z.clone());
    Ok(json!({"channel": ch, "zone": id, "zone_count": zones.len(), "zone_state": z}))
}

/// Remove `zone-<i>` from a list and number the rest again; the error names the list's range.
fn remove_zone(list: &mut Vec<Value>, id: &str, what: &str) -> Result<(), (&'static str, String)> {
    let i = id.strip_prefix("zone-").and_then(|x| x.parse::<usize>().ok()).filter(|i| *i < list.len());
    let Some(i) = i else {
        return Err(("not_found", format!("'{id}' is not a zone of this {what} (it has {}, zone-0..zone-{})", list.len(), list.len() as i64 - 1)));
    };
    list.remove(i);
    for (k, z) in list.iter_mut().enumerate() {
        z["zone"] = json!(format!("zone-{k}"));
    }
    Ok(())
}

fn split(p: &mut FProject, a: &Value) -> Reply {
    let ch = s(a, "channel");
    let n = chain_count(p, &ch);
    if a.get("mode").is_some() {
        let mode = s(a, "mode");
        if mode != "none" && n < 2 {
            return Err(("refused", format!("a split divides the input between the rack's chains: {ch} has one - add a parallel chain first")));
        }
        let mut xo: Vec<f64> = a["crossovers"].as_array().into_iter().flatten().filter_map(Value::as_f64).collect();
        xo.sort_by(f64::total_cmp);
        xo.truncate(n.saturating_sub(1));
        let x = p.desk.devices.rackx.split.iter_mut().find(|x| x.0 == ch);
        match x {
            Some(x) => { x.1 = mode; if mode_bands(&x.1) && !xo.is_empty() { x.2 = xo; } }
            None => p.desk.devices.rackx.split.push((ch.clone(), mode, xo)),
        }
    }
    let mut v = json!({"selected": p.desk.devices.racks.iter().find(|r| r.0 == ch).map_or(-1, |r| r.2)});
    extend(p, &ch, &mut v);
    let sp = v["split"].clone();
    Ok(json!({"channel": ch, "chains": n, "mode": sp["mode"], "crossovers": sp["crossovers"], "applies": sp["applies"]}))
}

fn mode_bands(m: &str) -> bool {
    m == "bands"
}

fn macro_ok(p: &FProject, ch: &str, id: &str) -> Result<(), (&'static str, String)> {
    let ms: Vec<String> = p.desk.devices.racks.iter().find(|r| r.0 == ch).map(|r| r.3.iter().map(|m| m.0.clone()).collect()).unwrap_or_default();
    if ms.iter().any(|m| m == id) { Ok(()) } else { Err(("not_found", format!("'{id}' is not a macro of this rack (it has {}, macro-0..macro-{})", ms.len(), ms.len() as i64 - 1))) }
}

fn set_macro(p: &mut FProject, ch: &str, id: &str, v: f64) {
    if let Some(m) = p.desk.devices.racks.iter_mut().find(|r| r.0 == ch).and_then(|r| r.3.iter_mut().find(|m| m.0 == id)) {
        m.2 = v;
    }
}

fn unit(a: &Value, k: &str) -> Result<f64, (&'static str, String)> {
    let v = a[k].as_f64().unwrap_or(0.0);
    if v > 1.0 { return Err(bad(format!("{k}: {v} is above the maximum 1"))); }
    if v < 0.0 { return Err(bad(format!("{k}: {v} is below the minimum 0"))); }
    Ok(v)
}

fn pair(p: &mut FProject, a: &Value) -> Reply {
    let (ch, x, y) = (s(a, "channel"), s(a, "x_macro"), s(a, "y_macro"));
    if x == y {
        return Err(bad("'x_macro' and 'y_macro' name the same macro; set one macro with rack.macro_set".into()));
    }
    macro_ok(p, &ch, &x)?;
    macro_ok(p, &ch, &y)?;
    let (xv, yv) = (unit(a, "x_value")?, unit(a, "y_value")?);
    set_macro(p, &ch, &x, xv);
    set_macro(p, &ch, &y, yv);
    let one = |m: &str, v: f64| json!({"macro": m, "value": v, "applied": 0, "skipped": 0, "writes": []});
    Ok(json!({"channel": ch, "x": one(&x, xv), "y": one(&y, yv)}))
}

fn target_add(p: &mut FProject, a: &Value) -> Reply {
    let (ch, m) = (s(a, "channel"), s(a, "macro"));
    macro_ok(p, &ch, &m)?;
    let (c, fx, par) = (a["chain"].as_i64().unwrap_or(0), a["effect"].as_i64().unwrap_or(0), s(a, "parameter"));
    let dev = if c == 0 { p.chains.get(&ch).and_then(|l| l.get(fx.max(0) as usize)) } else { None };
    let Some(dev) = dev else { return Err(bad(format!("chain {c} of {ch} has no device {fx}"))) };
    if !dev.params.iter().any(|x| x.name == par) {
        let names: Vec<String> = dev.params.iter().map(|x| x.name.clone()).collect();
        return Err(bad(format!("'{par}' does not resolve to a parameter: '{par}' is not a parameter of this device ({} parameters: {})", names.len(), names.join(", "))));
    }
    let list = &mut p.desk.devices.rackx.targets;
    if !list.iter().any(|x| x.0 == ch && x.1 == m) { list.push((ch.clone(), m.clone(), Vec::new())); }
    let t = &mut list.iter_mut().find(|x| x.0 == ch && x.1 == m).unwrap().2;
    t.push(json!({"chain": c, "effect": fx, "parameter": par, "low": a["low"].as_f64().unwrap_or(0.0), "high": a["high"].as_f64().unwrap_or(1.0), "curve": a["curve"].as_f64().unwrap_or(0.0), "index": t.len()}));
    Ok(json!({"channel": ch, "macro": m, "target_count": t.len(), "target_index": t.len() - 1}))
}

fn target_remove(p: &mut FProject, a: &Value) -> Reply {
    let (ch, m, i) = (s(a, "channel"), s(a, "macro"), a["target"].as_i64().unwrap_or(-1));
    macro_ok(p, &ch, &m)?;
    let t = p.desk.devices.rackx.targets.iter_mut().find(|x| x.0 == ch && x.1 == m).map(|x| &mut x.2);
    let n = t.as_ref().map_or(0, |t| t.len());
    match t {
        Some(t) if i >= 0 && (i as usize) < n => {
            t.remove(i as usize);
            for (k, x) in t.iter_mut().enumerate() { x["index"] = json!(k); }
            Ok(json!({"channel": ch, "macro": m, "target_count": n - 1}))
        }
        _ => Err(("not_found", format!("macro {m} has no target {i} (it has {n})"))),
    }
}

/// The rack's devices beyond what W3's tuple keeps: wrap, remove chain, a device loaded into a chain.
fn chains(p: &mut FProject, cmd: &str, a: &Value) -> Reply {
    let ch = s(a, "channel");
    let n = chain_count(p, &ch);
    if !p.desk.devices.racks.iter().any(|r| r.0 == ch) {
        p.desk.devices.racks.push((ch.clone(), Vec::new(), -1, Vec::new()));
    }
    match cmd {
        "rack.remove_chain" => {
            let c = a["chain"].as_i64().unwrap_or(-1);
            if c == 0 { return Err(("refused", "chain 0 is the channel's own effect chain: it is removed with the channel, not from the rack".into())); }
            if c < 0 || c as usize >= n { return Err(bad(format!("'chain' {c} is not a chain of this rack (0..{})", n - 1))); }
            let r = p.desk.devices.racks.iter_mut().find(|r| r.0 == ch).unwrap();
            r.1.remove(c as usize - 1);
            if r.2 >= c { r.2 = -1; }
            Ok(json!({"channel": ch, "removed": c, "chain_count": n - 1}))
        }
        _ => {
            // rack.wrap: the named devices (every device when none is named) move into a new chain.
            let own = p.chains.get(&ch).cloned().unwrap_or_default();
            let names: Vec<String> = a["plugins"].as_array().map(|l| l.iter().filter_map(|x| x.as_str().map(String::from)).collect()).unwrap_or_else(|| own.iter().map(|d| d.id.clone()).collect());
            if let Some(m) = names.iter().find(|x| !own.iter().any(|d| d.id == **x)) {
                return Err(("not_found", format!("no device {m} on {ch} (its own chain carries {})", own.len())));
            }
            let mut ids = Vec::new();
            let mut moved = Vec::new();
            for d in own.iter().filter(|d| names.contains(&d.id)) {
                let id = p.next_id("fx");
                ids.push(id.clone());
                moved.push(super::mixer::FDevice { id, ..d.clone() });
            }
            p.chains.entry(ch.clone()).or_default().retain(|d| !names.contains(&d.id));
            let all = a.get("plugins").is_none();
            let r = p.desk.devices.racks.iter_mut().find(|r| r.0 == ch).unwrap();
            r.1.push(moved);
            if all { r.2 = r.1.len() as i64; }
            Ok(json!({"channel": ch, "chain": r.1.len(), "plugins": ids, "selected": r.2}))
        }
    }
}

/// A known pad sample (the real engine decodes the file; the fake takes any path the test names
/// that ends in an audio extension and does not start with `/nope`).
fn sample_ok(path: &str, pad: usize) -> Result<(), (&'static str, String)> {
    let audio = [".wav", ".ogg", ".flac", ".aif", ".aiff", ".mp3"].iter().any(|e| path.to_lowercase().ends_with(e));
    if !audio || path.starts_with("/nope") { Err(("not_found", format!("pad {pad}: no sample file '{path}'"))) } else { Ok(()) }
}

fn pad_json(track: &str, name: &str, sample: &str, key: i64, channel: &str, bus: &str) -> Value {
    json!({"track": track, "name": name, "sample": sample, "key": key, "channel": channel, "sends_to": bus, "chain": [], "chain_shared": false,
        "playback": {"amp": 100, "attack": 0, "end": 1, "interpolation": 1, "loop": 0, "loop_start": 0, "release": 3, "reversed": false, "start": 0, "stutter": false, "voice_limit": 64}})
}

fn base(path: &str) -> String {
    let f = path.rsplit('/').next().unwrap_or(path);
    f.rsplit_once('.').map_or(f, |x| x.0).to_string()
}

fn add_pad(p: &mut FProject, bus: &str, pad: &Value, i: usize) -> Result<Value, (&'static str, String)> {
    let sample = s(pad, "sample");
    sample_ok(&sample, i)?;
    let name = pad["name"].as_str().filter(|n| !n.is_empty()).map(String::from).unwrap_or_else(|| base(&sample));
    let key = pad["key"].as_i64().unwrap_or((36 + i as i64).min(127));
    if !(0..=127).contains(&key) { return Err(bad(format!("key: {key} is outside 0..127"))); }
    let t = p.add_track("instrument", &name);
    let ch = p.tracks.iter().find(|x| x.id == t).and_then(|x| x.channel.clone()).unwrap_or_default();
    Ok(pad_json(&t, &name, &sample, key, &ch, bus))
}

fn drums(p: &mut FProject, cmd: &str, a: &Value) -> Reply {
    match cmd {
        "track.drum_rack" => {
            let list = a["pads"].as_array().cloned().unwrap_or_default();
            if list.is_empty() || list.len() > 64 { return Err(bad("'pads' needs 1..64 pads".into())); }
            for (i, x) in list.iter().enumerate() { sample_ok(&s(x, "sample"), i)?; }
            let name = a["name"].as_str().unwrap_or("Drum Rack").to_string();
            let bus = p.add_channel(&name);
            let mut pads = Vec::new();
            for (i, x) in list.iter().enumerate() { pads.push(add_pad(p, &bus, x, i)?); }
            let folder = p.add_track("folder", &name);
            let mut tracks: Vec<Value> = pads.iter().map(|x| x["track"].clone()).collect();
            tracks.push(json!(folder));
            let mut chans = vec![json!(bus)];
            chans.extend(pads.iter().map(|x| x["channel"].clone()));
            p.desk.devices.rackx.drums.push((folder.clone(), name, bus.clone(), pads));
            Ok(json!({"folder": folder, "tracks": tracks, "bus": bus, "channels": chans}))
        }
        "track.drum_rack_pad_add" => {
            let f = s(a, "track");
            let Some(i) = p.desk.devices.rackx.drums.iter().position(|d| d.0 == f) else { return Err(bad(format!("{f} is not a folder track (a drum rack is one)"))) };
            let (bus, n) = (p.desk.devices.rackx.drums[i].2.clone(), p.desk.devices.rackx.drums[i].3.len());
            if n >= 64 { return Err(("refused", "a drum rack holds at most 64 pads".into())); }
            let pad = add_pad(p, &bus, a, n)?;
            p.desk.devices.rackx.drums[i].3.push(pad.clone());
            Ok(pad)
        }
        _ => {
            let t = s(a, "track");
            let Some(pad) = p.desk.devices.rackx.drums.iter_mut().flat_map(|d| d.3.iter_mut()).find(|x| x["track"] == t.as_str()) else { return Err(bad(format!("{t} is not a drum pad"))) };
            if let Some(smp) = a["sample"].as_str() {
                sample_ok(smp, 0)?;
                pad["sample"] = json!(smp);
            }
            if let Some(n) = a["name"].as_str() {
                if n.is_empty() { return Err(bad("'name' is empty".into())); }
                pad["name"] = json!(n);
            }
            if let Some(k) = a["key"].as_i64() { pad["key"] = json!(k); }
            let (id, name) = (t.clone(), pad["name"].as_str().unwrap_or("").to_string());
            let out = pad.clone();
            if let Some(x) = p.tracks.iter_mut().find(|x| x.id == id) { x.name = name; }
            Ok(out)
        }
    }
}

fn layer_zone(p: &mut FProject, cmd: &str, a: &Value) -> Reply {
    let t = s(a, "target");
    if cmd == "rack.layer_zone_remove" {
        let list = entry(&mut p.desk.devices.rackx.layer_zones, &t);
        remove_zone(list, &s(a, "zone"), "layer rack")?;
        return Ok(json!({"target": t, "removed": a["zone"], "zones": list.clone()}));
    }
    if cmd == "rack.layer_zone_set" {
        // In place, as the engine: a field left out keeps its value; the layer and the list's order stay.
        let list = entry(&mut p.desk.devices.rackx.layer_zones, &t);
        let i = list.iter().position(|z| z["zone"] == a["zone"]).ok_or_else(|| ("not_found", format!("no zone '{}' on the layer rack", s(a, "zone"))))?;
        let mut z = list[i].clone();
        for k in ["low_key", "high_key", "low_velocity", "high_velocity"] {
            if !a[k].is_null() { z[k] = a[k].clone(); }
        }
        range(&z, "low_key", "high_key", 127, "key")?;
        range(&z, "low_velocity", "high_velocity", 200, "velocity")?;
        list[i] = z;
        return Ok(json!({"target": t, "zone": a["zone"], "zones": list.clone()}));
    }
    let layer = s(a, "layer");
    let known = layer == "layer-0" || p.arr.console.layers.get(&t).is_some_and(|l| l.iter().any(|x| x["id"] == layer.as_str()));
    if !known { return Err(("not_found", format!("no layer '{layer}' on {t}"))); }
    let (lk, hk) = range(a, "low_key", "high_key", 127, "key")?;
    let (lv, hv) = range(a, "low_velocity", "high_velocity", 200, "velocity")?;
    let list = entry(&mut p.desk.devices.rackx.layer_zones, &t);
    let id = format!("zone-{}", list.len());
    list.push(json!({"zone": id, "layer": layer, "low_key": lk, "high_key": hk, "low_velocity": lv, "high_velocity": hv}));
    Ok(json!({"target": t, "zone": id, "zones": list.clone()}))
}

/// A track's layer zones (for `rack.layers`).
/// A device loaded into a parallel chain of the rack (`plugin.load {chain: n}`, n > 0): the one fake
/// of `plugin.load` (`mixer.rs`) hands these here.
pub fn load_into_chain(p: &mut FProject, a: &Value) -> Reply {
    let (ch, c) = (s(a, "target"), a["chain"].as_i64().unwrap_or(0));
    let n = chain_count(p, &ch);
    if c as usize >= n { return Err(bad(format!("'chain' {c} is not a chain of this rack (0..{})", n - 1))); }
    let mut plain = a.clone();
    plain["chain"] = json!(0);
    swap(p, &ch, c as usize);
    let r = super::mixer::edit(p, "plugin.load", &plain).unwrap_or_else(|| Err(bad("args".into())));
    swap(p, &ch, c as usize);
    r.map(|mut v| { v["chain"] = json!(c); v })
}

/// Put parallel chain `c` in the place of the channel's own chain, or back (the same act).
fn swap(p: &mut FProject, ch: &str, c: usize) {
    if let Some(l) = p.desk.devices.racks.iter_mut().find(|r| r.0 == ch).and_then(|r| r.1.get_mut(c - 1)) {
        std::mem::swap(l, p.chains.entry(ch.to_string()).or_default());
    }
}

/// The parallel chain (1..) that carries the device a `plugin.*` command names.
fn holder(p: &FProject, cmd: &str, a: &Value) -> Option<(String, usize)> {
    let (ch, id) = (a["target"].as_str()?, a["plugin"].as_str()?);
    if !cmd.starts_with("plugin.") { return None; }
    let r = p.desk.devices.racks.iter().find(|r| r.0 == ch)?;
    r.1.iter().position(|l| l.iter().any(|d| d.id == id)).map(|i| (ch.to_string(), i + 1))
}

/// A device of a parallel chain is addressed by its own id with the channel as target (measured, W17): every
/// `plugin.*` edit works on it as on one of the channel's own chain. `plugin.move` alone needs `chain`: without
/// it, or with another chain's number, the engine answers success and moves nothing.
pub fn in_chain(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let (ch, c) = holder(p, cmd, a)?;
    if cmd == "plugin.move" && a["chain"].as_u64() != Some(c as u64) {
        return Some(Ok(json!({"plugin": a["plugin"], "from": 0, "position": a["position"]})));
    }
    swap(p, &ch, c);
    let r = p.edit(cmd, a);
    swap(p, &ch, c);
    r.transpose()
}

/// A read of a parallel chain's device.
pub fn read_in_chain(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let (ch, c) = holder(p, cmd, a)?;
    let mut q = p.clone();
    swap(&mut q, &ch, c);
    q.read(cmd, a)
}

pub fn layer_zones(p: &FProject, t: &str) -> Vec<Value> {
    racks(p).layer_zones.iter().find(|z| z.0 == t).map(|z| z.1.clone()).unwrap_or_default()
}

/// The Qt effect menu's remaining entries and a channel received into a chain (measured, W9 p13).
fn device_tools(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let (t, id) = (s(a, "target"), s(a, "plugin"));
    let found = p.chains.get(&t).is_some_and(|c| c.iter().any(|d| d.id == id));
    if cmd == "oop.restart" {
        return super::hosting::edit(p, cmd, a);
    }
    if matches!(cmd, "plugin.fold" | "plugin.randomise" | "plugin.blend") && !found {
        return Some(Err(("not_found", format!("no device '{id}' on '{t}'"))));
    }
    let key = format!("{t}/{id}");
    Some(match cmd {
        "plugin.fold" => {
            let f = &mut p.desk.devices.rackx.folded;
            let now = a["folded"].as_bool().unwrap_or(!f.contains(&key));
            f.retain(|x| *x != key);
            if now { f.push(key); }
            Ok(json!({"target": t, "plugin": id, "folded": now, "aliases": {}, "editor_scale": 1, "generic_editor": false, "keep_running": false, "latency_override": -1}))
        }
        "plugin.randomise" => {
            // W15, measured: the engine's own amount is 0.5, and one outside 0..1 is clamped without a word.
            let amount = a["amount"].as_f64().unwrap_or(0.5).clamp(0.0, 1.0);
            let d = p.chains.get_mut(&t).and_then(|c| c.iter_mut().find(|d| d.id == id)).unwrap();
            let mut changed = 0;
            // The engine's random target is seeded; the fake moves each number towards its maximum.
            for x in d.params.iter_mut().filter(|x| x.kind != "boolean" && !x.read_only && x.name != "Wet/Dry mix" && x.name != "Decay") {
                let v = x.value + (x.max - x.value) * amount;
                if (v - x.value).abs() > 1e-9 { x.value = v; changed += 1; }
            }
            Ok(json!({"target": t, "plugin": id, "amount": amount, "changed": changed}))
        }
        "plugin.blend" => {
            let ab = p.desk.devices.ab.iter().find(|x| x.0 == key).cloned();
            let Some((_, _, Some(va), Some(vb))) = ab else { return Some(Err(("refused", "store the two settings to blend first: plugin.ab 'store' in slot a and in slot b".into()))) };
            let amount = a["amount"].as_f64().unwrap_or(0.5).clamp(0.0, 1.0);
            let d = p.chains.get_mut(&t).and_then(|c| c.iter_mut().find(|d| d.id == id)).unwrap();
            let mut changed = 0;
            for (x, (fa, fb)) in d.params.iter_mut().zip(va.iter().zip(vb.iter())) {
                let v = fa + (fb - fa) * amount;
                if (v - x.value).abs() > 1e-9 { x.value = v; changed += 1; }
            }
            Ok(json!({"target": t, "plugin": id, "amount": amount, "changed": changed}))
        }
        "chain.receive" => {
            let from = s(a, "from");
            if !p.channels.iter().any(|c| c.id == from) || !p.channels.iter().any(|c| c.id == t) {
                return Some(Err(("not_found", format!("no mixer channel '{}'", if p.channels.iter().any(|c| c.id == from) { &t } else { &from }))));
            }
            let fid = p.next_id("fx");
            let mk = |n: &str, v: f64, lo: f64, hi: f64, st: f64, k: &'static str| super::mixer::FParam { name: n.into(), value: v, min: lo, max: hi, step: st, kind: k, read_only: false };
            let dev = super::mixer::FDevice { id: fid.clone(), plugin: "receiver".into(), name: "Receiver".into(), enabled: true, model: None, params: vec![mk("Effect enabled", 1.0, 0.0, 1.0, 1.0, "boolean"), mk("Wet/Dry mix", 1.0, -1.0, 1.0, 0.01, "number"), mk("Level", 1.0, 0.0, 2.0, 0.01, "number"), mk("Replace", 0.0, 0.0, 1.0, 1.0, "boolean")] };
            let c = p.chains.entry(t.clone()).or_default();
            let at = a["position"].as_u64().map_or(c.len(), |x| (x as usize).min(c.len()));
            c.insert(at, dev);
            let _ = super::desk::edit(p, "mixer.send_to", &json!({"channel": from, "to": t}));
            Ok(json!({"from": from, "plugin": fid, "send_created": true, "tap_point": a["tap_point"].as_str().unwrap_or("post_fader"), "target": t}))
        }
        _ => return None,
    })
}

fn param_search(p: &FProject, a: &Value) -> Reply {
    super::w15::param_search(p, a)
}

pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if let Some(r) = super::options::read(p, cmd, a).or_else(|| super::layers::read(p, cmd, a)).or_else(|| super::w15_mix::read(p, cmd, a)) {
        return Some(r);
    }
    Some(match cmd {
        "plugin.param_search" => param_search(p, a),
        "patcher.get_state" => super::patcher::state(p, a),
        "rack.zone_resolve" => {
            let ch = s(a, "channel");
            let (k, v) = (a["key"].as_i64().unwrap_or(0), a["velocity"].as_i64().unwrap_or(0));
            let zs = racks(p).zones.iter().find(|z| z.0 == ch).map(|z| z.1.clone()).unwrap_or_default();
            let hit = zs.into_iter().find(|z| (z["low_key"].as_i64().unwrap_or(0)..=z["high_key"].as_i64().unwrap_or(0)).contains(&k) && (z["low_velocity"].as_i64().unwrap_or(0)..=z["high_velocity"].as_i64().unwrap_or(0)).contains(&v));
            Ok(json!({"channel": ch, "key": k, "velocity": v, "matched": hit.is_some(), "zone": hit.as_ref().map_or(json!(""), |z| z["zone"].clone()), "zone_state": hit.unwrap_or(json!({}))}))
        }
        "track.drum_rack_get_state" => {
            let f = s(a, "track");
            match racks(p).drums.iter().find(|d| d.0 == f) {
                Some(d) => {
                    let pads: Vec<Value> = d.3.iter().map(|x| {
                        let mut x = x.clone();
                        let ch = x["channel"].as_str().unwrap_or("").to_string();
                        x["chain"] = json!(p.chains.get(&ch).into_iter().flatten().map(|f| json!({"id": f.id, "plugin": f.plugin, "display_name": f.name, "enabled": f.enabled})).collect::<Vec<_>>());
                        x
                    }).collect();
                    Ok(json!({"folder": d.0, "name": d.1, "bus": d.2, "pads": pads}))
                }
                None => Err(bad(format!("{f} is not a folder track (a drum rack is one)"))),
            }
        }
        "rack.split" if a.get("mode").is_none() => {
            let mut q = p.clone();
            split(&mut q, a)
        }
        _ => return None,
    })
}

pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if let Some(r) = device_tools(p, cmd, a) {
        return Some(r);
    }
    if let Some(r) = super::options::edit(p, cmd, a).or_else(|| super::layers::edit(p, cmd, a)).or_else(|| super::w15_mix::edit(p, cmd, a)) {
        return Some(r);
    }
    if cmd == "plugin.unload" {
        super::patcher::unloading(p, &s(a, "target"), &s(a, "plugin"));
    }
    let ch_known = |p: &FProject| p.channels.iter().any(|c| c.id == s(a, "channel"));
    Some(match cmd {
        "rack.zone_add" | "rack.zone_remove" | "rack.split" | "rack.macro_set_pair" | "rack.macro_target_add" | "rack.macro_target_remove" | "rack.wrap" | "rack.remove_chain" if !ch_known(p) => Err(("not_found", format!("no mixer channel '{}'", s(a, "channel")))),
        "rack.zone_add" => zone_add(p, a),
        "rack.zone_remove" => {
            let ch = s(a, "channel");
            let list = entry(&mut p.desk.devices.rackx.zones, &ch);
            remove_zone(list, &s(a, "zone"), "rack").map(|_| json!({"channel": ch, "removed": a["zone"], "zone_count": list.len()}))
        }
        "rack.split" => split(p, a),
        "rack.macro_set_pair" => pair(p, a),
        "rack.macro_target_add" => target_add(p, a),
        "rack.macro_target_remove" => target_remove(p, a),
        "rack.wrap" | "rack.remove_chain" => chains(p, cmd, a),
        "rack.layer_zone_add" | "rack.layer_zone_remove" | "rack.layer_zone_set" => layer_zone(p, cmd, a),
        "patcher.set_wiring" => super::patcher::set(p, a),
        "track.drum_rack" | "track.drum_rack_pad_add" | "track.drum_rack_pad_set" => drums(p, cmd, a),
        _ => return None,
    })
}
