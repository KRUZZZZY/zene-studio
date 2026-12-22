//! The fake engine's wave-4 note commands (W14): single-note audition and the slice tool's cut. Each
//! answers in the shape the real engine answered (probed on `0.4.0-alpha.8838+db69d59`, the build of
//! `a483cb4c29`, 2026-12-02: `~/.cache/zene-tmp/rune-w14/p3.py`, `p4.out`), with its rules:
//!
//! - `note.audition_start {track, key, velocity?, duration_ms?}` presses one key on an instrument
//!   track's keyboard and answers `{track, key, velocity, duration_ms, held, sounding: true}`; the
//!   velocity left out is the track's base velocity (63 on a fresh track). A key already held stays
//!   one entry of `held`. `note.audition_stop {track, key?}` answers `{track, released, held}`: the
//!   one key, or every held key; releasing nothing is an empty `released`, not an error. A track
//!   that is not an instrument track is refused (`refused`), an unknown one `not_found`. Neither is
//!   an undo step or an event, and the project stays unmodified (measured: depth and seq unchanged).
//!   A `duration_ms` note releases itself in the engine; the fake has no clock for it, so it is
//!   released at once (the real answer to a later stop was also `released: []`).
//! - `note.slice {clip, at, notes?}`: every named note (default: all) that `at` falls strictly
//!   inside keeps its id and ends at `at`, and a copy starts there; the reply's `notes` are the new
//!   halves and `sliced` their count. A line that crosses nothing answers `sliced: 0` and records no
//!   undo step (`tools::noop`).
//!
//! - The one-note setters (`note.velocity_set`, `note.resize`, `note.move`, `note.probability_set`,
//!   `note.slide_set`): one undo step each; the reply is the note's row (`note.move`: `{clip, note,
//!   position, previous_id}`); an unknown note is `not_found` "no note <id> (the clip has <n>)"
//!   (`logs/p9.out`). What the real engine does when the value is already the note's was not probed.
//! - The note clipboard (`note.copy` no step, `note.cut` and `note.paste` one step each): an empty
//!   scope and an empty clipboard are `not_found` in the engine's words; pasted notes become the
//!   selection; `position` puts the earliest pasted note there.
//! - A live take (`note.record_on`, `note.record_off`, `note.record_end`): the first note of a take
//!   is the take's one undo step (`take_started: true`), the rest write inside it (`logs/p7.out`).
//!   The fake has no play head: a note starts at `position` (0 when left out) and a note-off with
//!   no `position` closes it one tick long, as the real engine did on a stopped transport.
//! - `note.random_seed_get/_set`, `scale.custom`, `scale.define` (the root is added when missing;
//!   no `degrees` removes), `scale.from_detected_key` (refused: the
//!   fake has no detected key), `mts.set_tuning {note, frequency}` (the fake's `mts.set_note` and
//!   the table as answer; the 128-entry `frequencies` form is taken too).
//!   Not mirrored: `scale.set` does not take a scale defined here by name (the real engine does).
//! - `automation.trim_get/_set` (an offset per `<plugin>/<index>` parameter of a track), `automation.record_mode_set` (refused `not_found` for a parameter with no automation
//!   clip; `changed: false` is no step),
//!   `automation.last_touched` (`not_found` until something is touched: nothing in the fake
//!   touches), `midi.clients_list` (the shape with no client: the fake opens no MIDI).
//!
//! Not mirrored: the real engine records no undo step for a `scale.define` or `automation.trim_set`
//! that changes nothing (their answers do not say so); the fake journals each.
//!
//! The fake makes no sound: `held` is a set of numbers.

use std::collections::{BTreeMap, BTreeSet};

use serde_json::{Value, json};

use super::project::{FProject, Reply};

