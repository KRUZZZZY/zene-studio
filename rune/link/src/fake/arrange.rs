//! The fake engine's W2 arrangement commands: markers, sections, memory locations, saved
//! selections, the tempo map and time signature, clip edits beyond geometry (fades, slip, repeat,
//! time scale, transpose, lock, loop, polarity, join, split at bars or beats, crossfade, quantise),
//! track flags (colour, icon, lock, visibility, folders), the time range's operations and the
//! automation of device parameters. Shapes and refusals copy the real engine's (measured
//! 2026-11-29 on `0.4.0-alpha.8823`, `~/.cache/zene-tmp/rune-w2/probe*.out`); it is a fixture for
//! the deterministic tests, not a model of the engine: the real-engine tests are the evidence.

use std::collections::BTreeMap;

use serde_json::{Value, json};

use super::project::{FClip, FProject, Reply};

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FClipX {
    pub fade_in: i64,
    pub fade_out: i64,
    pub fade_in_shape: String,
    pub fade_out_shape: String,
    pub transpose: i64,
    pub locked: bool,
    pub inverted: bool,
    pub loop_len: i64,
    /// Link group (0: none) and the formant hold.
    pub link: u64,
    pub formants: bool,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FTrackX {
    pub color: String,
    pub icon: String,
    pub locked: bool,
    pub hidden: bool,
    pub folder: String,
    pub collapsed: bool,
    pub pinned: bool,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FArrange {
    pub markers: Vec<(String, i64, String)>,
    pub sections: Vec<(String, i64, i64, String)>,
    pub locations: Vec<(String, i64)>,
    pub selections: Vec<(String, Vec<String>)>,
    /// (tick, bpm or 0, numerator or 0, denominator or 0).
    pub tempo: Vec<(i64, i64, i64, i64)>,
    pub tempo_active: bool,
    pub sig: (i64, i64),
    pub clips: BTreeMap<String, FClipX>,
    pub tracks: BTreeMap<String, FTrackX>,
    pub range: Option<(i64, i64, Vec<String>)>,
    pub copied: Vec<FClip>,
    /// (track, parameter) -> (mode, points by tick).
    pub auto: BTreeMap<(String, String), (String, BTreeMap<i64, f64>)>,
    pub modes: BTreeMap<String, Value>,
    /// W8: (owner, parameter) -> the automation track carrying its clip (`automation.lane_add`), and
    /// the owners whose lanes are folded (`automation.lanes_set_collapsed`).
    pub lanes: BTreeMap<(String, String), String>,
    pub lanes_folded: BTreeMap<String, bool>,
    /// W8: tempo events that ramp to the next tempo, and the maps this fake wrote as MIDI files.
    pub tempo_ramps: std::collections::BTreeSet<i64>,
    pub smf: BTreeMap<String, Vec<(i64, i64, i64, i64)>>,
    pub extra: super::extras::FExtra,
    pub console: super::console::FConsole,
    pub(super) next: u64,
}

/// Commands whose replies and events carry `changes`.
pub const REPORTING: &[&str] = &["range.fade", "clip.slip", "clip.repeat", "clip.time_scale", "clip.join", "clip.split_at", "clip.crossfade", "clip.quantize", "range.split", "range.delete", "range.crop", "range.insert_time", "range.duplicate", "range.paste"];
/// Interface or session state: answered, never journalled or announced.
// `automation.mode_set` is journalled since the engine's mode-set-undo fix (0.4.0-alpha.8829).
pub const NOT_JOURNALLED: &[&str] = &["range.set", "range.copy", "range.get", "marker.jump", "location.recall", "selection.apply", "arrangement.next_transient", "interchange.smf_export", "track.preset_save", "window.mixer_view", "oop.restart"];
// W11: `meter.arm` and `meter.set_peak_watch` are undo steps in the engine (measured on 0.4.0-alpha.8831: arm 16->17,
// disarm 18->19; W8 measured the same), so they are journalled here too (a re-arm of an armed tap makes none there).
// A peak watch call that changes neither value (no arguments: a report) is no step and no event (`studio::noop`).
pub(super) const FADE_SHAPES: &[&str] = &["linear", "exponential", "logarithmic", "s_curve", "equal_power"];
const LOCK_CHECKED: &[&str] = &["clip.move", "clip.resize", "clip.trim", "clip.delete", "clip.set_mute", "clip.split", "clip.slip", "clip.set_fade", "clip.set_gain"];

pub(super) type R = Result<Value, (&'static str, String)>;

pub(super) fn s<'a>(a: &'a Value, k: &str) -> Result<&'a str, (&'static str, String)> {
    a[k].as_str().ok_or(("invalid_args", format!("'{k}' is required")))
}
pub(super) fn n(a: &Value, k: &str) -> Result<i64, (&'static str, String)> {
    a[k].as_i64().ok_or(("invalid_args", format!("'{k}' is required")))
}
pub(super) fn nf(what: &str, id: &str) -> (&'static str, String) {
    ("not_found", format!("no {what} '{id}'"))
}

impl FArrange {
    fn id(&mut self, p: &str) -> String {
        self.next += 1;
        format!("{p}-{}", self.next)
    }
    fn markers(&self) -> Value {
        let mut m = self.markers.clone();
        m.sort_by_key(|x| x.1);
        json!(m.iter().map(|(id, t, name)| json!({"marker": id, "tick": t, "name": name, "color": ""})).collect::<Vec<_>>())
    }
    fn sections(&self) -> Value {
        json!(self.sections.iter().map(|(id, a, b, name)| json!({"section": id, "start": a, "end": b, "name": name, "color": ""})).collect::<Vec<_>>())
    }
    fn tempo_json(&self) -> Value {
        let events: Vec<Value> = self.tempo.iter().map(|(t, b, nu, de)| json!({"tick": t, "bpm": b, "numerator": nu, "denominator": de, "has_tempo": *b > 0, "has_time_signature": *nu > 0, "ramp": self.tempo_ramps.contains(t)})).collect();
        json!({"active": self.tempo_active, "event_count": events.len(), "events": events, "max_events": 128, "timesig_at_position": format!("{}/{}", self.sig.0, self.sig.1)})
    }
    pub fn track(&self, id: &str) -> FTrackX {
        self.tracks.get(id).cloned().unwrap_or_default()
    }
}

/// `track.overview`'s W2 fields for one track.
pub fn track_fields(p: &FProject, id: &str) -> Value {
    let x = p.arr.track(id);
    json!({"color": x.color, "icon": x.icon, "folder": x.folder, "visible": !x.hidden})
}

fn locked(p: &FProject, clip: &str) -> bool {
    let track = p.clips.iter().find(|c| c.id == clip).map(|c| c.track.clone()).unwrap_or_default();
    p.arr.clips.get(clip).is_some_and(|x| x.locked) || p.arr.track(&track).locked
}

/// A read this module answers.
pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let x = &p.arr;
    Some(Ok(match cmd {
        "marker.list" => json!({"markers": x.markers(), "max_markers": 512}),
        "section.list" => json!({"sections": x.sections()}),
        "location.list" => json!({"count": x.locations.len(), "locations": x.locations.iter().map(|(n, t)| json!({"name": n, "tick": t})).collect::<Vec<_>>(), "max_entries": 99}),
        "selection.list" => json!({"count": x.selections.len(), "selections": x.selections.iter().map(|(n, c)| json!({"name": n, "clips": c})).collect::<Vec<_>>(), "max_entries": 99}),
        "transport.tempo_map_get" => x.tempo_json(),
        "project.settings" if a.as_object().is_none_or(|o| o.is_empty()) => json!({"numerator": x.sig.0, "denominator": x.sig.1, "tempo": p.tempo}),
        "range.get" => x.range.as_ref().map_or(json!({"active": false}), |(a, b, t)| json!({"active": true, "start": a, "end": b, "tracks": t, "all_tracks": t.len() == p.tracks.len(), "clipboard": p.arr.copied.len()})),
        "arrangement.modes" if a.as_object().is_none_or(|o| o.is_empty()) => modes(p),
        "clip.get_state" => {
            let id = a["clip"].as_str().unwrap_or("");
            let c = p.clips.iter().find(|c| c.id == id)?;
            let mut v = super::clips::clip_state(p, c);
            let e = x.clips.get(id).cloned().unwrap_or_default();
            v["fade_in"] = json!(e.fade_in);
            v["fade_out"] = json!(e.fade_out);
            v["fade_in_shape"] = json!(if e.fade_in_shape.is_empty() { "linear" } else { &e.fade_in_shape });
            v["fade_out_shape"] = json!(if e.fade_out_shape.is_empty() { "linear" } else { &e.fade_out_shape });
            v["transpose"] = json!(e.transpose);
            v["inverted"] = json!(e.inverted);
            v
        }
        "track.get_state" => {
            let id = a["track"].as_str().unwrap_or("");
            let t = p.tracks.iter().find(|t| t.id == id)?;
            let e = x.track(id);
            json!({"id": id, "name": t.name, "type": t.kind, "collapsed": e.collapsed, "pinned": e.pinned, "folder": e.folder, "visible": !e.hidden})
        }
        "automation.get_state" => auto_state(p, a["track"].as_str().unwrap_or(""), a["automated_only"].as_bool().unwrap_or(false)),
        _ if super::extras::read(p, cmd, a).is_some() => return super::extras::read(p, cmd, a),
        // `control.commands_list` is the shared fake catalogue (`surface.rs`, `commands.json`), which holds the
        // real schemas of the commands whose enumerations the arrangement reads.
        _ => return None,
    }))
}

