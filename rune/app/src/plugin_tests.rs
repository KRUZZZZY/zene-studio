//! Plug-in editors and parameters (Q050-515), headless, against the in-process fake engine: an
//! instrument's and an effect's parameters (read, stepped, typed, switched, dragged as one undo
//! step, refused), values that follow another client and a plug-in's own window (which sends no
//! event), the editor lifecycle (open beside Rune or on top, bring to front, close, closed from its
//! window, closed with its device, refused, unavailable, a parent the engine cannot find) and the
//! accessibility tree. The real-engine version is `real_plugin_tests.rs`.

#[cfg(not(unix))]
#[test]
fn plugin_ui_tests_skipped_on_this_platform() {
    eprintln!("SKIPPED: the plug-in UI tests need the unix-socket transport; Windows is Q050-524");
}

#[cfg(unix)]
mod unix {
    use std::sync::Mutex;
    use std::time::{Duration, Instant};

    use rune::{Key, Mods};
    use serde_json::json;
    use zene_link::fake::mixer::instrument;
    use zene_link::fake::project::FProject;

    use crate::arrange_tests::unix::{Rig, collect};
    use crate::command::Command;
    use crate::plugins::{NativeWindow, PluginCmd, native_window, set_native_window};

    /// The native-window record is process-wide: tests that open editors take turns.
    static WINDOW: Mutex<()> = Mutex::new(());

    /// Lead (TripleOscillator, a built-in instrument) and Keys (a hosted VST3 instrument), each on a
    /// channel of its own; Lead's channel carries the hosted CLAP gain (fx) once `rig` loads it.
    fn song() -> FProject {
        let names: Vec<String> = ["Lead", "Keys"].iter().map(|s| s.to_string()).collect();
        let mut p = FProject::with_tracks(&names, 120);
        let (lead, keys) = (p.tracks[0].id.clone(), p.tracks[1].id.clone());
        p.instruments.insert(lead, instrument("tripleoscillator"));
        p.instruments.insert(keys, instrument("vst3instrument"));
        p.modified = false;
        p
    }

    struct T {
        r: Rig,
        lead: String,
        keys: String,
    }

    fn rig() -> T {
        let mut r = Rig::new(song());
        r.settle();
        let lead = format!("trk-{}", r.track("Lead").id);
        let keys = format!("trk-{}", r.track("Keys").id);
        let until = Instant::now();
        while r.rt.state.engine.plugins().is_none_or(|p| p.instruments.len() < 2) {
            r.frames(1);
            assert!(until.elapsed() < Duration::from_secs(10), "the instruments were never read");
        }
        T { r, lead, keys }
    }

    fn cmd(r: &mut Rig, c: PluginCmd) {
        r.run(Command::Plugin(c));
    }

    fn show(t: &mut T, track: &str, target: &str, plugin: &str) {
        let id = t.r.track(track).id;
        t.r.run(Command::SelectTrack(id));
        t.r.run(Command::ShowDevice(Some((target.to_string(), plugin.to_string()))));
        t.r.settle();
    }

    fn param(t: &T, target: &str, index: i64) -> f64 {
        t.r.fe.project().instruments[target].params[index as usize].value
    }

    fn ui_param(t: &T, target: &str, index: i64) -> f64 {
        t.r.rt.state.param_of(target, "inst", index).expect("the parameter").value
    }

    fn node(r: &Rig, key: &str) -> serde_json::Value {
        let tree = r.rt.accessibility_json();
        let mut out = Vec::new();
        collect(&tree, &mut out);
        out.into_iter().find(|n| n["key"] == key).cloned().unwrap_or_else(|| panic!("no node {key}"))
    }

    /// Scroll the inspector to `key` (as a person would) and click it.
    fn press(r: &mut Rig, key: &str) {
        let k = key.to_string();
        r.rt.update(move |_, tx| tx.scroll_into_view(k));
        r.frames(2);
        r.click(key, false);
    }

