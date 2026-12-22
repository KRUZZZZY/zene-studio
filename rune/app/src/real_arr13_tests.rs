//! W13 on the real engine (gated on `ZENE_ENGINE_BIN`; the shared W8 rig: a sandboxed engine, Dummy
//! audio, NO SOUND). A second connection makes each fixture and reads the engine afresh after each
//! act; the engine undo steps of the acts are measured (`control.undo_depth`) and written to the
//! evidence. Evidence: `$ZENE_ENGINE_EVIDENCE/real-arr13-*/`.

use rune::{Key, Mods};
use serde_json::{Value, json};

use crate::arr13::Cmd;
use crate::arrange_cmd::ArrCmd;
use crate::auto_lanes::ui_id;
use crate::command::Command;
use crate::real_w8_rig::Rig;

fn show(r: &mut Rig, track: Option<&str>, view: &'static str) {
    if let Some(t) = track {
        r.run(Command::SelectTrack(ui_id(t)));
    }
    r.run(Command::Arr(ArrCmd::W13(Cmd::View(view))));
}

/// Frames until `ok` (the engine's events and the desk's reads arrive in their own time), bounded.
fn until(r: &mut Rig, what: &str, ok: impl Fn(&Rig) -> bool) {
    let t0 = std::time::Instant::now();
    while !ok(r) {
        assert!(t0.elapsed() < std::time::Duration::from_secs(30), "waited 30 s for {what}; status {}", r.rt.state.status);
        r.frame();
    }
    r.settle();
}

fn shown(r: &mut Rig, key: &str) {
    until(r, &format!("the control {key}"), |r| r.rt.find(key).is_some());
}

/// Wait until the UI's project has the track `id` made on the second connection.
fn reaches_ui(r: &mut Rig, id: &str) {
    let t = ui_id(id);
    until(r, &format!("{id} in the UI"), |r| r.rt.state.project.tracks.iter().any(|x| x.id == t));
}

fn keyon(r: &mut Rig, key: &str, k: Key, mods: Mods) {
    shown(r, key);
    r.focus(key);
    r.key(k, mods);
}

fn typed(r: &mut Rig, key: &str, text: &str) {
    shown(r, key);
    r.press(key);
    let t = text.to_string();
    r.rt.update(move |s, _| s.desk.edit = rune::TextEdit::new(&t));
    keyon(r, &format!("edit-{key}"), Key::Enter, Mods::default());
}

/// Act through `go`, measure the engine's undo steps, and keep both for the evidence.
fn step(r: &mut Rig, steps: &mut Vec<Value>, what: &str, go: impl FnOnce(&mut Rig)) -> i64 {
    let d0 = r.depth();
    go(r);
    let made = r.depth() - d0;
    eprintln!("real-arr13: {what}: {made} undo step(s); {}", r.rt.state.status);
    steps.push(json!({"act": what, "undo_steps": made, "status": r.rt.state.status}));
    made
}

fn press(r: &mut Rig, steps: &mut Vec<Value>, key: &str) -> i64 {
    shown(r, key);
    step(r, steps, key, |r| r.press(key))
}

fn id_of(v: &Value) -> String {
    v["id"].as_str().unwrap_or_else(|| panic!("no id in {v}")).to_string()
}

/// The engine's clips of a track as (position, length), in time order.
fn clips(r: &Rig, track: &str) -> Vec<(i64, i64)> {
    let l = r.call("clip.list", json!({"track": track}));
    let mut v: Vec<(i64, i64)> = l["clips"].as_array().unwrap().iter().map(|c| (c["start"].as_i64().unwrap(), c["length"].as_i64().unwrap())).collect();
    v.sort();
    v
}

/// A mono 16-bit WAV of `secs` seconds with a hit every half second.
pub fn wav(path: &std::path::Path, secs: u32) {
    let n = 44_100 * secs;
    let mut b = Vec::with_capacity(44 + 2 * n as usize);
    b.extend(b"RIFF");
    b.extend((36 + 2 * n).to_le_bytes());
    b.extend(b"WAVEfmt ");
    b.extend(16u32.to_le_bytes());
    b.extend(1u16.to_le_bytes());
    b.extend(1u16.to_le_bytes());
    b.extend(44_100u32.to_le_bytes());
    b.extend(88_200u32.to_le_bytes());
    b.extend(2u16.to_le_bytes());
    b.extend(16u16.to_le_bytes());
    b.extend(b"data");
    b.extend((2 * n).to_le_bytes());
    for i in 0..n {
        let loud = if i % 22_050 < 2_000 { 1.0 } else { 0.02 };
        b.extend(((12_000.0 * (i as f32 * 0.05).sin() * loud) as i16).to_le_bytes());
    }
    std::fs::write(path, b).unwrap();
}

