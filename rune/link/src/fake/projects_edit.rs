//! The fake engine's journalled W5 project edits (wave 2), each one undo step like the real
//! engine's (measured `control.undo_depth` +1 on `0.4.0-alpha.8823+a400ea3`): project settings and
//! metadata, keeping and removing alternatives, tracks imported from another project, DAWproject and
//! tempo-map and AAF imports, reference copies and the range bounce.

use std::path::PathBuf;

use serde_json::{Value, json};

use super::project::FProject;
use super::projects::{alt_file, err, meta_reply, read_fake, settings_reply};

type Reply = Result<Value, (&'static str, String)>;

fn path(a: &Value) -> Result<PathBuf, (&'static str, String)> {
    a["path"].as_str().filter(|p| !p.is_empty()).map(PathBuf::from).ok_or(err("invalid_args", "args: missing required property 'path'"))
}

fn in_range(a: &Value, k: &str, lo: i64, hi: i64) -> Result<Option<i64>, (&'static str, String)> {
    match a.get(k) {
        None => Ok(None),
        Some(v) => match v.as_i64() {
            Some(n) if (lo..=hi).contains(&n) => Ok(Some(n)),
            _ => Err(err("invalid_args", format!("{k}: {v} is outside {lo}..{hi}"))),
        },
    }
}

/// A journalled W5 edit, or `None` when `cmd` is not one.
pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    Some(match cmd {
        "project.settings" => settings(p, a),
        "project.metadata" => {
            for (k, v) in a.as_object().into_iter().flatten() {
                let v = v.as_str().unwrap_or("").to_string();
                p.w5.metadata.retain(|m| m.0 != *k);
                p.w5.metadata.push((k.clone(), v));
            }
            Ok(meta_reply(&p.w5))
        }
        "project.alternative_save" => alt_save(p, a),
        "project.alternative_remove" => {
            let n = a["name"].as_str().unwrap_or("");
            if n == p.w5.active {
                Err(err("refused", format!("'{n}' is the alternative the session is: switch away from it first")))
            } else if !p.w5.alternatives.iter().any(|x| x == n) {
                Err(err("not_found", format!("no alternative '{n}'")))
            } else {
                p.w5.alternatives.retain(|x| x != n);
                Ok(json!({"removed": n, "file_kept": alt_file(p, n).map(|f| f.display().to_string()).unwrap_or_default()}))
            }
        }
        "project.import_tracks" if a["list"] != true => import_tracks(p, a),
        "dawproject.import" => path(a).and_then(|f| read_fake(&f, "dawproject")).map(|v| {
            let names: Vec<String> = v["tracks"].as_array().into_iter().flatten().filter_map(|x| x.as_str().map(String::from)).collect();
            p.tracks.clear();
            p.clips.clear();
            p.notes.clear();
            for n in &names {
                p.add_track("instrument", n);
            }
            p.tempo = v["tempo"].as_i64().unwrap_or(p.tempo);
            json!({"format_version": "1.0", "track_count": names.len(), "loss": {"audio_clips_skipped": 0}})
        }),
        "interchange.smf_import" => path(a).and_then(|f| read_fake(&f, "midi")).map(|v| {
            p.tempo = v["tempo"].as_i64().unwrap_or(p.tempo);
            json!({"active": true, "event_count": 1, "events": [{"tick": 0, "bpm": p.tempo, "numerator": 4, "denominator": 4}]})
        }),
        "interchange.aaf_import" => path(a).and_then(|f| read_fake(&f, "aaf")).map(|v| {
            let mut made = Vec::new();
            for t in v["tracks"].as_array().into_iter().flatten() {
                made.push(p.add_track("sample", t["name"].as_str().unwrap_or("AAF")));
            }
            json!({"tracks_created": made, "missing_media": v["missing"]})
        }),
        "reference.copy_tracks" => reference_copy(p, a),
        "reference.copy_clips" => {
            let Some((_, tracks)) = &p.w5.reference else { return Some(Err(err("refused", "no reference project is open"))) };
            let i = a["track"].as_i64().unwrap_or(-1);
            let to = a["to"].as_str().unwrap_or("").to_string();
            if i < 0 || i as usize >= tracks.len() {
                Err(err("not_found", format!("no track {i} in the reference")))
            } else if !p.tracks.iter().any(|t| t.id == to) {
                Err(err("not_found", format!("no track '{to}'")))
            } else {
                Ok(json!({"copied": [], "count": 0, "to": to}))
            }
        }
        "reference.copy_devices" => match &p.w5.reference {
            None => Err(err("refused", "no reference project is open")),
            Some(_) => Ok(json!({"copied": [], "count": 0, "to": a["to"]})),
        },
        "range.bounce" => bounce(p, a),
        _ => return None,
    })
}