    fn until(r: &mut Rig, what: &str, f: impl Fn(&mut Rig) -> bool) {
        let t0 = Instant::now();
        while !f(r) {
            r.frames(1);
            assert!(t0.elapsed() < Duration::from_secs(10), "timed out waiting for {what}; status {}", r.rt.state.status);
        }
    }

    #[test]
    fn a_built_in_instruments_parameters_are_read_stepped_typed_and_switched() {
        let mut t = rig();
        let lead = t.lead.clone();
        show(&mut t, "Lead", &lead, "inst");
        // Shown as the engine reports them, in its own range and step.
        let v = node(&t.r, &format!("param-slider-{lead}-inst-0"));
        assert_eq!((v["role"].as_str(), v["value"].as_str()), (Some("slider"), Some("33")), "{v}");
        assert!(v["name"].as_str().unwrap().contains("Osc 1 volume of TripleOscillator"), "{v}");
        // A step from the keyboard on the focused slider: one engine step.
        t.r.rt.update(move |_, tx| tx.focus(format!("param-slider-{lead}-inst-0"), true));
        t.r.frames(1);
        t.r.key(Key::Right, Mods::default());
        t.r.settle();
        assert_eq!(param(&t, &t.lead, 0), 34.0);
        // Minus by pointer.
        press(&mut t.r, "fx-dec-inst-0");
        t.r.settle();
        assert_eq!(param(&t, &t.lead, 0), 33.0);
        // Typed: checked and never clamped; a refusal keeps the value and says why.
        let lead = t.lead.clone();
        cmd(&mut t.r, PluginCmd::Typed { target: lead.clone(), plugin: "inst".into(), index: 2, text: "-12".into() });
        t.r.settle();
        assert_eq!(param(&t, &t.lead, 2), -12.0);
        let sent = t.r.fe.count("plugin.param_set");
        cmd(&mut t.r, PluginCmd::Typed { target: lead.clone(), plugin: "inst".into(), index: 2, text: "30".into() });
        assert!(t.r.rt.state.status.contains("goes from -24 to 24"), "{}", t.r.rt.state.status);
        assert_eq!(t.r.fe.count("plugin.param_set"), sent, "a refused value is never sent");
        // The typed entry: press the value, type, Enter.
        press(&mut t.r, &format!("param-value-{lead}-inst-4"));
        assert_eq!(t.r.rt.state.plugins.editing, Some((lead.clone(), "inst".into(), 4)));
        t.r.rt.state.plugins.edit = rune::TextEdit::new("120");
        let submitted = t.r.rt.state.typed_param(&lead, "inst", 4, "120");
        t.r.settle();
        assert!(submitted && param(&t, &t.lead, 4) == 120.0);
        // A switch, and a read-only parameter that only shows.
        press(&mut t.r, &format!("param-switch-{lead}-inst-5"));
        t.r.settle();
        assert_eq!(param(&t, &t.lead, 5), 1.0);
        assert!(node(&t.r, &format!("param-value-{lead}-inst-6"))["name"].as_str().unwrap().contains("read-only"));
        cmd(&mut t.r, PluginCmd::Typed { target: lead.clone(), plugin: "inst".into(), index: 6, text: "0.5".into() });
        assert!(t.r.rt.state.status.contains("read-only"), "{}", t.r.rt.state.status);
        // Undo walks back the switch, the typed value, the typed detune, the two steps.
        for _ in 0..5 {
            t.r.run(Command::Undo);
            t.r.settle();
        }
        let p = t.r.fe.project().instruments[&t.lead].params.iter().map(|x| x.value).collect::<Vec<_>>();
        assert_eq!(&p[..6], &[33.0, 0.0, 0.0, 0.0, 33.0, 0.0], "every step undone in the engine");
        assert_eq!(ui_param(&t, &t.lead, 4), 33.0, "the panel shows the engine's value after undo");
    }

