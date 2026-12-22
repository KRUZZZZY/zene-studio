//! The fake engine's W4 commands: note properties and transforms, the scale context, the step
//! grid, key names, controller lanes, the chord track, grooves, the tuning table, the tuner and the
//! clip launcher. Each answers in the shape the real engine answered (probed on
//! 0.4.0-alpha.8823+a400ea3, 2026-11-29: `~/.cache/zene-tmp/rune-w4/p1..p4.out`), with its quirks:
//! a transform or step edit that changes nothing is not journalled (and announces nothing), nor is
//! `groove.quantize` since the engine's groove-noop fix (0.4.0-alpha.8829); `note.select`, launches and the tuner are not
//! journalled; `note.list` carries pan, probability, mute and release velocity but not the slide
//! flag; session columns report `phase`. It is a fixture: the real-engine tests are the evidence.
//! The fake keeps launcher playback in project state (an undo restores it); the engine does not.

use std::collections::{BTreeMap, BTreeSet};

use serde_json::{Value, json};

use super::project::{FNote, FProject, Reply};

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FTools {
    /// pan, probability, muted, release_velocity, slide, chance (= probability), ratchet; by note id.
    pub extras: BTreeMap<String, BTreeMap<String, Value>>,
    pub selected: BTreeSet<String>,
    pub scale: Option<(i64, String)>,
    pub key_names: BTreeMap<String, BTreeMap<i64, String>>,
    pub controllers: BTreeMap<String, Vec<Value>>,
    pub chords: Vec<Value>,
    pub grooves: Vec<Value>,
    pub mts: Option<Vec<f64>>,
    pub tuner: String,
    pub grid: (i64, i64),
    pub quant: String,
    pub slots: Vec<Value>,
    pub scenes: BTreeMap<i64, String>,
    pub playing: Vec<(i64, i64)>,
    pub follow_off: bool,
    pub setlist: Vec<String>,
    /// W8 (`curves.rs`): note id -> its own pitch curve points, and its MPE stream axes.
    pub pitch_curves: BTreeMap<String, Vec<Value>>,
    pub streams: BTreeMap<String, Value>,
    /// W8: each scene's Follow Action chain (`session.set_scene`) and the scene launched last with clips.
    pub scene_follow: BTreeMap<i64, Value>,
    pub active_scene: Option<i64>,
    /// W14 (`w14.rs`): the keys the single-note audition holds (session state).
    pub w14: super::w14::FW14,
}

const SCALES: &[(&str, &[i64])] = &[("Major", &[0, 2, 4, 5, 7, 9, 11]), ("Minor", &[0, 2, 3, 5, 7, 8, 10]), ("Dorian", &[0, 2, 3, 5, 7, 9, 10])];
/// The first of the engine's chords (`scale.list {include_chords}`, `is_scale: false`).
const CHORDS: &[(&str, &[i64])] = &[("octave", &[0]), ("Major", &[0, 4, 7]), ("Majb5", &[0, 4, 6])];
const ROOTS: [&str; 12] = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];
/// A few of the engine's General MIDI drum names (its preset has 47).
const GM: &[(i64, &str)] = &[(24, "Bass Drum 1"), (26, "Acoustic Snare"), (30, "Closed Hi-Hat"), (34, "Open Hi-Hat")];
/// Not journalled and not announced by the engine (measured).
pub const NOT_JOURNALLED: &[&str] = &["note.audition_start", "note.audition_stop", "note.copy", "note.record_end", "note.select", "session.launch_slot", "session.launch_scene", "session.stop_slot", "session.stop_all", "session.back_to_arrangement", "session.set_follow_actions", "tuner.set", "session.follow_set", "session.scene_follow_set", "session.bind_learn", "session.setlist_go"];

fn bad(m: impl Into<String>) -> (&'static str, String) {
    ("invalid_args", m.into())
}

fn s<'a>(a: &'a Value, k: &str) -> Result<&'a str, (&'static str, String)> {
    a[k].as_str().ok_or(bad(format!("'{k}' is required")))
}

