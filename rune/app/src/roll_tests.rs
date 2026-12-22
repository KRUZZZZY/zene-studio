//! Piano-roll note editing on engine notes (Q050-510), headless, against the in-process fake
//! engine: every edit through the UI's own input (pointer drags, keys, the inspector's fields),
//! committed once at a gesture's end as one engine command and one engine undo step; clamping to the
//! clip and the key range; a streamed drag's bounded queue; a no-op `note.edit` waited for by
//! nothing; refusals reverted and said; the undo/redo walk; one grid rule with the arrangement; the
//! selection across a resync; other clients' edits; the accessibility tree; the engine's audition.
//! The real-engine version is `real_roll_tests.rs`; the 2,000-note frame measurement is
//! `perf_piano_roll_2000_notes` at the end.

#[cfg(not(unix))]
#[test]
fn piano_roll_engine_tests_skipped_on_this_platform() {
    eprintln!("SKIPPED: the piano-roll engine tests need the unix-socket transport; Windows is Q050-524");
}

#[cfg(unix)]
mod unix {
    use std::time::{Duration, Instant};

    use rune::{Key, Mods};
    use serde_json::json;
    use zene_link::fake::project::FProject;

    use crate::arrange_tests::unix::{Rig, collect};
    use crate::command::Command;
    use crate::model::*;
    use crate::state::*;