    #[test]
    fn a_parameter_drag_streams_one_request_at_a_time_and_is_one_undo_step() {
        let mut t = rig();
        // The engine's 400 ms merge on a clock this test drives: the reply held below for 20
        // frames took more than 400 ms of wall time on the hosted macOS runner (8b2d014a65), which
        // made two engine steps; whether requests fall inside the window is said, not raced.
        t.r.fe.manual_merge_clock();
        let lead = t.lead.clone();
        show(&mut t, "Lead", &lead, "inst");
        let (x, y) = t.r.at(&format!("param-slider-{lead}-inst-0"));
        let sent0 = t.r.fe.count("plugin.param_set");
        t.r.fe.hold_replies(Some("plugin.param_set"));
        t.r.rt.pointer_move(x, y);
        t.r.rt.pointer_down(x, y);
        for i in 1..=20 {
            t.r.rt.pointer_move(x + i as f32 * 2.0, y);
            t.r.frames(1);
        }
        let during = t.r.fe.count("plugin.param_set") - sent0;
        assert_eq!(during, 1, "one request in flight while its answer is held; newer values wait");
        let shown = t.r.rt.state.plugins.drag.as_ref().map(|d| d.value).unwrap();
        assert!(shown > 33.0, "the drag's value shows at once: {shown}");
        t.r.fe.release_replies();
        t.r.fe.hold_replies(None);
        t.r.frames(3);
        t.r.rt.pointer_up(x + 40.0, y);
        t.r.settle();
        let last = t.r.rt.state.plugins.drag.is_none();
        assert!(last, "the drag ended");
        let engine = param(&t, &t.lead, 0);
        assert_eq!(ui_param(&t, &t.lead, 0), engine, "the panel shows the engine's final value");
        assert!(engine > 33.0);
        assert!(t.r.fe.count("plugin.param_set") - sent0 < 20, "coalesced: fewer requests than moves");
        assert_eq!(t.r.rt.state.undo.len(), 1, "one UI step");
        assert_eq!(t.r.fe.undo_depth(), 1, "one engine undo step (the engine merges the run)");
        t.r.run(Command::Undo);
        t.r.settle();
        assert_eq!(param(&t, &t.lead, 0), 33.0, "one Undo restores the value from before the drag");
    }

    /// A reply that comes after the engine's merge window (a busy engine, a slow machine) splits
    /// the drag into two engine steps, as the real engine does; the UI still has ONE step and one
    /// Undo unwinds both (the history counts the commands the step sent: `zene_history.rs`).
    #[test]
    fn a_drag_whose_reply_comes_after_the_merge_window_is_still_one_undo() {
        let mut t = rig();
        t.r.fe.manual_merge_clock();
        let lead = t.lead.clone();
        show(&mut t, "Lead", &lead, "inst");
        let (x, y) = t.r.at(&format!("param-slider-{lead}-inst-0"));
        t.r.fe.hold_replies(Some("plugin.param_set"));
        t.r.rt.pointer_move(x, y);
        t.r.rt.pointer_down(x, y);
        for i in 1..=10 {
            t.r.rt.pointer_move(x + i as f32 * 2.0, y);
            t.r.frames(1);
        }
        t.r.fe.advance_merge_clock(zene_link::fake::MERGE_WINDOW + std::time::Duration::from_millis(50));
        t.r.fe.release_replies();
        t.r.fe.hold_replies(None);
        for i in 11..=20 {
            t.r.rt.pointer_move(x + i as f32 * 2.0, y);
            t.r.frames(1);
        }
        t.r.rt.pointer_up(x + 40.0, y);
        t.r.settle();
        let after = param(&t, &t.lead, 0);
        assert!(after > 33.0);
        assert_eq!(t.r.fe.undo_depth(), 2, "the engine journalled two steps: its merge window closed while a reply was out");
        assert_eq!(t.r.rt.state.undo.len(), 1, "one UI step");
        t.r.run(Command::Undo);
        t.r.settle();
        assert_eq!(param(&t, &t.lead, 0), 33.0, "one Undo restores the value from before the drag");
        assert_eq!(t.r.fe.undo_depth(), 0, "both engine steps were unwound");
        t.r.run(Command::Redo);
        t.r.settle();
        assert_eq!(param(&t, &t.lead, 0), after, "one Redo replays both");
    }

