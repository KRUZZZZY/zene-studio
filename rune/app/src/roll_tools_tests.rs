//! W14: the piano roll's tools, the single-note audition and the key markers, headless against the
//! in-process fake engine (`link/src/fake/w14.rs` mirrors what the real engine answered); the tool
//! menu and the markers also on the demo, so they run on every platform. The real-engine version is
//! `real_roll_tools_tests.rs`. Nothing here makes a sound: the fake's audition is a set of numbers.

use rune::{Key, KeyEvent, Mods, Runtime};

use crate::command::Command;
use crate::key_marks::MarkCmd;
use crate::roll_tools::{NoteTool, RollCmd};
use crate::state::*;
use crate::w10::W10Cmd;

fn frames(rt: &mut Runtime<App>, n: usize) {
    for _ in 0..n {
        rt.frame(1.0 / 60.0);
    }
}

fn has(rt: &Runtime<App>, key: &str) -> bool {
    rt.elements().iter().any(|e| !e.exiting && e.key.as_deref() == Some(key))
}

fn click(rt: &mut Runtime<App>, key: &str) {
    let (x, y) = rt.find(key).unwrap_or_else(|| panic!("no element {key}"));
    rt.pointer_move(x, y);
    rt.pointer_down(x, y);
    frames(rt, 1);
    rt.pointer_up(x, y);
    frames(rt, 3);
}

/// The demo with its "Keys verse" clip open in the piano roll.
fn demo_roll() -> Runtime<App> {
    let mut rt = crate::a11y_tests::demo((1366.0, 768.0), 1.0);
    rt.update(|s, _| {
        let id = s.project.clips.iter().find(|c| c.is_midi() && c.name == "Keys verse").map(|c| c.id).unwrap();
        s.run(Command::OpenPianoRoll(id));
    });
    frames(&mut rt, 3);
    rt
}

#[test]
fn the_tool_menu_lists_the_note_editors_tools_and_opens_at_the_pointer_anywhere() {
    let mut rt = demo_roll();
    // The pointer over the piano roll: outside the arranger, where the menu used to open at a fixed place.
    let r = rt.state.pr_rect;
    let (px, py) = (r[0] + 120.0, r[1] + 20.0);
    assert!(py > rt.state.lanes_rect[1] + rt.state.lanes_rect[3], "the point is below the arranger");
    rt.pointer_move(px, py);
    frames(&mut rt, 2);
    rt.update(|s, _| s.run(Command::W10(W10Cmd::ToolMenu)));
    frames(&mut rt, 3);
    let (m, _) = rt.presented("tool-menu").expect("the tool menu");
    assert!((m[0] - px).abs() < 2.0, "at the pointer's x: {m:?} vs {px}");
    // It is kept inside the window: both sections fit above the bottom edge.
    assert!(m[1] <= py + 2.0 && m[1] + m[3] <= 768.0 + 0.5, "inside the window: {m:?}");
    // The Qt menu's second section: the note editor's seven tools, in the engine's order.
    for t in NoteTool::ALL {
        assert!(has(&rt, &format!("note-tool-{}", t.id())), "{} is offered", t.id());
    }
    assert!(has(&rt, "tool-knife"), "the arranger's tools are still the first section");
    assert!(crate::a11y_tests::violations(&rt, "tool menu").is_empty(), "{:#?}", crate::a11y_tests::violations(&rt, "tool menu"));
    click(&mut rt, "note-tool-erase");
    assert_eq!(rt.state.rollx.tool, NoteTool::Erase);
    assert!(!rt.state.w10.tool_menu, "choosing a tool closes the menu");
    assert!(rt.state.status.contains("Delete"), "{}", rt.state.status);
    assert!(crate::roll::side_text(&rt.state).unwrap().contains("tool Delete"));
    // With the pointer in the far corner the menu still opens whole.
    rt.pointer_move(1360.0, 764.0);
    frames(&mut rt, 2);
    rt.update(|s, _| s.run(Command::W10(W10Cmd::ToolMenu)));
    frames(&mut rt, 3);
    let (m, _) = rt.presented("tool-menu").expect("the tool menu");
    assert!(m[0] + m[2] <= 1366.5 && m[1] + m[3] <= 768.5 && m[0] >= 0.0 && m[1] >= 0.0, "inside the window: {m:?}");
    // The checked tool is the one in force.
    let checked: Vec<String> = crate::a11y_tests::tree_nodes(&rt).into_iter()
        .filter(|n| n["key"].as_str().is_some_and(|k| k.starts_with("note-tool-")) && n["states"].as_array().is_some_and(|a| a.iter().any(|x| x == "checked")))
        .filter_map(|n| n["key"].as_str().map(String::from)).collect();
    assert_eq!(checked, vec!["note-tool-erase".to_string()]);
    rt.key(KeyEvent { key: Key::Escape, mods: Mods::default() });
    frames(&mut rt, 2);
    assert!(!rt.state.w10.tool_menu);
}