/// Session state: nothing here is project data.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct FW14 {
    /// The keys `note.audition_start` holds, by track.
    pub held: BTreeMap<String, BTreeSet<i64>>,
    /// Every audition answered, oldest first: (track, key, velocity, duration_ms); a release is key -1.
    pub auditions: Vec<(String, i64, i64, i64)>,
    /// The project's MIDI seed (`note.random_seed_set`).
    pub seed: i64,
    /// `scale.define`'s scales.
    pub custom: BTreeMap<String, Vec<i64>>,
    /// The note clipboard: (position, length, key, velocity).
    pub clipboard: Vec<(i64, i64, i64, i64)>,
    /// A live take per clip: the notes still held, by key; a clip is here while its take is open.
    pub takes: BTreeMap<String, BTreeMap<i64, String>>,
    /// `automation.trim_set` offsets and the parameters whose record flag is on, by (track, parameter).
    pub trims: BTreeMap<(String, String), f64>,
    pub recording: BTreeSet<(String, String)>,
}

pub const NOT_JOURNALLED: &[&str] = &["note.audition_start", "note.audition_stop", "note.copy", "note.record_end"];

/// An answer that says nothing changed: no undo step (measured for each).
pub fn noop(cmd: &str, r: &Value) -> bool {
    match cmd {
        "note.record_on" => r["take_started"] == false,
        "note.record_off" => true,
        "note.random_seed_set" | "automation.record_mode_set" => r["changed"] == false,
        _ => false,
    }
}

fn bad(m: String) -> (&'static str, String) {
    ("invalid_args", m)
}

/// The instrument track `id`, or the engine's refusal.
fn keyboard(p: &FProject, cmd: &str, id: &str) -> Result<(), (&'static str, String)> {
    match p.tracks.iter().find(|t| t.id == id) {
        None => Err(("not_found", format!("no track {id} (the song has {})", p.tracks.len()))),
        Some(t) if t.kind != "instrument" => Err(("refused", format!("{cmd}: {id} is not an instrument track, so it has no keyboard to play"))),
        Some(_) => Ok(()),
    }
}

fn ranged(a: &Value, name: &str, lo: i64, hi: i64) -> Result<Option<i64>, (&'static str, String)> {
    match a.get(name).and_then(Value::as_i64) {
        Some(v) if v < lo => Err(bad(format!("{name}: {v} is below the minimum {lo}"))),
        Some(v) if v > hi => Err(bad(format!("{name}: {v} is above the maximum {hi}"))),
        v => Ok(v),
    }
}

fn audition(p: &mut FProject, cmd: &str, a: &Value) -> Reply {
    let track = a["track"].as_str().ok_or(bad("track: required".into()))?.to_string();
    let key = ranged(a, "key", 0, 127)?;
    let velocity = ranged(a, "velocity", 1, 127)?;
    let ms = ranged(a, "duration_ms", 1, 10000)?;
    keyboard(p, cmd, &track)?;
    let x = &mut p.tools.w14;
    let held = x.held.entry(track.clone()).or_default();
    if cmd == "note.audition_start" {
        let key = key.ok_or(bad("key: required".into()))?;
        let (velocity, ms) = (velocity.unwrap_or(63), ms.unwrap_or(0));
        held.insert(key);
        let now: Vec<i64> = held.iter().copied().collect();
        if ms > 0 {
            held.remove(&key);
        }
        x.auditions.push((track.clone(), key, velocity, ms));
        return Ok(json!({"duration_ms": ms, "held": now, "key": key, "sounding": true, "track": track, "velocity": velocity}));
    }
    let released: Vec<i64> = match key {
        Some(k) => held.remove(&k).then_some(k).into_iter().collect(),
        None => std::mem::take(held).into_iter().collect(),
    };
    let now: Vec<i64> = held.iter().copied().collect();
    x.auditions.push((track.clone(), -1, 0, 0));
    Ok(json!({"held": now, "released": released, "track": track}))
}

