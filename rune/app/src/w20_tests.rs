//! W20 against the in-process fake engine: this window as the engine's front end (each command it says
//! it answers is answered, and does what the answer says), its key map in the engine, its layouts.
//! The real-engine walk is `real_w20_tests.rs`.

use std::time::{Duration, Instant};

use rune::{Key, Mods};
use serde_json::{Value, json};

use crate::arrange_tests::on_engine::{Rig, arrangement};
use crate::command::{ACTIONS, Command, action};
use crate::front::{Attach, HANDLES};
use crate::prefs_cmd::PrefsCmd;
use crate::state::DockTab;
use crate::w16::W16Cmd;
use crate::ws::WsCmd;

fn go(r: &mut Rig) {
    r.settle();
    r.frames(3);
    r.settle();
}
fn attached() -> Rig {
    let mut r = Rig::new(arrangement());
    until(&mut r, "attached, with the key map read", |r| r.fe.front()["attached"] == true && r.rt.state.prefs.engine_keys.is_some());
    r
}
fn until(r: &mut Rig, what: &str, f: impl Fn(&mut Rig) -> bool) {
    let t0 = Instant::now();
    while !f(r) {
        assert!(t0.elapsed() < Duration::from_secs(20), "{what}");
        r.frames(1);
    }
}
/// Another client's call, answered by this window while it goes on drawing.
fn ask(r: &mut Rig, cmd: &str, args: Value) -> Result<Value, (String, String)> {
    let rx = r.fe.ask_front(cmd, args).unwrap_or_else(|| panic!("{cmd} is not handed to the window"));
    let t0 = Instant::now();
    loop {
        r.frames(1);
        if let Ok(a) = rx.try_recv() {
            go(r);
            return a;
        }
        assert!(t0.elapsed() < Duration::from_secs(5), "{cmd}: no answer in the engine's five seconds");
    }
}
fn ok(r: &mut Rig, cmd: &str, args: Value) -> Value {
    ask(r, cmd, args.clone()).unwrap_or_else(|e| panic!("{cmd} {args}: {e:?}"))
}
fn sent(r: &Rig, cmd: &str) -> Value {
    r.fe.requests().into_iter().rfind(|q| q["cmd"] == cmd).unwrap_or_else(|| panic!("no {cmd} sent"))["args"].clone()
}
fn chord(r: &Rig, id: &str) -> Option<String> {
    r.rt.state.prefs.keys().chord_of(id).map(|c| c.label())
}
fn prefs(r: &mut Rig, c: PrefsCmd) {
    r.run(Command::Prefs(c));
    go(r);
}
fn layout(r: &mut Rig, c: WsCmd) {
    r.run(Command::W16(W16Cmd::Ws(c)));
    go(r);
}

