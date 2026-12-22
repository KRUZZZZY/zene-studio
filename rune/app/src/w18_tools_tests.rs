//! W18's controls (`w18_tools.rs`) against the in-process fake engine (`link/src/fake/w18.rs`
//! answers as the real engine did): one command and one undo step each, the refusals in the
//! engine's words, and the UI model equal to the engine after every step, also when another client
//! ran the command. The real-engine version is `real_w18_tools_tests.rs`.

use serde_json::{Value, json};
use zene_link::fake::project::FProject;

use crate::arrange_cmd::ArrCmd;
use crate::arrange_model::Range;
use crate::arrange_tests::on_engine::Rig;
use crate::command::Command;
use crate::model::*;
use crate::tools_ui::TCmd;

/// Keys with the clip "riff" (C4 twice, E4), Bass with "low" (E2) and an audio track "Vox" with two
/// clips in bar 1.
fn open() -> (Rig, [ClipId; 2]) {
    let mut p = FProject::with_tracks(&[], 120);
    let add = |p: &mut FProject, cmd: &str, a: Value| p.edit(cmd, &a).unwrap().unwrap()["id"].as_str().unwrap_or("").to_string();
    let keys = add(&mut p, "track.add", json!({"type": "instrument", "name": "Keys"}));
    let bass = add(&mut p, "track.add", json!({"type": "instrument", "name": "Bass"}));
    let riff = add(&mut p, "clip.add", json!({"track": keys, "position": 0, "length": 384, "name": "riff"}));
    let low = add(&mut p, "clip.add", json!({"track": bass, "position": 192, "length": 192, "name": "low"}));
    p.edit("note.add_many", &json!({"clip": riff, "notes": [{"key": 60, "position": 0, "length": 24}, {"key": 64, "position": 48, "length": 24}, {"key": 60, "position": 96, "length": 24}]})).unwrap().unwrap();
    p.edit("note.add_many", &json!({"clip": low, "notes": [{"key": 40, "position": 0, "length": 24}]})).unwrap().unwrap();
    let vox = p.add_track("sample", "Vox");
    p.add_audio_clip(&vox, 0, 48, "/fake/a.wav");
    p.add_audio_clip(&vox, 96, 48, "/fake/b.wav");
    p.modified = false;
    let mut r = Rig::new(p);
    r.settle();
    let (riff, low) = (crate::zene_view::ui_id(&riff), crate::zene_view::ui_id(&low));
    r.run(Command::OpenPianoRoll(riff));
    r.settle();
    (r, [riff, low])
}
fn run(r: &mut Rig, cmd: &'static str) {
    r.rt.update(|s, _| s.status.clear());
    r.run(Command::Tools(TCmd::Run(cmd)));
}
fn set(r: &mut Rig, tool: &'static str, field: &'static str, v: &str) {
    r.run(Command::Tools(TCmd::Set { tool, field, value: v.into() }));
}
fn last(r: &Rig, cmd: &str) -> Value {
    r.fe.requests().into_iter().rfind(|q| q["cmd"] == cmd).map(|q| q["args"].clone()).unwrap_or_else(|| panic!("{cmd} was not sent: {}", r.rt.state.status))
}
fn count(r: &Rig, cmd: &str) -> usize {
    r.fe.requests().iter().filter(|q| q["cmd"] == cmd).count()
}
/// The engine's keys in a clip, by position.
fn keys(r: &Rig, clip: ClipId) -> Vec<i64> {
    let mut v: Vec<_> = r.fe.project().notes.iter().filter(|n| n.clip == format!("clip-{clip}")).map(|n| (n.position, n.key)).collect();
    v.sort();
    v.into_iter().map(|x| x.1).collect()
}
/// Run `f`: the engine made `steps` undo steps and the UI model equals the engine.
fn step(r: &mut Rig, what: &str, steps: usize, f: impl FnOnce(&mut Rig)) {
    let d0 = r.fe.undo_depth();
    f(r);
    r.settle();
    assert_eq!(r.fe.undo_depth(), d0 + steps, "{what}: engine undo steps ({})", r.rt.state.status);
    let d = r.reconcile();
    assert!(d.is_empty(), "{what}: {d:#?}");
}

