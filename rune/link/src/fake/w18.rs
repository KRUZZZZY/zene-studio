//! The fake engine's W18 commands: the note commands that reach other clips and tracks, the two
//! automation commands that make lanes, and `range.consolidate`. Each answers as the real engine did
//! (probed on `0.4.0-alpha.8854+0274469`, 2026-12-21: `~/.cache/zene-rune/w18/probe/p3.py`, `p5.py`):
//!
//! - `note.across {command, args, clips}`: the command on every clip, one undo step; `{command,
//!   clips: [{clip, ok}], edited}`. A command outside its list is `invalid_args` naming the list; one
//!   that changed no clip is `not_found` "<command> changed none of the clips".
//! - `note.move_to_track {clip, track, scope}` (scope `selection` when left out): a new clip of the
//!   source's place and size on that track (the engine sizes a selection's clip to whole bars; the
//!   fake keeps the source's length). Refusals in the engine's words.
//! - `note.split_by_pitch {clip}`: a track per key, named "<track> <key>" (C3 is 36), each with a
//!   clip of that key's notes; the clip itself is kept.
//! - `automation.add_trim`: a new lane track every time, holding the middle of the range at tick 0.
//!   `automation.write_to_end`: later points go, a point at `ticks` and one at the song's end hold
//!   the value.
//! - `note.lyrics {clip, scope, text}` lays syllables on the notes in time order (notes past the last
//!   one lose theirs), `{lyrics: [{note, text}]}` sets each; both are one undo step even when nothing
//!   changes. `note.list` says `lyric` and `slide` of each note.
//! - `range.consolidate`: per sample track of the range, its whole clips become one of the range's
//!   length; a clip across an edge is in `refused`, MIDI clips are passed over, and an answer that
//!   consolidated nothing is no undo step.

use serde_json::{Value, json};

use super::project::{FClip, FNote, FProject, Reply};

/// What `note.across` takes (the engine's list; the fake carries out the ones it has).
const ACROSS: &[&str] = &["note.transpose", "note.velocity_scale", "note.velocity_offset", "note.randomize", "note.scale", "note.ratchet", "note.transform_where", "note.restore_timing", "groove.quantize", "groove.apply", "scale.snap_notes"];
const NAMES: [&str; 12] = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];

type Refused = (&'static str, String);

fn text<'a>(a: &'a Value, k: &str) -> Result<&'a str, Refused> {
    a[k].as_str().ok_or(("invalid_args", format!("args: missing required property '{k}'")))
}

fn clip(p: &FProject, a: &Value) -> Result<FClip, Refused> {
    let id = text(a, "clip")?;
    p.clips.iter().find(|c| c.id == id).cloned().ok_or(("not_found", format!("no clip '{id}'")))
}

/// An answer that says nothing changed.
pub fn noop(cmd: &str, r: &Value) -> bool {
    cmd == "range.consolidate" && r["consolidated"].as_array().is_some_and(Vec::is_empty)
}

pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    Some(match cmd {
        "note.across" => across(p, a),
        "note.move_to_track" => move_to_track(p, a),
        "note.split_by_pitch" => split_by_pitch(p, a),
        "automation.add_trim" | "automation.write_to_end" => lanes(p, cmd, a),
        "range.consolidate" => consolidate(p),
        "note.lyrics" => lyrics(p, a),
        _ => return None,
    })
}

fn across(p: &mut FProject, a: &Value) -> Reply {
    let cmd = text(a, "command")?;
    if !ACROSS.contains(&cmd) {
        return Err(("invalid_args", format!("'command' is one of {}", ACROSS.join(", "))));
    }
    // Every clip is checked before anything is written.
    let mut q = p.clone();
    let mut done = Vec::new();
    for c in a["clips"].as_array().into_iter().flatten() {
        let mut one = a["args"].clone();
        one["clip"] = c.clone();
        clip(&q, &one)?;
        let r = super::tools::edit(&mut q, cmd, &one).ok_or(("internal", format!("this fake does not carry out {cmd}")))?;
        let ok = r.as_ref().is_ok_and(|r| !super::tools::noop(cmd, r));
        if let Err(e) = r {
            if e.0 == "invalid_args" {
                return Err(e);
            }
        }
        done.push(json!({"clip": c, "ok": ok}));
    }
    let edited = done.iter().filter(|c| c["ok"] == true).count();
    if edited == 0 {
        return Err(("not_found", format!("{cmd} changed none of the clips")));
    }
    *p = q;
    Ok(json!({"clips": done, "command": cmd, "edited": edited}))
}

