//! The Workspace tab on the real engine (gated on `ZENE_ENGINE_BIN`): the appearance the engine
//! keeps, its layout library and the shipped key maps, each result read afresh on a second
//! connection. The sandbox's config file is seeded with two saved layouts and the project file with
//! a remembered layout, exactly as the Qt window writes them (`UiConfigStore.cpp`: section `ui`, key
//! `shell.layouts`; `ProjectWorkspace.cpp`: `<workspace><layout data=.../>`), because saving one
//! needs that window. Evidence: `$ZENE_ENGINE_EVIDENCE/real-w7/real_engine_workspace_look_layouts_and_key_maps_w16/`.

use serde_json::{Value, json};

use crate::command::Command;
use crate::prefs::ThemeChoice;
use crate::real_w7_tests::{Rig, start_with};
use crate::w16::W16Cmd;
use crate::ws::WsCmd;

const T: std::time::Duration = std::time::Duration::from_secs(60);

fn call(r: &Rig, cmd: &str, args: Value) -> Value {
    r.second.call(cmd, args.clone(), T).unwrap_or_else(|e| panic!("{cmd} {args}: {e}"))
}
fn depth(r: &Rig) -> i64 {
    call(r, "control.undo_depth", json!({}))["depth"].as_i64().unwrap_or(-1)
}
fn look(r: &Rig) -> Value {
    call(r, "window.appearance", json!({}))
}
fn names(r: &Rig) -> Value {
    call(r, "window.layout_list", json!({}))["layouts"].clone()
}
fn said(r: &Rig, key: &str) -> String {
    r.rt.elements().into_iter().find(|e| e.key.as_deref() == Some(key)).and_then(|e| e.label).unwrap_or_default()
}
fn height(r: &Rig, key: &str) -> f32 {
    r.rt.presented(key).map_or(0.0, |p| p.0[3])
}
fn open(r: &mut Rig, action: &str) {
    r.run(crate::command::action(action).unwrap_or_else(|| panic!("no action {action}")).command.clone());
}
fn ws(r: &mut Rig, c: WsCmd) {
    r.run(Command::W16(W16Cmd::Ws(c)));
}