#[test]
fn a_note_tool_runs_on_every_selected_clip_as_one_step() {
    let (mut r, [riff, low]) = open();
    r.run(Command::Tools(TCmd::Across));
    r.settle();
    assert!(r.rt.find("nt-across").is_some());
    // Only the open clip: nothing is sent, and the status says what to do.
    step(&mut r, "one clip", 0, |r| run(r, "note.transpose"));
    assert!(r.rt.state.status.contains("select the other MIDI clips"), "{}", r.rt.state.status);
    r.run(Command::SelectClip(low, false));
    step(&mut r, "two clips", 1, |r| run(r, "note.transpose"));
    assert_eq!(last(&r, "note.across"), json!({"command": "note.transpose", "args": {"semitones": 12}, "clips": [format!("clip-{riff}"), format!("clip-{low}")]}));
    assert_eq!((keys(&r, riff), keys(&r, low)), (vec![72, 76, 72], vec![52]));
    assert!(r.rt.state.status.contains("note.transpose ran on 2 clips as one step"), "{}", r.rt.state.status);
    r.run(Command::Undo);
    r.settle();
    assert_eq!((keys(&r, riff), keys(&r, low)), (vec![60, 64, 60], vec![40]), "one undo puts both clips back");
    // A tool the engine cannot run across clips is refused, not run on the open clip alone.
    let n = count(&r, "note.invert");
    step(&mut r, "invert", 0, |r| run(r, "note.invert"));
    assert!(count(&r, "note.invert") == n && r.rt.state.status.contains("'command' is one of note.transpose"), "{}", r.rt.state.status);
    // Off again: the open clip only.
    r.run(Command::Tools(TCmd::Across));
    step(&mut r, "off", 1, |r| run(r, "note.transpose"));
    assert_eq!((keys(&r, riff), keys(&r, low)), (vec![72, 76, 72], vec![40]));
}

#[test]
fn notes_move_to_another_track_and_a_clip_splits_by_pitch_as_one_step_each() {
    let (mut r, [riff, low]) = open();
    let n = count(&r, "note.move_to_track");
    step(&mut r, "no track chosen", 0, |r| run(r, "note.move_to_track"));
    assert!(count(&r, "note.move_to_track") == n && r.rt.state.status.contains("choose the track first"), "{}", r.rt.state.status);
    // The choice names the other instrument tracks; the audio track and the clip's own are not in it.
    r.run(Command::Tools(TCmd::Step { tool: "note.move_to_track", field: "track", by: 1 }));
    let bass = r.rt.state.project.tracks.iter().find(|t| t.name == "Bass").unwrap().id;
    let tl = crate::tool_table::tool("note.move_to_track").unwrap();
    assert_eq!(r.rt.state.tool_choices(tl, &tl.fields[0]), vec![format!("Bass (trk-{bass})")]);
    let e4 = r.rt.state.pr_notes().iter().find(|n| n.pitch == 64).unwrap().id;
    r.rt.update(|s, _| s.sel_notes = vec![e4]);
    step(&mut r, "the selected note", 1, |r| run(r, "note.move_to_track"));
    assert_eq!(last(&r, "note.move_to_track"), json!({"clip": format!("clip-{riff}"), "track": format!("trk-{bass}"), "scope": "selection"}));
    assert!(r.rt.state.status.contains("1 notes moved into a new clip"), "{}", r.rt.state.status);
    let on_bass = |r: &Rig| r.rt.state.project.clips.iter().filter(|c| c.track == bass).count();
    assert_eq!((keys(&r, riff), on_bass(&r)), (vec![60, 60], 2), "the new clip is drawn on the other track");
    r.run(Command::Undo);
    r.settle();
    assert_eq!((keys(&r, riff), on_bass(&r)), (vec![60, 64, 60], 1));
    // Split: one track per key.
    let tracks = r.rt.state.project.tracks.len();
    step(&mut r, "split", 1, |r| run(r, "note.split_by_pitch"));
    let names: Vec<String> = r.rt.state.project.tracks.iter().filter(|t| t.name.starts_with("Keys ")).map(|t| t.name.clone()).collect();
    assert_eq!(names, ["Keys C5", "Keys E5"], "{}", r.rt.state.status);
    assert!(r.rt.state.status.contains("Split into 2 tracks"), "{}", r.rt.state.status);
    r.run(Command::Undo);
    r.settle();
    assert_eq!(r.rt.state.project.tracks.len(), tracks);
    // One key: the engine refuses, in its words.
    r.run(Command::OpenPianoRoll(low));
    r.settle();
    step(&mut r, "one key", 0, |r| run(r, "note.split_by_pitch"));
    assert!(r.rt.state.status.contains("the clip holds fewer than two keys"), "{}", r.rt.state.status);
    // Another client's: the new clip, the new tracks and every changed clip are read.
    let (a, b) = (format!("clip-{riff}"), format!("clip-{low}"));
    step(&mut r, "another client's move", 1, |r| { r.fe.apply("note.move_to_track", json!({"clip": a, "track": format!("trk-{bass}"), "scope": "clip"})).unwrap(); });
    step(&mut r, "another client's across", 1, |r| { r.fe.apply("note.across", json!({"command": "note.transpose", "args": {"semitones": 1}, "clips": [b]})).unwrap(); });
    let c = r.rt.state.project.clips.iter().find(|c| c.track == bass && c.id != low).unwrap().id;
    step(&mut r, "another client's split", 1, |r| { r.fe.apply("note.split_by_pitch", json!({"clip": format!("clip-{c}")})).unwrap(); });
    assert_eq!(r.rt.state.project.tracks.len(), tracks + 2);
}