#[test]
fn every_command_the_window_says_it_answers_is_answered_and_done() {
    let mut r = attached();
    let state = r.fe.front();
    assert_eq!((&state["name"], state["handles"].as_array().unwrap().len(), state["actions"].as_array().unwrap().len()), (&json!("Rune"), HANDLES.len(), ACTIONS.len()));
    let mut done: Vec<&str> = Vec::new();
    let depth = r.fe.undo_depth();
    macro_rules! check {
        ($cmd:literal, $args:tt, $answer:expr, $state:expr) => {{
            done.push($cmd);
            let v = ok(&mut r, $cmd, json!($args));
            let answer: fn(&Value) -> bool = $answer;
            assert!(answer(&v), "{}: {v}", $cmd);
            let state: fn(&crate::state::App) -> bool = $state;
            assert!(state(&r.rt.state), "{}: the window did not do it", $cmd);
        }};
    }
    use crate::arrange_cmd::Tool;
    use crate::w10::{Tab, View};
    let tab = |r: &Rig| r.rt.state.dock_tab;
    check!("window.get_state", {}, |v| v["view"] == "arrange" && v["panels"].as_array().is_some_and(|p| p.iter().any(|x| x["id"] == "mixer")), |_| true);
    check!("window.set_view", {"view": "mix"}, |v| *v == json!({"changed": true, "view": "mix"}), |s| s.w10.view == View::Mix);
    check!("window.set_view", {"view": "arrange"}, |v| v["changed"] == true, |s| s.w10.view == View::Arrange);
    check!("window.toggle", {"editor": "launcher"}, |v| v["visible"] == true, |s| s.show_dock);
    check!("window.toggle", {"editor": "launcher"}, |v| v["visible"] == false, |s| !s.show_dock);
    let t = r.track("A").id;
    done.push("window.select");
    let v = ok(&mut r, "window.select", json!({"track": format!("trk-{t}")}));
    assert_eq!((v["track"].as_str(), r.rt.state.focus_track()), (Some(format!("trk-{t}").as_str()), Some(t)));
    check!("window.focus_panel", {"panel": "mixer"}, |v| v["panel"] == "mixer", |s| s.dock_tab == DockTab::Mixer && s.show_dock);
    check!("window.pin", {"panel": "browser"}, |v| v["pinned"] == true, |s| s.w10.pin_browser);
    check!("window.pin", {"panel": "browser", "pinned": false}, |v| v["pinned"] == false, |s| !s.w10.pin_browser);
    check!("window.fullscreen", {"enabled": true}, |v| v["fullscreen"] == true, |s| s.prefs.fullscreen);
    check!("window.fullscreen", {"enabled": false}, |v| v["changed"] == true, |s| !s.prefs.fullscreen);
    check!("window.stay_on_top", {}, |v| v["stay_on_top"] == true, |s| s.w10.on_top);
    check!("window.stay_on_top", {"enabled": false}, |v| v["stay_on_top"] == false, |s| !s.w10.on_top);
    check!("window.command_palette", {}, |v| v["shown"] == true, |s| s.palette.is_some());
    r.rt.update(|s, _| s.palette = None);
    check!("window.settings", {}, |v| v["shown"] == true, |s| s.prefs.open == Some(crate::prefs::Page::Settings));
    check!("window.shortcuts", {}, |v| v["entries"].as_i64() > Some(20), |s| s.prefs.open == Some(crate::prefs::Page::Shortcuts));
    check!("window.ask", {"question": "How do I record?"}, |v| v["shown"] == true, |s| s.prefs.open == Some(crate::prefs::Page::Help) && s.prefs.ask.text == "How do I record?");
    check!("app.about", {}, |v| v["shown"] == true, |s| s.prefs.open == Some(crate::prefs::Page::Help));
    prefs(&mut r, PrefsCmd::Close);
    check!("window.start_hub", {}, |v| v["shown"] == true, |s| s.show_dock && s.dock_tab == DockTab::Project);
    check!("window.undo_history", {}, |v| v["shown"] == true, |s| s.dock_tab == DockTab::History);
    check!("window.tempo_map", {}, |v| v["shown"] == true, |s| s.dock_tab == DockTab::Arrange);
    check!("window.modulators", {}, |v| v["shown"] == true, |s| s.dock_tab == DockTab::Devices && s.desk.choice("devices-view") == Some("control"));
    check!("window.livecode", {}, |v| v["shown"] == true, |s| s.dock_tab == DockTab::Studio);
    check!("collab.show_panel", {}, |v| v["shown"] == true, |s| s.dock_tab == DockTab::Studio);
    check!("window.large_clock", {}, |v| v["shown"] == true, |s| s.dock_tab == DockTab::W10(Tab::Clock));
    check!("window.tuner", {}, |v| v["shown"] == true, |s| matches!(s.dock_tab, DockTab::W4(_)));
    check!("window.tool_menu", {}, |v| v["entries"].as_array().is_some_and(|e| e.len() == 7), |s| s.w10.tool_menu);
    r.rt.update(|s, _| s.w10.tool_menu = false);
    check!("task.show", {"shown": true}, |v| v["shown"] == true, |s| s.dock_tab == DockTab::Tasks && s.show_dock);
    check!("app.help", {"topic": "quickstart"}, |v| v["topic"].is_string(), |s| s.dock_tab == DockTab::W10(Tab::Manual));
    check!("arrangement.set_tool", {"tool": "knife"}, |v| v["tool"] == "knife", |s| s.arr.tool == Tool::Knife);
    check!("arrangement.set_tool", {"tool": "select"}, |v| v["tool"] == "select", |s| s.arr.tool == Tool::Select);
    check!("arrangement.zoom", {"pixels_per_bar": 200}, |v| v["pixels_per_bar"] == 200.0, |s| s.ppb == 50.0);
    check!("arrangement.zoom", {"step": 2}, |v| v["previous_zoom"].is_i64(), |s| s.ppb > 50.0);
    check!("arrangement.zoom_back", {}, |v| v["pixels_per_bar"] == 200.0, |s| s.ppb == 50.0);
    check!("arrangement.zoom_forward", {}, |v| v["zoom"].is_i64(), |s| s.ppb > 50.0);
    check!("arrangement.zoom_toggle", {}, |v| v["zoom"].is_i64(), |_| true);
    check!("arrangement.scroll", {"position": 384}, |v| v["position"].is_i64(), |_| true);
    assert_eq!(r.fe.undo_depth(), depth, "what the window shows is no edit");
    // Two that edit: the command the user's own gesture sends, one undo step each.
    let clip = r.rt.state.project.clips.iter().find(|c| c.track == t).unwrap().clone();
    ok(&mut r, "window.select", json!({"clip": format!("clip-{}", clip.id)}));
    done.push("arrangement.nudge");
    ok(&mut r, "arrangement.nudge", json!({"direction": "right", "amount": 48}));
    assert_eq!((r.rt.state.project.clip(clip.id).unwrap().start - clip.start, r.fe.undo_depth()), (crate::model::TPB, depth + 1));
    ok(&mut r, "window.select", json!({"track": format!("trk-{t}")}));
    done.push("plugin.selected_load");
    ok(&mut r, "plugin.selected_load", json!({"device": "dev-10"}));
    assert_eq!(sent(&r, "plugin.load"), json!({"target": format!("trk-{t}"), "device": "dev-10"}));
    // The layouts, the tour and the scope have tests of their own; every other name on the list was asked here.
    let left: Vec<_> = HANDLES.iter().filter(|h| !done.contains(h) && !h.starts_with("window.layout_") && !["app.tour", "window.phase_scope"].contains(h)).collect();
    assert!(left.is_empty(), "claimed and not tried: {left:?}");
    let _ = tab(&r);
}