    /// One instrument track, Keys, with a two-bar MIDI clip "riff" holding three notes (C4, E4, G4
    /// at beats 1, 2 and 3, an eighth long), and an empty second clip "pad" at bars 3-4.
    fn song() -> FProject {
        let mut p = FProject::with_tracks(&[], 120);
        let keys = p.edit("track.add", &json!({"type": "instrument", "name": "Keys"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
        let m = p.edit("clip.add", &json!({"track": keys, "position": 0, "length": 384, "name": "riff"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
        p.edit("note.add_many", &json!({"clip": m, "notes": [
            {"key": 60, "position": 0, "length": 24, "velocity": 100},
            {"key": 64, "position": 48, "length": 24, "velocity": 80},
            {"key": 67, "position": 96, "length": 24, "velocity": 60}]})).unwrap();
        p.edit("clip.add", &json!({"track": keys, "position": 384, "length": 384, "name": "pad"})).unwrap();
        p.modified = false;
        p
    }

    /// The rig with the riff open in the piano roll, rows 71 (B4) down to about 59 on screen.
    fn open(p: FProject) -> (Rig, ClipId) {
        let mut r = Rig::new(p);
        r.settle();
        let keys = r.track("Keys").id;
        let clip = r.rt.state.project.clips.iter().filter(|c| c.track == keys).min_by_key(|c| c.start).unwrap().id;
        r.run(Command::OpenPianoRoll(clip));
        r.rt.update(|s, _| {
            s.pr_scroll_y = (PITCH_HI as f32 - 71.0) * NOTE_H;
            s.pr_scroll = 0.0;
        });
        r.frames(3);
        (r, clip)
    }

    fn notes(r: &Rig) -> Vec<Note> {
        r.rt.state.pr_notes().to_vec()
    }
    fn note(r: &Rig, pitch: u8) -> Note {
        *r.rt.state.pr_notes().iter().find(|n| n.pitch == pitch).unwrap_or_else(|| panic!("no note at {pitch}: {:?}", notes(r)))
    }
    /// The engine's notes of a clip: (position, length, key, velocity), sorted.
    fn engine(r: &Rig, clip: ClipId) -> Vec<(i64, i64, i64, i64)> {
        let mut v: Vec<_> = r.fe.project().notes.iter().filter(|n| n.clip == format!("clip-{clip}")).map(|n| (n.position, n.length, n.key, n.velocity)).collect();
        v.sort();
        v
    }
    /// Note edits sent (reads of `note.list` are not edits; nor is W14's single-note audition, which a
    /// pressed note now sends: session audio, never an undo step - `roll_tools_tests.rs` counts those).
    fn note_cmds(r: &Rig) -> usize {
        r.fe.requests().iter().filter(|q| q["cmd"].as_str().is_some_and(|c| c.starts_with("note.") && !matches!(c, "note.list" | "note.audition_start" | "note.audition_stop"))).count()
    }
    /// Every `note.` command sent but the reads, audition included (wave-4 integration): where no pointer is
    /// pressed nothing may be sent at all, as before W14 `note_cmds` asserted.
    fn note_sends(r: &Rig) -> usize {
        r.fe.requests().iter().filter(|q| q["cmd"].as_str().is_some_and(|c| c.starts_with("note.") && c != "note.list")).count()
    }
    /// The window point of tick `t` (from the clip's start) on the row of `pitch`.
    fn pt(r: &Rig, t: i64, pitch: u8) -> (f32, f32) {
        let s = &r.rt.state;
        (s.pr_rect[0] + s.pr_tick_to_x(t as f64), s.pr_rect[1] + (PITCH_HI - pitch) as f32 * NOTE_H - s.pr_scroll_y + NOTE_H / 2.0)
    }
    fn ppt(r: &Rig) -> f32 {
        r.rt.state.pr_px_per_tick() as f32
    }
    /// A pointer drag over six frames; returns the note commands sent while it was in progress.
    fn ndrag(r: &mut Rig, from: (f32, f32), by: (f32, f32), shift: bool) -> usize {
        let n0 = note_cmds(r);
        r.rt.pointer_move(from.0, from.1);
        if shift {
            r.rt.physical_input(rune::PhysicalInput::Modifiers(Mods { shift: true, ..Mods::default() }));
            r.rt.frame(1.0 / 60.0);
        }
        r.rt.pointer_down(from.0, from.1);
        for i in 1..=6 {
            let k = i as f32 / 6.0;
            r.rt.pointer_move(from.0 + by.0 * k, from.1 + by.1 * k);
            r.frames(1);
        }
        let during = note_cmds(r) - n0;
        r.rt.pointer_up(from.0 + by.0, from.1 + by.1);
        if shift {
            r.rt.physical_input(rune::PhysicalInput::Modifiers(Mods::default()));
        }
        r.frames(2);
        during
    }
    fn check(r: &mut Rig, what: &str) {
        r.settle();
        let d = r.reconcile();
        assert!(d.is_empty(), "{what}: {d:#?}");
    }
    fn shift() -> Mods {
        Mods { shift: true, ..Mods::default() }
    }

    #[test]
    fn every_pointer_edit_is_one_engine_command_and_one_undo_step() {
        let (mut r, clip) = open(song());
        let start = engine(&r, clip);
        let d0 = r.fe.undo_depth();
        let mut steps = 0;
        let mut step = |r: &mut Rig, what: &str, cmd: &str, during: usize| {
            assert_eq!(during, 0, "{what}: nothing is sent while the gesture is in progress");
            check(r, what);
            steps += 1;
            assert_eq!(r.fe.undo_depth(), d0 + steps, "{what}: one engine undo step");
            assert_eq!(r.rt.state.undo.len(), steps, "{what}: one UI step");
            let last = r.fe.requests().into_iter().rev().find(|q| q["cmd"].as_str().is_some_and(|c| c.starts_with("note.") && c != "note.list")).unwrap();
            assert_eq!(last["cmd"], cmd, "{what}");
        };
        // Add: a click on an empty cell (beat 4, D4): the last length, the default velocity.
        let at = pt(&r, 3 * TPB + 5, 62);
        let during = ndrag(&mut r, at, (0.0, 0.0), false);
        step(&mut r, "add by click", "note.add", during);
        let a = note(&r, 62);
        assert_eq!((a.start, a.len), (3 * TPB, TPB / 2));
        assert!(a.id < crate::zene::LOCAL_BASE, "the note took the engine's id");
        assert_eq!(r.rt.state.sel_notes, vec![a.id]);
        // Add with a drag: the drag sets the length on the grid (two beats).
        let k = ppt(&r);
        let at = pt(&r, 5 * TPB + 5, 65);
        let during = ndrag(&mut r, at, (2.0 * TPB as f32 * k, 0.0), false);
        step(&mut r, "add by click-drag", "note.add", during);
        assert_eq!((note(&r, 65).start, note(&r, 65).len), (5 * TPB, 2 * TPB));
        // Move C4 one beat later and two keys up.
        let c4 = note(&r, 60);
        let from = r.at(&format!("note-{}", c4.id));
        let k = ppt(&r);
        let during = ndrag(&mut r, (from.0 - 2.0, from.1), (TPB as f32 * k + 2.0, -2.0 * NOTE_H), false);
        step(&mut r, "move", "note.edit", during);
        let m = *notes(&r).iter().find(|n| n.id == c4.id).unwrap();
        assert_eq!((m.start, m.pitch), (TPB, 62), "the same note id, on the grid, two keys up");
        // Resize from the right edge (its end lands on the beat 1.5 beats on) and from the left edge.
        let e = r.at(&format!("note-end-{}", m.id));
        let k = ppt(&r);
        let during = ndrag(&mut r, e, (1.5 * TPB as f32 * k + 1.0, 0.0), false);
        step(&mut r, "resize the end", "note.edit", during);
        assert_eq!(notes(&r).iter().find(|n| n.id == m.id).map(|n| (n.start, n.len)), Some((TPB, 2 * TPB)));
        let b = r.at(&format!("note-start-{}", m.id));
        let k = ppt(&r);
        let during = ndrag(&mut r, b, (-(TPB as f32) * k - 1.0, 0.0), false);
        step(&mut r, "resize the start", "note.edit", during);
        assert_eq!(notes(&r).iter().find(|n| n.id == m.id).map(|n| (n.start, n.len)), Some((0, 3 * TPB)), "the end stays");
        // Velocity: a drag down in the lane under the note (it is at the top, 127).
        let v0 = notes(&r).iter().find(|n| n.id == m.id).unwrap().vel;
        let (_, vy) = r.at("pr-velocity");
        let x = pt(&r, 0, 60).0 + 2.0;
        let during = ndrag(&mut r, (x, vy - 10.0), (0.0, 20.0), false);
        step(&mut r, "velocity", "note.edit", during);
        assert!(notes(&r).iter().find(|n| n.id == m.id).unwrap().vel < v0);
        // Right-click deletes.
        let (nx, ny) = r.at(&format!("note-{}", a.id));
        r.rt.secondary_down(nx, ny);
        r.rt.secondary_up(nx, ny);
        r.frames(2);
        step(&mut r, "delete by right-click", "note.remove", 0);
        assert!(notes(&r).iter().all(|n| n.id != a.id));
        assert_eq!(r.link().store.stats.notes_from_reply as usize, steps, "every edit applied from its reply");

        // The undo walk back to the clip as it was, compared at every step; then the redo walk.
        let after = engine(&r, clip);
        for i in 0..steps {
            r.ctrl('z', false);
            check(&mut r, &format!("undo {i}"));
        }
        assert_eq!(engine(&r, clip), start, "undone to the start");
        assert_eq!(r.fe.count("control.undo"), steps, "one engine undo per step");
        for i in 0..steps {
            r.ctrl('z', true);
            check(&mut r, &format!("redo {i}"));
        }
        assert_eq!(engine(&r, clip), after, "redone to the end");
        let sel = r.rt.state.sel_notes.clone();
        assert!(sel.iter().all(|id| notes(&r).iter().any(|n| n.id == *id)), "the selection names notes that exist");
    }

    #[test]
    fn every_edit_has_a_keyboard_path_and_the_clipboard_works() {
        let (mut r, clip) = open(song());
        let c4 = note(&r, 60);
        // Focus and selection differ: a focused note is selected only by Enter.
        r.rt.update(move |_, tx| tx.focus(format!("note-{}", c4.id), true));
        r.frames(1);
        assert!(r.rt.state.sel_notes.is_empty());
        r.key(Key::Enter, Mods::default());
        assert_eq!(r.rt.state.sel_notes, vec![c4.id]);
        let n = |r: &Rig| *notes(r).iter().find(|n| n.id == c4.id).unwrap();
        r.key(Key::Up, Mods::default());
        r.key(Key::Up, shift());
        r.key(Key::Down, Mods::default());
        check(&mut r, "transpose");
        assert_eq!(n(&r).pitch, 72, "a semitone up, an octave up, a semitone down");
        r.key(Key::Down, shift());
        r.key(Key::Right, Mods::default());
        check(&mut r, "nudge");
        assert_eq!((n(&r).pitch, n(&r).start), (60, TPB), "to the next beat line");
        r.key(Key::Right, shift());
        check(&mut r, "fine nudge");
        assert_eq!(n(&r).start, TPB + ENGINE_TICK, "1/48 beat");
        r.key(Key::Text("q".into()), Mods::default());
        check(&mut r, "quantise");
        assert_eq!(n(&r).start, TPB, "back on the grid");
        r.key(Key::Text("]".into()), Mods::default());
        r.key(Key::Text("]".into()), Mods::default());
        r.key(Key::Text("[".into()), Mods::default());
        check(&mut r, "lengthen, lengthen, shorten");
        assert_eq!(n(&r).len, TPB, "its end on the next beat line");
        // N: a note at the playhead (bar 1) at the selected note's pitch.
        r.key(Key::Text("n".into()), Mods::default());
        check(&mut r, "insert");
        assert_eq!(notes(&r).len(), 4);
        let added = r.rt.state.sel_notes.clone();
        assert_eq!(notes(&r).iter().find(|x| x.id == added[0]).map(|x| (x.start, x.pitch)), Some((0, 60)));
        // Ctrl+A, Ctrl+C, Delete, Ctrl+V: four notes out (one note.remove_many), four back (one note.add_many).
        r.ctrl('a', false);
        assert_eq!(r.rt.state.sel_notes.len(), 4, "Ctrl+A selects every note of the clip, not the clips");
        r.ctrl('c', false);
        r.key(Key::Delete, Mods::default());
        check(&mut r, "delete all");
        assert!(notes(&r).is_empty());
        assert_eq!(r.fe.count("note.remove_many"), 1);
        r.ctrl('v', false);
        check(&mut r, "paste");
        assert_eq!(notes(&r).len(), 4);
        assert_eq!(r.fe.count("note.add_many"), 1);
        // Ctrl+D duplicates after themselves (they fit: the clip is two bars); Ctrl+X cuts the copies.
        r.ctrl('d', false);
        check(&mut r, "duplicate");
        assert_eq!(notes(&r).len(), 8);
        r.ctrl('x', false);
        check(&mut r, "cut");
        assert_eq!(notes(&r).len(), 4);
        assert_eq!(r.fe.count("note.remove_many"), 2);
        // The inspector's typed fields: pitch by name, velocity, length and start.
        let one = notes(&r)[0].id;
        r.run(Command::SelectNote(one, false));
        r.frames(2);
        r.run(Command::EditNote { note: one, start: Some(BAR + 240), len: Some(parse_len("1/16")), pitch: Some(crate::roll_edit::parse_pitch("F#4").unwrap()), vel: Some(64) });
        check(&mut r, "typed");
        let x = *notes(&r).iter().find(|x| x.id == one).unwrap();
        assert_eq!((x.start, x.len, x.pitch, x.vel), (BAR + 240, TPB / 4, 66, 64), "taken as typed, off the grid");
        assert!(engine(&r, clip).contains(&(216, 12, 66, 50)), "the engine's units: 48 ticks a beat, velocity 0..200: {:?}", engine(&r, clip));
    }

    fn parse_len(t: &str) -> i64 {
        crate::roll_edit::parse_length(t).unwrap()
    }

    #[test]
    fn notes_stay_inside_their_clip_and_the_key_range_and_typed_values_are_refused_not_clamped() {
        let (mut r, clip) = open(song());
        let g4 = note(&r, 67);
        let from = r.at(&format!("note-{}", g4.id));
        let k = ppt(&r);
        ndrag(&mut r, (from.0 - 2.0, from.1), (40.0 * TPB as f32 * k, 0.0), false);
        check(&mut r, "drag past the end");
        assert_eq!(note(&r, 67).start, 2 * BAR - TPB / 2, "held at the clip's end");
        assert!(r.rt.state.status.contains("Held at the clip's end"), "{}", r.rt.state.status);
        for _ in 0..6 {
            r.run(Command::SelectNote(g4.id, false));
            r.key(Key::Up, shift());
        }
        check(&mut r, "octaves up");
        assert_eq!(notes(&r).iter().find(|n| n.id == g4.id).unwrap().pitch, 127, "held at the top of the key range");
        assert!(r.rt.state.status.contains("key range"), "{}", r.rt.state.status);
        // Typed values outside: refused with the reason, nothing sent.
        let sent = note_sends(&r);
        assert!(crate::roll_edit::parse_pitch("C10").is_err());
        assert!(crate::roll_edit::parse_length("1/7").unwrap_err().contains("nearest"));
        r.run(Command::EditNote { note: g4.id, start: Some(9 * BAR), len: None, pitch: None, vel: None });
        assert!(r.rt.state.status.contains("Not changed"), "{}", r.rt.state.status);
        r.rt.update(|s, _| s.note_vel_edit = rune::TextEdit::new("200"));
        r.frames(2);
        assert_eq!(note_sends(&r), sent, "nothing was sent for a refused value, not even an audition");
        // A click past the clip's end adds nothing and says why.
        r.rt.update(|s, _| s.pr_set_scroll(BAR as f64));
        r.frames(2);
        let n = notes(&r).len();
        let at = pt(&r, 2 * BAR + TPB, 65);
        ndrag(&mut r, at, (0.0, 0.0), false);
        r.settle();
        assert_eq!(notes(&r).len(), n);
        assert!(r.rt.state.status.contains("outside the clip"), "{}", r.rt.state.status);
        let _ = clip;
    }

    #[test]
    fn a_multi_note_drag_is_one_note_edit_and_one_undo_that_restores_every_note() {
        let (mut r, clip) = open(song());
        let start = engine(&r, clip);
        let (c, e) = (note(&r, 60), note(&r, 64));
        r.run(Command::SelectNote(c.id, false));
        r.run(Command::SelectNote(e.id, true));
        // A Shift-drag box selects too: clear and box the two.
        let d0 = r.fe.undo_depth();
        let from = r.at(&format!("note-{}", c.id));
        let k = ppt(&r);
        let during = ndrag(&mut r, (from.0 - 2.0, from.1), (2.0 * TPB as f32 * k + 2.0, -NOTE_H), false);
        assert_eq!(during, 0);
        check(&mut r, "two-note drag");
        assert_eq!(r.fe.count("note.edit"), 1, "one note.edit for both notes");
        assert_eq!(r.fe.undo_depth(), d0 + 1);
        assert_eq!((note(&r, 61).start, note(&r, 65).start), (2 * TPB, 3 * TPB), "relative offsets kept");
        r.ctrl('z', false);
        check(&mut r, "undo");
        assert_eq!(r.fe.count("control.undo"), 1);
        assert_eq!(engine(&r, clip), start);
        assert_eq!(r.rt.state.sel_notes.len(), 2, "the selection stays on the same notes (ids survive)");
        r.ctrl('z', true);
        check(&mut r, "redo");
        assert_eq!(note(&r, 61).start, 2 * TPB);
        // The box: Shift-drag over empty cells around beats 1-2 of rows 61 and 65.
        let a = pt(&r, 2 * TPB - 40, 66);
        let b = pt(&r, 4 * TPB, 60);
        ndrag(&mut r, a, (b.0 - a.0, b.1 - a.1), true);
        assert_eq!(r.rt.state.sel_notes.len(), 2, "the box selected both");
    }

    #[test]
    fn a_streamed_drag_keeps_one_note_edit_in_flight_and_its_newest_values_win() {
        let (mut r, clip) = open(song());
        r.link().stream_notes = true;
        let c = note(&r, 60);
        r.fe.hold_replies(Some("note.edit"));
        let from = r.at(&format!("note-{}", c.id));
        r.rt.pointer_move(from.0 - 2.0, from.1);
        r.rt.pointer_down(from.0 - 2.0, from.1);
        let mut peak = 0;
        for i in 1..=30 {
            r.rt.pointer_move(from.0 - 2.0 + i as f32 * 0.25 * TPB as f32 * ppt(&r), from.1);
            r.frames(1);
            peak = peak.max(r.fe.count("note.edit"));
        }
        assert_eq!(peak, 1, "one note.edit in flight while its reply is held: the queue cannot grow");
        r.fe.hold_replies(None);
        r.fe.release_replies();
        for i in 31..=40 {
            r.rt.pointer_move(from.0 - 2.0 + i as f32 * 0.1 * TPB as f32 * ppt(&r), from.1);
            r.frames(1);
        }
        let to = from.0 - 2.0 + 40.0 * 0.1 * TPB as f32 * ppt(&r);
        r.rt.pointer_up(to, from.1);
        check(&mut r, "streamed drag");
        assert_eq!(note(&r, 60).start, 4 * TPB, "the newest value is the engine's");
        let sent = r.fe.count("note.edit");
        assert!(sent < 40, "streamed, but no more than one per reply: {sent}");
        let _ = clip;
    }

    #[test]
    fn a_no_op_edit_waits_for_nothing_and_a_refusal_reverts() {
        let (mut r, clip) = open(song());
        // Velocity 2 is engine 2, shown back as 3 (0..200 to 1..127); typing 2 again rounds to the
        // engine's 2: note.edit answers edited 0, sends no event and makes no undo step.
        let c = note(&r, 60);
        r.run(Command::SelectNote(c.id, false));
        r.run(Command::EditNote { note: c.id, start: None, len: None, pitch: None, vel: Some(2) });
        check(&mut r, "velocity 2");
        assert_eq!(note(&r, 60).vel, 3, "the engine's value, shown back");
        let (d0, seq0, steps0) = (r.fe.undo_depth(), r.fe.seq(), r.rt.state.undo.len());
        let t0 = Instant::now();
        r.run(Command::EditNote { note: c.id, start: None, len: None, pitch: None, vel: Some(2) });
        r.settle();
        assert!(t0.elapsed() < Duration::from_millis(1500), "nothing waited for an event that never comes ({:?})", t0.elapsed());
        assert_eq!((r.fe.undo_depth(), r.fe.seq()), (d0, seq0), "no engine undo step, no event");
        assert_eq!(r.link().store.stats.note_noops, 1);
        assert_eq!(r.rt.state.undo.len(), steps0 + 1);
        // Its Undo unwinds nothing in the engine (and says so) instead of an older edit.
        r.ctrl('z', false);
        r.settle();
        assert_eq!(r.fe.count("control.undo"), 0, "{}", r.rt.state.status);
        assert!(r.rt.state.status.contains("Nothing to undo"), "{}", r.rt.state.status);
        // A refusal: the view goes back to the engine's state and the status says why.
        r.fe.refuse(Some("note.edit"));
        r.key(Key::Up, Mods::default());
        r.settle();
        assert_eq!(note(&r, 60).id, c.id, "back at C4");
        assert!(r.rt.state.status.contains("refused"), "{}", r.rt.state.status);
        assert!(r.reconcile().is_empty());
        let _ = clip;
    }

    #[test]
    fn the_roll_follows_other_clients_and_resyncs_and_closes_when_its_clip_goes() {
        let (mut r, clip) = open(song());
        let c = note(&r, 60);
        r.run(Command::SelectNote(c.id, false));
        // Another client adds a note and edits one: shown within a few frames.
        r.fe.apply("note.add", json!({"clip": format!("clip-{clip}"), "key": 69, "position": 120, "length": 12})).unwrap();
        r.fe.apply("note.edit", json!({"clip": format!("clip-{clip}"), "edits": [{"note": format!("note-{}", c.id), "velocity": 50}]})).unwrap();
        // Promptly: in the frame after the link has the events and has nothing left to wait for. Counted
        // so rather than in frames from the edit: how long the engine takes to answer is the machine's load.
        let before = (r.link().store.stats.full_resyncs, r.link().store.stats.clip_list_reads, r.fe.count("track.list"));
        let edited = |r: &mut Rig| r.link().log.lock().unwrap().events.iter().any(|e| e.0 == "note.edit");
        let t0 = Instant::now();
        let mut idle = 0;
        while !(notes(&r).iter().any(|n| n.pitch == 69) && note(&r, 60).vel == crate::zene_view::vel_from_engine(50)) {
            assert!(idle < 3 && t0.elapsed() < Duration::from_secs(8), "another client's note and velocity show ({idle} idle frames): {:?}", notes(&r));
            r.frames(1);
            idle += usize::from(edited(&mut r) && !r.link().busy());
        }
        let after = (r.link().store.stats.full_resyncs, r.link().store.stats.clip_list_reads, r.fe.count("track.list"));
        assert_eq!(after, before, "shown without a resync");
        // A resync keeps the selection on the same note.
        r.fe.overflow();
        r.settle();
        assert_eq!(r.rt.state.sel_notes, vec![c.id]);
        // The clip is moved by another client: the roll follows it (the notes keep their offsets).
        r.fe.apply("clip.move", json!({"clip": format!("clip-{clip}"), "position": 96})).unwrap();
        r.settle();
        assert_eq!(r.rt.state.pr_geometry().map(|g| g.1), Some(2 * TPB), "the roll shows the clip where the engine moved it");
        // Deleted by another client: the roll closes and says so.
        r.fe.apply("clip.delete", json!({"clip": format!("clip-{clip}")})).unwrap();
        r.settle();
        assert_eq!(r.rt.state.pr_clip, None);
        assert!(r.rt.state.status.contains("piano roll closed"), "{}", r.rt.state.status);
    }

    #[test]
    fn notes_are_focusable_named_objects_in_the_accessibility_tree() {
        let (mut r, _clip) = open(song());
        let c4 = note(&r, 60);
        let tree = r.rt.accessibility_json();
        let mut nodes = Vec::new();
        collect(&tree, &mut nodes);
        let n = nodes.iter().find(|n| n["key"] == format!("note-{}", c4.id)).expect("the note is in the tree");
        assert_eq!(n["role"], "list-item", "{n}");
        let name = n["name"].as_str().unwrap_or("");
        assert!(name.contains("Note C4") && name.contains("bar 1 beat 1"), "{name}");
        let value = n["value"].as_str().unwrap_or("");
        assert!(value.contains("starts 1.1.000") && value.contains("length") && value.contains("velocity 127"), "{n}");
        assert!(n["actions"].as_array().is_some_and(|a| a.iter().any(|x| x == "focus")), "focusable: {n}");
        // Focus, Enter selects (the state shows), Up transposes the focused selection.
        r.rt.update(move |_, tx| tx.focus(format!("note-{}", c4.id), true));
        r.key(Key::Enter, Mods::default());
        r.key(Key::Up, Mods::default());
        r.settle();
        let tree = r.rt.accessibility_json();
        let mut nodes = Vec::new();
        collect(&tree, &mut nodes);
        let n = nodes.iter().find(|n| n["key"] == format!("note-{}", c4.id)).unwrap();
        assert!(n["name"].as_str().unwrap_or("").contains("Note C#4") && n["name"].as_str().unwrap_or("").contains("selected"), "{n}");
        let unnamed: Vec<&serde_json::Value> = nodes.iter().copied().filter(|n| n["actions"].as_array().is_some_and(|s| s.iter().any(|x| x == "focus")) && n["name"].as_str().unwrap_or("").is_empty()).collect();
        assert!(unnamed.is_empty(), "every focusable node has a name: {unnamed:?}");
        // The inspector names the single note's exact values in its typed fields.
        assert_eq!(r.rt.state.note_pitch_edit.text, "C#4");
        assert_eq!(r.rt.state.note_start_edit.text, "1.1.000");
    }

    #[test]
    fn the_audition_is_the_engines_and_the_demo_says_it_has_none() {
        let (mut r, _clip) = open(song());
        let c = note(&r, 64);
        r.run(Command::SelectNote(c.id, false));
        r.key(Key::Text("a".into()), Mods::default());
        r.settle();
        let keys = r.track("Keys").id;
        assert_eq!(r.fe.auditioning(), Some(Some(format!("trk-{keys}"))), "the clip's track alone");
        let req = r.fe.requests().into_iter().rfind(|q| q["cmd"] == "transport.audition_start").unwrap();
        assert_eq!(req["args"]["position"], 48, "from the note (engine ticks)");
        assert_eq!(r.rt.state.engine.auditioning(), Some(true), "the engine's answer");
        r.key(Key::Text("a".into()), Mods::default());
        r.settle();
        assert_eq!(r.fe.auditioning(), None);
        assert_eq!(r.rt.state.engine.auditioning(), Some(false));
        // The demo: no audio engine, so no audition, and the roll says so.
        let mut app = App::new();
        let id = app.project.clips.iter().find(|c| c.is_midi()).unwrap().id;
        app.run(Command::OpenPianoRoll(id));
        app.sel_notes = app.pr_notes().first().map(|n| n.id).into_iter().collect();
        app.run(Command::AuditionNote);
        assert!(app.status.contains("not available"), "{}", app.status);
        assert!(crate::roll::side_text(&app).unwrap().contains("audition: not available"));
    }

    #[test]
    fn a_drag_a_nudge_and_a_typed_start_land_on_the_arrangements_grid() {
        let mut p = song();
        let riff = p.clips[0].id.clone();
        // The clip off the grid: engine tick 10 (UI 100).
        p.edit("clip.move", &json!({"clip": riff, "position": 10})).unwrap();
        let (mut r, clip) = open(p);
        assert_eq!(r.rt.state.pr_geometry().map(|g| g.1), Some(100));
        let c4 = note(&r, 60);
        let rel = |r: &Rig| notes(r).iter().find(|n| n.id == c4.id).unwrap().start;
        let from = r.at(&format!("note-{}", c4.id));
        let k = ppt(&r);
        ndrag(&mut r, (from.0 - 2.0, from.1), (TPB as f32 * k, 0.0), false);
        check(&mut r, "drag");
        let dragged = rel(&r) + 100;
        r.ctrl('z', false);
        check(&mut r, "undo");
        r.run(Command::SelectNote(c4.id, false));
        r.key(Key::Right, Mods::default());
        check(&mut r, "nudge");
        let nudged = rel(&r) + 100;
        r.ctrl('z', false);
        check(&mut r, "undo");
        r.run(Command::EditNote { note: c4.id, start: Some(parse_position("1.2.000").unwrap()), len: None, pitch: None, vel: None });
        check(&mut r, "typed");
        let typed = rel(&r) + 100;
        assert_eq!((dragged, nudged, typed), (TPB, TPB, TPB), "the song's beat line, as the arrangement's own nudge: {}", r.rt.state.grid_step(100, 1));
        assert_eq!(r.rt.state.grid_step(100, 1), TPB, "the arrangement's rule");
        let _ = clip;
    }
}

/// U8 for the piano roll (Q050-510): a 2,000-note clip on the demo engine (the view's cost; the
/// engine link holds note edits during a drag and sends nothing). Opening it, 120 frames of
/// scrolling and zooming, and a 600-frame note drag (one note, then every note selected), headless.
/// `cargo test --profile perf perf_` for the release figure; `ZENE_PERF_OUT_ROLL=FILE` writes JSON.
#[test]
fn perf_piano_roll_2000_notes() {
    use crate::command::Command;
    use crate::model::*;
    use crate::state::*;
    use rune::{Env, Runtime};
    use std::time::Instant;
    let mut p = crate::demo::project();
    let track = p.tracks.iter().find(|t| t.kind == TrackKind::Instrument).unwrap().id;
    let mut next = 900_000u32;
    let notes: Vec<Note> = (0..2000).map(|i| { next += 1; Note { id: next, start: i as i64 * TPB / 4, len: TPB / 4, pitch: 48 + (i % 25) as u8, vel: 100 } }).collect();
    p.clips.push(Clip { id: 899_999, track, start: 0, len: 2000 * TPB / 4, name: "2000 notes".into(), gain_db: 0.0, muted: false, kind: ClipKind::Midi { notes } });
    p.next_id = next + 1;
    let app = App::with(p, Box::new(crate::engine::SimEngine::new(120.0)));
    let mut rt = Runtime::new(app, crate::ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
    rt.on_key = Some(crate::on_key);
    rt.poll = Some(crate::poll);
    for _ in 0..3 {
        rt.frame(1.0 / 60.0);
    }
    let ms = |t0: Instant| t0.elapsed().as_secs_f64() * 1000.0;
    let t0 = Instant::now();
    rt.update(|s, _| s.run(Command::OpenPianoRoll(899_999)));
    rt.frame(1.0 / 60.0);
    let open_ms = ms(t0);
    let mut scroll = Vec::new();
    for i in 0..120 {
        rt.update(move |s, _| if i % 2 == 0 { s.pr_set_scroll(s.pr_scroll + 37.0) } else { s.pr_zoom_about(if i % 4 == 1 { 1.1 } else { 0.92 }, 200.0) });
        let t0 = Instant::now();
        rt.frame(1.0 / 60.0);
        scroll.push(ms(t0));
    }
    let built = |rt: &Runtime<App>| rt.state.pr_notes().iter().filter(|n| rt.find(&format!("note-{}", n.id)).is_some()).count();
    let on_screen = built(&rt);
    let drag = |all: bool, rt: &mut Runtime<App>| -> Vec<f64> {
        rt.update(|s, _| { s.pr_scroll = 0.0; s.pr_scroll_y = (PITCH_HI as f32 - 60.0) * NOTE_H; });
        rt.frame(1.0 / 60.0);
        let first = rt.state.pr_notes().iter().find(|n| n.pitch >= 52 && n.pitch <= 56).unwrap().id;
        if all {
            rt.update(|s, _| s.run(Command::SelectAll));
        }
        rt.frame(1.0 / 60.0);
        let (x, y) = rt.find(&format!("note-{first}")).expect("on screen");
        rt.pointer_move(x - 2.0, y);
        rt.pointer_down(x - 2.0, y);
        let mut v = Vec::new();
        for i in 1..=600 {
            rt.pointer_move(x - 2.0 + (i % 200 + 60) as f32 * 0.8, y + if (i / 100) % 2 == 0 { NOTE_H } else { 0.0 });
            let t0 = Instant::now();
            rt.frame(1.0 / 60.0);
            v.push(ms(t0));
        }
        rt.pointer_up(x - 2.0 + 48.0, y + NOTE_H);
        rt.frame(1.0 / 60.0);
        v
    };
    let one = drag(false, &mut rt);
    let all = drag(true, &mut rt);
    assert_eq!(rt.state.undo.len(), 2, "each drag was one step");
    let pct = |v: &[f64], q: f64| { let mut v = v.to_vec(); v.sort_by(|a, b| a.partial_cmp(b).unwrap()); v[((v.len() - 1) as f64 * q).round() as usize] };
    let out = serde_json::json!({"notes": 2000, "notes_built_on_screen": on_screen, "open_ms": open_ms,
        "scroll_zoom_frames": scroll.len(), "scroll_zoom_p50_ms": pct(&scroll, 0.5), "scroll_zoom_p95_ms": pct(&scroll, 0.95),
        "drag_one_frames": one.len(), "drag_one_p50_ms": pct(&one, 0.5), "drag_one_p95_ms": pct(&one, 0.95),
        "drag_all_2000_frames": all.len(), "drag_all_p50_ms": pct(&all, 0.5), "drag_all_p95_ms": pct(&all, 0.95),
        "profile": if cfg!(debug_assertions) { "debug" } else { "release" }});
    eprintln!("piano roll 2000 notes: {out}");
    if let Ok(f) = std::env::var("ZENE_PERF_OUT_ROLL") {
        std::fs::write(f, serde_json::to_string_pretty(&out).unwrap()).unwrap();
    }
    assert!(on_screen < 400, "only the notes in view are built: {on_screen}");
    assert!(pct(&one, 0.95) < 500.0 && pct(&all, 0.95) < 2000.0, "a coarse guard only: {out}");
}
