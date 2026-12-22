//! The Workspace tab (W16) against the in-process fake engine: the appearance the engine keeps, its
//! layout library and the shipped key maps. Each control is one engine command; what the engine
//! refuses without its own window is shown in its words. The real-engine walk is `real_ws_tests.rs`.

use rune::{Key, Mods};
use serde_json::{Value, json};
use zene_link::fake::project::FProject;

use crate::arrange_tests::on_engine::{Rig, arrangement};
use crate::command::Command;
use crate::prefs::ThemeChoice;
use crate::state::DockTab;
use crate::w16::{Tab, W16Cmd};
use crate::ws::WsCmd;

fn ws(r: &mut Rig, c: WsCmd) {
    r.run(Command::W16(W16Cmd::Ws(c)));
    r.settle();
    r.frames(3);
    r.settle();
}
fn open(r: &mut Rig, action: &str) {
    r.run(crate::command::action(action).unwrap_or_else(|| panic!("no action {action}")).command.clone());
    r.settle();
    r.frames(3);
    r.settle();
}
fn last(r: &Rig, cmd: &str) -> Value {
    // The newest call with arguments: `window.appearance {}` is the read that follows each act.
    r.fe.requests().into_iter().rfind(|q| q["cmd"] == cmd && (cmd != "window.appearance" || q["args"] != json!({}))).unwrap_or_else(|| panic!("no {cmd} sent"))["args"].clone()
}
fn look(r: &Rig) -> Value {
    r.fe.apply("window.appearance", json!({})).unwrap()
}
fn height(r: &Rig, key: &str) -> f32 {
    r.rt.presented(key).unwrap_or_else(|| panic!("no element {key}")).0[3]
}
/// What a status line says (its accessible name is its text).
fn result(r: &Rig, key: &str) -> String {
    let t = r.rt.elements().into_iter().find(|e| e.key.as_deref() == Some(key)).unwrap_or_else(|| panic!("no element {key}")).label.unwrap_or_default();
    if t == "No result yet" { String::new() } else { t }
}
fn typed(r: &mut Rig, key: &str, text: &str) {
    let k = key.to_string();
    r.rt.update(move |_, tx| tx.focus(k, true));
    r.frames(2);
    for ch in text.chars() {
        r.key(Key::Text(ch.to_string()), Mods::default());
    }
    r.key(Key::Enter, Mods::default());
    r.settle();
    r.frames(3);
    r.settle();
}

fn with_launcher() -> FProject {
    let mut p = arrangement();
    p.edit("session.set_grid", &json!({"scenes": 2, "tracks": 2})).unwrap();
    p.edit("session.set_slot", &json!({"track": 0, "scene": 0, "type": "midi", "pattern": 0})).unwrap();
    p
}

