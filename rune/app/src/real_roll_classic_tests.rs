//! W18: the classic piano roll's tools on the real engine (gated on `ZENE_ENGINE_BIN`; a sandboxed
//! engine on the Dummy audio device: NO SOUND). A second connection makes the fixture and reads the
//! engine afresh after each step: Cut Overlaps, Fill, Min and Max Length as Last and Reverse Notes on
//! all notes and on a selection, a strum, and drawn pitch bends (one note, two notes with one curve, a
//! node erased) are each ONE step of the engine's journal, one Undo restores the notes, and the UI's
//! model equals the engine's after each. It also records the engine's own answers for what Rune does
//! not offer: removing a note inside a `note.edit` and reading an `.xpt` clip.
//!
//! Evidence: `$ZENE_ENGINE_EVIDENCE/real-roll-classic/{evidence.json, classic.mmpz}`.

use rune::{Mods, PhysicalInput};
use serde_json::{Value, json};

use crate::command::Command;
use crate::model::*;
use crate::real_w8_rig::Rig;
use crate::roll_classic::ClassicCmd;
use crate::roll_tools::{NoteTool, RollCmd};
use crate::state::*;

fn pt(r: &Rig, t: i64, pitch: u8) -> (f32, f32) {
    let s = &r.rt.state;
    (s.pr_rect[0] + s.pr_tick_to_x(t as f64), s.pr_rect[1] + (PITCH_HI - pitch) as f32 * s.row_h() - s.pr_scroll_y + s.row_h() / 2.0)
}

/// The engine's notes: (key, position, length), low to high.
fn notes(r: &Rig, clip: &str) -> Vec<(i64, i64, i64)> {
    let n = |x: &Value, k: &str| x[k].as_i64().unwrap();
    let mut v: Vec<_> = r.call("note.list", json!({"clip": clip}))["notes"].as_array().unwrap().iter().map(|x| (n(x, "key"), n(x, "position"), n(x, "length"))).collect();
    v.sort();
    v
}

