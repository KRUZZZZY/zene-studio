//! The fake engine's structural clip edits (Q050-509): the arranger's overlap modes (`free`, `trim`,
//! `crossfade`) and track ripple, `clip.move {track}`, split, duplicate, import, and the `changes`
//! report every structural reply and event carries (built as the engine builds it: a photograph of
//! every clip before and after the command, `docs/CLIP-CHANGE-REPORT.md` in the engine tree).
//!
//! The rules are a simplification of the engine's, enough for the deterministic tests to exercise
//! a client that applies whatever the report says: trim cuts what a clip lands on (a neighbour it
//! lands inside is split), crossfade and free leave neighbours as they are, ripple (`track`) moves
//! the clips after a moved or deleted clip by the same distance. The real-engine tests are the
//! evidence that the client follows the real rules.

use std::collections::BTreeMap;

use serde_json::{Value, json};

use super::library::LibEntry;
use super::project::{FClip, FNote, FProject, Reply};

/// Commands whose replies and events carry `changes` (the engine's declared set, those this fake has).
pub const REPORTING: &[&str] = &[
    "clip.add", "clip.move", "clip.resize", "clip.trim", "clip.split", "clip.delete", "clip.duplicate", "clip.import_file", "control.undo", "control.redo",
];

/// Every clip's four facts and every track id.
pub type Photo = (BTreeMap<String, (String, i64, i64, i64)>, Vec<String>);

pub fn photo(p: &FProject) -> Photo {
    (p.clips.iter().map(|c| (c.id.clone(), (c.track.clone(), c.start, c.length, c.offset))).collect(), p.tracks.iter().map(|t| t.id.clone()).collect())
}

/// The `changes` report between two photographs.
pub fn report(before: &Photo, after: &Photo) -> Value {
    let (b, a) = (&before.0, &after.0);
    let created: Vec<&String> = a.keys().filter(|k| !b.contains_key(*k)).collect();
    let removed: Vec<&String> = b.keys().filter(|k| !a.contains_key(*k)).collect();
    let modified: Vec<&String> = a.iter().filter(|(k, v)| b.get(*k).is_some_and(|o| o != *v)).map(|(k, _)| k).collect();
    let states: serde_json::Map<String, Value> = created.iter().chain(&modified).map(|k| {
        let (t, s, l, o) = &a[*k];
        ((*k).clone(), json!([t, s, l, o]))
    }).collect();
    let mut out = json!({"created": created, "removed": removed, "modified": modified, "states": states});
    let tc: Vec<&String> = after.1.iter().filter(|t| !before.1.contains(t)).collect();
    let tr: Vec<&String> = before.1.iter().filter(|t| !after.1.contains(t)).collect();
    if !tc.is_empty() || !tr.is_empty() {
        out["tracks"] = json!({"created": tc, "removed": tr});
    }
    out
}

fn arg_str<'a>(a: &'a Value, k: &str) -> Result<&'a str, (&'static str, String)> {
    a[k].as_str().ok_or(("invalid_args", format!("'{k}' is required")))
}

fn clip_index(p: &FProject, id: &str) -> Result<usize, (&'static str, String)> {
    p.clips.iter().position(|c| c.id == id).ok_or(("not_found", format!("no clip '{id}'")))
}

/// The overlap rule for `mover`, now where it landed.
fn overlap(p: &mut FProject, mover: &str) {
    let Some(m) = p.clips.iter().find(|c| c.id == mover).cloned() else { return };
    if p.overlap != "trim" {
        return; // free and crossfade leave the neighbours' geometry alone
    }
    let (s, e) = (m.start, m.start + m.length);
    let mut added = Vec::new();
    let ids: Vec<String> = p.clips.iter().filter(|c| c.track == m.track && c.id != mover).map(|c| c.id.clone()).collect();
    for id in ids {
        let i = p.clips.iter().position(|c| c.id == id).unwrap();
        let c = p.clips[i].clone();
        let ce = c.start + c.length;
        if ce <= s || c.start >= e {
            continue;
        }
        if c.start >= s && ce <= e {
            p.clips[i].length = 0;
        } else if c.start < s && ce > e {
            // Landed inside: keep the head; the tail becomes a clip of its own.
            let tid = p.next_id("clip");
            let cut = e - c.start;
            added.push(FClip { id: tid.clone(), start: e, length: ce - e, offset: c.offset + cut, ..c.clone() });
            move_notes(p, &c.id, &tid, cut);
            p.clips[i].length = s - c.start;
        } else if c.start < s {
            p.clips[i].length = s - c.start;
        } else {
            let cut = e - c.start;
            p.clips[i].start = e;
            p.clips[i].length -= cut;
            p.clips[i].offset += cut;
        }
    }
    let gone: Vec<String> = p.clips.iter().filter(|c| c.length <= 0).map(|c| c.id.clone()).collect();
    p.clips.retain(|c| c.length > 0);
    p.notes.retain(|n| !gone.contains(&n.clip));
    p.clips.extend(added);
}

