//! The fake engine's W13 clip and view commands (wave 4): a sample clip's gain envelope, pre-fades
//! and loop source, a clip's snap point and gain curve, the link groups' state, sync and "make
//! unique", controller lanes to and from automation, beat mapping, the MIDI panic, `range.clear`
//! and the arranger's view preferences (ruler lanes, navigator, modifier tools). Shapes, refusals
//! and undo steps copy the real engine's, measured on 0.4.0-alpha.8838
//! (`~/.cache/zene-tmp/rune-w13/probe/p1.out`, `p2.out`, `p3.out`, `p5.out`). The fake analyses no
//! audio: a clip's loop source and its beat map are fixture values (one hit a beat).

use std::collections::BTreeMap;

use serde_json::{Value, json};

use super::arrange::{R, s};
use super::project::{FClip, FProject};

/// Reads, interface state and preferences that make no undo step.
pub const NOT_JOURNALLED: &[&str] = &["clip.gain_envelope_get", "clip.fade_curve", "clip.source_get_state", "clip.link_get_state", "transport.panic", "range.clear", "arrangement.set_tool",
    "arrangement.ruler_lanes", "arrangement.navigator", "arrangement.modifier_tools"];
/// Configuration, not project state: `modified` is left alone.
pub const PREFERENCES: &[&str] = &["arrangement.ruler_lanes", "arrangement.navigator", "arrangement.modifier_tools"];
const TOOLS: &[&str] = &["draw", "knife", "select", "range", "audition", "zoom", "smart"];

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FW13Clip {
    /// Clip -> gain envelope points (tick from the clip's start, dB), in tick order.
    pub env: BTreeMap<String, Vec<(i64, f64)>>,
    /// Clip -> (pre-fade in, pre-fade out), ticks.
    pub pre: BTreeMap<String, (i64, i64)>,
    pub snap: BTreeMap<String, i64>,
    /// Ruler lanes hidden (all four are shown by default), the navigator, modifier -> tool.
    pub ruler_hidden: Vec<String>,
    pub navigator: bool,
    pub modifiers: BTreeMap<String, String>,
}

fn bad(m: impl Into<String>) -> (&'static str, String) {
    ("invalid_args", m.into())
}
fn refused(m: impl Into<String>) -> (&'static str, String) {
    ("refused", m.into())
}

fn clip(p: &FProject, a: &Value) -> Result<FClip, (&'static str, String)> {
    let id = a["clip"].as_str().ok_or(bad("args: missing required property 'clip'"))?;
    p.clips.iter().find(|c| c.id == id).cloned().ok_or(("not_found", format!("no clip {id} (the song has {})", p.clips.len())))
}

fn db_gain(db: f64) -> f64 {
    10f64.powf(db / 20.0)
}

/// The envelope's gain at `tick`: linear in dB between points, held outside them.
fn env_at(pts: &[(i64, f64)], tick: f64) -> f64 {
    let Some(first) = pts.first() else { return 1.0 };
    if tick <= first.0 as f64 {
        return db_gain(first.1);
    }
    for w in pts.windows(2) {
        if tick <= w[1].0 as f64 {
            let span = (w[1].0 - w[0].0).max(1) as f64;
            return db_gain(w[0].1 + (w[1].1 - w[0].1) * (tick - w[0].0 as f64) / span);
        }
    }
    db_gain(pts[pts.len() - 1].1)
}

fn envelope(p: &mut FProject, cmd: &str, a: &Value) -> R {
    let c = clip(p, a)?;
    if c.kind != "audio" {
        return Err(refused("a gain envelope applies to sample clips"));
    }
    let json_of = |v: &[(i64, f64)]| v.iter().map(|(t, g)| json!({"tick": t, "gain_db": g})).collect::<Vec<_>>();
    if cmd == "clip.gain_envelope_get" {
        return Ok(json!({"clip": c.id, "max_points": 32, "points": json_of(p.w13c.env.get(&c.id).map_or(&[][..], |v| v))}));
    }
    let list = a["points"].as_array().ok_or(bad("args: missing required property 'points'"))?;
    if list.len() > 32 {
        return Err(bad("at most 32 points"));
    }
    let mut pts = Vec::new();
    for x in list {
        match (x["tick"].as_i64(), x["gain_db"].as_f64()) {
            (Some(t), Some(g)) if (0..=c.length).contains(&t) && (-60.0..=24.0).contains(&g) => pts.push((t, g)),
            _ => return Err(bad(format!("a point needs 0 <= tick <= {} and -60 <= gain_db <= 24", c.length))),
        }
    }
    pts.sort_by_key(|x| x.0);
    let out = json_of(&pts);
    if pts.is_empty() { p.w13c.env.remove(&c.id); } else { p.w13c.env.insert(c.id.clone(), pts); }
    Ok(json!({"clip": c.id, "points": out}))
}

