//! The Layouts and Key Maps views of the Workspace tab (wave 4, W16).
//!
//! **Layouts** is the Qt Window Layouts menu (`LayoutMenu.cpp:142`) over the engine's library, which keeps
//! each layout with the `kind` of the window it belongs to (W20, decision D3). Save and Replace send this
//! window's as `rune`, Apply reads one back (`window.layout_get`) and puts it on screen, Remove and Forget
//! drop one: one undo step for each that changes the library or the project. A layout of the Qt window is
//! listed and can be removed; it is never applied to this window nor replaced by its layout. The project's
//! own layout comes on screen when the project opens, and the one it displaced comes back in a project
//! without one. Layouts kept on this computer only are in Preferences > Layouts.
//!
//! **Key Maps** lists the shipped keyboard maps (`shortcuts.preset_list`); Apply is
//! `shortcuts.preset_apply` on this window's actions (`keys_engine.rs`), and the plug-in key is
//! `shortcuts.bind_plugin`. The keys themselves are in Preferences > Shortcuts.

use rune::{El, col, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::DeskView;
use crate::desk_ui::{btn, chip, note};
use crate::front::{Ask, KIND, Then};
use crate::prefs::Page;
use crate::prefs_cmd::PrefsCmd;
use crate::state::*;
use crate::theme::*;
use crate::ui::label;
use crate::w10::View;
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
            Ok(n) => send(s, "window.layout_save", json!({"name": n, "replace": false, "kind": KIND, "data": data(s)}), format!("Layout: save '{n}'")),
            Err(why) => s.w16.ws.said = why,
        },
        WsCmd::LayoutSave(Some(n)) => match foreign(s, Some(&n)) {
            Some(k) => s.w16.ws.said = format!("Not sent: '{n}' is a layout of {}; save this window's under another name", owner(&k)),
            None => send(s, "window.layout_save", json!({"name": n, "replace": true, "kind": KIND, "data": data(s)}), format!("Layout: replace '{n}'")),
        },
        WsCmd::LayoutApply(n) => ask(s, json!({"name": n}), false),
        WsCmd::LayoutRemove(n) => send(s, "window.layout_remove", json!({"name": n}), format!("Layout: remove '{n}'")),
        WsCmd::ProjectLayout("save") => match foreign(s, None) {
            Some(k) => s.w16.ws.said = format!("Not sent: this project remembers a layout of {}; forget that one first", owner(&k)),
            None => send(s, "window.layout_project_save", json!({"kind": KIND, "data": data(s)}), "Layout: remember this layout with the project".into()),
        },
        WsCmd::ProjectLayout("apply") => ask(s, json!({}), true),
        WsCmd::ProjectLayout(_) => send(s, "window.layout_project_clear", json!({}), "Layout: forget the project's layout".into()),
        WsCmd::Preset(id) => send(s, "shortcuts.preset_apply", json!({"preset": id}), format!("Key map: apply {id}")),
        WsCmd::Scope(x) => s.w16.ws.scope = x,
        WsCmd::BindPlugin => bind(s),
        _ => {}
    }
}

/// This window's layout as the engine keeps it: the panels, the view, the pins and the track height.
pub fn data(s: &App) -> Value {
    let mut v = crate::prefs::layout_json(&s.current_layout());
    v["view"] = json!(s.w10.view.word());
    v["pin_browser"] = json!(s.w10.pin_browser);
    v["pin_inspector"] = json!(s.w10.pin_inspector);
    v
}

/// Who keeps layouts of a kind, in words.
fn owner(kind: &str) -> String {
    if kind == "qt" { "the engine's own (Qt) window".into() } else { format!("the front end '{kind}'") }
}

/// The kind of a saved layout (`None`: of the project's) when it is not this window's.
fn foreign(s: &App, name: Option<&str>) -> Option<String> {
    let v = s.engine.desk()?.get("window.layout_list", &json!({}))?;
    let kind = match name {
        Some(n) => v["kinds"][n].as_str(),
        None => v["project_layout_kind"].as_str(),
    };
    kind.filter(|k| !k.is_empty() && *k != KIND).map(String::from)
}

/// Read a layout from the engine; `apply` puts it on screen when the answer comes (`front::poll`).
fn ask(s: &mut App, args: Value, project: bool) {
    s.w16.ws.said.clear();
    if let Err(why) = s.engine.front_ask(Ask { reply: None, cmd: "window.layout_get".into(), args, then: Then::Layout(project) }) {
        s.w16.ws.said = why;
    }
}

/// Put a layout the engine answered on screen. A layout of another front end is never applied here.
/// `project`: the project's own; the layout on screen is put aside for a project without one.
pub fn apply(s: &mut App, v: &Value, project: bool) -> Result<Value, String> {
    let kind = v["kind"].as_str().unwrap_or("");
    let name = v["name"].as_str().unwrap_or("");
    let what = if project { "The project's layout".to_string() } else { format!("Layout '{name}'") };
    if kind != KIND {
        return Err(format!("{what} is {}'s, not this window's: nothing was changed", owner(kind)));
    }
    let l = crate::prefs::layout_of(&v["data"]).ok_or_else(|| format!("{what} is not one this version of Rune can read: nothing was changed"))?;
    let aside = data(s);
    put(s, &v["data"], &l);
    // A layout the user applies is the personal one from here on.
    s.front.aside = if project { s.front.aside.take().or(Some(aside)) } else { None };
    s.w16.ws.said = format!("{what} is on screen");
    s.status = s.w16.ws.said.clone();
    Ok(json!({"name": name, "kind": KIND, "captures": ["browser", "density", "dock", "inspector", "pins", "view"]}))
}

