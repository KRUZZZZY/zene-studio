//! Wave 4, W16 (fourth part): the launcher's sub-scenes, scene playlist and cell gestures, the
//! link audio stream and the engine's facts, answering as the real engine does (measured on
//! 0.4.0-alpha.8853, `~/.cache/zene-tmp/rune-w16/probe/p15.out`, `p16.out`):
//! - `session.subscene_create/rename/delete`: one undo step each (a rename to the same name too);
//!   `session.subscene_launch`, `launch_group`, `jump_slot`, `release_slot`: no undo step.
//!   `session.get_state` lists the sub-scenes. This fake has no folder columns, so `launch_group`
//!   always answers the engine's refusal of a column that is no folder track.
//! - `session.set_playlist`: each named scene gets a one-entry chain jumping to the next after
//!   `bars` (1 and `linked` when left out); the last stops, or with `loop` jumps to the first;
//!   `clear` takes the chains off. One undo step.
//! - `session.clear`: no grid, no cell, no scene setting, no sub-scene; one undo step (also when
//!   the session was empty already).
//! - `session.record_slot_status`, `session.arrangement_record_status`: the idle answers;
//!   `session.record_slot_land` is refused while nothing was recorded (the fake records nothing).
//! - `link.audio_get_state`, `link.audio_set_enabled`: the stream's settings, one undo step a set
//!   (measured); no socket is opened here and the counters stay 0.
//! - `control.version`, `control.id_contract`, `dawproject.convention`, `interchange.smf_convention`:
//!   the shapes, with this fake's own values (the conventions' long notes are left out).
//! - `project.copy_tracks` answers a payload and no clipboard, as serve mode does; `project.paste_tracks` with it is
//!   one undo step, and without it is refused (measured; the tracks' clips are left out here).

use serde_json::{Value, json};

use super::project::{FProject, Reply};

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FMore {
    /// (name, scene, columns).
    pub subscenes: Vec<(String, i64, Vec<i64>)>,
    named: i64,
    pub audio: Option<Value>,
}

/// Runtime gestures: answered as edits, never an undo step.
pub const NOT_JOURNALLED: &[&str] = &["session.subscene_launch", "session.launch_group", "session.jump_slot", "session.release_slot", "project.copy_tracks"];

fn bad(m: impl Into<String>) -> (&'static str, String) {
    ("invalid_args", m.into())
}

fn sub_json(i: usize, s: &(String, i64, Vec<i64>)) -> Value {
    json!({"name": s.0, "scene": s.1, "subscene": i, "tracks": s.2})
}

fn subs(p: &FProject) -> Vec<Value> {
    p.w16.more.subscenes.iter().enumerate().map(|(i, s)| sub_json(i, s)).collect()
}

fn audio(p: &FProject) -> Value {
    p.w16.more.audio.clone().unwrap_or_else(|| json!({"bind_address": "127.0.0.1", "bound_port": 0, "enabled": false, "error": "", "format": "float32 stereo, UDP, <=128 frames per datagram", "latency_ms": 20,
        "listen_port": 20810, "peer": "", "peer_port": 20810, "receive": true, "running": false, "send": false, "stats": {"frames_received": 0, "frames_sent": 0, "lost_packets": 0, "packets_received": 0, "packets_sent": 0, "underruns": 0}}))
}

pub fn read(p: &FProject, cmd: &str, _a: &Value) -> Option<Reply> {
    Some(Ok(match cmd {
        "session.get_state" => {
            let mut v = p.tools.session_json();
            v["subscenes"] = json!(subs(p));
            v
        }
        "session.record_slot_status" => json!({"clock_sync": false, "dropped": 0, "frames": 0, "latency_frames": 0, "sample_rate": 0, "scene": -1, "seconds": 0, "start_tick": -1, "state": "idle", "target_frames": 0, "track": -1}),
        "session.arrangement_record_status" => json!({"armed": false, "capacity": 128, "dropped": 0, "landable_pairs": 0, "open_starts": 0, "pending": 0, "recorded": 0}),
        "link.audio_get_state" => audio(p),
        "control.version" => json!({"proto": 1, "version": "0.0.0-fake"}),
        // The conventions' leading facts (the real replies carry long notes besides; `p15.out`).
        "dawproject.convention" => json!({"format_name": "DAWproject", "format_version": "1.0", "major_version": 1, "minor_version": 0, "metadata_entry": "metadata.xml", "project_entry": "project.xml"}),
        "interchange.smf_convention" => json!({"lmms_ticks_per_quarter": 48, "smf_ticks_per_lmms_tick": 10, "ticks_per_quarter": 480}),
        "control.id_contract" => {
            let fam = |prefix: &str, doc: &str, n: usize, pers: &str| json!({"count": n, "document": doc, "form": format!("{prefix}<n>"), "persistence": pers, "prefix": prefix});
            json!({"count": 4, "families": [fam("trk-", "track element id attribute", p.tracks.len(), "persistent"), fam("clip-", "clip element id attribute", p.clips.len(), "persistent"),
                fam("note-", "note element id attribute", p.notes.len(), "persistent"), fam("ch-", "mixerchannel element id attribute", p.channels.len(), "persistent")], "index_derived": 0, "persistent": 4})
        }
        _ => return None,
    }))
}

