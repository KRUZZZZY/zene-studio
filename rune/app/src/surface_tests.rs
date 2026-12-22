//! W1: the generic command surface and the shell panels. Pure checks of form generation and
//! validation (every platform), then the UI against the in-process fake engine (unix): the palette and
//! the Commands panel find engine commands, forms are checked before sending, replies and refusals are
//! shown, mutating commands join the history and the store, dedicated commands go through Rune's own
//! paths, a long command blocks nothing, and the Tasks, Undo history and Workflows panels drive the
//! engine. The real-engine walk over every command is `real_surface_tests.rs`.

use serde_json::json;

use crate::surface_model::*;

fn spec(args: serde_json::Value) -> CommandSpec {
    CommandSpec::parse(&json!({"id": "x.do_it", "group": "x", "description": "Do it. More.", "mutating": true, "requires": [], "args_schema": args, "result_schema": {"type": "object"}})).unwrap()
}

#[test]
fn form_fields_come_from_the_schema_alone() {
    let s = spec(json!({"type": "object", "required": ["track", "bpm"], "properties": {
        "bpm": {"type": "integer", "minimum": 10, "maximum": 999}, "gain": {"type": "number"}, "on": {"type": "boolean"},
        "mode": {"type": "string", "enum": ["a", "b"]}, "track": {"type": "string"}, "clip": {"type": "string"}, "channel": {"type": "string"},
        "target": {"type": "string"}, "path": {"type": "string"}, "name": {"type": "string"}, "notes": {"type": "array"},
        "to": {"type": ["string", "array"]}, "root": {"description": "key index or name"}}}));
    let f = form(&s);
    let kind = |n: &str| f.iter().find(|x| x.name == n).map(|x| x.kind.clone()).unwrap();
    assert_eq!(kind("bpm"), FieldKind::Integer { min: Some(10.0), max: Some(999.0) });
    assert_eq!(kind("gain"), FieldKind::Number { min: None, max: None });
    assert_eq!(kind("on"), FieldKind::Bool);
    assert_eq!(kind("mode"), FieldKind::Choice(vec!["a".into(), "b".into()]));
    assert_eq!(kind("track"), FieldKind::Id(IdKind::Track));
    assert_eq!(kind("clip"), FieldKind::Id(IdKind::Clip));
    assert_eq!(kind("channel"), FieldKind::Id(IdKind::Channel));
    assert_eq!(kind("target"), FieldKind::Id(IdKind::Target));
    assert_eq!(kind("path"), FieldKind::Path);
    assert_eq!(kind("name"), FieldKind::Text);
    assert_eq!(kind("notes"), FieldKind::Json);
    assert_eq!(kind("to"), FieldKind::Json);
    assert_eq!(kind("root"), FieldKind::Json);
    assert!(f[0].required && f[1].required && !f[2].required, "required fields first");
    assert_eq!(s.title(), "X: Do It");
    assert_eq!(s.summary(), "Do it.");
}

#[test]
fn values_are_checked_before_sending_and_refused_never_clamped() {
    let s = spec(json!({"type": "object", "required": ["bpm"], "properties": {"bpm": {"type": "integer", "minimum": 10, "maximum": 999}, "vol": {"type": "number", "minimum": 0, "maximum": 2}, "on": {"type": "boolean"}}}));
    let f = form(&s);
    // Texts by argument name, in the form's order.
    let t = |bpm: &str, vol: &str, on: &str| f.iter().map(|x| match x.name.as_str() { "bpm" => bpm, "vol" => vol, _ => on }.to_string()).collect::<Vec<_>>();
    assert_eq!(build_args(&f, &t("120", "1.5", "true")).unwrap(), json!({"bpm": 120, "vol": 1.5, "on": true}));
    assert_eq!(build_args(&f, &t("120", "", "")).unwrap(), json!({"bpm": 120}), "an optional field left empty is left out");
    let e = build_args(&f, &t("120.5", "3", "maybe")).unwrap_err();
    assert_eq!(e.len(), 3, "{e:?}");
    let why = |n: &str| e.iter().find(|x| f[x.0].name == n).map(|x| x.1.clone()).unwrap();
    assert!(why("bpm").contains("not a whole number"), "{e:?}");
    assert!(why("vol").contains("outside 0..2") && why("vol").contains("not clamped"), "{e:?}");
    assert!(why("on").contains("not on or off"), "{e:?}");
    let e = build_args(&f, &t("", "", "")).unwrap_err();
    assert!(e[0].1.contains("bpm is required"), "{e:?}");
}