#[test]
fn a_request_it_cannot_carry_out_is_refused_with_the_reason_and_changes_nothing() {
    let mut r = attached();
    let view = |r: &Rig| (r.rt.state.dock_tab, r.rt.state.show_dock, r.rt.state.ppb, r.fe.undo_depth());
    let before = view(&r);
    for (cmd, args, kind, says) in [
        ("window.focus_panel", json!({"panel": "nowhere"}), "not_found", "Rune has no panel 'nowhere'"),
        ("window.toggle", json!({"editor": "automation"}), "not_found", "Rune has no 'automation' panel"),
        ("window.pin", json!({"panel": "mixer"}), "refused", "not 'mixer'"),
        ("window.select", json!({"clip": "clip-9999"}), "not_found", "no clip 'clip-9999'"),
        ("window.select", json!({"channel": "ch-77"}), "not_found", "ch-77"),
        ("arrangement.zoom", json!({"start": 96, "end": 48}), "invalid_args", "'end' must be after 'start'"),
        ("arrangement.zoom", json!({"fit": "selection"}), "refused", "nothing is selected"),
        ("arrangement.zoom_forward", json!({}), "refused", "nothing later"),
        ("arrangement.nudge", json!({"direction": "left"}), "refused", "no clip is selected"),
        ("app.help", json!({"topic": "no-such-section"}), "not_found", "no section"),
        ("window.layout_apply", json!({"name": "none"}), "not_found", "no saved layout 'none'"),
        ("window.layout_project_apply", json!({}), "not_found", "this project remembers no layout"),
    ] {
        let e = ask(&mut r, cmd, args.clone()).expect_err(cmd);
        assert!(e.0 == kind && e.1.contains(says), "{cmd} {args}: {e:?}");
    }
    assert_eq!(view(&r), before);
}