    /// A drag held still longer than the merge window stays one engine step: the value is sent
    /// again inside the window (`zene_plugins::RESEND`), as the mixer's fader does (`keep_run`).
    #[test]
    fn a_drag_held_still_past_the_merge_window_stays_one_engine_step() {
        let mut t = rig();
        t.r.fe.manual_merge_clock();
        let lead = t.lead.clone();
        show(&mut t, "Lead", &lead, "inst");
        let (x, y) = t.r.at(&format!("param-slider-{lead}-inst-0"));
        t.r.rt.pointer_move(x, y);
        t.r.rt.pointer_down(x, y);
        t.r.rt.pointer_move(x + 20.0, y);
        t.r.frames(2);
        // Held still: each resend is waited for (bounded), then the engine's clock moves on by
        // more than half the window, so without the resends the run would have ended.
        for round in 0..3 {
            let before = t.r.fe.count("plugin.param_set");
            let t0 = std::time::Instant::now();
            while t.r.fe.count("plugin.param_set") == before {
                assert!(t0.elapsed() < std::time::Duration::from_secs(5), "round {round}: the held value was not sent again");
                t.r.frames(1);
            }
            t.r.fe.advance_merge_clock(std::time::Duration::from_millis(300));
        }
        t.r.rt.pointer_up(x + 20.0, y);
        t.r.settle();
        assert_eq!(t.r.fe.undo_depth(), 1, "900 ms on the engine's clock and still one step");
        t.r.run(Command::Undo);
        t.r.settle();
        assert_eq!(param(&t, &t.lead, 0), 33.0);
    }

    #[test]
    fn values_follow_another_client_and_a_plugins_own_window_only_while_it_is_open() {
        let _w = WINDOW.lock().unwrap_or_else(|e| e.into_inner());
        set_native_window(NativeWindow::default());
        let mut t = rig();
        let keys = t.keys.clone();
        show(&mut t, "Keys", &keys, "inst");
        // Another control client: its event rereads the device.
        t.r.fe.apply("plugin.param_set", json!({"target": keys, "plugin": "inst", "index": 0, "value": 0.8})).unwrap();
        until(&mut t.r, "another client's value", |r| r.rt.state.param_of(&keys, "inst", 0).is_some_and(|p| p.value == 0.8));
        // The plug-in's own window sends no event: with no editor open nothing rereads it.
        let reads0 = t.r.fe.count("dsp.get_state");
        t.r.fe.set_param_silently(&keys, "inst", 0, 0.3);
        t.r.frames(40);
        assert_eq!(ui_param(&t, &keys, 0), 0.8, "no editor open: no polling");
        assert_eq!(t.r.fe.count("dsp.get_state"), reads0, "idle: no reads");
        cmd(&mut t.r, PluginCmd::OpenEditor { target: keys.clone(), plugin: "inst".into() });
        until(&mut t.r, "the value changed in the editor", |r| r.rt.state.param_of(&keys, "inst", 0).is_some_and(|p| p.value == 0.3));
        let t0 = Instant::now();
        let reads1 = t.r.fe.count("dsp.get_state");
        while t0.elapsed() < Duration::from_millis(1600) {
            t.r.frames(1);
        }
        let rate = (t.r.fe.count("dsp.get_state") - reads1) as f64 / t0.elapsed().as_secs_f64();
        assert!(rate <= 2.5, "bounded polling while open: {rate:.2} reads/s");
        cmd(&mut t.r, PluginCmd::CloseEditor { target: keys.clone(), plugin: "inst".into() });
        t.r.settle();
        let reads2 = t.r.fe.count("dsp.get_state");
        t.r.frames(60);
        assert_eq!(t.r.fe.count("dsp.get_state"), reads2, "closed: polling stops");
    }