fn move_to_track(p: &mut FProject, a: &Value) -> Reply {
    let c = clip(p, a)?;
    let to = text(a, "track")?;
    if !p.tracks.iter().any(|t| t.id == to && t.kind == "instrument") {
        return Err(("invalid_args", "'track' is an instrument track".into()));
    }
    if c.track == to {
        return Err(("invalid_args", "the notes are on that track already".into()));
    }
    let all = a["scope"] == "clip";
    let ids: Vec<String> = p.notes.iter().filter(|n| n.clip == c.id && (all || p.tools.selected.contains(&n.id))).map(|n| n.id.clone()).collect();
    if ids.is_empty() {
        return Err(("not_found", "no notes in that scope".into()));
    }
    let new = p.next_id("clip");
    p.clips.push(FClip { id: new.clone(), track: to.into(), name: String::new(), ..c.clone() });
    for n in p.notes.iter_mut().filter(|n| ids.contains(&n.id)) {
        n.clip = new.clone();
    }
    Ok(json!({"clip": c.id, "moved": ids.len(), "to_clip": new}))
}

fn split_by_pitch(p: &mut FProject, a: &Value) -> Reply {
    let c = clip(p, a)?;
    let notes: Vec<FNote> = p.notes.iter().filter(|n| n.clip == c.id).cloned().collect();
    let keys: std::collections::BTreeSet<i64> = notes.iter().map(|n| n.key).collect();
    if keys.len() < 2 {
        return Err(("not_found", "the clip holds fewer than two keys".into()));
    }
    let name = p.tracks.iter().find(|t| t.id == c.track).map(|t| t.name.clone()).unwrap_or_default();
    let mut made = Vec::new();
    for k in &keys {
        let t = p.add_track("instrument", &format!("{name} {}{}", NAMES[(k % 12) as usize], k / 12));
        let id = p.next_id("clip");
        p.clips.push(FClip { id: id.clone(), track: t.clone(), ..c.clone() });
        for n in notes.iter().filter(|n| n.key == *k) {
            let nid = p.next_id("note");
            p.notes.push(FNote { id: nid, clip: id.clone(), ..n.clone() });
        }
        made.push(t);
    }
    Ok(json!({"keys": keys.len(), "tracks": made}))
}

fn lanes(p: &mut FProject, cmd: &str, a: &Value) -> Reply {
    let (t, par) = (text(a, "track")?.to_string(), text(a, "parameter")?.to_string());
    let Some(at) = p.tracks.iter().position(|x| x.id == t) else { return Err(("not_found", format!("no track {t} (the song has {})", p.tracks.len()))) };
    let (name, lo, hi) = match par.as_str() {
        "inst/0" => ("Osc 1 volume", 0.0, 200.0),
        "inst/1" => ("Osc 1 panning", -100.0, 100.0),
        _ => return Err(("not_found", format!("{t} has no parameter {par}"))),
    };
    let k = (t.clone(), par.clone());
    if cmd == "automation.add_trim" {
        let lane = p.next_id("trk");
        let title = format!("{}: {name} trim", p.tracks[at].name);
        p.tracks.insert(at + 1, super::project::FTrack { id: lane.clone(), name: title, kind: "automation".into(), channel: None, muted: false, soloed: false, muted_own: false, by_solo: false });
        // Measured: the engine reports the newest lane's clip as the parameter's automation.
        p.arr.lanes.insert(k.clone(), lane.clone());
        p.arr.auto.insert(k, ("read".into(), [(0, (lo + hi) / 2.0)].into()));
        return Ok(json!({"lane": lane, "parameter": par, "relative": true, "track": t}));
    }
    let from = a["ticks"].as_i64().ok_or(("invalid_args", "args: missing required property 'ticks'".to_string()))?;
    let end = p.clips.iter().map(|c| c.start + c.length).max().unwrap_or(0).max(from);
    let v = a["value"].as_f64().unwrap_or(if par == "inst/0" { 33.0 } else { 0.0 });
    if v < lo || v > hi {
        return Err(("invalid_args", format!("value {v} is outside the range {lo}..{hi} of parameter '{name}'")));
    }
    super::arrange_edit::auto_edit(p, "automation.lane_add", &json!({"track": t, "parameter": par})).transpose()?;
    let lane = p.arr.auto.entry(k).or_default();
    let before = lane.1.len();
    lane.1.retain(|x, _| *x <= from);
    let removed = before - lane.1.len();
    lane.1.extend([(from, v), (end, v)]);
    Ok(json!({"end": end, "parameter": par, "removed": removed, "ticks": from, "track": t, "value": v}))
}

