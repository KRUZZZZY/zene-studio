//! W18's note, automation and range controls on the real engine (gated on `ZENE_ENGINE_BIN`; a
//! sandboxed engine on the Dummy audio device: NO SOUND): each run is one undo step, or none with
//! the engine's words on the status line, and the UI model equals a full read of the engine after it.
//! The commands another client runs (the second connection) are followed too.
//! Evidence: `$ZENE_ENGINE_EVIDENCE/real-w18-tools/{evidence.json, w18.mmpz}`.

use serde_json::{Value, json};

use crate::arrange_cmd::ArrCmd;
use crate::arrange_model::Range;
use crate::command::Command;
use crate::model::*;
use crate::real_w8_rig::Rig;
use crate::tools_ui::TCmd;
use crate::zene_view::ui_id;

fn set(r: &mut Rig, tool: &'static str, field: &'static str, v: &str) {
    r.run(Command::Tools(TCmd::Set { tool, field, value: v.into() }));
}
/// The engine's keys in a clip, by position.
fn keys(r: &Rig, clip: &str) -> Vec<i64> {
    let v = r.call("note.list", json!({"clip": clip}));
    let mut v: Vec<_> = v["notes"].as_array().unwrap().iter().map(|n| (n["position"].as_i64().unwrap(), n["key"].as_i64().unwrap())).collect();
    v.sort();
    v.into_iter().map(|x| x.1).collect()
}

