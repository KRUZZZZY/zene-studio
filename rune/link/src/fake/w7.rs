//! The fake engine's W7 commands, part one: take lanes and comping (`comp.*`), warp markers
//! (`warp.*`), the sample editor's bakes (`sample.*`), transients and the spectrogram. Each answers
//! in the shape the real engine answered (probed on `0.4.0-alpha.8823`, 2026-11-29:
//! `~/.cache/zene-tmp/rune-w7/p1..p3`), with its rules: before any lane is used every clip of a
//! track is a take of lane 0; a comp selection paints over the composite and neighbouring segments
//! of one lane merge; a lane index is never reused while it exists and removing one sends its
//! segments to the base lane; `comp.audition` and `sample.split_stereo` are not journalled; a warp
//! marker must stay between its neighbours; `mono` converts the whole source only. The rest of
//! W7 is `w7_rec.rs`. A fixture: the real-engine tests are the evidence.

use std::collections::{BTreeMap, BTreeSet};

use serde_json::{Value, json};

use super::project::{FProject, Reply};

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FWarp {
    pub markers: Vec<(i64, i64)>,
    pub tempo_mode: String,
    pub source_tempo: f64,
    pub stretch: String,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FW7 {
    /// Take lanes by track: (index, name), in index order.
    pub lanes: BTreeMap<String, Vec<(i64, String)>>,
    /// A clip's lane tag (absent: lane 0).
    pub lane_of: BTreeMap<String, i64>,
    /// The composite by track: (begin, end, lane).
    pub comp: BTreeMap<String, Vec<(i64, i64, i64)>>,
    pub play_all: BTreeSet<String>,
    /// Session state (the engine does not journal it; this fake keeps it with the project).
    pub audition: BTreeMap<String, i64>,
    pub warp: BTreeMap<String, FWarp>,
    /// A clip's source frames after an edit that changed them, and the gain baked into it (dB).
    pub frames: BTreeMap<String, i64>,
    pub gain: BTreeMap<String, f64>,
    /// The bakes done, by clip (tests read them).
    pub bakes: BTreeMap<String, Vec<String>>,
    /// `w7_rec.rs`'s state.
    pub rec: super::w7_rec::FRec,
}

/// Commands the engine does not journal (measured).
pub const NOT_JOURNALLED: &[&str] = &["comp.audition", "sample.split_stereo"];

fn bad(m: impl Into<String>) -> (&'static str, String) {
    ("invalid_args", m.into())
}
fn nf(m: impl Into<String>) -> (&'static str, String) {
    ("not_found", m.into())
}
fn s<'a>(a: &'a Value, k: &str) -> Result<&'a str, (&'static str, String)> {
    a[k].as_str().ok_or(bad(format!("'{k}' is required")))
}

/// `args` with the play head as `_position` (punch reads and Punch Here).
pub fn with_position(args: &Value, at: i64) -> Value {
    let mut v = if args.is_object() { args.clone() } else { json!({}) };
    v["_position"] = json!(at);
    v
}

/// Frames a tick at the project's tempo (44.1 kHz sources).
pub fn fpt(p: &FProject) -> f64 {
    44_100.0 * 60.0 / (p.tempo.max(1) as f64 * 48.0)
}

/// An audio clip's source frames: an edit's, else its file's.
pub fn frames_of(p: &FProject, clip: &str) -> Option<i64> {
    if let Some(f) = p.w7.frames.get(clip) {
        return Some(*f);
    }
    let c = p.clips.iter().find(|c| c.id == clip)?;
    if let Some(t) = p.takes.get(clip) {
        return Some(t.0);
    }
    let path = c.path.as_ref()?;
    p.library.iter().find(|e| e.path == *path).map(|e| e.frames())
}

/// The fields `clip.get_state` adds for an audio clip (frames, window start, channels).
pub fn clip_fields(p: &FProject, clip: &str) -> Value {
    match (frames_of(p, clip), p.clips.iter().find(|c| c.id == clip)) {
        (Some(f), Some(c)) => json!({"frames": f, "channels": 2, "layout": "stereo", "start_frame": (c.offset as f64 * fpt(p)).round() as i64}),
        _ => json!({}),
    }
}