#[test]
fn real_engine_workspace_look_layouts_and_key_maps_w16() {
    let seed = |sb: &zene_link::runtime::Sandbox| {
        let xml = std::fs::read_to_string(&sb.config).unwrap();
        let ui = "  <ui shell.layouts=\"{&quot;layouts&quot;:{&quot;Edit wide&quot;:{&quot;view&quot;:&quot;edit&quot;},&quot;Mix&quot;:{&quot;view&quot;:&quot;mix&quot;}}}\"/>\n</lmmsconfig>";
        std::fs::write(&sb.config, xml.replace("</lmmsconfig>", ui)).unwrap();
    };
    let Some(mut r) = start_with("real_engine_workspace_look_layouts_and_key_maps_w16", false, seed) else { return };
    let mut m = json!({"engine_version": call(&r, "control.ping", json!({}))["version"]});

    // 1. Appearance: each control is one window.appearance with one field and one undo step.
    open(&mut r, "help.appearance");
    r.until("the appearance and the catalogue's palettes are read", |r| r.rt.find("look-workspace-touch").is_some());
    m["look_at_start"] = look(&r);
    let d0 = depth(&r);
    r.click("look-workspace-touch");
    r.until("the engine holds the touch workspace", |r| look(r)["workspace"] == "touch");
    assert_eq!(depth(&r) - d0, 1, "one undo step");
    r.until("the chip is lit from the engine's answer", |r| said(r, "look-result") == "Appearance: workspace touch: done");
    ws(&mut r, WsCmd::Look("workspace", json!("touch")));
    assert_eq!(depth(&r) - d0, 1, "the same value again is no step");
    // The zoom typed in per cent; outside the engine's range is refused here (the engine would hold 5 to 3 silently).
    r.rt.update(|s, _| s.w16.ws.zoom = rune::TextEdit::new("400"));
    ws(&mut r, WsCmd::Zoom);
    assert_eq!((look(&r)["scale"].clone(), depth(&r) - d0), (json!(1), 1), "nothing sent: {}", said(&r, "look-result"));
    r.rt.update(|s, _| s.w16.ws.zoom = rune::TextEdit::new("125"));
    ws(&mut r, WsCmd::Zoom);
    r.until("the engine holds the zoom", |r| look(r)["scale"] == 1.25);
    ws(&mut r, WsCmd::Look("palette", json!("light")));
    r.until("the engine holds the palette", |r| look(r)["palette"] == "light");
    // The older density field turns accessible mode on; this window goes to its high-contrast theme.
    ws(&mut r, WsCmd::Look("density", json!("comfortable")));
    r.until("the engine holds accessible mode", |r| look(r)["accessible"] == true);
    assert_eq!(r.rt.state.prefs.rune.theme, ThemeChoice::HighContrast);
    assert_eq!(depth(&r) - d0, 4, "workspace, zoom, palette, density: four steps");
    m["look_after"] = look(&r);
    // Undo is the engine's: accessible mode goes off again, the rest stays.
    r.undo();
    r.until("undo turns accessible mode off in the engine", |r| look(r)["accessible"] == false);
    assert_eq!((look(&r)["palette"].clone(), look(&r)["workspace"].clone()), (json!("light"), json!("touch")));
    r.until("the view follows the undo", |r| crate::ws::side_text(&r.rt.state).contains("accessible mode off"));

    // 2. The launcher follows the touch workspace at once: 44 pixels, and 26 again in the standard one.
    call(&r, "session.set_grid", json!({"scenes": 2, "tracks": 2}));
    r.run(Command::Tools(crate::tools_ui::TCmd::Show(crate::tools_ui::Panel::Launcher)));
    r.until("the launcher's cells are touch targets", |r| height(r, "cell-0-0") >= 44.0 && height(r, "scene-launch-0") >= 44.0 && height(r, "launcher-stop-all") >= 44.0);
    m["touch_heights"] = json!({"cell": height(&r, "cell-0-0"), "scene": height(&r, "scene-launch-0"), "stop_all": height(&r, "launcher-stop-all")});
    call(&r, "window.appearance", json!({"workspace": "standard"}));
    r.until("another connection's standard workspace is followed", |r| height(r, "cell-0-0") == 26.0 && height(r, "scene-launch-0") == 26.0);

    // 3. Layouts: the engine's library as the Qt window saved it; Remove is one step, Undo the engine's.
    open(&mut r, "window.layouts_engine");
    r.until("the library is read", |r| said(r, "lay-count") == "Your layouts, in every project - 2 of 32 saved");
    assert_eq!(names(&r), json!(["Edit wide", "Mix"]));
    let d1 = depth(&r);
    r.click("lay-remove-1");
    r.until("the engine forgot Mix", |r| names(r) == json!(["Edit wide"]));
    assert_eq!(depth(&r) - d1, 1);
    r.until("the list is the engine's", |r| said(r, "lay-count") == "Your layouts, in every project - 1 of 32 saved");
    r.undo();
    r.until("undo brings Mix back", |r| names(r) == json!(["Edit wide", "Mix"]) && said(r, "lay-count").contains("2 of 32"));
    // "Mix" is the Qt window's: neither applied nor written over by this one (W20). A layout of its own is
    // saved beside it, one step.
    ws(&mut r, WsCmd::LayoutApply("Mix".into()));
    r.until("the refusal to apply is shown", |r| said(r, "lay-result").contains("the engine's own (Qt) window"));
    ws(&mut r, WsCmd::LayoutSave(Some("Mix".into())));
    assert!(said(&r, "lay-result").contains("the engine's own (Qt) window"), "{}", said(&r, "lay-result"));
    m["layout_refusal"] = json!(said(&r, "lay-result"));
    assert_eq!(names(&r), json!(["Edit wide", "Mix"]), "nothing was written");
    r.rt.update(|s, _| s.w16.ws.layout_name = rune::TextEdit::new("Wide"));
    let d = depth(&r);
    ws(&mut r, WsCmd::LayoutSave(None));
    r.until("saved as this window's kind", |r| call(r, "window.layout_list", json!({}))["kinds"]["Wide"] == "rune");
    assert_eq!(depth(&r) - d, 1);
    r.undo();
    r.until("undone", |r| names(r) == json!(["Edit wide", "Mix"]));
    assert!(said(&r, "lay-project-state").starts_with("This project remembers no layout") && r.rt.find("lay-project-clear").is_none());

    // 4. A project that remembers a layout (written into its file as the Qt window does): Forget is one step.
    let dir = r.ev.join("project");
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    let song = dir.join("song.mmp");
    call(&r, "project.save", json!({"path": song.display().to_string()}));
    let xml = std::fs::read_to_string(&song).unwrap();
    assert!(xml.contains("</song>"));
    std::fs::write(&song, xml.replace("</song>", "<workspace><layout data=\"{&quot;view&quot;:&quot;mix&quot;}\"/></workspace></song>")).unwrap();
    r.run(Command::OpenPath(song.display().to_string()));
    if r.rt.state.file_dialog.is_some() {
        r.run(Command::DialogDiscard);
    }
    r.settle();
    r.until("the opened project remembers a layout", |r| call(r, "window.layout_list", json!({}))["project_layout"] == true);
    r.until("the view says so and offers Forget", |r| said(r, "lay-project-state").starts_with("This project remembers a layout") && r.rt.find("lay-project-clear").is_some());
    let d2 = depth(&r);
    r.click("lay-project-clear");
    r.until("the engine forgot the project's layout", |r| call(r, "window.layout_list", json!({}))["project_layout"] == false);
    assert_eq!(depth(&r) - d2, 1);
    r.until("the view follows", |r| said(r, "lay-project-state") == "This project remembers no layout." && r.rt.find("lay-project-clear").is_none());
    r.undo();
    r.until("undo makes the project remember it again", |r| call(r, "window.layout_list", json!({}))["project_layout"] == true && r.rt.find("lay-project-clear").is_some());

    // 5. Key maps: the engine's four shipped maps; Apply maps this window's actions, one step; a plug-in's key is kept too.
    open(&mut r, "window.key_maps");
    r.until("the shipped maps are read", |r| r.rt.find("keys-apply-logic-pro").is_some());
    let presets = call(&r, "shortcuts.preset_list", json!({}));
    for p in presets["presets"].as_array().unwrap() {
        let id = p["preset"].as_str().unwrap();
        assert_eq!(said(&r, &format!("keys-row-{id}")), format!("{}: {} keys", p["name"].as_str().unwrap(), p["mappings"]), "the row is the engine's");
    }
    let d3 = depth(&r);
    r.click("keys-apply-accessibility");
    r.until("the map is applied", |r| said(r, "keys-result").starts_with("Key map: apply accessibility: done"));
    assert_eq!(depth(&r) - d3, 1);
    r.until("the panels are the catalogue's", |r| r.rt.find("keys-scope-perform").is_some());
    r.rt.update(|s, _| {
        s.w16.ws.device = rune::TextEdit::new("dev-1");
        s.w16.ws.keys = rune::TextEdit::new("Ctrl+Alt+1");
    });
    ws(&mut r, WsCmd::BindPlugin);
    r.until("the engine keeps the plug-in's key", |r| said(r, "keys-result").ends_with(": done"));
    assert_eq!(depth(&r) - d3, 2);
    r.rt.update(|s, _| s.w16.ws.device = rune::TextEdit::new("dev-99999"));
    ws(&mut r, WsCmd::BindPlugin);
    r.until("the plug-in key's refusal is shown", |r| said(r, "keys-result").contains("the engine refused it: no device dev-99999"));
    m["bind_plugin_refusal"] = json!(said(&r, "keys-result"));
    assert_eq!(depth(&r) - d3, 2, "a refusal is no step");

    let d3 = depth(&r);
    // 6. Controller scripts, with no MIDI port named (nothing is connected): start, state, a Lua error, stop.
    let good = r.ev.join("pad.lua");
    std::fs::write(&good, "function on_midi(event)\n  zene.command('transport.stop', {})\nend\n").unwrap();
    let bad = r.ev.join("bad.lua");
    std::fs::write(&bad, "function on_midi(event\n").unwrap();
    open(&mut r, "window.controller_scripts");
    r.until("the running scripts are read: none", |r| r.rt.find("script-list").is_some() && call(r, "controller.script_state", json!({}))["count"] == 0);
    let fill = |r: &mut Rig, name: &'static str, path: String| {
        r.rt.update(move |s, _| {
            s.w16.ws.script_name = rune::TextEdit::new(name);
            s.w16.ws.script_path = rune::TextEdit::new(&path);
        });
        ws(r, WsCmd::ScriptStart);
    };
    fill(&mut r, "broken", bad.display().to_string());
    r.until("the Lua error is the engine's, with its line", |r| said(r, "script-result").starts_with("Script: start broken: the engine refused it: bad.lua:2:"));
    m["script_lua_refusal"] = json!(said(&r, "script-result"));
    fill(&mut r, "pad", good.display().to_string());
    r.until("the engine runs the script", |r| call(r, "controller.script_state", json!({}))["scripts"][0]["name"] == "pad");
    r.until("the view lists it", |r| said(r, "script-0") == "Script pad: running");
    let st = call(&r, "controller.script_state", json!({"name": "pad"}))["scripts"][0].clone();
    assert_eq!((st["input"].clone(), st["output"].clone(), st["running"].clone()), (json!(""), json!(""), json!(true)), "no port was bound");
    m["script_state"] = st;
    r.click("script-stop-0");
    r.until("the engine stopped it", |r| call(r, "controller.script_state", json!({}))["count"] == 0);
    r.until("the view follows", |r| r.rt.find("script-stop-0").is_none());
    assert_eq!(depth(&r) - d3, 0, "running scripts are device state: no undo step");
    r.write(m);
}
