//! Wave 4, W16 (second part): the interface preferences the engine keeps and answers without a main
//! window, as the real engine does (measured on 0.4.0-alpha.8838, `~/.cache/zene-tmp/rune-w16/probe/`
//! `p10.out`, `p11.out`, `p12.out`):
//! - `window.appearance`: no argument reads; a field left out keeps its value; `density` (the older
//!   field) sets accessible mode when `accessible` is not given; `font_scale` sets the zoom when
//!   `scale` is not given; the zoom is held to 0.5..3; a call that changes nothing is no undo step.
//! - `window.layout_list`, `window.layout_remove` (one step, `not_found` for an unknown name),
//!   `window.layout_project_clear` (one step, `not_found` when the project remembers none).
//! - `window.layout_save`, `layout_apply`, `layout_project_save`, `layout_project_apply`,
//!   `shortcuts.preset_apply` and `shortcuts.bind_plugin` need the Qt window: refused `requires`.
//! - `shortcuts.preset_list`: the four shipped maps.
//! - `controller.script_start`, `script_state`, `script_stop` (`p13.out`): running scripts are device
//!   state, no undo step and kept across undo. The file must be absolute and readable; this fake
//!   does not run Lua, so a script's syntax error (the real engine refuses it with the Lua message)
//!   and its counters (always 0 here) are not mirrored.

use serde_json::{Value, json};

use super::project::{FProject, Reply};

#[derive(Clone, Debug, PartialEq)]
pub struct FShell {
    pub scale: f64,
    pub palette: String,
    pub accessible: bool,
    pub workspace: String,
    /// A look was changed since the start (`restart_pending`).
    pub pending: bool,
    /// The personal layout library's names (the Qt window saves them; kept sorted as the engine lists them).
    pub layouts: Vec<String>,
    /// Whether the project remembers a layout of its own.
    pub project_layout: bool,
    /// The last `window.appearance` changed nothing (no undo step: `FProject::unchanged`).
    pub unchanged: bool,
    /// Running controller scripts: (name, path, input, output).
    pub scripts: Vec<(String, String, String, String)>,
}

/// Device state: answered as edits, never an undo step.
pub const NOT_JOURNALLED: &[&str] = &["controller.script_start", "controller.script_stop"];

impl Default for FShell {
    fn default() -> Self {
        FShell { scale: 1.0, palette: "dark".into(), accessible: false, workspace: "standard".into(), pending: false, layouts: Vec::new(), project_layout: false, unchanged: false, scripts: Vec::new() }
    }
}

pub const NOTE: &str = "Saved. The interface keeps its current look until Zene Studio is restarted; the change applies from the next start.";

fn needs_window(cmd: &str) -> (&'static str, String) {
    ("requires", format!("command '{cmd}' requires an interface: this instance has no main window"))
}

fn look(s: &FShell) -> Value {
    json!({"accessible": s.accessible, "applies": "next_start", "applies_note": NOTE, "density": if s.accessible { "comfortable" } else { "standard" }, "font_scale": 1,
        "palette": s.palette, "restart_pending": s.pending, "restart_required": true, "scale": s.scale, "workspace": s.workspace})
}

fn one_of(a: &Value, key: &str, allowed: &[&str]) -> Result<Option<String>, (&'static str, String)> {
    match a.get(key) {
        None => Ok(None),
        Some(v) => match v.as_str() {
            Some(x) if allowed.contains(&x) => Ok(Some(x.to_string())),
            Some(_) => Err(("invalid_args", format!("{key}: value not in the allowed set"))),
            None => Err(("invalid_args", format!("{key}: expected string"))),
        },
    }
}