#[test]
fn a_trim_lane_and_write_to_end_are_one_step_each_on_the_selected_track() {
    let (mut r, _) = open();
    let keys = r.rt.state.project.tracks.iter().find(|t| t.name == "Keys").unwrap().id;
    r.run(Command::SelectTrack(keys));
    set(&mut r, "automation.write_to_end", "ticks", "2.1");
    set(&mut r, "automation.write_to_end", "value", "50");
    step(&mut r, "write to end", 1, |r| run(r, "automation.write_to_end"));
    assert_eq!(last(&r, "automation.write_to_end"), json!({"track": format!("trk-{keys}"), "parameter": "inst/0", "ticks": 192, "value": 50.0}));
    let pts = |r: &Rig| r.fe.project().arr.auto[&(format!("trk-{keys}"), "inst/0".to_string())].1.clone();
    assert_eq!(pts(&r), [(0, 33.0), (192, 50.0), (384, 50.0)].into());
    set(&mut r, "automation.write_to_end", "value", "2000");
    step(&mut r, "out of range", 0, |r| run(r, "automation.write_to_end"));
    assert!(r.rt.state.status.contains("outside the range"), "{}", r.rt.state.status);
    set(&mut r, "automation.add_trim", "parameter", "inst/1");
    let tracks = r.fe.project().tracks.len();
    step(&mut r, "trim lane", 1, |r| run(r, "automation.add_trim"));
    assert_eq!(r.fe.project().tracks.len(), tracks + 1, "a lane of its own");
    r.run(Command::Undo);
    r.settle();
    assert_eq!(r.fe.project().arr.auto.get(&(format!("trk-{keys}"), "inst/1".to_string())), None);
}