fn modes(p: &FProject) -> Value {
    let mut v = json!({"overlap": p.overlap, "ripple": p.ripple, "snap_to_edges": true, "snap_to_zero_crossings": false, "auto_fade_ms": 0, "automation_follows_clips": true, "show_transients": false});
    for (k, x) in &p.arr.modes {
        v[k] = x.clone();
    }
    v
}

pub(super) const PARAMS: [(&str, &str, f64, f64, f64); 2] = [("inst/0", "Osc 1 volume", 0.0, 200.0, 33.0), ("inst/1", "Osc 1 panning", -100.0, 100.0, 0.0)];

/// `automation.get_state` as the real engine shapes it (measured 2026-11-29, W8 probes): per track,
/// its parameters with mode and, when automated, the clip's points and the lane track carrying it;
/// the owner's fold flag and lane count; a lane track's `follows`. No track: every track, with
/// `automated_only` only those with automation (and only their automated parameters).
pub(super) fn auto_state(p: &FProject, track: &str, only: bool) -> Value {
    let one = |id: &str| -> Option<Value> {
        let t = p.tracks.iter().find(|t| t.id == id)?;
        let follows = p.arr.lanes.iter().find(|(_, l)| l.as_str() == id).map_or(String::new(), |(k, _)| k.0.clone());
        let params: Vec<Value> = if t.kind != "instrument" { Vec::new() } else { PARAMS.iter().filter_map(|(pid, name, lo, hi, val)| {
            let lane = p.arr.auto.get(&(id.to_string(), pid.to_string()));
            let automated = lane.is_some_and(|l| !l.1.is_empty());
            if only && !automated { return None; }
            let mut v = json!({"id": pid, "name": name, "min": lo, "max": hi, "value": val, "mode": lane.map_or("read", |l| l.0.as_str()), "automated": automated, "plugin": "inst"});
            if let (true, Some((_, pts))) = (automated, lane) {
                let lt = p.arr.lanes.get(&(id.to_string(), pid.to_string())).cloned().unwrap_or_default();
                v["automation"] = json!({"progression": "discrete", "track": lt, "point_count": pts.len(), "points": pts.iter().map(|(t, x)| json!({"ticks": t, "value": x, "raw_value": x, "out_value": x, "in_tangent": 0, "out_tangent": 0, "locked_tangents": 0})).collect::<Vec<_>>()});
            }
            Some(v)
        }).collect() };
        if only && params.is_empty() { return None; }
        let lanes = p.arr.lanes.iter().filter(|(k, _)| k.0 == id).count();
        Some(json!({"id": id, "name": t.name, "type": t.kind, "follows": follows, "lanes_collapsed": p.arr.lanes_folded.get(id).copied().unwrap_or(false), "automation_lane_count": lanes, "parameters": params}))
    };
    let tracks: Vec<Value> = if track.is_empty() { p.tracks.iter().filter_map(|t| one(&t.id)).collect() } else { one(track).into_iter().collect() };
    json!({"count": tracks.len(), "track_count": p.tracks.len(), "tracks": tracks})
}