/// Notes of `from` at or after `cut` go to `to`, shifted to its start.
fn move_notes(p: &mut FProject, from: &str, to: &str, cut: i64) {
    for n in p.notes.iter_mut().filter(|n| n.clip == from && n.position >= cut) {
        n.clip = to.to_string();
        n.position -= cut;
    }
}

/// Ripple on `track`: clips starting at or after `from` (other than `except`) move by `by`.
fn ripple(p: &mut FProject, track: &str, from: i64, by: i64, except: &str) {
    if p.ripple == "off" || by == 0 {
        return;
    }
    for c in p.clips.iter_mut().filter(|c| (p.ripple == "all" || c.track == track) && c.id != except && c.start >= from) {
        c.start = (c.start + by).max(0);
    }
}

/// A structural edit, or `None` if `cmd` is not one this module knows.
pub fn edit(p: &mut FProject, cmd: &str, a: &Value, library: &[LibEntry]) -> Option<Reply> {
    Some(match cmd {
        "clip.move" => clip_move(p, a),
        "clip.resize" => (|| {
            let id = arg_str(a, "clip")?.to_string();
            let i = clip_index(p, &id)?;
            let l = a["length"].as_i64().unwrap_or(1).max(1);
            p.clips[i].length = l;
            overlap(p, &id);
            Ok(json!({"clip": id, "length": l}))
        })(),
        "clip.trim" => (|| {
            let id = arg_str(a, "clip")?.to_string();
            let i = clip_index(p, &id)?;
            let s = a["start"].as_i64().unwrap_or(0);
            let c = &mut p.clips[i];
            let end = c.start + c.length;
            let ns = s.min(end - 1).max(0);
            c.offset += ns - c.start;
            c.length = end - ns;
            c.start = ns;
            // An optional 'end' trims the tail in the same step (as the engine's clip.trim).
            if let Some(e) = a["end"].as_i64() {
                c.length = (e - ns).max(1);
            }
            let r = json!({"clip": id, "position": c.start, "length": c.length, "offset": c.offset});
            overlap(p, &id);
            Ok(r)
        })(),
        "clip.split" => (|| {
            let id = arg_str(a, "clip")?.to_string();
            let i = clip_index(p, &id)?;
            let at = a["position"].as_i64().ok_or(("invalid_args", "'position' is required".to_string()))?;
            let c = p.clips[i].clone();
            if at <= c.start || at >= c.start + c.length {
                return Err(("invalid_args", format!("position {at} is not inside the clip [{}, {})", c.start, c.start + c.length)));
            }
            let right = p.next_id("clip");
            let cut = at - c.start;
            p.clips[i].length = cut;
            p.clips.push(FClip { id: right.clone(), start: at, length: c.length - cut, offset: c.offset + cut, ..c.clone() });
            move_notes(p, &id, &right, cut);
            Ok(json!({"left": id, "right": right, "right_position": at}))
        })(),
        "clip.duplicate" => (|| {
            let id = arg_str(a, "clip")?.to_string();
            let i = clip_index(p, &id)?;
            let c = p.clips[i].clone();
            let pos = a["position"].as_i64().unwrap_or(c.start + c.length).max(0);
            let nid = p.next_id("clip");
            p.clips.push(FClip { id: nid.clone(), start: pos, ..c.clone() });
            let copies: Vec<FNote> = p.notes.iter().filter(|n| n.clip == id).cloned().collect();
            for mut n in copies {
                n.id = p.next_id("note");
                n.clip = nid.clone();
                p.notes.push(n);
            }
            overlap(p, &nid);
            Ok(json!({"clip": nid, "source": id, "position": pos}))
        })(),
        "clip.delete" => (|| {
            let id = arg_str(a, "clip")?.to_string();
            let i = clip_index(p, &id)?;
            let c = p.clips.remove(i);
            p.notes.retain(|n| n.clip != id);
            ripple(p, &c.track, c.start + c.length, -c.length, &id);
            Ok(json!({"deleted": id}))
        })(),
        "clip.rename" => (|| {
            let id = arg_str(a, "clip")?.to_string();
            let name = arg_str(a, "name")?.to_string();
            let i = clip_index(p, &id)?;
            p.clips[i].name = name.clone();
            Ok(json!({"clip": id, "name": name}))
        })(),
        "clip.set_mute" => (|| {
            let id = arg_str(a, "clip")?.to_string();
            let i = clip_index(p, &id)?;
            let m = a["muted"].as_bool().unwrap_or(false);
            p.clips[i].muted = m;
            Ok(json!({"clip": id, "muted": m}))
        })(),
        "clip.set_gain" => (|| {
            let id = arg_str(a, "clip")?.to_string();
            let i = clip_index(p, &id)?;
            if p.clips[i].kind != "audio" {
                return Err(("refused", "clip.set_gain: audio clips only in this release".to_string()));
            }
            let g = a["gain_db"].as_f64().unwrap_or(0.0);
            p.clips[i].gain_db = g;
            Ok(json!({"clip": id, "gain_db": g}))
        })(),
        "clip.import_file" => import(p, a, library),
        _ => return None,
    })
}