#[test]
fn consolidate_range_says_what_the_engine_did_and_the_engines_range_can_be_taken() {
    let (mut r, _) = open();
    let id = |r: &Rig, n: &str| r.rt.state.project.tracks.iter().find(|t| t.name == n).unwrap().id;
    let (vox, keys) = (id(&r, "Vox"), id(&r, "Keys"));
    let consolidate = |r: &mut Rig, what: &str, steps: usize, start: i64, end: i64, t: TrackId| {
        r.rt.update(|s, _| s.arr.range = Some(Range { start, end, tracks: vec![t] }));
        step(r, what, steps, |r| r.run(Command::Arr(ArrCmd::RangeOp("consolidate"))));
    };
    consolidate(&mut r, "MIDI only", 0, 0, BAR, keys);
    assert!(r.rt.state.status.contains("nothing to consolidate"), "{}", r.rt.state.status);
    consolidate(&mut r, "across a clip's edge", 0, 0, BAR / 8, vox);
    assert!(r.rt.state.status.contains("crosses the region's edge"), "the engine's words: {}", r.rt.state.status);
    consolidate(&mut r, "two clips", 1, 0, BAR, vox);
    assert!(r.rt.state.status.contains("Consolidated 1 track(s)"), "{}", r.rt.state.status);
    let on: Vec<_> = r.rt.state.project.clips.iter().filter(|c| c.track == vox).map(|c| (c.start, c.len)).collect();
    assert_eq!(on, [(0, BAR)]);
    r.run(Command::Undo);
    r.settle();
    assert_eq!(r.rt.state.project.clips.iter().filter(|c| c.track == vox).count(), 2, "one undo brings both clips back");
    // ---- another client's range, shown in the View view and taken over there
    r.run(Command::Arr(ArrCmd::W13(crate::arr13::Cmd::View("view"))));
    r.settle();
    r.fe.apply("range.set", json!({"start": 96, "end": 288, "tracks": [format!("trk-{keys}")]})).unwrap();
    let until = std::time::Instant::now() + std::time::Duration::from_secs(8);
    while r.rt.find("v13-range-take").is_none() {
        assert!(std::time::Instant::now() < until, "the other client's range is shown: {}", r.rt.state.status);
        r.frames(1);
    }
    let v = crate::a11y_tests::violations(&r.rt, "the View view with the engine's range");
    assert!(v.is_empty(), "{v:#?}");
    r.click("v13-range-take", false);
    r.settle();
    assert_eq!(r.rt.state.arr.range, Some(Range { start: 960, end: 2880, tracks: vec![keys] }));
    assert!(r.rt.find("v13-range-take").is_none(), "it is the one shown now");
}

#[test]
fn lyrics_and_slides_are_drawn_on_the_notes_and_follow_the_engine() {
    let (mut r, [riff, _]) = open();
    let id = |r: &Rig, at: i64| r.rt.state.pr_notes().iter().find(|n| n.start == at * 10).unwrap().id;
    let (a, b, c) = (id(&r, 0), id(&r, 48), id(&r, 96));
    let value = |r: &Rig, n: NoteId| crate::a11y_tests::tree_nodes(&r.rt).iter().find(|x| x["key"] == format!("note-{n}")).and_then(|x| x["value"].as_str().map(String::from)).unwrap();
    assert!(!value(&r, a).contains("lyric") && !value(&r, a).contains("slide"));
    set(&mut r, "note.lyrics", "text", "la-li lu");
    step(&mut r, "lyrics", 1, |r| run(r, "note.lyrics"));
    for (n, l) in [(a, "la-"), (b, "li"), (c, "lu")] {
        assert!(value(&r, n).ends_with(&format!(", lyric {l}")), "{}", value(&r, n));
        assert!(r.rt.elements().iter().any(|e| e.text.as_deref() == Some(l)), "the syllable {l} is drawn");
    }
    // A slide has its band; a second connection's edit is drawn without a request of the UI's own.
    r.fe.apply("note.slide_set", json!({"clip": format!("clip-{riff}"), "note": format!("note-{b}"), "slide": true})).unwrap();
    r.settle();
    assert!(value(&r, b).ends_with(", lyric li, slide") && r.rt.find(&format!("note-slide-{b}")).is_some(), "{}", value(&r, b));
    assert!(r.rt.find(&format!("note-slide-{a}")).is_none());
    r.run(Command::Undo);
    r.settle();
    r.run(Command::Undo);
    r.settle();
    assert!(!value(&r, a).contains("lyric") && r.rt.find(&format!("note-slide-{b}")).is_none(), "undo takes them off again: {} / {}", value(&r, a), r.rt.state.status);
    // Drawing them costs no request: the store's own read of the clip has them.
    let n = count(&r, "note.list");
    for _ in 0..5 {
        r.frames(1);
    }
    assert_eq!(count(&r, "note.list"), n);
}
