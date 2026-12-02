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
}

pub const NOT_JOURNALLED: &[&str] = &["note.audition_start", "note.audition_stop"];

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

/// Carry out a W14 command, or `None`.
pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    Some(match cmd {
        "note.audition_start" | "note.audition_stop" => audition(p, cmd, a),
        "note.slice" => slice(p, a),
        _ => return None,
    })
}
