//! The fake engine's W8 arrangement extras: visibility sets, spacers, a track's role, flatten,
//! track presets, MIDI input transform and articulations, section moves and the VCA edit-group
//! edits, in the shapes the real engine answered (probed 2026-11-29 on `0.4.0-alpha.8823`,
//! `~/.cache/zene-tmp/rune-w8/p10.py`). A fixture for the deterministic tests; the real-engine
//! tests are the evidence.

use std::collections::BTreeMap;

use serde_json::{Value, json};

use super::project::{FProject, Reply};

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FExtra {
    pub sets: BTreeMap<String, Vec<String>>,
    pub spacers: BTreeMap<String, (i64, String)>,
    pub transforms: BTreeMap<String, Value>,
    pub articulations: BTreeMap<String, Vec<Value>>,
    pub presets: BTreeMap<String, String>,
}

fn bad(m: impl Into<String>) -> (&'static str, String) {
    ("invalid_args", m.into())
}

fn track_ok(p: &FProject, a: &Value) -> Result<String, (&'static str, String)> {
    let t = a["track"].as_str().unwrap_or("").to_string();
    if p.tracks.iter().any(|x| x.id == t) { Ok(t) } else { Err(("not_found", format!("no track '{t}'"))) }
}

fn identity() -> Value {
    json!({"active": false, "channel": 0, "fixed_velocity": 0, "key_high": 127, "key_low": 0, "scale_mask": 0, "transpose": 0, "velocity_offset": 0, "velocity_scale": 100})
}

pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if let Some(r) = super::console::read(p, cmd, a) {
        return Some(r);
    }
    let x = &p.arr.extra;
    Some(match cmd {
        "track.visibility_set_list" => Ok(json!({"active": "", "count": x.sets.len(), "sets": x.sets.iter().map(|(n, t)| json!({"name": n, "track_count": t.len(), "tracks": t, "active": false})).collect::<Vec<_>>()})),
        "track.spacers" => Ok(json!({"count": x.spacers.len(), "spacers": x.spacers.iter().map(|(t, (h, l))| json!({"track": t, "height": h, "label": l})).collect::<Vec<_>>()})),
        "track.input_transform_get" => track_ok(p, a).map(|t| json!({"track": t, "transform": x.transforms.get(&t).cloned().unwrap_or_else(identity)})),
        // An audio clip's hits: a fixture rule (every beat of the clip), the real engine detects onsets.
        "clip.transients" => {
            let c = a["clip"].as_str().unwrap_or("");
            match p.clips.iter().find(|x| x.id == c) {
                Some(x) if x.kind == "audio" => Ok(json!({"clip": c, "transients": (0..x.length / 48).map(|i| json!({"frame": i * 22050, "tick": i * 48})).collect::<Vec<_>>()})),
                Some(_) => Err(bad(format!("{c} is not a sample clip"))),
                None => Err(("not_found", format!("no clip '{c}'"))),
            }
        }
        "track.articulations" => track_ok(p, a).map(|t| json!({"track": t, "articulations": x.articulations.get(&t).cloned().unwrap_or_default()})),
        _ => return None,
    })
}

pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if let Some(r) = super::console::edit(p, cmd, a) {
        return Some(r);
    }
    Some(match cmd {
        "track.visibility_set_save" => {
            let ts: Vec<String> = a["tracks"].as_array().into_iter().flatten().filter_map(|t| t.as_str().map(String::from)).collect();
            if let Some(t) = ts.iter().find(|t| !p.tracks.iter().any(|x| &x.id == *t)) { return Some(Err(("not_found", format!("no track '{t}'")))); }
            let name = a["name"].as_str().unwrap_or("").to_string();
            let replaced = p.arr.extra.sets.insert(name.clone(), ts.clone()).is_some();
            Ok(json!({"name": name, "replaced": replaced, "track_count": ts.len(), "tracks": ts}))
        }
        "track.visibility_set_apply" => {
            let name = a["name"].as_str().unwrap_or("");
            let Some(ts) = p.arr.extra.sets.get(name).cloned() else { return Some(Err(("not_found", format!("no visibility set '{name}'")))) };
            let ids: Vec<String> = p.tracks.iter().map(|t| t.id.clone()).collect();
            for id in ids { p.arr.tracks.entry(id.clone()).or_default().hidden = !ts.contains(&id); }
            Ok(json!({"name": name, "visible": ts.len()}))
        }
        "track.visibility_set_remove" => {
            let name = a["name"].as_str().unwrap_or("");
            if p.arr.extra.sets.remove(name).is_none() { return Some(Err(("not_found", format!("no visibility set '{name}'")))); }
            Ok(json!({"name": name, "removed": true}))
        }
        "track.set_spacer" => track_ok(p, a).map(|t| {
            let (h, l) = (a["height"].as_i64().unwrap_or(24), a["label"].as_str().unwrap_or("").to_string());
            if h == 0 { p.arr.extra.spacers.remove(&t); } else { p.arr.extra.spacers.insert(t.clone(), (h, l.clone())); }
            json!({"track": t, "height": h, "label": l})
        }),
        "track.input_transform_set" => track_ok(p, a).map(|t| {
            let mut v = if a["reset"] == true { identity() } else { p.arr.extra.transforms.get(&t).cloned().unwrap_or_else(identity) };
            for (k, x) in a.as_object().into_iter().flatten().filter(|(k, _)| !["track", "reset"].contains(&k.as_str())) { v[k] = x.clone(); }
            v["active"] = json!(v != identity() && v.as_object().is_some_and(|o| o.iter().any(|(k, x)| k != "active" && identity()[k] != *x)));
            p.arr.extra.transforms.insert(t.clone(), v.clone());
            json!({"track": t, "transform": v})
        }),
        "track.articulations_set" => track_ok(p, a).and_then(|t| {
            let list = a["articulations"].as_array().cloned().unwrap_or_default();
            // W12: the engine's own check and words (measured on 0.4.0-alpha.8831). The fake's notes
            // carry no articulation, so `from` remaps none (the real-engine test measures the remap).
            let num = |x: &Value, k: &str| x.get(k).is_none_or(|v| v.as_i64().is_some_and(|n| (0..=127).contains(&n)));
            if let Some(i) = list.iter().position(|x| x["name"].as_str().is_none_or(|n| n.trim().is_empty()) || !["keyswitch", "program", "controller", "value"].iter().all(|k| num(x, k)) || (x.get("value").is_some() && x.get("controller").is_none())) {
                return Err(bad(format!("articulation {i} needs a 'name', its keyswitch, program, controller and value are 0..127, and a 'value' needs a 'controller'")));
            }
            p.arr.extra.articulations.insert(t.clone(), list.clone());
            Ok(json!({"track": t, "articulations": list, "notes_remapped": 0}))
        }),
        "track.set_role" => track_ok(p, a).and_then(|t| {
            let role = a["role"].as_str().unwrap_or("");
            if !["neutral", "instrument"].contains(&role) { return Err(bad(format!("role '{role}' is not neutral or instrument"))); }
            let tr = p.tracks.iter_mut().find(|x| x.id == t).ok_or(bad("gone"))?;
            tr.kind = role.into();
            Ok(json!({"track": t, "role": role, "type": role}))
        }),
        "track.flatten" => track_ok(p, a).map(|t| {
            if let Some(tr) = p.tracks.iter_mut().find(|x| x.id == t) { tr.kind = "sample".into(); }
            json!({"track": t, "flattened": true})
        }),
        "track.preset_save" => track_ok(p, a).map(|t| {
            let path = a["path"].as_str().unwrap_or("").to_string();
            p.arr.extra.presets.insert(path.clone(), t.clone());
            json!({"track": t, "path": path, "bindings": 0})
        }),
        "track.preset_load" => track_ok(p, a).and_then(|t| {
            let path = a["path"].as_str().unwrap_or("");
            if !p.arr.extra.presets.contains_key(path) { return Err(("not_found", format!("cannot read the preset '{path}'"))); }
            Ok(json!({"track": t, "path": path, "bindings": []}))
        }),
        "section.move" => {
            let id = a["section"].as_str().unwrap_or("");
            let to = a["start"].as_i64().unwrap_or(0);
            let Some(sec) = p.arr.sections.iter_mut().find(|x| x.0 == id) else { return Some(Err(("not_found", format!("no section '{id}'")))) };
            let len = sec.2 - sec.1;
            let d = to - sec.1;
            let (st, en) = (sec.1, sec.2);
            sec.1 = to;
            sec.2 = to + len;
            for c in p.clips.iter_mut().filter(|c| c.start >= st && c.start < en) { c.start += d; }
            Ok(json!({"section": id, "start": to, "delta": d}))
        }
        "range.bounce" => {
            let Some((st, en, ts)) = p.arr.range.clone() else { return Some(Err(bad("no range is set (range.set)"))) };
            let id = p.add_track("sample", "Bounce");
            let r = p.edit("clip.import_file", &json!({"path": "/fake/factory-samples/Kick Loop.wav", "track": id, "position": st}));
            if let Ok(Some(v)) = &r {
                if let Some(cid) = v["clip"].as_str() { let cid = cid.to_string(); if let Some(c) = p.clips.iter_mut().find(|c| c.id == cid) { c.length = en - st; } }
            }
            if a["mute_sources"] != false {
                for t in p.tracks.iter_mut().filter(|t| ts.contains(&t.id)) { t.muted = true; t.muted_own = true; }
            }
            Ok(json!({"track": id, "start": st, "end": en, "muted_sources": ts}))
        }
        "vca.edit_move" | "vca.edit_split" | "vca.edit_trim" | "vca.edit_fade" | "vca.edit_slip" => vca(p, cmd, a),
        _ => return None,
    })
}

/// The edit-group edits on the anchor clip and the clips of the group's member tracks over its span.
fn vca(p: &mut FProject, cmd: &str, a: &Value) -> Reply {
    let g = a["group"].as_str().unwrap_or("");
    if !p.desk.vcas.iter().any(|v| v.id == g) { return Err(("not_found", format!("no VCA group '{g}'"))); }
    let c = a["clip"].as_str().unwrap_or("").to_string();
    let anchor = p.clips.iter().find(|x| x.id == c).cloned().ok_or(("not_found", format!("no clip '{c}'")))?;
    match cmd {
        "vca.edit_move" => {
            let d = a["position"].as_i64().unwrap_or(anchor.start) - anchor.start;
            if let Some(x) = p.clips.iter_mut().find(|x| x.id == c) { x.start += d; }
            Ok(json!({"group": g, "clip": c, "delta": d, "moved": 1, "unlocked_tracks": [], "skipped_tracks": []}))
        }
        "vca.edit_split" => p.edit("clip.split", &json!({"clip": c, "position": a["position"]})).map(|v| json!({"group": g, "clip": c, "split": 1, "result": v})),
        "vca.edit_fade" => {
            let x = p.arr.clips.entry(c.clone()).or_default();
            if let Some(v) = a["fade_in"].as_i64() { x.fade_in = v; }
            if let Some(v) = a["fade_out"].as_i64() { x.fade_out = v; }
            Ok(json!({"group": g, "clip": c, "faded": 1}))
        }
        _ => Ok(json!({"group": g, "clip": c, "edited": 1})),
    }
}