fn put(s: &mut App, data: &Value, l: &crate::prefs::Layout) {
    s.w10.view = [View::Mix, View::Edit].into_iter().find(|w| data["view"] == w.word()).unwrap_or_default();
    s.w10.pin_browser = data["pin_browser"] == true;
    s.w10.pin_inspector = data["pin_inspector"] == true;
    s.apply_layout(l);
}

/// Another project is open: its own layout comes on screen, or the one put aside for such a project comes back.
pub fn project_opened(s: &mut App, list: &Value) {
    if list["project_layout_kind"] == KIND {
        ask(s, json!({}), true);
    } else if let Some(d) = s.front.aside.take() {
        if let Some(l) = crate::prefs::layout_of(&d) {
            put(s, &d, &l);
        }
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
        let kind = v["kinds"][&n].as_str().unwrap_or("qt");
        let mine = kind == KIND;
        let title = if mine { n.clone() } else { format!("{n} ({})", owner(kind)) };
        let mut r = row().key(format!("lay-row-{i}")).role("listitem").label(format!("Layout {title}")).center_y().gap(6.0).w_full().flex_wrap()
            .child(label(title, T_LABEL, t.text).grow(1.0).min_w(80.0).truncate());
        // Another front end's layout means nothing here: it is listed, never applied or replaced.
        if mine {
            r = r.child(btn(t, format!("lay-apply-{i}"), "Apply", format!("Apply layout {n}"), w(WsCmd::LayoutApply(n.clone()))))
                .child(btn(t, format!("lay-replace-{i}"), "Replace", format!("Replace layout {n} with the layout on screen"), w(WsCmd::LayoutSave(Some(n.clone())))));
        }
        list = list.child(r.child(btn(t, format!("lay-remove-{i}"), "Remove", format!("Remove layout {n} (one undo step)"), w(WsCmd::LayoutRemove(n.clone())))));
    }
    let remembered = v["project_layout"] == true;
    let kind = v["project_layout_kind"].as_str().unwrap_or("");
    let about = if remembered && kind != KIND {
        format!("This project remembers a layout of {}, which this window leaves as it is.", owner(kind))
    } else if s.front.aside.is_some() {
        "This project's layout is on screen; yours comes back in a project without one.".to_string()
    } else if remembered {
        "This project remembers a layout: saved with it and put back when it opens.".to_string()
    } else {
        "This project remembers no layout.".to_string()
    };
    let mut project = row().gap(6.0).center_y().flex_wrap()
        .child(btn(t, "lay-project-save".into(), "Remember This Layout with the Project", "Remember the layout on screen with the project (one undo step)".into(), w(WsCmd::ProjectLayout("save"))));
    if remembered {
        if kind == KIND {
            project = project.child(btn(t, "lay-project-apply".into(), "Apply the Project's Layout", "Put back the layout the project remembers".into(), w(WsCmd::ProjectLayout("apply"))));
        }
        project = project.child(btn(t, "lay-project-clear".into(), "Forget the Project's Layout", "Forget the layout the project remembers (one undo step)".into(), w(WsCmd::ProjectLayout("clear"))));
    }
    col().key("lay-view").w_full().gap(8.0)
        .child(group(t, "lay-yours", "Window layouts")
            .child(row().key("lay-count").role("status").label(format!("Your layouts, in every project - {} of {} saved", names.len(), v["max_layouts"])).child(note(t, format!("Your layouts, in every project - {} of {} saved", names.len(), v["max_layouts"]))))
            .child(note(t, "A layout keeps the view, which panels show, the pins and the track height - not the zoom, the scroll or the selection. The engine keeps them, each marked with the window it belongs to."))
            .child(row().gap(6.0).center_y().flex_wrap()
                .child(field(t, "lay-name", "Layout name", "Name", &s.w16.ws.layout_name, 200.0, |s| &mut s.w16.ws.layout_name, WsCmd::LayoutSave(None)))
                .child(btn(t, "lay-save".into(), "Save Layout", "Save the layout on screen under the name".into(), w(WsCmd::LayoutSave(None)))))
            .child(list))
        .child(group(t, "lay-project", "This project's layout").child(row().key("lay-project-state").role("status").label(about.clone()).child(note(t, about))).child(project))
        .child(group(t, "lay-rune", "In this window").child(note(t, "Layouts saved in Rune's own settings file, for this computer only, are in Preferences."))
            .child(row().child(btn(t, "lay-rune-prefs".into(), "Layouts on This Computer...", "Open Preferences > Layouts".into(), Command::Prefs(PrefsCmd::Open(Page::Layouts))))))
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
        .child(group(t, "keys-presets", "Shipped key maps").child(note(t, "A map changes the keys of the actions it names, in one undo step; the keys it replaces are written to a backup file first.")).child(list))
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