#[test]
fn real_engine_folder_routing_summary_clips_versions_bus_comp_and_pattern_tracks() {
    let Some(mut r) = Rig::start("real-arr13-tracks") else { return };
    let add = |r: &Rig, kind: &str, name: &str| id_of(&r.call("track.add", json!({"type": kind, "name": name, "instrument": "tripleoscillator"})));
    let (bass, keys) = (add(&r, "instrument", "Bass"), add(&r, "instrument", "Keys"));
    let f = id_of(&r.call("track.add", json!({"type": "folder", "name": "Group"})));
    for (t, at, len) in [(&bass, 0, 768), (&keys, 384, 768), (&keys, 1920, 192)] {
        r.call("clip.add", json!({"track": t, "position": at, "length": len}));
    }
    reaches_ui(&mut r, &f);
    let mine = [ui_id(&bass), ui_id(&keys)];
    until(&mut r, "the three clips in the UI", move |r| r.rt.state.project.clips.iter().filter(|c| mine.contains(&c.track)).count() == 3);
    let mut steps = Vec::new();
    // W8's visibility sets on the real engine (saved, a track hidden, the set applied, removed):
    // the release notes' "visibility sets" were proven on the fake only for apply and remove.
    show(&mut r, Some(&keys), "panel");
    r.rt.update(|s, _| s.arr.extra.set_edit.text = "All".into());
    press(&mut r, &mut steps, "arr-set-save");
    r.run(Command::Arr(ArrCmd::HideTrack));
    let visible = |r: &Rig| r.call("track.get_state", json!({"track": keys}))["visible"].clone();
    assert_eq!(visible(&r), false);
    press(&mut r, &mut steps, "arr-set-apply-All");
    assert_eq!(visible(&r), true, "the set shows the track again on the engine");
    let k = ui_id(&keys);
    until(&mut r, "the track shown again in the UI", move |r| r.rt.state.project.lanes().any(|t| t.id == k));
    press(&mut r, &mut steps, "arr-set-rm-All");
    assert_eq!(r.call("track.visibility_set_list", json!({}))["sets"], json!([]));
    // The folder: an empty one cannot route (the engine's words); every track moves to it.
    show(&mut r, Some(&f), "folder");
    let empty_routing = press(&mut r, &mut steps, "f13-routing");
    let refusal = r.rt.state.status.clone();
    assert!(refusal.contains("a routing folder needs at least one child to sum"), "{refusal}");
    assert_eq!(empty_routing, 0, "a refused routing edit leaves no undo step (0.4.0-alpha.8838 left one; the engine built from 9366e3f4af leaves none)");
    for t in [&bass, &keys] {
        show(&mut r, Some(t), "folder");
        assert_eq!(press(&mut r, &mut steps, &format!("f13-to-{f}")), 1);
    }
    let st = |r: &Rig| r.call("track.folder_get_state", json!({"track": f}));
    assert_eq!((st(&r)["child_count"].as_i64(), st(&r)["mode"].as_str().map(String::from)), (Some(2), Some("group".into())));
    show(&mut r, Some(&f), "folder");
    assert_eq!(press(&mut r, &mut steps, "f13-routing"), 1);
    assert_eq!((st(&r)["routing"].clone(), st(&r)["children"][0]["mixer_channel"] == st(&r)["mixer_channel"]), (json!(true), true), "{}", st(&r));
    assert_eq!(press(&mut r, &mut steps, "f13-pinned"), 1);
    assert_eq!(press(&mut r, &mut steps, "f13-collapsed"), 1);
    assert_eq!((st(&r)["pinned"].clone(), st(&r)["collapsed"].clone()), (json!(true), json!(true)));
    press(&mut r, &mut steps, "f13-collapsed");
    // The summary clips as the engine cuts them: select (no step), move, resize, split, drag, delete.
    let spans = |r: &Rig| r.call("track.folder_spans", json!({"folder": f}))["spans"].clone();
    assert_eq!((spans(&r)[0]["start"].as_i64(), spans(&r)[0]["end"].as_i64(), spans(&r)[1]["start"].as_i64()), (Some(0), Some(1152), Some(1920)), "{}", spans(&r));
    assert_eq!(step(&mut r, &mut steps, "Enter selects summary clip 1", |r| keyon(r, "f13-span-0", Key::Enter, Mods::default())), 0);
    assert_eq!(spans(&r)[0]["selected"], true);
    assert_eq!(step(&mut r, &mut steps, "Right moves it a beat", |r| keyon(r, "f13-span-0", Key::Right, Mods::default())), 1);
    assert_eq!((clips(&r, &bass), clips(&r, &keys)[0]), (vec![(48, 768)], (432, 768)));
    assert_eq!(step(&mut r, &mut steps, "typed move before the start", |r| typed(r, &format!("f13-span-move:{f}:48:1200"), "-9")), 0);
    assert!(r.rt.state.status.contains("not before the song's start"), "{}", r.rt.state.status);
    assert_eq!(step(&mut r, &mut steps, "typed move back a beat", |r| typed(r, &format!("f13-span-move:{f}:48:1200"), "-1")), 1);
    assert_eq!(step(&mut r, &mut steps, "Alt+Right moves the end a beat", |r| keyon(r, "f13-span-0", Key::Right, Mods { alt: true, ..Mods::default() })), 1);
    assert_eq!(clips(&r, &keys)[0], (384, 816));
    r.run(Command::Seek(4 * crate::model::TPB));
    assert_eq!(press(&mut r, &mut steps, "f13-split"), 1);
    assert_eq!(clips(&r, &bass), vec![(0, 192), (192, 576)]);
    let total = spans(&r).as_array().unwrap().iter().filter_map(|x| x["end"].as_i64()).max().unwrap().max(768) * 5 / 4;
    let last = spans(&r).as_array().unwrap().len() - 1;
    let from = r.at(&format!("f13-span-{last}"));
    assert_eq!(step(&mut r, &mut steps, "drag the last summary clip two beats right", |r| r.drag((from.0 + 3.0, from.1 + 3.0), (96.0 * 340.0 / total as f32, 0.0))), 1, "a drag is one engine step");
    assert_eq!(clips(&r, &keys).last().copied(), Some((2016, 192)));
    r.settle();
    let last = spans(&r).as_array().unwrap().len() - 1;
    step(&mut r, &mut steps, "press selects the last summary clip", |r| { let at = r.at(&format!("f13-span-{last}")); r.drag(at, (0.0, 0.0)) });
    assert_eq!(spans(&r)[last]["selected"], true, "{}", spans(&r));
    assert_eq!(step(&mut r, &mut steps, "Delete removes its clips", |r| keyon(r, &format!("f13-span-{last}"), Key::Delete, Mods::default())), 1);
    assert_eq!(clips(&r, &keys).len(), 1);
    assert_eq!(step(&mut r, &mut steps, "typed: every clip of the folder a bar later", |r| typed(r, &format!("f13-move:{f}"), "4")), 1);
    assert_eq!(clips(&r, &bass)[0].0, 192);
    let d = r.reconcile();
    assert!(d.is_empty(), "the store follows the folder's edits: {d:#?}");
    // Versions: keep, a typed one, switch (the kept clips return to the UI), the playing one, forget.
    show(&mut r, Some(&keys), "track");
    let ver = |r: &Rig| r.call("track.version_list", json!({"track": keys}));
    assert_eq!(press(&mut r, &mut steps, "t13-ver-keep"), 1);
    assert_eq!(ver(&r)["versions"], json!(["Main"]));
    r.rt.update(|s, _| s.desk.w13.version = rune::TextEdit::new("Empty"));
    step(&mut r, &mut steps, "a typed version name", |r| keyon(r, "t13-ver-name", Key::Enter, Mods::default()));
    assert_eq!((ver(&r)["versions"].clone(), ver(&r)["active"].clone()), (json!(["Empty", "Main"]), json!("Empty")), "the engine lists them by name");
    // The playing version is live: the clip deleted now is gone from Empty, and Main still has it.
    let c = r.call("clip.list", json!({"track": keys}))["clips"][0]["clip"].as_str().unwrap().to_string();
    r.call("clip.delete", json!({"clip": c}));
    let k = ui_id(&keys);
    until(&mut r, "the deleted clip gone from the UI", move |r| !r.rt.state.project.clips.iter().any(|c| c.track == k));
    assert_eq!(press(&mut r, &mut steps, "t13-ver-1"), 1);
    assert_eq!((ver(&r)["active"].clone(), clips(&r, &keys).len()), (json!("Main"), 1), "the kept clip is back in the engine");
    until(&mut r, "the kept clip back in the UI", move |r| r.rt.state.project.clips.iter().filter(|c| c.track == k).count() == 1);
    assert_eq!(press(&mut r, &mut steps, "t13-ver-1"), 0);
    assert!(r.rt.state.status.contains("is the version playing"), "{}", r.rt.state.status);
    assert_eq!(press(&mut r, &mut steps, "t13-ver-rm-0"), 1);
    assert_eq!(ver(&r)["versions"], json!(["Main"]));
    // The MIDI input transform's typed fields.
    for (k, text) in [("channel", "3"), ("key_low", "C2"), ("transpose", "-12"), ("velocity_scale", "80"), ("fixed_velocity", "100")] {
        assert_eq!(step(&mut r, &mut steps, &format!("typed input transform {k}"), |r| typed(r, &format!("t13-it:{keys}:{k}"), text)), 1, "{k}: {}", r.rt.state.status);
    }
    let it = r.call("track.input_transform_get", json!({"track": keys}))["transform"].clone();
    assert_eq!((it["channel"].as_i64(), it["key_low"].as_i64(), it["transpose"].as_i64(), it["velocity_scale"].as_i64(), it["fixed_velocity"].as_i64()), (Some(3), Some(36), Some(-12), Some(80), Some(100)), "{it}");
    // Two sample tracks on one new bus; a take lane on each; the group comp over the range.
    r.rt.update(|s, _| { s.desk.w13.bus_count = rune::TextEdit::new("2"); s.desk.w13.bus_name = rune::TextEdit::new("Kit Bus"); s.desk.w13.track_name = rune::TextEdit::new("Kit"); });
    shown(&mut r, "t13-bus-type-sample");
    r.press("t13-bus-type-sample");
    assert_eq!(press(&mut r, &mut steps, "t13-bus-add"), 1);
    let tl = r.call("track.list", json!({}));
    let kit: Vec<String> = tl["tracks"].as_array().unwrap().iter().filter(|t| t["name"].as_str().is_some_and(|n| n.starts_with("Kit "))).map(id_of).collect();
    assert_eq!(kit.len(), 2, "{tl}");
    assert!(r.call("mixer.get_state", json!({})).to_string().contains("Kit Bus"), "the new bus is a mixer channel");
    for t in &kit {
        reaches_ui(&mut r, t);
        show(&mut r, Some(t), "track");
        r.rt.update(|s, _| s.desk.w13.lane = rune::TextEdit::new("Take A"));
        assert_eq!(press(&mut r, &mut steps, "t13-lane-add"), 1);
    }
    let ids: Vec<u32> = kit.iter().map(|t| ui_id(t)).collect();
    r.rt.update(move |s, _| s.arr.range = Some(crate::arrange_model::Range { start: 0, end: 1920, tracks: ids }));
    r.settle();
    assert_eq!(press(&mut r, &mut steps, "t13-comp-group"), 0, "a lane without takes is refused");
    assert!(r.rt.state.status.contains("has no take on lane 0"), "{}", r.rt.state.status);
    for t in &kit {
        r.call("sample.generate", json!({"track": t, "position": 0, "length": 192, "kind": "tone", "frequency": 220, "amplitude": 0.5}));
    }
    r.settle();
    assert_eq!(press(&mut r, &mut steps, "t13-comp-group"), 1, "one step for the comp on both tracks");
    for t in &kit {
        let comp = r.call("comp.get_state", json!({"track": t}))["composite"].clone();
        assert_eq!((comp["comped"].clone(), comp["segments"][0]["end"].as_i64(), comp["segments"][0]["lane"].as_i64()), (json!(true), Some(192), Some(0)), "{comp}");
    }
    // The Pattern Editor's own tracks.
    show(&mut r, None, "pattern");
    let pat = |r: &Rig| r.call("pattern.get_state", json!({}));
    let n0 = pat(&r)["track_count"].as_i64().unwrap();
    r.rt.update(|s, _| s.desk.w13.pat_name = rune::TextEdit::new("Hat"));
    shown(&mut r, "p13-type-sample");
    r.press("p13-type-sample");
    assert_eq!(press(&mut r, &mut steps, "p13-add-track"), 1);
    let tracks = pat(&r)["tracks"].clone();
    let hat = tracks.as_array().unwrap().iter().find(|t| t["name"] == "Hat").unwrap_or_else(|| panic!("{tracks}")).clone();
    assert_eq!((pat(&r)["track_count"].as_i64(), hat["type"].as_str()), (Some(n0 + 1), Some("sample")));
    // Wave-4 integration, engine 0.4.0-alpha.8846+a483cb4: `track.set_mute` (with `track.get_state`, `track.rename`
    // and `track.set_solo`, the engine says) now reaches a Pattern Editor track, where 0.4.0-alpha.8838 answered
    // "no track"; the mute is one undo step and `pattern.get_state` shows it. W17: since
    // `build/zene-w5` `clip.list` answers its clips too (until `zene-w4`: "no track"), the same ones as
    // `pattern.get_state`. Both answers are kept as evidence.
    let d0 = r.call("control.undo_depth", json!({}))["depth"].as_i64().unwrap();
    let muted = r.c2.call("track.set_mute", json!({"track": hat["track"], "muted": true}), crate::real_w8_rig::T).map_or_else(|e| e.to_string(), |v| format!("answered: {v}"));
    assert!(muted.starts_with("answered: ") && muted.contains("\"muted\":true"), "{muted}");
    assert_eq!(r.call("control.undo_depth", json!({}))["depth"].as_i64().unwrap(), d0 + 1, "muting a Pattern Editor track is one undo step");
    let now = pat(&r)["tracks"].as_array().unwrap().iter().find(|t| t["track"] == hat["track"]).cloned().unwrap_or_default();
    assert_eq!(now["muted"], true, "{now}");
    let clips = r.call("clip.list", json!({"track": hat["track"]}));
    let ids = |v: &Value| v["clips"].as_array().unwrap().iter().map(|c| c["clip"].clone()).collect::<Vec<_>>();
    assert!(!ids(&clips).is_empty() && ids(&clips) == ids(&now), "{clips} against {now}");
    r.settle();
    assert_eq!(press(&mut r, &mut steps, &format!("p13-rm-{}", hat["track"].as_str().unwrap())), 1);
    assert_eq!(pat(&r)["track_count"].as_i64(), Some(n0));
    let d = r.reconcile();
    assert!(d.is_empty(), "{d:#?}");
    r.finish("tracks.mmpz", &json!({"steps": steps, "empty_folder_routing": {"refusal": refusal, "undo_steps": empty_routing, "note": "undo_steps is what this engine did: 0.4.0-alpha.8838 left a step for the refused edit (repro-routing-refusal-step.py), 0.4.0-alpha.8854 leaves none"},
        "pattern_track_addressed_by_track_command": muted, "pattern_track_clips_by_clip_list": clips}));
}