fn slice(p: &mut FProject, a: &Value) -> Reply {
    let clip = a["clip"].as_str().unwrap_or("").to_string();
    if !p.clips.iter().any(|c| c.id == clip) {
        return Err(("not_found", format!("no clip '{clip}'")));
    }
    let at = a["at"].as_i64().ok_or(bad("at: required".into()))?;
    let only: Option<Vec<&str>> = a["notes"].as_array().map(|v| v.iter().filter_map(Value::as_str).collect());
    let cut: Vec<(String, i64, i64, i64, i64)> = p.notes.iter()
        .filter(|n| n.clip == clip && only.as_ref().is_none_or(|o| o.contains(&n.id.as_str())) && n.position < at && n.position + n.length > at)
        .map(|n| (n.id.clone(), n.position, n.length, n.key, n.velocity)).collect();
    let mut made = Vec::new();
    for (id, pos, len, key, vel) in cut {
        p.edit("note.edit", &json!({"clip": clip, "edits": [{"note": id, "length": at - pos}]}))?;
        let r = p.edit("note.add_many", &json!({"clip": clip, "notes": [{"key": key, "position": at, "length": pos + len - at, "velocity": vel}]}))?.unwrap_or_default();
        made.extend(r["notes"].as_array().cloned().unwrap_or_default());
    }
    Ok(json!({"clip": clip, "notes": made, "sliced": made.len()}))
}

/// `note.glue {clip, notes?}` (measured): on one key, notes that touch or overlap become the first of them.
fn glue(p: &mut FProject, a: &Value) -> Reply {
    let clip = a["clip"].as_str().unwrap_or("").to_string();
    if !p.clips.iter().any(|c| c.id == clip) {
        return Err(("not_found", format!("no clip '{clip}'")));
    }
    let only: Option<Vec<&str>> = a["notes"].as_array().map(|v| v.iter().filter_map(Value::as_str).collect());
    let mut notes: Vec<(i64, i64, i64, String)> = p.notes.iter().filter(|n| n.clip == clip && only.as_ref().is_none_or(|o| o.contains(&n.id.as_str())))
        .map(|n| (n.key, n.position, n.position + n.length, n.id.clone())).collect();
    notes.sort();
    // The run in progress: (key, start, end, id, grown).
    let mut runs: Vec<(i64, i64, i64, String, bool)> = Vec::new();
    let mut removed = Vec::new();
    for (key, start, end, id) in notes {
        match runs.last_mut().filter(|r| r.0 == key && start <= r.2) {
            Some(r) => {
                r.2 = r.2.max(end);
                r.4 = true;
                removed.push(id);
            }
            None => runs.push((key, start, end, id, false)),
        }
    }
    runs.retain(|r| r.4);
    if runs.is_empty() {
        return Ok(json!({"clip": clip, "notes": [], "removed": []}));
    }
    let edits: Vec<Value> = runs.iter().map(|r| json!({"note": r.3, "length": r.2 - r.1})).collect();
    p.edit("note.edit", &json!({"clip": clip, "edits": edits}))?;
    p.edit("note.remove_many", &json!({"clip": clip, "notes": removed}))?;
    Ok(json!({"clip": clip, "notes": runs.iter().map(|r| r.3.clone()).collect::<Vec<_>>(), "removed": removed}))
}

fn note_index(p: &FProject, cmd: &str, a: &Value) -> Result<(String, usize), (&'static str, String)> {
    let (clip, id) = (a["clip"].as_str().unwrap_or(""), a["note"].as_str().unwrap_or(""));
    if !p.clips.iter().any(|c| c.id == clip) {
        return Err(("not_found", format!("no clip '{clip}'")));
    }
    let i = p.notes.iter().position(|n| n.clip == clip && n.id == id).ok_or_else(|| ("not_found", format!("no note {id} (the clip has {})", p.notes.iter().filter(|n| n.clip == clip).count())))?;
    let _ = cmd;
    Ok((clip.to_string(), i))
}