fn audio_clip<'a>(p: &'a FProject, a: &Value) -> Result<(&'a super::project::FClip, i64), (&'static str, String)> {
    let id = s(a, "clip")?;
    let c = p.clips.iter().find(|c| c.id == id).ok_or(nf(format!("no clip '{id}'")))?;
    let f = frames_of(p, id).ok_or(("refused", format!("'{id}' is not an audio clip")))?;
    Ok((c, f))
}

impl FW7 {
    fn lanes_json(&self, p: &FProject, track: &str) -> Value {
        let lanes = self.lanes.get(track).cloned().unwrap_or_default();
        json!(lanes.iter().map(|(i, n)| {
            let takes: Vec<&str> = p.clips.iter().filter(|c| c.track == track && c.kind != "pattern" && self.lane_of.get(&c.id).copied().unwrap_or(0) == *i).map(|c| c.id.as_str()).collect();
            json!({"lane": i, "name": n, "take_count": takes.len(), "takes": takes})
        }).collect::<Vec<_>>())
    }
    fn composite(&self, p: &FProject, track: &str) -> Value {
        let segs = self.comp.get(track).cloned().unwrap_or_default();
        let resolved: Vec<Value> = segs.iter().map(|(b, e, l)| {
            let clip = p.clips.iter().find(|c| c.track == track && self.lane_of.get(&c.id).copied().unwrap_or(0) == *l && c.start <= *b && c.start + c.length > *b);
            match clip {
                Some(c) => json!({"begin": b, "end": e, "lane": l, "length": e - b, "srcpos": 0, "clip": c.id, "frame": ((b - c.start + c.offset) as f64 * fpt(p)).round() as i64, "status": "bound"}),
                None => json!({"begin": b, "end": e, "lane": l, "length": e - b, "srcpos": 0, "status": "gap"}),
            }
        }).collect();
        json!({"begin": segs.first().map_or(0, |x| x.0), "end": segs.last().map_or(0, |x| x.1), "comped": !segs.is_empty(), "count": segs.len(),
            "segments": segs.iter().map(|(b, e, l)| json!({"begin": b, "end": e, "lane": l, "length": e - b, "srcpos": 0})).collect::<Vec<_>>(), "resolved": resolved})
    }
    fn state(&self, p: &FProject, track: &str) -> Value {
        let lanes = self.lanes_json(p, track);
        let takes: usize = lanes.as_array().map_or(0, |a| a.iter().map(|l| l["take_count"].as_u64().unwrap_or(0) as usize).sum());
        json!({"track": track, "name": p.tracks.iter().find(|t| t.id == track).map(|t| t.name.clone()).unwrap_or_default(), "lane_count": lanes.as_array().map_or(0, |a| a.len()),
            "lanes": lanes, "take_count": takes, "composite": self.composite(p, track), "play_all_takes": self.play_all.contains(track), "take_groups": []})
    }
    /// Whether the lane's takes cover all of [begin, end) without a hole (`comp.select_group` asks this).
    pub(super) fn covers(&self, p: &FProject, track: &str, lane: i64, begin: i64, end: i64) -> bool {
        let mut takes: Vec<(i64, i64)> = p.clips.iter().filter(|c| c.track == track && self.lane_of.get(&c.id).copied().unwrap_or(0) == lane).map(|c| (c.start, c.start + c.length)).collect();
        takes.sort();
        takes.iter().fold(begin, |to, (s, e)| if *s <= to { to.max(*e) } else { to }) >= end
    }
    fn has_lane(&self, track: &str, lane: i64) -> Result<(), (&'static str, String)> {
        let lanes = self.lanes.get(track).cloned().unwrap_or_default();
        if lanes.iter().any(|x| x.0 == lane) {
            return Ok(());
        }
        let list: Vec<String> = lanes.iter().map(|x| x.0.to_string()).collect();
        Err(nf(format!("{track} has no take lane {lane} (its lanes: {}); add one with comp.lane_add", list.join(", "))))
    }
    /// Sort and merge neighbouring segments of one lane.
    fn merge(&mut self, track: &str) {
        let segs = self.comp.entry(track.into()).or_default();
        segs.sort();
        let mut out: Vec<(i64, i64, i64)> = Vec::new();
        for x in segs.drain(..) {
            match out.last_mut() {
                Some(l) if l.2 == x.2 && l.1 == x.0 => l.1 = x.1,
                _ => out.push(x),
            }
        }
        *segs = out;
    }
    fn paint(&mut self, track: &str, b: i64, e: i64, lane: i64) {
        let segs = self.comp.entry(track.into()).or_default();
        let mut out = Vec::new();
        for (sb, se, sl) in segs.drain(..) {
            if se <= b || sb >= e {
                out.push((sb, se, sl));
                continue;
            }
            if sb < b {
                out.push((sb, b, sl));
            }
            if se > e {
                out.push((e, se, sl));
            }
        }
        out.push((b, e, lane));
        *segs = out;
        self.merge(track);
    }
}

