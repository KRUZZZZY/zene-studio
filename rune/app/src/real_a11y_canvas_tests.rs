//! W18: the accessibility check on the drawn canvases of a REAL engine's project (`a11y-canvas`; gated
//! on `ZENE_ENGINE_BIN`; a sandboxed engine on the Dummy audio device: NO SOUND). A second connection
//! makes the project; the window shows the timeline, the piano roll with a controller lane, the tempo
//! lane, the launcher and an automation lane. On each: the check (`audit.rs`) finds nothing nameless,
//! roleless, stateless or unreachable; every drawn item is a node with a name that says what and where
//! it is; and the keyboard alone works it: the item is focused, a key is pressed, and the engine,
//! asked through the second connection, has the change. The second test does the same for the Qt
//! editor's other described canvases: the waveform, the take lanes with their composite, the
//! crossfade curves and the rack's XY pad.
//!
//! Not proven here: what a screen reader says to a person.
//! Evidence: `$ZENE_ENGINE_EVIDENCE/real-a11y-canvas{,-2}/`.

use rune::{Key, Mods};
use serde_json::{Value, json};

use crate::arrange_cmd::ArrCmd;
use crate::command::Command;
use crate::ctl_lane::Ctl;
use crate::desk::DeskCmd;
use crate::real_w8_rig::Rig;
use crate::state::*;
use crate::tools_ui::{Panel, TCmd};
use crate::w7_ui::WCmd;

/// The check on what is shown; returns its summary and the names of the items keyed `prefix`<something>.
fn check(r: &Rig, what: &str, items: &[(&str, usize)], log: &mut Vec<Value>) {
    let rep = crate::audit::check(&r.rt.accessibility_json());
    assert!(rep.controls >= 10 && rep.nameless + rep.roleless + rep.stateless + rep.unreachable == 0, "{what}: {} {:#?}", rep.summary(), rep.findings);
    let v = crate::a11y_tests::violations(&r.rt, what);
    assert!(v.is_empty(), "{what}: {v:#?}");
    let nodes = crate::a11y_tests::tree_nodes(&r.rt);
    let mut said = Vec::new();
    for (prefix, want) in items {
        let focusable: Vec<&Value> = nodes.iter()
            .filter(|n| n["key"].as_str().is_some_and(|k| k.split_once(prefix).is_some_and(|(_, rest)| rest.chars().all(|c| c.is_ascii_digit()))) && n["actions"].as_array().is_some_and(|a| a.iter().any(|x| x == "focus")) && matches!(n["role"].as_str(), Some("list-item" | "button")))
            .collect();
        assert_eq!(focusable.len(), *want, "{what}: {prefix}: {focusable:#?}");
        said.extend(focusable.iter().map(|n| n["name"].clone()));
    }
    log.push(json!({"canvas": what, "check": rep.summary(), "items": said}));
}

fn name(r: &Rig, key: &str) -> String {
    crate::a11y_tests::tree_nodes(&r.rt).iter().find(|n| n["key"] == key).and_then(|n| n["name"].as_str()).unwrap_or_else(|| panic!("no node {key}")).to_string()
}

/// Focus an item as Tab does and press keys on it.
fn press(r: &mut Rig, item: &str, keys: &[Key]) {
    r.focus(item);
    assert_eq!(crate::a11y_tests::focused(&r.rt).as_deref(), Some(item), "the keyboard reaches {item}");
    for k in keys {
        r.key(k.clone(), Mods::default());
    }
}