fn fade_curve(p: &FProject, a: &Value) -> R {
    let c = clip(p, a)?;
    let n = a["points"].as_i64().unwrap_or(64);
    if n < 2 { return Err(bad(format!("points: {n} is below the minimum 2"))); }
    if n > 1024 { return Err(bad(format!("points: {n} is above the maximum 1024"))); }
    let x = p.arr.clips.get(&c.id).cloned().unwrap_or_default();
    let env = p.w13c.env.get(&c.id).cloned().unwrap_or_default();
    let curve: Vec<Value> = (0..n).map(|i| {
        let t = c.length as f64 * i as f64 / (n - 1) as f64;
        let fi = if x.fade_in > 0 { (t / x.fade_in as f64).min(1.0) } else { 1.0 };
        let fo = if x.fade_out > 0 { ((c.length as f64 - t) / x.fade_out as f64).min(1.0) } else { 1.0 };
        json!({"tick": t, "gain": db_gain(c.gain_db) * env_at(&env, t) * fi * fo})
    }).collect();
    Ok(json!({"clip": c.id, "curve": curve}))
}

fn pre_fade(p: &mut FProject, a: &Value) -> R {
    let c = clip(p, a)?;
    if c.kind != "audio" {
        return Err(bad("'clip' is an audio clip"));
    }
    let mut v = p.w13c.pre.get(&c.id).copied().unwrap_or((0, 0));
    for (k, slot) in [("fade_in", &mut v.0), ("fade_out", &mut v.1)] {
        if let Some(x) = a[k].as_i64() {
            if x > 3840 { return Err(bad(format!("{k}: {x} is above the maximum 3840"))); }
            if x < 0 { return Err(bad(format!("{k}: {x} is below the minimum 0"))); }
            *slot = x;
        }
    }
    p.w13c.pre.insert(c.id.clone(), v);
    Ok(json!({"clip": c.id, "fade_in": v.0, "fade_out": v.1, "lead_ticks": c.offset.min(v.0)}))
}

fn group_json(p: &FProject, g: u64) -> Value {
    let members: Vec<&str> = p.clips.iter().filter(|c| p.arr.clips.get(&c.id).is_some_and(|x| x.link == g)).map(|c| c.id.as_str()).collect();
    let notes = members.first().map_or(0, |m| p.notes.iter().filter(|x| x.clip == *m).count());
    json!({"group": g, "content": "notes", "content_members": members.len(), "members": members, "in_sync": members, "divergent": [], "notes": notes, "reference": members.first(), "size": members.len()})
}

fn links(p: &mut FProject, cmd: &str, a: &Value) -> R {
    let groups = |p: &FProject| -> Vec<u64> {
        let mut g: Vec<u64> = p.arr.clips.values().map(|x| x.link).filter(|g| *g > 0).collect();
        g.sort();
        g.dedup();
        g
    };
    if cmd == "clip.link_get_state" && a["clip"].is_null() {
        let all: Vec<Value> = groups(p).into_iter().map(|g| group_json(p, g)).collect();
        return Ok(json!({"count": all.len(), "groups": all}));
    }
    let c = clip(p, a)?;
    let g = p.arr.clips.get(&c.id).map_or(0, |x| x.link);
    match cmd {
        "clip.link_get_state" => Ok(json!({"clip": c.id, "linked": g > 0, "group": g, "count": (g > 0) as u8, "groups": if g > 0 { vec![group_json(p, g)] } else { vec![] }})),
        "clip.link_sync" if g == 0 => Err(bad(format!("'{}' is not a member of a link group: there is nothing to sync", c.id))),
        "clip.link_sync" => {
            let v = group_json(p, g);
            Ok(json!({"clip": c.id, "content": "notes", "divergent_before": [], "group": g, "members": v["members"], "written_count": 0}))
        }
        _ if g == 0 => Err(bad(format!("'{}' is not a member of a link group", c.id))),
        _ => {
            p.arr.clips.entry(c.id.clone()).or_default().link = 0;
            let left: Vec<String> = group_json(p, g)["members"].as_array().into_iter().flatten().filter_map(|m| m.as_str().map(String::from)).collect();
            let dissolved = left.len() < 2;
            if dissolved {
                for m in &left { p.arr.clips.entry(m.clone()).or_default().link = 0; }
            }
            Ok(json!({"made_unique": true, "removed": c.id, "group": g, "remaining": left, "dissolved": dissolved}))
        }
    }
}