#[test]
fn real_engine_w18_note_automation_and_range_controls() {
    let Some(mut r) = Rig::start("real-w18-tools") else { return };
    let version = r.call("control.version", json!({}))["version"].clone();
    let s = |v: &Value, k: &str| v[k].as_str().unwrap().to_string();
    let track = |r: &Rig, n: &str| s(&r.call("track.add", json!({"type": "instrument", "name": n, "instrument": "tripleoscillator"})), "id");
    let (kt, bt) = (track(&r, "Keys"), track(&r, "Bass"));
    let riff = s(&r.call("clip.add", json!({"track": kt, "position": 0, "length": 384, "name": "riff"})), "clip");
    let low = s(&r.call("clip.add", json!({"track": bt, "position": 192, "length": 192, "name": "low"})), "clip");
    r.call("note.add_many", json!({"clip": riff, "notes": [{"key": 60, "position": 0, "length": 24}, {"key": 64, "position": 48, "length": 24}, {"key": 60, "position": 96, "length": 24}]}));
    r.call("note.add_many", json!({"clip": low, "notes": [{"key": 40, "position": 0, "length": 24}]}));
    r.settle();
    let mut steps: Vec<Value> = Vec::new();
    let mut step = |r: &mut Rig, what: &str, made: i64, f: &mut dyn FnMut(&mut Rig)| {
        let d0 = r.depth();
        r.rt.update(|s, _| s.status.clear());
        f(r);
        r.settle();
        let (d, depth, status) = (r.reconcile(), r.depth(), r.rt.state.status.clone());
        eprintln!("real-w18-tools: {what}: depth {d0} -> {depth}, {} difference(s), {status}", d.len());
        steps.push(json!({"step": what, "undo_depth": [d0, depth], "differences": d, "status": status}));
        assert!(d.is_empty(), "{what}: {d:#?}");
        assert_eq!(depth - d0, made, "{what}: engine undo steps ({status})");
        status
    };
    let tool = |cmd: &'static str| move |r: &mut Rig| r.run(Command::Tools(TCmd::Run(cmd)));

    // ---- note tools on the open clip and the selected one
    r.run(Command::OpenPianoRoll(ui_id(&riff)));
    r.run(Command::SelectClip(ui_id(&low), false));
    r.run(Command::Tools(TCmd::Across));
    r.settle();
    let st = step(&mut r, "across: transpose", 1, &mut tool("note.transpose"));
    assert!(st.contains("ran on 2 clips as one step"), "{st}");
    assert_eq!((keys(&r, &riff), keys(&r, &low)), (vec![72, 76, 72], vec![52]));
    step(&mut r, "undo across", -1, &mut |r| r.run(Command::Undo));
    assert_eq!((keys(&r, &riff), keys(&r, &low)), (vec![60, 64, 60], vec![40]));
    let st = step(&mut r, "across: invert is refused", 0, &mut tool("note.invert"));
    assert!(st.contains("'command' is one of note.transpose"), "{st}");
    r.run(Command::Tools(TCmd::Across));

    // ---- notes to another track; split by pitch
    let bass = format!("Bass ({bt})");
    set(&mut r, "note.move_to_track", "track", &bass);
    let e4 = r.rt.state.pr_notes().iter().find(|n| n.pitch == 64).unwrap().id;
    r.rt.update(|s, _| s.sel_notes = vec![e4]);
    let st = step(&mut r, "move the selected note to Bass", 1, &mut tool("note.move_to_track"));
    assert!(st.contains("1 notes moved into a new clip"), "{st}");
    assert_eq!(keys(&r, &riff), [60, 60]);
    assert_eq!(r.rt.state.project.clips.iter().filter(|c| c.track == ui_id(&bt)).count(), 2, "the new clip is drawn");
    step(&mut r, "undo move", -1, &mut |r| r.run(Command::Undo));
    step(&mut r, "split by pitch", 1, &mut tool("note.split_by_pitch"));
    let made: Vec<TrackId> = r.rt.state.project.tracks.iter().filter(|t| t.name.starts_with("Keys ")).map(|t| t.id).collect();
    assert_eq!(made.len(), 2, "one track per key: {:?}", r.rt.state.project.tracks.iter().map(|t| &t.name).collect::<Vec<_>>());
    step(&mut r, "undo split", -1, &mut |r| r.run(Command::Undo));
    r.run(Command::OpenPianoRoll(ui_id(&low)));
    r.settle();
    let st = step(&mut r, "split one key: refused", 0, &mut tool("note.split_by_pitch"));
    assert!(st.contains("the clip holds fewer than two keys"), "{st}");
    // The same from another client.
    step(&mut r, "another client's move", 1, &mut |r| { r.call("note.move_to_track", json!({"clip": low, "track": kt, "scope": "clip"})); });
    step(&mut r, "another client's split", 1, &mut |r| { r.call("note.split_by_pitch", json!({"clip": riff})); });

    // ---- automation: write to end, a trim lane
    r.run(Command::SelectTrack(ui_id(&kt)));
    set(&mut r, "automation.write_to_end", "ticks", "2.1");
    set(&mut r, "automation.write_to_end", "value", "50");
    let auto = |r: &Rig| r.call("automation.get_state", json!({"track": kt, "automated_only": true}))["tracks"][0]["parameters"][0]["automation"].clone();
    step(&mut r, "write to end", 1, &mut tool("automation.write_to_end"));
    let a = auto(&r);
    assert!(a["points"].as_array().unwrap().iter().any(|p| p["ticks"] == 192 && p["out_value"] == 50), "{a}");
    set(&mut r, "automation.write_to_end", "value", "2000");
    let st = step(&mut r, "write out of range: refused", 0, &mut tool("automation.write_to_end"));
    assert!(st.contains("outside the range 0..200"), "{st}");
    let lanes = |r: &Rig| r.call("track.list", json!({}))["tracks"].as_array().unwrap().len();
    let before = lanes(&r);
    step(&mut r, "add a trim lane", 1, &mut tool("automation.add_trim"));
    assert_eq!(lanes(&r), before + 1);
    step(&mut r, "undo the trim lane", -1, &mut |r| r.run(Command::Undo));

    // ---- Range > Consolidate on audio, and on what it refuses
    let sample = r.call("browser.query", json!({"text": "bass01", "limit": 5}))["items"].as_array().and_then(|a| a.iter().find_map(|i| i["path"].as_str().map(String::from))).expect("a factory sample named bass01");
    let first = r.call("clip.import_file", json!({"path": sample, "position": 0}));
    let vox = s(&first, "track");
    r.call("clip.import_file", json!({"path": sample, "position": 96, "track": vox}));
    r.settle();
    let range = |r: &mut Rig, end: i64, t: &str| {
        let tracks = vec![ui_id(t)];
        r.rt.update(move |s, _| s.arr.range = Some(Range { start: 0, end, tracks }));
    };
    let mut consolidate = |r: &mut Rig| r.run(Command::Arr(ArrCmd::RangeOp("consolidate")));
    range(&mut r, BAR, &bt);
    let st = step(&mut r, "consolidate MIDI: nothing to do", 0, &mut consolidate);
    assert!(st.contains("nothing to consolidate"), "{st}");
    range(&mut r, 120, &vox);
    let st = step(&mut r, "consolidate across an edge: refused", 0, &mut consolidate);
    assert!(st.contains("crosses the region's edge"), "{st}");
    range(&mut r, BAR, &vox);
    let st = step(&mut r, "consolidate two audio clips", 1, &mut consolidate);
    assert!(st.contains("Consolidated 1 track(s)"), "{st}");
    let on = |r: &Rig| r.rt.state.project.clips.iter().filter(|c| c.track == ui_id(&vox)).map(|c| (c.start, c.len)).collect::<Vec<_>>();
    assert_eq!(on(&r), [(0, BAR)]);
    step(&mut r, "undo consolidate", -1, &mut |r| r.run(Command::Undo));
    assert_eq!(on(&r).len(), 2);

    // ---- another client's range, taken over in the View view
    r.run(Command::Arr(ArrCmd::W13(crate::arr13::Cmd::View("view"))));
    r.settle();
    r.call("range.set", json!({"start": 96, "end": 288, "tracks": [kt]}));
    let until = std::time::Instant::now() + std::time::Duration::from_secs(8);
    while r.rt.find("v13-range-take").is_none() {
        assert!(std::time::Instant::now() < until, "the other client's range is shown: {}", r.rt.state.status);
        r.frame();
    }
    step(&mut r, "take the engine's range", 0, &mut |r| r.press("v13-range-take"));
    assert_eq!(r.rt.state.arr.range, Some(Range { start: 960, end: 2880, tracks: vec![ui_id(&kt)] }));
    r.finish("w18.mmpz", &json!({"engine": version, "steps": steps}));
}