/// Every panel's id focuses a control inside that panel, and the state names it while it has the focus.
#[test]
fn every_panel_takes_the_focus_by_its_id() {
    let mut r = attached();
    // The panels that show a clip have no control without one.
    let riff = r.clip_at("Keys", 0).id;
    r.run(Command::OpenPianoRoll(riff));
    go(&mut r);
    let panels: Vec<String> = ok(&mut r, "window.get_state", json!({}))["panels"].as_array().unwrap().iter().map(|p| p["id"].as_str().unwrap().to_string()).collect();
    let mut lost = Vec::new();
    for id in &panels {
        assert_eq!(ok(&mut r, "window.focus_panel", json!({"panel": id}))["panel"], json!(id));
        assert!(r.rt.find(crate::front::region_of(id).unwrap()).is_some(), "{id}: its region is on screen");
        r.frames(35);
        let v = ok(&mut r, "window.get_state", json!({}));
        if v["focused"] != json!(id) {
            let els = r.rt.elements();
            let key = crate::front::region_of(id).unwrap();
            let inside = |mut i: usize| loop {
                if els[i].key.as_deref() == Some(key) {
                    return true;
                }
                match els[i].parent {
                    Some(p) => i = p,
                    None => return false,
                }
            };
            let on: Vec<_> = els.iter().enumerate().filter(|(i, e)| e.focusable && inside(*i)).map(|(_, e)| (e.key.clone(), e.role.clone(), e.visible)).take(3).collect();
            lost.push(format!("{id}: {on:?}"));
        }
        assert!(v["panels"].as_array().unwrap().iter().any(|p| p["id"] == *id && p["visible"] == true), "{id} shows");
    }
    // Take lanes and the sample editor have no control until a sample clip is open in them.
    lost.retain(|l| !(l.ends_with(": []") && (l.starts_with("takes") || l.starts_with("sample"))));
    assert!(lost.is_empty(), "the focus is not in {lost:?}");
}

#[test]
fn it_detaches_with_the_window_attaches_again_after_a_reconnect_and_waits_for_another_front_end() {
    let mut r = attached();
    r.fe.drop_connections();
    until(&mut r, "attached again on the new connection", |r| r.fe.count("interface.attach") >= 2 && r.fe.front()["attached"] == true && r.rt.state.engine.front_state().is_some_and(|f| f.attach == Attach::On));
    go(&mut r);
    assert_eq!(ok(&mut r, "window.get_state", json!({}))["view"], "arrange");
    // The app goes: the engine has no front end, and says so to the next caller.
    let Rig { rt, fe, .. } = r;
    drop(rt);
    let t0 = Instant::now();
    while fe.front()["attached"] == true {
        assert!(t0.elapsed() < Duration::from_secs(10), "detached with the window");
        std::thread::sleep(Duration::from_millis(5));
    }
    assert!(fe.ask_front("window.get_state", json!({})).is_none());
}

#[test]
fn the_key_map_is_the_engines_a_clash_asks_and_undo_brings_a_key_back() {
    let mut r = attached();
    let split = action("clip.split").unwrap();
    let own = split.chord.map(|c| c.label());
    assert_eq!(chord(&r, "clip.split"), own, "the defaults are this window's");
    let depth = r.fe.undo_depth();
    let k = |t: &str| crate::keymap::parse_chord(t).unwrap();
    prefs(&mut r, PrefsCmd::Bind("clip.split", Some(k("Primary+Shift+9"))));
    assert_eq!(sent(&r, "shortcuts.set"), json!({"id": "clip.split", "keys": "Ctrl+Shift+9"}));
    assert_eq!((chord(&r, "clip.split"), r.fe.undo_depth()), (Some(k("Primary+Shift+9").label()), depth + 1));
    assert!(r.rt.state.prefs.rune.keys.overrides.is_empty(), "nothing is kept twice");
    // Taken by another action: asked, then moved by the engine (`force`), one step.
    prefs(&mut r, PrefsCmd::Bind("transport.record", Some(k("Primary+Shift+9"))));
    assert!(r.rt.state.prefs.clash.is_some() && r.fe.count("shortcuts.set") == 1);
    prefs(&mut r, PrefsCmd::ClashReplace);
    assert_eq!((sent(&r, "shortcuts.set")["force"].as_bool(), chord(&r, "clip.split"), chord(&r, "transport.record"), r.fe.undo_depth()), (Some(true), None, Some(k("Primary+Shift+9").label()), depth + 2));
    r.run(Command::Undo);
    go(&mut r);
    assert_eq!(chord(&r, "clip.split"), Some(k("Primary+Shift+9").label()), "undo is the engine's and the map follows");
    // Another client's change, on this window's keys at once; the key itself works.
    r.fe.apply("shortcuts.set", json!({"id": "view.browser", "keys": "F9"})).unwrap();
    if action("view.browser").is_some() {
        go(&mut r);
        assert_eq!(chord(&r, "view.browser").as_deref(), Some("F9"));
        let shown = r.rt.state.show_browser;
        r.key(Key::Function(9), Mods::default());
        assert_ne!(r.rt.state.show_browser, shown, "F9 is the browser's key now");
    }
    // A key this window cannot bind stays the engine's, and is said.
    r.fe.apply("shortcuts.set", json!({"id": "clip.split", "keys": "Ctrl+Alt+K"})).unwrap();
    go(&mut r);
    assert_eq!((chord(&r, "clip.split"), r.rt.state.prefs.unused_keys.clone()), (None, vec![("clip.split".to_string(), "Ctrl+Alt+K".to_string())]));
    // The editor resets one, then all; another window's keys are left alone.
    prefs(&mut r, PrefsCmd::ResetKey("clip.split"));
    assert_eq!((sent(&r, "shortcuts.reset"), chord(&r, "clip.split")), (json!({"id": "clip.split", "scope": ""}), own.clone()));
    prefs(&mut r, PrefsCmd::Bind("clip.split", None));
    assert_eq!(chord(&r, "clip.split"), None);
    prefs(&mut r, PrefsCmd::ResetKeys);
    assert_eq!((chord(&r, "clip.split"), r.fe.project().w20.keys.len()), (own, 0));
    // A refusal is said in the engine's words, and the map stays the engine's.
    r.fe.refuse(Some("shortcuts.set"));
    prefs(&mut r, PrefsCmd::Bind("clip.split", Some(k("F8"))));
    assert!(r.rt.state.prefs.said.contains("the engine refused it: shortcuts.set is refused by the test"), "{}", r.rt.state.prefs.said);
    assert_ne!(chord(&r, "clip.split").as_deref(), Some("F8"));
}