/// `clip.link_sync` that rewrote nothing makes no undo step (measured: depth 16 -> 16).
pub fn noop(cmd: &str, r: &Value) -> bool {
    (cmd == "clip.link_sync" && r["written_count"] == 0) || (cmd == "clip.pre_fade" && r["unchanged"] == true) || (cmd == "clip.set_snap_point" && r["changed"] == false)
}

fn controllers(p: &mut FProject, cmd: &str, a: &Value) -> R {
    let c = clip(p, a)?;
    let (lane, par) = (s(a, "lane")?.to_string(), s(a, "parameter")?.to_string());
    // Only a CC lane converts (measured, probe p7): the engine's words.
    if !lane.strip_prefix("cc:").and_then(|n| n.parse::<u8>().ok()).is_some_and(|n| n <= 127) {
        return Err(bad(format!("'lane' is cc:<0..127>, got '{lane}'")));
    }
    let Some(&(_, _, lo, hi, _)) = super::arrange::PARAMS.iter().find(|x| x.0 == par) else {
        return Err(bad(format!("'{par}' is not a parameter id of the form <plugin>/<index> (automation.get_state returns them)")));
    };
    let key = (c.track.clone(), par.clone());
    if cmd == "clip.controllers_to_automation" {
        let pts: Vec<(i64, i64)> = p.tools.controllers.get(&c.id).into_iter().flatten().filter(|l| l["lane"] == lane.as_str()).flat_map(|l| l["points"].as_array().cloned().unwrap_or_default())
            .filter_map(|x| x["tick"].as_i64().zip(x["value"].as_i64())).collect();
        if pts.is_empty() {
            return Err(("not_found", format!("{} has no lane {lane} with points", c.id)));
        }
        let created = !p.arr.lanes.contains_key(&key);
        if created {
            let t = p.add_track("automation", "Automation track");
            p.arr.lanes.insert(key.clone(), t);
        }
        let e = p.arr.auto.entry(key.clone()).or_insert_with(|| ("read".into(), BTreeMap::new()));
        for (t, v) in &pts {
            e.1.insert(c.start + t, lo + (hi - lo) * *v as f64 / 127.0);
        }
        return Ok(json!({"clip": c.id, "lane": lane, "parameter": par, "track": c.track, "converted": pts.len(), "created_automation_track": created,
            "automation": {"point_count": pts.len(), "progression": "linear", "track": p.arr.lanes[&key]}}));
    }
    let pts: Vec<Value> = p.arr.auto.get(&key).into_iter().flat_map(|l| l.1.iter()).filter(|(t, _)| (c.start..=c.start + c.length).contains(*t))
        .map(|(t, v)| json!({"tick": t - c.start, "value": (((v - lo) / (hi - lo).max(1e-9)) * 127.0).round() as i64})).collect();
    let n = pts.len();
    p.edit("clip.controllers_set", &json!({"clip": c.id, "lane": lane, "points": pts}))?;
    Ok(json!({"clip": c.id, "lane": lane, "parameter": par, "track": c.track, "converted": n, "points": pts, "source_progression": "linear"}))
}

fn view_pref(p: &mut FProject, cmd: &str, a: &Value) -> R {
    let w = &mut p.w13c;
    match cmd {
        "arrangement.navigator" => {
            if let Some(v) = a["visible"].as_bool() { w.navigator = v; }
            Ok(json!({"visible": w.navigator}))
        }
        "arrangement.ruler_lanes" => {
            for k in ["chords", "markers", "sections", "tempo"] {
                if let Some(v) = a[k].as_bool() {
                    w.ruler_hidden.retain(|x| x != k);
                    if !v { w.ruler_hidden.push(k.into()); }
                }
            }
            Ok(json!({"chords": !w.ruler_hidden.iter().any(|x| x == "chords"), "markers": !w.ruler_hidden.iter().any(|x| x == "markers"),
                "sections": !w.ruler_hidden.iter().any(|x| x == "sections"), "tempo": !w.ruler_hidden.iter().any(|x| x == "tempo")}))
        }
        _ => {
            for k in ["alt", "ctrl", "shift"] {
                match a[k].as_str() {
                    Some("") => { w.modifiers.remove(k); }
                    Some(t) if TOOLS.contains(&t) => { w.modifiers.insert(k.into(), t.into()); }
                    Some(t) => return Err(bad(format!("no arranger tool '{t}'"))),
                    None => {}
                }
            }
            Ok(json!({"bindings": w.modifiers}))
        }
    }
}