#[test]
fn json_fields_are_checked_against_the_schema_recursively() {
    let s = spec(json!({"type": "object", "properties": {
        "steps": {"type": "array", "items": {"type": "object", "required": ["command"], "properties": {"command": {"type": "string"}}}},
        "to": {"type": ["string", "array"]}, "root": {}}}));
    let f = form(&s);
    let one = |name: &str, text: &str| parse_field(f.iter().find(|x| x.name == name).unwrap(), text);
    assert_eq!(one("steps", r#"[{"command": "a.b"}]"#).unwrap(), Some(json!([{"command": "a.b"}])));
    assert!(one("steps", r#"[{"args": {}}]"#).unwrap_err().contains("missing required property 'command'"));
    assert!(one("steps", "[1").unwrap_err().contains("not valid JSON"));
    assert_eq!(one("to", "trk-2").unwrap(), Some(json!("trk-2")), "text where text is allowed");
    assert_eq!(one("to", r#"["trk-2"]"#).unwrap(), Some(json!(["trk-2"])));
    assert_eq!(one("root", "C#").unwrap(), Some(json!("C#")), "a property with no type takes any value");
    assert_eq!(one("root", "3").unwrap(), Some(json!(3)));
}

#[test]
fn replies_read_as_lines_and_refusals_keep_the_engines_reason() {
    let lines = reply_lines(&json!({"tempo": 130, "ok": true, "tracks": [{"id": "trk-2"}], "tags": ["a", "b"], "empty": {}}), 40);
    assert!(lines.contains(&"tempo: 130".to_string()) && lines.contains(&"ok: yes".to_string()) && lines.contains(&"tags: a, b".to_string()), "{lines:?}");
    assert!(lines.iter().any(|l| l.trim() == "id: trk-2"), "{lines:?}");
    assert_eq!(reply_lines(&json!({"a": [1, 2, 3], "b": 1, "c": 2}), 2).len(), 3, "bounded, the rest said");
    assert_eq!(refusal("not_found", "no track trk-1 (the song has 5)"), "not found: no track trk-1 (the song has 5) (not_found)");
}

#[test]
fn the_catalogue_groups_and_searches_the_engines_commands() {
    let cat = Catalog::parse(&json!({"commands": [
        {"id": "transport.set_tempo", "group": "transport", "description": "Set the tempo", "mutating": true, "requires": [], "args_schema": {"type": "object"}, "result_schema": {}},
        {"id": "app.help", "group": "app", "description": "Open the manual", "mutating": false, "requires": ["display"], "args_schema": {"type": "object"}, "result_schema": {}},
        {"id": "transport.get_state", "group": "transport", "description": "Read the tempo and position", "mutating": false, "requires": [], "args_schema": {}, "result_schema": {}}]})).unwrap();
    assert_eq!(cat.groups, vec![("app".to_string(), 1), ("transport".to_string(), 2)]);
    assert_eq!(cat.search("tempo").iter().map(|c| c.id.as_str()).collect::<Vec<_>>(), vec!["transport.set_tempo", "transport.get_state"], "an id match first");
    assert!(cat.get("app.help").unwrap().requires_words().contains("display"));
    assert!(Catalog::parse(&json!({})).is_err());
}

/// Every chord of every lane is bound once: no two actions share a chord, and the key event each chord
/// stands for reaches its own action (none is shadowed by an earlier one).
#[test]
fn every_shortcut_across_the_lanes_is_unique_and_reaches_its_action() {
    use crate::command::{ACTIONS, ChordKey, action_for_key};
    use rune::{Key, KeyEvent, Mods};
    let bound: Vec<_> = ACTIONS.iter().filter_map(|a| a.chord.map(|c| (a.id, c))).collect();
    for (i, (id, c)) in bound.iter().enumerate() {
        for (other, d) in &bound[i + 1..] {
            assert!(c != d, "{id} and {other} share {}", c.label());
        }
        let mac = cfg!(target_os = "macos");
        let mods = Mods { cmd: c.primary, ctrl: c.primary && !mac, logo: c.primary && mac, shift: c.shift, ..Mods::default() };
        let key = match c.key {
            ChordKey::Char(ch) if c.primary => Key::Command(ch),
            ChordKey::Char(ch) => Key::Text(if c.shift { ch.to_uppercase().to_string() } else { ch.to_string() }),
            ChordKey::Space => Key::Text(" ".into()),
            ChordKey::Delete => Key::Delete,
            ChordKey::Home => Key::Home,
            ChordKey::Left => Key::Left,
            ChordKey::Right => Key::Right,
            ChordKey::Escape => Key::Escape,
            ChordKey::Enter => Key::Enter,
            ChordKey::Up => Key::Up,
            ChordKey::Down => Key::Down,
            ChordKey::F(n) => Key::Function(n),
        };
        let hit = action_for_key(&KeyEvent { key, mods }).map(|a| a.id);
        assert_eq!(hit, Some(*id), "{} reaches {hit:?}, not {id}", c.label());
    }
    assert!(bound.len() >= 60, "{} chords", bound.len());
}

mod on_engine {
    use std::time::{Duration, Instant};

    use rune::{Key, Mods};
    use crate::arrange_tests::on_engine::{Rig, arrangement};
    use crate::command::Command;
    use crate::state::*;
    use crate::surface::*;
    use crate::surface_ui::SurfaceCmd;

    fn sc(c: SurfaceCmd) -> Command {
        Command::Surface(c)
    }
    fn rig() -> Rig {
        let mut r = Rig::new(arrangement());
        r.settle();
        r
    }
    /// Open a command's form once the catalogue is read.
    fn pick(r: &mut Rig, id: &str) {
        r.run(sc(SurfaceCmd::Show(DockTab::Commands)));
        r.settle();
        r.run(sc(SurfaceCmd::Pick(id.into())));
        r.frames(2);
        assert_eq!(r.rt.state.surface_ui.cmd.as_deref(), Some(id), "status {:?}", r.rt.state.status);
    }
    fn set(r: &mut Rig, name: &str, v: &str) {
        r.run(sc(SurfaceCmd::Set(name.into(), v.into())));
    }
    fn send(r: &mut Rig) -> Option<Run> {
        r.run(sc(SurfaceCmd::Send));
        r.settle();
        let seq = r.rt.state.surface_ui.run?;
        r.rt.state.engine.surface().and_then(|v| v.run(seq)).cloned()
    }
    /// Every text and name shown in the elements whose key starts with `key`, their children included.
    fn text_of(r: &Rig, key: &str) -> String {
        let els = r.rt.elements();
        let roots: Vec<String> = els.iter().filter(|e| e.key.as_deref().is_some_and(|k| k.starts_with(key))).map(|e| e.path.clone()).collect();
        els.iter().filter(|e| roots.iter().any(|p| e.path.starts_with(p.as_str()))).flat_map(|e| [e.text.clone(), e.label.clone()]).flatten().collect::<Vec<_>>().join(" | ")
    }

    #[test]
    fn the_palette_finds_engine_commands_and_opens_their_form() {
        let mut r = rig();
        r.ctrl('k', false);
        r.settle();
        for c in "set_tempo".chars() {
            r.key(Key::Text(c.to_string()), Mods::default());
        }
        r.settle();
        assert!(r.rt.find("pal-cmd-transport.set_tempo").is_some(), "the engine's command is offered: {}", text_of(&r, "pal"));
        let note = text_of(&r, "palette-engine-note");
        assert!(note.contains("Engine commands") && note.contains("groups"), "{note}");
        r.key(Key::Enter, Mods::default());
        r.frames(2);
        assert!(r.rt.state.palette.is_none());
        assert_eq!(r.rt.state.surface_ui.cmd.as_deref(), Some("transport.set_tempo"));
        assert!(r.rt.state.show_dock && r.rt.state.dock_tab == DockTab::Commands);
        assert!(r.rt.find("form-bpm").is_some(), "a typed field for the argument");
        assert!(text_of(&r, "form-field-bpm").contains("required"), "{}", text_of(&r, "form-field-bpm"));
        assert_eq!(r.fe.count("control.commands_list"), 1, "read once, when first needed");
    }

    #[test]
    fn a_command_picked_before_the_catalogue_opens_and_replays_what_followed() {
        let mut r = rig();
        assert_eq!(r.fe.count("control.commands_list"), 0, "not read at start-up");
        r.run(sc(SurfaceCmd::Pick("transport.set_tempo".into())));
        set(&mut r, "bpm", "128");
        r.run(sc(SurfaceCmd::Send));
        r.settle();
        assert_eq!(r.rt.state.surface_ui.cmd.as_deref(), Some("transport.set_tempo"));
        assert_eq!(r.fe.project().tempo, 128, "the queued entry and Send ran once the form opened");
    }

    #[test]
    fn a_mutating_command_from_the_form_joins_the_history_and_the_store() {
        let mut r = rig();
        pick(&mut r, "transport.set_tempo");
        set(&mut r, "bpm", "133");
        let run = send(&mut r).expect("a run");
        assert!(matches!(run.state, RunState::Done(_)), "{run:?}");
        assert_eq!(r.fe.project().tempo, 133);
        let t0 = Instant::now();
        while r.rt.state.project.tempo != 133.0 {
            assert!(t0.elapsed() < Duration::from_secs(10), "the store follows the generic edit");
            r.frames(1);
        }
        assert!(text_of(&r, "form-reply").contains("133"), "the reply, structured: {}", text_of(&r, "form-reply"));
        let h = r.rt.state.engine.history().unwrap();
        assert!(h.can_undo && h.undo_label.as_deref().is_some_and(|l| l.contains("Set Tempo")), "Undo names the generic step: {h:?}");
        r.ctrl('z', false);
        r.settle();
        assert_eq!(r.fe.project().tempo, 120, "undone through the engine's journal");
        let t0 = Instant::now();
        while r.rt.state.project.tempo != 120.0 {
            assert!(t0.elapsed() < Duration::from_secs(10));
            r.frames(1);
        }
        // A structural command: the new track shows, as the store rereads what it changed.
        pick(&mut r, "track.add");
        set(&mut r, "type", "sample");
        set(&mut r, "name", "From the form");
        assert!(matches!(send(&mut r).unwrap().state, RunState::Done(_)));
        let t0 = Instant::now();
        while !r.rt.state.project.tracks.iter().any(|t| t.name == "From the form") {
            assert!(t0.elapsed() < Duration::from_secs(10), "the new track shows");
            r.frames(1);
        }
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
    }

    #[test]
    fn a_refused_value_is_not_sent_and_the_engines_refusal_is_shown() {
        let mut r = rig();
        pick(&mut r, "mixer.set_volume");
        set(&mut r, "channel", "ch-0");
        set(&mut r, "volume", "3");
        let before = r.fe.count("mixer.set_volume");
        r.run(sc(SurfaceCmd::Send));
        r.settle();
        assert_eq!(r.fe.count("mixer.set_volume"), before, "nothing is sent");
        assert!(text_of(&r, "form-error-volume").contains("outside 0..2"), "{}", text_of(&r, "form-error-volume"));
        assert!(text_of(&r, "form-problem").contains("refused before sending"));
        pick(&mut r, "track.rename");
        set(&mut r, "track", "trk-999");
        set(&mut r, "name", "x");
        let run = send(&mut r).unwrap();
        assert!(matches!(&run.state, RunState::Failed { kind, .. } if kind == "not_found"), "{run:?}");
        assert!(text_of(&r, "form-outcome-line").contains("not_found"), "the engine's kind and reason: {}", text_of(&r, "form-outcome-line"));
        // A command that needs a window this window does not stand in for says so, in the engine's words;
        // one it handles (W20) goes through the engine and is answered by this window.
        pick(&mut r, "window.tidy");
        let run = send(&mut r).unwrap();
        assert!(matches!(&run.state, RunState::Failed { kind, message } if kind == "requires" && message.contains("no main window")), "{run:?}");
        pick(&mut r, "window.get_state");
        let run = send(&mut r).unwrap();
        assert!(matches!(&run.state, RunState::Done(v) if v["editors"].is_array()), "{run:?}");
        pick(&mut r, "app.help");
        assert!(text_of(&r, "form-requires").contains("display"), "the declared need is said before sending");
    }

    #[test]
    fn id_fields_offer_the_projects_objects() {
        let mut r = rig();
        pick(&mut r, "track.rename");
        let a = r.track("A").id;
        let chip = format!("pick-track-trk-{a}");
        assert!(r.rt.find(&chip).is_some(), "the track is offered by name: {}", text_of(&r, "pick-track"));
        r.click(&chip, false);
        let i = r.rt.state.surface_ui.fields.iter().position(|f| f.name == "track").unwrap();
        assert_eq!(r.rt.state.surface_ui.texts[i].text, format!("trk-{a}"));
    }

    #[test]
    fn dedicated_commands_go_through_runes_own_paths() {
        let mut r = rig();
        r.run(Command::SetTempo(140.0));
        r.settle();
        pick(&mut r, "control.undo");
        let undos = r.fe.count("control.undo");
        r.run(sc(SurfaceCmd::Send));
        r.settle();
        assert_eq!(r.fe.count("control.undo"), undos + 1, "the UI's Undo ran");
        assert_eq!(r.rt.state.surface_ui.run, None, "not as a generic run");
        assert!(text_of(&r, "form-note").contains("Rune's own path"));
        assert_eq!(r.fe.project().tempo, 120);
    }

    #[test]
    fn a_long_command_blocks_neither_the_frames_nor_the_commands_connection() {
        let mut r = rig();
        pick(&mut r, "track.rename");
        let a = r.track("A").id;
        set(&mut r, "track", &format!("trk-{a}"));
        set(&mut r, "name", "Held");
        r.fe.hold_replies(Some("track.rename"));
        r.run(sc(SurfaceCmd::Send));
        r.frames(3);
        let seq = r.rt.state.surface_ui.run.unwrap();
        assert!(matches!(r.rt.state.engine.surface().unwrap().run(seq).unwrap().state, RunState::Running));
        let t0 = Instant::now();
        r.run(Command::SetTempo(141.0));
        while r.fe.project().tempo != 141 {
            assert!(t0.elapsed() < Duration::from_secs(5), "the commands connection answers while the run waits");
            r.frames(1);
        }
        assert!(text_of(&r, "form-outcome").contains("running"), "{}", text_of(&r, "form-outcome"));
        r.fe.hold_replies(None);
        r.fe.release_replies();
        r.settle();
        assert!(matches!(r.rt.state.engine.surface().unwrap().run(seq).unwrap().state, RunState::Done(_)));
    }

    #[test]
    fn the_tasks_panel_shows_and_cancels_the_engines_jobs() {
        let mut r = rig();
        let id = r.fe.add_task("index", "Index the library", true);
        r.run(sc(SurfaceCmd::Show(DockTab::Tasks)));
        r.settle();
        assert!(text_of(&r, &format!("task-{id}")).contains("Index the library: running"), "{}", text_of(&r, "task"));
        r.click(&format!("task-cancel-{id}"), false);
        r.settle();
        assert_eq!(r.fe.tasks(), vec![(id, "cancelled".to_string())]);
        r.settle();
        assert!(r.rt.find(&format!("task-cancel-{id}")).is_none(), "an ended task offers no Cancel");
        // app.tasks' list (string ids) cancels through app.task_cancel.
        let other = r.fe.add_task("library_scan", "Scan the library", true);
        let key = format!("apptask-cancel-library-scan-{other}");
        let t0 = Instant::now();
        while r.rt.find(&key).is_none() {
            assert!(t0.elapsed() < Duration::from_secs(5), "the panel follows the engine's list (read every 500 ms while shown)");
            r.frames(1);
        }
        r.click(&format!("apptask-cancel-library-scan-{other}"), false);
        r.settle();
        assert!(r.fe.tasks().contains(&(other, "cancelled".to_string())), "{:?}", r.fe.tasks());
        assert_eq!(r.fe.count("app.task_cancel"), 1);
        r.click("tasks-clear", false);
        r.settle();
        assert!(r.fe.tasks().is_empty());
        r.settle();
        assert!(text_of(&r, "tasks-empty").contains("No background jobs"));
        // Hidden: nothing is read any more.
        r.run(Command::ShowMixer);
        r.settle();
        let n = r.fe.count("task.list");
        r.frames(40);
        std::thread::sleep(Duration::from_millis(600));
        r.frames(3);
        assert_eq!(r.fe.count("task.list"), n, "no reads while the panel is not shown");
    }

    #[test]
    fn the_undo_history_lists_the_record_and_undoes_to_a_row() {
        let mut r = rig();
        for bpm in [121.0, 122.0, 123.0] {
            r.run(Command::SetTempo(bpm));
            r.settle();
        }
        r.run(sc(SurfaceCmd::Show(DockTab::History)));
        r.settle();
        assert!(text_of(&r, "history-depth").contains("3 step(s) to undo"), "{}", text_of(&r, "history-depth"));
        assert!(text_of(&r, "history-row-0").contains("Transport: Set Tempo"), "{}", text_of(&r, "history-row"));
        r.click("history-row-1", false);
        r.click("history-jump", false);
        r.settle();
        let req = r.fe.requests().into_iter().rfind(|q| q["cmd"] == "control.history_jump").expect("a jump");
        assert_eq!(req["args"]["steps"], -2, "the row and every newer one");
        assert_eq!(r.fe.project().tempo, 121);
        r.settle();
        let h = r.rt.state.engine.history().unwrap();
        assert!(h.undo_label.as_deref() == Some("the engine's last step") && h.can_undo, "after a jump Undo goes one engine step at a time: {h:?}");
        // The limits: typed, checked, sent.
        r.rt.update(|s, _| s.surface_ui.limit_steps = rune::TextEdit::new("50"));
        r.click("history-apply", false);
        r.settle();
        assert!(text_of(&r, "history-limits-now").contains("50 steps"), "{}", text_of(&r, "history-limits-now"));
        r.rt.update(|s, _| s.surface_ui.limit_steps = rune::TextEdit::new("0"));
        let n = r.fe.count("control.set_undo_depth");
        r.click("history-apply", false);
        r.settle();
        assert_eq!(r.fe.count("control.set_undo_depth"), n, "a refused limit is not sent");
        assert!(r.rt.state.status.contains("not clamped"), "{}", r.rt.state.status);
    }

    #[test]
    fn workflows_record_run_resume_and_remove() {
        let mut r = rig();
        r.run(sc(SurfaceCmd::Show(DockTab::Workflows)));
        r.settle();
        r.rt.update(|s, _| s.surface_ui.wf_name = rune::TextEdit::new("faster"));
        r.click("wf-record", false);
        r.settle();
        assert!(text_of(&r, "workflows-recording").contains("faster"), "{}", text_of(&r, "workflows"));
        r.run(Command::SetTempo(150.0));
        r.settle();
        r.click("wf-stop", false);
        r.settle();
        assert!(text_of(&r, "wf-faster").contains("transport.set_tempo"), "{}", text_of(&r, "wf-"));
        r.run(Command::SetTempo(120.0));
        r.settle();
        r.click("wf-run-faster", false);
        r.settle();
        assert_eq!(r.fe.project().tempo, 150, "the workflow's step ran in the engine");
        assert!(text_of(&r, "workflows-outcome").contains("finished"), "{}", text_of(&r, "workflows-outcome"));
        // New Workflow through the generic form, with a failing second step: Skip finishes it.
        r.click("wf-new", false);
        r.settle();
        assert_eq!(r.rt.state.surface_ui.cmd.as_deref(), Some("workflow.save"));
        set(&mut r, "name", "broken");
        set(&mut r, "steps", r#"[{"command": "transport.set_tempo", "args": {"bpm": 99}}, {"command": "track.rename", "args": {"track": "trk-999", "name": "x"}}]"#);
        assert!(matches!(send(&mut r).unwrap().state, RunState::Done(_)));
        r.run(sc(SurfaceCmd::Show(DockTab::Workflows)));
        r.settle();
        r.click("wf-run-broken", false);
        r.settle();
        assert!(text_of(&r, "workflows-outcome").contains("stopped at step 2"), "{}", text_of(&r, "workflows-outcome"));
        r.click("wf-skip", false);
        r.settle();
        assert!(text_of(&r, "workflows-outcome").contains("finished"), "{}", text_of(&r, "workflows-outcome"));
        // Remove asks first.
        r.click("wf-remove-broken", false);
        assert!(r.rt.find("wf-confirm").is_some());
        r.click("wf-confirm-yes", false);
        r.settle();
        assert!(r.rt.find("wf-broken").is_none() && r.rt.find("wf-faster").is_some());
        r.click("chip-wf-scope-project", false);
        r.settle();
        assert!(text_of(&r, "workflows-empty").contains("No saved workflows"), "the project's library is its own");
    }

    /// The generic form and the desk panels (W3) never disagree: a desk command sent from the form
    /// refreshes the Routing panel's read of it.
    #[test]
    fn a_desk_command_from_the_form_refreshes_the_desk_panel() {
        let mut r = rig();
        let read = |r: &mut Rig, cmd: &str| r.rt.state.engine.desk().and_then(|d| d.get(cmd, &serde_json::json!({}))).and_then(|v| v["mode"].as_str().map(String::from));
        r.run(Command::Desk(crate::desk::DeskCmd::Show(false)));
        r.settle();
        assert_eq!(read(&mut r, "mixer.solo_mode").as_deref(), Some("exclusive"));
        assert_eq!(read(&mut r, "mixer.listen_mode").as_deref(), Some("afl"));
        // A journalled command (its project_changed event rereads the panel) and an interface-state one
        // the engine announces with no event (the form's answer rereads it).
        pick(&mut r, "mixer.listen_mode");
        set(&mut r, "mode", "pfl");
        assert!(matches!(send(&mut r).unwrap().state, RunState::Done(_)));
        r.run(Command::Desk(crate::desk::DeskCmd::Show(false)));
        r.settle();
        assert_eq!(read(&mut r, "mixer.listen_mode").as_deref(), Some("pfl"), "reread with no event: the form's answer");
        pick(&mut r, "mixer.solo_mode");
        set(&mut r, "mode", "additive");
        assert!(matches!(send(&mut r).unwrap().state, RunState::Done(_)));
        r.run(Command::Desk(crate::desk::DeskCmd::Show(false)));
        r.settle();
        assert_eq!(read(&mut r, "mixer.solo_mode").as_deref(), Some("additive"), "the panel reread what the form changed");
    }

    /// With an engine the dock has twenty-five tabs (every lane's: W5 Project, W7 four, W11 Tools, W12 Studio, W10 Manual, Clock, Track Manager and Library): at the minimum window size and each
    /// display scale the strip scrolls, Right reaches every tab from the first, each focused tab is
    /// scrolled fully into view inside the window, and the hide button stays where it is.
    #[test]
    fn every_dock_tab_is_reachable_at_the_minimum_window_with_an_engine() {
        for scale in [1.0f32, 1.5, 2.0] {
            let mut r = rig();
            r.rt = {
                let app = std::mem::replace(&mut r.rt.state, crate::state::App::new());
                let mut rt = rune::Runtime::new(app, crate::ui::view, (1100.0, 640.0), rune::Env { system_dark: true, scale });
                rt.on_key = Some(crate::on_key);
                rt.poll = Some(crate::poll);
                rt
            };
            r.rt.update(|s, _| {
                s.show_dock = true;
                s.dock_tab = DockTab::Mixer;
            });
            r.settle();
            let tabs: Vec<String> = r.rt.elements().into_iter().filter(|e| e.role == "tab").filter_map(|e| e.key).collect();
            assert_eq!(tabs.len(), 28, "{tabs:?}"); // wave 3: + Tools (W11) + Studio (W12) + Manual, Large Clock, Track Manager, Library (W10); wave 4: + Lists, Notes, Workspace (W16)
            let hide = r.rt.presented("dock-hide").unwrap().0;
            r.rt.update(|_, tx| tx.focus("tab-mixer", true));
            r.frames(2);
            let mut seen = vec!["tab-mixer".to_string()];
            for _ in 1..tabs.len() {
                r.key(Key::Right, Mods::default());
                r.frames(2);
                let f = crate::a11y_tests::focused(&r.rt).unwrap_or_default();
                let at = r.rt.presented(&f).map(|p| p.0).unwrap_or_else(|| panic!("{f} not presented at {scale}x"));
                let strip = r.rt.presented("dock-tabs").unwrap().0;
                // Scroll positions land on whole pixels; an edge may sit up to 2 px past the strip's.
                assert!(at[0] >= strip[0] - 2.0 && at[0] + at[2] <= strip[0] + strip[2] + 2.0 && at[0] + at[2] <= 1100.5, "{f} at {at:?} outside the strip {strip:?} at {scale}x");
                seen.push(f);
            }
            seen.sort();
            seen.dedup();
            assert_eq!(seen.len(), tabs.len(), "every tab reached at {scale}x: {seen:?}");
            let after = r.rt.presented("dock-hide").unwrap().0;
            assert!((after[0] - hide[0]).abs() < 0.5 && after[0] + after[2] <= 1100.5, "the hide button stays in place at {scale}x");
        }
    }

    #[test]
    fn the_shell_panels_name_every_control_and_reach_the_window_menu() {
        let mut r = rig();
        r.run(Command::OpenMenu(MenuId::Window));
        r.frames(3);
        for id in ["window.commands", "window.tasks", "window.undo_history", "window.workflows", "window.cpu"] {
            assert!(r.rt.find(&format!("mi-{id}")).is_some(), "{id} in the Window menu");
        }
        r.run(Command::CloseOverlays);
        let _ = r.fe.add_task("index", "Index", true);
        pick(&mut r, "workflow.save");
        let mut all = crate::a11y_tests::violations(&r.rt, "commands");
        for tab in [DockTab::Tasks, DockTab::History, DockTab::Workflows, DockTab::Cpu] {
            r.run(sc(SurfaceCmd::Show(tab)));
            r.settle();
            all.extend(crate::a11y_tests::violations(&r.rt, &format!("{tab:?}")));
        }
        assert!(text_of(&r, "cpu-line").contains("Engine"), "{}", text_of(&r, "cpu"));
        let regions: Vec<_> = crate::a11y_tests::tree_nodes(&r.rt).into_iter().filter(|n| n["key"] == "cpu-panel").collect();
        assert_eq!(regions.len(), 1, "each panel is a named region");
        assert!(all.is_empty(), "{all:#?}");
    }
}
