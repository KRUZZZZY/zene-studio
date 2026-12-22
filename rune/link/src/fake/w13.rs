//! The fake engine's W13 commands (wave 4): folder routing and summary clips, track versions,
//! tracks on a new bus, the group comp and the Pattern Editor's own tracks. Shapes, refusals and
//! which commands make an undo step copy the real engine's, measured on 0.4.0-alpha.8838
//! (`~/.cache/zene-tmp/rune-w13/probe/p1.out`, `p2.out`, `p4.out`). A refused `track.set_routing`
//! leaves no undo step, as the engine built from 9366e3f4af (8838 left one; never copied here).

use std::collections::{BTreeMap, BTreeSet};

use serde_json::{Value, json};

use super::arrange::{R, n, s};
use super::project::{FClip, FProject};

/// Reads and interface state: answered, never journalled or announced.
pub const NOT_JOURNALLED: &[&str] = &["track.folder_get_state", "track.folder_spans", "track.folder_span_select", "track.version_list", "pattern.get_state"];

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FPatTrack {
    pub id: String,
    pub name: String,
    pub kind: String,
    /// (the song's pattern track, this track's clip for it).
    pub clips: Vec<(String, String)>,
    /// W17: its mute and solo, and the mute it had when a solo began.
    pub muted: bool,
    pub soloed: bool,
    pub before: bool,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FW13 {
    /// Folders in routing mode, with the mixer channel each owns.
    pub routing: BTreeMap<String, String>,
    /// The selected summary clips, kept as their child clips (a summary clip is selected while it
    /// holds one): interface state.
    pub span_sel: BTreeSet<String>,
    /// Track -> (the version playing, name -> its clips).
    pub versions: BTreeMap<String, (String, BTreeMap<String, Vec<FClip>>)>,
    pub pattern_tracks: Vec<FPatTrack>,
    pub buses: u64,
}

fn bad(m: impl Into<String>) -> (&'static str, String) {
    ("invalid_args", m.into())
}
fn refused(m: impl Into<String>) -> (&'static str, String) {
    ("refused", m.into())
}

fn folder_of(p: &FProject, id: &str) -> Result<(), (&'static str, String)> {
    match p.tracks.iter().find(|t| t.id == id) {
        None => Err(("not_found", format!("no track {id} (the song has {})", p.tracks.len()))),
        Some(t) if t.kind != "folder" => Err(refused(format!("{id} is a {} track, not a folder: only a folder holds tracks or carries a mode, a pin or a collapse state", t.kind))),
        Some(_) => Ok(()),
    }
}

/// The tracks inside folder `f`, its sub-folders' too, in song order.
fn kids(p: &FProject, f: &str) -> Vec<String> {
    let inside = |id: &str| {
        let mut at = p.arr.track(id).folder;
        for _ in 0..16 {
            if at == f {
                return true;
            }
            if at.is_empty() {
                return false;
            }
            at = p.arr.track(&at).folder;
        }
        false
    };
    p.tracks.iter().filter(|t| inside(&t.id)).map(|t| t.id.clone()).collect()
}

fn index_of(ch: &str) -> i64 {
    ch.trim_start_matches("ch-").parse().unwrap_or(0)
}

fn folder_state(p: &FProject, f: &str) -> Value {
    let own = p.w13.routing.get(f);
    let t = p.tracks.iter().find(|t| t.id == f);
    let x = p.arr.track(f);
    let direct: Vec<Value> = p.tracks.iter().filter(|t| p.arr.track(&t.id).folder == f)
        .map(|t| json!({"track": t.id, "name": t.name, "type": t.kind, "mixer_channel": own.or(t.channel.as_ref()).map_or(-1, |c| index_of(c))})).collect();
    json!({"track": f, "name": t.map_or("", |t| t.name.as_str()), "mode": if own.is_some() { "routing" } else { "group" }, "routing": own.is_some(), "collapsed": x.collapsed, "pinned": x.pinned,
        "mixer_channel": own.map_or(-1, |c| index_of(c)), "child_count": direct.len(), "children": direct})
}

/// A folder's summary clips: its children's clips, touching or overlapping ones as one stretch.
/// (start, end, clip ids, tracks).
fn spans(p: &FProject, f: &str) -> Vec<(i64, i64, Vec<String>, Vec<String>)> {
    let ks = kids(p, f);
    let mut cs: Vec<&FClip> = p.clips.iter().filter(|c| ks.contains(&c.track)).collect();
    cs.sort_by_key(|c| (c.start, c.id.clone()));
    let mut out: Vec<(i64, i64, Vec<String>, Vec<String>)> = Vec::new();
    for c in cs {
        match out.last_mut() {
            Some(l) if c.start <= l.1 => {
                l.1 = l.1.max(c.start + c.length);
                l.2.push(c.id.clone());
                if !l.3.contains(&c.track) { l.3.push(c.track.clone()); }
            }
            _ => out.push((c.start, c.start + c.length, vec![c.id.clone()], vec![c.track.clone()])),
        }
    }
    for o in &mut out {
        o.3.sort_by_key(|t| ks.iter().position(|k| k == t));
    }
    out
}

fn span_json(p: &FProject, f: &str, x: &(i64, i64, Vec<String>, Vec<String>)) -> Value {
    json!({"folder": f, "start": x.0, "end": x.1, "clips": x.2.len(), "tracks": x.3, "selected": x.2.iter().any(|c| p.w13.span_sel.contains(c))})
}

fn spans_json(p: &FProject, f: &str) -> Vec<Value> {
    spans(p, f).iter().map(|x| span_json(p, f, x)).collect()
}

fn selected_json(p: &FProject) -> Vec<Value> {
    p.tracks.iter().filter(|t| t.kind == "folder").flat_map(|t| spans_json(p, &t.id)).filter(|x| x["selected"] == true).collect()
}

/// The summary clips an edit is aimed at: `spans`, else the selected ones. (folder, start, end, clips).
fn aimed(p: &FProject, a: &Value) -> Result<Vec<(String, i64, i64, Vec<String>)>, (&'static str, String)> {
    let mut out = Vec::new();
    match a["spans"].as_array() {
        Some(list) => {
            for x in list {
                let (f, st, en) = (s(x, "folder")?, n(x, "start")?, n(x, "end")?);
                let hit = spans(p, f).into_iter().find(|y| y.0 == st && y.1 == en).ok_or(("not_found", format!("{f} has no summary clip from {st} to {en} (track.folder_spans lists them)")))?;
                out.push((f.to_string(), hit.0, hit.1, hit.2));
            }
        }
        None => {
            for t in p.tracks.iter().filter(|t| t.kind == "folder") {
                for y in spans(p, &t.id).into_iter().filter(|y| y.2.iter().any(|c| p.w13.span_sel.contains(c))) {
                    out.push((t.id.clone(), y.0, y.1, y.2));
                }
            }
        }
    }
    if out.is_empty() {
        return Err(refused("no summary clip is selected (track.folder_span_select) or named ('spans', 'clips')"));
    }
    Ok(out)
}

fn shift(p: &mut FProject, ids: &[String], delta: i64) -> Result<usize, (&'static str, String)> {
    if p.clips.iter().any(|c| ids.contains(&c.id) && c.start + delta < 0) {
        return Err(bad("'delta' moves the clips, and not before the song's start"));
    }
    let mut moved = 0;
    for c in p.clips.iter_mut().filter(|c| ids.contains(&c.id)) {
        c.start += delta;
        moved += 1;
    }
    Ok(moved)
}

fn resize(p: &mut FProject, a: &Value, aim: &[(String, i64, i64, Vec<String>)]) -> R {
    let (edge, delta) = (s(a, "edge")?, n(a, "delta")?);
    let (mut edited, mut removed) = (0, 0);
    for (f, st, en, ids) in aim {
        let all = spans(p, f);
        let end = edge == "end";
        let to = if end { en + delta } else { st + delta };
        let (lo, hi) = if end { (st + 1, all.iter().map(|y| y.0).filter(|y| y >= en).min().unwrap_or(1919808)) } else { (all.iter().map(|y| y.1).filter(|y| y <= st).max().unwrap_or(0), en - 1) };
        if to < lo || to > hi {
            return Err(refused(format!("the summary clip's edge can go from {lo} to {hi} here, not to {to}")));
        }
        let gone: Vec<String> = p.clips.iter().filter(|c| ids.contains(&c.id) && if end { c.start >= to } else { c.start + c.length <= to }).map(|c| c.id.clone()).collect();
        removed += gone.len();
        p.clips.retain(|c| !gone.contains(&c.id));
        p.notes.retain(|x| !gone.contains(&x.clip));
        for c in p.clips.iter_mut().filter(|c| ids.contains(&c.id)) {
            let ce = c.start + c.length;
            if end && (ce > to || ce == *en) {
                c.length = to - c.start;
                edited += 1;
            } else if !end && (c.start < to || c.start == *st) {
                c.offset += to - c.start;
                c.length = ce - to;
                c.start = to;
                edited += 1;
            }
        }
    }
    Ok(json!({"edited": edited.min(aim.len()), "removed": removed, "spans": spans_json(p, &aim[0].0)}))
}

fn span_edit(p: &mut FProject, cmd: &str, a: &Value) -> R {
    let aim = aimed(p, a)?;
    let ids: Vec<String> = aim.iter().flat_map(|x| x.3.clone()).chain(a["clips"].as_array().into_iter().flatten().filter_map(|c| c.as_str().map(String::from))).collect();
    let f = aim[0].0.clone();
    match cmd {
        "track.folder_span_move" => {
            let moved = shift(p, &ids, n(a, "delta")?)?;
            Ok(json!({"moved": moved, "spans": spans_json(p, &f)}))
        }
        "track.folder_span_delete" => {
            p.clips.retain(|c| !ids.contains(&c.id));
            p.notes.retain(|x| !ids.contains(&x.clip));
            Ok(json!({"removed": ids.len(), "spans": spans_json(p, &f)}))
        }
        "track.folder_span_split" => {
            let at = n(a, "at")?;
            let cut: Vec<String> = p.clips.iter().filter(|c| ids.contains(&c.id) && c.start < at && at < c.start + c.length).map(|c| c.id.clone()).collect();
            if cut.is_empty() {
                return Err(refused(format!("no clip of those crosses tick {at}")));
            }
            for id in &cut {
                let i = p.clips.iter().position(|c| c.id == *id).unwrap();
                let mut right = p.clips[i].clone();
                right.id = p.next_id("clip");
                right.offset += at - right.start;
                right.length = right.start + right.length - at;
                right.start = at;
                p.clips[i].length = at - p.clips[i].start;
                let (left, rid) = (p.clips[i].clone(), right.id.clone());
                for x in p.notes.iter_mut().filter(|x| x.clip == *id && x.position >= left.length) {
                    x.clip = rid.clone();
                    x.position -= left.length;
                }
                if p.w13.span_sel.contains(id) { p.w13.span_sel.insert(rid); }
                p.clips.insert(i + 1, right);
            }
            Ok(json!({"split": cut.len(), "spans": spans_json(p, &f)}))
        }
        _ => resize(p, a, &aim),
    }
}

fn version(p: &mut FProject, cmd: &str, a: &Value) -> R {
    let t = s(a, "track")?.to_string();
    if !p.tracks.iter().any(|x| x.id == t) {
        return Err(("not_found", format!("no track {t} (the song has {})", p.tracks.len())));
    }
    let now: Vec<FClip> = p.clips.iter().filter(|c| c.track == t).cloned().collect();
    let v = p.w13.versions.entry(t.clone()).or_default();
    if cmd != "track.version_list" {
        let name = a["name"].as_str().unwrap_or("").to_string();
        match cmd {
            "track.version_save" if name.is_empty() => return Err(bad("a version needs a name")),
            // The playing version is live (measured, probe p8): leaving it keeps the track as it is now.
            "track.version_save" => {
                let old = std::mem::replace(&mut v.0, name.clone());
                if !old.is_empty() { v.1.insert(old, now.clone()); }
                v.1.insert(name, now);
            }
            _ if !v.1.contains_key(&name) => return Err(("not_found", format!("the track has no version '{name}'"))),
            "track.version_remove" => {
                v.1.remove(&name);
                if v.0 == name { v.0.clear(); }
            }
            _ if v.0 == name => return Err(refused(format!("'{name}' is the version playing"))),
            _ => {
                let old = std::mem::replace(&mut v.0, name.clone());
                if !old.is_empty() { v.1.insert(old, now); }
                let next = v.1[&name].clone();
                p.clips.retain(|c| c.track != t);
                p.clips.extend(next);
            }
        }
    }
    let v = &p.w13.versions[&t];
    Ok(json!({"track": t, "active": v.0, "versions": v.1.keys().collect::<Vec<_>>()}))
}

fn new_bus(p: &mut FProject, a: &Value) -> R {
    let count = a["count"].as_i64().ok_or(bad("args: missing required property 'count'"))?;
    if count < 1 { return Err(bad(format!("count: {count} is below the minimum 1"))); }
    if count > 64 { return Err(bad(format!("count: {count} is above the maximum 64"))); }
    let kind = a["type"].as_str().unwrap_or("instrument");
    if !["instrument", "sample"].contains(&kind) { return Err(bad("type: value not in the allowed set")); }
    p.w13.buses += 1;
    let bus_name = a["bus_name"].as_str().map_or(format!("Bus {}", p.w13.buses), String::from);
    let ch = p.add_channel(&bus_name);
    let base = a["name"].as_str().unwrap_or(if kind == "sample" { "Sample track" } else { "Default preset" });
    let mut made = Vec::new();
    for i in 0..count {
        let id = p.add_track(kind, &if count > 1 { format!("{base} {}", i + 1) } else { base.to_string() });
        // The tracks share the bus: the channel `add_track` made for each is dropped again.
        let own = p.tracks.last_mut().and_then(|t| t.channel.replace(ch.clone()));
        p.channels.retain(|c| Some(&c.id) != own.as_ref());
        made.push(id);
    }
    Ok(json!({"bus_name": bus_name, "channel": ch, "tracks": made, "track_count": p.tracks.len()}))
}

fn comp_group(p: &mut FProject, a: &Value) -> R {
    let tracks: Vec<String> = a["tracks"].as_array().into_iter().flatten().filter_map(|t| t.as_str().map(String::from)).collect();
    if tracks.is_empty() {
        return Err(bad("name the 'tracks' or a 'group'"));
    }
    let (lane, b, e) = (n(a, "lane")?, n(a, "begin")?, n(a, "end")?);
    let before = p.clone();
    for t in &tracks {
        if p.edit("comp.select", &json!({"track": t, "lane": lane, "begin": b, "end": e, "srcpos": a["srcpos"].as_i64().unwrap_or(0)})).is_err() {
            *p = before;
            return Err(refused(format!("{t} cannot take lane {lane} over [{b}, {e}); a lane supports at most 256 spans")));
        }
        if !p.w7.covers(p, t, lane, b, e) {
            *p = before;
            return Err(refused(format!("{t} has no take on lane {lane} covering all of [{b}, {e})")));
        }
    }
    Ok(json!({"tracks": tracks, "lane": lane, "begin": b, "end": e}))
}

/// Every Pattern Editor track holds one clip per pattern (the song's pattern tracks).
fn sync_patterns(p: &mut FProject) -> Vec<String> {
    let pats: Vec<String> = p.tracks.iter().filter(|t| t.kind == "pattern").map(|t| t.id.clone()).collect();
    let mut rows = std::mem::take(&mut p.w13.pattern_tracks);
    for r in &mut rows {
        r.clips.retain(|c| pats.contains(&c.0));
        for pt in &pats {
            if !r.clips.iter().any(|c| c.0 == *pt) {
                r.clips.push((pt.clone(), p.next_id("clip")));
            }
        }
    }
    p.w13.pattern_tracks = rows;
    pats
}

fn pat_row(r: &FPatTrack, i: usize, pats: &[String], notes: &[super::project::FNote]) -> Value {
    let clips: Vec<Value> = r.clips.iter().map(|c| {
        let mut v = json!({"clip": c.1, "length_ticks": 192, "pattern": pats.iter().position(|x| *x == c.0).unwrap_or(0)});
        if r.kind == "instrument" { v["notes"] = json!(notes.iter().filter(|n| n.clip == c.1).count()); }
        v
    }).collect();
    json!({"track": r.id, "name": r.name, "type": r.kind, "index": i, "muted": r.muted, "soloed": r.soloed, "clips": clips})
}

fn pattern(p: &mut FProject, cmd: &str, a: &Value) -> R {
    let mut pats = sync_patterns(p);
    match cmd {
        "pattern.track_add" => {
            let kind = a["type"].as_str().unwrap_or("instrument").to_string();
            if !["instrument", "sample", "automation"].contains(&kind.as_str()) { return Err(bad("type: value not in the allowed set")); }
            if let Some(i) = a["instrument"].as_str() {
                let known = super::library::plugins()["devices"].as_array().unwrap().iter().any(|d| d["name"] == i && d["loadable"] == true);
                if !known { return Err(bad(format!("'instrument' is a plug-in of this build, on an instrument track; '{i}' is not one here"))); }
            }
            if pats.is_empty() {
                p.add_track("pattern", "Pattern 0");
            }
            let dflt = match kind.as_str() { "sample" => "Sample track", "automation" => "Automation track", _ => "Default preset" };
            let id = p.next_id("trk");
            p.w13.pattern_tracks.push(FPatTrack { id: id.clone(), name: a["name"].as_str().unwrap_or(dflt).to_string(), kind, ..Default::default() });
            // W17: a track made without a plug-in has none (measured).
            if let Some(i) = a["instrument"].as_str().filter(|_| p.w13.pattern_tracks.last().is_some_and(|t| t.kind == "instrument")) {
                p.instruments.insert(id.clone(), super::mixer::instrument(i));
            }
            pats = sync_patterns(p);
            let i = p.w13.pattern_tracks.len() - 1;
            let mut v = pat_row(&p.w13.pattern_tracks[i], i, &pats, &p.notes);
            v["pattern_count"] = json!(pats.len());
            v["track_count"] = json!(i + 1);
            Ok(v)
        }
        "pattern.track_remove" => {
            let t = s(a, "track")?;
            let i = p.w13.pattern_tracks.iter().position(|r| r.id == t).ok_or(("not_found", format!("the Pattern Editor has no track {t} (pattern.get_state lists its tracks; a song track is track.remove's)")))?;
            p.w13.pattern_tracks.remove(i);
            Ok(json!({"removed": t, "index": i, "track_count": p.w13.pattern_tracks.len()}))
        }
        _ => {
            let names: Vec<Value> = p.tracks.iter().filter(|t| t.kind == "pattern").enumerate().map(|(i, t)| json!({"pattern": i, "name": t.name, "pattern_track": t.id, "length_bars": 1})).collect();
            let rows: Vec<Value> = p.w13.pattern_tracks.iter().enumerate().map(|(i, r)| pat_row(r, i, &pats, &p.notes)).collect();
            Ok(json!({"current": if pats.is_empty() { -1 } else { 0 }, "pattern_count": pats.len(), "patterns": names, "track_count": rows.len(), "tracks": rows}))
        }
    }
}

fn folder(p: &mut FProject, cmd: &str, a: &Value) -> R {
    match cmd {
        "track.folder_get_state" | "track.set_routing" => {
            let f = s(a, "track")?.to_string();
            folder_of(p, &f)?;
            if cmd == "track.folder_get_state" {
                return Ok(folder_state(p, &f));
            }
            let on = a["routing"].as_bool().ok_or(bad("args: missing required property 'routing'"))?;
            let was = p.w13.routing.contains_key(&f);
            if on && !p.tracks.iter().any(|t| p.arr.track(&t.id).folder == f) {
                return Err(refused("a routing folder needs at least one child to sum"));
            }
            if on && !was {
                let name = p.tracks.iter().find(|t| t.id == f).map(|t| t.name.clone()).unwrap_or_default();
                let ch = p.add_channel(&name);
                p.w13.routing.insert(f.clone(), ch);
            } else if !on && was {
                let ch = p.w13.routing.remove(&f);
                p.channels.retain(|c| Some(&c.id) != ch.as_ref());
            }
            let mut v = folder_state(p, &f);
            v["previous_routing"] = json!(was);
            Ok(v)
        }
        "track.folder_spans" => {
            let f = s(a, "folder")?;
            if !p.tracks.iter().any(|t| t.id == f && t.kind == "folder") { return Err(bad("'folder' is a folder track")); }
            Ok(json!({"spans": spans_json(p, f), "selected": selected_json(p)}))
        }
        "track.folder_span_select" => {
            let Some(f) = a["folder"].as_str() else {
                p.w13.span_sel.clear();
                return Ok(json!({"selected": []}));
            };
            let at = a["at"].as_i64().unwrap_or(0);
            let hit = spans(p, f).into_iter().find(|y| y.0 <= at && at < y.1).ok_or(("not_found", format!("no summary clip holds tick {at}")))?;
            if a["selected"] == false {
                for c in &hit.2 { p.w13.span_sel.remove(c); }
            } else {
                if a["add"] != true { p.w13.span_sel.clear(); }
                p.w13.span_sel.extend(hit.2);
            }
            Ok(json!({"selected": selected_json(p)}))
        }
        "track.folder_move" => {
            let f = s(a, "folder")?.to_string();
            folder_of(p, &f)?;
            let ks = kids(p, &f);
            let (st, en) = (a["start"].as_i64(), a["end"].as_i64());
            let ids: Vec<String> = p.clips.iter().filter(|c| ks.contains(&c.track) && st.is_none_or(|x| c.start >= x) && en.is_none_or(|x| c.start < x)).map(|c| c.id.clone()).collect();
            let tracks: BTreeSet<String> = p.clips.iter().filter(|c| ids.contains(&c.id)).map(|c| c.track.clone()).collect();
            let moved = shift(p, &ids, n(a, "delta")?)?;
            Ok(json!({"moved": moved, "tracks": tracks.len()}))
        }
        _ => span_edit(p, cmd, a),
    }
}

/// This module's commands: `None` for any other.
pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<R> {
    Some(match cmd {
        "track.folder_get_state" | "track.set_routing" | "track.folder_spans" | "track.folder_span_select" | "track.folder_move" | "track.folder_span_move" | "track.folder_span_delete"
        | "track.folder_span_split" | "track.folder_span_resize" => folder(p, cmd, a),
        "track.version_list" | "track.version_save" | "track.version_switch" | "track.version_remove" => version(p, cmd, a),
        "track.add_to_new_bus" => new_bus(p, a),
        "comp.select_group" => comp_group(p, a),
        "pattern.get_state" | "pattern.track_add" | "pattern.track_remove" => pattern(p, cmd, a),
        _ => return None,
    })
}
