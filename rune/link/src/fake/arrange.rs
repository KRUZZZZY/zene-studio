//! The fake engine's W2 arrangement commands: markers, sections, memory locations, saved
//! selections, the tempo map and time signature, clip edits beyond geometry (fades, slip, repeat,
//! time scale, transpose, lock, loop, polarity, join, split at bars or beats, crossfade, quantise),
//! track flags (colour, icon, lock, visibility, folders), the time range's operations and the
//! automation of device parameters. Shapes and refusals copy the real engine's (measured
//! 2026-11-29 on `0.4.0-alpha.8823`, `~/.cache/zene-tmp/rune-w2/probe*.out`); it is a fixture for
//! the deterministic tests, not a model of the engine: the real-engine tests are the evidence.

use std::collections::BTreeMap;

use serde_json::{Value, json};

use super::project::{FClip, FNote, FProject, Reply};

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
    next: u64,
}

/// Commands whose replies and events carry `changes`.
pub const REPORTING: &[&str] = &["range.fade", "clip.slip", "clip.repeat", "clip.time_scale", "clip.join", "clip.split_at", "clip.crossfade", "clip.quantize", "range.split", "range.delete", "range.crop", "range.insert_time", "range.duplicate", "range.paste"];
/// Interface or session state: answered, never journalled or announced.
pub const NOT_JOURNALLED: &[&str] = &["range.set", "range.copy", "range.get", "automation.mode_set", "marker.jump", "location.recall", "selection.apply", "arrangement.next_transient"];
const FADE_SHAPES: &[&str] = &["linear", "exponential", "logarithmic", "s_curve", "equal_power"];
const LOCK_CHECKED: &[&str] = &["clip.move", "clip.resize", "clip.trim", "clip.delete", "clip.set_mute", "clip.split", "clip.slip", "clip.set_fade", "clip.set_gain"];