#[test]
fn real_engine_lyrics_and_slides_are_drawn_on_the_notes() {
    let Some(mut r) = Rig::start("real-w18-marks") else { return };
    let version = r.call("control.version", json!({}))["version"].clone();
    let kt = r.call("track.add", json!({"type": "instrument", "name": "Voice", "instrument": "tripleoscillator"}))["id"].as_str().unwrap().to_string();
    let clip = r.call("clip.add", json!({"track": kt, "position": 0, "length": 384, "name": "verse"}))["clip"].as_str().unwrap().to_string();
    r.call("note.add_many", json!({"clip": clip, "notes": [{"key": 60, "position": 0, "length": 48}, {"key": 62, "position": 48, "length": 48}, {"key": 64, "position": 96, "length": 48}]}));
    r.settle();
    r.run(Command::OpenPianoRoll(ui_id(&clip)));
    r.settle();
    let ids: Vec<NoteId> = r.rt.state.pr_notes().iter().map(|n| n.id).collect();
    let values = |r: &Rig| -> Vec<String> {
        let nodes = crate::a11y_tests::tree_nodes(&r.rt);
        ids.iter().map(|n| nodes.iter().find(|x| x["key"] == format!("note-{n}")).and_then(|x| x["value"].as_str().map(String::from)).unwrap()).collect()
    };
    // The Lyrics form: one undo step, and each note shows the syllable the engine reports.
    set(&mut r, "note.lyrics", "text", "la-li lu");
    let d0 = r.depth();
    r.run(Command::Tools(TCmd::Run("note.lyrics")));
    r.settle();
    assert_eq!(r.depth(), d0 + 1, "{}", r.rt.state.status);
    let sung: Vec<String> = r.call("note.list", json!({"clip": clip}))["notes"].as_array().unwrap().iter().map(|n| n["lyric"].as_str().unwrap().to_string()).collect();
    assert_eq!(sung, ["la-", "li", "lu"]);
    let drawn = values(&r);
    for (v, l) in drawn.iter().zip(&sung) {
        assert!(v.ends_with(&format!(", lyric {l}")) && r.rt.elements().iter().any(|e| e.text.as_deref() == Some(l.as_str())), "{v}: {l}");
    }
    // The note's Mark slide button; then another client clears it and sings a word of its own.
    r.rt.update(|s, _| { s.sel_notes = vec![ids[1]]; s.pr_active = true; s.show_inspector = true; });
    r.settle();
    r.press("np-slide-1");
    r.settle();
    assert_eq!(r.depth(), d0 + 2, "{}", r.rt.state.status);
    assert_eq!(r.call("note.list", json!({"clip": clip}))["notes"][1]["slide"], true);
    assert!(values(&r)[1].ends_with(", lyric li, slide") && r.rt.find(&format!("note-slide-{}", ids[1])).is_some(), "{:?}", values(&r));
    let slid = values(&r);
    r.call("note.slide_set", json!({"clip": clip, "note": format!("note-{}", ids[1]), "slide": false}));
    r.call("note.lyrics", json!({"clip": clip, "lyrics": [{"note": format!("note-{}", ids[0]), "text": "ah"}]}));
    r.settle();
    assert!(values(&r)[0].ends_with(", lyric ah") && r.rt.find(&format!("note-slide-{}", ids[1])).is_none(), "{:?}", values(&r));
    for _ in 0..4 {
        r.run(Command::Undo);
        r.settle();
    }
    assert!(values(&r).iter().all(|v| !v.contains("lyric") && !v.contains("slide")), "undo takes them off: {:?}, {}", values(&r), r.rt.state.status);
    let d = r.reconcile();
    assert!(d.is_empty(), "{d:#?}");
    r.finish("marks.mmpz", &json!({"engine": version, "lyrics": drawn, "slide": slid}));
}