fn presets() -> Value {
    let p = |id: &str, name: &str, n: i64, text: &str| json!({"description": text, "mappings": n, "name": name, "preset": id});
    json!({"count": 4, "presets": [
        p("accessibility", "Accessibility", 7, "A keyboard-first map: the command palette and the everyday record, undo, redo and save/open actions stay on easy keys. Every menu action this map does not name keeps its own default."),
        p("ableton-live", "Ableton Live", 5, "Zene's corresponding menu actions on Live's familiar keys: F9 records, Ctrl+Z undoes, Ctrl+S saves and Ctrl+O opens. It maps Zene actions; it does not import Live sets."),
        p("fl-studio", "FL Studio", 5, "Zene's corresponding menu actions on FL Studio's familiar keys: R records, Ctrl+Z undoes, Ctrl+S saves and Ctrl+O opens. It maps Zene actions; it does not import FL projects."),
        p("logic-pro", "Logic Pro", 5, "Zene's corresponding menu actions on Logic's familiar keys: R records, Ctrl+Z undoes, Ctrl+S saves and Ctrl+O opens. It maps Zene actions; it does not import Logic projects."),
    ]})
}

pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let s = &p.w16.shell;
    match cmd {
        "window.appearance" if a.as_object().is_none_or(|o| o.is_empty()) => Some(Ok(look(s))),
        "window.layout_list" => Some(Ok(json!({"layouts": s.layouts, "max_layouts": 32, "project_layout": s.project_layout, "project_layout_shown": false}))),
        "shortcuts.preset_list" => Some(Ok(presets())),
        "controller.script_state" => Some(match a["name"].as_str() {
            Some(n) => s.scripts.iter().find(|x| x.0 == n).map(|x| json!({"count": 1, "scripts": [script(x)]})).ok_or_else(|| not_running(n)),
            None => Ok(json!({"count": s.scripts.len(), "scripts": s.scripts.iter().map(script).collect::<Vec<_>>()})),
        }),
        _ => None,
    }
}

fn not_running(name: &str) -> (&'static str, String) {
    ("not_found", format!("no controller script '{name}' is running"))
}

fn script(x: &(String, String, String, String)) -> Value {
    json!({"commands": 0, "dropped": 0, "errors": 0, "faulted": false, "feedback_sent": 0, "handled": 0, "input": x.2, "last_error": "", "log": [], "name": x.0, "output": x.3,
        "output_port_lost": false, "path": x.1, "port_losses": 0, "port_lost": false, "received": 0, "reconnects": 0, "running": true})
}

fn script_start(s: &mut FShell, a: &Value) -> Reply {
    let text = |k: &str| a[k].as_str().unwrap_or("").to_string();
    let (name, path) = (text("name"), text("path"));
    if !std::path::Path::new(&path).is_absolute() {
        return Err(("invalid_args", "'path' must be an absolute file path".into()));
    }
    if name.is_empty() {
        return Err(("refused", "a controller script needs a name".into()));
    }
    if std::fs::read(&path).is_err() {
        return Err(("refused", format!("cannot read the script '{path}'")));
    }
    let x = (name.clone(), path, text("input"), text("output"));
    s.scripts.retain(|y| y.0 != name);
    s.scripts.push(x.clone());
    Ok(script(&x))
}

fn appearance(s: &mut FShell, a: &Value) -> Reply {
    let palette = one_of(a, "palette", &["dark", "high_contrast", "light"])?;
    let workspace = one_of(a, "workspace", &["standard", "touch"])?;
    let density = one_of(a, "density", &["standard", "comfortable", "touch"])?;
    let before = s.clone();
    if let Some(z) = a.get("scale").or(a.get("font_scale")).and_then(Value::as_f64) {
        s.scale = z.clamp(0.5, 3.0);
    }
    if let Some(x) = palette {
        s.palette = x;
    }
    if let Some(x) = workspace {
        s.workspace = x;
    }
    match (a.get("accessible").and_then(Value::as_bool), density) {
        (Some(on), _) => s.accessible = on,
        (None, Some(d)) => s.accessible = d != "standard",
        _ => {}
    }
    s.unchanged = false;
    s.unchanged = *s == FShell { unchanged: false, ..before.clone() };
    s.pending |= !s.unchanged;
    Ok(look(s))
}

pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let s = &mut p.w16.shell;
    let name = a["name"].as_str().unwrap_or("").trim().to_string();
    Some(match cmd {
        "window.appearance" => appearance(s, a),
        "window.layout_remove" => match s.layouts.iter().position(|l| *l == name) {
            Some(i) => {
                s.layouts.remove(i);
                Ok(json!({"count": s.layouts.len(), "name": name}))
            }
            None => Err(("not_found", format!("no saved layout '{name}'"))),
        },
        "window.layout_project_clear" if s.project_layout => {
            s.project_layout = false;
            Ok(json!({"cleared": true}))
        }
        "window.layout_project_clear" => Err(("not_found", "this project remembers no layout".into())),
        "window.layout_save" | "window.layout_apply" | "window.layout_project_save" | "window.layout_project_apply" | "shortcuts.preset_apply" => Err(needs_window(cmd)),
        "shortcuts.bind_plugin" => Err(bind_plugin(a)),
        "controller.script_start" => script_start(s, a),
        "controller.script_stop" => match s.scripts.iter().position(|x| x.0 == name) {
            Some(i) => {
                s.scripts.remove(i);
                Ok(json!({"name": name, "stopped": true}))
            }
            None => Err(not_running(&name)),
        },
        _ => return None,
    })
}

/// `shortcuts.bind_plugin` checks the device's form and the keys, then fails on the `shortcuts.set` it runs.
fn bind_plugin(a: &Value) -> (&'static str, String) {
    let dev = a["device"].as_str().unwrap_or("");
    if dev.strip_prefix("dev-").is_none_or(|n| n.is_empty() || !n.bytes().all(|b| b.is_ascii_digit())) {
        return ("invalid_args", format!("'{dev}' is not a device id of the form dev-<n>"));
    }
    if a["keys"].as_str().unwrap_or("").is_empty() {
        return ("invalid_args", "name the keys (Unbind on its row removes a binding)".into());
    }
    needs_window("shortcuts.set")
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_look_the_layout_library_and_the_key_maps_answer_as_the_engine_does() {
        let mut p = FProject::with_tracks(&[], 120);
        let get = |p: &FProject, c: &str| read(p, c, &json!({})).unwrap().unwrap();
        let set = |p: &mut FProject, c: &str, a: Value| edit(p, c, &a).unwrap();
        assert_eq!(get(&p, "window.appearance"), json!({"accessible": false, "applies": "next_start", "applies_note": NOTE, "density": "standard", "font_scale": 1, "palette": "dark", "restart_pending": false, "restart_required": true, "scale": 1.0, "workspace": "standard"}));
        let r = set(&mut p, "window.appearance", json!({"workspace": "touch"})).unwrap();
        assert_eq!((r["workspace"].as_str(), r["restart_pending"].as_bool(), p.w16.shell.unchanged), (Some("touch"), Some(true), false));
        set(&mut p, "window.appearance", json!({"workspace": "touch"})).unwrap();
        assert!(p.w16.shell.unchanged, "the same value again is no step");
        // The older density field sets accessible mode, and reads back as comfortable while it is on.
        assert_eq!(set(&mut p, "window.appearance", json!({"density": "touch"})).unwrap()["density"], "comfortable");
        assert!(p.w16.shell.accessible);
        assert_eq!(set(&mut p, "window.appearance", json!({"accessible": true, "density": "standard"})).unwrap()["accessible"], true, "'accessible' wins over 'density'");
        assert_eq!(set(&mut p, "window.appearance", json!({"scale": 5})).unwrap()["scale"], 3.0);
        assert_eq!(set(&mut p, "window.appearance", json!({"font_scale": 0.4})).unwrap()["scale"], 0.5);
        assert_eq!(set(&mut p, "window.appearance", json!({"palette": "x"})).unwrap_err().1, "palette: value not in the allowed set");
        assert!(read(&p, "window.appearance", &json!({"palette": "light"})).is_none(), "with a field it is an edit");
        // The layout library.
        p.w16.shell.layouts = vec!["Edit wide".into(), "Mix".into()];
        p.w16.shell.project_layout = true;
        assert_eq!(get(&p, "window.layout_list"), json!({"layouts": ["Edit wide", "Mix"], "max_layouts": 32, "project_layout": true, "project_layout_shown": false}));
        assert_eq!(set(&mut p, "window.layout_remove", json!({"name": "Mix"})).unwrap(), json!({"count": 1, "name": "Mix"}));
        assert_eq!(set(&mut p, "window.layout_remove", json!({"name": "Mix"})).unwrap_err(), ("not_found", "no saved layout 'Mix'".to_string()));
        assert_eq!(set(&mut p, "window.layout_project_clear", json!({})).unwrap(), json!({"cleared": true}));
        assert_eq!(set(&mut p, "window.layout_project_clear", json!({})).unwrap_err().1, "this project remembers no layout");
        for c in ["window.layout_save", "window.layout_apply", "window.layout_project_save", "window.layout_project_apply", "shortcuts.preset_apply"] {
            assert_eq!(set(&mut p, c, json!({"name": "A"})).unwrap_err(), ("requires", format!("command '{c}' requires an interface: this instance has no main window")));
        }
        assert_eq!(get(&p, "shortcuts.preset_list")["presets"][1]["preset"], "ableton-live");
        let bind = |p: &mut FProject, d: &str, k: &str| set(p, "shortcuts.bind_plugin", json!({"scope": "arranger", "device": d, "keys": k})).unwrap_err().1;
        assert_eq!(bind(&mut p, "dev-1", "Ctrl+Alt+1"), "command 'shortcuts.set' requires an interface: this instance has no main window");
        assert_eq!(bind(&mut p, "tripleoscillator", "Ctrl+Alt+1"), "'tripleoscillator' is not a device id of the form dev-<n>");
        assert_eq!(bind(&mut p, "dev-1", ""), "name the keys (Unbind on its row removes a binding)");
        // Controller scripts.
        let lua = std::env::temp_dir().join(format!("zl-w16-{}-pad.lua", std::process::id()));
        std::fs::write(&lua, "function on_midi(event) end\n").unwrap();
        let path = lua.display().to_string();
        assert_eq!(get(&p, "controller.script_state"), json!({"count": 0, "scripts": []}));
        assert_eq!(set(&mut p, "controller.script_start", json!({"name": "a", "path": "relative.lua"})).unwrap_err(), ("invalid_args", "'path' must be an absolute file path".to_string()));
        assert_eq!(set(&mut p, "controller.script_start", json!({"name": "a", "path": "/nonexistent/x.lua"})).unwrap_err(), ("refused", "cannot read the script '/nonexistent/x.lua'".to_string()));
        assert_eq!(set(&mut p, "controller.script_start", json!({"name": "", "path": path})).unwrap_err().1, "a controller script needs a name");
        let r = set(&mut p, "controller.script_start", json!({"name": "pad", "path": path})).unwrap();
        assert_eq!((r["running"].clone(), r["input"].clone(), r["path"].clone()), (json!(true), json!(""), json!(path)));
        set(&mut p, "controller.script_start", json!({"name": "pad", "path": path})).unwrap();
        assert_eq!(get(&p, "controller.script_state")["count"], 1, "a script of the same name is replaced");
        assert_eq!(read(&p, "controller.script_state", &json!({"name": "x"})).unwrap().unwrap_err(), ("not_found", "no controller script 'x' is running".to_string()));
        assert_eq!(set(&mut p, "controller.script_stop", json!({"name": "pad"})).unwrap(), json!({"name": "pad", "stopped": true}));
        assert_eq!(set(&mut p, "controller.script_stop", json!({"name": "pad"})).unwrap_err().1, "no controller script 'pad' is running");
        let _ = std::fs::remove_file(&lua);
    }
}