fn select_clip(r: &mut Rig, clip: &str) {
    r.run(Command::SelectClip(ui_id(clip), false));
}

#[test]
fn real_engine_clip_gain_envelope_pre_fades_snap_beat_map_links_and_controller_lanes() {
    let Some(mut r) = Rig::start("real-arr13-clips") else { return };
    let file = r.ev.join("hits.wav");
    wav(&file, 2);
    let drums = id_of(&r.call("track.add", json!({"type": "sample", "name": "Drums"})));
    let a = r.call("clip.import_file", json!({"path": file.display().to_string(), "track": drums, "position": 0}))["clip"].as_str().unwrap().to_string();
    let keys = id_of(&r.call("track.add", json!({"type": "instrument", "name": "Keys", "instrument": "tripleoscillator"})));
    let m1 = r.call("clip.add", json!({"track": keys, "position": 0, "length": 768}))["clip"].as_str().unwrap().to_string();
    let m2 = r.call("clip.add", json!({"track": keys, "position": 768, "length": 768}))["clip"].as_str().unwrap().to_string();
    // The controller lane is on a clip outside the link group: on 0.4.0-alpha.8838 a group whose reference had a
    // lane stayed divergent after every sync (repro-link-sync-controller-divergence.py); the engine lane states
    // that fixed in 1b49b50c51. Not measured again here, so the lane stays outside the group.
    let m3 = r.call("clip.add", json!({"track": keys, "position": 1536, "length": 768}))["clip"].as_str().unwrap().to_string();
    r.call("clip.controllers_set", json!({"clip": m3, "lane": "cc:1", "points": [{"tick": 0, "value": 0}, {"tick": 96, "value": 127}]}));
    r.call("clip.link_create", json!({"clip": m1, "clips": [m2]}));
    reaches_ui(&mut r, &keys);
    let want = [ui_id(&a), ui_id(&m1), ui_id(&m2), ui_id(&m3)];
    until(&mut r, "the fixture's clips in the UI", move |r| want.iter().all(|c| r.rt.state.project.clip(*c).is_some()));
    let mut steps = Vec::new();
    let len = r.call("clip.get_state", json!({"clip": a}))["length"].as_i64().unwrap();
    // The audio clip's gain envelope: typed, at the play head, keys, a drag, a press, Delete, Clear.
    show(&mut r, Some(&drums), "clip");
    select_clip(&mut r, &a);
    let env = |r: &Rig| -> Vec<(i64, f64)> { r.call("clip.gain_envelope_get", json!({"clip": a}))["points"].as_array().unwrap().iter().map(|p| (p["tick"].as_i64().unwrap(), p["gain_db"].as_f64().unwrap())).collect() };
    r.rt.update(|s, _| s.desk.w13.param = rune::TextEdit::new("1 -6"));
    assert_eq!(step(&mut r, &mut steps, "typed envelope point", |r| keyon(r, "c13-env-typed", Key::Enter, Mods::default())), 1);
    assert_eq!(press(&mut r, &mut steps, "c13-env-here"), 1);
    assert_eq!(env(&r), vec![(0, 0.0), (48, -6.0)]);
    assert_eq!(step(&mut r, &mut steps, "Up on a point", |r| keyon(r, "c13-pt-1", Key::Up, Mods::default())), 1);
    step(&mut r, &mut steps, "Shift+Right on a point", |r| keyon(r, "c13-pt-1", Key::Right, Mods { shift: true, ..Mods::default() }));
    assert_eq!(env(&r), vec![(0, 0.0), (96, -5.0)]);
    let from = r.at("c13-pt-0");
    assert_eq!(step(&mut r, &mut steps, "drag a point", |r| r.drag(from, (105.0, 10.0))), 1, "a drag is one engine step");
    assert_eq!(env(&r)[0], ((105.0 * len as f64 / 420.0).round() as i64, -7.0), "clip of {len} ticks");
    let n = env(&r).len();
    step(&mut r, &mut steps, "press the empty editor", |r| { let at = r.at("c13-env"); r.drag((at.0 + 150.0, at.1 + 30.0), (0.0, 0.0)) });
    assert_eq!(env(&r).len(), n + 1, "{:?}", env(&r));
    let shown = r.rt.state.engine.desk().and_then(|d| d.get("clip.fade_curve", &json!({"clip": a, "points": 64})).cloned()).unwrap_or_default();
    assert_eq!(shown["curve"].as_array().map(Vec::len), Some(64), "the engine's gain curve is read for the drawn line");
    step(&mut r, &mut steps, "Delete on a point", |r| keyon(r, "c13-pt-0", Key::Delete, Mods::default()));
    assert_eq!(env(&r).len(), n);
    assert_eq!(press(&mut r, &mut steps, "c13-env-clear"), 1);
    assert!(env(&r).is_empty());
    // Pre-fades, the snap point, the loop source read, the beat map.
    assert_eq!(step(&mut r, &mut steps, "typed pre-fade in", |r| typed(r, &format!("c13-pre-in:{a}"), "1")), 1);
    assert_eq!(r.call("clip.pre_fade", json!({"clip": a}))["fade_in"].as_i64(), Some(48));
    assert_eq!(step(&mut r, &mut steps, "pre-fade above the limit", |r| typed(r, &format!("c13-pre-in:{a}"), "100")), 0);
    assert!(r.rt.state.status.contains("above the maximum 3840"), "{}", r.rt.state.status);
    // Wave-4 integration, engine built from 9366e3f4af: the snap point is one step, is read back (`snap_ticks`), the
    // panel holds the same read, and the value it has is no step (0.4.0-alpha.8838 had no read and made a step).
    assert_eq!(step(&mut r, &mut steps, "typed snap point", |r| typed(r, &format!("c13-snap:{a}"), "0.5")), 1);
    let snap_status = r.rt.state.status.clone();
    assert!(!snap_status.contains("refused") && !snap_status.contains("The engine"), "{snap_status}");
    assert_eq!(r.call("clip.get_state", json!({"clip": a}))["snap_ticks"].as_i64(), Some(24));
    r.settle();
    assert_eq!(r.rt.state.engine.desk().and_then(|d| d.get("clip.get_state", &json!({"clip": a})).cloned()).unwrap_or_default()["snap_ticks"].as_i64(), Some(24), "the panel reads the engine's snap point");
    assert_eq!(step(&mut r, &mut steps, "the same snap point again", |r| typed(r, &format!("c13-snap:{a}"), "0.5")), 0);
    step(&mut r, &mut steps, "snap point outside the clip", |r| typed(r, &format!("c13-snap:{a}"), "9999"));
    let snap_refusal = r.rt.state.status.clone();
    let src = r.rt.state.engine.desk().and_then(|d| d.get("clip.source_get_state", &json!({"clip": a})).cloned()).unwrap_or_default();
    assert!(src["loop_mode"].is_string(), "the loop source is read: {src}");
    let beat_map = press(&mut r, &mut steps, "c13-tempo-map");
    let map = r.call("transport.tempo_map_get", json!({}));
    let map_status = r.rt.state.status.clone();
    assert!(beat_map == 1 && map["active"] == true && map["event_count"].as_i64().is_some_and(|n| n >= 1), "the tempo map follows the audio's hits: {map}");
    // The MIDI clip: its link group, and a controller lane to automation and back.
    show(&mut r, Some(&keys), "clip");
    select_clip(&mut r, &m1);
    let link = |r: &Rig| r.call("clip.link_get_state", json!({"clip": m1}));
    assert_eq!((link(&r)["linked"].clone(), link(&r)["groups"][0]["size"].as_i64()), (json!(true), Some(2)));
    assert_eq!(press(&mut r, &mut steps, "c13-link-sync"), 0, "a sync that writes nothing makes no step");
    assert_eq!(press(&mut r, &mut steps, "c13-link-unique"), 1);
    assert_eq!(link(&r)["linked"], false);
    select_clip(&mut r, &m3);
    assert_eq!(press(&mut r, &mut steps, "c13-to-auto"), 1);
    let auto = r.call("automation.get_state", json!({"track": keys, "automated_only": true}));
    assert_eq!(auto["automated_parameter_count"].as_i64(), Some(1), "{auto}");
    r.rt.update(|s, _| s.desk.w13.lane = rune::TextEdit::new("cc:7"));
    assert_eq!(press(&mut r, &mut steps, "c13-from-auto"), 1);
    let lanes = r.call("clip.controllers_get", json!({"clip": m3}))["lanes"].clone();
    assert!(lanes.as_array().unwrap().iter().any(|l| l["lane"] == "cc:7" && l["points"].as_array().is_some_and(|p| p.len() == 2)), "{lanes}");
    r.rt.update(|s, _| s.desk.w13.lane = rune::TextEdit::new("wheel"));
    assert_eq!(press(&mut r, &mut steps, "c13-from-auto"), 0);
    assert!(r.rt.state.status.contains("'lane' is cc:<0..127>, got 'wheel'"), "{}", r.rt.state.status);
    let d = r.reconcile();
    assert!(d.is_empty(), "{d:#?}");
    r.finish("clips.mmpz", &json!({"steps": steps, "clip_ticks": len, "snap": {"set": snap_status, "outside": snap_refusal, "note": "0.4.0-alpha.8838 had no read of a snap point (repro-snap-point-no-read.py); the engine built from 9366e3f4af answers it as snap_ticks in clip.get_state, which the Clip view shows"},
        "beat_map": {"undo_steps": beat_map, "status": map_status, "tempo_map": map}}));
}