#[test]
fn real_engine_every_canvas_passes_the_accessibility_check_and_takes_keys() {
    let Some(mut r) = Rig::start("real-a11y-canvas") else { return };
    let version = r.call("control.version", json!({}))["version"].clone();
    let s = |v: &Value, k: &str| v[k].as_str().unwrap().to_string();
    let keys = s(&r.call("track.add", json!({"type": "instrument", "name": "Keys", "instrument": "tripleoscillator"})), "id");
    let clip = s(&r.call("clip.add", json!({"track": keys, "position": 0, "length": 192, "name": "riff"})), "clip");
    r.call("clip.add", json!({"track": keys, "position": 384, "length": 192, "name": "tail"}));
    r.call("note.add_many", json!({"clip": clip, "notes": [{"key": 60, "position": 0, "length": 48}, {"key": 64, "position": 96, "length": 48}]}));
    r.call("clip.controllers_set", json!({"clip": clip, "lane": "cc:1", "points": [{"tick": 0, "value": 20}, {"tick": 96, "value": 90}]}));
    r.call("transport.tempo_map_add", json!({"tick": 192, "bpm": 150}));
    r.call("session.set_grid", json!({"scenes": 2, "tracks": 2}));
    r.call("session.set_slot", json!({"track": 0, "scene": 0, "type": "midi", "pattern": 0, "name": "Intro"}));
    // The oscillator volume, 0..200.
    let param = "inst/0";
    r.call("automation.lane_add", json!({"track": keys, "parameter": param}));
    r.call("automation.add_point", json!({"track": keys, "parameter": param, "ticks": 96, "value": 50.0}));
    r.settle();
    let mut log = Vec::new();
    let nid = r.call("note.list", json!({"clip": clip}))["notes"][0]["note"].as_str().unwrap().to_string();
    let points = |r: &Rig| -> Vec<(i64, f64)> {
        let v = r.call("automation.get_state", json!({"track": keys, "automated_only": true}));
        let p = v["tracks"][0]["parameters"].as_array().unwrap().iter().find(|p| p["id"] == param).unwrap().clone();
        p["automation"]["points"].as_array().unwrap_or_else(|| panic!("points: {p}")).iter().map(|x| (x["ticks"].as_i64().unwrap(), x["value"].as_f64().unwrap())).collect()
    };

    // ---- The timeline: clips and the automation lane's points.
    r.rt.update(|s, _| s.show_dock = false);
    r.settle();
    check(&r, "timeline and automation lane", &[("clip-", 2), ("-pt-", points(&r).len())], &mut log);
    let clip_name = name(&r, &clip);
    assert!(clip_name.starts_with("MIDI clip riff, on Keys, bar 1 beat 1, 1 bar"), "{clip_name}");
    press(&mut r, &clip, &[Key::Enter, Key::Right]);
    let at = r.call("clip.get_state", json!({"clip": clip}))["position"].as_i64().unwrap();
    assert!(at > 0, "Enter selects the focused clip and Right moves it: {}", r.rt.state.status);
    assert!(!name(&r, &clip).contains("bar 1 beat 1,"), "and its name says the new place: {}", name(&r, &clip));
    r.run(Command::Undo);
    let before = points(&r);
    let pt = crate::a11y_tests::tree_nodes(&r.rt).iter().filter_map(|n| n["key"].as_str().filter(|k| k.contains("-pt-")).map(String::from)).next_back().unwrap();
    press(&mut r, &pt, &[Key::Up]);
    let after = points(&r);
    assert!(after.last().unwrap().1 > before.last().unwrap().1 && after.len() == before.len(), "Up raises the point: {before:?} -> {after:?}, {}", r.rt.state.status);
    log.push(json!({"keys": {"clip moved to": at, "automation": [before, after]}}));

    // ---- The piano roll with a controller lane.
    r.run(Command::OpenPianoRoll(crate::zene_view::ui_id(&clip)));
    r.run(Command::Tools(TCmd::CtlLane(Some(Ctl::Cc(1)))));
    r.settle();
    check(&r, "piano roll and controller lane", &[("note-", 2), ("ctl-pt-", 2)], &mut log);
    assert_eq!((name(&r, &nid), name(&r, "ctl-pt-1").starts_with("CC 1 mod wheel point 2 of 2: beat 3.00, value 90")), ("Note C4 at bar 1 beat 1".into(), true));
    press(&mut r, &nid, &[Key::Enter, Key::Up]);
    assert_eq!(r.call("note.list", json!({"clip": clip}))["notes"][0]["key"], 61);
    assert_eq!(name(&r, &nid), "Note C#4 at bar 1 beat 1, selected");
    press(&mut r, "ctl-pt-1", &[Key::Down]);
    let cc = r.call("clip.controllers_get", json!({"clip": clip}))["lanes"].as_array().unwrap().iter().find(|l| l["lane"] == "cc:1").unwrap()["points"][1]["value"].as_i64().unwrap();
    assert!(cc < 90, "Down lowers the point: {cc}");
    log.push(json!({"keys": {"note key": 61, "cc value": cc}}));

    // ---- The tempo lane.
    r.rt.update(|s, _| {
        s.show_dock = true;
        s.dock_tab = DockTab::Arrange;
    });
    r.settle();
    check(&r, "tempo lane", &[("tempo-pt-", 1)], &mut log);
    assert_eq!(name(&r, "tempo-pt-0"), "Tempo event at 2.1.000: 150 bpm");
    press(&mut r, "tempo-pt-0", &[Key::Up]);
    let map = r.call("transport.tempo_map_get", json!({}));
    assert_eq!(map["events"][0]["bpm"].as_f64(), Some(151.0), "{map}");

    // ---- The launcher.
    r.rt.update(|s, _| s.dock_tab = DockTab::W4(Panel::Launcher));
    r.settle();
    check(&r, "launcher", &[("cell-0-", 2), ("cell-1-", 2), ("cell-launch-0-0", 1)], &mut log);
    assert!(name(&r, "cell-0-0").starts_with("Cell column 1 scene 1: ") && name(&r, "cell-0-0").contains("Intro"), "{}", name(&r, "cell-0-0"));
    press(&mut r, "cell-0-0", &[Key::Enter]);
    assert!(name(&r, "cell-0-0").ends_with(", picked"), "{}", name(&r, "cell-0-0"));
    press(&mut r, "cell-launch-0-0", &[Key::Enter]);
    let slots = r.call("session.get_state", json!({}));
    let c = &slots["columns"][0];
    assert!(c["track"] == 0 && c["scene"] == 0 && matches!(c["phase"].as_str(), Some("launching" | "playing")), "Enter launches the cell: {slots}");
    log.push(json!({"keys": {"tempo": 151, "launched": true}}));
    r.call("session.stop_all", json!({}));
    r.call("transport.stop", json!({}));
    r.settle();
    eprintln!("real-a11y-canvas: {version}: {log:#?}");
    r.finish("canvas.mmpz", &json!({"engine": version, "canvases": log}));
}

