//! W18: the classic piano roll's tools (`roll_classic.rs`), headless: vertical zoom and the shortcuts on
//! the demo (every platform), and on the in-process fake engine each length tool, Reverse, a strum and
//! a drawn pitch bend as one engine command and one undo step. The real-engine version is
//! `real_roll_classic_tests.rs`; the rules themselves are unit tests in `roll_classic.rs`.

use rune::{Env, Mods, Runtime, WheelEvent};

use crate::command::Command;
use crate::roll_classic::ClassicCmd;
use crate::roll_tools::{NoteTool, RollCmd};
use crate::state::*;

fn classic(c: ClassicCmd) -> Command {
    Command::Roll(RollCmd::Classic(c))
}

#[test]
fn the_key_rows_zoom_from_a_quarter_to_four_times_and_the_pointer_follows() {
    let mut rt: Runtime<App> = Runtime::new(App::new(), crate::ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
    rt.on_key = Some(crate::on_key);
    rt.update(|s, _| {
        let id = s.project.clips.iter().find(|c| c.is_midi() && c.name == "Keys verse").map(|c| c.id).unwrap();
        s.run(Command::OpenPianoRoll(id));
    });
    for _ in 0..3 {
        rt.frame(1.0 / 60.0);
    }
    let note = rt.state.pr_notes()[0];
    let mid = |s: &App| s.pr_rect[3] / 2.0;
    let pitch = crate::roll::pitch_at(&rt.state, mid(&rt.state));
    let mut seen = Vec::new();
    for _ in 0..9 {
        rt.update(|s, _| s.run(classic(ClassicCmd::Rows(-1))));
    }
    for _ in 0..8 {
        rt.frame(1.0 / 60.0);
        seen.push(rt.state.row_h() / NOTE_H);
        let y = (PITCH_HI - note.pitch) as f32 * rt.state.row_h() - rt.state.pr_scroll_y + rt.state.row_h() / 2.0;
        assert_eq!(crate::roll::pitch_at(&rt.state, y), note.pitch, "the row under the pointer is the note's");
        rt.update(|s, _| s.run(classic(ClassicCmd::Rows(1))));
    }
    assert_eq!(seen, [0.25, 0.5, 1.0, 1.5, 2.0, 2.5, 3.0, 4.0], "the Qt editor's levels");
    assert_eq!(rt.state.row_h(), 4.0 * NOTE_H, "and no further");
    // A note is drawn as tall as its row.
    rt.update(move |s, _| s.pr_set_scroll_y((PITCH_HI - note.pitch) as f32 * s.row_h() - 20.0));
    for _ in 0..60 {
        rt.frame(1.0 / 60.0);
    }
    let (r, _) = rt.presented(&format!("note-{}", note.id)).expect("the note");
    assert_eq!(r[3], 4.0 * NOTE_H - 2.0);
    rt.update(|s, _| s.run(classic(ClassicCmd::Rows(0))));
    assert_eq!(rt.state.row_h(), NOTE_H);
    assert!(rt.state.status.contains("100%"), "{}", rt.state.status);
    // Zooming keeps the middle row; Ctrl+wheel over the keyboard zooms, a plain wheel scrolls.
    rt.update(move |s, _| s.pr_set_scroll_y((PITCH_HI - pitch) as f32 * s.row_h() - mid(s)));
    rt.update(|s, _| s.run(classic(ClassicCmd::Rows(1))));
    assert!((crate::roll::pitch_at(&rt.state, mid(&rt.state)) as i32 - pitch as i32).abs() <= 1);
    rt.frame(1.0 / 60.0);
    let g = rt.state.pr_rect;
    rt.pointer_move(g[0] - 20.0, g[1] + 30.0);
    rt.wheel_event(WheelEvent::new(0.0, 60.0).at(g[0] - 20.0, g[1] + 30.0).mods(Mods { ctrl: true, ..Mods::default() }));
    rt.frame(1.0 / 60.0);
    assert_eq!(rt.state.row_h(), 2.0 * NOTE_H, "from 150% to 200%");
}

#[test]
fn the_note_tools_have_the_qt_editors_shortcuts_and_are_in_the_notes_menu() {
    for (id, c) in [("roll.fill", 'f'), ("roll.cut_overlaps", 'c'), ("roll.reverse", 'r'), ("roll.tool_strum", 'j'), ("roll.tool_bend", 't')] {
        let chord = crate::command::action(id).and_then(|a| a.chord).unwrap_or_else(|| panic!("{id} has a shortcut"));
        assert_eq!(chord, crate::command::Chord { primary: false, shift: true, key: crate::command::ChordKey::Char(c) }, "{id}");
    }
    for t in NoteTool::CLASSIC {
        assert!(!NoteTool::ALL.contains(&t) && NoteTool::of(t.id()).is_none(), "the engine's list does not name {t:?}");
        assert!(crate::command::ACTIONS.iter().any(|a| a.command == Command::Roll(RollCmd::Tool(t)) && a.menu == MenuId::Notes));
    }
}

mod on_engine {
    use rune::{Key, Mods, PhysicalInput};
    use serde_json::{Value, json};
    use zene_link::fake::project::FProject;

    use super::classic;
    use crate::arrange_tests::on_engine::Rig;
    use crate::command::Command;
    use crate::model::*;
    use crate::roll_classic::ClassicCmd;
    use crate::roll_tools::{NoteTool, RollCmd};
    use crate::state::*;

    /// A chord of three at beat 1 (C4 E4 G4, a beat and a half long), then C5 at beat 2, a beat long.
    fn open() -> (Rig, ClipId) {
        let mut p = FProject::with_tracks(&[], 120);
        let keys = p.edit("track.add", &json!({"type": "instrument", "name": "Keys"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
        let m = p.edit("clip.add", &json!({"track": keys, "position": 0, "length": 384, "name": "riff"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
        p.edit("note.add_many", &json!({"clip": m, "notes": [
            {"key": 60, "position": 0, "length": 72}, {"key": 64, "position": 0, "length": 72},
            {"key": 67, "position": 0, "length": 72}, {"key": 72, "position": 48, "length": 48}]})).unwrap();
        p.modified = false;
        let mut r = Rig::new(p);
        r.settle();
        let clip = r.rt.state.project.clips[0].id;
        r.run(Command::OpenPianoRoll(clip));
        r.rt.update(|s, _| {
            // Half-height rows, so all of C4 to E5 is on screen.
            s.rollx.row_level = -1;
            s.snap = Snap::Sixteenth;
            s.pr_scroll_y = (PITCH_HI as f32 - 78.0) * s.row_h();
            s.pr_scroll = 0.0;
        });
        r.settle();
        (r, clip)
    }
    /// The engine's notes: (key, position, length), low to high.
    fn engine(r: &Rig) -> Vec<(i64, i64, i64)> {
        let mut v: Vec<_> = r.fe.project().notes.iter().map(|n| (n.key, n.position, n.length)).collect();
        v.sort();
        v
    }
    fn curve(r: &Rig, note: NoteId) -> Value {
        r.fe.project().tools.pitch_curves.get(&format!("note-{note}")).map_or(json!([]), |p| json!(p.iter().map(|x| (x["tick"].as_i64(), x["semitones"].as_f64())).collect::<Vec<_>>()))
    }
    fn id(r: &Rig, pitch: u8) -> NoteId {
        r.rt.state.pr_notes().iter().find(|n| n.pitch == pitch).unwrap().id
    }
    fn pt(r: &Rig, t: i64, pitch: u8) -> (f32, f32) {
        let s = &r.rt.state;
        (s.pr_rect[0] + s.pr_tick_to_x(t as f64), s.pr_rect[1] + (PITCH_HI - pitch) as f32 * s.row_h() - s.pr_scroll_y + s.row_h() / 2.0)
    }
    fn sent(r: &Rig, cmd: &str) -> Vec<Value> {
        r.fe.requests().into_iter().filter(|q| q["cmd"] == cmd).map(|q| q["args"].clone()).collect()
    }
    fn mods(r: &mut Rig, m: Mods) {
        r.rt.physical_input(PhysicalInput::Modifiers(m));
        r.frames(1);
    }
    fn stroke(r: &mut Rig, a: (f32, f32), b: (f32, f32), m: Mods) {
        r.rt.pointer_move(a.0, a.1);
        mods(r, m);
        r.rt.pointer_down(a.0, a.1);
        for i in 1..=8 {
            let k = i as f32 / 8.0;
            r.rt.pointer_move(a.0 + (b.0 - a.0) * k, a.1 + (b.1 - a.1) * k);
            r.frames(1);
        }
        r.rt.pointer_up(b.0, b.1);
        mods(r, Mods::default());
        r.settle();
    }

    /// A stroke between two (tick, pitch) cells.
    fn draw(r: &mut Rig, a: (i64, u8), b: (i64, u8), m: Mods) {
        let (a, b) = (pt(r, a.0, a.1), pt(r, b.0, b.1));
        stroke(r, a, b, m);
    }

    #[test]
    fn each_length_tool_is_one_note_edit_and_one_undo_step_on_the_selection_or_all_notes() {
        let (mut r, _) = open();
        let start = engine(&r);
        assert_eq!(start, [(60, 0, 72), (64, 0, 72), (67, 0, 72), (72, 48, 48)]);
        let c4 = id(&r, 60);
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
            let (d, n) = (r.fe.undo_depth(), sent(&r, "note.edit").len());
            r.run(classic(c));
            r.settle();
            assert_eq!(engine(&r), want, "{c:?}, one selected: {one}");
            assert_eq!((r.fe.undo_depth(), sent(&r, "note.edit").len()), (d + 1, n + 1), "{c:?}: one command, one step");
            assert!(r.rt.state.status.contains("one undo step"), "{}", r.rt.state.status);
            assert!(r.reconcile().is_empty());
            r.run(Command::Undo);
            r.settle();
            assert_eq!(engine(&r), start, "one Undo puts {c:?} back");
        }
        // Nothing to change: nothing is sent, and it says why. Qt's shortcut is the way in.
        r.rt.update(move |s, _| s.sel_notes = vec![s.pr_notes().iter().find(|n| n.pitch == 72).unwrap().id]);
        let n = r.fe.requests().iter().filter(|q| q["cmd"] == "note.edit").count();
        r.key(Key::Text("C".into()), Mods { shift: true, ..Mods::default() });
        r.settle();
        assert!(r.rt.state.status.starts_with("Cut overlaps: no note reaches"), "{}", r.rt.state.status);
        assert_eq!(sent(&r, "note.edit").len(), n);
        // "As last" is the note last pressed, as in Qt.
        let at = pt(&r, 5, 60);
        r.rt.pointer_move(at.0 + 20.0, at.1);
        r.rt.pointer_down(at.0 + 20.0, at.1);
        r.rt.pointer_up(at.0 + 20.0, at.1);
        r.settle();
        assert_eq!(r.rt.state.last_note_len, 720);
    }

    #[test]
    fn glue_joins_notes_that_meet_on_one_key_as_one_command_and_one_step() {
        let (mut r, _) = open();
        let start = engine(&r);
        // Nothing meets: nothing is sent, and it says why.
        r.rt.update(|s, _| s.sel_notes.clear());
        r.run(classic(ClassicCmd::Glue));
        assert!(r.rt.state.status.starts_with("Glue: no two notes"), "{}", r.rt.state.status);
        assert!(sent(&r, "note.glue").is_empty());
        let clip = sent(&r, "note.list").last().unwrap()["clip"].clone();
        r.fe.apply("note.slice", json!({"clip": clip, "at": 24})).unwrap();
        r.settle();
        let cut = engine(&r);
        assert_eq!(cut.len(), 7, "{cut:?}");
        // One key's two halves selected: the others stay cut. By Qt's shortcut.
        r.rt.update(|s, _| s.sel_notes = s.pr_notes().iter().filter(|n| n.pitch == 60).map(|n| n.id).collect());
        let d = r.fe.undo_depth();
        r.key(Key::Text("G".into()), Mods { shift: true, ..Mods::default() });
        r.settle();
        let glued = engine(&r);
        assert_eq!((glued.len(), glued.contains(&(60, 0, 72)), r.fe.undo_depth()), (6, true, d + 1), "{}", r.rt.state.status);
        // Without a selection, all of them.
        r.rt.update(|s, _| s.sel_notes.clear());
        r.run(classic(ClassicCmd::Glue));
        r.settle();
        assert_eq!(engine(&r), start);
        r.run(Command::Undo);
        r.settle();
        assert_eq!(engine(&r), glued);
        assert!(r.reconcile().is_empty());
    }

    #[test]
    fn a_strum_spreads_each_selected_chord_as_one_step() {
        let (mut r, _) = open();
        r.run(Command::Roll(RollCmd::Tool(NoteTool::Strum)));
        let (g4, k) = (pt(&r, 240, 67), r.rt.state.pr_px_per_tick() as f32);
        // Without a selected chord it says what it needs and changes nothing.
        stroke(&mut r, g4, (g4.0 + 240.0 * k, g4.1), Mods::default());
        assert!(r.rt.state.status.contains("select the chords first"), "{}", r.rt.state.status);
        r.rt.update(|s, _| s.sel_notes = s.pr_notes().iter().filter(|n| n.pitch < 70).map(|n| n.id).collect());
        let d = r.fe.undo_depth();
        // The top note of the chord dragged an eighth: the bottom one stays, the middle goes half way.
        stroke(&mut r, g4, (g4.0 + 240.0 * k + 0.5, g4.1), Mods::default());
        assert_eq!(engine(&r), [(60, 0, 72), (64, 12, 72), (67, 24, 72), (72, 48, 48)]);
        assert_eq!((r.fe.undo_depth(), sent(&r, "note.edit").len()), (d + 1, 1));
        r.run(Command::Undo);
        r.settle();
        assert_eq!(engine(&r)[1], (64, 0, 72));
        // Shift curves the spread: 40 points up is a power of 10^-0.4, so the middle goes further than half.
        r.rt.update(|s, _| s.sel_notes = s.pr_notes().iter().filter(|n| n.pitch < 70).map(|n| n.id).collect());
        stroke(&mut r, g4, (g4.0 + 240.0 * k + 0.5, g4.1 - 40.0), Mods { shift: true, ..Mods::default() });
        assert_eq!(engine(&r)[..3], [(60, 0, 72), (64, 18, 72), (67, 24, 72)], "24 x 0.5^0.398");
    }

    #[test]
    fn a_pitch_bend_is_drawn_on_the_note_one_step_a_stroke() {
        let (mut r, clip) = open();
        r.run(Command::Roll(RollCmd::Tool(NoteTool::Bend)));
        r.settle();
        let (c4, e4, c5) = (id(&r, 60), id(&r, 64), id(&r, 72));
        // A press a beat into C4, carried up two rows: nothing is sent before the release.
        let d = r.fe.undo_depth();
        let (a, b) = (pt(&r, 480, 60), pt(&r, 480, 62));
        r.rt.pointer_move(a.0, a.1);
        r.rt.pointer_down(a.0, a.1);
        r.rt.pointer_move(b.0, b.1);
        r.frames(2);
        assert_eq!((sent(&r, "note.pitch_curve_set").len(), r.rt.state.pr_tag.as_deref()), (0, Some("+2 semitones")));
        r.rt.pointer_up(b.0, b.1);
        r.settle();
        assert_eq!(curve(&r, c4), json!([[0, 0.0], [48, 2.0]]));
        assert_eq!((r.fe.undo_depth(), sent(&r, "note.pitch_curve_set").len()), (d + 1, 1));
        assert_eq!(r.rt.state.bend_of(c4), Some(vec![(0, 0.0), (480, 2.0)]), "read back from the engine");
        // The node is picked up where it lies (off the note's row) and carried on.
        draw(&mut r, (480, 62), (240, 63), Mods::default());
        assert_eq!(curve(&r, c4), json!([[0, 0.0], [24, 3.0]]));
        // The first node moves only up and down.
        draw(&mut r, (0, 60), (480, 59), Mods::default());
        assert_eq!(curve(&r, c4), json!([[0, -1.0], [24, 3.0]]));
        // Alt-drag erases what it crosses but never the first; a cancelled stroke sends nothing.
        let n = sent(&r, "note.pitch_curve_set").len();
        r.rt.pointer_move(a.0, a.1);
        r.rt.pointer_down(a.0, a.1);
        r.rt.pointer_move(b.0, b.1);
        r.key(Key::Escape, Mods::default());
        r.rt.pointer_up(b.0, b.1);
        r.settle();
        assert_eq!(sent(&r, "note.pitch_curve_set").len(), n, "{}", r.rt.state.status);
        draw(&mut r, (0, 60), (480, 60), Mods { alt: true, ..Mods::default() });
        assert_eq!(curve(&r, c4), json!([[0, -1.0]]));
        r.run(Command::Undo);
        r.settle();
        assert_eq!(curve(&r, c4), json!([[0, -1.0], [24, 3.0]]), "one Undo puts the node back");
        // A right-click takes the one node, and deletes no note.
        let q = pt(&r, 240, 63);
        r.rt.pointer_move(q.0, q.1);
        r.rt.secondary_down(q.0, q.1);
        r.rt.secondary_up(q.0, q.1);
        r.settle();
        assert_eq!((curve(&r, c4), r.fe.project().notes.len()), (json!([[0, -1.0]]), 4));
        // Notes with the same curve are bent together in one step; with different ones, only the nearest.
        r.rt.update(move |s, _| s.sel_notes = vec![e4, c5]);
        r.settle();
        let d = r.fe.undo_depth();
        draw(&mut r, (720, 72), (720, 73), Mods::default());
        assert_eq!((curve(&r, e4), curve(&r, c5)), (json!([[0, 0.0], [24, 1.0]]), json!([[0, 0.0], [24, 1.0]])));
        assert_eq!(r.fe.undo_depth(), d + 1);
        r.rt.update(move |s, _| s.sel_notes = vec![c4, c5]);
        r.settle();
        let (a, b) = (pt(&r, 960, 73), pt(&r, 960, 74));
        r.rt.pointer_move(a.0, a.1);
        r.rt.pointer_down(a.0, a.1);
        r.rt.pointer_move(b.0, b.1);
        r.frames(2);
        assert_eq!(r.rt.state.pr_tag.as_deref(), Some("+2 semitones, this note alone: the selected curves differ"));
        r.rt.pointer_up(b.0, b.1);
        r.settle();
        assert_eq!((curve(&r, c4), curve(&r, c5)), (json!([[0, -1.0]]), json!([[0, 0.0], [24, 1.0], [48, 2.0]])));
        // Shift-click opens the note's curve in the lane, the keyboard's way to the same nodes.
        let p = pt(&r, 600, 72);
        stroke(&mut r, p, p, Mods { shift: true, ..Mods::default() });
        assert!(r.rt.elements().iter().any(|e| e.key.as_deref() == Some("ctl-pt-2")), "{}", r.rt.state.status);
        assert!(crate::a11y_tests::violations(&r.rt, "pitch bend").is_empty());
        // A refusal is the engine's own words, and the curve shown is the engine's again.
        r.fe.refuse(Some("note.pitch_curve_set"));
        draw(&mut r, (720, 73), (720, 76), Mods::default());
        assert!(!r.rt.state.status.contains("one undo step"), "{}", r.rt.state.status);
        assert_eq!(r.rt.state.bend_of(c5).map(|p| p.len()), Some(3), "clip {clip}");
        assert_eq!(r.rt.state.bend_of(c5).unwrap()[1], (240, 1.0));
    }
}