fn track_of<'a>(p: &FProject, a: &'a Value) -> Result<&'a str, (&'static str, String)> {
    let t = s(a, "track")?;
    if p.tracks.iter().any(|x| x.id == t) { Ok(t) } else { Err(nf(format!("no track '{t}'"))) }
}

pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if let Some(r) = super::w7_rec::read(p, cmd, a) {
        return Some(r);
    }
    let w = &p.w7;
    Some(match cmd {
        "comp.get_state" => track_of(p, a).map(|t| w.state(p, t)),
        "comp.lane_list" => Ok(json!({"tracks": p.tracks.iter().filter(|t| w.lanes.contains_key(&t.id) && a["track"].as_str().is_none_or(|x| x == t.id)).map(|t| json!({"track": t.id, "name": t.name, "lanes": w.lanes_json(p, &t.id)})).collect::<Vec<_>>()})),
        "warp.list" => audio_clip(p, a).map(|(c, _)| warp_json(p, &c.id)),
        "clip.transients" => audio_clip(p, a).map(|(c, f)| {
            let step = (48.0 * fpt(p)) as i64;
            let start = (c.offset as f64 * fpt(p)) as i64;
            let tr: Vec<Value> = (0..).map(|k| k * step + 512).take_while(|x| *x < f).map(|x| json!({"frame": x, "tick": ((x - start) as f64 / fpt(p)).round() as i64})).collect();
            json!({"clip": c.id, "count": tr.len(), "transients": tr})
        }),
        "sample.spectrogram" => audio_clip(p, a).map(|(c, _)| {
            let (rows, bands) = (a["rows"].as_i64().unwrap_or(128), a["bands"].as_i64().unwrap_or(64));
            let g = w.gain.get(&c.id).copied().unwrap_or(0.0);
            json!({"clip": c.id, "bands": bands, "low_hz": 30, "high_hz": 22050, "rows": (0..rows).map(|_| (0..bands).map(|j| -20.0 - 3.0 * j as f64 + g).collect::<Vec<_>>()).collect::<Vec<_>>()})
        }),
        _ => return None,
    })
}

fn warp_json(p: &FProject, clip: &str) -> Value {
    let w = p.w7.warp.get(clip).cloned().unwrap_or_default();
    json!({"clip": clip, "marker_count": w.markers.len(), "markers": w.markers.iter().enumerate().map(|(i, (f, o))| json!({"index": i, "source_frame": f, "offset_ticks": o})).collect::<Vec<_>>(),
        "max_markers": 128, "tempo_mode": if w.tempo_mode.is_empty() { "follow" } else { w.tempo_mode.as_str() }, "source_tempo": w.source_tempo,
        "stretch": if w.stretch.is_empty() { "re_pitch" } else { w.stretch.as_str() }, "warped": !w.markers.is_empty(), "transient_count": 0})
}

/// `sample.peaks` with `encoding: json` on a clip: min/max pairs over the source frames asked for,
/// with the gain baked into it (the fake's library peaks are base64 only).
pub fn peaks_json(p: &FProject, a: &Value) -> Option<Reply> {
    let id = a["clip"].as_str()?;
    let n = frames_of(p, id)?;
    let b = a["buckets"].as_i64().unwrap_or(0);
    if !(1..=8192).contains(&b) {
        return Some(Err(bad(format!("buckets: {b} is outside 1..8192"))));
    }
    let (start, end) = (a["start_frame"].as_i64().unwrap_or(0).clamp(0, n), a["end_frame"].as_i64().unwrap_or(n).clamp(0, n));
    if end <= start {
        return Some(Err(bad(format!("the range [{start}, {end}) has no frames"))));
    }
    let g = 10f64.powf(p.w7.gain.get(id).copied().unwrap_or(0.0) / 20.0);
    let vals: Vec<f64> = super::library::peaks(n, start, end, b).iter().map(|v| (*v as f64 * g).clamp(-1.0, 1.0)).collect();
    let c = p.clips.iter().find(|c| c.id == id)?;
    let s0 = (c.offset as f64 * fpt(p)).round() as i64;
    let s1 = (s0 + (c.length as f64 * fpt(p)).round() as i64).min(n);
    Some(Ok(json!({"clip": id, "encoding": "json", "buckets": vals.len() / 2, "requested_buckets": b, "start_frame": start, "end_frame": end, "frames": n, "values": vals,
        "frames_per_tick": fpt(p), "sample_rate": 44100, "window": {"source_in": s0, "source_out": s1}, "status": "ready", "channels": 1})))
}

pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if let Some(r) = super::w7_rec::edit(p, cmd, a) {
        return Some(r);
    }
    let group = cmd.split('.').next().unwrap_or("");
    Some(match group {
        "comp" => comp(p, cmd, a)?,
        "warp" => warp(p, cmd, a)?,
        "sample" => sample(p, cmd, a)?,
        _ => return None,
    })
}

fn comp(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let snap = p.clone();
    let t = match cmd {
        "comp.assign" | "comp.split_passes" => None,
        _ => Some(match track_of(&snap, a) { Ok(t) => t.to_string(), Err(e) => return Some(Err(e)) }),
    };
    let w = &mut p.w7;
    Some((|| -> Reply {
        match cmd {
            "comp.lane_add" => {
                let t = t.unwrap_or_default();
                let lanes = w.lanes.entry(t.clone()).or_default();
                let i = (0..).find(|i| !lanes.iter().any(|x| x.0 == *i)).unwrap_or(0);
                let name = a["name"].as_str().filter(|n| !n.is_empty()).map_or(format!("Lane {i}"), String::from);
                lanes.push((i, name.clone()));
                lanes.sort();
                let n = lanes.len();
                Ok(json!({"lane": i, "lane_count": n, "lanes": w.lanes_json(&snap, &t), "name": name, "track": t}))
            }
            "comp.lane_remove" => {
                let t = t.unwrap_or_default();
                let lane = a["lane"].as_i64().unwrap_or(-1);
                w.has_lane(&t, lane).map_err(|e| nf(e.1.replace("; add one with comp.lane_add", "")))?;
                w.lanes.entry(t.clone()).or_default().retain(|x| x.0 != lane);
                let base = w.lanes.get(&t).and_then(|l| l.first()).map(|x| x.0);
                match base {
                    Some(b) => w.comp.entry(t.clone()).or_default().iter_mut().filter(|x| x.2 == lane).for_each(|x| x.2 = b),
                    None => { w.comp.remove(&t); }
                }
                w.merge(&t);
                Ok(json!({"track": t, "lane": lane, "composite": w.composite(&snap, &t)}))
            }
            "comp.assign" => {
                let id = s(a, "clip")?;
                let c = snap.clips.iter().find(|c| c.id == id).ok_or(nf(format!("no clip '{id}'")))?;
                let lane = a["lane"].as_i64().unwrap_or(-1);
                w.has_lane(&c.track, lane)?;
                let prev = w.lane_of.insert(id.into(), lane).unwrap_or(0);
                Ok(json!({"clip": id, "lane": lane, "previous_lane": prev, "track": c.track, "lanes": w.lanes_json(&snap, &c.track)}))
            }
            "comp.select" => {
                let t = t.unwrap_or_default();
                let (b, e, lane) = (a["begin"].as_i64().unwrap_or(0), a["end"].as_i64().unwrap_or(0), a["lane"].as_i64().unwrap_or(-1));
                w.has_lane(&t, lane)?;
                if e <= b {
                    return Err(bad("'end' must be past 'begin'"));
                }
                w.paint(&t, b, e, lane);
                Ok(json!({"track": t, "begin": b, "end": e, "lane": lane, "srcpos": 0, "composite": w.composite(&snap, &t)}))
            }
            "comp.cycle" => {
                let t = t.unwrap_or_default();
                let tick = a["tick"].as_i64().unwrap_or(0);
                let seg = w.comp.get(&t).and_then(|v| v.iter().find(|x| tick >= x.0 && tick < x.1).copied()).ok_or(nf(format!("{t} has no comp segment at tick {tick}")))?;
                let lanes: Vec<i64> = w.lanes.get(&t).map(|l| l.iter().map(|x| x.0).collect()).unwrap_or_default();
                let i = lanes.iter().position(|l| *l == seg.2).unwrap_or(0) as i64;
                let d = if a["direction"] == "previous" { -1 } else { 1 };
                let next = lanes[(i + d).rem_euclid(lanes.len().max(1) as i64) as usize];
                w.paint(&t, seg.0, seg.1, next);
                Ok(json!({"track": t, "begin": seg.0, "end": seg.1, "lane": next, "previous_lane": seg.2}))
            }
            "comp.move_edge" => {
                let t = t.unwrap_or_default();
                let (tick, to) = (a["tick"].as_i64().unwrap_or(0), a["to"].as_i64().unwrap_or(0));
                let segs = w.comp.entry(t.clone()).or_default();
                let i = (1..segs.len()).filter(|i| segs[*i - 1].1 == segs[*i].0).min_by_key(|i| (segs[*i].0 - tick).abs()).ok_or(nf("the composite has no boundary between two takes"))?;
                if to <= segs[i - 1].0 || to >= segs[i].1 {
                    return Err(("refused", format!("the boundary cannot move to {to}: it must stay inside {}..{}", segs[i - 1].0, segs[i].1)));
                }
                segs[i - 1].1 = to;
                segs[i].0 = to;
                Ok(json!({"track": t, "edge": to}))
            }
            "comp.audition" => {
                let t = t.unwrap_or_default();
                let lane = a["lane"].as_i64().filter(|l| *l >= 0);
                let prev = match lane { Some(l) => w.audition.insert(t.clone(), l), None => w.audition.remove(&t) };
                Ok(json!({"track": t, "auditioning": lane, "previous": prev}))
            }
            "comp.play_all_takes" => {
                let t = t.unwrap_or_default();
                let on = a["enabled"].as_bool().unwrap_or(false);
                let prev = if on { !w.play_all.insert(t.clone()) } else { w.play_all.remove(&t) };
                Ok(json!({"track": t, "enabled": on, "previous": prev}))
            }
            "comp.rebuild" => {
                let t = t.unwrap_or_default();
                w.merge(&t);
                Ok(json!({"track": t, "composite": w.composite(&snap, &t)}))
            }
            _ => Err(("refused", format!("{cmd}: not modelled by the fake engine (the real-engine tests cover it)"))),
        }
    })())
}