#[test]
fn a_shipped_map_a_file_and_the_settings_files_own_keys_go_into_the_engines_map() {
    let mut r = attached();
    r.fe.apply("shortcuts.preset_apply", json!({"preset": "accessibility"})).unwrap();
    go(&mut r);
    assert_eq!(chord(&r, "transport.record"), crate::keymap::parse_chord("Primary+R").ok().map(|c| c.label()));
    assert_eq!(chord(&r, "help.commands"), crate::keymap::parse_chord("Primary+Shift+P").ok().map(|c| c.label()));
    // Export and import: the engine writes and reads the file.
    let file = std::env::temp_dir().join(format!("zr-w20-{}-keys.json", std::process::id()));
    let path = file.display().to_string();
    let p = path.clone();
    r.rt.update(move |s, _| s.prefs.path = rune::TextEdit::new(&p));
    prefs(&mut r, PrefsCmd::KeysExport);
    assert_eq!(sent(&r, "shortcuts.export"), json!({"file": path}));
    prefs(&mut r, PrefsCmd::ResetKeys);
    assert_eq!(chord(&r, "transport.record"), action("transport.record").unwrap().chord.map(|c| c.label()));
    prefs(&mut r, PrefsCmd::KeysImport);
    assert_eq!(chord(&r, "transport.record"), crate::keymap::parse_chord("Primary+R").ok().map(|c| c.label()));
    let _ = std::fs::remove_file(&file);
    // Keys the settings file held from before: moved once, and only forgotten when the engine has them.
    r.rt.update(|s, _| s.prefs.rune.keys.set("clip.split", crate::keymap::parse_chord("F7").ok()));
    r.fe.refuse(Some("shortcuts.import"));
    prefs(&mut r, PrefsCmd::KeysMove);
    assert_eq!(r.rt.state.prefs.rune.keys.overrides.len(), 1, "a refused move loses nothing: {}", r.rt.state.prefs.said);
    r.fe.refuse(None);
    prefs(&mut r, PrefsCmd::KeysMove);
    assert_eq!((chord(&r, "clip.split").as_deref(), r.rt.state.prefs.rune.keys.overrides.len()), (Some("F7"), 0));
}

