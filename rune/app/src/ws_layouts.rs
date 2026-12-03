//! The Layouts and Key Maps views of the Workspace tab (wave 4, W16).
//!
//! **Layouts** is the Qt Window Layouts menu (`LayoutMenu.cpp:142`) over the engine's library:
//! `window.layout_list` says the saved names, the limit and whether the project remembers a layout of
//! its own; Remove is `window.layout_remove` and Forget is `window.layout_project_clear`, one undo
//! step each. Save, Replace, Apply and the project's Remember and Apply capture or rearrange the Qt
//! window (`window.layout_save`, `layout_apply`, `layout_project_save`, `layout_project_apply`): they
//! are sent, and an engine without that window refuses them in its own words, shown here. Rune's own
//! layouts (which of its panels show) are in Preferences > Layouts.
//!
//! **Key Maps** lists the shipped keyboard maps (`shortcuts.preset_list`); Apply is
//! `shortcuts.preset_apply` and the plug-in key is `shortcuts.bind_plugin`, both of which change the
//! Qt window's key map and are refused without it (the refusal is shown). Rune's own keys are in
//! Preferences > Shortcuts.

use rune::{El, col, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::DeskView;
use crate::desk_ui::{btn, chip, note};
use crate::prefs::Page;
use crate::prefs_cmd::PrefsCmd;
use crate::state::*;
use crate::theme::*;
use crate::ui::label;
use crate::w16::W16Cmd;
use crate::ws::{WsCmd, field, group, result, send};

fn w(c: WsCmd) -> Command {
    Command::W16(W16Cmd::Ws(c))
}

/// Why a typed layout name cannot be sent (`ControlCommandsLayouts.cpp`: a layout needs a name).
fn name_of(text: &str) -> Result<String, String> {
    let n = text.trim();
    if n.is_empty() { Err("Not sent: a layout needs a name".into()) } else { Ok(n.to_string()) }
}

pub fn run(s: &mut App, c: WsCmd) {
    match c {
        WsCmd::LayoutSave(None) => match name_of(&s.w16.ws.layout_name.text) {
            Ok(n) => send(s, "window.layout_save", json!({"name": n, "replace": false}), format!("Layout: save '{n}'")),
            Err(why) => s.w16.ws.said = why,
        },
        WsCmd::LayoutSave(Some(n)) => send(s, "window.layout_save", json!({"name": n, "replace": true}), format!("Layout: replace '{n}'")),
        WsCmd::LayoutApply(n) => send(s, "window.layout_apply", json!({"name": n}), format!("Layout: apply '{n}'")),
        WsCmd::LayoutRemove(n) => send(s, "window.layout_remove", json!({"name": n}), format!("Layout: remove '{n}'")),
        WsCmd::ProjectLayout(what) => {
            let (cmd, label) = match what {
                "save" => ("window.layout_project_save", "Layout: remember this layout with the project"),
                "apply" => ("window.layout_project_apply", "Layout: apply the project's layout"),
                _ => ("window.layout_project_clear", "Layout: forget the project's layout"),
            };
            send(s, cmd, json!({}), label.to_string());
        }
        WsCmd::Preset(id) => send(s, "shortcuts.preset_apply", json!({"preset": id}), format!("Key map: apply {id}")),
        WsCmd::Scope(x) => s.w16.ws.scope = x,
        WsCmd::BindPlugin => bind(s),
        _ => {}
    }
}

fn bind(s: &mut App) {
    let (dev, keys) = (s.w16.ws.device.text.trim().to_string(), s.w16.ws.keys.text.trim().to_string());
    let scope = scope_of(s);
    if dev.is_empty() || keys.is_empty() || scope.is_empty() {
        s.w16.ws.said = "Not sent: name the plug-in (dev-<n>, as the plug-in browser lists it) and the keys (Ctrl+Alt+1)".into();
        return;
    }
    send(s, "shortcuts.bind_plugin", json!({"scope": scope, "device": dev, "keys": keys}), format!("Key map: {keys} loads {dev} in the {}", scope.replace('_', " ")));
}

fn scope_of(s: &App) -> String {
    let list = s.engine.desk().map(|d| d.choices("shortcuts.bind_plugin", "scope")).unwrap_or_default();
    if list.contains(&s.w16.ws.scope) { s.w16.ws.scope.clone() } else { list.first().cloned().unwrap_or_default() }
}

fn waiting(t: &Theme, d: &DeskView, cmd: &str, what: &str) -> El {
    let why = d.failure(cmd, &json!({})).map_or(format!("Reading {what}..."), |f| format!("The engine refused to read {what}: {f}"));
    group(t, "ws-none", "Workspace").child(note(t, why))
}

pub fn layouts(s: &App, t: &Theme, d: &DeskView) -> El {
    let Some(v) = d.get("window.layout_list", &json!({})) else { return waiting(t, d, "window.layout_list", "the layout library") };
    let names: Vec<&str> = v["layouts"].as_array().into_iter().flatten().filter_map(Value::as_str).collect();
    let mut list = col().key("lay-list").role("list").label("Saved layouts").w_full().gap(2.0);
    if names.is_empty() {
        list = list.child(note(t, "No layouts saved yet."));
    }
    for (i, n) in names.iter().enumerate() {
        let n = n.to_string();
        list = list.child(row().key(format!("lay-row-{i}")).role("listitem").label(format!("Layout {n}")).center_y().gap(6.0).w_full().flex_wrap()
            .child(label(n.clone(), T_LABEL, t.text).grow(1.0).min_w(80.0).truncate())
            .child(btn(t, format!("lay-apply-{i}"), "Apply", format!("Apply layout {n}"), w(WsCmd::LayoutApply(n.clone()))))
            .child(btn(t, format!("lay-replace-{i}"), "Replace", format!("Replace layout {n} with the layout on screen"), w(WsCmd::LayoutSave(Some(n.clone())))))
            .child(btn(t, format!("lay-remove-{i}"), "Remove", format!("Remove layout {n} (one undo step)"), w(WsCmd::LayoutRemove(n.clone())))));
    }
    let remembered = v["project_layout"] == true;
    let about = if v["project_layout_shown"] == true {
        "This project's layout is on screen; yours comes back in a project without one."
    } else if remembered {
        "This project remembers a layout: saved with it and put back when it opens."
    } else {
        "This project remembers no layout."
    };
    let mut project = row().gap(6.0).center_y().flex_wrap()
        .child(btn(t, "lay-project-save".into(), "Remember This Layout with the Project", "Remember the layout on screen with the project (one undo step)".into(), w(WsCmd::ProjectLayout("save"))));
    if remembered {
        project = project.child(btn(t, "lay-project-apply".into(), "Apply the Project's Layout", "Put back the layout the project remembers".into(), w(WsCmd::ProjectLayout("apply"))))
            .child(btn(t, "lay-project-clear".into(), "Forget the Project's Layout", "Forget the layout the project remembers (one undo step)".into(), w(WsCmd::ProjectLayout("clear"))));
    }
    col().key("lay-view").w_full().gap(8.0)
        .child(group(t, "lay-yours", "Window layouts")
            .child(row().key("lay-count").role("status").label(format!("Your layouts, in every project - {} of {} saved", names.len(), v["max_layouts"])).child(note(t, format!("Your layouts, in every project - {} of {} saved", names.len(), v["max_layouts"]))))
            .child(note(t, "A layout keeps the view, the open, pinned and floating panels and their sizes - not the zoom, the scroll or the selection. These are the engine's layouts of its own window; saving and applying one needs that window."))
            .child(row().gap(6.0).center_y().flex_wrap()
                .child(field(t, "lay-name", "Layout name", "Name", &s.w16.ws.layout_name, 200.0, |s| &mut s.w16.ws.layout_name, WsCmd::LayoutSave(None)))
                .child(btn(t, "lay-save".into(), "Save Layout", "Save the layout on screen under the name".into(), w(WsCmd::LayoutSave(None)))))
            .child(list))
        .child(group(t, "lay-project", "This project's layout").child(row().key("lay-project-state").role("status").label(about).child(note(t, about))).child(project))
        .child(group(t, "lay-rune", "In this window").child(note(t, "This window's own layouts (the browser, the inspector, the dock and its tab, the track height) are saved and applied in Preferences."))
            .child(row().child(btn(t, "lay-rune-prefs".into(), "This Window's Layouts...", "Open Preferences > Layouts".into(), Command::Prefs(PrefsCmd::Open(Page::Layouts))))))
        .child(result(s, t, "lay-result", "Layout"))
}

pub fn keys(s: &App, t: &Theme, d: &DeskView) -> El {
    let Some(v) = d.get("shortcuts.preset_list", &json!({})) else { return waiting(t, d, "shortcuts.preset_list", "the shipped key maps") };
    let mut list = col().key("keys-list").role("list").label("Shipped key maps").w_full().gap(6.0);
    for p in v["presets"].as_array().into_iter().flatten() {
        let (id, name) = (p["preset"].as_str().unwrap_or("").to_string(), p["name"].as_str().unwrap_or("").to_string());
        list = list.child(col().key(format!("keys-row-{id}")).role("listitem").label(format!("{name}: {} keys", p["mappings"])).w_full().gap(2.0)
            .child(row().center_y().gap(6.0).w_full()
                .child(label(format!("{name} ({} keys)", p["mappings"]), T_LABEL, t.text).grow(1.0).min_w(0.0).truncate())
                .child(btn(t, format!("keys-apply-{id}"), "Apply", format!("Apply the {name} key map (one undo step; the current keys are backed up to a file first)"), w(WsCmd::Preset(id.clone())))))
            .child(note(t, p["description"].as_str().unwrap_or(""))));
    }
    let scope = scope_of(s);
    let mut scopes = row().key("keys-scope").role("radiogroup").label("Panel").gap(6.0).center_y().flex_wrap();
    for x in d.choices("shortcuts.bind_plugin", "scope") {
        let name = x.replace('_', " ");
        scopes = scopes.child(chip(t, format!("keys-scope-{x}"), &name, format!("Panel: {name}"), scope == x, w(WsCmd::Scope(x.clone()))));
    }
    col().key("keys-view").w_full().gap(8.0)
        .child(group(t, "keys-presets", "Shipped key maps").child(note(t, "They map the engine window's menu actions; applying one needs that window.")).child(list))
        .child(group(t, "keys-plugin", "A key for a plug-in").child(note(t, "Pressing the keys in the chosen panel loads the plug-in (plugin.selected_load)."))
            .child(scopes)
            .child(row().gap(6.0).center_y().flex_wrap()
                .child(field(t, "keys-device", "Plug-in id", "dev-12", &s.w16.ws.device, 110.0, |s| &mut s.w16.ws.device, WsCmd::BindPlugin))
                .child(field(t, "keys-keys", "Keys", "Ctrl+Alt+1", &s.w16.ws.keys, 150.0, |s| &mut s.w16.ws.keys, WsCmd::BindPlugin))
                .child(btn(t, "keys-bind".into(), "Bind", "Give the plug-in the keys in the chosen panel".into(), w(WsCmd::BindPlugin)))))
        .child(group(t, "keys-rune", "In this window").child(note(t, "This window's own keys are changed, exported, imported and reset in Preferences."))
            .child(row().child(btn(t, "keys-rune-prefs".into(), "This Window's Keys...", "Open Preferences > Shortcuts".into(), Command::Prefs(PrefsCmd::Open(Page::Shortcuts))))))
        .child(result(s, t, "keys-result", "Key map"))
}
