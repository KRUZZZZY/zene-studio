//! W8 in the arrangement on the real engine (gated on `ZENE_ENGINE_BIN`). A second connection makes
//! the fixture (an audio track with two overlapping factory-sample clips, an instrument track) and
//! reads the engine afresh after each step: the time signature and a 6/8 tempo-map change move the
//! bars; the tempo lane's click, Up and ramp; the map to and from a MIDI file; the crossfade editor's
//! one `clip.crossfade`; the More column's input transform, articulation, spacer, visibility set,
//! role, automatic fades and section move; transients read while shown; the Audition tool; a range
//! bounced to a new track. After each group the UI model equals the engine. Evidence:
//! `$ZENE_ENGINE_EVIDENCE/real-arrange-w8/`.

use rune::{Key, Mods};
use serde_json::{Value, json};

use crate::arrange_cmd::ArrCmd;
use crate::arrange_extra::XCmd;
use crate::arrange_model::{ArrOp, Range};
use crate::command::Command;
use crate::metre::Metre;
use crate::model::*;
use crate::real_w8_rig::Rig;

#[test]
fn real_engine_arrangement_w8() {
    let Some(mut r) = Rig::start("real-arrange-w8") else { return };
    let sample = r.call("browser.query", json!({"text": "bass01", "limit": 5}))["items"].as_array().and_then(|a| a.iter().find_map(|i| i["path"].as_str().map(String::from))).expect("a factory sample named bass01");
    r.call("arrangement.modes", json!({"overlap": "free"}));
    let imp = r.call("clip.import_file", json!({"path": sample, "position": 0}));
    let atrack = imp["track"].as_str().unwrap().to_string();
    let c1 = imp["clip"].as_str().unwrap().to_string();
    r.call("clip.resize", json!({"clip": c1, "length": 96}));
    let c2 = r.call("clip.import_file", json!({"path": sample, "position": 72, "track": atrack}))["clip"].as_str().unwrap().to_string();
    r.call("clip.resize", json!({"clip": c2, "length": 96}));
    let keys = r.call("track.add", json!({"type": "instrument", "name": "Keys", "instrument": "tripleoscillator"}))["id"].as_str().unwrap().to_string();
    r.settle();
    let ui = |id: &str| crate::zene_view::ui_id(id);
    let mut ev: Vec<Value> = Vec::new();
    let mut check = |r: &mut Rig, what: &str| {
        let d = r.reconcile();
        eprintln!("real-arrange-w8: {what}: {} difference(s); {}", d.len(), r.rt.state.status);
        ev.push(json!({"step": what, "differences": d, "status": r.rt.state.status}));
        assert!(d.is_empty(), "{what}: {d:#?}");
    };
    // 1. Bars from the engine's metre.
    r.run(Command::Arr(ArrCmd::Op(ArrOp::TimeSig { num: 3, den: 4 })));
    r.run(Command::Arr(ArrCmd::Op(ArrOp::TempoAdd { tick: 2 * 1440, bpm: Some(140), sig: Some((6, 8)) })));
    let m = Metre::of(r.rt.state.engine.arrange());
    assert_eq!(m.bars(0, 4 * 1440).iter().map(|b| b.0).collect::<Vec<_>>(), [0, 1440, 2880, 4320, 5760]);
    assert_eq!(m.at(3000).num, 6);
    assert_eq!(r.call("transport.tempo_map_get", json!({}))["events"][0]["numerator"], 6);
    check(&mut r, "3/4 and a 6/8 change");
    // 2. The tempo lane: Up raises the event 1 bpm, R makes it ramp.
    r.run(Command::Arr(ArrCmd::ShowPanel));
    r.focus("tempo-pt-0");
    r.key(Key::Up, Mods::default());
    r.focus("tempo-pt-0");
    r.key(Key::Text("r".into()), Mods::default());
    let e0 = r.call("transport.tempo_map_get", json!({}))["events"][0].clone();
    assert_eq!((e0["bpm"].as_i64(), e0["ramp"].as_bool(), e0["numerator"].as_i64()), (Some(141), Some(true), Some(6)), "{e0}");
    check(&mut r, "tempo lane keys");
    // 3. The map to a MIDI file and back.
    let mid = r.ev.join("map.mid").display().to_string();
    r.rt.update(move |s, _| s.arr.smf_edit.text = mid);
    r.press("arr-smf-export");
    r.run(Command::Arr(ArrCmd::Op(ArrOp::TempoClear)));
    r.press("arr-smf-import");
    let back = r.call("transport.tempo_map_get", json!({}));
    eprintln!("real-arrange-w8: imported map {back}");
    assert!(back["events"].as_array().is_some_and(|a| a.iter().any(|e| e["bpm"] == 141)), "{back}");
    check(&mut r, "tempo map through a MIDI file");
    // 4. The crossfade editor: one clip.crossfade with the edited lengths and shapes.
    r.run(Command::SelectClip(ui(&c1), false));
    r.run(Command::SelectClip(ui(&c2), true));
    r.run(Command::Arr(ArrCmd::CrossfadeEditor));
    r.press("xf-out-shorter");
    r.press("xf-in-shape-s_curve");
    let d0 = r.depth();
    r.press("xf-apply");
    let st = r.call("clip.get_state", json!({"clip": c2}));
    assert_eq!(st["fade_in_shape"], "s_curve", "{st}");
    assert_eq!(r.depth() - d0, 1);
    check(&mut r, "crossfade editor");
    // 5. The More column on Keys.
    r.run(Command::SelectTrack(ui(&keys)));
    r.press("arr-it-tr-up");
    assert_eq!(r.call("track.input_transform_get", json!({"track": keys}))["transform"]["transpose"], 1);
    r.rt.update(|s, _| s.arr.extra.artic_edit.text = "Legato C1".into());
    r.press("arr-artic-add");
    assert_eq!(r.call("track.articulations", json!({"track": keys}))["articulations"][0]["name"], "Legato");
    r.rt.update(|s, _| s.arr.extra.spacer_edit.text = "Verse".into());
    r.press("arr-spacer-add");
    assert_eq!(r.call("track.spacers", json!({}))["spacers"][0]["label"], "Verse");
    r.rt.update(|s, _| s.arr.extra.set_edit.text = "All".into());
    r.press("arr-set-save");
    assert_eq!(r.call("track.visibility_set_list", json!({}))["sets"][0]["name"], "All");
    r.press("arr-role");
    assert_eq!(r.call("track.get_state", json!({"track": keys}))["role"], "neutral");
    r.press("arr-role");
    assert_eq!(r.call("track.get_state", json!({"track": keys}))["role"], "instrument");
    r.press("arr-autofade-5");
    assert_eq!(r.call("arrangement.modes", json!({}))["auto_fade_ms"], 5);
    check(&mut r, "More column");
    // 6. A section moved to the play head.
    r.run(Command::Arr(ArrCmd::Op(ArrOp::SectionAdd { start: 0, end: 1440, name: "Intro".into() })));
    let sec = r.rt.state.engine.arrange().unwrap().sections[0].id.clone();
    r.run(Command::Seek(4 * 1440));
    r.run(Command::Arr(ArrCmd::Extra(XCmd::SectionMove(sec.clone(), "gap"))));
    let s0 = r.call("section.list", json!({}))["sections"][0].clone();
    assert_eq!(s0["start"], 4 * 144, "{s0}");
    check(&mut r, "section move");
    // 7. Transients read while the engine's mode is on.
    r.run(Command::Arr(ArrCmd::ToggleMode("show_transients")));
    let tr = r.rt.state.engine.arrange().unwrap().transients.clone();
    eprintln!("real-arrange-w8: transients {tr:?}");
    assert!(tr.contains_key(&c1), "{tr:?}");
    // 8. The Audition tool on the audio lane, then a range bounce of it.
    r.run(Command::Arr(ArrCmd::Tool(crate::arrange_cmd::Tool::Audition)));
    r.rt.update(|s, _| s.show_dock = false);
    r.settle();
    let lanes = r.rect("lanes");
    let row = r.rect(&format!("track-{}", ui(&atrack)));
    // An empty part of the audio lane, past its clips.
    r.drag((lanes[0] + lanes[2] - 40.0, row[1] + row[3] / 2.0), (0.0, 0.0));
    let audition = r.rt.state.status.clone();
    eprintln!("real-arrange-w8: audition: {audition}");
    assert!(audition.contains("Audition stopped") || audition.contains("Auditioning"), "{audition}");
    r.run(Command::Arr(ArrCmd::Tool(crate::arrange_cmd::Tool::Select)));
    let a = ui(&atrack);
    r.rt.update(move |s, _| s.arr.range = Some(Range { start: 0, end: 960, tracks: vec![a] }));
    let n0 = r.call("track.list", json!({}))["count"].as_i64().unwrap();
    r.run(Command::Arr(ArrCmd::RangeOut(false)));
    let n1 = r.call("track.list", json!({}))["count"].as_i64().unwrap();
    eprintln!("real-arrange-w8: bounce: {} tracks -> {}; {}", n0, n1, r.rt.state.status);
    assert_eq!(n1, n0 + 1);
    check(&mut r, "range bounce");
    r.finish("w8.mmpz", &json!({"steps": ev, "audition": audition}));
}