fn lyrics(p: &mut FProject, a: &Value) -> Reply {
    let c = clip(p, a)?;
    let put = |p: &mut FProject, id: &str, text: &str| {
        p.tools.extras.entry(id.to_string()).or_default().insert("lyric".into(), json!(text));
    };
    if let Some(list) = a["lyrics"].as_array() {
        for l in list {
            put(p, text(l, "note")?, l["text"].as_str().unwrap_or(""));
        }
        return Ok(json!({"clip": c.id, "set": list.len()}));
    }
    // "la-li lu": a hyphen ends its syllable and stays with it.
    let syllables: Vec<String> = text(a, "text")?.split_whitespace().flat_map(|w| w.split_inclusive('-')).map(String::from).collect();
    let mut notes: Vec<(i64, i64, String)> = p.notes.iter().filter(|n| n.clip == c.id && (a["scope"] != "selection" || p.tools.selected.contains(&n.id))).map(|n| (n.position, n.key, n.id.clone())).collect();
    notes.sort();
    for (i, n) in notes.iter().enumerate() {
        put(p, &n.2, syllables.get(i).map_or("", |s| s));
    }
    Ok(json!({"clip": c.id, "set": notes.len(), "syllables": syllables.len()}))
}

/// A tick as the engine writes it in 4/4: bar.beat.sixteenth, and the ticks left over when there are any.
fn position(t: i64) -> String {
    let left = if t % 12 > 0 { format!(".{}", t % 12) } else { String::new() };
    format!("{}.{}.{}{left}", t / 192 + 1, t % 192 / 48 + 1, t % 48 / 12 + 1)
}

fn consolidate(p: &mut FProject) -> Reply {
    let Some((st, en, tracks)) = p.arr.range.clone() else { return Err(("refused", "no range is selected (range.set)".into())) };
    let (mut done, mut refused, mut made, mut gone) = (Vec::new(), Vec::new(), Vec::new(), Vec::new());
    for t in tracks {
        let hit: Vec<FClip> = p.clips.iter().filter(|c| c.track == t && c.kind == "audio" && c.start < en && c.start + c.length > st).cloned().collect();
        if hit.is_empty() {
            continue;
        }
        if let Some(c) = hit.iter().find(|c| c.start < st || c.start + c.length > en) {
            refused.push(json!({"detail": format!("a clip from {} to {} crosses the edge of {} to {}: split it at the edge first - which half belongs to the consolidated clip is your call", position(c.start), position(c.start + c.length), position(st), position(en)), "track": t}));
            continue;
        }
        let ids: Vec<String> = hit.iter().map(|c| c.id.clone()).collect();
        p.clips.retain(|c| !ids.contains(&c.id));
        made.push(p.add_audio_clip(&t, st, en - st, &format!("/fake/takes/{t}-{st}-{en}.wav")));
        gone.extend(ids);
        done.push(json!({"detail": "", "track": t}));
    }
    Ok(json!({"changes": {"created": made, "modified": [], "removed": gone}, "consolidated": done, "refused": refused}))
}