/// A one-note setter's answer: the note's row as the real engine reports it.
fn one_note(p: &FProject, i: usize, with_probability: bool) -> Value {
    let n = &p.notes[i];
    let index = p.notes.iter().filter(|m| m.clip == n.clip && (m.position, m.key) < (n.position, n.key)).count();
    let mut v = json!({"clip": n.clip, "id": n.id, "index": index, "key": n.key, "length": n.length, "midi_velocity": (n.velocity * 127 / 100).min(127), "note": n.id,
        "pan": 0, "position": n.position, "recur_length": 0, "recur_mask": 0, "slide": p.tools.extras.get(&n.id).and_then(|m| m.get("slide")).is_some_and(|v| v == true), "velocity": n.velocity});
    if with_probability {
        v["probability"] = p.tools.extras.get(&n.id).and_then(|m| m.get("probability")).cloned().unwrap_or(json!(1));
    }
    v
}

fn set_one(p: &mut FProject, cmd: &str, a: &Value) -> Reply {
    let (clip, i) = note_index(p, cmd, a)?;
    let id = p.notes[i].id.clone();
    let int = |k: &str, lo: i64, hi: i64| ranged(a, k, lo, hi)?.ok_or(bad(format!("{k}: required")));
    match cmd {
        "note.velocity_set" => p.notes[i].velocity = int("velocity", 0, 200)?,
        "note.resize" => p.notes[i].length = int("length", 1, 1919808)?,
        "note.move" => {
            p.notes[i].position = int("position", 0, 1919808)?;
            return Ok(json!({"clip": clip, "note": id, "position": p.notes[i].position, "previous_id": id}));
        }
        "note.probability_set" => {
            let x = a["probability"].as_f64().filter(|x| (0.0..=1.0).contains(x)).ok_or(bad("probability: a number in [0, 1]".into()))?;
            p.tools.extras.entry(id).or_default().insert("probability".into(), json!(x));
        }
        _ => {
            let on = a["slide"].as_bool().ok_or(bad("slide: required".into()))?;
            p.tools.extras.entry(id).or_default().insert("slide".into(), json!(on));
        }
    }
    Ok(one_note(p, i, cmd == "note.probability_set"))
}

fn clipboard(p: &mut FProject, cmd: &str, a: &Value) -> Reply {
    let clip = a["clip"].as_str().unwrap_or("").to_string();
    if !p.clips.iter().any(|c| c.id == clip) {
        return Err(("not_found", format!("no clip '{clip}'")));
    }
    if cmd == "note.paste" {
        if p.tools.w14.clipboard.is_empty() {
            return Err(("not_found", "the note clipboard is empty: note.copy or note.cut fills it".into()));
        }
        let first = p.tools.w14.clipboard.iter().map(|n| n.0).min().unwrap_or(0);
        let by = ranged(a, "position", 0, 1919808)?.map_or(0, |at| at - first);
        let notes: Vec<Value> = p.tools.w14.clipboard.iter().map(|n| json!({"position": n.0 + by, "length": n.1, "key": n.2, "velocity": n.3})).collect();
        let made = p.edit("note.add_many", &json!({"clip": clip, "notes": notes}))?.unwrap_or_default()["notes"].clone();
        p.tools.selected = made.as_array().into_iter().flatten().filter_map(|v| v.as_str().map(String::from)).collect();
        return Ok(json!({"clip": clip, "notes": made, "pasted": p.tools.selected.len()}));
    }
    let only = a["scope"] == "selection";
    let picked: Vec<(String, i64, i64, i64, i64)> = p.notes.iter().filter(|n| n.clip == clip && (!only || p.tools.selected.contains(&n.id))).map(|n| (n.id.clone(), n.position, n.length, n.key, n.velocity)).collect();
    if picked.is_empty() {
        return Err(("not_found", "no notes in that scope".into()));
    }
    p.tools.w14.clipboard = picked.iter().map(|n| (n.1, n.2, n.3, n.4)).collect();
    if cmd == "note.copy" {
        return Ok(json!({"clip": clip, "copied": picked.len(), "start": picked.iter().map(|n| n.1).min(), "end": picked.iter().map(|n| n.1 + n.2).max()}));
    }
    let ids: Vec<String> = picked.into_iter().map(|n| n.0).collect();
    p.notes.retain(|n| !ids.contains(&n.id));
    p.tools.selected.retain(|n| !ids.contains(n));
    Ok(json!({"clip": clip, "cut": ids.len(), "removed": ids}))
}

