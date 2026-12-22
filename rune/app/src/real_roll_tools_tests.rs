//! W14, the piano roll's tools, the single-note audition and the key markers on the real engine
//! (gated on `ZENE_ENGINE_BIN`; a sandboxed engine on the Dummy audio device: NO SOUND). A second
//! connection makes the fixture (a TripleOscillator track, a two-bar clip, three notes) and reads the
//! engine afresh after each step:
//!
//! - a key held on the roll's keyboard and a pressed note are `note.audition_start` / `_stop`: the
//!   engine holds the key (asked through the second connection too), and nothing is an undo step;
//! - a mute stroke, a slice line, a paint stroke and an erase stroke are each one undo step, and the
//!   UI model equals the engine after each; five undos restore the three notes, five redos the edits;
//! - the tool menu lists the tools the engine's own `window.note_editor_set` schema names;
//! - the key markers build the engine's chords and its scale context on the chosen key.
//!
//! Evidence: `$ZENE_ENGINE_EVIDENCE/real-roll-tools/` (`evidence.json`, `tools.mmpz`).

use rune::{Key, Mods};
use serde_json::{Value, json};

use crate::command::Command;
use crate::key_marks::MarkCmd;
use crate::model::*;
use crate::real_w8_rig::Rig;
use crate::roll_tools::{NoteTool, RollCmd};
use crate::state::*;

fn pt(r: &Rig, t: i64, pitch: u8) -> (f32, f32) {
    let s = &r.rt.state;
    (s.pr_rect[0] + s.pr_tick_to_x(t as f64), s.pr_rect[1] + (PITCH_HI - pitch) as f32 * NOTE_H - s.pr_scroll_y + NOTE_H / 2.0)
}

fn stroke(r: &mut Rig, a: (f32, f32), b: (f32, f32)) {
    r.drag(a, (b.0 - a.0, b.1 - a.1));
}

fn has(r: &Rig, key: &str) -> bool {
    r.rt.elements().iter().any(|e| !e.exiting && e.key.as_deref() == Some(key))
}

/// The engine's notes of the clip: (position, length, key, muted), sorted.
fn engine_notes(r: &Rig, clip: &str) -> Vec<(i64, i64, i64, bool)> {
    let mut v: Vec<_> = r.call("note.list", json!({"clip": clip}))["notes"].as_array().unwrap().iter()
        .map(|n| (n["position"].as_i64().unwrap(), n["length"].as_i64().unwrap(), n["key"].as_i64().unwrap(), n["muted"] == true)).collect();
    v.sort();
    v
}