fn warp(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if cmd == "warp.list" {
        return None;
    }
    let (c, _) = match audio_clip(p, a) { Ok(x) => x, Err(e) => return Some(Err(e)) };
    let id = c.id.clone();
    let transients: Vec<(i64, i64)> = read(p, "clip.transients", &json!({"clip": id})).and_then(Result::ok).and_then(|v| v["transients"].as_array().map(|t| t.iter().map(|x| (x["frame"].as_i64().unwrap_or(0), x["tick"].as_i64().unwrap_or(0))).collect())).unwrap_or_default();
    let w = p.w7.warp.entry(id.clone()).or_default();
    let (frame, off) = (a["source_frame"].as_i64().unwrap_or(-1), a["offset_ticks"].as_i64().unwrap_or(0));
    let r: Result<(), (&'static str, String)> = match cmd {
        "warp.add" => {
            if w.markers.iter().any(|m| m.0 == frame) {
                Err(bad(format!("a marker already pins source frame {frame}")))
            } else {
                w.markers.push((frame, off));
                w.markers.sort();
                if w.markers.windows(2).any(|x| x[1].1 <= x[0].1) {
                    w.markers.retain(|m| m.0 != frame);
                    Err(bad("the markers would be out of order in timeline position"))
                } else {
                    Ok(())
                }
            }
        }
        "warp.move" => match w.markers.iter().position(|m| m.0 == frame) {
            None => Err(nf(format!("no marker pins source frame {frame}"))),
            Some(i) => {
                let lo = if i > 0 { w.markers[i - 1].1 } else { i64::MIN + 1 };
                let hi = w.markers.get(i + 1).map_or(i64::MAX, |m| m.1);
                if off <= lo || off >= hi {
                    Err(bad(format!("offset {off} for the marker at source frame {frame} is outside {}..{}: a marker must stay strictly between its neighbours in timeline position", lo + 1, hi - 1)))
                } else {
                    w.markers[i].1 = off;
                    Ok(())
                }
            }
        },
        "warp.remove" => match w.markers.iter().position(|m| m.0 == frame) {
            None => Err(nf(format!("no marker pins source frame {frame}"))),
            Some(i) => {
                w.markers.remove(i);
                Ok(())
            }
        },
        "warp.quantize" => {
            let g = a["grid"].as_i64().unwrap_or(48).max(1);
            w.markers = transients.iter().map(|(f, t)| (*f, ((t + g / 2) / g) * g)).collect();
            w.markers.dedup_by_key(|m| m.1);
            Ok(())
        }
        "warp.stretch" => {
            w.stretch = a["mode"].as_str().unwrap_or("re_pitch").replace("resample", "re_pitch");
            Ok(())
        }
        "warp.set" => {
            if let Some(m) = a["markers"].as_array() {
                w.markers = m.iter().map(|x| (x["source_frame"].as_i64().unwrap_or(0), x["offset_ticks"].as_i64().unwrap_or(0))).collect();
            }
            if let Some(m) = a["mode"].as_str() {
                w.tempo_mode = m.into();
            }
            if let Some(t) = a["source_tempo"].as_f64() {
                w.source_tempo = t;
            }
            Ok(())
        }
        _ => return None,
    };
    Some(r.map(|_| warp_json(p, &id)))
}