fn clip_move(p: &mut FProject, a: &Value) -> Reply {
    let id = arg_str(a, "clip")?.to_string();
    let i = clip_index(p, &id)?;
    let pos = a["position"].as_i64().unwrap_or(0).max(0);
    let from = p.clips[i].track.clone();
    let mut r = json!({"clip": id, "position": pos});
    if let Some(to) = a["track"].as_str().filter(|t| *t != from) {
        let to_kind = p.tracks.iter().find(|t| t.id == to).map(|t| t.kind.clone()).ok_or(("not_found", format!("no track '{to}'")))?;
        let from_kind = p.tracks.iter().find(|t| t.id == from).map(|t| t.kind.clone()).unwrap_or_default();
        if to_kind != from_kind {
            return Err(("refused", format!("clip.move: '{to}' is a {to_kind} track and the clip is on a {from_kind} track; a clip moves only between tracks of the same type")));
        }
        p.clips[i].track = to.to_string();
        p.clips[i].start = pos;
        r["track"] = json!(to);
        r["from_track"] = json!(from);
        r["previous_clip"] = json!(id);
    } else {
        let c = &p.clips[i];
        let (old_end, by) = (c.start + c.length, pos - c.start);
        p.clips[i].start = pos;
        ripple(p, &from, old_end, by, &id);
    }
    overlap(p, &id);
    Ok(r)
}

fn import(p: &mut FProject, a: &Value, library: &[LibEntry]) -> Reply {
    let path = arg_str(a, "path")?.to_string();
    let entry = library.iter().find(|e| e.path == path).ok_or(("not_found", format!("clip.import_file: {path}: no such file")))?;
    if !entry.valid {
        return Err(("io", format!("clip.import_file: {path}: {}", entry.error.clone().unwrap_or_else(|| "the file cannot be read".into()))));
    }
    let kind = match entry.kind.as_str() {
        "audio" => "audio",
        "midi" => "midi",
        other => return Err(("refused", format!("clip.import_file: {path}: a {other} file is not a clip (unsupported format); presets load with browser.load"))),
    };
    let track_kind = if kind == "audio" { "sample" } else { "instrument" };
    let pos = a["position"].as_i64().unwrap_or(0).max(0);
    let (track, created) = match a["track"].as_str() {
        Some(t) => {
            let k = p.tracks.iter().find(|x| x.id == t).map(|x| x.kind.clone()).ok_or(("not_found", format!("no track '{t}'")))?;
            if k != track_kind {
                return Err(("refused", format!("clip.import_file: {path} needs a {track_kind} track; '{t}' is a {k} track")));
            }
            (t.to_string(), false)
        }
        None => (p.add_track(track_kind, &entry.name), true),
    };
    let length = entry.length_ticks(p.tempo);
    let id = p.next_id("clip");
    p.clips.push(FClip { id: id.clone(), track: track.clone(), start: pos, length, name: entry.name.clone(), kind: kind.into(), offset: 0, muted: false, gain_db: 0.0, path: (kind == "audio").then(|| path.clone()) });
    for (k, (pos, len, key)) in entry.notes.iter().enumerate() {
        let nid = p.next_id("note");
        let _ = k;
        p.notes.push(FNote { id: nid, clip: id.clone(), position: *pos, length: *len, key: *key, velocity: 100 });
    }
    overlap(p, &id);
    Ok(json!({"clip": id, "track": track, "track_created": created, "kind": kind, "length": length, "position": pos, "path": path, "note_count": entry.notes.len()}))
}

/// `clip.get_state` / `arrangement.get_state`'s entry for one clip.
pub fn clip_state(p: &FProject, c: &FClip) -> Value {
    let tk = p.tracks.iter().find(|t| t.id == c.track).map(|t| t.kind.clone()).unwrap_or_default();
    let notes = p.notes.iter().filter(|n| n.clip == c.id).count();
    let mut v = json!({"clip": c.id, "id": c.id, "track": c.track, "track_type": tk, "position": c.start, "length": c.length, "offset": c.offset, "name": c.name, "muted": c.muted,
           "kind": c.kind, "gain_db": c.gain_db, "inverted": false, "transpose": 0, "note_count": if c.kind == "midi" { json!(notes) } else { Value::Null },
           "path": c.path, "sample_rate": if c.path.is_some() { json!(44100) } else { Value::Null },
           // The snap point is read back since the engine built from 9366e3f4af (0 on a clip that has none).
           "snap_ticks": p.w13c.snap.get(&c.id).copied().unwrap_or(0)});
    // W7: an audio clip's source frames, window start and channels, as the engine reports them.
    if let (Some(o), Value::Object(x)) = (v.as_object_mut(), super::w7::clip_fields(p, &c.id)) {
        for (k, val) in x {
            o.entry(k).or_insert(val);
        }
    }
    v
}