/// An edit the engine answered as having changed nothing, so it recorded no undo step.
pub fn noop(cmd: &str, r: &Value) -> bool {
    if super::w14::noop(cmd, r) || super::w18::noop(cmd, r) {
        return true;
    }
    match cmd {
        "note.edit" | "note.step_set" => r["edited"] == 0,
        "note.slice" => r["sliced"] == 0,
        "note.glue" => r["notes"] == json!([]),
        "note.transpose" | "note.velocity_scale" => r["notes_changed"] == 0,
        // groove.quantize that moves nothing records no step since the engine's groove-noop fix
        // (measured on 0.4.0-alpha.8829; on 0.4.0-alpha.8823 it was journalled even then).
        "scale.snap_notes" | "groove.quantize" => r["notes_moved"] == 0,
        // W9: the hosting mode a device already has (measured: `changed: false`, no step).
        "oop.set_mode" => r["changed"] == false,
        _ => false,
    }
}

fn mask(root: i64, deg: &[i64]) -> Vec<i64> {
    let mut v: Vec<i64> = deg.iter().map(|d| (d + root) % 12).collect();
    v.sort();
    v
}

impl FTools {
    fn scale_json(&self) -> Value {
        match &self.scale {
            Some((root, name)) => {
                let deg = SCALES.iter().find(|x| x.0 == name).map_or(&[][..], |x| x.1);
                json!({"scale_set": true, "scale": name, "root": root, "root_name": ROOTS[*root as usize], "degrees": deg, "pitch_classes": mask(*root, deg)})
            }
            None => json!({"scale_set": false, "scale": "", "root": 0, "root_name": "C", "degrees": [], "pitch_classes": []}),
        }
    }
    fn in_scale(&self, key: i64) -> Option<bool> {
        let (root, name) = self.scale.as_ref()?;
        let deg = SCALES.iter().find(|x| x.0 == name)?.1;
        Some(mask(*root, deg).contains(&(key % 12)))
    }
    fn extra(&self, id: &str, k: &str) -> Option<&Value> {
        self.extras.get(id).and_then(|m| m.get(k))
    }
    pub(super) fn session_json(&self) -> Value {
        let cols: Vec<Value> = self.playing.iter().map(|(t, sc)| json!({"phase": "playing", "track": t, "scene": sc})).collect();
        let scenes: Vec<Value> = (0..self.grid.0).map(|i| json!({"scene": i, "name": self.scenes.get(&i).cloned().unwrap_or_default(), "follow_actions": self.scene_follow.get(&i).cloned().unwrap_or(json!([])), "tempo": 120, "tempo_enabled": false})).collect();
        json!({"columns": cols, "grid": {"scenes": self.grid.0, "tracks": self.grid.1, "clips": self.slots.len()}, "quantisation": if self.quant.is_empty() { "bar" } else { &self.quant }, "scenes": scenes, "slots": self.slots, "subscenes": [], "launch": {"transport_running": false}})
    }
    pub(super) fn slot(&self, t: i64, sc: i64) -> Option<&Value> {
        self.slots.iter().find(|x| x["track"] == t && x["scene"] == sc)
    }
}

fn note_row(p: &FProject, n: &FNote) -> Value {
    let x = &p.tools;
    json!({"note": n.id, "key": n.key, "position": n.position, "length": n.length, "velocity": n.velocity,
        "pan": x.extra(&n.id, "pan").cloned().unwrap_or(json!(0)), "probability": x.extra(&n.id, "probability").cloned().unwrap_or(json!(1)),
        "muted": x.extra(&n.id, "muted").is_some_and(|v| v == 1 || v == true), "release_velocity": x.extra(&n.id, "release_velocity").cloned().unwrap_or(json!(-1)),
        "selected": x.selected.contains(&n.id), "quantised": false,
        "lyric": x.extra(&n.id, "lyric").cloned().unwrap_or(json!("")), "slide": x.extra(&n.id, "slide").is_some_and(|v| v == 1 || v == true)})
}