#[test]
fn real_engine_roll_tools_audition_and_key_markers() {
    let Some(mut r) = Rig::start("real-roll-tools") else { return };
    let keys = r.call("track.add", json!({"type": "instrument", "name": "Keys", "instrument": "tripleoscillator"}))["id"].as_str().unwrap().to_string();
    let clip = r.call("clip.add", json!({"track": keys, "position": 0, "length": 384, "name": "riff"}))["clip"].as_str().unwrap().to_string();
    for (key, pos, vel) in [(60, 0, 100), (64, 48, 80), (67, 96, 60)] {
        r.call("note.add", json!({"clip": clip, "key": key, "position": pos, "length": 48, "velocity": vel}));
    }
    r.settle();
    let ui = |id: &str| crate::zene_view::ui_id(id);
    let mut steps: Vec<Value> = Vec::new();
    let mut extra: Vec<Value> = Vec::new();
    let mut check = |r: &mut Rig, what: &str, d0: i64, made: i64| {
        r.settle();
        let d = r.reconcile();
        let depth = r.depth();
        eprintln!("real-roll-tools: {what}: {} difference(s), depth {d0} -> {depth}, {}", d.len(), r.rt.state.status);
        steps.push(json!({"step": what, "differences": d, "undo_depth": [d0, depth], "status": r.rt.state.status}));
        assert!(d.is_empty(), "{what}: {d:#?}");
        assert_eq!(depth - d0, made, "{what}: engine undo steps");
    };
    r.run(Command::OpenPianoRoll(ui(&clip)));
    r.rt.update(|s, _| {
        s.pr_scroll_y = (PITCH_HI as f32 - 71.0) * NOTE_H;
        s.pr_scroll = 0.0;
    });
    r.settle();

    // ---- The audition: a key held on the keyboard is held by the engine.
    let d0 = r.depth();
    let (kx, ky) = (r.rt.state.pr_rect[0] - KEYS_W / 2.0, pt(&r, 0, 60).1);
    r.rt.pointer_move(kx, ky);
    r.rt.pointer_down(kx, ky);
    r.settle();
    assert!(has(&r, "pr-held-60"), "the keyboard shows the key the engine answered as held: {}", r.rt.state.status);
    // The second connection asks the same engine: its audition on the track still holds C4.
    let other = r.call("note.audition_start", json!({"track": keys, "key": 72, "velocity": 1}));
    assert_eq!(other["held"], json!([60, 72]), "{other}");
    assert_eq!(r.call("note.audition_stop", json!({"track": keys, "key": 72}))["held"], json!([60]));
    r.rt.pointer_up(kx, ky);
    r.settle();
    assert!(!has(&r, "pr-held-60"));
    let after = r.call("note.audition_stop", json!({"track": keys}));
    assert_eq!((&after["released"], &after["held"]), (&json!([]), &json!([])), "the release reached the engine: {after}");
    // A pressed note sounds its own key while held.
    let (nx, ny) = pt(&r, 48 * ENGINE_TICK + 120, 64);
    r.rt.pointer_move(nx, ny);
    r.rt.pointer_down(nx, ny);
    r.settle();
    assert!(has(&r, "pr-held-64"), "{}", r.rt.state.status);
    r.rt.pointer_up(nx, ny);
    r.settle();
    assert_eq!(r.call("note.audition_stop", json!({"track": keys}))["released"], json!([]));
    // Notes > Sound Selected Note: half a second, released by the engine itself.
    r.key(Key::Text("A".into()), Mods { shift: true, ..Mods::default() });
    assert!(r.rt.state.status.contains("E4") && r.rt.state.status.contains("half a second"), "{}", r.rt.state.status);
    check(&mut r, "auditions are not undo steps", d0, 0);
    extra.push(json!({"audition_held_seen_by_second_connection": other}));

    // ---- The tool menu lists the engine's note tools.
    let live = r.rt.state.engine.tools().map(|v| v.choices("window.note_editor_set", "tool")).unwrap_or_default();
    assert_eq!(live, NoteTool::ALL.iter().map(|t| t.id().to_string()).collect::<Vec<_>>(), "the engine's own tool list");
    r.run(Command::W10(crate::w10::W10Cmd::ToolMenu));
    assert!(NoteTool::ALL.iter().all(|t| has(&r, &format!("note-tool-{}", t.id()))));
    // The first section is the arranger's tools, as the Qt menu's: one sets the arranger's tool.
    let at = r.at("tool-knife");
    r.drag(at, (0.0, 0.0));
    assert_eq!(r.rt.state.arr.tool, crate::arrange_cmd::Tool::Knife);
    r.rt.update(|s, _| s.arr.tool = crate::arrange_cmd::Tool::Select);
    r.run(Command::W10(crate::w10::W10Cmd::ToolMenu));
    let at = r.at("note-tool-mute");
    r.drag(at, (0.0, 0.0));
    assert_eq!(r.rt.state.rollx.tool, NoteTool::Mute);

    // ---- Mute: one stroke over C4 and E4 is one note.edit, one undo step.
    let d0 = r.depth();
    let (a, b) = (pt(&r, 200, 60), pt(&r, 700, 64));
    stroke(&mut r, a, b);
    check(&mut r, "a mute stroke over two notes", d0, 1);
    assert_eq!(engine_notes(&r, &clip), [(0, 48, 60, true), (48, 48, 64, true), (96, 48, 67, false)]);
    let d0 = r.depth();
    stroke(&mut r, a, a);
    check(&mut r, "a press on a muted note unmutes it", d0, 1);
    assert_eq!(engine_notes(&r, &clip)[0], (0, 48, 60, false));

    // ---- Slice: a line across C4 at its middle (snap off) is one note.slice.
    r.run(Command::Roll(RollCmd::Tool(NoteTool::Slice)));
    r.rt.update(|s, _| s.snap_on = false);
    let d0 = r.depth();
    let (a, b) = (pt(&r, 240, 62), pt(&r, 240, 59));
    stroke(&mut r, a, b);
    check(&mut r, "a slice line through one note", d0, 1);
    let now = engine_notes(&r, &clip);
    assert_eq!(now.iter().filter(|n| n.2 == 60).map(|n| (n.0, n.1)).collect::<Vec<_>>(), [(0, 24), (24, 24)], "{now:?}");
    let d0 = r.depth();
    let (a, b) = (pt(&r, 2500, 70), pt(&r, 2500, 69));
    stroke(&mut r, a, b);
    check(&mut r, "a slice line through nothing", d0, 0);

    // ---- Paint: four cells on the B4 row are one undo step.
    r.run(Command::Roll(RollCmd::Tool(NoteTool::Paint)));
    r.rt.update(|s, _| s.snap_on = true);
    let g = r.rt.state.grid(false);
    let d0 = r.depth();
    let (a, b) = (pt(&r, 4 * TPB + g / 8, 71), pt(&r, 4 * TPB + 3 * g + g / 8, 71));
    stroke(&mut r, a, b);
    check(&mut r, "a paint stroke over four cells", d0, 1);
    assert_eq!(engine_notes(&r, &clip).iter().filter(|n| n.2 == 71).count(), 4);

    // ---- Delete: a stroke over the four is one undo step.
    r.run(Command::Roll(RollCmd::Tool(NoteTool::Erase)));
    let d0 = r.depth();
    stroke(&mut r, a, b);
    check(&mut r, "an erase stroke over four notes", d0, 1);
    assert_eq!(engine_notes(&r, &clip).iter().filter(|n| n.2 == 71).count(), 0);
    let edited = engine_notes(&r, &clip);
    // Five undos restore the three notes; five redos bring the strokes back.
    let d0 = r.depth();
    for _ in 0..5 {
        r.ctrl('z', false);
    }
    check(&mut r, "five undos", d0, -5);
    assert_eq!(engine_notes(&r, &clip), [(0, 48, 60, false), (48, 48, 64, false), (96, 48, 67, false)]);
    for _ in 0..5 {
        r.ctrl('z', true);
    }
    check(&mut r, "five redos", d0, 0);
    assert_eq!(engine_notes(&r, &clip), edited);

    // ---- The key markers: the engine's chords and its scale context, built on D4.
    r.run(Command::Roll(RollCmd::Marks(MarkCmd::Open(Some((62, [300.0, 300.0]))))));
    let chords = crate::key_marks::chords(&r.rt.state);
    assert!(chords.len() > 50 && chords[0].1 == [0], "the engine's chords: {} of them, first {:?}", chords.len(), chords.first());
    let at = r.at("km-chord-next");
    r.drag(at, (0.0, 0.0));
    let (name, steps_of) = chords[1].clone();
    let at = r.at("km-chord");
    r.drag(at, (0.0, 0.0));
    let want: Vec<u8> = (0u8..=127).filter(|k| steps_of.contains(&((*k as i32 - 62).rem_euclid(12) as u8))).collect();
    assert_eq!(r.rt.state.rollx.marks.keys.iter().copied().collect::<Vec<_>>(), want, "{name} on D4");
    assert!(has(&r, "pr-mark-62"));
    r.call("scale.set", json!({"scale": "Major"}));
    r.settle();
    r.run(Command::Roll(RollCmd::Marks(MarkCmd::Open(Some((62, [300.0, 300.0]))))));
    let at = r.at("km-scale");
    r.drag(at, (0.0, 0.0));
    let want: Vec<u8> = (0u8..=127).filter(|k| [0, 2, 4, 5, 7, 9, 11].contains(&((*k as i32 - 62).rem_euclid(12)))).collect();
    assert_eq!(r.rt.state.rollx.marks.keys.iter().copied().collect::<Vec<_>>(), want, "the engine's Major scale built on D4");
    extra.push(json!({"chords_read": chords.len(), "chord_marked": name, "marked_keys": want.len()}));
    r.run(Command::Roll(RollCmd::Marks(MarkCmd::Clear)));

    // The file saved is the fixture for the reference snapshots: the sliced, part-muted riff in C major.
    let engine = r.call("control.version", json!({}));
    r.finish("tools.mmpz", &json!({"steps": steps, "facts": extra, "engine": engine}));
}
