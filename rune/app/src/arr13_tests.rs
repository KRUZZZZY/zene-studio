//! W13: the Arrangement panel's Folder, Track, Pattern, Clip, Video and View views, headless
//! against the fake engine (which copies the real engine's answers and refusals, measured in the
//! W13 probes). Every edit is made from a control (a press, a key, a typed field, a pointer drag)
//! and the view shows the engine's read after it. The real-engine version is `real_arr13_tests.rs`.

use rune::{Key, Mods};
use serde_json::{Value, json};
use zene_link::fake::project::FProject;

use crate::arr13::Cmd;
use crate::arrange_cmd::ArrCmd;
use crate::arrange_tests::on_engine::Rig;
use crate::command::Command;

/// Bass and Keys (instrument tracks) with clips, a folder track Group, an audio track Drums with
/// one clip.
fn song() -> FProject {
    let names: Vec<String> = ["Bass", "Keys"].iter().map(|s| s.to_string()).collect();
    let mut p = FProject::with_tracks(&names, 120);
    let (bass, keys) = (p.tracks[0].id.clone(), p.tracks[1].id.clone());
    p.edit("track.add", &json!({"type": "folder", "name": "Group"})).unwrap();
    let a = p.edit("track.add", &json!({"type": "sample", "name": "Drums"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
    p.edit("clip.import_file", &json!({"path": "/fake/factory-samples/Kick Loop.wav", "track": a, "position": 0})).unwrap();
    p.edit("clip.add", &json!({"track": bass, "position": 0, "length": 768})).unwrap();
    p.edit("clip.add", &json!({"track": keys, "position": 384, "length": 768})).unwrap();
    p.edit("clip.add", &json!({"track": keys, "position": 1920, "length": 192})).unwrap();
    p.modified = false;
    p
}

fn rig(track: &str, view: &'static str) -> Rig {
    let mut r = Rig::new(song());
    r.settle();
    show(&mut r, track, view);
    r
}

fn show(r: &mut Rig, track: &str, view: &'static str) {
    r.run(Command::SelectTrack(r.track(track).id));
    r.run(Command::Arr(ArrCmd::W13(Cmd::View(view))));
    r.settle();
}

fn press(r: &mut Rig, key: &str) {
    assert!(r.rt.find(key).is_some(), "no control {key}; status {}", r.rt.state.status);
    keyon(r, key, Key::Text(" ".into()), Mods::default());
}

fn keyon(r: &mut Rig, key: &str, k: Key, mods: Mods) {
    assert!(r.rt.find(key).is_some(), "no control {key}; status {}", r.rt.state.status);
    let f = key.to_string();
    r.rt.update(move |_, tx| tx.focus(f, true));
    r.frames(1);
    r.key(k, mods);
    r.settle();
}

fn typed(r: &mut Rig, key: &str, text: &str) {
    press(r, key);
    let t = text.to_string();
    r.rt.update(move |s, _| s.desk.edit = rune::TextEdit::new(&t));
    keyon(r, &format!("edit-{key}"), Key::Enter, Mods::default());
}

fn get(r: &Rig, cmd: &str, args: Value) -> Value {
    r.rt.state.engine.desk().and_then(|d| d.get(cmd, &args).cloned()).unwrap_or_default()
}

fn last(r: &Rig, cmd: &str) -> Value {
    r.fe.requests().into_iter().rfind(|q| q["cmd"] == cmd).map(|q| q["args"].clone()).unwrap_or_default()
}

fn clean(r: &Rig, what: &str) {
    let v = crate::a11y_tests::violations(&r.rt, what);
    assert!(v.is_empty(), "{what}: {v:?}");
}

fn eid(r: &Rig, name: &str) -> String {
    crate::arr13::trk(r.track(name).id)
}

/// The fake's clips of a track as (start, length), in time order.
fn clips(r: &Rig, track: &str) -> Vec<(i64, i64)> {
    let mut v: Vec<(i64, i64)> = r.fe.project().clips.iter().filter(|c| c.track == track).map(|c| (c.start, c.length)).collect();
    v.sort();
    v
}

#[test]
fn the_folder_view_moves_tracks_into_any_folder_and_sets_the_folders_switches() {
    let mut r = rig("Group", "folder");
    let (f, bass, keys) = (eid(&r, "Group"), eid(&r, "Bass"), eid(&r, "Keys"));
    // An empty folder cannot route: the engine's own sentence, and no undo step.
    let d0 = r.fe.undo_depth();
    press(&mut r, "f13-routing");
    assert!(r.rt.state.status.contains("a routing folder needs at least one child to sum"), "{}", r.rt.state.status);
    assert_eq!(r.fe.undo_depth(), d0);
    // Move to folder lists every folder of the song and the track's own is lit.
    for t in ["Bass", "Keys"] {
        show(&mut r, t, "folder");
        assert!(r.rt.find("f13-nofolder").is_some(), "a track that is no folder says so");
        press(&mut r, &format!("f13-to-{f}"));
    }
    assert_eq!((r.fe.project().arr.track(&bass).folder, r.fe.project().arr.track(&keys).folder), (f.clone(), f.clone()));
    assert_eq!(get(&r, "track.get_state", json!({"track": keys}))["folder"], json!(f), "the lit folder is the engine's read");
    assert_eq!(r.fe.undo_depth(), d0 + 2, "one undo step a move");
    // The folder's switches, each the engine's flag after one step.
    show(&mut r, "Group", "folder");
    let st = |r: &Rig| get(r, "track.folder_get_state", json!({"track": f}));
    assert_eq!((st(&r)["child_count"].as_i64(), st(&r)["mode"].as_str().map(String::from)), (Some(2), Some("group".into())));
    press(&mut r, "f13-routing");
    assert_eq!((st(&r)["routing"].clone(), st(&r)["children"][0]["mixer_channel"] == st(&r)["mixer_channel"]), (json!(true), true), "the children play into the folder's channel");
    press(&mut r, "f13-pinned");
    press(&mut r, "f13-collapsed");
    assert_eq!((st(&r)["pinned"].clone(), st(&r)["collapsed"].clone()), (json!(true), json!(true)));
    press(&mut r, "f13-routing");
    assert_eq!(st(&r)["mode"], "group");
    assert_eq!(r.fe.undo_depth(), d0 + 6);
    clean(&r, "folder view");
    // Out again, and the drum rack panel from the folder.
    show(&mut r, "Bass", "folder");
    press(&mut r, "f13-to-none");
    assert_eq!(r.fe.project().arr.track(&bass).folder, "");
    show(&mut r, "Group", "folder");
    press(&mut r, "f13-pads");
    assert_eq!((r.rt.state.dock_tab, r.rt.state.desk.choice("devices-view")), (crate::state::DockTab::Devices, Some("drums")));
}

#[test]
fn a_folders_summary_clips_are_drawn_selected_moved_resized_split_and_deleted() {
    let mut p = song();
    let f = p.tracks[2].id.clone();
    for t in [p.tracks[0].id.clone(), p.tracks[1].id.clone()] {
        p.edit("track.set_folder", &json!({"track": t, "folder": f})).unwrap();
    }
    p.modified = false;
    let mut r = Rig::new(p);
    r.settle();
    show(&mut r, "Group", "folder");
    let (bass, keys) = (eid(&r, "Bass"), eid(&r, "Keys"));
    let spans = |r: &Rig| get(r, "track.folder_spans", json!({"folder": f}))["spans"].clone();
    assert_eq!((spans(&r)[0]["start"].as_i64(), spans(&r)[0]["end"].as_i64(), spans(&r)[0]["clips"].as_i64(), spans(&r)[1]["start"].as_i64()), (Some(0), Some(1152), Some(2), Some(1920)), "touching clips are one summary clip");
    assert!(r.rt.find("f13-span-1").is_some() && r.rt.find("f13-split").is_none(), "two drawn; none selected yet");
    let (d0, ui0) = (r.fe.undo_depth(), r.rt.state.undo.len());
    // Enter selects (the engine's selection: no undo step); the selected one gets its controls.
    keyon(&mut r, "f13-span-0", Key::Enter, Mods::default());
    assert_eq!((spans(&r)[0]["selected"].clone(), r.fe.undo_depth()), (json!(true), d0));
    assert_eq!(r.rt.state.undo.len(), ui0, "a selection is no step in Rune's history either");
    assert!(r.rt.find("f13-split").is_some());
    // Right moves it a beat, Shift+Right a bar: every clip under it, one step each.
    keyon(&mut r, "f13-span-0", Key::Right, Mods::default());
    keyon(&mut r, "f13-span-0", Key::Right, Mods { shift: true, ..Mods::default() });
    assert_eq!((clips(&r, &bass), clips(&r, &keys)[0], r.fe.undo_depth()), (vec![(240, 768)], (624, 768), d0 + 2));
    // Before the song's start: refused in the engine's words, nothing moved.
    typed(&mut r, &format!("f13-span-move:{f}:240:1392"), "-9");
    assert!(r.rt.state.status.contains("not before the song's start"), "{}", r.rt.state.status);
    typed(&mut r, &format!("f13-span-move:{f}:240:1392"), "-5");
    assert_eq!((clips(&r, &bass), r.fe.undo_depth()), (vec![(0, 768)], d0 + 3));
    // Alt+Right moves the end a beat; the typed start edge cuts the clips it crosses.
    keyon(&mut r, "f13-span-0", Key::Right, Mods { alt: true, ..Mods::default() });
    assert_eq!(clips(&r, &keys)[0], (384, 816));
    typed(&mut r, &format!("f13-span-start:{f}:0:1200"), "1");
    assert_eq!(clips(&r, &bass), vec![(48, 720)]);
    typed(&mut r, &format!("f13-span-end:{f}:48:1200"), "100");
    assert!(r.rt.state.status.contains("the summary clip's edge can go from 49 to 1920 here"), "{}", r.rt.state.status);
    // Split at the play head (bar 2), then the drag: 21 points are 48 ticks at this zoom... measured from the strip.
    r.rt.update(|s, _| s.run(Command::Seek(4 * crate::model::TPB)));
    r.settle();
    press(&mut r, "f13-split");
    assert_eq!((clips(&r, &bass), last(&r, "track.folder_span_split")["at"].as_i64()), (vec![(48, 144), (192, 576)], Some(192)));
    let n = r.fe.count("track.folder_span_move");
    let total = spans(&r).as_array().unwrap().iter().filter_map(|x| x["end"].as_i64()).max().unwrap().max(768) * 5 / 4;
    let from = r.at("f13-span-1");
    assert!(r.rt.element_at(from.0, from.1).is_some_and(|p| format!("{p:?}").contains("f13-span-1")), "the strip is inside the panel at this window size");
    r.drag((from.0 + 3.0, from.1 + 3.0), (96.0 * 340.0 / total as f32, 0.0), false);
    r.settle();
    assert_eq!((r.fe.count("track.folder_span_move"), last(&r, "track.folder_span_move")["delta"].as_i64(), clips(&r, &keys)[1]), (n + 1, Some(96), (2016, 192)), "one move at the drag's end, to a sixteenth");
    // A press without travel selects that one; Delete removes its clips.
    r.click("f13-span-1", false);
    r.settle();
    assert_eq!(spans(&r)[1]["selected"], true);
    keyon(&mut r, "f13-span-1", Key::Delete, Mods::default());
    assert_eq!(clips(&r, &keys).len(), 1);
    typed(&mut r, &format!("f13-move:{f}"), "4");
    assert_eq!(clips(&r, &bass)[0].0, 48 + 192);
    clean(&r, "summary clips");
    assert!(r.reconcile().is_empty(), "the store follows the folder's edits: {:?}", r.reconcile());
}

#[test]
fn the_track_view_keeps_versions_types_the_input_transform_adds_a_bus_and_comps_a_group() {
    let mut r = rig("Bass", "track");
    let bass = eid(&r, "Bass");
    let ver = |r: &Rig| get(r, "track.version_list", json!({"track": bass}));
    let d0 = r.fe.undo_depth();
    // Keep as a Version: the Qt default names, then a typed one.
    press(&mut r, "t13-ver-keep");
    assert_eq!((ver(&r)["versions"].clone(), ver(&r)["active"].clone()), (json!(["Main"]), json!("Main")));
    r.rt.update(|s, _| s.run(Command::Arr(ArrCmd::RemoveTrack)));
    r.settle();
    show(&mut r, "Keys", "track");
    let keys = eid(&r, "Keys");
    let ver = |r: &Rig| get(r, "track.version_list", json!({"track": keys}));
    press(&mut r, "t13-ver-keep");
    r.rt.update(|s, _| s.desk.w13.version = rune::TextEdit::new("Sparse"));
    keyon(&mut r, "t13-ver-name", Key::Enter, Mods::default());
    assert_eq!((ver(&r)["versions"].clone(), ver(&r)["active"].clone()), (json!(["Main", "Sparse"]), json!("Sparse")));
    // The playing version is live: a clip deleted now is deleted from Sparse, and Main still has it.
    r.rt.update(|s, _| s.run(Command::SelectClip(s.project.clips.iter().find(|c| c.start == 19200).unwrap().id, false)));
    r.rt.update(|s, _| s.run(Command::DeleteSelection));
    r.settle();
    assert_eq!(clips(&r, &keys).len(), 1);
    show(&mut r, "Keys", "track");
    // Switching puts the kept clips back (the store follows); the playing one says so; Forget.
    press(&mut r, "t13-ver-0");
    assert_eq!((ver(&r)["active"].clone(), clips(&r, &keys).len(), r.rt.state.project.clips.iter().filter(|c| c.track == r.track("Keys").id).count()), (json!("Main"), 2, 2));
    press(&mut r, "t13-ver-0");
    assert!(r.rt.state.status.contains("is the version playing"), "{}", r.rt.state.status);
    press(&mut r, "t13-ver-1");
    assert_eq!((ver(&r)["active"].clone(), clips(&r, &keys).len()), (json!("Sparse"), 1));
    press(&mut r, "t13-ver-rm-0");
    assert_eq!(ver(&r)["versions"], json!(["Sparse"]));
    assert!(r.fe.undo_depth() > d0);
    // Every field of the MIDI input transform is typed; a refusal keeps the engine's words.
    let it = |r: &Rig| get(r, "track.input_transform_get", json!({"track": keys}))["transform"].clone();
    for (k, text) in [("channel", "3"), ("key_low", "C2"), ("key_high", "96"), ("transpose", "-12"), ("velocity_scale", "80"), ("velocity_offset", "5"), ("fixed_velocity", "100")] {
        typed(&mut r, &format!("t13-it:{keys}:{k}"), text);
    }
    assert_eq!((it(&r)["channel"].as_i64(), it(&r)["key_low"].as_i64(), it(&r)["key_high"].as_i64(), it(&r)["transpose"].as_i64(), it(&r)["velocity_scale"].as_i64(), it(&r)["velocity_offset"].as_i64(), it(&r)["fixed_velocity"].as_i64()),
        (Some(3), Some(36), Some(96), Some(-12), Some(80), Some(5), Some(100)));
    typed(&mut r, &format!("t13-it:{keys}:channel"), "x");
    assert!(r.rt.state.status.contains("not a value"), "{}", r.rt.state.status);
    press(&mut r, "t13-it-reset");
    assert_eq!(it(&r)["active"], false);
    // Tracks on a new bus: the count is checked, the engine's types are the chips.
    r.rt.update(|s, _| { s.desk.w13.bus_count = rune::TextEdit::new("two"); });
    press(&mut r, "t13-bus-add");
    assert!(r.rt.state.status.contains("not the number of tracks"), "{}", r.rt.state.status);
    r.rt.update(|s, _| { s.desk.w13.bus_count = rune::TextEdit::new("2"); s.desk.w13.bus_name = rune::TextEdit::new("Kit Bus"); s.desk.w13.track_name = rune::TextEdit::new("Kit"); });
    press(&mut r, "t13-bus-type-sample");
    let d1 = r.fe.undo_depth();
    press(&mut r, "t13-bus-add");
    assert_eq!((last(&r, "track.add_to_new_bus"), r.fe.undo_depth()), (json!({"count": 2, "bus_name": "Kit Bus", "name": "Kit", "type": "sample"}), d1 + 1));
    let (k1, k2) = (r.track("Kit 1"), r.track("Kit 2"));
    assert_eq!(r.fe.project().tracks.iter().find(|t| t.name == "Kit 1").unwrap().channel, r.fe.project().tracks.iter().find(|t| t.name == "Kit 2").unwrap().channel, "both on the one new bus");
    assert!(k1.id != k2.id);
    // Takes: a lane on each kit track, then the group comp over the range on the selected clips' tracks.
    show(&mut r, "Kit 1", "track");
    press(&mut r, "t13-comp-group");
    assert!(r.rt.state.status.contains("Add a take lane first"), "{}", r.rt.state.status);
    for t in ["Kit 1", "Kit 2"] {
        show(&mut r, t, "track");
        r.rt.update(|s, _| s.desk.w13.lane = rune::TextEdit::new("Take A"));
        press(&mut r, "t13-lane-add");
    }
    assert!(r.rt.find("t13-lane-0").is_some(), "the lane is listed");
    press(&mut r, "t13-comp-group");
    assert!(r.rt.state.status.contains("Set a time range first"), "{}", r.rt.state.status);
    let (a, b) = (eid(&r, "Kit 1"), eid(&r, "Kit 2"));
    let ids = vec![r.track("Kit 1").id, r.track("Kit 2").id];
    r.rt.update(move |s, _| s.arr.range = Some(crate::arrange_model::Range { start: 0, end: 1920, tracks: ids }));
    r.run(Command::Desk(crate::desk::DeskCmd::Choose { slot: "t13-lane".into(), value: "0".into() }));
    r.settle();
    let steps = r.fe.undo_depth();
    press(&mut r, "t13-comp-group");
    assert!(r.rt.state.status.contains("has no take on lane 0"), "a lane without takes is refused: {}", r.rt.state.status);
    assert_eq!(r.fe.undo_depth(), steps);
    for t in [&a, &b] {
        r.fe.apply("clip.import_file", json!({"path": "/fake/factory-samples/Kick Loop.wav", "track": t, "position": 0})).unwrap();
    }
    r.settle();
    press(&mut r, "t13-comp-group");
    assert_eq!(r.fe.undo_depth(), steps + 3, "two clips and one step for the comp");
    assert_eq!(last(&r, "comp.select_group"), json!({"tracks": [a, b], "lane": 0, "begin": 0, "end": 192}), "status {}", r.rt.state.status);
    clean(&r, "track view");
}

#[test]
fn the_pattern_view_lists_adds_and_removes_pattern_editor_tracks() {
    let mut r = rig("Bass", "pattern");
    let st = |r: &Rig| get(r, "pattern.get_state", json!({}));
    assert_eq!((st(&r)["pattern_count"].as_i64(), st(&r)["track_count"].as_i64()), (Some(0), Some(0)));
    assert!(r.rt.find("p13-type-sample").is_some() && r.rt.find("p13-type-automation").is_some(), "the engine's own track types");
    let d0 = r.fe.undo_depth();
    // The first track makes the song's first pattern track with it.
    r.rt.update(|s, _| { s.desk.w13.pat_name = rune::TextEdit::new("Kick"); s.desk.w13.pat_instrument = rune::TextEdit::new("nosuch"); });
    press(&mut r, "p13-add-track");
    assert!(r.rt.state.status.contains("'nosuch' is not one here"), "the engine's refusal: {}", r.rt.state.status);
    r.rt.update(|s, _| s.desk.w13.pat_instrument = rune::TextEdit::default());
    press(&mut r, "p13-add-track");
    assert_eq!((st(&r)["pattern_count"].as_i64(), st(&r)["tracks"][0]["name"].as_str().map(String::from), st(&r)["tracks"][0]["clips"][0]["notes"].as_i64(), r.fe.undo_depth()), (Some(1), Some("Kick".into()), Some(0), d0 + 1));
    assert!(r.rt.state.project.tracks.iter().any(|t| t.name == "Pattern 0"), "the song's new pattern track reaches the track list");
    press(&mut r, "p13-type-sample");
    r.rt.update(|s, _| s.desk.w13.pat_name = rune::TextEdit::new("Hat"));
    press(&mut r, "p13-add-track");
    assert_eq!((st(&r)["track_count"].as_i64(), st(&r)["tracks"][1]["type"].as_str().map(String::from), last(&r, "pattern.track_add")), (Some(2), Some("sample".into()), json!({"type": "sample", "name": "Hat"})));
    assert!(!r.rt.state.project.tracks.iter().any(|t| t.name == "Hat"), "a Pattern Editor track is no song track");
    let kick = st(&r)["tracks"][0]["track"].as_str().unwrap().to_string();
    press(&mut r, &format!("p13-rm-{kick}"));
    assert_eq!((st(&r)["track_count"].as_i64(), st(&r)["tracks"][0]["name"].as_str().map(String::from), r.fe.undo_depth()), (Some(1), Some("Hat".into()), d0 + 3));
    clean(&r, "pattern view");
}

/// Select the clip of `track` starting at UI tick `start`, on the Clip view.
fn pick(r: &mut Rig, track: &str, start: i64) -> (String, i64) {
    show(r, track, "clip");
    let c = r.clip_at(track, start);
    r.run(Command::SelectClip(c.id, false));
    r.settle();
    (format!("clip-{}", c.id), c.len / 10)
}

fn env(r: &Rig, clip: &str) -> Vec<(i64, f64)> {
    r.fe.project().w13c.env.get(clip).cloned().unwrap_or_default()
}

#[test]
fn an_audio_clips_gain_envelope_is_drawn_and_edited_by_keys_typing_and_the_pointer() {
    let mut r = rig("Drums", "clip");
    assert!(r.rt.find("c13-none").is_some(), "no clip selected: the view says what it shows");
    let (c, len) = pick(&mut r, "Drums", 0);
    assert!(len >= 192, "the fixture's audio clip is a bar or more: {len}");
    let d0 = r.fe.undo_depth();
    // A typed point; one at the play head; the engine's read is what is drawn.
    r.rt.update(|s, _| s.desk.w13.param = rune::TextEdit::new("1 -6"));
    keyon(&mut r, "c13-env-typed", Key::Enter, Mods::default());
    press(&mut r, "c13-env-here");
    assert_eq!((env(&r, &c), r.fe.undo_depth()), (vec![(0, 0.0), (48, -6.0)], d0 + 2));
    assert_eq!(get(&r, "clip.gain_envelope_get", json!({"clip": c}))["points"][1], json!({"tick": 48, "gain_db": -6.0}));
    r.rt.update(|s, _| s.desk.w13.param = rune::TextEdit::new("soon"));
    keyon(&mut r, "c13-env-typed", Key::Enter, Mods::default());
    assert!(r.rt.state.status.contains("is not a point"), "{}", r.rt.state.status);
    // Keys on a handle: Up 1 dB, Shift+Right a beat; a point never leaves the clip.
    keyon(&mut r, "c13-pt-1", Key::Up, Mods::default());
    keyon(&mut r, "c13-pt-1", Key::Right, Mods { shift: true, ..Mods::default() });
    assert_eq!(env(&r, &c), vec![(0, 0.0), (96, -5.0)]);
    let n = r.fe.count("clip.gain_envelope_set");
    keyon(&mut r, "c13-pt-0", Key::Left, Mods::default());
    assert!(r.rt.state.status.contains("stays inside the clip"), "{}", r.rt.state.status);
    assert_eq!(r.fe.count("clip.gain_envelope_set"), n, "nothing was sent for the refused key");
    // A drag is one command at its end: 105 points right are a quarter of the clip, 10 down are 7 dB.
    let from = r.at("c13-pt-0");
    r.drag(from, (105.0, 10.0), false);
    r.settle();
    assert_eq!((r.fe.count("clip.gain_envelope_set"), env(&r, &c)[0]), (n + 1, (len / 4, -7.0)));
    // A press on the empty editor adds a point there (its middle: half the clip, -18 dB).
    r.click("c13-env", false);
    r.settle();
    assert!(env(&r, &c).contains(&(len / 2, -18.0)), "{:?}", env(&r, &c));
    // The curve the engine computes is read for the line; Delete and Clear.
    assert_eq!(get(&r, "clip.fade_curve", json!({"clip": c, "points": 64}))["curve"].as_array().map(Vec::len), Some(64));
    let had = env(&r, &c).len();
    keyon(&mut r, "c13-pt-0", Key::Delete, Mods::default());
    assert_eq!(env(&r, &c).len(), had - 1);
    press(&mut r, "c13-env-clear");
    assert!(env(&r, &c).is_empty() && r.rt.find("c13-pt-0").is_none());
    press(&mut r, "c13-env-clear");
    assert!(r.rt.state.status.contains("no point"), "{}", r.rt.state.status);
    clean(&r, "gain envelope");
}

#[test]
fn an_audio_clips_pre_fades_snap_point_loop_source_and_beat_map() {
    let mut r = rig("Drums", "clip");
    let (c, _) = pick(&mut r, "Drums", 0);
    let d0 = r.fe.undo_depth();
    typed(&mut r, &format!("c13-pre-in:{c}"), "1");
    typed(&mut r, &format!("c13-pre-out:{c}"), "0.5");
    assert_eq!((r.fe.project().w13c.pre.get(&c).copied(), get(&r, "clip.pre_fade", json!({"clip": c}))["fade_out"].as_i64(), r.fe.undo_depth()), (Some((48, 24)), Some(24), d0 + 2));
    typed(&mut r, &format!("c13-pre-in:{c}"), "100");
    assert!(r.rt.state.status.contains("above the maximum 3840"), "the engine's limit in its words: {}", r.rt.state.status);
    typed(&mut r, &format!("c13-pre-in:{c}"), "1");
    assert_eq!(r.fe.undo_depth(), d0 + 2, "the same length again makes no undo step");
    typed(&mut r, &format!("c13-snap:{c}"), "0.5");
    assert_eq!((last(&r, "clip.set_snap_point"), r.fe.project().w13c.snap.get(&c).copied()), (json!({"clip": c, "ticks": 24}), Some(24)));
    // Wave-4 integration (engine built from 9366e3f4af): the snap point is read back and shown, and the value it
    // has is no undo step.
    r.settle();
    assert_eq!(get(&r, "clip.get_state", json!({"clip": c}))["snap_ticks"].as_i64(), Some(24), "the panel reads the engine's snap point");
    let d1 = r.fe.undo_depth();
    typed(&mut r, &format!("c13-snap:{c}"), "0.5");
    assert_eq!(r.fe.undo_depth(), d1, "the same snap point again makes no undo step");
    typed(&mut r, &format!("c13-snap:{c}"), "9999");
    assert!(r.rt.state.status.contains("must be inside the clip"), "{}", r.rt.state.status);
    typed(&mut r, &format!("c13-snap:{c}"), "soon");
    assert!(r.rt.state.status.contains("not a snap point in beats"), "{}", r.rt.state.status);
    let src = get(&r, "clip.source_get_state", json!({"clip": c}));
    assert_eq!((src["analysed"].clone(), src["source_tempo"]["bpm"].as_f64()), (json!(true), Some(120.0)));
    // Beat mapping: a tempo event a hit; two beats a hit when typed.
    press(&mut r, "c13-tempo-map");
    let events = r.fe.project().arr.tempo.len();
    assert!(events >= 1 && r.fe.project().arr.tempo_active, "the tempo map follows the audio");
    typed(&mut r, &format!("c13-beats:{c}"), "2");
    assert_eq!(last(&r, "transport.tempo_map_from_clip"), json!({"clip": c, "beats": 2}));
    typed(&mut r, &format!("c13-beats:{c}"), "17");
    assert!(r.rt.state.status.contains("above the maximum 16"), "{}", r.rt.state.status);
    clean(&r, "audio clip");
}

#[test]
fn a_midi_clips_link_group_and_its_controller_lanes_to_and_from_automation() {
    let mut p = song();
    let (keys, ids): (String, Vec<String>) = (p.tracks[1].id.clone(), p.clips.iter().filter(|c| c.track == p.tracks[1].id).map(|c| c.id.clone()).collect());
    p.edit("clip.controllers_set", &json!({"clip": ids[0], "lane": "cc:1", "points": [{"tick": 0, "value": 0}, {"tick": 96, "value": 127}]})).unwrap();
    p.edit("clip.link_create", &json!({"clip": ids[0], "clips": [ids[1]]})).unwrap();
    p.modified = false;
    let mut r = Rig::new(p);
    r.settle();
    let (c, _) = pick(&mut r, "Keys", 3840);
    assert_eq!(c, ids[0]);
    // The link group as the engine reads it; a sync that writes nothing makes no step; Make Unique.
    let link = |r: &Rig| get(r, "clip.link_get_state", json!({"clip": c}));
    assert_eq!((link(&r)["linked"].clone(), link(&r)["groups"][0]["size"].as_i64()), (json!(true), Some(2)));
    let d0 = r.fe.undo_depth();
    press(&mut r, "c13-link-sync");
    assert_eq!((r.fe.count("clip.link_sync"), r.fe.undo_depth()), (1, d0));
    press(&mut r, "c13-link-unique");
    assert_eq!((link(&r)["linked"].clone(), r.fe.undo_depth()), (json!(false), d0 + 1));
    assert!(r.rt.find("c13-link-sync").is_none(), "a clip in no group has no group buttons");
    // The lane and the parameter are the engine's lists; the lane becomes the parameter's automation.
    assert!(r.rt.find("c13-lane-cc:1").is_some() && r.rt.find("c13-param-inst/1").is_some());
    press(&mut r, "c13-to-auto");
    assert_eq!(last(&r, "clip.controllers_to_automation"), json!({"clip": c, "lane": "cc:1", "parameter": "inst/0"}));
    let auto = r.fe.project().arr.auto.get(&(keys.clone(), "inst/0".to_string())).map(|l| l.1.len());
    assert_eq!((auto, r.fe.undo_depth()), (Some(2), d0 + 2));
    // And back into a typed lane; a lane the engine does not know is refused in its words.
    r.rt.update(|s, _| s.desk.w13.lane = rune::TextEdit::new("cc:7"));
    press(&mut r, "c13-from-auto");
    let lanes = get(&r, "clip.controllers_get", json!({"clip": c}))["lanes"].clone();
    assert!(lanes.as_array().unwrap().iter().any(|l| l["lane"] == "cc:7"), "{lanes}");
    r.rt.update(|s, _| s.desk.w13.lane = rune::TextEdit::new("wheel"));
    press(&mut r, "c13-from-auto");
    assert!(r.rt.state.status.contains("'lane' is cc:<0..127>, got 'wheel'"), "{}", r.rt.state.status);
    r.rt.update(|s, _| s.desk.w13.lane = rune::TextEdit::new("cc:99"));
    press(&mut r, "c13-param-inst/1");
    press(&mut r, "c13-to-auto");
    assert!(r.rt.state.status.contains("has no lane cc:99 with points"), "{}", r.rt.state.status);
    assert!(r.reconcile().is_empty(), "the automation track the engine made reaches the store: {:?}", r.reconcile());
    clean(&r, "midi clip");
}

#[test]
fn the_view_view_sets_the_engines_ruler_navigator_and_modifier_preferences_clears_the_range_and_panics() {
    let mut r = rig("Bass", "view");
    let d0 = r.fe.undo_depth();
    let ui0 = r.rt.state.undo.len();
    press(&mut r, "v13-ruler-tempo");
    let nav = get(&r, "arrangement.navigator", json!({}))["visible"].as_bool().unwrap();
    press(&mut r, "v13-navigator");
    press(&mut r, "v13-mod-alt-knife");
    assert_eq!(get(&r, "arrangement.ruler_lanes", json!({})), json!({"chords": true, "markers": true, "sections": true, "tempo": false}));
    assert_eq!((get(&r, "arrangement.modifier_tools", json!({}))["bindings"]["alt"].clone(), get(&r, "arrangement.navigator", json!({}))["visible"].clone()), (json!("knife"), json!(!nav)));
    press(&mut r, "v13-mod-alt-none");
    assert_eq!(get(&r, "arrangement.modifier_tools", json!({}))["bindings"].get("alt"), None);
    // The range: none, then the one a Range menu operation set, then cleared here and in the engine.
    press(&mut r, "v13-range-clear");
    assert!(r.rt.state.status.contains("No time range is set"), "{}", r.rt.state.status);
    let bass = r.track("Bass").id;
    r.rt.update(move |s, _| s.arr.range = Some(crate::arrange_model::Range { start: 0, end: 1920, tracks: vec![bass] }));
    r.run(Command::Arr(ArrCmd::RangeOp("copy")));
    r.settle();
    assert_eq!(r.fe.apply("range.get", json!({})).unwrap()["active"], true, "the engine holds the range a range operation set");
    press(&mut r, "v13-range-clear");
    assert_eq!((r.fe.apply("range.get", json!({})).unwrap()["active"].clone(), r.rt.state.arr.range.is_none(), r.fe.count("range.clear")), (json!(false), true, 1));
    // The panic: from the panel and from the Transport menu; nothing in the project changes.
    press(&mut r, "v13-panic");
    r.run(crate::command::action("arr13.panic").unwrap().command.clone());
    r.settle();
    assert_eq!((r.fe.count("transport.panic"), r.fe.undo_depth(), r.fe.project().modified), (2, d0, false), "no preference, range or panic is an edit");
    assert_eq!(r.rt.state.undo.len(), ui0, "and none is a step in Rune's history: {:?}", r.rt.state.status);
    clean(&r, "view view");
}

#[test]
fn the_video_lane_draws_the_engines_clips_and_moves_adds_and_removes_them() {
    let mut r = rig("Bass", "video");
    let file = std::env::temp_dir().join(format!("w13-video-{}.mp4", std::process::id()));
    std::fs::write(&file, b"not a real video: the fake only asks that the file is there").unwrap();
    let path = file.display().to_string();
    let vid = |r: &Rig| get(r, "video.get_state", json!({}))["clips"].clone();
    press(&mut r, "v13-add-clip");
    assert!(r.rt.state.status.contains("Type the video file's path first"), "{}", r.rt.state.status);
    press(&mut r, "v13-detach");
    assert!(r.rt.state.status.contains("no video clip"), "{}", r.rt.state.status);
    let d0 = r.fe.undo_depth();
    let p2 = path.clone();
    r.rt.update(move |s, _| s.desk.w13.video_path = rune::TextEdit::new(&p2));
    press(&mut r, "v13-add-clip");
    r.rt.update(|s, _| s.run(Command::Seek(8 * crate::model::TPB)));
    r.settle();
    press(&mut r, "v13-add-clip");
    assert_eq!((vid(&r)[0]["offset"].as_i64(), vid(&r)[1]["offset"].as_i64(), r.fe.undo_depth()), (Some(0), Some(384), d0 + 2), "at the play head, one step each");
    assert!(r.rt.find("v13-clip-1").is_some(), "both are drawn");
    // Keys move a clip a beat (Shift: a bar); before the song's start is the engine's refusal.
    let id = vid(&r)[0]["id"].as_str().unwrap().to_string();
    keyon(&mut r, "v13-clip-0", Key::Right, Mods::default());
    assert_eq!(vid(&r)[0]["offset"].as_i64(), Some(48));
    keyon(&mut r, "v13-clip-0", Key::Left, Mods { shift: true, ..Mods::default() });
    assert!(r.rt.state.status.contains("cannot start before the song's start"), "{}", r.rt.state.status);
    typed(&mut r, &format!("v13-offset:{id}"), "-1");
    assert!(r.rt.state.status.contains("below the minimum 0"), "the engine's words for a typed one: {}", r.rt.state.status);
    typed(&mut r, &format!("v13-offset:{id}"), "2");
    assert_eq!(vid(&r)[0]["offset"].as_i64(), Some(96));
    // A drag is one move at its end, to a sixteenth.
    let total = vid(&r).as_array().unwrap().iter().filter_map(|c| c["end"].as_i64()).max().unwrap().max(768) * 5 / 4;
    let n = r.fe.count("video.set_offset");
    let from = r.at("v13-clip-0");
    r.drag(from, (48.0 * 440.0 / total as f32, 0.0), false);
    r.settle();
    assert_eq!((r.fe.count("video.set_offset"), vid(&r)[0]["offset"].as_i64()), (n + 1, Some(144)));
    keyon(&mut r, "v13-clip-1", Key::Delete, Mods::default());
    assert_eq!(vid(&r).as_array().map(Vec::len), Some(1));
    press(&mut r, "v13-attach");
    assert_eq!((vid(&r).as_array().map(Vec::len), vid(&r)[0]["offset"].as_i64()), (Some(1), Some(384)), "Attach replaces the track with the one file at the play head");
    press(&mut r, "v13-rm-0");
    assert_eq!(vid(&r), json!([]));
    r.rt.update(|s, _| s.desk.w13.video_path = rune::TextEdit::new("/no/such/file.mp4"));
    press(&mut r, "v13-add-clip");
    assert!(r.rt.state.status.contains("no file '/no/such/file.mp4'"), "{}", r.rt.state.status);
    clean(&r, "video lane");
    let _ = std::fs::remove_file(&file);
}

#[test]
fn every_w13_view_is_in_a_menu_is_chosen_by_keys_and_reads_nothing_while_hidden() {
    let mut r = rig("Bass", "panel");
    let reads = ["track.folder_get_state", "track.version_list", "pattern.get_state", "clip.link_get_state", "video.get_state", "arrangement.ruler_lanes"];
    assert!(reads.iter().all(|c| r.fe.count(c) == 0), "the W2/W8 panel asks for none of the W13 reads");
    assert!(r.rt.find("arr-view-chooser").is_some() && r.rt.find("arr-view-video").is_some(), "the chooser is in the Arrangement panel");
    for (id, view) in [("arr13.folder", "folder"), ("arr13.track", "track"), ("arr13.pattern", "pattern"), ("arr13.clip", "clip"), ("arr13.video", "video"), ("arr13.view", "view")] {
        r.rt.update(|s, _| { s.show_dock = false; });
        r.run(crate::command::action(id).unwrap().command.clone());
        r.settle();
        assert_eq!((r.rt.state.desk.choice(crate::arr13::SLOT), r.rt.state.show_dock, r.rt.state.dock_tab), (Some(view), true, crate::state::DockTab::Arrange), "{id}");
        assert!(r.rt.find(&format!("a13-{view}")).is_some(), "{view} is shown");
        clean(&r, view);
    }
    // Back on the panel the W13 reads stop: the counts stay while frames pass.
    r.run(Command::Arr(ArrCmd::W13(Cmd::View("panel"))));
    r.settle();
    let n: Vec<usize> = reads.iter().map(|c| r.fe.count(c)).collect();
    r.fe.edit_from_outside("Outside");
    r.settle();
    assert_eq!(reads.iter().map(|c| r.fe.count(c)).collect::<Vec<_>>(), n);
    assert!(r.rt.find("a13-view").is_none());
    assert!(crate::arr13::VIEWS.iter().all(|v| crate::command::ACTIONS.iter().any(|a| a.id == format!("arr13.{}", v.0)) || v.0 == "panel"));
}

/// Every W13 view with content in it, at the minimum window (1100x640), every text size, the
/// high-contrast theme: nothing is drawn outside the window (as `fit_tests.rs` checks the tabs).
#[test]
fn every_w13_view_fits_the_minimum_window_at_every_text_size() {
    use crate::prefs_cmd::PrefsCmd;
    const MIN: (f32, f32) = (1100.0, 640.0);
    let mut p = song();
    let (f, drums) = (p.tracks[2].id.clone(), p.tracks[3].id.clone());
    for t in [p.tracks[0].id.clone(), p.tracks[1].id.clone()] {
        p.edit("track.set_folder", &json!({"track": t, "folder": f})).unwrap();
    }
    let audio = p.clips.iter().find(|c| c.track == drums).unwrap().id.clone();
    p.edit("clip.gain_envelope_set", &json!({"clip": audio, "points": [{"tick": 0, "gain_db": -6}, {"tick": 48, "gain_db": 3}]})).unwrap();
    p.edit("pattern.track_add", &json!({"name": "Kick"})).unwrap();
    let file = std::env::temp_dir().join(format!("w13-fit-{}.mp4", std::process::id()));
    std::fs::write(&file, b"fit").unwrap();
    p.edit("video.clip_add", &json!({"path": file.display().to_string(), "offset": 96})).unwrap();
    let mut r = Rig::new(p);
    r.settle();
    r.rt = {
        let app = std::mem::replace(&mut r.rt.state, crate::state::App::new());
        let mut rt = rune::Runtime::new(app, crate::ui::view, MIN, rune::Env { system_dark: true, scale: 1.0 });
        rt.on_key = Some(crate::on_key);
        rt.poll = Some(crate::poll);
        rt
    };
    r.settle();
    let (group, clip) = (r.track("Group").id, r.clip_at("Drums", 0).id);
    for z in crate::prefs::TEXT_SIZES {
        r.run(Command::Prefs(PrefsCmd::Theme(crate::prefs::ThemeChoice::HighContrast)));
        r.run(Command::Prefs(PrefsCmd::TextSize(*z)));
        r.run(Command::Prefs(PrefsCmd::Close));
        r.settle();
        for (v, _) in crate::arr13::VIEWS.iter().filter(|v| v.0 != "panel") {
            r.run(Command::SelectTrack(group));
            r.run(Command::Arr(ArrCmd::W13(Cmd::View(v))));
            if *v == "clip" {
                r.run(Command::SelectClip(clip, false));
            }
            r.settle();
            let (w, h) = (MIN.0 / z + 1.0, MIN.1 / z + 1.0);
            let bad: Vec<String> = r.rt.elements().iter().filter(|e| !e.exiting && e.visible[2] > 0.5 && e.visible[3] > 0.5)
                .filter(|e| { let x = e.visible; x[0] < -1.0 || x[1] < -1.0 || x[0] + x[2] > w || x[1] + x[3] > h })
                .take(6).map(|e| format!("{:?} {:?} {:?}", e.key, e.label, e.visible)).collect();
            assert!(bad.is_empty(), "Arrangement {v} at {}%: drawn outside the window: {bad:#?}", (z * 100.0).round());
        }
    }
    assert!(r.rt.find("c13-pt-1").is_none() && r.rt.find("v13-clip-0").is_none(), "the last view shown is View");
    r.run(Command::Arr(ArrCmd::W13(Cmd::View("folder"))));
    r.settle();
    assert!(r.rt.find("f13-span-0").is_some(), "the views were shown with their content");
    let _ = std::fs::remove_file(&file);
}