fn clip_notes<'a>(p: &'a FProject, c: &str) -> Vec<&'a FNote> {
    let mut v: Vec<&FNote> = p.notes.iter().filter(|n| n.clip == c).collect();
    v.sort_by_key(|n| (n.position, n.key));
    v
}

fn known_clip(p: &FProject, c: &str) -> Result<(), (&'static str, String)> {
    if p.clips.iter().any(|x| x.id == c) { Ok(()) } else { Err(("not_found", format!("no clip '{c}'"))) }
}

fn in_scope(p: &FProject, a: &Value, n: &FNote) -> bool {
    a["scope"] != "selection" || p.tools.selected.contains(&n.id)
}

/// Answer a W4 read, or `None`.
pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if let Some(r) = super::w14::read(p, cmd, a) {
        return Some(r);
    }
    let x = &p.tools;
    let clip = a["clip"].as_str().unwrap_or("");
    Some(Ok(match cmd {
        // `control.commands_list` is the shared fake catalogue (`surface.rs`, `commands.json`), which holds the
        // real schemas W4 read (merged from its `w4_schemas.json`).
        "note.list" => {
            if let Err(e) = known_clip(p, clip) {
                return Some(Err(e));
            }
            let rows: Vec<Value> = clip_notes(p, clip).into_iter().map(|n| note_row(p, n)).collect();
            json!({"clip": clip, "count": rows.len(), "notes": rows})
        }
        // Entries carry `is_scale`; `include_chords` adds the engine's chords (measured: 22 scales, 95 with chords).
        "scale.list" => {
            let row = |(n, d): &(&str, &[i64]), is: bool| json!({"name": n, "degrees": d, "pitch_classes": d, "size": d.len(), "is_scale": is});
            let mut all: Vec<Value> = if a["include_chords"] == true { CHORDS.iter().map(|c| row(c, false)).collect() } else { Vec::new() };
            all.extend(SCALES.iter().map(|c| row(c, true)));
            json!({"roots": ROOTS.iter().enumerate().map(|(i, r)| json!({"index": i, "name": r})).collect::<Vec<_>>(), "scales": all})
        }
        "scale.get_state" => {
            let mut v = x.scale_json();
            if !clip.is_empty() {
                let notes = clip_notes(p, clip);
                let inn = notes.iter().filter(|n| x.in_scale(n.key) == Some(true)).count();
                v["clip"] = json!(clip);
                v["note_count"] = json!(notes.len());
                v["notes_in_scale"] = json!(inn);
                v["notes_out_of_scale"] = json!(notes.len() - inn);
            }
            v
        }
        "note.step_get_state" => {
            if let Err(e) = known_clip(p, clip) {
                return Some(Err(e));
            }
            let st = a["step_ticks"].as_i64().unwrap_or(12).max(1);
            let len = p.clips.iter().find(|c| c.id == clip).map_or(192, |c| c.length);
            let notes: Vec<Value> = clip_notes(p, clip).into_iter().map(|n| json!({"note": n.id, "key": n.key, "step": n.position / st, "offset": n.position % st, "position": n.position, "length": n.length, "velocity": n.velocity,
                "chance": x.extra(&n.id, "probability").cloned().unwrap_or(json!(1)), "ratchet": x.extra(&n.id, "ratchet").cloned().unwrap_or(json!(1)), "in_scale": x.in_scale(n.key)})).collect();
            json!({"clip": clip, "step_ticks": st, "steps": len / st, "clip_length": len, "count": notes.len(), "notes": notes, "scale": x.scale_json()})
        }
        "key_names.get" => json!({"track": a["track"], "names": x.key_names.get(a["track"].as_str().unwrap_or("")).map(|m| m.iter().map(|(k, n)| json!({"key": k, "name": n})).collect::<Vec<_>>()).unwrap_or_default()}),
        "clip.controllers_get" => json!({"clip": clip, "lanes": x.controllers.get(clip).cloned().unwrap_or_default()}),
        "chord.get_state" => json!({"chords": x.chords.len(), "events": x.chords, "followers": [], "max_chords": 64}),
        "chord.progression_list" => json!({"chords": ["Major", "minor", "7", "m7"], "patterns": ["block", "arpeggio_up", "arpeggio_down", "broken"], "progressions": [{"name": "I-V-vi-IV", "degrees": [0, 4, 5, 3]}], "scales": ["Major", "Minor"]}),
        "groove.list" => json!({"count": x.grooves.len(), "templates": x.grooves}),
        "mts.get_state" => {
            let f = x.mts.clone().unwrap_or_else(|| (0..128).map(|k| 440.0 * 2f64.powf((k as f64 - 69.0) / 12.0)).collect());
            json!({"active": x.mts.is_some(), "frequencies": f, "source": "", "mts_library": "absent"})
        }
        "tuner.get_state" => json!({"clear": false, "level": 0, "reference_hz": 440, "source": if x.tuner.is_empty() { "off" } else { &x.tuner }}),
        "session.get_state" => x.session_json(),
        "session.pattern_list" => json!({"count": 1, "patterns": [{"pattern": 0, "name": "Pattern 0"}]}),
        "session.follow_get_state" => json!({"follow_actions_enabled": !x.follow_off, "armed_cells": 0, "fires": 0, "active_scene": x.active_scene.unwrap_or(-1)}),
        "session.setlist" if a.get("items").is_none() => json!({"items": x.setlist, "index": -1}),
        _ => return super::curves::read(p, cmd, a),
    }))
}