#[test]
fn the_appearance_is_the_engines_one_step_a_field_and_the_launcher_follows_the_touch_workspace() {
    let mut r = Rig::new(with_launcher());
    r.settle();
    open(&mut r, "help.appearance");
    assert_eq!(r.rt.state.dock_tab, DockTab::W16(Tab::Workspace));
    // The engine's enumerations, not a list of this window's: three palettes, two workspaces, three densities.
    for k in ["look-palette-dark", "look-palette-high_contrast", "look-palette-light", "look-workspace-standard", "look-workspace-touch", "look-density-comfortable", "look-scale-200", "look-accessible"] {
        assert!(r.rt.find(k).is_some(), "{k}");
    }
    // The workspace: one window.appearance with that field only, one undo step; again is no step.
    let d0 = r.fe.undo_depth();
    r.click("look-workspace-touch", false);
    r.settle();
    r.frames(3);
    assert_eq!(last(&r, "window.appearance"), json!({"workspace": "touch"}));
    assert_eq!((look(&r)["workspace"].clone(), r.fe.undo_depth() - d0), (json!("touch"), 1));
    ws(&mut r, WsCmd::Look("workspace", json!("touch")));
    assert_eq!(r.fe.undo_depth() - d0, 1, "the same value again is no step");
    assert!(result(&r, "look-result").starts_with("Appearance: workspace touch: done"), "{}", result(&r, "look-result"));
    // The zoom: Qt's menu values, and a typed per cent; outside 50..300 is refused here, not held silently.
    ws(&mut r, WsCmd::Look("scale", json!(1.5)));
    assert_eq!(look(&r)["scale"], 1.5);
    let sent = last(&r, "window.appearance");
    typed(&mut r, "look-zoom", "400");
    assert_eq!(last(&r, "window.appearance"), sent, "nothing sent");
    assert_eq!(result(&r, "look-result"), "Not sent: The zoom is 50 to 300 per cent; 400 is outside it");
    assert_eq!(r.rt.state.w16.ws.zoom.text, "400", "the refused text stays to be corrected");
    r.rt.update(|s, _| s.w16.ws.zoom = rune::TextEdit::default());
    typed(&mut r, "look-zoom", "110 %");
    assert_eq!((last(&r, "window.appearance"), look(&r)["scale"].clone()), (json!({"scale": 1.1}), json!(1.1)));
    // The palette and the older density field (comfortable turns accessible mode on, as the engine reads it back).
    ws(&mut r, WsCmd::Look("palette", json!("light")));
    assert_eq!(look(&r)["palette"], "light");
    assert_ne!(r.rt.state.prefs.rune.theme, ThemeChoice::HighContrast);
    ws(&mut r, WsCmd::Look("density", json!("comfortable")));
    assert_eq!((look(&r)["accessible"].clone(), look(&r)["density"].clone()), (json!(true), json!("comfortable")));
    assert_eq!(r.rt.state.prefs.rune.theme, ThemeChoice::HighContrast, "accessible mode draws with the high-contrast palette: this window too");
    assert!(crate::ws::side_text(&r.rt.state).contains("accessible mode on"), "{}", crate::ws::side_text(&r.rt.state));
    // Undo is the engine's: the density step goes, the palette stays.
    r.run(Command::Undo);
    r.settle();
    assert_eq!((look(&r)["accessible"].clone(), look(&r)["palette"].clone()), (json!(false), json!("light")));
    // The launcher's tap targets: 44 pixels in the touch workspace, 26 in the standard one.
    r.run(Command::Tools(crate::tools_ui::TCmd::Show(crate::tools_ui::Panel::Launcher)));
    r.settle();
    r.frames(3);
    r.settle();
    r.frames(2);
    for k in ["cell-0-0", "cell-launch-0-0", "scene-launch-0", "launcher-stop-all"] {
        assert!(height(&r, k) >= 44.0, "{k} is {} high in the touch workspace", height(&r, k));
    }
    r.fe.apply("window.appearance", json!({"workspace": "standard"})).unwrap();
    r.settle();
    r.frames(3);
    r.settle();
    r.frames(2);
    assert_eq!((height(&r, "cell-0-0"), height(&r, "scene-launch-0")), (26.0, 26.0), "another connection's change is followed");
}