fn settings(p: &mut FProject, a: &Value) -> Reply {
    if let Some(v) = in_range(a, "tempo", 10, 999)? {
        p.tempo = v;
    }
    if let Some(v) = in_range(a, "master_volume", 0, 200)? {
        p.w5.master_volume = v;
    }
    if let Some(v) = in_range(a, "master_pitch", -12, 12)? {
        p.w5.master_pitch = v;
    }
    if let Some(v) = in_range(a, "numerator", 1, 32)? {
        p.arr.sig.0 = v;
    }
    if let Some(v) = in_range(a, "denominator", 1, 32)? {
        p.arr.sig.1 = v;
    }
    for (k, ok) in [("pan_law", &["balance", "constant_power", "compromise", "linear"][..]), ("document_type", &["production", "mastering", "live"][..])] {
        if let Some(v) = a[k].as_str() {
            if !ok.contains(&v) {
                return Err(err("invalid_args", format!("args: property '{k}' must be one of {}", ok.join(", "))));
            }
            if k == "pan_law" { p.w5.pan_law = v.into() } else { p.w5.doc_type = v.into() }
        }
    }
    Ok(settings_reply(p))
}

fn alt_save(p: &mut FProject, a: &Value) -> Reply {
    let n = a["name"].as_str().filter(|n| !n.trim().is_empty()).ok_or(err("invalid_args", "args: missing required property 'name'"))?.to_string();
    let f = alt_file(p, &n).ok_or(err("refused", "an alternative is kept beside the project's file: save the project first"))?;
    let _ = std::fs::create_dir_all(f.parent().unwrap_or(std::path::Path::new("/")));
    let mut copy = p.clone();
    copy.save(&f).map_err(|e| err("io", e.to_string()))?;
    if !p.w5.alternatives.contains(&n) {
        p.w5.alternatives.push(n.clone());
    }
    Ok(json!({"name": n, "file": f.display().to_string()}))
}

fn import_tracks(p: &mut FProject, a: &Value) -> Reply {
    let f = path(a)?;
    let src = FProject::load(&f).map_err(|_| err("refused", format!("'{}' could not be read", f.display())))?;
    let picked: Vec<usize> = match a["tracks"].as_array() {
        Some(l) => l.iter().filter_map(|x| x.as_u64().map(|n| n as usize)).collect(),
        None => (0..src.tracks.len()).collect(),
    };
    let mut made = Vec::new();
    for i in picked {
        let t = src.tracks.get(i).ok_or(err("not_found", format!("no track {i} in '{}'", f.display())))?;
        made.push(p.add_track(&t.kind, &t.name));
    }
    Ok(json!({"count": made.len(), "imported": made, "created_channels": []}))
}

fn reference_copy(p: &mut FProject, a: &Value) -> Reply {
    let Some((_, tracks)) = p.w5.reference.clone() else { return Err(err("refused", "no reference project is open")) };
    let picked: Vec<usize> = match a["tracks"].as_array() {
        Some(l) => l.iter().filter_map(|x| x.as_u64().map(|n| n as usize)).collect(),
        None => (0..tracks.len()).collect(),
    };
    let mut made = Vec::new();
    for i in picked {
        let (name, kind, _) = tracks.get(i).ok_or(err("not_found", format!("no track {i} in the reference")))?;
        made.push(p.add_track(kind, name));
    }
    Ok(json!({"copied": made, "count": made.len(), "created_channels": []}))
}

fn bounce(p: &mut FProject, a: &Value) -> Reply {
    let Some((s0, s1, _)) = p.arr.range.clone() else { return Err(err("refused", "no time range is selected: range.set first")) };
    let out = a["out"].as_str().map(String::from).unwrap_or_else(|| "/tmp/zene-fake-bounce.wav".into());
    let t = p.add_track("sample", "Bounce");
    let c = p.add_audio_clip(&t, s0, s1 - s0, &out);
    Ok(json!({"landed_track": t, "path": out, "start_ticks": s0, "end_ticks": s1, "clip": c}))
}