/// Carry out a W4 edit or session command, or `None`.
pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if let Some(r) = super::w14::edit(p, cmd, a).or_else(|| super::w18::edit(p, cmd, a)) {
        return Some(r);
    }
    let r = match cmd {
        "note.edit" if a["edits"].as_array().is_some_and(|e| e.iter().any(|e| e.as_object().is_some_and(|o| o.keys().any(|k| EXTRA.contains(&k.as_str()))))) => note_edit_extras(p, a),
        "note.select" => {
            let c = a["clip"].as_str().unwrap_or("");
            p.tools.selected = a["notes"].as_array().into_iter().flatten().filter_map(|v| v.as_str().map(String::from)).filter(|id| p.notes.iter().any(|n| n.id == *id && n.clip == c)).collect();
            Ok(json!({"clip": c, "selected_notes": p.tools.selected.iter().collect::<Vec<_>>()}))
        }
        "note.transpose" => transform(p, a, |n, a| n.key + a["semitones"].as_i64().unwrap_or(0), "semitones"),
        "note.velocity_scale" => {
            let f = a["factor"].as_f64().unwrap_or(1.0);
            let c = a["clip"].as_str().unwrap_or("").to_string();
            let mut changed = 0;
            let sel = p.tools.selected.clone();
            for n in p.notes.iter_mut().filter(|n| n.clip == c && (a["scope"] != "selection" || sel.contains(&n.id))) {
                let v = ((n.velocity as f64 * f).round() as i64).clamp(0, 200);
                changed += i64::from(v != n.velocity);
                n.velocity = v;
            }
            Ok(json!({"clip": c, "notes_changed": changed}))
        }
        "scale.set" => {
            let name = a["scale"].as_str().unwrap_or("");
            if !SCALES.iter().any(|x| x.0 == name) {
                return Some(Err(bad(format!("'{name}' is not a scale of this engine (scale.list)"))));
            }
            let root = p.tools.scale.as_ref().map_or(0, |x| x.0);
            p.tools.scale = Some((root, name.into()));
            Ok(p.tools.scale_json())
        }
        "scale.root_set" => {
            let r = a["root"].as_i64().or_else(|| ROOTS.iter().position(|x| Some(*x) == a["root"].as_str()).map(|i| i as i64));
            let Some(r) = r else { return Some(Err(bad("'root' is a key index 0..11 or a name"))) };
            let name = p.tools.scale.as_ref().map_or(String::new(), |x| x.1.clone());
            p.tools.scale = Some((r, name));
            Ok(p.tools.scale_json())
        }
        "scale.snap_notes" => {
            if p.tools.scale.is_none() {
                return Some(Err(("refused", "no scale is set: scale.set first".into())));
            }
            let c = a["clip"].as_str().unwrap_or("").to_string();
            let t = p.tools.clone();
            let mut moved = 0;
            for n in p.notes.iter_mut().filter(|n| n.clip == c && (a["scope"] != "selection" || t.selected.contains(&n.id))) {
                if t.in_scale(n.key) == Some(false) {
                    n.key = if t.in_scale(n.key - 1) == Some(true) { n.key - 1 } else { n.key + 1 };
                    moved += 1;
                }
            }
            Ok(json!({"clip": c, "notes_moved": moved}))
        }
        "groove.quantize" => {
            let g = a["grid"].as_i64().unwrap_or(12).max(1);
            let c = a["clip"].as_str().unwrap_or("").to_string();
            let mut moved = 0;
            for n in p.notes.iter_mut().filter(|n| n.clip == c) {
                let q = (n.position + g / 2) / g * g;
                moved += i64::from(q != n.position);
                n.position = q;
            }
            Ok(json!({"clip": c, "grid": g, "notes_moved": moved}))
        }
        "note.step_set" => step_set(p, a),
        "key_names.set" | "key_names.preset" => {
            let t = a["track"].as_str().unwrap_or("").to_string();
            let m = p.tools.key_names.entry(t).or_default();
            if cmd == "key_names.preset" {
                m.clear();
                if a["preset"] == "gm_drums" {
                    m.extend(GM.iter().map(|(k, n)| (*k, n.to_string())));
                }
            } else {
                let (k, n) = (a["key"].as_i64().unwrap_or(0), a["name"].as_str().unwrap_or(""));
                if n.is_empty() { m.remove(&k); } else { m.insert(k, n.into()); }
            }
            Ok(json!({"names": m.iter().map(|(k, n)| json!({"key": k, "name": n})).collect::<Vec<_>>()}))
        }
        "clip.controllers_set" => {
            // As the engine (W8 probe p5): the lane's kind and maximum, values checked, no points removes it.
            let (c, lane) = (a["clip"].as_str().unwrap_or("").to_string(), a["lane"].as_str().unwrap_or("").to_string());
            let (kind, ctl, max) = match lane.as_str() {
                "pitchbend" => ("pitchbend", 0, 16383),
                "aftertouch" => ("aftertouch", 0, 127),
                l => ("cc", l.strip_prefix("cc:").and_then(|n| n.parse::<i64>().ok()).unwrap_or(-1), 127),
            };
            if ctl < 0 || ctl > 127 {
                return Some(Err(bad(format!("lane '{lane}' is not cc:<0..127>, pitchbend, aftertouch or program"))));
            }
            if a["points"].as_array().into_iter().flatten().any(|x| x["tick"].as_i64().unwrap_or(-1) < 0 || !(0..=max).contains(&x["value"].as_i64().unwrap_or(-1))) {
                return Some(Err(bad(format!("a point needs tick >= 0 and 0 <= value <= {max}"))));
            }
            let lanes = p.tools.controllers.entry(c.clone()).or_default();
            let at = lanes.iter().position(|l| l["lane"] == lane.as_str());
            lanes.retain(|l| l["lane"] != lane.as_str());
            if a["points"].as_array().is_some_and(|x| !x.is_empty()) {
                lanes.insert(at.unwrap_or(lanes.len()), json!({"lane": lane, "kind": kind, "controller": ctl, "maximum": max, "points": a["points"]}));
            }
            Ok(json!({"clip": c, "lane": lane, "points": a["points"]}))
        }
        "chord.set" => {
            let pos = a["pos"].as_i64().unwrap_or(0);
            let (root, oct) = (a["root"].as_i64().unwrap_or(0), a["octave"].as_i64().unwrap_or(4));
            let ev = json!({"chord": a["chord"], "pos": pos, "root": root, "octave": oct, "key": (oct + 1) * 12 + root, "length": a["length"].as_i64().unwrap_or(0), "scale": ""});
            let replaced = p.tools.chords.iter().any(|e| e["pos"] == pos);
            p.tools.chords.retain(|e| e["pos"] != pos);
            p.tools.chords.push(ev.clone());
            p.tools.chords.sort_by_key(|e| e["pos"].as_i64().unwrap_or(0));
            Ok(json!({"event": ev, "events": p.tools.chords, "replaced": replaced}))
        }
        "chord.remove" => {
            let pos = a["pos"].as_i64().unwrap_or(-1);
            if !p.tools.chords.iter().any(|e| e["pos"] == pos) {
                return Some(Err(("not_found", format!("no chord at tick {pos}"))));
            }
            p.tools.chords.retain(|e| e["pos"] != pos);
            Ok(json!({"removed": true, "events": p.tools.chords}))
        }
        "chord.clear" => {
            if p.tools.chords.is_empty() {
                return Some(Err(("refused", "the chord track is already empty".into())));
            }
            let n = p.tools.chords.len();
            p.tools.chords.clear();
            Ok(json!({"removed": n}))
        }
        "groove.extract" => {
            let g = json!({"name": a["name"], "step_ticks": a["grid"], "length_ticks": a["grid"].as_i64().unwrap_or(12) * 4, "slot_count": 4});
            p.tools.grooves.retain(|x| x["name"] != a["name"]);
            p.tools.grooves.push(g.clone());
            Ok(json!({"groove": g, "count": p.tools.grooves.len()}))
        }
        "mts.set_note" => {
            let mut f = p.tools.mts.clone().unwrap_or_else(|| (0..128).map(|k| 440.0 * 2f64.powf((k as f64 - 69.0) / 12.0)).collect());
            let (k, hz) = (a["note"].as_i64().unwrap_or(69) as usize, a["frequency"].as_f64().unwrap_or(0.0));
            if k > 127 || hz <= 0.0 {
                return Some(Err(bad("'note' is 0..127 and 'frequency' > 0 Hz")));
            }
            f[k] = hz;
            p.tools.mts = Some(f);
            Ok(json!({"active": true}))
        }
        "mts.reset" => {
            p.tools.mts = None;
            Ok(json!({"active": false}))
        }
        "tuner.set" => {
            p.tools.tuner = a["source"].as_str().unwrap_or("off").into();
            Ok(json!({"source": p.tools.tuner, "reference_hz": 440}))
        }
        _ => return super::session::edit(p, cmd, a),
    };
    Some(r)
}