#[test]
fn every_tool_is_in_the_notes_menu_and_the_qt_keys_that_are_free_choose_them() {
    let mut rt = demo_roll();
    for t in NoteTool::ALL {
        let a = crate::command::ACTIONS.iter().find(|a| a.command == Command::Roll(RollCmd::Tool(t))).unwrap_or_else(|| panic!("no action for {t:?}"));
        assert_eq!(a.menu, MenuId::Notes);
    }
    // D, T, C and E are the Qt toolbar's keys for Delete, Mute, Slice and Select.
    for (k, t) in [("d", NoteTool::Erase), ("t", NoteTool::Mute), ("c", NoteTool::Slice), ("e", NoteTool::Select)] {
        rt.key(KeyEvent { key: Key::Text(k.into()), mods: Mods::default() });
        frames(&mut rt, 2);
        assert_eq!(rt.state.rollx.tool, t, "{k}");
    }
    rt.update(|s, _| s.run(Command::Roll(RollCmd::Tool(NoteTool::Draw))));
    frames(&mut rt, 2);
    assert_eq!(rt.state.rollx.tool, NoteTool::Draw);
    // The demo has no engine: a held key says so instead of pretending to sound.
    rt.update(|s, _| s.run(Command::Roll(RollCmd::Sound)));
    assert!(rt.state.status.contains("needs the engine"), "{}", rt.state.status);
}