/// The one node keyed `key`: its name and value.
fn said(r: &Rig, key: &str) -> (String, String) {
    let nodes = crate::a11y_tests::tree_nodes(&r.rt);
    let n = nodes.iter().find(|n| n["key"] == key).unwrap_or_else(|| panic!("no node {key}: {}", r.rt.state.status));
    (n["name"].as_str().unwrap_or("").into(), n["value"].as_str().unwrap_or("").into())
}

#[test]
fn real_engine_waveform_takes_crossfade_and_xy_pad_pass_the_accessibility_check() {
    let Some(mut r) = Rig::start("real-a11y-canvas-2") else { return };
    let version = r.call("control.version", json!({}))["version"].clone();
    let s = |v: &Value, k: &str| v[k].as_str().unwrap().to_string();
    let sample = r.call("browser.query", json!({"text": "bass01", "limit": 5}))["items"].as_array().and_then(|a| a.iter().find_map(|i| i["path"].as_str().map(String::from))).expect("a factory sample named bass01");
    r.call("arrangement.modes", json!({"overlap": "free"}));
    let first = r.call("clip.import_file", json!({"path": sample, "position": 0}));
    let (track, a) = (s(&first, "track"), s(&first, "clip"));
    let b = s(&r.call("clip.import_file", json!({"path": sample, "position": 48, "track": track})), "clip");
    for c in [&a, &b] {
        r.call("clip.resize", json!({"clip": c, "length": 192}));
    }
    r.settle();
    let ui = |id: &str| crate::zene_view::ui_id(id);
    let mut log = Vec::new();

    // ---- The waveform: a dragged selection is in its value.
    r.run(Command::SelectClip(ui(&a), false));
    r.run(Command::W7(WCmd::OpenSample));
    r.settle();
    let w = r.rect("wave");
    r.drag((w[0] + w[2] * 0.25, w[1] + w[3] / 2.0), (w[2] * 0.25, 0.0));
    r.settle();
    let wave = said(&r, "wave");
    assert!(wave.0.starts_with("Waveform of the clip's source") && wave.1.contains("selected ") && wave.1.contains(" to "), "{wave:?}");
    check(&r, "waveform", &[], &mut log);

    // ---- Two takes on lanes, comped by keys alone.
    r.run(Command::SelectTrack(ui(&track)));
    r.run(Command::Tools(TCmd::Show(Panel::Takes)));
    r.settle();
    for _ in 0..2 {
        r.press("takes-add");
        r.settle();
    }
    for (clip, lane) in [(&a, 0), (&b, 1)] {
        r.run(Command::SelectClip(ui(clip), false));
        r.settle();
        r.press(&format!("take-assign-{lane}"));
        r.settle();
    }
    r.run(Command::SelectTrack(ui(&track)));
    r.settle();
    r.rt.update(|s, _| s.w7.cursor = 0);
    press(&mut r, "takes-strip", &[Key::Text("m".into()), Key::Right, Key::Right, Key::Enter]);
    let comp = r.call("comp.get_state", json!({"track": track}));
    assert_eq!(comp["composite"]["segments"].as_array().map(Vec::len), Some(1), "m, Right, Right, Enter comp a range: {comp}");
    let (lanes, strip, grid) = ([said(&r, "take-lane-0"), said(&r, "take-lane-1")], said(&r, "comp-strip"), said(&r, "takes-strip"));
    assert!(lanes.iter().all(|l| l.0.ends_with(": 1 takes")) && lanes[0].1.starts_with("take 1.1.000 to ") && lanes[1].1.starts_with("take 1.2.000 to "), "{lanes:?}");
    assert!(strip.0.starts_with("Composite: ") && strip.0.contains(": lane ") && grid.1.starts_with("Lane "), "{strip:?} {grid:?}");
    check(&r, "take lanes and composite", &[], &mut log);

    // ---- The crossfade editor on the overlap.
    r.run(Command::SelectClip(ui(&a), false));
    r.run(Command::SelectClip(ui(&b), true));
    r.run(Command::Arr(ArrCmd::ShowPanel));
    r.settle();
    r.run(Command::Arr(ArrCmd::CrossfadeEditor));
    r.settle();
    let curves = said(&r, "xf-curves");
    assert!(curves.0.starts_with("Crossfade curves: fade out ") && curves.0.contains(" beats, fade in "), "{curves:?}");
    check(&r, "crossfade editor", &[], &mut log);
    r.key(Key::Escape, Mods::default());
    assert!(r.rt.find("xf-curves").is_none(), "Escape closes the editor");

    // ---- The rack's XY pad on two macros.
    let keys = s(&r.call("track.add", json!({"type": "instrument", "name": "Keys", "instrument": "tripleoscillator"})), "id");
    let ch = r.call("mixer.add_channel", json!({}))["channel"].clone();
    r.call("track.set_mixer_channel", json!({"track": keys, "channel": ch}));
    for n in ["X", "Y"] {
        r.call("rack.macro_add", json!({"channel": ch, "name": n}));
    }
    r.settle();
    r.run(Command::SelectTrack(ui(&keys)));
    r.run(Command::Desk(DeskCmd::View("rack")));
    r.settle();
    press(&mut r, "xy-pad", &[Key::Right, Key::Up]);
    let m = r.call("rack.get_state", json!({"channel": ch}))["macros"].clone();
    assert!((m[0]["value"].as_f64().unwrap() - 0.01).abs() < 1e-4 && (m[1]["value"].as_f64().unwrap() - 0.01).abs() < 1e-4, "{m}");
    let pad = said(&r, "xy-pad");
    assert!(pad.0 == "XY pad" && pad.1.contains('1'), "{pad:?}");
    check(&r, "XY pad", &[], &mut log);
    eprintln!("real-a11y-canvas-2: {version}: {log:#?} {wave:?} {lanes:?} {strip:?} {curves:?} {pad:?}");
    r.finish("canvas2.mmpz", &json!({"engine": version, "canvases": log, "said": [wave, strip, curves, pad]}));
}