/// Where a jump moves the play head (`marker.jump`, `location.recall`), engine ticks.
pub fn jump_target(p: &FProject, cmd: &str, a: &Value, at: i64) -> Option<Result<(i64, Value), (&'static str, String)>> {
    let x = &p.arr;
    match cmd {
        "marker.jump" => {
            let mut m = x.markers.clone();
            m.sort_by_key(|y| y.1);
            let hit = match a["marker"].as_str() {
                Some(id) => m.iter().find(|y| y.0 == id).cloned(),
                None if a["direction"] == "previous" => m.iter().rev().find(|y| y.1 < at).cloned(),
                None => m.iter().find(|y| y.1 > at).cloned(),
            };
            Some(hit.map(|(id, t, name)| (t, json!({"marker": id, "tick": t, "name": name, "color": ""}))).ok_or(("not_found", "no marker that way".to_string())))
        }
        "location.recall" => {
            let name = a["name"].as_str().unwrap_or("");
            Some(x.locations.iter().find(|l| l.0 == name).map(|l| (l.1, json!({"name": name, "tick": l.1, "restored": ["position"], "skipped": []}))).ok_or(("not_found", format!("no location '{name}'"))))
        }
        _ => None,
    }
}

/// An edit this module carries out; `None` when the command is not one of its.
pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<R> {
    if let Some(r) = super::extras::edit(p, cmd, a) {
        return Some(r);
    }
    if LOCK_CHECKED.contains(&cmd) {
        let id = a["clip"].as_str().unwrap_or("");
        if locked(p, id) {
            return Some(Err(("refused", format!("{id} is locked against editing (clip.set_locked / track.set_locked unlocks it)"))));
        }
    }
    let r = match cmd.split('.').next().unwrap_or("") {
        "marker" | "section" | "location" | "selection" => marks(p, cmd, a),
        "clip" => super::arrange_edit::clip_edit(p, cmd, a),
        "track" => super::arrange_edit::track_edit(p, cmd, a),
        "range" => super::arrange_edit::range_edit(p, cmd, a),
        "automation" => super::arrange_edit::auto_edit(p, cmd, a),
        _ => match cmd {
            "transport.tempo_map_add" | "transport.tempo_map_remove" | "transport.tempo_map_clear" | "transport.tempo_map_set_active" => tempo_edit(p, cmd, a),
            // W8: the map as a MIDI file (the fake keeps what it "wrote" by path; the engine writes a format-1 conductor track).
            "interchange.smf_export" => Some((|| -> R {
                let path = s(a, "path")?.to_string();
                let evs = p.arr.tempo.clone();
                p.arr.smf.insert(path.clone(), evs);
                Ok(json!({"path": path, "events": p.arr.tempo.len()}))
            })()),
            "interchange.smf_import" => Some((|| -> R {
                let path = s(a, "path")?;
                let evs = p.arr.smf.get(path).cloned().ok_or(("not_found", format!("cannot read the MIDI file '{path}'")))?;
                p.arr.tempo = evs;
                p.arr.tempo_active = true;
                Ok(json!({"path": path, "events": p.arr.tempo.len(), "active": true}))
            })()),
            "project.settings" => {
                let x = &mut p.arr;
                if let (Some(nu), Some(de)) = (a["numerator"].as_i64(), a["denominator"].as_i64()) {
                    x.sig = (nu, de);
                }
                Some(Ok(json!({"numerator": x.sig.0, "denominator": x.sig.1})))
            }
            "arrangement.modes" => {
                for (k, v) in a.as_object().into_iter().flatten() {
                    match k.as_str() {
                        "overlap" => p.overlap = v.as_str().unwrap_or("trim").into(),
                        "ripple" => p.ripple = v.as_str().unwrap_or("off").into(),
                        _ => { p.arr.modes.insert(k.clone(), v.clone()); }
                    }
                }
                Some(Ok(modes(p)))
            }
            "sample.reverse" => Some(Ok(json!({"clip": a["clip"]}))),
            _ => None,
        },
    }?;
    Some(r)
}