#[test]
fn the_keyboards_menu_marks_keys_octaves_and_selects_the_notes_on_a_key() {
    let mut rt = demo_roll();
    let pitch = rt.state.pr_notes()[0].pitch;
    let on_key = rt.state.pr_notes().iter().filter(|n| n.pitch == pitch).count();
    rt.update(move |s, _| s.pr_set_scroll_y((PITCH_HI - pitch) as f32 * NOTE_H - 40.0));
    frames(&mut rt, 3);
    // A right-click on the keyboard opens the menu on that key.
    let (r, sy) = (rt.state.pr_rect, rt.state.pr_scroll_y);
    let (kx, ky) = (r[0] - KEYS_W / 2.0, r[1] + (PITCH_HI - pitch) as f32 * NOTE_H - sy + NOTE_H / 2.0);
    rt.secondary_down(kx, ky);
    rt.secondary_up(kx, ky);
    frames(&mut rt, 3);
    assert_eq!(rt.state.rollx.marks.menu.map(|m| m.0), Some(pitch), "the menu is on the key under the pointer");
    assert!(has(&rt, "key-menu"));
    let v = crate::a11y_tests::violations(&rt, "key menu");
    assert!(v.is_empty(), "{v:#?}");
    click(&mut rt, "km-key");
    assert!(rt.state.rollx.marks.keys.contains(&pitch) && rt.state.rollx.marks.menu.is_none());
    assert!(has(&rt, &format!("pr-mark-{pitch}")), "the marked key is shown on the keyboard");
    // Notes > Key Markers opens it from the keyboard on the lead selected note's key.
    let a = crate::command::action("roll.key_markers").expect("Notes > Key Markers");
    assert_eq!(a.menu, MenuId::Notes);
    let lead = rt.state.pr_notes()[0].id;
    rt.update(move |s, _| {
        s.sel_notes = vec![lead];
        s.run(Command::Roll(RollCmd::Marks(MarkCmd::Open(None))));
    });
    frames(&mut rt, 3);
    assert_eq!(rt.state.rollx.marks.menu.map(|m| m.0), Some(pitch));
    // The same key in every octave: the key is marked, so the octaves leave with it (as the Qt menu).
    click(&mut rt, "km-octaves");
    assert!(rt.state.rollx.marks.keys.is_empty(), "{:?}", rt.state.rollx.marks.keys);
    rt.update(|s, _| s.run(Command::Roll(RollCmd::Marks(MarkCmd::Open(None)))));
    frames(&mut rt, 3);
    click(&mut rt, "km-octaves");
    let marks: Vec<u8> = rt.state.rollx.marks.keys.iter().copied().collect();
    assert!(marks.len() >= 10 && marks.iter().all(|k| k % 12 == pitch % 12), "{marks:?}");
    // Select all notes on the key.
    rt.update(|s, _| {
        s.sel_notes.clear();
        s.run(Command::Roll(RollCmd::Marks(MarkCmd::Open(Some((pitch, [300.0, 300.0]))))));
    });
    frames(&mut rt, 3);
    click(&mut rt, "km-select");
    assert_eq!(rt.state.sel_notes.len(), on_key);
    // The demo has no scale context and no chords: those rows are there, disabled, and say why.
    rt.update(|s, _| s.run(Command::Roll(RollCmd::Marks(MarkCmd::Open(Some((pitch, [1360.0, 760.0])))))));
    frames(&mut rt, 3);
    let (m, _) = rt.presented("key-menu").expect("the key menu");
    assert!(m[0] + m[2] <= 1366.5 && m[1] + m[3] <= 768.5, "kept inside the window: {m:?}");
    assert!(has(&rt, "km-scale") && has(&rt, "km-chord") && !has(&rt, "km-chord-next"));
    // Unmark all, and Escape closes the menu.
    click(&mut rt, "km-clear");
    assert!(rt.state.rollx.marks.keys.is_empty());
    rt.update(|s, _| s.run(Command::Roll(RollCmd::Marks(MarkCmd::Open(None)))));
    frames(&mut rt, 3);
    rt.key(KeyEvent { key: Key::Escape, mods: Mods::default() });
    frames(&mut rt, 3);
    assert!(rt.state.rollx.marks.menu.is_none() && !has(&rt, "key-menu"));
}

#[cfg(unix)]
mod unix {
    use rune::{Key, Mods};
    use serde_json::{Value, json};
    use zene_link::fake::project::FProject;

    use super::{NoteTool, RollCmd, click, has};
    use crate::arrange_tests::unix::Rig;
    use crate::command::Command;
    use crate::key_marks::MarkCmd;
    use crate::model::*;
    use crate::state::*;

