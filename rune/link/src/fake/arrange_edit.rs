//! The fake engine's W2 clip, track, range and automation edits (split from `arrange.rs`; same
//! rules: shapes and refusals copy the real engine's, measured 2026-11-29).

use std::collections::BTreeMap;

use serde_json::{Value, json};

use super::arrange::{FADE_SHAPES, R, n, nf, s};
use super::project::{FClip, FNote, FProject};

fn clip_idx(p: &FProject, a: &Value) -> Result<usize, (&'static str, String)> {
    let id = s(a, "clip")?;
    p.clips.iter().position(|c| c.id == id).ok_or(nf("clip", id))
}

pub(super) fn clip_edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<R> {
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
            // W8: the editor's lengths and shapes (the engine's defaults: the overlap, equal power).
            let (ol, il) = (a["out_length"].as_i64().unwrap_or(ov), a["in_length"].as_i64().unwrap_or(ov));
            let (os, is) = (a["out_shape"].as_str().or(a["shape"].as_str()).unwrap_or("equal_power").to_string(), a["in_shape"].as_str().or(a["shape"].as_str()).unwrap_or("equal_power").to_string());
            if a["mode"].as_str().is_some_and(|m| !["clamp", "container"].contains(&m)) { return Err(("invalid_args", "mode is clamp or container".into())); }
            { let x = p.arr.clips.entry(o.into()).or_default(); x.fade_out = ol; x.fade_out_shape = os; }
            { let x = p.arr.clips.entry(i.into()).or_default(); x.fade_in = il; x.fade_in_shape = is; }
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

pub(super) fn track_edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<R> {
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

pub(super) fn range_edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<R> {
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

/// A lane track for (owner, parameter), right under its owner, as `automation.lane_add` makes it.
fn lane_track(p: &mut FProject, owner: &str, par: &str) -> String {
    if let Some(l) = p.arr.lanes.get(&(owner.to_string(), par.to_string())) {
        return l.clone();
    }
    let id = p.next_id("trk");
    let at = p.tracks.iter().position(|t| t.id == owner).map_or(p.tracks.len(), |i| i + 1);
    let name = format!("{}: {}", p.tracks.iter().find(|t| t.id == owner).map_or("", |t| t.name.as_str()), if par == "inst/0" { "Osc 1 volume" } else { "Osc 1 panning" });
    p.tracks.insert(at, super::project::FTrack { id: id.clone(), name, kind: "automation".into(), channel: None, muted: false, soloed: false, muted_own: false, by_solo: false });
    p.arr.lanes.insert((owner.to_string(), par.to_string()), id.clone());
    id
}

pub(super) fn auto_edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<R> {
    if cmd == "automation.lanes_set_collapsed" {
        return Some((|| -> R {
            let t = s(a, "track")?.to_string();
            if !p.tracks.iter().any(|x| x.id == t) { return Err(nf("track", &t)); }
            let on = a["collapsed"].as_bool().ok_or(("invalid_args", "'collapsed' is required".to_string()))?;
            let before = p.arr.lanes_folded.insert(t.clone(), on).unwrap_or(false);
            Ok(json!({"track": t, "collapsed": on, "collapsed_before": before, "lane_count": p.arr.lanes.keys().filter(|k| k.0 == t).count()}))
        })());
    }
    let known = ["automation.lane_add", "automation.add_point", "automation.move_point", "automation.remove_point", "automation.set_curve", "automation.clear", "automation.mode_set", "automation.draw_shape", "automation.transform", "automation.thin"];
    if !known.contains(&cmd) {
        return None;
    }
    Some((|| -> R {
        let (t, par) = (s(a, "track")?.to_string(), s(a, "parameter")?.to_string());
        if !p.tracks.iter().any(|x| x.id == t) { return Err(nf("track", &t)); }
        if !["inst/0", "inst/1"].contains(&par.as_str()) { return Err(nf("parameter", &par)); }
        let (lo, hi) = if par == "inst/0" { (0.0, 200.0) } else { (-100.0, 100.0) };
        if matches!(cmd, "automation.lane_add" | "automation.add_point" | "automation.draw_shape") {
            lane_track(p, &t, &par);
        }
        let lane = p.arr.auto.entry((t.clone(), par.clone())).or_insert_with(|| ("read".into(), BTreeMap::new()));
        let check = |v: f64| if v < lo || v > hi { Err(("invalid_args", format!("value {v} is outside the range {lo}..{hi}"))) } else { Ok(v) };
        match cmd {
            "automation.lane_add" => { lane.1.entry(0).or_insert(if par == "inst/0" { 33.0 } else { 0.0 }); }
            "automation.add_point" => { lane.1.insert(n(a, "ticks")?, check(a["value"].as_f64().unwrap_or(0.0))?); }
            "automation.move_point" => {
                let from = n(a, "ticks")?;
                let to = a["new_ticks"].as_i64().unwrap_or(from);
                let v = *lane.1.get(&from).ok_or(("not_found", format!("{par} has no automation point at tick {from}")))?;
                if to != from && lane.1.contains_key(&to) { return Err(("refused", format!("{par} already has a point at {to}"))); }
                let nv = check(a["new_value"].as_f64().unwrap_or(v))?;
                lane.1.remove(&from);
                lane.1.insert(to, nv);
            }
            "automation.remove_point" | "automation.set_curve" => {
                let at = n(a, "ticks")?;
                if !lane.1.contains_key(&at) { return Err(("not_found", format!("{par} has no automation point at tick {at}"))); }
                if cmd == "automation.remove_point" { lane.1.remove(&at); }
            }
            "automation.clear" => lane.1.clear(),
            "automation.mode_set" => lane.0 = s(a, "mode")?.into(),
            "automation.thin" => {}
            "automation.transform" => {
                // As the engine (measured): value about the range's middle, time about 'start' then the offset.
                let (st, en) = (n(a, "start")?, n(a, "end")?);
                let (vs, ts, to) = (a["value_scale"].as_f64().unwrap_or(1.0), a["time_scale"].as_f64().unwrap_or(1.0), a["time_offset"].as_i64().unwrap_or(0));
                let mid = (lo + hi) / 2.0;
                let moved: Vec<(i64, f64)> = lane.1.iter().filter(|(k, _)| **k >= st && **k <= en).map(|(k, v)| (st + ((*k - st) as f64 * ts).round() as i64 + to, (mid + (v - mid) * vs).clamp(lo, hi))).collect();
                lane.1.retain(|k, _| *k < st || *k > en);
                lane.1.extend(moved);
            }
            _ => {
                let (st, en, step) = (n(a, "start")?, n(a, "end")?, a["step"].as_i64().unwrap_or(48).max(1));
                let (mn, mx) = (a["min"].as_f64().unwrap_or(lo), a["max"].as_f64().unwrap_or(hi));
                let cycles = a["cycles"].as_i64().unwrap_or(1).max(1) as f64;
                lane.1.retain(|k, _| *k < st || *k > en);
                let mut x = st;
                while x <= en {
                    let u = (x - st) as f64 / (en - st).max(1) as f64;
                    lane.1.insert(x, (mn + mx) / 2.0 + (mx - mn) / 2.0 * (u * cycles * std::f64::consts::TAU).sin());
                    x += step;
                }
            }
        }
        let mut out = json!({"track": t, "parameter": par});
        if cmd == "automation.mode_set" { out["mode"] = json!(lane.0); }
        Ok(out)
    })())
}