    #[test]
    fn an_editor_opens_beside_rune_comes_to_the_front_and_closes_every_way() {
        let _w = WINDOW.lock().unwrap_or_else(|e| e.into_inner());
        set_native_window(NativeWindow { expected: true, x11: Some(0x2a0_0007), other: None });
        let mut t = rig();
        let keys = t.keys.clone();
        show(&mut t, "Keys", &keys, "inst");
        press(&mut t.r, "editor-open-inst");
        t.r.settle();
        let open = t.r.fe.editors();
        assert_eq!(open.len(), 1);
        assert_eq!((open[0].parent, open[0].on_top), (Some(0x2a0_0007), false), "transient for Rune's X11 window");
        assert!(node(&t.r, "editor-state-inst")["name"].as_str().unwrap().contains("kept above Rune's window"));
        // Bring to front: the same placement, the same window (the engine raises it).
        press(&mut t.r, "editor-open-inst");
        t.r.settle();
        assert_eq!(t.r.fe.editors(), open, "brought forward, not reopened");
        assert_eq!(t.r.fe.count("plugin.editor_open"), 2);
        // Closed from its own window: the event says so.
        assert!(t.r.fe.close_editor_from_window(&keys, "inst"));
        until(&mut t.r, "the closed event", |r| r.rt.state.engine.plugins().is_some_and(|p| p.open.is_empty()));
        t.r.frames(2);
        assert!(node(&t.r, "editor-state-inst")["name"].as_str().unwrap().contains("Closed from its own window"));
        // Reopened, closed by the button.
        press(&mut t.r, "editor-open-inst");
        t.r.settle();
        press(&mut t.r, "editor-close-inst");
        t.r.settle();
        assert!(t.r.fe.editors().is_empty());
        // Without an X11 window of Rune's (native Wayland, Windows, macOS): on top instead.
        set_native_window(NativeWindow { expected: true, x11: None, other: Some("Wayland") });
        press(&mut t.r, "editor-open-inst");
        t.r.settle();
        assert_eq!((t.r.fe.editors()[0].parent, t.r.fe.editors()[0].on_top), (None, true));
        assert!(node(&t.r, "editor-state-inst")["name"].as_str().unwrap().contains("on top of every window"));
        press(&mut t.r, "editor-close-inst");
        t.r.settle();
        // A parent the engine cannot find on its display: retried on top, said.
        set_native_window(NativeWindow { expected: true, x11: Some(0x77), other: None });
        t.r.fe.dead_window(0x77);
        cmd(&mut t.r, PluginCmd::OpenEditor { target: keys.clone(), plugin: "inst".into() });
        t.r.settle();
        assert_eq!((t.r.fe.editors()[0].parent, t.r.fe.editors()[0].on_top), (None, true));
        assert!(t.r.rt.state.status.contains("on top of every window instead"), "{}", t.r.rt.state.status);
        set_native_window(NativeWindow::default());
        assert_eq!(native_window(), NativeWindow::default());
    }

    #[test]
    fn an_editor_asked_before_runes_window_exists_waits_for_its_id() {
        let _w = WINDOW.lock().unwrap_or_else(|e| e.into_inner());
        // A command script runs before the window is made: the open waits for the window's id.
        set_native_window(NativeWindow { expected: true, x11: None, other: None });
        let mut t = rig();
        let keys = t.keys.clone();
        t.r.run(Command::Plugin(PluginCmd::OpenEditor { target: keys.clone(), plugin: "inst".into() }));
        t.r.frames(10);
        assert_eq!(t.r.fe.count("plugin.editor_open"), 0, "nothing sent before the window's id is known");
        assert!(t.r.rt.state.status.contains("once Rune's window is up"), "{}", t.r.rt.state.status);
        set_native_window(NativeWindow { expected: true, x11: Some(0x3c0_0003), other: None });
        until(&mut t.r, "the deferred open", |r| r.fe.editors().len() == 1);
        assert_eq!(t.r.fe.editors()[0].parent, Some(0x3c0_0003), "placed beside the window once it exists");
        set_native_window(NativeWindow::default());
    }