fn make_video(dir: &std::path::Path) -> Option<std::path::PathBuf> {
    let out = dir.join("clip.mp4");
    let ok = std::process::Command::new("ffmpeg").args(["-y", "-loglevel", "error", "-f", "lavfi", "-i", "testsrc=duration=1:size=64x48:rate=25", "-f", "lavfi", "-i", "sine=frequency=440:duration=1", "-shortest", "-pix_fmt", "yuv420p"]).arg(&out)
        .stdin(std::process::Stdio::null()).status().is_ok_and(|s| s.success());
    ok.then_some(out)
}

#[test]
fn real_engine_video_lane_view_preferences_range_clear_and_panic() {
    let Some(mut r) = Rig::start("real-arr13-view") else { return };
    let mut steps = Vec::new();
    // The engine's view preferences: set from the panel, read afresh, never an undo step.
    show(&mut r, None, "view");
    let lanes0 = r.call("arrangement.ruler_lanes", json!({}));
    let nav0 = r.call("arrangement.navigator", json!({}))["visible"].as_bool().unwrap();
    assert_eq!(press(&mut r, &mut steps, "v13-ruler-tempo"), 0);
    assert_eq!(press(&mut r, &mut steps, "v13-navigator"), 0);
    assert_eq!(press(&mut r, &mut steps, "v13-mod-alt-knife"), 0);
    assert_eq!(r.call("arrangement.ruler_lanes", json!({}))["tempo"], json!(lanes0["tempo"] != true));
    assert_eq!((r.call("arrangement.navigator", json!({}))["visible"].clone(), r.call("arrangement.modifier_tools", json!({}))["bindings"]["alt"].clone()), (json!(!nav0), json!("knife")));
    press(&mut r, &mut steps, "v13-mod-alt-none");
    assert!(r.call("arrangement.modifier_tools", json!({}))["bindings"].get("alt").is_none_or(|v| v == ""), "{}", r.call("arrangement.modifier_tools", json!({})));
    // The Range menu's operations over bar 2 of one clip, each measured on the engine: Split, Duplicate,
    // Copy and Paste at the play head, Consolidate. Then the range is cleared here and there.
    let keys = id_of(&r.call("track.add", json!({"type": "instrument", "name": "Keys", "instrument": "tripleoscillator"})));
    r.call("clip.add", json!({"track": keys, "position": 0, "length": 768}));
    reaches_ui(&mut r, &keys);
    let t = ui_id(&keys);
    until(&mut r, "the clip in the UI", move |r| r.rt.state.project.clips.iter().any(|c| c.track == t));
    r.rt.update(move |s, _| s.arr.range = Some(crate::arrange_model::Range { start: 1920, end: 3840, tracks: vec![t] }));
    let mut range_ops = Vec::new();
    for (op, at) in [("split", 0), ("duplicate", 0), ("copy", 0), ("paste", 16), ("consolidate", 0)] {
        r.run(Command::Seek(at * crate::model::TPB));
        let made = step(&mut r, &mut steps, &format!("Range > {op}"), |r| r.run(Command::Arr(ArrCmd::RangeOp(op))));
        range_ops.push(json!({"op": op, "undo_steps": made, "clips": clips(&r, &keys), "status": r.rt.state.status}));
    }
    eprintln!("real-arr13: range operations: {}", serde_json::to_string(&range_ops).unwrap());
    let after = |op: &str| range_ops.iter().find(|x| x["op"] == op).unwrap().clone();
    assert_eq!((after("split")["clips"].clone(), after("split")["undo_steps"].clone()), (json!([[0, 192], [192, 192], [384, 384]]), json!(1)));
    assert_eq!((after("duplicate")["clips"].clone(), after("duplicate")["undo_steps"].clone()), (json!([[0, 192], [192, 192], [384, 192], [384, 384]]), json!(1)), "the bar is repeated after itself");
    assert_eq!((after("copy")["undo_steps"].clone(), after("paste")["undo_steps"].clone()), (json!(0), json!(1)));
    assert!(after("paste")["clips"].as_array().unwrap().contains(&json!([768, 192])), "the copied bar is pasted at the play head: {}", after("paste"));
    assert_eq!(r.call("range.get", json!({}))["active"], true);
    let d = r.reconcile();
    assert!(d.is_empty(), "the store follows the range operations: {d:#?}");
    assert_eq!(press(&mut r, &mut steps, "v13-range-clear"), 0);
    assert_eq!((r.call("range.get", json!({}))["active"].clone(), r.rt.state.arr.range.is_none()), (json!(false), true));
    assert_eq!(press(&mut r, &mut steps, "v13-panic"), 0);
    assert!(r.rt.state.status.contains("MIDI Panic"), "{}", r.rt.state.status);
    // The video lane (needs ffmpeg for a real file; said when it is missing).
    show(&mut r, None, "video");
    let video = match make_video(&r.ev) {
        None => json!("ffmpeg could not make a test video: the video lane was NOT RUN"),
        Some(file) => {
            let vid = |r: &Rig| r.call("video.get_state", json!({}))["clips"].clone();
            let p = file.display().to_string();
            r.rt.update(move |s, _| s.desk.w13.video_path = rune::TextEdit::new(&p));
            assert_eq!(press(&mut r, &mut steps, "v13-add-clip"), 1);
            r.run(Command::Seek(8 * crate::model::TPB));
            assert_eq!(press(&mut r, &mut steps, "v13-add-clip"), 1);
            assert_eq!((vid(&r)[0]["offset"].as_i64(), vid(&r)[1]["offset"].as_i64()), (Some(0), Some(384)), "{}", vid(&r));
            let id = vid(&r)[0]["id"].as_str().unwrap().to_string();
            assert_eq!(step(&mut r, &mut steps, "Right moves the video clip a beat", |r| keyon(r, "v13-clip-0", Key::Right, Mods::default())), 1);
            assert_eq!(step(&mut r, &mut steps, "typed position", |r| typed(r, &format!("v13-offset:{id}"), "2")), 1);
            assert_eq!(step(&mut r, &mut steps, "typed position before the start", |r| typed(r, &format!("v13-offset:{id}"), "-1")), 0);
            assert!(r.rt.state.status.contains("below the minimum 0"), "{}", r.rt.state.status);
            let total = vid(&r).as_array().unwrap().iter().filter_map(|c| c["end"].as_i64()).max().unwrap().max(768) * 5 / 4;
            let from = r.at("v13-clip-0");
            assert_eq!(step(&mut r, &mut steps, "drag the video clip a beat", |r| r.drag(from, (48.0 * 440.0 / total as f32, 0.0))), 1);
            assert_eq!(vid(&r)[0]["offset"].as_i64(), Some(144));
            assert_eq!(step(&mut r, &mut steps, "Delete removes the second clip", |r| keyon(r, "v13-clip-1", Key::Delete, Mods::default())), 1);
            assert_eq!(vid(&r).as_array().map(Vec::len), Some(1));
            assert_eq!(press(&mut r, &mut steps, "v13-attach"), 1);
            assert_eq!((vid(&r).as_array().map(Vec::len), vid(&r)[0]["offset"].as_i64()), (Some(1), Some(384)));
            let state = vid(&r);
            assert_eq!(press(&mut r, &mut steps, "v13-detach"), 1);
            assert_eq!(vid(&r), json!([]));
            state
        }
    };
    r.finish("view.mmpz", &json!({"steps": steps, "range_operations": range_ops, "video_before_detach": video}));
}