fn marks(p: &mut FProject, cmd: &str, a: &Value) -> Option<R> {
    let x = &mut p.arr;
    Some((|| -> R {
        Ok(match cmd {
            "marker.add" => {
                let id = x.id("mk");
                let t = a["tick"].as_i64().unwrap_or(0);
                x.markers.push((id.clone(), t, a["name"].as_str().unwrap_or("").into()));
                json!({"marker": id, "tick": t, "markers": x.markers()})
            }
            "marker.remove" => {
                let id = s(a, "marker")?;
                let before = x.markers.len();
                x.markers.retain(|m| m.0 != id);
                if x.markers.len() == before { return Err(nf("marker", id)); }
                json!({"removed": id})
            }
            "marker.set" => {
                let id = s(a, "marker")?;
                let m = x.markers.iter_mut().find(|m| m.0 == id).ok_or(nf("marker", id))?;
                if let Some(t) = a["tick"].as_i64() { m.1 = t; }
                if let Some(nm) = a["name"].as_str() { m.2 = nm.into(); }
                json!({"marker": id})
            }
            "section.add" => {
                let (st, en) = (n(a, "start")?, n(a, "end")?);
                if en <= st { return Err(("invalid_args", "end must be after start".into())); }
                let id = x.id("sec");
                x.sections.push((id.clone(), st, en, a["name"].as_str().unwrap_or("").into()));
                json!({"section": id, "sections": x.sections()})
            }
            "section.remove" => {
                let id = s(a, "section")?;
                x.sections.retain(|m| m.0 != id);
                json!({"removed": id})
            }
            "section.set" => {
                let id = s(a, "section")?;
                let m = x.sections.iter_mut().find(|m| m.0 == id).ok_or(nf("section", id))?;
                if let Some(nm) = a["name"].as_str() { m.3 = nm.into(); }
                json!({"section": id})
            }
            "location.save" => {
                let name = s(a, "name")?.trim().to_string();
                let t = a["tick"].as_i64().unwrap_or(0);
                x.locations.retain(|l| l.0 != name);
                x.locations.push((name.clone(), t));
                json!({"name": name, "tick": t, "captures": ["position"], "changed": true})
            }
            "location.remove" => {
                let name = s(a, "name")?;
                x.locations.retain(|l| l.0 != name);
                json!({"name": name, "count": x.locations.len()})
            }
            "selection.save" => {
                let name = s(a, "name")?.to_string();
                let clips: Vec<String> = a["clips"].as_array().into_iter().flatten().filter_map(|c| c.as_str().map(String::from)).collect();
                if clips.is_empty() { return Err(("refused", "nothing is selected".into())); }
                x.selections.retain(|l| l.0 != name);
                x.selections.push((name.clone(), clips.clone()));
                json!({"name": name, "clips": clips, "changed": true})
            }
            "selection.remove" => {
                let name = s(a, "name")?;
                x.selections.retain(|l| l.0 != name);
                json!({"name": name})
            }
            "selection.apply" => {
                let name = s(a, "name")?;
                let sel = x.selections.iter().find(|l| l.0 == name).ok_or(nf("selection", name))?.1.clone();
                let kept: Vec<String> = sel.iter().filter(|c| p.clips.iter().any(|x| &x.id == *c)).cloned().collect();
                json!({"name": name, "clips": kept, "missing": sel.len() - kept.len()})
            }
            _ => return Err(nf("command", cmd)),
        })
    })())
}