const EXTRA: &[&str] = &["pan", "probability", "muted", "release_velocity", "slide"];

/// `note.edit` with property fields: the property fields here, the rest as the base fake does.
fn note_edit_extras(p: &mut FProject, a: &Value) -> Reply {
    let c = s(a, "clip")?.to_string();
    let edits: Vec<Value> = a["edits"].as_array().cloned().unwrap_or_default();
    for e in &edits {
        let id = e["note"].as_str().unwrap_or("");
        if !p.notes.iter().any(|n| n.clip == c && n.id == id) {
            return Err(("not_found", format!("no note '{id}'")));
        }
        for (k, lo, hi) in [("pan", -100.0, 100.0), ("probability", 0.0, 1.0), ("release_velocity", -1.0, 200.0), ("muted", 0.0, 1.0), ("slide", 0.0, 1.0)] {
            if let Some(v) = e.get(k).and_then(|v| v.as_f64()) {
                if !(lo..=hi).contains(&v) {
                    return Err(bad(format!("{k} {v} is outside [{lo}, {hi}]")));
                }
            }
        }
    }
    let before = p.tools.extras.clone();
    let mut base = Vec::new();
    for e in &edits {
        let id = e["note"].as_str().unwrap_or("").to_string();
        let m = p.tools.extras.entry(id.clone()).or_default();
        let mut rest = json!({"note": id});
        for (k, v) in e.as_object().into_iter().flatten() {
            if EXTRA.contains(&k.as_str()) { m.insert(k.clone(), v.clone()); } else if k != "note" { rest[k] = v.clone(); }
        }
        if rest.as_object().is_some_and(|o| o.len() > 1) {
            base.push(rest);
        }
    }
    let extras_changed = p.tools.extras != before;
    let r = if base.is_empty() { json!({"edited": 0}) } else { p.edit("note.edit", &json!({"clip": c, "edits": base}))?.unwrap_or(json!({"edited": 0})) };
    let edited = if extras_changed { edits.len() as i64 } else { r["edited"].as_i64().unwrap_or(0) };
    Ok(json!({"clip": c, "edited": edited, "notes": if edited > 0 { json!(edits.iter().map(|e| e["note"].clone()).collect::<Vec<_>>()) } else { json!([]) }}))
}