fn take(p: &mut FProject, cmd: &str, a: &Value) -> Reply {
    let clip = a["clip"].as_str().unwrap_or("").to_string();
    if !p.clips.iter().any(|c| c.id == clip) {
        return Err(("not_found", format!("no clip '{clip}'")));
    }
    if cmd == "note.record_end" {
        let closed: Vec<String> = p.tools.w14.takes.remove(&clip).unwrap_or_default().into_values().collect();
        return Ok(json!({"clip": clip, "closed": closed, "count": closed.len(), "take_ended": true}));
    }
    let key = ranged(a, "key", 0, 127)?.ok_or(bad("key: required".into()))?;
    let at = ranged(a, "position", 0, 1919808)?;
    if cmd == "note.record_on" {
        let velocity = ranged(a, "velocity", 0, 200)?.unwrap_or(100);
        let started = !p.tools.w14.takes.contains_key(&clip);
        let made = p.edit("note.add_many", &json!({"clip": clip, "notes": [{"key": key, "position": at.unwrap_or(0), "length": 12, "velocity": velocity}]}))?.unwrap_or_default();
        let id = made["notes"][0].as_str().unwrap_or("").to_string();
        let held = p.tools.w14.takes.entry(clip.clone()).or_default();
        held.insert(key, id.clone());
        let now: Vec<&String> = held.values().collect();
        return Ok(json!({"clip": clip, "held": now, "key": key, "length": 12, "note": id, "position": at.unwrap_or(0), "take_started": started, "velocity": velocity}));
    }
    let Some(id) = p.tools.w14.takes.get_mut(&clip).and_then(|t| t.remove(&key)) else {
        return Ok(json!({"clip": clip, "closed": false, "key": key, "length": 0, "note": ""}));
    };
    let mut length = 1;
    if let Some(n) = p.notes.iter_mut().find(|n| n.id == id) {
        n.length = at.map_or(1, |at| (at - n.position).max(1));
        length = n.length;
    }
    Ok(json!({"clip": clip, "closed": true, "key": key, "length": length, "note": id}))
}

fn scales(p: &FProject) -> Value {
    json!({"scales": p.tools.w14.custom})
}

fn define(p: &mut FProject, a: &Value) -> Reply {
    let name = a["name"].as_str().filter(|n| !n.is_empty()).ok_or(bad("name: required".into()))?.to_string();
    match a["degrees"].as_array() {
        Some(d) => {
            let mut deg: Vec<i64> = d.iter().filter_map(Value::as_i64).filter(|x| (0..12).contains(x)).collect();
            deg.push(0);
            deg.sort();
            deg.dedup();
            p.tools.w14.custom.insert(name, deg);
        }
        None => {
            p.tools.w14.custom.remove(&name);
        }
    }
    Ok(scales(p))
}

fn tuning(p: &mut FProject, a: &Value) -> Reply {
    match (a.get("frequencies").and_then(Value::as_array), a.get("note"), a.get("frequency")) {
        (Some(f), None, None) if f.len() == 128 => p.tools.mts = Some(f.iter().map(|x| x.as_f64().unwrap_or(0.0)).collect()),
        (None, Some(_), Some(_)) => {
            p.edit("mts.set_note", a)?;
        }
        _ => return Err(bad("exactly one of 'frequencies' (the whole table) or the pair 'note' + 'frequency' is required - neither alone, and never alongside 'frequencies'".into())),
    }
    let mut v = super::tools::read(p, "mts.get_state", &json!({})).and_then(Result::ok).unwrap_or_default();
    v["source"] = json!("manual (mts.set_note)");
    Ok(v)
}