type R = Result<Value, (&'static str, String)>;

fn s<'a>(a: &'a Value, k: &str) -> Result<&'a str, (&'static str, String)> {
    a[k].as_str().ok_or(("invalid_args", format!("'{k}' is required")))
}
fn n(a: &Value, k: &str) -> Result<i64, (&'static str, String)> {
    a[k].as_i64().ok_or(("invalid_args", format!("'{k}' is required")))
}
fn nf(what: &str, id: &str) -> (&'static str, String) {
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
        let events: Vec<Value> = self.tempo.iter().map(|(t, b, nu, de)| json!({"tick": t, "bpm": b, "numerator": nu, "denominator": de, "has_tempo": *b > 0, "has_time_signature": *nu > 0, "ramp": false})).collect();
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
        "range.get" => x.range.as_ref().map_or(json!({"active": false}), |(a, b, t)| json!({"active": true, "start": a, "end": b, "tracks": t})),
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
        "automation.get_state" => auto_state(p, a["track"].as_str().unwrap_or("")),
        "control.commands_list" => schema(),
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

/// The schemas of the enumerations the UI reads (copied from the real engine's registry).
fn schema() -> Value {
    let e = |id: &str, arg: &str, list: &[&str]| json!({"id": id, "args_schema": {"properties": {arg: {"type": "string", "enum": list}}}});
    json!({"commands": [
        e("track.add", "type", &["instrument", "pattern", "sample", "automation", "folder", "neutral"]),
        {"id": "arrangement.modes", "args_schema": {"properties": {"overlap": {"enum": ["free", "trim", "crossfade"]}, "ripple": {"enum": ["off", "track", "all"]}}}},
        e("automation.mode_set", "mode", &["off", "read", "touch", "latch", "write"]),
        e("automation.set_curve", "curve", &["clip", "hold", "linear", "smooth", "bend"]),
        e("automation.draw_shape", "shape", &["sine", "triangle", "square", "saw", "random", "adsr"]),
        e("clip.split_at", "at", &["transients", "beats", "bars", "markers", "positions"]),
        {"id": "clip.set_fade", "description": "Set a clip's fade-in and/or fade-out in ticks, with a shape each (linear, exponential, logarithmic, s_curve, equal_power). An omitted argument keeps its current value."},
    ]})
}

fn auto_state(p: &FProject, track: &str) -> Value {
    let params: Vec<Value> = ["Osc 1 volume", "Osc 1 panning"].iter().enumerate().map(|(i, name)| {
        let id = format!("inst/{i}");
        let (lo, hi) = if i == 0 { (0.0, 200.0) } else { (-100.0, 100.0) };
        let lane = p.arr.auto.get(&(track.to_string(), id.clone()));
        let mut v = json!({"id": id, "name": name, "min": lo, "max": hi, "value": if i == 0 { 33.0 } else { 0.0 }, "mode": lane.map_or("read", |l| l.0.as_str()), "automated": lane.is_some_and(|l| !l.1.is_empty() || l.0 != "read")});
        if let Some((_, pts)) = lane {
            v["automated"] = json!(true);
            v["automation"] = json!({"progression": "discrete", "points": pts.iter().map(|(t, x)| json!({"ticks": t, "value": x})).collect::<Vec<_>>()});
        }
        v
    }).collect();
    json!({"tracks": [{"id": track, "parameters": params}], "count": 1})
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
    if LOCK_CHECKED.contains(&cmd) {
        let id = a["clip"].as_str().unwrap_or("");
        if locked(p, id) {
            return Some(Err(("refused", format!("{id} is locked against editing (clip.set_locked / track.set_locked unlocks it)"))));
        }
    }
    let r = match cmd.split('.').next().unwrap_or("") {
        "marker" | "section" | "location" | "selection" => marks(p, cmd, a),
        "clip" => clip_edit(p, cmd, a),
        "track" => track_edit(p, cmd, a),
        "range" => range_edit(p, cmd, a),
        "automation" => auto_edit(p, cmd, a),
        _ => match cmd {
            "transport.tempo_map_add" | "transport.tempo_map_remove" | "transport.tempo_map_clear" | "transport.tempo_map_set_active" => tempo_edit(p, cmd, a),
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
                x.tempo_active = a["active"].as_bool().unwrap_or(true);
                Ok(json!({"tick": t, "event_count": x.tempo.len(), "active": x.tempo_active}))
            }
            "transport.tempo_map_remove" => {
                let t = n(a, "tick")?;
                let before = x.tempo.len();
                x.tempo.retain(|e| e.0 != t);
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

fn clip_idx(p: &FProject, a: &Value) -> Result<usize, (&'static str, String)> {
    let id = s(a, "clip")?;
    p.clips.iter().position(|c| c.id == id).ok_or(nf("clip", id))
}

fn clip_edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<R> {
    if let Some(r) = link_edit(p, cmd, a) {
        return Some(r);
    }
    let known = ["clip.set_fade", "clip.slip", "clip.repeat", "clip.time_scale", "clip.set_transpose", "clip.set_locked", "clip.set_loop", "clip.set_polarity", "clip.join", "clip.split_at", "clip.crossfade", "clip.quantize"];
    if !known.contains(&cmd) {
        return None;
    }
    Some((|| -> R {
        if cmd == "clip.join" || cmd == "clip.quantize" {
            return clips_many(p, cmd, a);
        }
        if cmd == "clip.crossfade" {
            let (o, i) = (s(a, "out")?, s(a, "in")?);
            let (co, ci) = (p.clips.iter().find(|c| c.id == o).cloned().ok_or(nf("clip", o))?, p.clips.iter().find(|c| c.id == i).cloned().ok_or(nf("clip", i))?);
            let ov = co.start + co.length - ci.start;
            if co.track != ci.track || ov <= 0 { return Err(("invalid_args", "the two clips do not overlap on one track".into())); }
            p.arr.clips.entry(o.into()).or_default().fade_out = ov;
            p.arr.clips.entry(i.into()).or_default().fade_in = ov;
            return Ok(json!({"out": o, "in": i, "overlap": ov, "shape": "equal_power"}));
        }
        let i = clip_idx(p, a)?;
        let c = p.clips[i].clone();
        Ok(match cmd {
            "clip.set_fade" => {
                let e = p.arr.clips.entry(c.id.clone()).or_default();
                for k in ["fade_in_shape", "fade_out_shape"] {
                    if let Some(sh) = a[k].as_str() {
                        if !FADE_SHAPES.contains(&sh) { return Err(("invalid_args", format!("'{sh}' is not a fade shape; use linear, exponential, logarithmic, s_curve or equal_power"))); }
                    }
                }
                let (fi, fo) = (a["fade_in"].as_i64().unwrap_or(e.fade_in), a["fade_out"].as_i64().unwrap_or(e.fade_out));
                if fi + fo > c.length { return Err(("invalid_args", format!("fade_in ({fi}) + fade_out ({fo}) do not fit the clip's length ({} ticks)", c.length))); }
                e.fade_in = fi;
                e.fade_out = fo;
                if let Some(sh) = a["fade_in_shape"].as_str() { e.fade_in_shape = sh.into(); }
                if let Some(sh) = a["fade_out_shape"].as_str() { e.fade_out_shape = sh.into(); }
                json!({"clip": c.id, "fade_in": fi, "fade_out": fo})
            }
            "clip.slip" => {
                p.clips[i].offset = n(a, "offset")?;
                json!({"clip": c.id, "offset": p.clips[i].offset})
            }
            "clip.repeat" => {
                let count = a["count"].as_i64().unwrap_or(1);
                if !(1..=64).contains(&count) { return Err(("invalid_args", "count is 1..64".into())); }
                let mut copies = Vec::new();
                for k in 1..=count {
                    let id = p.next_id("clip");
                    p.clips.push(FClip { id: id.clone(), start: c.start + k * c.length, ..c.clone() });
                    let notes: Vec<FNote> = p.notes.iter().filter(|x| x.clip == c.id).cloned().collect();
                    for mut nn in notes { nn.id = p.next_id("note"); nn.clip = id.clone(); p.notes.push(nn); }
                    copies.push(id);
                }
                json!({"clip": c.id, "copies": copies})
            }
            "clip.time_scale" => {
                let f = a["factor"].as_f64().unwrap_or(1.0);
                if !(0.125..=8.0).contains(&f) { return Err(("invalid_args", "factor is 0.125..8".into())); }
                p.clips[i].length = ((c.length as f64) * f).round().max(1.0) as i64;
                for nn in p.notes.iter_mut().filter(|x| x.clip == c.id) {
                    nn.position = (nn.position as f64 * f).round() as i64;
                    nn.length = ((nn.length as f64 * f).round() as i64).max(1);
                }
                json!({"clip": c.id, "factor": f, "length": p.clips[i].length})
            }
            "clip.set_transpose" => {
                let st = n(a, "semitones")?;
                if !(-48..=48).contains(&st) { return Err(("invalid_args", "semitones is -48..48".into())); }
                let e = p.arr.clips.entry(c.id.clone()).or_default();
                let prev = e.transpose;
                e.transpose = st;
                json!({"clip": c.id, "semitones": st, "previous": prev})
            }
            "clip.set_locked" => {
                p.arr.clips.entry(c.id.clone()).or_default().locked = a["locked"].as_bool().unwrap_or(true);
                json!({"clip": c.id, "locked": a["locked"]})
            }
            "clip.set_loop" => {
                p.arr.clips.entry(c.id.clone()).or_default().loop_len = n(a, "length")?;
                json!({"clip": c.id, "length": a["length"]})
            }
            "clip.set_polarity" => {
                if c.kind != "audio" { return Err(("refused", "polarity is a sample clip's".into())); }
                p.arr.clips.entry(c.id.clone()).or_default().inverted = a["inverted"].as_bool().unwrap_or(false);
                json!({"clip": c.id, "inverted": a["inverted"]})
            }
            _ => {
                // clip.split_at bars / beats
                let step = match a["at"].as_str().unwrap_or("") { "bars" => 192, "beats" => 48, _ => return Err(("not_found", "nothing to cut at inside the clip".into())) };
                let mut at = (c.start / step + 1) * step;
                let mut cur = c.id.clone();
                while at < c.start + c.length {
                    let ci = p.clips.iter().position(|x| x.id == cur).unwrap();
                    let left = p.clips[ci].clone();
                    let right = p.next_id("clip");
                    p.clips[ci].length = at - left.start;
                    p.clips.push(FClip { id: right.clone(), start: at, length: left.start + left.length - at, offset: left.offset + (at - left.start), ..left.clone() });
                    cur = right;
                    at += step;
                }
                json!({"clip": c.id})
            }
        })
    })())
}

/// `clip.link_create`, `clip.link_remove`, `clip.set_formant` (shapes from the engine's schema).
fn link_edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<R> {
    if !matches!(cmd, "clip.link_create" | "clip.link_remove" | "clip.set_formant") {
        return None;
    }
    Some((|| -> R {
        let i = clip_idx(p, a)?;
        let id = p.clips[i].id.clone();
        match cmd {
            "clip.link_create" => {
                let members: Vec<String> = a["clips"].as_array().into_iter().flatten().filter_map(|c| c.as_str().map(String::from)).collect();
                if members.is_empty() { return Err(("invalid_args", "'clips' names at least one clip to link".into())); }
                let g = match p.arr.clips.get(&id).map(|x| x.link).filter(|g| *g > 0) { Some(g) => g, None => { p.arr.next += 1; p.arr.next } };
                for m in members.iter().chain(std::iter::once(&id)) {
                    if !p.clips.iter().any(|c| &c.id == m) { return Err(nf("clip", m)); }
                    p.arr.clips.entry(m.clone()).or_default().link = g;
                }
                Ok(json!({"group": g, "members": members}))
            }
            "clip.link_remove" => {
                let x = p.arr.clips.entry(id.clone()).or_default();
                if x.link == 0 { return Err(("invalid_args", format!("{id} is not linked"))); }
                x.link = 0;
                Ok(json!({"removed": id}))
            }
            _ => {
                if p.clips[i].kind != "audio" { return Err(("refused", "formants are a sample clip's".into())); }
                p.arr.clips.entry(id.clone()).or_default().formants = a["keep"].as_bool().unwrap_or(false);
                Ok(json!({"clip": id, "keep": a["keep"]}))
            }
        }
    })())
}

fn clips_many(p: &mut FProject, cmd: &str, a: &Value) -> R {
    let ids: Vec<String> = a["clips"].as_array().into_iter().flatten().filter_map(|c| c.as_str().map(String::from)).collect();
    let mut cs: Vec<FClip> = ids.iter().filter_map(|id| p.clips.iter().find(|c| &c.id == id).cloned()).collect();
    if cs.len() != ids.len() || cs.is_empty() { return Err(("not_found", "a clip is not in the song".into())); }
    if cmd == "clip.quantize" {
        let g = a["grid"].as_i64().unwrap_or(192).max(1);
        for c in &cs {
            if let Some(x) = p.clips.iter_mut().find(|x| x.id == c.id) { x.start = (x.start + g / 2) / g * g; }
        }
        return Ok(json!({"clips": ids}));
    }
    cs.sort_by_key(|c| c.start);
    if cs.iter().any(|c| c.track != cs[0].track || c.kind != "midi") { return Err(("invalid_args", "clip.join glues MIDI clips on one track".into())); }
    let first = cs[0].clone();
    let end = cs.iter().map(|c| c.start + c.length).max().unwrap();
    for c in &cs[1..] {
        for nn in p.notes.iter_mut().filter(|x| x.clip == c.id) { nn.position += c.start - first.start; nn.clip = first.id.clone(); }
        p.clips.retain(|x| x.id != c.id);
    }
    if let Some(x) = p.clips.iter_mut().find(|x| x.id == first.id) { x.length = end - first.start; }
    Ok(json!({"clip": first.id, "joined": cs.len()}))
}

fn track_edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<R> {
    let known = ["track.set_color", "track.set_icon", "track.set_locked", "track.set_visible", "track.set_folder", "track.folder_set_collapsed", "track.set_pinned", "track.move", "track.visibility_show_all"];
    if !known.contains(&cmd) {
        return None;
    }
    Some((|| -> R {
        if cmd == "track.visibility_show_all" {
            for x in p.arr.tracks.values_mut() { x.hidden = false; }
            return Ok(json!({"shown": p.tracks.len()}));
        }
        let id = s(a, "track")?.to_string();
        let i = p.tracks.iter().position(|t| t.id == id).ok_or(nf("track", &id))?;
        let is_folder = |p: &FProject, f: &str| p.tracks.iter().any(|t| t.id == f && t.kind == "folder");
        if cmd == "track.move" {
            let to = n(a, "index")?;
            if to < 0 || to as usize >= p.tracks.len() { return Err(("invalid_args", format!("index {to} is outside the song"))); }
            let t = p.tracks.remove(i);
            p.tracks.insert(to as usize, t);
            return Ok(json!({"track": id, "index": to, "moved": true}));
        }
        if matches!(cmd, "track.folder_set_collapsed" | "track.set_pinned") && !is_folder(p, &id) {
            return Err(("invalid_args", format!("{id} is not a folder track")));
        }
        if cmd == "track.set_folder" {
            let f = a["folder"].as_str().unwrap_or("");
            if !f.is_empty() && !is_folder(p, f) { return Err(("invalid_args", format!("{f} is not a folder track"))); }
        }
        let x = p.arr.tracks.entry(id.clone()).or_default();
        let b = |k: &str| a[k].as_bool().unwrap_or(false);
        match cmd {
            "track.set_color" => x.color = a["color"].as_str().unwrap_or("").into(),
            "track.set_icon" => x.icon = a["icon"].as_str().unwrap_or("").into(),
            "track.set_locked" => x.locked = b("locked"),
            "track.set_visible" => x.hidden = !b("visible"),
            "track.set_folder" => x.folder = a["folder"].as_str().unwrap_or("").into(),
            "track.folder_set_collapsed" => x.collapsed = b("collapsed"),
            _ => x.pinned = b("pinned"),
        }
        Ok(json!({"track": id}))
    })())
}

fn range_edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<R> {
    if cmd == "range.set" {
        let tracks: Vec<String> = match a["tracks"].as_array() {
            Some(t) => t.iter().filter_map(|x| x.as_str().map(String::from)).collect(),
            None => p.tracks.iter().map(|t| t.id.clone()).collect(),
        };
        p.arr.range = Some((a["start"].as_i64().unwrap_or(0), a["end"].as_i64().unwrap_or(0), tracks.clone()));
        return Some(Ok(json!({"active": true, "start": a["start"], "end": a["end"], "tracks": tracks})));
    }
    let Some((st, en, tracks)) = p.arr.range.clone() else { return Some(Err(("refused", "no range is set (range.set)".into()))) };
    let on = |c: &FClip| tracks.contains(&c.track);
    let len = en - st;
    let split_at = |p: &mut FProject, at: i64| {
        let cut: Vec<FClip> = p.clips.iter().filter(|c| on(c) && c.start < at && at < c.start + c.length).cloned().collect();
        for c in cut {
            let right = p.next_id("clip");
            if let Some(x) = p.clips.iter_mut().find(|x| x.id == c.id) { x.length = at - c.start; }
            p.clips.push(FClip { id: right, start: at, length: c.start + c.length - at, offset: c.offset + at - c.start, ..c });
        }
    };
    Some(Ok(match cmd {
        "range.split" => { split_at(p, st); split_at(p, en); json!({"split": true}) }
        "range.fade" => {
            let ids: Vec<String> = p.clips.iter().filter(|c| on(c) && c.kind == "audio" && c.start < en && st < c.start + c.length).map(|c| c.id.clone()).collect();
            for id in &ids {
                let c = p.clips.iter().find(|x| &x.id == id).cloned().unwrap();
                let x = p.arr.clips.entry(id.clone()).or_default();
                if c.start >= st { x.fade_in = (en.min(c.start + c.length) - c.start).min(c.length / 2); }
                if c.start + c.length <= en { x.fade_out = (c.start + c.length - st.max(c.start)).min(c.length / 2); }
            }
            json!({"faded": ids.len()})
        }
        "range.delete" | "range.crop" => {
            split_at(p, st);
            split_at(p, en);
            let inside = |c: &FClip| c.start >= st && c.start + c.length <= en;
            if cmd == "range.delete" { p.clips.retain(|c| !(on(c) && inside(c))) } else { p.clips.retain(|c| !on(c) || inside(c)) }
            if cmd == "range.delete" && a["ripple"].as_bool() == Some(true) {
                for c in p.clips.iter_mut().filter(|c| tracks.contains(&c.track) && c.start >= en) { c.start -= len; }
            }
            json!({"removed": true})
        }
        "range.insert_time" => {
            let l = a["length"].as_i64().unwrap_or(len);
            split_at(p, st);
            for c in p.clips.iter_mut().filter(|c| tracks.contains(&c.track) && c.start >= st) { c.start += l; }
            json!({"length": l})
        }
        "range.copy" => {
            p.arr.copied = p.clips.iter().filter(|c| on(c) && c.start >= st && c.start + c.length <= en).cloned().collect();
            json!({"copied": p.arr.copied.len(), "length": len})
        }
        "range.duplicate" | "range.paste" => {
            if cmd == "range.duplicate" {
                p.arr.copied = p.clips.iter().filter(|c| on(c) && c.start >= st && c.start + c.length <= en).cloned().collect();
            }
            let at = if cmd == "range.duplicate" { en } else { a["position"].as_i64().unwrap_or(st) };
            let copies = p.arr.copied.clone();
            for c in copies {
                let id = p.next_id("clip");
                p.clips.push(FClip { id, start: at + c.start - st, ..c });
            }
            json!({"pasted": p.arr.copied.len()})
        }
        _ => return None,
    }))
}

fn auto_edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<R> {
    let known = ["automation.lane_add", "automation.add_point", "automation.move_point", "automation.remove_point", "automation.set_curve", "automation.clear", "automation.mode_set", "automation.draw_shape"];
    if !known.contains(&cmd) {
        return None;
    }
    Some((|| -> R {
        let (t, par) = (s(a, "track")?.to_string(), s(a, "parameter")?.to_string());
        if !p.tracks.iter().any(|x| x.id == t) { return Err(nf("track", &t)); }
        if !["inst/0", "inst/1"].contains(&par.as_str()) { return Err(nf("parameter", &par)); }
        let (lo, hi) = if par == "inst/0" { (0.0, 200.0) } else { (-100.0, 100.0) };
        let lane = p.arr.auto.entry((t.clone(), par.clone())).or_insert_with(|| ("read".into(), BTreeMap::new()));
        let check = |v: f64| if v < lo || v > hi { Err(("invalid_args", format!("value {v} is outside {lo}..{hi}"))) } else { Ok(v) };
        match cmd {
            "automation.lane_add" => { lane.1.entry(0).or_insert(33.0); }
            "automation.add_point" => { lane.1.insert(n(a, "ticks")?, check(a["value"].as_f64().unwrap_or(0.0))?); }
            "automation.move_point" => {
                let from = n(a, "ticks")?;
                let v = lane.1.remove(&from).ok_or(("not_found", format!("no point at tick {from}")))?;
                lane.1.insert(a["new_ticks"].as_i64().unwrap_or(from), check(a["new_value"].as_f64().unwrap_or(v))?);
            }
            "automation.remove_point" | "automation.set_curve" => {
                let at = n(a, "ticks")?;
                if !lane.1.contains_key(&at) { return Err(("not_found", format!("no point at tick {at}"))); }
                if cmd == "automation.remove_point" { lane.1.remove(&at); }
            }
            "automation.clear" => lane.1.clear(),
            "automation.mode_set" => lane.0 = s(a, "mode")?.into(),
            _ => {
                let (st, en, step) = (n(a, "start")?, n(a, "end")?, a["step"].as_i64().unwrap_or(48).max(1));
                lane.1.retain(|k, _| *k < st || *k > en);
                let mut x = st;
                while x <= en { lane.1.insert(x, (lo + hi) / 2.0); x += step; }
            }
        }
        Ok(json!({"track": t, "parameter": par}))
    })())
}