fn transform(p: &mut FProject, a: &Value, f: impl Fn(&FNote, &Value) -> i64, _arg: &str) -> Reply {
    let c = s(a, "clip")?.to_string();
    known_clip(p, &c)?;
    let snapshot = p.clone();
    let targets: Vec<(String, i64)> = p.notes.iter().filter(|n| n.clip == c && in_scope(&snapshot, a, n)).map(|n| (n.id.clone(), f(n, a))).collect();
    // Measured (W18): a note that would leave the key range stops at its end.
    let targets: Vec<(String, i64)> = targets.into_iter().map(|(id, k)| (id, k.clamp(0, 127))).collect();
    let mut changed = 0;
    for (id, k) in &targets {
        if let Some(n) = p.notes.iter_mut().find(|n| n.id == *id) {
            changed += i64::from(n.key != *k);
            n.key = *k;
        }
    }
    Ok(json!({"clip": c, "notes_changed": changed, "notes_considered": targets.len(), "scope": a["scope"].as_str().unwrap_or("clip")}))
}

fn step_set(p: &mut FProject, a: &Value) -> Reply {
    let c = s(a, "clip")?.to_string();
    known_clip(p, &c)?;
    let st = a["step_ticks"].as_i64().unwrap_or(12).max(1);
    let (mut added, mut removed, mut edited, mut ids) = (0, 0, 0, Vec::new());
    for e in a["edits"].as_array().into_iter().flatten() {
        if let Some(id) = e["note"].as_str() {
            if e["remove"] == true {
                p.notes.retain(|n| n.id != id);
                removed += 1;
                edited += 1;
                continue;
            }
            let Some(n) = p.notes.iter_mut().find(|n| n.id == id) else { return Err(("not_found", format!("no note '{id}'"))) };
            let mut changed = false;
            if let Some(v) = e["velocity"].as_i64() { changed |= n.velocity != v; n.velocity = v; }
            let m = p.tools.extras.entry(id.to_string()).or_default();
            if let Some(v) = e.get("chance").filter(|v| !v.is_null()) { changed |= m.get("probability") != Some(v); m.insert("probability".into(), v.clone()); }
            if let Some(v) = e.get("ratchet").filter(|v| !v.is_null()) { changed |= m.get("ratchet") != Some(v); m.insert("ratchet".into(), v.clone()); }
            if changed {
                edited += 1;
                ids.push(id.to_string());
            }
        } else {
            let (step, key) = (e["step"].as_i64().unwrap_or(0), e["key"].as_i64().unwrap_or(60));
            let n = json!({"key": key, "position": step * st, "length": st, "velocity": e["velocity"].as_i64().unwrap_or(100)});
            let r = p.edit("note.add", &json!({"clip": c, "key": n["key"], "position": n["position"], "length": n["length"], "velocity": n["velocity"]}))?.unwrap_or_default();
            ids.push(r["note"].as_str().unwrap_or("").to_string());
            added += 1;
            edited += 1;
        }
    }
    Ok(json!({"clip": c, "added": added, "removed": removed, "edited": edited, "notes": ids, "step_ticks": st}))
}