#[test]
fn the_layout_library_lists_removes_and_forgets_and_leaves_another_windows_layouts_alone() {
    let mut p = arrangement();
    p.w16.shell.layouts = vec!["Edit wide".into(), "Mix".into()];
    p.w16.shell.project_layout = true;
    let mut r = Rig::new(p);
    r.settle();
    open(&mut r, "window.layouts_engine");
    assert_eq!(result(&r, "lay-count"), "Your layouts, in every project - 2 of 32 saved");
    assert!(result(&r, "lay-project-state").starts_with("This project remembers a layout"));
    // Remove: one window.layout_remove, one undo step; the list is the engine's again.
    let d0 = r.fe.undo_depth();
    r.click("lay-remove-1", false);
    r.settle();
    r.frames(3);
    r.settle();
    assert_eq!((last(&r, "window.layout_remove"), r.fe.undo_depth() - d0), (json!({"name": "Mix"}), 1));
    assert_eq!(result(&r, "lay-count"), "Your layouts, in every project - 1 of 32 saved");
    assert!(r.rt.find("lay-remove-1").is_none());
    r.run(Command::Undo);
    r.settle();
    r.frames(3);
    r.settle();
    assert_eq!(result(&r, "lay-count"), "Your layouts, in every project - 2 of 32 saved", "Undo is the engine's");
    // Forget the project's layout: one step; its Apply and Forget go with it.
    ws(&mut r, WsCmd::ProjectLayout("clear"));
    assert_eq!(r.fe.count("window.layout_project_clear"), 1);
    assert_eq!(result(&r, "lay-project-state"), "This project remembers no layout.");
    assert!(r.rt.find("lay-project-clear").is_none() && r.rt.find("lay-project-apply").is_none() && r.rt.find("lay-project-save").is_some());
    // "Mix" and "Edit wide" are the Qt window's: they are neither applied nor written over (W20).
    let sent = (r.fe.count("window.layout_save"), r.fe.count("window.layout_apply"), r.fe.undo_depth());
    ws(&mut r, WsCmd::LayoutApply("Mix".into()));
    assert!(result(&r, "lay-result").contains("the engine's own (Qt) window"), "{}", result(&r, "lay-result"));
    ws(&mut r, WsCmd::LayoutSave(Some("Mix".into())));
    assert!(result(&r, "lay-result").contains("the engine's own (Qt) window"), "{}", result(&r, "lay-result"));
    assert_eq!((r.fe.count("window.layout_save"), r.fe.count("window.layout_apply"), r.fe.undo_depth()), sent);
    typed(&mut r, "lay-name", "Wide");
    let a = last(&r, "window.layout_save");
    assert_eq!((&a["name"], &a["kind"], &a["replace"]), (&json!("Wide"), &json!("rune"), &json!(false)));
    r.settle();
    r.frames(3);
    r.settle();
    assert_eq!(result(&r, "lay-count"), "Your layouts, in every project - 3 of 32 saved");
    // An empty name is refused here.
    let sent = r.fe.count("window.layout_save");
    ws(&mut r, WsCmd::LayoutSave(None));
    r.rt.update(|s, _| s.w16.ws.layout_name = rune::TextEdit::default());
    ws(&mut r, WsCmd::LayoutSave(None));
    assert_eq!(result(&r, "lay-result"), "Not sent: a layout needs a name");
    assert_eq!(r.fe.count("window.layout_save") - sent, 1, "the first still had the typed name");
}

#[test]
fn the_shipped_key_maps_are_applied_and_a_plug_in_gets_a_key_in_a_panel() {
    let mut r = Rig::new(arrangement());
    r.settle();
    open(&mut r, "window.key_maps");
    for id in ["accessibility", "ableton-live", "fl-studio", "logic-pro"] {
        assert!(r.rt.find(&format!("keys-apply-{id}")).is_some(), "{id}");
    }
    assert!(result(&r, "keys-row-ableton-live").contains("Ableton Live: 5 keys"), "{}", result(&r, "keys-row-ableton-live"));
    r.click("keys-apply-ableton-live", false);
    r.settle();
    r.frames(3);
    r.settle();
    assert_eq!(last(&r, "shortcuts.preset_apply"), json!({"preset": "ableton-live"}));
    assert!(result(&r, "keys-result").starts_with("Key map: apply ableton-live: done"), "{}", result(&r, "keys-result"));
    let rec = r.rt.state.prefs.keys().chord_of("transport.record").map(|c| c.label());
    assert_eq!((rec.as_deref(), r.fe.undo_depth()), (Some("F9"), 1), "the map is in use here, in one undo step");
    // A key for a plug-in: the panels are the engine's enumeration; nothing is sent without a device and keys.
    for x in ["arranger", "note_editor", "automation_editor", "perform"] {
        assert!(r.rt.find(&format!("keys-scope-{x}")).is_some(), "{x}");
    }
    ws(&mut r, WsCmd::BindPlugin);
    assert_eq!(r.fe.count("shortcuts.bind_plugin"), 0);
    assert!(result(&r, "keys-result").starts_with("Not sent: name the plug-in"));
    ws(&mut r, WsCmd::Scope("note_editor".into()));
    r.rt.update(|s, _| s.w16.ws.device = rune::TextEdit::new("dev-1"));
    typed(&mut r, "keys-keys", "Ctrl+Alt+1");
    assert_eq!(last(&r, "shortcuts.bind_plugin"), json!({"scope": "note_editor", "device": "dev-1", "keys": "Ctrl+Alt+1"}));
    r.frames(3);
    r.settle();
    assert!(result(&r, "keys-result").ends_with(": done"), "{}", result(&r, "keys-result"));
    r.rt.update(|s, _| s.w16.ws.device = rune::TextEdit::new("dev-9999"));
    ws(&mut r, WsCmd::BindPlugin);
    assert!(result(&r, "keys-result").contains("the engine refused it: no device dev-9999"), "{}", result(&r, "keys-result"));
    assert_eq!(r.fe.undo_depth(), 2, "no step for a refusal");
    // Another view's menu entry changes the view; the shown view's entry closes the tab, as its tab does.
    open(&mut r, "window.layouts_engine");
    assert!(r.rt.state.show_dock && crate::ws::view_id(&r.rt.state) == "layouts" && r.rt.find("lay-save").is_some());
    open(&mut r, "window.layouts_engine");
    assert!(!r.rt.state.show_dock);
    // Script lines.
    assert_eq!(crate::command::parse("ws.look workspace touch").unwrap(), Command::W16(W16Cmd::Ws(WsCmd::Look("workspace", json!("touch")))));
    assert_eq!(crate::command::parse("ws.look scale 1.25").unwrap(), Command::W16(W16Cmd::Ws(WsCmd::Look("scale", json!(1.25)))));
    assert_eq!(crate::command::parse("ws.open keys").unwrap(), Command::W16(W16Cmd::Ws(WsCmd::Open("keys"))));
    assert!(crate::command::parse("ws.open nowhere").is_err() && crate::command::parse("ws.look colour red").is_err());
}