    #[test]
    fn editors_closed_with_their_device_refused_or_unavailable_are_said() {
        let _w = WINDOW.lock().unwrap_or_else(|e| e.into_inner());
        set_native_window(NativeWindow::default());
        let mut t = rig();
        let lead = t.lead.clone();
        // A hosted CLAP effect on Lead's track: its editor opens, and goes with the device.
        let fx = t.r.fe.apply("plugin.load", json!({"target": lead, "device": "dev-13"})).unwrap()["id"].as_str().unwrap().to_string();
        t.r.settle();
        show(&mut t, "Lead", &lead, &fx);
        press(&mut t.r, &format!("editor-open-{fx}"));
        t.r.settle();
        assert_eq!(t.r.fe.editors().len(), 1, "status {}; at {:?}; requests {}", t.r.rt.state.status, t.r.rt.find(&format!("editor-open-{fx}")), t.r.fe.count("plugin.editor_open"));
        t.r.run(Command::RemoveEffect { target: lead.clone(), plugin: fx.clone() });
        until(&mut t.r, "the host close", |r| r.rt.state.engine.plugins().is_some_and(|p| p.open.is_empty() && p.note(&lead, &fx).is_some()));
        assert!(t.r.rt.state.engine.plugins().unwrap().note(&lead, &fx).unwrap().contains("device or the project"));
        // A built-in has no editor of its own: the engine's reason is shown.
        show(&mut t, "Lead", &lead, "inst");
        press(&mut t.r, "editor-open-inst");
        t.r.settle();
        assert!(node(&t.r, "editor-state-inst")["name"].as_str().unwrap().contains("no editor of its own"), "{}", node(&t.r, "editor-state-inst"));
        assert!(t.r.rt.state.status.contains("did not open"), "{}", t.r.rt.state.status);
        // An engine without editors (zene --engine, no --editors): said, nothing sent.
        t.r.fe.set_editors(Some("zene --engine started without --editors"));
        cmd(&mut t.r, PluginCmd::Refresh);
        t.r.settle();
        let opens = t.r.fe.count("plugin.editor_open");
        cmd(&mut t.r, PluginCmd::OpenEditor { target: lead.clone(), plugin: "inst".into() });
        assert!(t.r.rt.state.status.contains("--engine-editors"), "{}", t.r.rt.state.status);
        assert_eq!(t.r.fe.count("plugin.editor_open"), opens);
        t.r.frames(2);
        assert!(node(&t.r, "editor-off-inst")["name"].as_str().unwrap().contains("started without --editors"));
    }

    #[test]
    fn a_long_parameter_list_is_filtered_by_name_and_every_control_is_named() {
        let mut t = rig();
        let lead = t.lead.clone();
        show(&mut t, "Lead", &lead, "inst");
        cmd(&mut t.r, PluginCmd::Filter("osc 2".into()));
        t.r.frames(2);
        assert!(t.r.rt.find(&format!("param-{lead}-inst-4")).is_some() && t.r.rt.find(&format!("param-{lead}-inst-0")).is_none(), "only Osc 2's parameters");
        cmd(&mut t.r, PluginCmd::Filter("nothing like it".into()));
        t.r.frames(2);
        assert!(t.r.rt.find(&format!("param-{lead}-inst-4")).is_none());
        cmd(&mut t.r, PluginCmd::Filter(String::new()));
        t.r.frames(2);
        let tree = t.r.rt.accessibility_json();
        let mut all = Vec::new();
        collect(&tree, &mut all);
        let unnamed: Vec<String> = all.iter().filter(|n| n["focusable"] == true && n["key"].as_str().is_some_and(|k| k.starts_with("param") || k.starts_with("editor") || k.starts_with("fx-") || k.starts_with("instrument"))).filter(|n| n["name"].as_str().is_none_or(str::is_empty)).map(|n| n["key"].to_string()).collect();
        assert!(unnamed.is_empty(), "unnamed focusable controls: {unnamed:?}");
        // The demo has no engine plug-ins and says so.
        let mut demo = crate::state::App::new();
        demo.run(Command::Plugin(PluginCmd::OpenEditor { target: "trk-1".into(), plugin: "inst".into() }));
        assert!(demo.status.contains("the demo"), "{}", demo.status);
    }
}