#[test]
fn layouts_are_runes_own_kind_and_another_windows_is_never_applied_or_written_over() {
    let mut r = attached();
    r.fe.apply("window.layout_save", json!({"name": "Theirs", "kind": "other", "data": {"x": 1}})).unwrap();
    r.run(action("window.layouts_engine").unwrap().command.clone());
    go(&mut r);
    // Save this one, change the window, apply it back: by the panel, then by another client.
    r.rt.update(|s, _| {
        s.show_browser = false;
        s.show_inspector = true;
        s.w16.ws.layout_name = rune::TextEdit::new("Narrow");
    });
    let depth = r.fe.undo_depth();
    layout(&mut r, WsCmd::LayoutSave(None));
    let saved = sent(&r, "window.layout_save");
    assert_eq!((&saved["kind"], &saved["data"]["browser"], r.fe.undo_depth()), (&json!("rune"), &json!(false), depth + 1));
    r.rt.update(|s, _| {
        s.show_browser = true;
        s.show_inspector = false;
    });
    layout(&mut r, WsCmd::LayoutApply("Narrow".into()));
    assert!(!r.rt.state.show_browser && r.rt.state.show_inspector, "{}", r.rt.state.w16.ws.said);
    r.rt.update(|s, _| s.show_browser = true);
    let v = ok(&mut r, "window.layout_apply", json!({"name": "Narrow"}));
    assert!(v["kind"] == "rune" && v["state"]["panels"].is_array() && !r.rt.state.show_browser, "{v}");
    // Another front end's: refused to the user and to the client, and not written over.
    let e = ask(&mut r, "window.layout_apply", json!({"name": "Theirs"})).unwrap_err();
    assert!(e.0 == "refused" && e.1.contains("'other'"), "{e:?}");
    let n = r.fe.count("window.layout_save");
    layout(&mut r, WsCmd::LayoutSave(Some("Theirs".into())));
    assert_eq!(r.fe.count("window.layout_save"), n, "not sent: {}", r.rt.state.w16.ws.said);
    // The project's own layout comes on screen with its project, and goes with it.
    layout(&mut r, WsCmd::ProjectLayout("save"));
    assert_eq!(r.fe.apply("window.layout_list", json!({})).unwrap()["project_layout_kind"], "rune");
    let song = std::env::temp_dir().join(format!("zr-w20-{}-song.mmp", std::process::id()));
    r.fe.apply("project.save", json!({"path": song.display().to_string()})).unwrap();
    r.fe.apply("project.new", json!({})).unwrap();
    go(&mut r);
    r.rt.update(|s, _| s.show_browser = true);
    r.fe.apply("project.open", json!({"path": song.display().to_string()})).unwrap();
    until(&mut r, "the project's layout is on screen", |r| !r.rt.state.show_browser);
    r.fe.apply("project.new", json!({})).unwrap();
    until(&mut r, "the user's own is back for a project without one", |r| r.rt.state.show_browser);
    let _ = std::fs::remove_file(&song);
}

fn pv(r: &mut Rig, c: crate::previews::PvCmd) {
    r.run(Command::Preview(c));
    go(r);
}
fn text_at(r: &Rig, key: &str) -> String {
    r.rt.elements().into_iter().find(|e| e.key.as_deref() == Some(key)).unwrap_or_else(|| panic!("no {key}")).label.unwrap_or_default()
}

/// Every step of every tour of the engine is beside a control of this window that is on screen.
#[test]
fn the_guided_tours_play_beside_runes_own_controls() {
    use crate::previews::{PvCmd, tour_at};
    let mut r = attached();
    r.run(action("help.tours").unwrap().command.clone());
    go(&mut r);
    assert!(r.rt.find("tour-start-2").is_some(), "the engine's three tours are listed");
    r.click("tour-start-1", false);
    go(&mut r);
    assert_eq!(tour_at(&r.rt.state).map(|t| (t.0, t.1)), Some((1, 4)), "Mixing, step 1 of 4");
    pv(&mut r, PvCmd::TourClose);
    assert!(r.rt.find("tour-card").is_none());
    let t = r.track("A").id;
    r.run(Command::SelectTrack(t));
    for name in ["first-beat", "mixing", "recording"] {
        ok(&mut r, "app.tour", json!({"name": name}));
        let (_, n, _) = tour_at(&r.rt.state).unwrap();
        for i in 1..=n {
            let (at, _, key) = tour_at(&r.rt.state).unwrap();
            assert_eq!(at, i);
            let key = key.unwrap_or_else(|| panic!("{name} step {i} has no control here: {}", text_at(&r, "tour-here")));
            assert!(r.rt.find(key).is_some(), "{name} step {i}: {key} is on screen");
            let [x, y, w, h] = r.rt.presented("tour-card").expect("the card").0;
            assert!(x >= 0.0 && y >= 0.0 && x + w <= 1366.5 && y + h <= 768.5, "{name} step {i}: the card is inside the window: {x} {y} {w} {h}");
            assert_eq!(r.rt.elements().into_iter().find(|e| e.focused).and_then(|e| e.key).as_deref(), Some("tour-next"), "{name} step {i}: Enter goes on");
            pv(&mut r, PvCmd::Step(1));
        }
        assert!(tour_at(&r.rt.state).is_none(), "the last step's Done ends it");
    }
    let e = ask(&mut r, "app.tour", json!({"name": "nope"})).unwrap_err();
    assert_eq!(e, ("not_found".to_string(), "there is no tour 'nope'".to_string()));
    // Escape ends one.
    ok(&mut r, "app.tour", json!({"name": "mixing"}));
    r.key(Key::Escape, Mods::default());
    assert!(tour_at(&r.rt.state).is_none());
}