fn sub_at(p: &FProject, a: &Value) -> Result<usize, (&'static str, String)> {
    let i = a["subscene"].as_i64().unwrap_or(-1);
    let n = p.w16.more.subscenes.len();
    usize::try_from(i).ok().filter(|i| *i < n).ok_or(bad(format!("no sub-scene {i}: there are {n} (session.get_state 'subscenes')")))
}

fn cell(p: &FProject, a: &Value) -> Result<(i64, i64), (&'static str, String)> {
    let (t, sc) = (a["track"].as_i64().unwrap_or(-1), a["scene"].as_i64().unwrap_or(-1));
    let g = p.tools.grid;
    if t < 0 || sc < 0 || t >= g.1 || sc >= g.0 {
        return Err(bad(format!("slot (track {t}, scene {sc}) is outside the grid ({} tracks x {} scenes); session.set_grid resizes it", g.1, g.0)));
    }
    Ok((t, sc))
}

fn create(p: &mut FProject, a: &Value) -> Reply {
    let sc = a["scene"].as_i64().unwrap_or(-1);
    let g = p.tools.grid;
    if sc < 0 || sc >= g.0 {
        return Err(bad(format!("scene {sc} is not in the grid")));
    }
    let tracks: Vec<i64> = a["tracks"].as_array().into_iter().flatten().filter_map(Value::as_i64).collect();
    if tracks.is_empty() {
        return Err(bad("'tracks' names the sub-scene's columns, at least one"));
    }
    if let Some(t) = tracks.iter().find(|t| **t < 0 || **t >= g.1) {
        return Err(bad(format!("column {t} is outside the grid's {} tracks", g.1)));
    }
    p.w16.more.named += 1;
    let name = a["name"].as_str().map_or_else(|| format!("Sub-scene {}", p.w16.more.named), String::from);
    p.w16.more.subscenes.push((name, sc, tracks));
    let i = p.w16.more.subscenes.len() - 1;
    Ok(sub_json(i, &p.w16.more.subscenes[i]))
}

fn playlist(p: &mut FProject, a: &Value) -> Reply {
    let scenes: Vec<i64> = a["scenes"].as_array().into_iter().flatten().filter_map(Value::as_i64).collect();
    if scenes.is_empty() {
        return Err(bad("name the 'scenes', in the order they play"));
    }
    if let Some(s) = scenes.iter().find(|s| **s < 0 || **s >= p.tools.grid.0) {
        return Err(bad(format!("scene {s} is not in the grid")));
    }
    let clear = a["clear"] == true;
    let (bars, linked) = match a["bars"].as_f64().filter(|b| *b > 0.0) {
        Some(b) => (b, false),
        None => (1.0, true),
    };
    for (i, s) in scenes.iter().enumerate() {
        if clear {
            p.tools.scene_follow.remove(s);
            continue;
        }
        let last = i + 1 == scenes.len();
        let (kind, to) = if !last { ("jump", scenes[i + 1]) } else if a["loop"] == true { ("jump", scenes[0]) } else { ("stop", scenes[0]) };
        p.tools.scene_follow.insert(*s, json!([{"chance": 1, "jump_to": to, "linked": linked, "time_bars": bars, "type": kind}]));
    }
    Ok(json!({"cleared": clear, "scenes": scenes}))
}

fn set_audio(p: &mut FProject, a: &Value) -> Reply {
    if let Some(peer) = a["peer"].as_str().filter(|x| !x.is_empty() && x.parse::<std::net::Ipv4Addr>().is_err()) {
        return Err(bad(format!("peer '{peer}' is not an IPv4 address (no name lookup is done)")));
    }
    let mut v = audio(p);
    for k in ["bind_address", "latency_ms", "listen_port", "peer", "peer_port", "receive", "send"] {
        if let Some(x) = a.get(k) {
            v[k] = x.clone();
        }
    }
    let on = a["enabled"] == true;
    v["enabled"] = json!(on);
    v["running"] = json!(on);
    v["bound_port"] = json!(if on { 40000 } else { 0 });
    p.w16.more.audio = Some(v.clone());
    Ok(v)
}

pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    Some(match cmd {
        "session.subscene_create" => create(p, a),
        "session.subscene_rename" => sub_at(p, a).and_then(|i| {
            let name = a["name"].as_str().filter(|n| !n.is_empty()).ok_or(bad("'name' is the sub-scene's new name, not empty"))?;
            p.w16.more.subscenes[i].0 = name.to_string();
            Ok(sub_json(i, &p.w16.more.subscenes[i]))
        }),
        "session.subscene_delete" => sub_at(p, a).map(|i| {
            let gone = sub_json(i, &p.w16.more.subscenes.remove(i));
            json!({"removed": gone, "subscenes": subs(p)})
        }),
        "session.subscene_launch" => sub_at(p, a).map(|i| {
            let (name, sc, tracks) = p.w16.more.subscenes[i].clone();
            let cells: Vec<i64> = tracks.iter().copied().filter(|t| p.tools.slot(*t, sc).is_some()).collect();
            p.tools.playing.retain(|c| !cells.contains(&c.0));
            p.tools.playing.extend(cells.iter().map(|t| (*t, sc)));
            let launched: Vec<Value> = cells.iter().map(|t| json!({"mode": "trigger", "quantisation": "bar", "scene": sc, "scheduled_tick": 0, "track": t})).collect();
            json!({"clips": cells.len(), "in_sync": true, "launched": launched, "name": name, "scene": sc, "skipped": [], "subscene": i, "sync_tick": 0})
        }),
        "session.launch_group" => cell(p, a).and_then(|_| Err(bad("'track' is the column of a folder track"))),
        "session.jump_slot" => cell(p, a).map(|(t, sc)| json!({"position_ticks": a["position_ticks"], "scene": sc, "track": t})),
        "session.release_slot" => cell(p, a).map(|(t, sc)| json!({"mode": p.tools.slot(t, sc).map_or(json!("trigger"), |s| s["mode"].clone()), "scene": sc, "track": t})),
        "session.set_playlist" => playlist(p, a),
        "session.record_slot_land" => Err(("refused", "there is no finished take to land (the recorder is idle): session.record_slot records one, and it is finished once its cell has stopped".into())),
        "link.audio_set_enabled" => set_audio(p, a),
        // W20 (zene-w8): without a clipboard the tracks are answered as a payload for the paste.
        "project.copy_tracks" => {
            let ids: Vec<&str> = a["tracks"].as_array().into_iter().flatten().filter_map(Value::as_str).collect();
            match ids.iter().find(|i| !p.tracks.iter().any(|t| t.id == **i)) {
                Some(i) => Err(("not_found", format!("no track '{i}'"))),
                None => {
                    let kept: Vec<Value> = p.tracks.iter().filter(|t| ids.contains(&t.id.as_str())).map(|t| json!([t.kind, t.name])).collect();
                    Ok(json!({"clipboard": false, "copied": kept.len(), "payload": json!({"fake_tracks": kept}).to_string()}))
                }
            }
        }
        "project.paste_tracks" => match a["payload"].as_str() {
            None => Err(("not_found", "the clipboard holds no tracks (project.copy_tracks puts them there; its reply's 'payload' works without one)".into())),
            Some(t) => match serde_json::from_str::<Value>(t).ok().and_then(|v| v["fake_tracks"].as_array().cloned()) {
                None => Err(("invalid_args", "'payload' is not one project.copy_tracks answered".into())),
                Some(l) => {
                    let ids: Vec<String> = l.iter().map(|t| p.add_track(t[0].as_str().unwrap_or("instrument"), t[1].as_str().unwrap_or("Track"))).collect();
                    Ok(json!({"count": ids.len(), "created_channels": [], "pasted": ids}))
                }
            },
        },
        "session.clear" => {
            p.w16.more.subscenes.clear();
            let x = &mut p.tools;
            x.grid = (0, 0);
            x.slots.clear();
            x.scenes.clear();
            x.scene_follow.clear();
            x.playing.clear();
            x.quant.clear();
            x.active_scene = None;
            Ok(json!({"grid": {"clips": 0, "scenes": 0, "tracks": 0}}))
        }
        _ => return None,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sub_scenes_playlists_and_the_audio_stream_answer_as_the_engine_does() {
        let mut p = FProject::with_tracks(&["Keys".to_string(), "Bass".to_string()], 120);
        p.edit("session.set_grid", &json!({"scenes": 3, "tracks": 2})).unwrap();
        p.edit("session.set_slot", &json!({"track": 0, "scene": 0, "type": "midi", "pattern": 0})).unwrap();
        let run = |p: &mut FProject, c: &str, a: Value| edit(p, c, &a).unwrap();
        assert_eq!(run(&mut p, "session.subscene_create", json!({"scene": 0, "tracks": [0, 1]})).unwrap(), json!({"name": "Sub-scene 1", "scene": 0, "subscene": 0, "tracks": [0, 1]}));
        assert_eq!(run(&mut p, "session.subscene_create", json!({"scene": 7, "tracks": [0]})).unwrap_err().1, "scene 7 is not in the grid");
        assert_eq!(run(&mut p, "session.subscene_create", json!({"scene": 0, "tracks": []})).unwrap_err().1, "'tracks' names the sub-scene's columns, at least one");
        assert_eq!(run(&mut p, "session.subscene_create", json!({"scene": 0, "tracks": [9]})).unwrap_err().1, "column 9 is outside the grid's 2 tracks");
        assert_eq!(run(&mut p, "session.subscene_rename", json!({"subscene": 0, "name": ""})).unwrap_err().1, "'name' is the sub-scene's new name, not empty");
        assert_eq!(run(&mut p, "session.subscene_rename", json!({"subscene": 9, "name": "x"})).unwrap_err().1, "no sub-scene 9: there are 1 (session.get_state 'subscenes')");
        assert_eq!(run(&mut p, "session.subscene_rename", json!({"subscene": 0, "name": "Both"})).unwrap()["name"], "Both");
        assert_eq!(read(&p, "session.get_state", &json!({})).unwrap().unwrap()["subscenes"], json!([{"name": "Both", "scene": 0, "subscene": 0, "tracks": [0, 1]}]));
        assert_eq!(run(&mut p, "session.subscene_launch", json!({"subscene": 0})).unwrap()["clips"], 1, "the one filled cell of its two columns");
        assert_eq!(run(&mut p, "session.launch_group", json!({"track": 0, "scene": 0})).unwrap_err().1, "'track' is the column of a folder track");
        assert_eq!(run(&mut p, "session.jump_slot", json!({"track": 0, "scene": 0, "position_ticks": 96})).unwrap(), json!({"position_ticks": 96, "scene": 0, "track": 0}));
        assert_eq!(run(&mut p, "session.release_slot", json!({"track": 9, "scene": 0})).unwrap_err().1, "slot (track 9, scene 0) is outside the grid (2 tracks x 3 scenes); session.set_grid resizes it");
        run(&mut p, "session.set_playlist", json!({"scenes": [0, 2, 1]})).unwrap();
        let chains = |p: &FProject| (0..3).map(|i| p.tools.scene_follow.get(&i).cloned().unwrap_or(json!([]))).collect::<Vec<_>>();
        assert_eq!(chains(&p), [json!([{"chance": 1, "jump_to": 2, "linked": true, "time_bars": 1.0, "type": "jump"}]), json!([{"chance": 1, "jump_to": 0, "linked": true, "time_bars": 1.0, "type": "stop"}]),
            json!([{"chance": 1, "jump_to": 1, "linked": true, "time_bars": 1.0, "type": "jump"}])]);
        run(&mut p, "session.set_playlist", json!({"scenes": [0, 1], "bars": 2, "loop": true})).unwrap();
        assert_eq!(chains(&p)[1], json!([{"chance": 1, "jump_to": 0, "linked": false, "time_bars": 2.0, "type": "jump"}]));
        assert_eq!(run(&mut p, "session.set_playlist", json!({"scenes": [0, 1], "clear": true})).unwrap(), json!({"cleared": true, "scenes": [0, 1]}));
        assert_eq!(chains(&p)[0], json!([]));
        assert_eq!(run(&mut p, "session.set_playlist", json!({"scenes": [0, 9]})).unwrap_err().1, "scene 9 is not in the grid");
        assert_eq!(run(&mut p, "session.subscene_delete", json!({"subscene": 0})).unwrap()["subscenes"], json!([]));
        assert_eq!(run(&mut p, "link.audio_set_enabled", json!({"enabled": true, "peer": "not an address"})).unwrap_err().1, "peer 'not an address' is not an IPv4 address (no name lookup is done)");
        assert_eq!(run(&mut p, "link.audio_set_enabled", json!({"enabled": true, "send": false})).unwrap()["running"], true);
        assert_eq!(read(&p, "link.audio_get_state", &json!({})).unwrap().unwrap()["enabled"], true);
        assert_eq!(run(&mut p, "session.clear", json!({})).unwrap(), json!({"grid": {"clips": 0, "scenes": 0, "tracks": 0}}));
        assert_eq!((p.tools.grid, p.tools.slots.len()), ((0, 0), 0));
        assert!(edit(&mut p, "session.set_grid", &json!({})).is_none());
    }
}