#[test]
fn controller_scripts_start_show_their_state_and_stop_without_an_undo_step() {
    let lua = std::env::temp_dir().join(format!("zr-w16-{}-pad.lua", std::process::id()));
    std::fs::write(&lua, "function on_midi(event) end\n").unwrap();
    let mut r = Rig::new(arrangement());
    r.settle();
    open(&mut r, "window.controller_scripts");
    assert!(r.rt.find("script-start-btn").is_some() && r.rt.find("script-stop-0").is_none());
    // Nothing is sent without a name and an absolute file.
    ws(&mut r, WsCmd::ScriptStart);
    assert_eq!((r.fe.count("controller.script_start"), result(&r, "script-result")), (0, "Not sent: a controller script needs a name".to_string()));
    r.rt.update(|s, _| s.w16.ws.script_name = rune::TextEdit::new("pad"));
    let gone = zene_link::fake::tmp().join("nonexistent/pad.lua").display().to_string();
    typed(&mut r, "script-path", &gone);
    assert_eq!(result(&r, "script-result"), format!("Script: start pad: the engine refused it: cannot read the script '{gone}'"));
    let path = lua.display().to_string();
    r.rt.update(move |s, _| s.w16.ws.script_path = rune::TextEdit::new(&path));
    r.click("script-start-btn", false);
    r.settle();
    r.frames(3);
    r.settle();
    assert_eq!(last(&r, "controller.script_start"), json!({"name": "pad", "path": lua.display().to_string()}), "no port is named unless typed");
    assert_eq!(result(&r, "script-0"), "Script pad: running");
    assert!(result(&r, "script-counts-0").starts_with("0 events received, 0 handled, 0 dropped"), "{}", result(&r, "script-counts-0"));
    assert_eq!(r.fe.undo_depth(), 0, "device state: no undo step");
    r.click("script-stop-0", false);
    r.settle();
    r.frames(3);
    r.settle();
    assert_eq!(last(&r, "controller.script_stop"), json!({"name": "pad"}));
    assert!(r.rt.find("script-stop-0").is_none() && result(&r, "script-result") == "Script: stop pad: done");
    let _ = std::fs::remove_file(&lua);
}

#[test]
fn zoom_text_is_per_cent_inside_the_engines_range() {
    assert_eq!(crate::look::parse_zoom("125"), Ok(1.25));
    assert_eq!(crate::look::parse_zoom(" 87.5 % "), Ok(0.88));
    assert_eq!(crate::look::parse_zoom("50"), Ok(0.5));
    assert_eq!(crate::look::parse_zoom("300%"), Ok(3.0));
    assert!(crate::look::parse_zoom("49").unwrap_err().contains("50 to 300"));
    assert!(crate::look::parse_zoom("big").unwrap_err().contains("not a zoom"));
}