#[test]
fn the_phase_scope_follows_one_channel_and_stops_the_engines_tap_when_it_closes() {
    use crate::previews::PvCmd;
    let mut r = attached();
    let v = ok(&mut r, "window.phase_scope", json!({}));
    assert!(v["channel"].is_string() && r.rt.find("scope-card").is_some(), "the master when nothing is selected: {v}");
    until(&mut r, "the picture has frames", |r| text_at(r, "scope-picture").starts_with("Correlation +1.00"));
    let reads = r.fe.count("meter.scope");
    until(&mut r, "it goes on reading", |r| r.fe.count("meter.scope") > reads + 2);
    assert_eq!(sent(&r, "meter.scope")["channel"], v["channel"]);
    let e = ask(&mut r, "window.phase_scope", json!({"channel": "ch-999"})).unwrap_err();
    assert_eq!(e.0, "not_found");
    pv(&mut r, PvCmd::ScopeClose);
    assert_eq!((sent(&r, "meter.scope"), r.rt.find("scope-card").is_none()), (json!({}), true));
    let reads = r.fe.count("meter.scope");
    r.frames(20);
    assert_eq!(r.fe.count("meter.scope"), reads, "nothing is read while it is closed");
}

#[test]
fn the_video_lane_shows_pictures_along_a_clip_and_a_move_asks_for_none() {
    let mut r = attached();
    let file = std::env::temp_dir().join(format!("zr-w20-{}-clip.mp4", std::process::id()));
    std::fs::write(&file, b"not a real video: the fake does not decode it").unwrap();
    r.fe.apply("video.clip_add", json!({"path": file.display().to_string(), "offset": 0})).unwrap();
    assert_eq!(r.fe.count("video.frame"), 0, "nothing is decoded while the lane is hidden");
    r.run(Command::Desk(crate::desk::DeskCmd::Choose { slot: crate::arr13::SLOT.into(), value: "video".into() }));
    r.rt.update(|s, _| {
        s.dock_tab = DockTab::Arrange;
        s.show_dock = true;
    });
    until(&mut r, "the pictures are in", |r| r.rt.elements().iter().any(|e| e.key.as_deref() == Some("v13-pictures") && e.label.as_deref().is_some_and(|l| !l.starts_with("0 of"))) || r.rt.find("v13-thumb-0").is_some());
    let n = r.fe.count("video.frame");
    assert!(n >= 1 && sent(&r, "video.frame")["max_width"].is_i64());
    go(&mut r);
    let n = r.fe.count("video.frame").max(n);
    r.fe.apply("video.set_offset", json!({"clip": "video-1", "offset": 480})).or_else(|_| r.fe.apply("video.set_offset", json!({"clip": "video-0", "offset": 480}))).unwrap();
    go(&mut r);
    r.frames(20);
    assert!(r.rt.find("v13-thumb-0").is_some());
    assert_eq!(r.fe.count("video.frame"), n, "the same pictures, moved");
    let _ = std::fs::remove_file(&file);
}

/// What a screen reader is told is the engine's preference: set here, followed when another client or an undo changes it.
#[test]
fn the_announcement_level_is_the_engines() {
    use crate::prefs::Announce;
    let mut r = attached();
    go(&mut r);
    assert_eq!(r.rt.state.prefs.announce(), Announce::All);
    prefs(&mut r, PrefsCmd::Announce(Announce::Off));
    assert_eq!((sent(&r, "view.announcements"), r.rt.state.prefs.announce()), (json!({}), Announce::Off), "written, then read back");
    assert_eq!((r.fe.project().w20.announce.as_deref(), r.rt.state.prefs.rune.announce), (Some("off"), Announce::All));
    r.fe.apply("view.announcements", json!({"level": "errors"})).unwrap();
    go(&mut r);
    assert_eq!(r.rt.state.prefs.announce(), Announce::Errors);
    r.run(Command::Undo);
    go(&mut r);
    assert_eq!(r.rt.state.prefs.announce(), Announce::Off);
}
