//! W14's forms (`w14_tools.rs`) against the in-process fake engine (`link/src/fake/w14.rs` answers
//! as the real engine did): each run is one engine command with the UI's values in the engine's
//! units, a journalled one is one undo step, reads and refusals are shown in the engine's words, and
//! the UI model equals the engine after every step. The real-engine version is
//! `real_w14_tools_tests.rs`.

use serde_json::{Value, json};
use zene_link::fake::project::FProject;

use crate::arrange_tests::on_engine::Rig;
use crate::command::Command;
use crate::model::*;
use crate::tools_ui::{Panel, TCmd};

/// Keys (instrument) with a two-bar clip "riff": C4, E4, G4 on beats 1-3, an eighth long.
fn open() -> (Rig, ClipId) {
    let mut p = FProject::with_tracks(&[], 120);
    let keys = p.edit("track.add", &json!({"type": "instrument", "name": "Keys"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
    let m = p.edit("clip.add", &json!({"track": keys, "position": 0, "length": 384, "name": "riff"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
    p.edit("note.add_many", &json!({"clip": m, "notes": [{"key": 60, "position": 0, "length": 24, "velocity": 100}, {"key": 64, "position": 48, "length": 24, "velocity": 80}, {"key": 67, "position": 96, "length": 24, "velocity": 60}]})).unwrap();
    p.modified = false;
    let mut r = Rig::new(p);
    r.settle();
    let clip = r.rt.state.project.clips.iter().find(|c| c.is_midi()).unwrap().id;
    r.run(Command::OpenPianoRoll(clip));
    r.settle();
    (r, clip)
}
fn run(r: &mut Rig, cmd: &'static str) {
    r.rt.update(|s, _| s.status.clear());
    r.run(Command::Tools(TCmd::Run(cmd)));
    r.settle();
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
fn answer(r: &Rig, cmd: &str) -> Value {
    r.rt.state.engine.tools().and_then(|v| v.last.get(cmd).cloned()).unwrap_or_else(|| panic!("no answer of {cmd}: {}", r.rt.state.status))
}
fn select(r: &mut Rig, pitch: u8) -> NoteId {
    let id = r.rt.state.pr_notes().iter().find(|n| n.pitch == pitch).map(|n| n.id).unwrap_or_else(|| panic!("no note at {pitch}"));
    r.rt.update(|s, _| {
        s.sel_notes = vec![id];
        s.pr_active = true;
    });
    r.frames(2);
    id
}
/// The engine's notes of the clip: (position, length, key, velocity), sorted.
fn engine(r: &Rig, clip: ClipId) -> Vec<(i64, i64, i64, i64)> {
    let mut v: Vec<_> = r.fe.project().notes.iter().filter(|n| n.clip == format!("clip-{clip}")).map(|n| (n.position, n.length, n.key, n.velocity)).collect();
    v.sort();
    v
}
/// Run `f`; the engine recorded `steps` undo steps and the UI model equals the engine.
fn step(r: &mut Rig, what: &str, steps: usize, f: impl FnOnce(&mut Rig)) {
    let d0 = r.fe.undo_depth();
    f(r);
    r.settle();
    assert_eq!(r.fe.undo_depth(), d0 + steps, "{what}: engine undo steps ({})", r.rt.state.status);
    let d = r.reconcile();
    assert!(d.is_empty(), "{what}: {d:#?}");
}

#[test]
fn one_notes_values_the_clipboard_a_take_and_the_seed_are_each_one_engine_command() {
    let (mut r, clip) = open();
    let cid = format!("clip-{clip}");
    // Without a selected note a one-note form says so and sends nothing.
    run(&mut r, "note.velocity_set");
    assert!(r.rt.state.status.contains("select one note first"), "{}", r.rt.state.status);
    assert_eq!(count(&r, "note.velocity_set"), 0);
    let e4 = select(&mut r, 64);
    // ---- one note's values
    set(&mut r, "note.velocity_set", "velocity", "150");
    step(&mut r, "velocity", 1, |r| run(r, "note.velocity_set"));
    assert_eq!(last(&r, "note.velocity_set"), json!({"clip": cid, "note": format!("note-{e4}"), "velocity": 150}));
    step(&mut r, "length", 1, |r| run(r, "note.resize"));
    assert_eq!(last(&r, "note.resize")["length"], 48, "1/4 is 48 engine ticks");
    r.run(Command::Seek(3 * TPB));
    step(&mut r, "move to the play head", 1, |r| run(r, "note.move"));
    assert_eq!(last(&r, "note.move")["position"], 144);
    assert!(engine(&r, clip).contains(&(144, 48, 64, 150)), "{:?}", engine(&r, clip));
    assert_eq!(r.rt.state.pr_notes().iter().find(|n| n.pitch == 64).map(|n| (n.start, n.len)), Some((1440, 480)), "the roll shows the engine's note");
    step(&mut r, "chance", 1, |r| run(r, "note.probability_set"));
    step(&mut r, "slide", 1, |r| run(r, "note.slide_set"));
    let x = r.fe.project().tools.extras.get(&format!("note-{e4}")).cloned().unwrap_or_default();
    assert_eq!((x.get("probability"), x.get("slide")), (Some(&json!(0.5)), Some(&json!(true))));
    // A value outside the engine's published range is not sent.
    set(&mut r, "note.velocity_set", "velocity", "201");
    let n = count(&r, "note.velocity_set");
    run(&mut r, "note.velocity_set");
    assert!(count(&r, "note.velocity_set") == n && r.rt.state.status.contains("201"), "{}", r.rt.state.status);
    // ---- the engine's note clipboard: copy (no step), paste at the play head, cut
    step(&mut r, "copy", 0, |r| run(r, "note.copy"));
    assert_eq!(last(&r, "note.copy"), json!({"clip": cid, "scope": "selection"}));
    assert_eq!(answer(&r, "note.copy")["copied"], 1);
    r.run(Command::Seek(6 * TPB));
    step(&mut r, "paste", 1, |r| run(r, "note.paste"));
    assert_eq!(last(&r, "note.paste")["position"], 288);
    assert!(engine(&r, clip).contains(&(288, 48, 64, 150)));
    select(&mut r, 67);
    step(&mut r, "cut", 1, |r| run(r, "note.cut"));
    assert!(!engine(&r, clip).iter().any(|n| n.2 == 67) && !r.rt.state.pr_notes().iter().any(|n| n.pitch == 67));
    // ---- a live take: the first note-on is the take's one undo step, the rest write inside it
    r.run(Command::Seek(0));
    step(&mut r, "take: first note on", 1, |r| run(r, "note.record_on"));
    set(&mut r, "note.record_on", "key", "D4");
    step(&mut r, "take: second note on", 0, |r| run(r, "note.record_on"));
    assert_eq!((last(&r, "note.record_on")["key"].as_i64(), last(&r, "note.record_on")["step"].as_i64()), (Some(62), Some(12)));
    step(&mut r, "take: note off", 0, |r| run(r, "note.record_off"));
    assert_eq!(answer(&r, "note.record_off")["closed"], true);
    step(&mut r, "take: end", 0, |r| run(r, "note.record_end"));
    assert_eq!(answer(&r, "note.record_end")["count"], 1, "D4 was still held: {}", answer(&r, "note.record_end"));
    assert!(r.rt.state.pr_notes().iter().any(|n| n.pitch == 62), "the take's notes are in the roll");
    // ---- the project's seed
    step(&mut r, "seed", 1, |r| run(r, "note.random_seed_set"));
    step(&mut r, "the same seed again", 0, |r| run(r, "note.random_seed_set"));
    run(&mut r, "note.random_seed_get");
    assert_eq!(answer(&r, "note.random_seed_get")["seed"], 42);
    assert_eq!(crate::w14_tools::answer("note.random_seed_get", &answer(&r, "note.random_seed_get")).unwrap(), "seed 42 (saved with the project)");
    // The forms are in the Note Tools tab, named, and the panel passes the accessibility check.
    r.rt.update(|s, _| s.show_inspector = true);
    r.run(Command::Tools(TCmd::Open(Some("note.random_seed_get"))));
    r.settle();
    let keys: Vec<String> = r.rt.elements().into_iter().filter_map(|e| e.key).collect();
    for t in crate::w14_tools::W14_TOOLS.iter().filter(|t| ["One note", "Clipboard", "Live take", "Seed"].contains(&t.group)) {
        assert!(keys.contains(&format!("tool-run-{}", t.cmd.replace('.', "-"))), "{} is listed", t.cmd);
    }
    assert!(keys.contains(&"tool-answer-note-random_seed_get".to_string()), "the answer is shown in the form");
    let v = crate::a11y_tests::violations(&r.rt, "note tools with the W14 forms");
    assert!(v.is_empty(), "{v:#?}");
}

#[test]
fn my_scales_the_tuning_table_automation_trims_and_the_midi_ports() {
    let (mut r, _clip) = open();
    let keys = r.track("Keys").id;
    // ---- scales of your own
    let d0 = r.fe.undo_depth();
    run(&mut r, "scale.define");
    assert_eq!(last(&r, "scale.define"), json!({"name": "My scale", "degrees": [0, 3, 5, 7, 10]}));
    assert_eq!(r.fe.project().tools.w14.custom.get("My scale"), Some(&vec![0, 3, 5, 7, 10]));
    assert_eq!(r.fe.undo_depth(), d0 + 1);
    run(&mut r, "scale.custom");
    assert_eq!(crate::w14_tools::answer("scale.custom", &answer(&r, "scale.custom")).unwrap(), "My scale (0 3 5 7 10)");
    set(&mut r, "scale.define", "degrees", "0, x");
    let n = count(&r, "scale.define");
    run(&mut r, "scale.define");
    assert!(count(&r, "scale.define") == n && r.rt.state.status.contains("\"x\" is not a whole number"), "{}", r.rt.state.status);
    set(&mut r, "scale.define", "degrees", "");
    run(&mut r, "scale.define");
    assert_eq!(last(&r, "scale.define"), json!({"name": "My scale"}), "no semitones: the scale is removed");
    assert!(r.fe.project().tools.w14.custom.is_empty());
    run(&mut r, "scale.from_detected_key");
    assert!(r.rt.state.status.contains("no detected key"), "the engine's refusal: {}", r.rt.state.status);
    // ---- the tuning table
    let d0 = r.fe.undo_depth();
    run(&mut r, "mts.set_tuning");
    assert_eq!(last(&r, "mts.set_tuning"), json!({"note": 69, "frequency": 432.0}));
    assert_eq!(r.fe.project().tools.mts.as_ref().map(|f| f[69]), Some(432.0));
    assert_eq!(r.fe.undo_depth(), d0 + 1);
    // ---- a parameter's trim and record flag act on the selected track
    r.rt.update(|s, _| s.sel = crate::state::Selection::None);
    let n = count(&r, "automation.trim_set");
    run(&mut r, "automation.trim_set");
    assert!(count(&r, "automation.trim_set") == n && r.rt.state.status.contains("select a track first"), "{}", r.rt.state.status);
    r.run(Command::SelectTrack(keys));
    let d0 = r.fe.undo_depth();
    run(&mut r, "automation.trim_set");
    assert_eq!(last(&r, "automation.trim_set"), json!({"track": format!("trk-{keys}"), "parameter": "inst/0", "offset": -10.0}));
    assert_eq!(r.fe.undo_depth(), d0 + 1);
    run(&mut r, "automation.trim_get");
    assert_eq!(crate::w14_tools::answer("automation.trim_get", &answer(&r, "automation.trim_get")).unwrap(), "trim of inst/0: -10.0");
    let flag = (format!("trk-{keys}"), "inst/0".to_string());
    // The record flag is the automation clip's: without one the engine refuses, in its words.
    run(&mut r, "automation.record_mode_set");
    assert!(r.rt.state.status.contains("has no automation clip") && r.fe.undo_depth() == d0 + 1, "{}", r.rt.state.status);
    r.run(Command::Arr(crate::arrange_cmd::ArrCmd::Op(crate::arrange_model::ArrOp::LaneAdd { track: keys, param: "inst/0".into() })));
    r.settle();
    r.run(Command::SelectTrack(keys));
    let d0 = r.fe.undo_depth();
    run(&mut r, "automation.record_mode_set");
    assert_eq!((r.fe.project().tools.w14.recording.contains(&flag), r.fe.undo_depth()), (true, d0 + 1), "{}", r.rt.state.status);
    run(&mut r, "automation.record_mode_set");
    assert_eq!(r.fe.undo_depth(), d0 + 1, "the flag it already has is no step: {}", r.rt.state.status);
    set(&mut r, "automation.trim_set", "parameter", "volume");
    run(&mut r, "automation.trim_set");
    assert!(r.rt.state.status.contains("not a parameter id of the form <plugin>/<index>"), "the engine's refusal: {}", r.rt.state.status);
    run(&mut r, "automation.last_touched");
    assert!(r.rt.state.status.contains("no addressable parameter has been touched yet"), "{}", r.rt.state.status);
    // ---- the MIDI ports the engine sees
    run(&mut r, "midi.clients_list");
    assert!(crate::w14_tools::answer("midi.clients_list", &answer(&r, "midi.clients_list")).unwrap().ends_with("no MIDI clients"));
    let two = json!({"client": "ALSA", "clients": [{"name": "Keys 49", "ports": [{"name": "24:0 Keys 49:MIDI 1", "direction": "read", "bound": true}]}, {"name": "Empty", "ports": []}]});
    assert_eq!(crate::w14_tools::answer("midi.clients_list", &two).unwrap(), "ALSA: Keys 49: 24:0 Keys 49:MIDI 1 read, bound; Empty: no ports");
    let d = r.reconcile();
    assert!(d.is_empty(), "{d:#?}");
    // The forms are in the Harmony tab and the Record Options tab.
    for (panel, groups) in [(Panel::Harmony, &["My scales", "Tuning"][..]), (Panel::Capture, &["Automation trim", "MIDI ports"][..])] {
        r.run(Command::Tools(TCmd::Show(panel)));
        r.settle();
        let keys: Vec<String> = r.rt.elements().into_iter().filter_map(|e| e.key).collect();
        for t in crate::w14_tools::W14_TOOLS.iter().filter(|t| groups.contains(&t.group)) {
            assert!(keys.contains(&format!("tool-run-{}", t.cmd.replace('.', "-"))), "{} is listed in {panel:?}", t.cmd);
        }
        let v = crate::a11y_tests::violations(&r.rt, "a panel with the W14 forms");
        assert!(v.is_empty(), "{v:#?}");
    }
}