fn sample(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if matches!(cmd, "sample.peaks" | "sample.read" | "sample.spectrogram" | "sample.release" | "sample.generate") {
        return None;
    }
    let (c, n) = match audio_clip(p, a) { Ok(x) => x, Err(e) => return Some(Err(e)) };
    let (id, len) = (c.id.clone(), c.length);
    let whole = (len as f64 * fpt(p)).round() as i64 >= n && c.offset == 0;
    let mut frames = n;
    let r = (|| -> Reply {
        match cmd {
            "sample.edit_range" => {
                let op = s(a, "op")?;
                let (from, to) = (a["from"].as_i64().unwrap_or(-1), a["to"].as_i64().unwrap_or(-1));
                if op == "mono" && (from != 0 || to != n) {
                    return Err(("refused", format!("'mono' converts the whole source: use from 0 and to {n}")));
                }
                if from < 0 || to <= from || to > n {
                    return Err(bad("a range 'from' < 'to' inside the source, and an 'op'"));
                }
                match op {
                    "delete" => frames = n - (to - from),
                    "crop" => frames = to - from,
                    _ => {}
                }
                Ok(json!({"clip": id, "op": op, "frames": frames, "channels": 2, "layout": "stereo", "sample_rate": 44100, "window": [0, frames]}))
            }
            "sample.amplify" => Ok(json!({"clip": id, "frames": n, "gain_db": a["gain_db"], "sample_rate": 44100})),
            "sample.normalize" => {
                let before = -6.02 + p.w7.gain.get(&id).copied().unwrap_or(0.0);
                let target = a["target_db"].as_f64().unwrap_or(0.0);
                Ok(json!({"clip": id, "frames": n, "peak_before_db": before, "applied_gain_db": target - before, "target_db": target, "sample_rate": 44100}))
            }
            "sample.fade" => Ok(json!({"clip": id, "frames": n, "direction": a["direction"], "sample_rate": 44100})),
            "sample.reverse" => Ok(json!({"clip": id, "frames": n, "sample_rate": 44100})),
            "sample.crop" if whole => Err(("refused", "the clip plays its whole source: nothing to crop".into())),
            "sample.crop" => {
                frames = (len as f64 * fpt(p)).round() as i64;
                Ok(json!({"clip": id, "frames": frames, "sample_rate": 44100}))
            }
            "sample.make_unique" => Ok(json!({"clip": id, "frames": n})),
            "sample.split_stereo" => Ok(json!({"clip": id, "frames": n, "channels": 2, "layout": "stereo", "left_path": a["left_path"], "right_path": a["right_path"]})),
            _ => Err(("not_found", format!("no command '{cmd}'"))),
        }
    })();
    if let Ok(v) = &r {
        let w = &mut p.w7;
        if frames != n {
            w.frames.insert(id.clone(), frames);
        }
        let g = match cmd {
            "sample.amplify" => a["gain_db"].as_f64(),
            "sample.normalize" => v["applied_gain_db"].as_f64(),
            _ => None,
        };
        if let Some(g) = g {
            *w.gain.entry(id.clone()).or_default() += g;
        }
        if cmd != "sample.split_stereo" {
            w.bakes.entry(id).or_default().push(a["op"].as_str().map_or(cmd.to_string(), |o| format!("{cmd}:{o}")));
        }
    }
    Some(r)
}
