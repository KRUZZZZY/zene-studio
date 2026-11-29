//! W4 against the in-process fake engine (its commands mirror the real engine's measured replies,
//! `zene_link::fake::tools`): note tools on the selection or the clip as one engine command and
//! one undo step; an edit the engine did not journal is no undo step; note properties and the
//! property lane; refusals before sending; the scale context, key names and snap; the step grid;
//! the clip launcher (journalled cells, unjournalled launches, another client's edit); the chord
//! track and tuning; the accessibility tree of every W4 panel. Real-engine evidence:
//! `real_tools_tests.rs`.

#[cfg(not(unix))]
#[test]
fn w4_tools_tests_skipped_on_this_platform() {
    eprintln!("SKIPPED: the W4 engine tests need the unix-socket transport; Windows is Q050-524");
}

#[cfg(unix)]
mod unix {
    use serde_json::json;
    use zene_link::fake::project::FProject;

    use crate::arrange_tests::unix::Rig;
    use crate::command::Command;
    use crate::model::*;
    use crate::tools::ToolKey;
    use crate::tools_ui::{Lane, Panel, TCmd};

    /// Keys (instrument) with a two-bar clip "riff": C4, E4, G4 on beats 1-3, an eighth long.
    fn song() -> FProject {
        let mut p = FProject::with_tracks(&[], 120);
        let keys = p.edit("track.add", &json!({"type": "instrument", "name": "Keys"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
        let m = p.edit("clip.add", &json!({"track": keys, "position": 0, "length": 384, "name": "riff"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
        p.edit("note.add_many", &json!({"clip": m, "notes": [{"key": 60, "position": 0, "length": 24, "velocity": 100}, {"key": 64, "position": 48, "length": 24, "velocity": 80}, {"key": 67, "position": 96, "length": 24, "velocity": 60}]})).unwrap();
        p.modified = false;
        p
    }

    fn open() -> (Rig, ClipId) {
        let mut r = Rig::new(song());
        r.settle();
        let clip = r.rt.state.project.clips.iter().find(|c| c.is_midi()).unwrap().id;
        r.run(Command::OpenPianoRoll(clip));
        r.settle();
        (r, clip)
    }
    fn keys(r: &Rig, clip: ClipId) -> Vec<i64> {
        let mut v: Vec<i64> = r.fe.project().notes.iter().filter(|n| n.clip == format!("clip-{clip}")).map(|n| n.key).collect();
        v.sort();
        v
    }
    fn tool(r: &mut Rig, c: TCmd) {
        r.run(Command::Tools(c));
        r.settle();
    }
    fn set(r: &mut Rig, tool: &'static str, field: &'static str, v: &str) {
        r.run(Command::Tools(TCmd::Set { tool, field, value: v.into() }));
    }
    fn sent(r: &Rig, cmd: &str) -> Vec<serde_json::Value> {
        r.fe.requests().into_iter().filter(|q| q["cmd"] == cmd).collect()
    }
    fn select_pitches(r: &mut Rig, pitches: &[u8]) {
        let ids: Vec<NoteId> = r.rt.state.pr_notes().iter().filter(|n| pitches.contains(&n.pitch)).map(|n| n.id).collect();
        r.rt.update(|s, _| {
            s.sel_notes = ids;
            s.pr_active = true;
        });
        r.frames(2);
    }

    #[test]
    fn a_note_tool_runs_once_on_the_selection_as_one_undo_step() {
        let (mut r, clip) = open();
        select_pitches(&mut r, &[60, 64]);
        let d0 = r.fe.undo_depth();
        set(&mut r, "note.transpose", "semitones", "2");
        tool(&mut r, TCmd::Run("note.transpose"));
        assert_eq!(keys(&r, clip), vec![62, 66, 67], "the selection moved, G4 did not");
        let t = sent(&r, "note.transpose");
        assert_eq!(t.len(), 1);
        assert_eq!(t[0]["args"]["scope"], "selection");
        let sel = sent(&r, "note.select");
        assert_eq!(sel.last().unwrap()["args"]["notes"].as_array().unwrap().len(), 2, "the engine's selection is set first (view state, not journalled)");
        assert_eq!(r.fe.undo_depth(), d0 + 1, "one engine undo step");
        assert!(r.reconcile().is_empty(), "the roll shows the engine's notes: {:?}", r.reconcile());
        // Nothing selected: the whole clip.
        r.rt.update(|s, _| s.sel_notes.clear());
        set(&mut r, "note.transpose", "semitones", "-1");
        tool(&mut r, TCmd::Run("note.transpose"));
        assert_eq!(keys(&r, clip), vec![61, 65, 66]);
        assert_eq!(sent(&r, "note.transpose").last().unwrap()["args"]["scope"], "clip");
        // Undo twice: back where it started.
        r.ctrl('z', false);
        r.settle();
        r.ctrl('z', false);
        r.settle();
        assert_eq!(keys(&r, clip), vec![60, 64, 67]);
        assert!(r.reconcile().is_empty());
    }

    #[test]
    fn an_edit_the_engine_did_not_journal_is_no_undo_step() {
        let (mut r, clip) = open();
        set(&mut r, "note.transpose", "semitones", "12");
        tool(&mut r, TCmd::Run("note.transpose"));
        let d = r.fe.undo_depth();
        set(&mut r, "note.velocity_scale", "factor", "1");
        tool(&mut r, TCmd::Run("note.velocity_scale"));
        assert_eq!(r.fe.undo_depth(), d, "a factor of 1 changes nothing: the engine records no step");
        assert!(r.rt.state.status.contains("no undo step") || r.rt.state.status.contains("changed nothing"), "{}", r.rt.state.status);
        // Undo now unwinds the transpose, not something older.
        r.ctrl('z', false);
        r.settle();
        assert_eq!(keys(&r, clip), vec![60, 64, 67]);
    }

    #[test]
    fn a_value_outside_the_engines_range_is_refused_before_anything_is_sent() {
        let (mut r, _) = open();
        assert!(r.rt.state.engine.tools().and_then(|v| v.schema("note.transpose")).is_some(), "the live schema was read");
        set(&mut r, "note.transpose", "semitones", "300");
        tool(&mut r, TCmd::Run("note.transpose"));
        assert!(sent(&r, "note.transpose").is_empty(), "nothing sent");
        assert!(r.rt.state.status.contains("maximum 127"), "the engine's bound is named: {}", r.rt.state.status);
        set(&mut r, "note.transpose", "semitones", "1.5");
        tool(&mut r, TCmd::Run("note.transpose"));
        assert!(sent(&r, "note.transpose").is_empty() && r.rt.state.status.contains("not a whole number"), "{}", r.rt.state.status);
        // A choice the engine publishes cycles through the engine's own list.
        let before = r.rt.state.tool_text("groove.quantize", crate::tool_table::tool("groove.quantize").unwrap().fields.iter().find(|f| f.name == "mode").unwrap());
        tool(&mut r, TCmd::Step { tool: "groove.quantize", field: "mode", by: 1 });
        let after = r.rt.state.tools.values.get(&("groove.quantize", "mode")).cloned().unwrap();
        assert_ne!(before, after);
        assert!(["nearest", "floor", "ceil"].contains(&after.as_str()), "{after}");
    }

    #[test]
    fn note_properties_and_the_property_lane_edit_every_selected_note_in_one_step() {
        let (mut r, clip) = open();
        select_pitches(&mut r, &[60, 64]);
        r.rt.update(|s, _| s.show_inspector = true);
        r.settle();
        let d0 = r.fe.undo_depth();
        r.click("np-pan-L", false);
        r.settle();
        let x = r.fe.project().tools.extras.clone();
        assert_eq!(x.values().filter(|m| m.get("pan") == Some(&json!(-100))).count(), 2, "{x:?}");
        assert_eq!(r.fe.undo_depth(), d0 + 1);
        let rows = r.rt.state.engine.tools().unwrap().get(&ToolKey::NoteRows(clip)).cloned().unwrap();
        assert_eq!(rows["notes"].as_array().unwrap().iter().filter(|n| n["pan"] == -100).count(), 2, "the inspector reads it back");
        // The lane shows probability; a drag over the first note sets it for the selection, once.
        tool(&mut r, TCmd::Lane(Lane::Probability));
        let edits0 = sent(&r, "note.edit").len();
        let n = r.rt.state.pr_notes().iter().find(|n| n.pitch == 60).copied().unwrap();
        let (gx, gy) = {
            let s = &r.rt.state;
            (s.pr_rect[0] + s.pr_tick_to_x(n.start as f64) + 2.0, s.pr_rect[1] + s.pr_rect[3] + 10.0)
        };
        r.drag((gx, gy), (0.0, 20.0), false);
        r.settle();
        assert_eq!(sent(&r, "note.edit").len(), edits0 + 1, "one note.edit at the drag's end");
        let p = r.fe.project().tools.extras.values().filter_map(|m| m.get("probability").and_then(|v| v.as_f64())).collect::<Vec<_>>();
        assert_eq!(p.len(), 2, "both selected notes: {p:?}");
        assert!(p.iter().all(|v| *v < 1.0));
        assert_eq!(r.fe.undo_depth(), d0 + 2);
        r.ctrl('z', false);
        r.settle();
        assert!(r.fe.project().tools.extras.values().all(|m| m.get("probability").is_none()), "undone");
    }

    #[test]
    fn the_scale_context_shades_the_roll_snaps_notes_and_key_names_show() {
        let (mut r, clip) = open();
        tool(&mut r, TCmd::Show(Panel::Harmony));
        set(&mut r, "scale.set", "scale", "Major");
        tool(&mut r, TCmd::Run("scale.set"));
        set(&mut r, "scale.root_set", "root", "D");
        tool(&mut r, TCmd::Run("scale.root_set"));
        let (mask, root) = crate::roll_extras::scale_mask(&r.rt.state).expect("the roll knows the scale");
        assert_eq!(root, 2);
        assert!(mask[2] && mask[6] && !mask[5], "D major: D and F# in, F out");
        // Snap: C4 (60) is outside D major.
        tool(&mut r, TCmd::Run("scale.snap_notes"));
        assert!(!keys(&r, clip).contains(&60), "{:?}", keys(&r, clip));
        assert!(r.reconcile().is_empty());
        // A drum map on the track: the keyboard names the key.
        tool(&mut r, TCmd::Run("key_names.preset"));
        let track = r.rt.state.project.clip(clip).unwrap().track;
        assert_eq!(crate::roll_extras::key_name(&r.rt.state, track, 24).as_deref(), Some("Bass Drum 1"));
        let harmony = r.rt.find("harmony-scale");
        assert!(harmony.is_some());
    }

    #[test]
    fn the_step_grid_adds_picks_edits_and_removes_one_step_each() {
        let (mut r, clip) = open();
        tool(&mut r, TCmd::Show(Panel::Steps));
        let d0 = r.fe.undo_depth();
        r.click("step-2-62", false);
        r.settle();
        assert!(keys(&r, clip).contains(&62), "a note at step 3, D4");
        assert_eq!(r.fe.undo_depth(), d0 + 1);
        r.click("step-2-62", false);
        r.settle();
        assert!(r.rt.find("step-props").is_some(), "the note is picked");
        r.click("step-velocity-inc", false);
        r.settle();
        let v = r.fe.project().notes.iter().find(|n| n.key == 62).unwrap().velocity;
        assert_eq!(v, 110);
        r.click("step-2-62", false);
        r.settle();
        assert!(!keys(&r, clip).contains(&62), "removed");
        assert_eq!(r.fe.undo_depth(), d0 + 3);
        assert!(r.reconcile().is_empty());
    }

    #[test]
    fn the_launcher_defines_cells_launches_without_a_step_and_follows_others() {
        let (mut r, _) = open();
        tool(&mut r, TCmd::Show(Panel::Launcher));
        set(&mut r, "session.set_grid", "scenes", "2");
        set(&mut r, "session.set_grid", "tracks", "2");
        tool(&mut r, TCmd::Run("session.set_grid"));
        assert!(r.rt.find("cell-1-1").is_some(), "a 2 x 2 grid");
        tool(&mut r, TCmd::Cell(Some((0, 0))));
        set(&mut r, "session.set_slot", "name", "Beat");
        tool(&mut r, TCmd::Run("session.set_slot"));
        let slot = r.fe.project().tools.slots[0].clone();
        assert_eq!((slot["type"].as_str(), slot["name"].as_str()), (Some("midi"), Some("Beat")));
        let d = r.fe.undo_depth();
        r.click("cell-launch-0-0", false);
        r.settle();
        assert_eq!(r.fe.project().tools.playing, vec![(0, 0)]);
        assert_eq!(r.fe.undo_depth(), d, "a launch is not an edit");
        // The view follows the engine's columns (polled while shown).
        let t0 = std::time::Instant::now();
        while !r.rt.state.engine.tools().and_then(|v| v.get(&ToolKey::Session)).is_some_and(|v| v["columns"].as_array().is_some_and(|c| !c.is_empty())) {
            r.frames(5);
            assert!(t0.elapsed().as_secs() < 5, "the launch never showed");
        }
        r.frames(2);
        let tree = crate::a11y_tests::tree_nodes(&r.rt);
        assert!(tree.iter().any(|n| n["key"] == "cell-0-0" && n["name"].as_str().is_some_and(|x| x.contains("Beat") && x.contains("playing"))), "the cell says it plays");
        r.run(Command::Tools(TCmd::StopAll));
        r.settle();
        assert!(r.fe.project().tools.playing.is_empty());
        // Another client defines a cell: the event makes the grid stale and it is read again.
        r.fe.apply("session.set_slot", json!({"track": 1, "scene": 1, "type": "midi", "pattern": 0, "name": "Theirs"})).unwrap();
        let t0 = std::time::Instant::now();
        while !r.rt.state.engine.tools().and_then(|v| v.get(&ToolKey::Session)).is_some_and(|v| v["slots"].as_array().is_some_and(|s| s.len() == 2)) {
            r.frames(3);
            assert!(t0.elapsed().as_secs() < 5, "another client's cell never showed");
        }
        assert!(crate::a11y_tests::violations(&r.rt, "launcher").is_empty(), "{:?}", crate::a11y_tests::violations(&r.rt, "launcher"));
    }

    #[test]
    fn the_chord_track_and_tuning_are_the_engines_and_say_so() {
        let (mut r, _) = open();
        tool(&mut r, TCmd::Show(Panel::Harmony));
        set(&mut r, "chord.set", "chord", "minor");
        set(&mut r, "chord.set", "root", "A");
        tool(&mut r, TCmd::Run("chord.set"));
        assert_eq!(r.fe.project().tools.chords.len(), 1);
        assert_eq!(r.fe.project().tools.chords[0]["root"], 9);
        assert!(r.rt.find("chord-remove-0").is_some(), "listed with a remove button");
        r.click("chord-remove-0", false);
        r.settle();
        assert!(r.fe.project().tools.chords.is_empty());
        set(&mut r, "mts.set_note", "frequency", "432");
        tool(&mut r, TCmd::Run("mts.set_note"));
        let mts = crate::a11y_tests::tree_nodes(&r.rt).into_iter().find(|n| n["key"] == "harmony-mts").map(|n| n["name"].to_string()).unwrap_or_default();
        assert!(mts.contains("ACTIVE") && mts.contains("432.00"), "{mts}");
        let d = r.fe.undo_depth();
        tool(&mut r, TCmd::Run("tuner.set"));
        assert_eq!(r.fe.undo_depth(), d, "the tuner's source is session state");
        let tuner = crate::a11y_tests::tree_nodes(&r.rt).into_iter().find(|n| n["key"] == "harmony-tuner").map(|n| n["name"].to_string()).unwrap_or_default();
        assert!(tuner.contains("master") && tuner.contains("no clear pitch"), "{tuner}");
        assert!(crate::a11y_tests::violations(&r.rt, "harmony").is_empty(), "{:?}", crate::a11y_tests::violations(&r.rt, "harmony"));
        tool(&mut r, TCmd::Show(Panel::Steps));
        assert!(crate::a11y_tests::violations(&r.rt, "steps").is_empty(), "{:?}", crate::a11y_tests::violations(&r.rt, "steps"));
    }
}