#[test]
fn real_engine_classic_note_tools_and_drawn_pitch_bend() {
    let Some(mut r) = Rig::start("real-roll-classic") else { return };
    let version = r.call("control.version", json!({}))["version"].clone();
    let keys = r.call("track.add", json!({"type": "instrument", "name": "Keys", "instrument": "tripleoscillator"}))["id"].as_str().unwrap().to_string();
    let clip = r.call("clip.add", json!({"track": keys, "position": 0, "length": 384, "name": "riff"}))["clip"].as_str().unwrap().to_string();
    r.call("note.add_many", json!({"clip": clip, "notes": [
        {"key": 60, "position": 0, "length": 72}, {"key": 64, "position": 0, "length": 72},
        {"key": 67, "position": 0, "length": 72}, {"key": 72, "position": 48, "length": 48}]}));
    r.settle();
    r.run(Command::OpenPianoRoll(crate::zene_view::ui_id(&clip)));
    r.rt.update(|s, _| {
        s.rollx.row_level = -1;
        s.snap = Snap::Sixteenth;
        s.pr_scroll_y = (PITCH_HI as f32 - 78.0) * s.row_h();
        s.pr_scroll = 0.0;
    });
    r.settle();
    let id = |r: &Rig, pitch: u8| r.rt.state.pr_notes().iter().find(|n| n.pitch == pitch).unwrap().id;
    let (c4, e4, c5) = (id(&r, 60), id(&r, 64), id(&r, 72));
    let mut log: Vec<Value> = Vec::new();
    let start = notes(&r, &clip);

    // ---- The length tools and Reverse: one step each, one Undo back.
    let cases: [(ClassicCmd, bool, [(i64, i64, i64); 4]); 7] = [
        (ClassicCmd::CutOverlaps, false, [(60, 0, 48), (64, 0, 48), (67, 0, 48), (72, 48, 48)]),
        (ClassicCmd::CutOverlaps, true, [(60, 0, 48), (64, 0, 72), (67, 0, 72), (72, 48, 48)]),
        (ClassicCmd::Fill, false, [(60, 0, 192), (64, 0, 192), (67, 0, 192), (72, 48, 144)]),
        (ClassicCmd::MinLength, false, [(60, 0, 72), (64, 0, 72), (67, 0, 72), (72, 48, 60)]),
        (ClassicCmd::MaxLength, true, [(60, 0, 60), (64, 0, 72), (67, 0, 72), (72, 48, 48)]),
        (ClassicCmd::MaxLength, false, [(60, 0, 60), (64, 0, 60), (67, 0, 60), (72, 48, 48)]),
        (ClassicCmd::Reverse, false, [(60, 24, 72), (64, 24, 72), (67, 24, 72), (72, 0, 48)]),
    ];
    for (c, one, want) in cases {
        r.rt.update(move |s, _| {
            s.sel_notes = if one { vec![c4] } else { vec![] };
            s.last_note_len = 600;
        });
        let d = r.depth();
        r.run(Command::Roll(RollCmd::Classic(c)));
        let (got, made) = (notes(&r, &clip), r.depth() - d);
        log.push(json!({"tool": format!("{c:?}"), "one selected": one, "notes": got, "steps": made, "status": r.rt.state.status}));
        assert_eq!((got, made), (want.to_vec(), 1), "{c:?}, one selected: {one}");
        assert!(r.reconcile().is_empty(), "{c:?}: {:#?}", r.reconcile());
        r.run(Command::Undo);
        assert_eq!(notes(&r, &clip), start, "one Undo puts {c:?} back");
    }

    // ---- Glue: notes cut in two are whole again, one step.
    r.call("note.slice", json!({"clip": clip, "at": 24}));
    r.settle();
    assert_eq!(notes(&r, &clip).len(), 7);
    r.rt.update(|s, _| s.sel_notes.clear());
    let d = r.depth();
    r.run(Command::Roll(RollCmd::Classic(ClassicCmd::Glue)));
    r.settle();
    assert_eq!((notes(&r, &clip), r.depth() - d), (start.clone(), 1), "{}", r.rt.state.status);
    log.push(json!({"tool": "Glue", "notes": notes(&r, &clip), "steps": 1}));
    assert!(r.reconcile().is_empty());

    // ---- A strum: the chord's top note an eighth later.
    let stroke = |r: &mut Rig, a: (i64, u8), b: (i64, u8), m: Mods| {
        let (a, b) = (pt(r, a.0, a.1), pt(r, b.0, b.1));
        r.rt.physical_input(PhysicalInput::Modifiers(m));
        r.drag(a, (b.0 - a.0 + 0.5, b.1 - a.1));
        r.rt.physical_input(PhysicalInput::Modifiers(Mods::default()));
        r.settle();
    };
    r.rt.update(|s, _| s.sel_notes = s.pr_notes().iter().filter(|n| n.pitch < 70).map(|n| n.id).collect());
    r.run(Command::Roll(RollCmd::Tool(NoteTool::Strum)));
    let d = r.depth();
    stroke(&mut r, (240, 67), (480, 67), Mods::default());
    assert_eq!((notes(&r, &clip), r.depth() - d), (vec![(60, 0, 72), (64, 12, 72), (67, 24, 72), (72, 48, 48)], 1));
    log.push(json!({"tool": "Strum", "notes": notes(&r, &clip), "steps": r.depth() - d}));
    r.run(Command::Undo);
    assert_eq!(notes(&r, &clip), start);

    // ---- The drawn pitch bend, read back through the second connection.
    let curve = |r: &Rig, n: NoteId| -> Vec<(i64, f64)> {
        r.call("note.pitch_curve_get", json!({"clip": clip, "note": format!("note-{n}")}))["points"].as_array().unwrap().iter().map(|p| (p["tick"].as_i64().unwrap(), p["semitones"].as_f64().unwrap())).collect()
    };
    r.rt.update(|s, _| s.sel_notes.clear());
    r.run(Command::Roll(RollCmd::Tool(NoteTool::Bend)));
    let d = r.depth();
    stroke(&mut r, (480, 60), (480, 62), Mods::default());
    assert_eq!((curve(&r, c4), r.depth() - d), (vec![(0, 0.0), (48, 2.0)], 1), "{}", r.rt.state.status);
    stroke(&mut r, (480, 62), (240, 63), Mods::default());
    assert_eq!((curve(&r, c4), r.depth() - d), (vec![(0, 0.0), (24, 3.0)], 2), "the node was carried");
    assert_eq!(r.rt.state.bend_of(c4), Some(vec![(0, 0.0), (240, 3.0)]), "drawn as the engine has it");
    r.run(Command::Undo);
    assert_eq!(curve(&r, c4), [(0, 0.0), (48, 2.0)], "one Undo puts the node back");
    r.run(Command::Redo);
    stroke(&mut r, (240, 63), (240, 63), Mods { alt: true, ..Mods::default() });
    assert_eq!(curve(&r, c4), [], "Alt erases the node, and the first alone at 0 is no curve");
    r.rt.update(move |s, _| s.sel_notes = vec![e4, c5]);
    r.settle();
    let d = r.depth();
    stroke(&mut r, (720, 72), (720, 73), Mods::default());
    assert_eq!((curve(&r, e4), curve(&r, c5), r.depth() - d), (vec![(0, 0.0), (24, 1.0)], vec![(0, 0.0), (24, 1.0)], 1), "two notes, one step");
    log.push(json!({"tool": "Pitch Bend", "curves": [curve(&r, c4), curve(&r, e4), curve(&r, c5)], "steps": r.depth() - d}));
    assert!(r.reconcile().is_empty());

    // ---- What the engine has no command for, in its own words (not offered by Rune).
    let refusal = |cmd: &str, args: Value| match r.c2.call(cmd, args, crate::real_w8_rig::T) {
        Ok(v) => panic!("{cmd} now works ({v}): build the tool that waits for it"),
        Err(e) => json!({"command": cmd, "refusal": e.to_string()}),
    };
    let xpt = r.ev.join("clip.xpt");
    std::fs::write(&xpt, "<?xml version=\"1.0\"?>\n<!DOCTYPE lmms-project>\n<lmms-project version=\"1.0\" type=\"midiclip\" creator=\"LMMS\"><head/><midiclip type=\"1\" pos=\"0\" muted=\"0\" steps=\"16\" name=\"x\"><note key=\"60\" vol=\"100\" pos=\"0\" pan=\"0\" len=\"48\"/></midiclip></lmms-project>\n").unwrap();
    let gaps = [
        refusal("note.edit", json!({"clip": clip, "edits": [{"note": format!("note-{c4}"), "remove": true}]})),
        refusal("clip.import_file", json!({"track": keys, "path": xpt, "position": 0})),
    ];
    let commands: Vec<String> = r.call("control.commands_list", json!({}))["commands"].as_array().unwrap().iter().filter_map(|c| c["id"].as_str().map(String::from)).collect();
    assert!(!commands.iter().any(|c| c.contains("xpt")), "a command that fills a gap: build its tool");
    let ev = json!({"engine": version, "commands": commands.len(), "steps": log, "gaps": gaps});
    eprintln!("real-roll-classic: {version}, {} commands; gaps {gaps:?}", commands.len());
    r.finish("classic.mmpz", &ev);
}