fn beat_map(p: &mut FProject, a: &Value) -> R {
    let c = clip(p, a)?;
    if c.kind != "audio" {
        return Err(refused("beat mapping reads a sample clip"));
    }
    let beats = a["beats"].as_i64().unwrap_or(1);
    if !(1..=16).contains(&beats) { return Err(bad(format!("beats: {beats} is {}", if beats < 1 { "below the minimum 1" } else { "above the maximum 16" }))); }
    let first = c.start + 1;
    p.arr.tempo.retain(|e| e.0 < first);
    let hits = (c.length / 48).max(1);
    for i in 0..hits {
        p.arr.tempo.push((first + i * 48 * beats, p.tempo * beats, 0, 0));
    }
    p.arr.tempo_active = true;
    Ok(json!({"active": true, "event_count": p.arr.tempo.len(), "events": hits, "first_tick": first}))
}

/// This module's commands: `None` for any other.
pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<R> {
    Some(match cmd {
        "clip.gain_envelope_get" | "clip.gain_envelope_set" => envelope(p, cmd, a),
        "clip.fade_curve" => fade_curve(p, a),
        "clip.pre_fade" => {
            let before = clip(p, a).ok().and_then(|c| p.w13c.pre.get(&c.id).copied()).unwrap_or((0, 0));
            pre_fade(p, a).map(|mut r| {
                // A report, or the same lengths again: no undo step (measured: depth 8 -> 8).
                if (r["fade_in"].as_i64(), r["fade_out"].as_i64()) == (Some(before.0), Some(before.1)) { r["unchanged"] = json!(true); }
                r
            })
        }
        "clip.set_snap_point" => clip(p, a).and_then(|c| match a["ticks"].as_i64() {
            Some(t) if (0..=c.length).contains(&t) => {
                // As the engine built from 9366e3f4af: `changed`, and the value it has is no undo step (`noop`).
                let was = p.w13c.snap.insert(c.id.clone(), t).unwrap_or(0);
                Ok(json!({"clip": c.id, "ticks": t, "changed": was != t}))
            }
            Some(_) => Err(bad("the snap point must be inside the clip")),
            None => Err(bad("args: missing required property 'ticks'")),
        }),
        "clip.source_get_state" => clip(p, a).and_then(|c| if c.kind != "audio" { Err(refused(format!("{} is not a sample clip", c.id))) } else {
            Ok(json!({"clip": c.id, "analysed": true, "length": c.length, "loop_mode": "keep_unstretched", "source_tempo": {"bpm": 120.0, "found": true}, "source_key": {"found": true, "pitch_class": 0, "scale": "Major", "tonic": "C"},
                "tempo_followed": false, "key_followed": false, "tempo_mode": "follow", "stretch": "re_pitch", "transpose": 0, "transpose_applied": 0, "warp_source_tempo": 0}))
        }),
        "clip.link_get_state" | "clip.link_sync" | "clip.link_make_unique" => links(p, cmd, a),
        "clip.controllers_to_automation" | "clip.controllers_from_automation" => controllers(p, cmd, a),
        "transport.tempo_map_from_clip" => beat_map(p, a),
        "transport.panic" => Ok(json!({"silenced": p.tracks.iter().filter(|t| t.kind == "instrument").count()})),
        "range.clear" => {
            p.arr.range = None;
            Ok(json!({"active": false, "all_tracks": true, "clipboard": p.arr.copied.len(), "start": 0, "end": 0, "tracks": p.tracks.iter().map(|t| t.id.as_str()).collect::<Vec<_>>()}))
        }
        "arrangement.ruler_lanes" | "arrangement.navigator" | "arrangement.modifier_tools" => view_pref(p, cmd, a),
        // The catalogue carries it for its list of tools; an engine with no window refuses it (measured).
        "arrangement.set_tool" => Err(("requires", "command 'arrangement.set_tool' requires an interface: this instance has no main window".into())),
        _ => return None,
    })
}