/// A rig at the smallest window the shell supports (as `fit_tests.rs`).
pub(crate) fn small(p: FProject) -> Rig {
    let mut r = Rig::new(p);
    r.settle();
    r.rt = {
        let app = std::mem::replace(&mut r.rt.state, crate::state::App::new());
        let mut rt = rune::Runtime::new(app, crate::ui::view, (1100.0, 640.0), rune::Env { system_dark: true, scale: 1.0 });
        rt.on_key = Some(crate::on_key);
        rt.poll = Some(crate::poll);
        rt
    };
    r.settle();
    r
}

/// What is on screen fits the 1100x640 window at every interface size, and every control on it has
/// a role, a name and its state.
pub(crate) fn fits_and_is_named(r: &mut Rig, stage: &str) {
    for z in crate::prefs::TEXT_SIZES {
        r.run(Command::Prefs(crate::prefs_cmd::PrefsCmd::TextSize(*z)));
        r.settle();
        r.frames(3);
        r.settle();
        let (w, h) = (1100.0 / z + 1.0, 640.0 / z + 1.0);
        let bad: Vec<String> = r.rt.elements().iter().filter(|e| !e.exiting && e.visible[2] > 0.5 && e.visible[3] > 0.5)
            .filter(|e| { let v = e.visible; v[0] < -1.0 || v[1] < -1.0 || v[0] + v[2] > w || v[1] + v[3] > h })
            .take(6).map(|e| format!("{:?} {:?} {:?}", e.key, e.label, e.visible)).collect();
        assert!(bad.is_empty(), "{stage} at {}%: drawn outside the window: {bad:#?}", (z * 100.0).round());
        let v = crate::a11y_tests::violations(&r.rt, stage);
        assert!(v.is_empty(), "{v:#?}");
    }
}

#[test]
fn every_workspace_view_fits_the_smallest_window_and_names_its_controls() {
    let mut p = arrangement();
    p.w16.shell.layouts = vec!["Edit wide".into(), "A layout with quite a long name to be cut short".into()];
    p.w16.shell.project_layout = true;
    let mut r = small(p);
    let lua = std::env::temp_dir().join(format!("zr-w16-{}-fit.lua", std::process::id()));
    std::fs::write(&lua, "function on_midi(event) end\n").unwrap();
    r.fe.apply("controller.script_start", json!({"name": "pad", "path": lua.display().to_string(), "input": "A controller's input port", "output": "A controller's output port"})).unwrap();
    for (view, key) in [("look", "look-accessible"), ("layouts", "lay-remove-1"), ("keys", "keys-apply-logic-pro"), ("scripts", "script-stop-0")] {
        ws(&mut r, WsCmd::Open(view));
        assert!(r.rt.state.show_dock && r.rt.find(key).is_some(), "{view} shows {key}");
        fits_and_is_named(&mut r, &format!("Workspace > {view}"));
    }
}

/// W16: a colour the user set in the engine is drawn from the first frames, before any panel or the
/// command catalogue is read (wave 3 followed it only once a panel had read the catalogue).
#[test]
fn the_users_theme_colours_are_followed_from_the_start_without_the_catalogue() {
    let mut p = arrangement();
    p.w12.theme.insert("accent".into(), "#2fd0c0".into());
    let mut r = Rig::new(p);
    r.run(Command::Prefs(crate::prefs_cmd::PrefsCmd::Theme(ThemeChoice::Dark)));
    r.settle();
    r.frames(3);
    r.settle();
    assert_eq!(r.rt.state.theme_now(true).accent, crate::theme::rgb(0x2fd0c0), "the engine's override is drawn with no panel opened");
    assert!(r.fe.count("theme.get") >= 1);
    assert_eq!(r.fe.count("control.commands_list"), 0, "the catalogue was not pulled for it");
    // Another connection's change is followed too.
    r.fe.apply("theme.set_token", json!({"name": "accent", "color": "#ffd000"})).unwrap();
    r.settle();
    r.frames(3);
    r.settle();
    assert_eq!(r.rt.state.theme_now(true).accent, crate::theme::rgb(0xffd000));
}