/// The (track, parameter) an automation command names, or the engine's refusal.
fn parameter(p: &FProject, a: &Value) -> Result<(String, String), (&'static str, String)> {
    let (track, par) = (a["track"].as_str().unwrap_or(""), a["parameter"].as_str().unwrap_or(""));
    if !p.tracks.iter().any(|t| t.id == track) {
        return Err(("not_found", format!("no track {track} (the song has {})", p.tracks.len())));
    }
    if !par.split_once('/').is_some_and(|(_, i)| i.parse::<u32>().is_ok()) {
        return Err(bad(format!("'{par}' is not a parameter id of the form <plugin>/<index> (automation.get_state returns them)")));
    }
    Ok((track.to_string(), par.to_string()))
}

fn automation(p: &mut FProject, cmd: &str, a: &Value) -> Reply {
    let k = parameter(p, a)?;
    let has_clip = p.arr.lanes.contains_key(&k);
    let x = &mut p.tools.w14;
    if cmd == "automation.trim_set" {
        let off = a["offset"].as_f64().ok_or(bad("offset: required".into()))?;
        if off.abs() > 200.0 {
            return Err(bad("'offset' must be within the control's range".into()));
        }
        x.trims.insert(k.clone(), off);
        return Ok(json!({"offset": off, "parameter": k.1, "track": k.0}));
    }
    let on = match a["mode"].as_str() {
        Some("on") => true,
        Some("off") => false,
        _ => return Err(bad("mode: 'on' or 'off'".into())),
    };
    if !has_clip {
        return Err(("not_found", format!("{} has no automation clip on {}, so there is no record flag to set. Write an automation point with automation.add_point first.", k.1, k.0)));
    }
    let before = x.recording.contains(&k);
    if on { x.recording.insert(k.clone()); } else { x.recording.remove(&k); }
    let word = |b: bool| if b { "on" } else { "off" };
    Ok(json!({"changed": before != on, "mode": word(on), "mode_before": word(before), "parameter": k.1, "track": k.0}))
}

/// The W14 reads (no state changes, never journalled), or `None`.
pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    Some(match cmd {
        "note.random_seed_get" => Ok(json!({"default_is_zero": p.tools.w14.seed == 0, "seed": p.tools.w14.seed, "stored_in": "the project header's \"midiseed\" attribute, written only when the seed is not 0"})),
        "scale.custom" => Ok(scales(p)),
        "automation.trim_get" => parameter(p, a).map(|k| json!({"offset": p.tools.w14.trims.get(&k).copied().unwrap_or(0.0), "parameter": k.1, "track": k.0})),
        "automation.last_touched" => Err(("not_found", "no addressable parameter has been touched yet".into())),
        "midi.clients_list" => Ok(json!({"client": "Fake MIDI (the fake engine opens no MIDI client)", "client_count": 0, "clients": []})),
        _ => return None,
    })
}

/// Carry out a W14 command, or `None`.
pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    Some(match cmd {
        "note.audition_start" | "note.audition_stop" => audition(p, cmd, a),
        "note.slice" => slice(p, a),
        "note.glue" => glue(p, a),
        "note.velocity_set" | "note.resize" | "note.move" | "note.probability_set" | "note.slide_set" => set_one(p, cmd, a),
        "note.copy" | "note.cut" | "note.paste" => clipboard(p, cmd, a),
        "note.record_on" | "note.record_off" | "note.record_end" => take(p, cmd, a),
        "note.random_seed_set" => {
            let seed = match ranged(a, "seed", 0, 2147483647) {
                Ok(Some(s)) => s,
                Ok(None) => return Some(Err(bad("seed: required".into()))),
                Err(e) => return Some(Err(e)),
            };
            let previous = std::mem::replace(&mut p.tools.w14.seed, seed);
            Ok(json!({"changed": previous != seed, "persisted": true, "previous": previous, "seed": seed}))
        }
        "scale.define" => define(p, a),
        "scale.from_detected_key" => Err(("not_found", "the project holds no detected key: detect.apply with `key` writes one".into())),
        "mts.set_tuning" => tuning(p, a),
        "automation.trim_set" | "automation.record_mode_set" => automation(p, cmd, a),
        _ => return None,
    })
}