fn tempo_edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<R> {
    let x = &mut p.arr;
    Some((|| -> R {
        match cmd {
            "transport.tempo_map_add" => {
                let t = n(a, "tick")?;
                let (b, nu, de) = (a["bpm"].as_i64().unwrap_or(0), a["numerator"].as_i64().unwrap_or(0), a["denominator"].as_i64().unwrap_or(0));
                if b == 0 && nu == 0 { return Err(("invalid_args", "an event carries a tempo, a time signature or both".into())); }
                match x.tempo.iter_mut().find(|e| e.0 == t) {
                    Some(e) => { if b > 0 { e.1 = b; } if nu > 0 { e.2 = nu; e.3 = de; } }
                    None => x.tempo.push((t, b, nu, de)),
                }
                x.tempo.sort_by_key(|e| e.0);
                if let Some(r) = a["ramp"].as_bool() {
                    if r { x.tempo_ramps.insert(t); } else { x.tempo_ramps.remove(&t); }
                }
                x.tempo_active = a["active"].as_bool().unwrap_or(true);
                Ok(json!({"tick": t, "event_count": x.tempo.len(), "active": x.tempo_active}))
            }
            "transport.tempo_map_remove" => {
                let t = n(a, "tick")?;
                let before = x.tempo.len();
                x.tempo.retain(|e| e.0 != t);
                x.tempo_ramps.remove(&t);
                if before == x.tempo.len() { return Err(("not_found", format!("no tempo-map event at tick {t}"))); }
                Ok(json!({"tick": t, "event_count": x.tempo.len()}))
            }
            "transport.tempo_map_clear" => {
                if x.tempo.is_empty() && !x.tempo_active { return Err(("invalid_args", "the map is already empty and off".into())); }
                x.tempo.clear();
                x.tempo_active = false;
                Ok(json!({"event_count": 0}))
            }
            _ => {
                let on = a["active"].as_bool().unwrap_or(false);
                if on == x.tempo_active { return Err(("invalid_args", "the map is already in that state".into())); }
                x.tempo_active = on;
                Ok(json!({"active": on}))
            }
        }
    })())
}