    /// One instrument track, Keys, with a two-bar clip "riff": C4, E4 and G4 at beats 1, 2 and 3, each
    /// a beat long.
    fn song() -> FProject {
        let mut p = FProject::with_tracks(&[], 120);
        let keys = p.edit("track.add", &json!({"type": "instrument", "name": "Keys"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
        let m = p.edit("clip.add", &json!({"track": keys, "position": 0, "length": 384, "name": "riff"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
        p.edit("note.add_many", &json!({"clip": m, "notes": [
            {"key": 60, "position": 0, "length": 48, "velocity": 100},
            {"key": 64, "position": 48, "length": 48, "velocity": 80},
            {"key": 67, "position": 96, "length": 48, "velocity": 60}]})).unwrap();
        p.modified = false;
        p
    }

    fn open() -> (Rig, ClipId) {
        let mut r = Rig::new(song());
        r.settle();
        let clip = r.rt.state.project.clips[0].id;
        r.run(Command::OpenPianoRoll(clip));
        r.rt.update(|s, _| {
            s.pr_scroll_y = (PITCH_HI as f32 - 71.0) * NOTE_H;
            s.pr_scroll = 0.0;
        });
        r.settle();
        (r, clip)
    }

    /// The window point of tick `t` (UI ticks from the clip's start) on the row of `pitch`.
    fn pt(r: &Rig, t: i64, pitch: u8) -> (f32, f32) {
        let s = &r.rt.state;
        (s.pr_rect[0] + s.pr_tick_to_x(t as f64), s.pr_rect[1] + (PITCH_HI - pitch) as f32 * NOTE_H - s.pr_scroll_y + NOTE_H / 2.0)
    }
    /// A point on the roll's keyboard at `pitch`.
    fn key_pt(r: &Rig, pitch: u8) -> (f32, f32) {
        (r.rt.state.pr_rect[0] - KEYS_W / 2.0, pt(r, 0, pitch).1)
    }
    fn sent(r: &Rig, cmd: &str) -> Vec<Value> {
        r.fe.requests().into_iter().filter(|q| q["cmd"] == cmd).map(|q| q["args"].clone()).collect()
    }
    /// Note commands that edit (reads, the selection and the audition are not edits).
    fn edits(r: &Rig) -> Vec<String> {
        r.fe.requests().iter().filter_map(|q| q["cmd"].as_str().map(String::from)).filter(|c| c.starts_with("note.") && !matches!(c.as_str(), "note.list" | "note.select" | "note.audition_start" | "note.audition_stop")).collect()
    }
    fn held(r: &Rig) -> Vec<i64> {
        r.fe.project().tools.w14.held.values().flat_map(|s| s.iter().copied()).collect()
    }
    fn tool(r: &mut Rig, t: NoteTool) {
        r.run(Command::Roll(RollCmd::Tool(t)));
        r.settle();
    }
    /// A stroke from `a` to `b` in eight frames; `during` runs with the button still down.
    fn stroke(r: &mut Rig, a: (f32, f32), b: (f32, f32), during: impl FnOnce(&mut Rig)) {
        r.rt.pointer_move(a.0, a.1);
        r.rt.pointer_down(a.0, a.1);
        for i in 1..=8 {
            let k = i as f32 / 8.0;
            r.rt.pointer_move(a.0 + (b.0 - a.0) * k, a.1 + (b.1 - a.1) * k);
            r.frames(1);
        }
        during(r);
        r.rt.pointer_up(b.0, b.1);
        r.settle();
    }
    fn check(r: &mut Rig, what: &str) {
        r.settle();
        let d = r.reconcile();
        assert!(d.is_empty(), "{what}: {d:#?}");
    }

    #[test]
    fn a_key_or_a_note_held_sounds_through_the_engines_audition_and_is_never_an_undo_step() {
        let (mut r, _clip) = open();
        let track = format!("trk-{}", r.track("Keys").id);
        let (d0, seq0) = (r.fe.undo_depth(), r.fe.requests().len());
        // Hold C4 on the keyboard: one note.audition_start with the key and a velocity; the engine holds it.
        let (kx, ky) = key_pt(&r, 60);
        r.rt.pointer_move(kx, ky);
        r.rt.pointer_down(kx, ky);
        r.settle();
        let starts = sent(&r, "note.audition_start");
        assert_eq!(starts.len(), 1, "{starts:?}");
        assert_eq!((starts[0]["track"].as_str(), starts[0]["key"].as_i64()), (Some(track.as_str()), Some(60)));
        assert!((1..=127).contains(&starts[0]["velocity"].as_i64().unwrap()));
        assert_eq!(held(&r), vec![60], "the engine holds the key");
        assert!(has(&r.rt, "pr-held-60"), "the keyboard shows what the engine holds");
        assert!(r.rt.state.status.contains("C4") && r.rt.state.status.contains("silent device"), "{}", r.rt.state.status);
        // Slide to D4: the old key is released, the new one pressed.
        let (_, dy) = key_pt(&r, 62);
        r.rt.pointer_move(kx, dy);
        r.settle();
        assert_eq!(held(&r), vec![62]);
        assert_eq!(sent(&r, "note.audition_stop").last().unwrap()["key"], 60);
        r.rt.pointer_up(kx, dy);
        r.settle();
        assert!(held(&r).is_empty(), "released with the button");
        assert!(!has(&r.rt, "pr-held-62"));
        assert_eq!(sent(&r, "note.audition_stop").len(), 2);
        // A click on a note sounds its key at its velocity while the button is down, and edits nothing.
        let e4 = r.rt.state.pr_notes().iter().find(|n| n.pitch == 64).copied().unwrap();
        let (nx, ny) = pt(&r, e4.start + e4.len / 2, 64);
        r.rt.pointer_move(nx, ny);
        r.rt.pointer_down(nx, ny);
        r.settle();
        let last = sent(&r, "note.audition_start").last().cloned().unwrap();
        assert_eq!((last["key"].as_i64(), last["velocity"].as_i64()), (Some(64), Some(e4.vel as i64)));
        assert_eq!(held(&r), vec![64]);
        r.rt.pointer_up(nx, ny);
        r.settle();
        assert!(held(&r).is_empty());
        // Notes > Sound Selected Note (Shift+A): half a second, released by the engine.
        let a = crate::command::action("roll.sound_note").expect("Notes > Sound Selected Note");
        assert!(a.chord.is_some());
        r.key(Key::Text("A".into()), Mods { shift: true, ..Mods::default() });
        r.settle();
        let last = sent(&r, "note.audition_start").last().cloned().unwrap();
        assert_eq!((last["key"].as_i64(), last["duration_ms"].as_i64()), (Some(64), Some(500)), "{last}");
        // None of it is an edit: no undo step, the project unmodified, UI and engine equal.
        assert_eq!(r.fe.undo_depth(), d0);
        assert!(edits(&r).is_empty(), "{:?}", edits(&r));
        assert!(!r.fe.project().modified);
        assert!(r.fe.requests().len() > seq0);
        check(&mut r, "after auditions");
        // The engine's refusal is said in its words (a key press on a track it cannot play).
        r.rt.update(|s, _| {
            let _ = s.engine.tool(crate::tools::ToolAsk::Do { cmd: "note.audition_start", args: json!({"track": "trk-999", "key": 60}), refresh: vec![] });
        });
        r.settle();
        assert!(r.rt.state.status.contains("no track trk-999"), "{}", r.rt.state.status);
    }

    #[test]
    fn each_stroke_tool_commits_once_as_one_engine_command_and_one_undo_step() {
        let (mut r, clip) = open();
        let ids = |r: &Rig, p: u8| r.rt.state.pr_notes().iter().filter(|n| n.pitch == p).map(|n| n.id).collect::<Vec<_>>();
        let (c4, e4) = (ids(&r, 60)[0], ids(&r, 64)[0]);
        // ---- Mute: a stroke from C4's note up across E4's; nothing is sent until the release.
        tool(&mut r, NoteTool::Mute);
        let d0 = r.fe.undo_depth();
        let (a, b) = (pt(&r, 200, 60), pt(&r, 700, 64));
        stroke(&mut r, a, b, |r| {
            assert!(edits(r).is_empty(), "nothing is sent during the stroke");
            assert_eq!(r.rt.state.rollx.stroke, vec![c4, e4], "both notes are crossed");
            assert!(has(&r.rt, "pr-stroke"), "the stroke is drawn");
        });
        assert_eq!(edits(&r), vec!["note.edit"]);
        let e = sent(&r, "note.edit").last().cloned().unwrap();
        assert_eq!(e["edits"], json!([{"note": format!("note-{c4}"), "muted": true}, {"note": format!("note-{e4}"), "muted": true}]));
        assert_eq!(r.fe.undo_depth(), d0 + 1, "one undo step");
        assert_eq!(crate::roll_tools::muted(&r.rt.state, clip, c4), Some(true), "the engine's rows say muted");
        assert_eq!(crate::roll_tools::muted(&r.rt.state, clip, ids(&r, 67)[0]), Some(false));
        // A second stroke starting on a muted note unmutes.
        stroke(&mut r, a, a, |_| {});
        assert_eq!(sent(&r, "note.edit").last().unwrap()["edits"], json!([{"note": format!("note-{c4}"), "muted": false}]));
        assert_eq!(r.fe.undo_depth(), d0 + 2);
        // ---- Slice: a line down across C4 at its middle cuts it in two with one note.slice.
        // (Snap off: the cut lands where the line is; with snap on it goes to the grid, Alt bypasses.)
        tool(&mut r, NoteTool::Slice);
        r.rt.update(|s, _| s.snap_on = false);
        let (top, bottom) = (pt(&r, 240, 62), pt(&r, 240, 59));
        stroke(&mut r, top, bottom, |r| assert!(r.rt.state.rollx.line.is_some()));
        let sl = sent(&r, "note.slice");
        assert_eq!(sl.len(), 1, "{} {:?}", r.rt.state.status, r.rt.state.pr_notes());
        assert_eq!((sl[0]["at"].as_i64(), &sl[0]["notes"]), (Some(24), &json!([format!("note-{c4}")])));
        assert_eq!(ids(&r, 60).len(), 2, "two halves");
        assert_eq!(r.fe.undo_depth(), d0 + 3);
        check(&mut r, "after the slice");
        // A line that crosses no note sends nothing and says so.
        let (top, bottom) = (pt(&r, 1500, 70), pt(&r, 1500, 69));
        stroke(&mut r, top, bottom, |_| {});
        assert_eq!(sent(&r, "note.slice").len(), 1);
        assert!(r.rt.state.status.contains("crosses no note"), "{}", r.rt.state.status);
        // ---- Paint: a drag along the B4 row lays a note on every grid cell, one note.add_many.
        tool(&mut r, NoteTool::Paint);
        r.rt.update(|s, _| s.snap_on = true);
        let g = r.rt.state.grid(false);
        let (a, b) = (pt(&r, 4 * TPB + g / 8, 71), pt(&r, 4 * TPB + 3 * g + g / 8, 71));
        stroke(&mut r, a, b, |r| assert_eq!(r.rt.state.rollx.painted.len(), 4, "{:?} {} {:?}", r.rt.state.rollx.painted, r.rt.state.status, r.rt.state.rollx.tool));
        let add = sent(&r, "note.add_many").last().cloned().unwrap();
        assert_eq!(add["notes"].as_array().unwrap().len(), 4);
        assert!(add["notes"].as_array().unwrap().iter().all(|n| n["key"] == 71));
        assert_eq!(ids(&r, 71).len(), 4);
        assert_eq!(r.fe.undo_depth(), d0 + 4);
        check(&mut r, "after the paint");
        // ---- Delete: a stroke across the four painted notes removes them in one note.remove_many.
        tool(&mut r, NoteTool::Erase);
        let n0 = sent(&r, "note.remove_many").len() + sent(&r, "note.remove").len();
        stroke(&mut r, a, b, |r| assert_eq!(r.rt.state.rollx.stroke.len(), 4));
        assert_eq!(sent(&r, "note.remove_many").len() + sent(&r, "note.remove").len(), n0 + 1);
        assert!(ids(&r, 71).is_empty());
        assert_eq!(r.fe.undo_depth(), d0 + 5);
        check(&mut r, "after the erase");
        // Escape during a stroke cancels it: nothing is sent, nothing changes.
        let before = edits(&r).len();
        let (a, b) = (pt(&r, 500, 64), pt(&r, 1100, 67));
        stroke(&mut r, a, b, |r| {
            assert!(!r.rt.state.rollx.stroke.is_empty());
            r.rt.key(rune::KeyEvent { key: Key::Escape, mods: Mods::default() });
            r.frames(2);
        });
        assert_eq!(edits(&r).len(), before, "a cancelled stroke sends nothing");
        assert_eq!(r.fe.undo_depth(), d0 + 5);
        // One Undo per stroke, back to the three notes.
        for _ in 0..5 {
            r.ctrl('z', false);
            r.settle();
        }
        check(&mut r, "after the undos");
        assert_eq!(r.rt.state.pr_notes().len(), 3);
        assert_eq!(r.fe.undo_depth(), d0 - 0);
    }

    #[test]
    fn the_select_and_play_tools_and_the_engines_tool_list() {
        let (mut r, _clip) = open();
        // The tool menu lists the tools the engine publishes (`window.note_editor_set`'s `tool`).
        let live = r.rt.state.engine.tools().map(|v| v.choices("window.note_editor_set", "tool")).unwrap_or_default();
        assert_eq!(live, NoteTool::ALL.iter().map(|t| t.id().to_string()).collect::<Vec<_>>(), "the engine's own list is read");
        r.run(Command::W10(crate::w10::W10Cmd::ToolMenu));
        r.settle();
        click(&mut r.rt, "note-tool-select");
        assert_eq!(r.rt.state.rollx.tool, NoteTool::Select);
        // Select: a drag on empty cells draws the box without Shift and adds no note.
        let (a, b) = (pt(&r, 300, 68), pt(&r, 1300, 63));
        stroke(&mut r, a, b, |r| assert!(r.rt.state.marquee.is_some()));
        assert_eq!(r.rt.state.sel_notes.len(), 2, "E4 and G4 are in the box");
        assert!(edits(&r).is_empty(), "{:?}", edits(&r));
        // Play: a press on an empty row holds that key, a drag onto a note moves to the note's key.
        tool(&mut r, NoteTool::Audition);
        let (a, b) = (pt(&r, 1700, 70), pt(&r, 700, 64));
        r.rt.pointer_move(a.0, a.1);
        r.rt.pointer_down(a.0, a.1);
        r.settle();
        assert_eq!(held(&r), vec![70]);
        r.rt.pointer_move(b.0, b.1);
        r.settle();
        assert_eq!(held(&r), vec![64]);
        r.rt.pointer_up(b.0, b.1);
        r.settle();
        assert!(held(&r).is_empty());
        assert!(edits(&r).is_empty() && r.fe.undo_depth() == 0, "auditioning edits nothing");
        // The key markers' scale and chord rows use the engine's scale context and its chords.
        r.rt.update(|s, _| s.run(Command::Roll(RollCmd::Marks(MarkCmd::Open(Some((62, [300.0, 300.0])))))));
        r.settle();
        assert!(has(&r.rt, "km-chord-next"), "the engine's chords are read while the menu is open");
        let first = crate::key_marks::chords(&r.rt.state);
        assert!(first.len() >= 2 && first[0].1.contains(&0), "{first:?}");
        click(&mut r.rt, "km-chord-next");
        r.settle();
        let (name, steps) = crate::key_marks::chords(&r.rt.state)[1].clone();
        click(&mut r.rt, "km-chord");
        let want: Vec<u8> = (0u8..=127).filter(|k| steps.contains(&((*k as i32 - 62).rem_euclid(12) as u8))).collect();
        assert_eq!(r.rt.state.rollx.marks.keys.iter().copied().collect::<Vec<_>>(), want, "the chord {name} built on D4");
        // No scale is set: the row is disabled; once the engine has one, it marks that scale from the key.
        r.rt.update(|s, _| s.run(Command::Roll(RollCmd::Marks(MarkCmd::Open(Some((62, [300.0, 300.0])))))));
        r.settle();
        assert!(crate::key_marks::scale(&r.rt.state).is_none());
        r.rt.update(|s, _| s.run(Command::Roll(RollCmd::Marks(MarkCmd::Scale))));
        assert!(r.rt.state.status.contains("No scale is set"), "{}", r.rt.state.status);
        r.fe.apply("scale.set", json!({"scale": "Major"})).unwrap();
        r.settle();
        r.rt.update(|s, _| s.run(Command::Roll(RollCmd::Marks(MarkCmd::Open(Some((62, [300.0, 300.0])))))));
        r.settle();
        click(&mut r.rt, "km-scale");
        let want: Vec<u8> = (0u8..=127).filter(|k| [0, 2, 4, 5, 7, 9, 11].contains(&((*k as i32 - 62).rem_euclid(12)))).collect();
        assert_eq!(r.rt.state.rollx.marks.keys.iter().copied().collect::<Vec<_>>(), want, "D major");
        let v = crate::a11y_tests::violations(&r.rt, "roll with marks");
        assert!(v.is_empty(), "{v:#?}");
    }
}
