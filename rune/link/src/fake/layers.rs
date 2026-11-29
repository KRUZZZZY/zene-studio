//! The fake engine's layer instruments as parameter devices (wave 3, W9): a layer added to an
//! instrument track's layer rack is addressed as plug-in `layer-<n>` of the track by
//! `plugin.param_get` / `plugin.param_set`, by index (measured on `0.4.0-alpha.8831`, W9 probes p34,
//! p35). No read lists a layer's parameters: an index past the end is refused with the count
//! ("no parameter index 14 on this device (it has 14 parameters)"), `layer-0` (the track's own
//! instrument, which is `inst`) and a layer the rack does not have are refused; a value outside
//! the range is refused; a set is one undo step.

use serde_json::{Value, json};

use super::mixer::FDevice;
use super::project::{FProject, Reply};

fn addressed(a: &Value) -> Option<(String, String)> {
    let id = a["plugin"].as_str().filter(|x| x.starts_with("layer-"))?;
    Some((a["target"].as_str().unwrap_or("").to_string(), id.to_string()))
}

/// The layer's instrument: as stored once a parameter was set, else fresh from its plug-in.
fn device(p: &FProject, t: &str, id: &str) -> Result<FDevice, (&'static str, String)> {
    let key = format!("{t}/{id}");
    if let Some(d) = p.desk.devices.rackx.layer_devs.iter().find(|d| d.0 == key) {
        return Ok(d.1.clone());
    }
    let layer = p.arr.console.layers.get(t).and_then(|l| l.iter().find(|l| l["id"] == id && l["id"] != "layer-0")).ok_or(("not_found", format!("target {t} has no layer '{id}'")))?;
    let dev = layer["plugin"].as_str().unwrap_or("");
    let name = super::library::plugins()["devices"].as_array().and_then(|l| l.iter().find(|d| d["id"] == dev).and_then(|d| d["name"].as_str().map(String::from))).unwrap_or_else(|| dev.to_string());
    Ok(FDevice { id: id.to_string(), ..super::mixer::instrument(&name) })
}

fn param(d: &FDevice, t: &str, k: i64) -> Reply {
    let x = usize::try_from(k).ok().and_then(|k| d.params.get(k)).ok_or(("not_found", format!("no parameter index {k} on this device (it has {} parameters)", d.params.len())))?;
    Ok(json!({"device_plugin": d.plugin, "plugin": d.id, "target": t, "parameter": {"index": k, "name": x.name, "value": x.value, "min": x.min, "max": x.max, "step": x.step, "type": x.kind}}))
}

pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if cmd != "plugin.param_get" {
        return None;
    }
    let (t, id) = addressed(a)?;
    Some(device(p, &t, &id).and_then(|d| param(&d, &t, a["index"].as_i64().unwrap_or(0))))
}

pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if cmd != "plugin.param_set" {
        return None;
    }
    let (t, id) = addressed(a)?;
    Some(device(p, &t, &id).and_then(|mut d| {
        let k = a["index"].as_i64().unwrap_or(-1);
        param(&d, &t, k)?;
        let mut r = super::mixer::set_param(&mut d, &t, a)?;
        r["device_plugin"] = json!(d.plugin);
        let key = format!("{t}/{id}");
        let list = &mut p.desk.devices.rackx.layer_devs;
        list.retain(|x| x.0 != key);
        list.push((key, d));
        Ok(r)
    }))
}
