//! W20: an engine without a window and its front end, as `zene-w8` answers (measured,
//! `~/.cache/zene-rune/w20/p2.out`; the exchange is the engine's `tests/control-interface-delegation.py`):
//! - `interface.attach`, `detach`, `reply`, `get_state`: one front end at a time, on a subscribed
//!   connection; each command it handles is sent to it as an `interface_request` event and its reply is the
//!   caller's; `busy` without one within the time allowed; a lost connection detaches it.
//! - `shortcuts.*`: the attached front end's actions with the stored keys (part of the journalled state),
//!   then every other id a key is stored for. A refused clash names the action that has the key.
//! - `window.layout_save`, `layout_get`, `layout_project_save` with a front end's own `kind` and `data`.

use std::collections::{BTreeMap, HashMap};
use std::sync::mpsc::Sender;

use serde_json::{Value, json};

use super::project::{FProject, Reply};

pub type FReply = Result<Value, (String, String)>;

/// The commands a front end can take (`interface.get_state`'s `delegable`).
pub const DELEGABLE: &[&str] = &[
    "app.about", "app.help", "app.online_help", "app.tour", "arrangement.nudge", "arrangement.scroll", "arrangement.set_tool", "arrangement.zoom", "arrangement.zoom_back",
    "arrangement.zoom_forward", "arrangement.zoom_toggle", "automation.editor_mode", "collab.show_panel", "plugin.selected_editor_open", "plugin.selected_load", "task.show",
    "video.window_show", "window.accessibility_report", "window.ask", "window.attach", "window.attach_all", "window.command_palette", "window.detach", "window.detach_all",
    "window.focus_panel", "window.fullscreen", "window.get_state", "window.header_get", "window.input_meters", "window.large_clock", "window.layout_apply",
    "window.layout_project_apply", "window.livecode", "window.mixer_zones", "window.modulators", "window.note_editor_set", "window.phase_scope", "window.pin",
    "window.progression", "window.sample_editor", "window.screenshot", "window.select", "window.set_view", "window.settings", "window.shortcuts", "window.start_hub",
    "window.stay_on_top", "window.step_grid", "window.tempo_map", "window.tidy", "window.toggle", "window.tool_menu", "window.tuner", "window.undo_history",
    "window.update_check", "window.update_download_page", "window.whats_new",
];

/// The engine's tours, as `app.tour_get` answered them.
const TOURS: &str = include_str!("tours.json");
/// An 8 by 6 picture.
const PNG: &[u8] = &[137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 73, 72, 68, 82, 0, 0, 0, 8, 0, 0, 0, 6, 8, 2, 0, 0, 0, 113, 103, 72, 172, 0, 0, 0, 96, 73, 68, 65, 84, 120, 218, 21, 204, 49, 21, 68, 33, 12, 0, 193, 40, 161, 70, 4, 34, 82, 163, 100, 148, 80, 71, 4, 34, 82, 163, 232, 254, 109, 59, 239, 109, 68, 24, 97, 133, 29, 132, 19, 110, 120, 33, 98, 26, 211, 154, 246, 100, 58, 211, 157, 222, 252, 32, 141, 180, 210, 78, 210, 73, 55, 189, 252, 128, 193, 98, 251, 119, 184, 188, 239, 26, 101, 148, 85, 118, 81, 78, 185, 229, 213, 7, 109, 180, 213, 118, 211, 78, 187, 237, 181, 31, 93, 127, 60, 241, 6, 103, 243, 203, 0, 0, 0, 0, 73, 69, 78, 68, 174, 66, 96, 130];

/// The attached front end (runtime state: never journalled).
#[derive(Default)]
pub struct FFront {
    pub conn: Option<u64>,
    pub name: String,
    pub handles: Vec<String>,
    pub actions: Vec<Value>,
    pub waiting: HashMap<String, Sender<FReply>>,
    asked: u64,
    /// `meter.scope`: the one channel kept, and the frames seen since it was named.
    scope: Option<(String, i64)>,
    frames: u64,
}

fn bad(kind: &'static str, m: impl Into<String>) -> Reply {
    Err((kind, m.into()))
}

impl FFront {
    fn state(&self) -> Value {
        json!({"attached": self.conn.is_some(), "window": false, "name": self.name, "handles": self.handles, "actions": self.actions, "delegable": DELEGABLE,
            "waiting": self.waiting.len(), "reply_timeout_ms": 5000})
    }

    /// The front end went: what was waiting ends with `requires`.
    pub fn forget(&mut self, why: &str) {
        let name = std::mem::take(&mut self.name);
        for (_, tx) in self.waiting.drain() {
            let _ = tx.send(Err(("requires".into(), format!("the front end '{name}' {why} before it answered"))));
        }
        self.conn = None;
        self.handles.clear();
        self.actions.clear();
    }

    /// Hand a request over: its event line, for the attached connection.
    pub fn hand_over(&mut self, cmd: &str, args: &Value, tx: Sender<FReply>) -> Value {
        self.asked += 1;
        let id = format!("ask-{}", self.asked);
        self.waiting.insert(id.clone(), tx);
        json!({"event": "interface_request", "request": id, "command": cmd, "args": args})
    }

    pub fn command(&mut self, conn: Option<u64>, subscribed: bool, cmd: &str, a: &Value) -> Option<Reply> {
        Some(match cmd {
            "interface.get_state" => Ok(self.state()),
            "interface.attach" => {
                if self.conn.is_some() {
                    return Some(bad("busy", format!("the front end '{}' is attached", self.name)));
                }
                if conn.is_none() || !subscribed {
                    return Some(bad("refused", "a front end is sent its requests as events: call events.subscribe on this connection first"));
                }
                let handles: Vec<String> = a["handles"].as_array().into_iter().flatten().filter_map(|h| h.as_str().map(String::from)).collect();
                if let Some(h) = handles.iter().find(|h| !DELEGABLE.contains(&h.as_str())) {
                    return Some(bad("invalid_args", format!("there is no command '{h}'")));
                }
                self.conn = conn;
                self.name = a["name"].as_str().unwrap_or("").into();
                self.handles = handles;
                self.actions = a["actions"].as_array().cloned().unwrap_or_default();
                Ok(self.state())
            }
            "interface.detach" if self.conn.is_some() && self.conn == conn => {
                let name = self.name.clone();
                self.forget("detached");
                Ok(json!({"detached": true, "name": name}))
            }
            "interface.detach" => bad("not_found", "this connection is no attached front end"),
            "interface.reply" if self.conn.is_none() || self.conn != conn => bad("refused", "only the attached front end answers a request, on the connection it attached with"),
            "interface.reply" => {
                let id = a["request"].as_str().unwrap_or("");
                let answer = match (a.get("result"), a.get("error")) {
                    (Some(r), None) => Ok(r.clone()),
                    (None, Some(e)) => Err((e["kind"].as_str().unwrap_or("refused").to_string(), e["message"].as_str().unwrap_or("the front end gave no reason").to_string())),
                    _ => return Some(bad("invalid_args", "give 'result' or 'error', one of the two")),
                };
                match self.waiting.remove(id) {
                    Some(tx) => {
                        let _ = tx.send(answer);
                        Ok(json!({"request": id}))
                    }
                    None => bad("not_found", format!("no request '{id}' is waiting: it was answered, or took longer than 5000 ms")),
                }
            }
            _ => return None,
        })
    }

    /// What a front end draws itself: a tour's steps, a channel's stereo frames, a picture of the video.
    pub fn preview(&mut self, p: &FProject, cmd: &str, a: &Value, at: i64) -> Reply {
        match cmd {
            "app.tour_get" => {
                let all: Vec<Value> = serde_json::from_str(TOURS).expect("the tours are JSON");
                let name = a["name"].as_str().unwrap_or("");
                all.into_iter().find(|t| t["name"] == name).ok_or(("not_found", format!("there is no tour '{name}'")))
            }
            "meter.scope" => {
                let Some(ch) = a["channel"].as_str() else {
                    self.scope = None;
                    return Ok(json!({"active": false}));
                };
                if !p.channels.iter().any(|c| c.id == ch) {
                    return bad("not_found", format!("no mixer channel {ch} (the mixer has {})", p.channels.len()));
                }
                // The first read of a channel has no frames yet.
                let seen = match &mut self.scope {
                    Some((c, n)) if c == ch => {
                        *n += 1024;
                        *n
                    }
                    s => {
                        *s = Some((ch.into(), 0));
                        0
                    }
                };
                let n = a["points"].as_i64().unwrap_or(256).min(seen);
                let points: Vec<Value> = (0..n).map(|i| (i as f64 / 9.0).sin() * 0.5).map(|v| json!([v, v])).collect();
                Ok(json!({"active": true, "channel": ch, "points": points, "count": n, "written": seen, "correlation": 1.0}))
            }
            _ => {
                let t = a["ticks"].as_i64().unwrap_or(at);
                let v = &p.w7.rec.video;
                let Some(c) = v.iter().find(|c| c["offset"].as_i64().unwrap_or(0) <= t && t < c["end"].as_i64().unwrap_or(0)) else {
                    return Ok(json!({"clip": "", "file": "", "seconds": t as f64 / 96.0, "ticks": t}));
                };
                // As the engine: each picture a new name, the last eight kept.
                let name = |n: u64| std::env::temp_dir().join(format!("zf-frame-{}-{:p}-{n}.png", std::process::id(), v.as_ptr()));
                self.frames += 1;
                let file = name(self.frames);
                std::fs::write(&file, PNG).map_err(|e| ("io", e.to_string()))?;
                if self.frames > 8 {
                    let _ = std::fs::remove_file(name(self.frames - 8));
                }
                Ok(json!({"clip": c["id"], "clip_seconds": (t - c["offset"].as_i64().unwrap_or(0)) as f64 / 96.0, "file": file.display().to_string(), "height": 6, "width": 8, "seconds": t as f64 / 96.0, "ticks": t}))
            }
        }
    }

    /// A command this very connection answers: it cannot ask the engine for it.
    pub fn owns(&self, conn: Option<u64>, cmd: &str) -> bool {
        self.conn.is_some() && self.conn == conn && self.handles.iter().any(|h| h == cmd)
    }
}

/// The edits that announce `shortcuts_changed`.
pub const KEY_EDITS: &[&str] = &["shortcuts.set", "shortcuts.reset", "shortcuts.import", "shortcuts.preset_apply", "shortcuts.bind_plugin"];

impl FW20 {
    /// `shortcuts.*` on the attached front end's actions and the stored keys.
    fn shortcuts(&mut self, cmd: &str, a: &Value) -> Option<Reply> {
        let keys = &mut self.keys;
        let id = a["id"].as_str().unwrap_or("");
        let text = |v: &Value, k: &str| v[k].as_str().unwrap_or("").to_string();
        let mut rows: Vec<(String, String, String)> = self.actions.iter().map(|x| (text(x, "id"), text(x, "command"), text(x, "default_chord"))).collect();
        rows.extend(keys.keys().filter(|k| !self.actions.iter().any(|x| x["id"] == **k)).map(|k| (k.clone(), String::new(), String::new())));
        let now = |keys: &BTreeMap<String, String>, r: &(String, String, String)| keys.get(&r.0).cloned().unwrap_or_else(|| r.2.clone());
        let known = |id: &str| rows.iter().any(|r| r.0 == id);
        let none = |id: &str| bad("not_found", format!("no action '{id}' (shortcuts.list names them)"));
        Some(match cmd {
            "shortcuts.list" => {
                // A panel's own bindings are not listed without its window.
                if a["scope"].as_str().is_some_and(|s| !s.is_empty()) {
                    rows.clear();
                }
                let of: Vec<String> = rows.iter().map(|r| now(keys, r)).collect();
                let list: Vec<Value> = rows.iter().enumerate().map(|(i, r)| {
                    let clash: Vec<&str> = rows.iter().enumerate().filter(|(j, _)| *j != i && !of[i].is_empty() && of[*j] == of[i]).map(|(_, x)| x.0.as_str()).collect();
                    json!({"command": r.1, "conflict": clash.join(", "), "default": r.2, "id": r.0, "keys": of[i], "overridden": keys.contains_key(&r.0), "scope": ""})
                }).collect();
                let count = |f: fn(&Value) -> bool| list.iter().filter(|b| f(b)).count();
                Ok(json!({"conflict_count": count(|b| b["conflict"] != ""), "overridden_count": count(|b| b["overridden"] == true), "count": list.len(), "bindings": list,
                    "scopes": ["arranger", "note_editor", "automation_editor", "perform"]}))
            }
            "shortcuts.set" => {
                if !known(id) {
                    return Some(none(id));
                }
                let new = text(a, "keys");
                let had: Vec<String> = rows.iter().filter(|r| r.0 != id && !new.is_empty() && now(keys, r) == new).map(|r| r.0.clone()).collect();
                if !had.is_empty() && a["force"] != true {
                    return Some(bad("refused", format!("{new} is already {}'s key in the menu map; pass force: true to move it here", had.join(", "))));
                }
                let previous = rows.iter().find(|r| r.0 == id).map(|r| now(keys, r)).unwrap_or_default();
                for h in &had {
                    keys.insert(h.clone(), String::new());
                }
                keys.insert(id.into(), new.clone());
                Ok(json!({"cleared": had, "id": id, "keys": new, "previous": previous, "scope": ""}))
            }
            "shortcuts.reset" if !id.is_empty() => {
                if !known(id) {
                    return Some(none(id));
                }
                Ok(json!({"reset": keys.remove(id).is_some() as i64}))
            }
            "shortcuts.reset" => {
                let n = keys.len();
                keys.clear();
                Ok(json!({"reset": n}))
            }
            "shortcuts.import" => {
                let given = match a["file"].as_str() {
                    Some(f) => match std::fs::read_to_string(f).ok().and_then(|t| serde_json::from_str::<Value>(&t).ok()) {
                        Some(v) => v["overrides"].clone(),
                        None => return Some(bad("refused", format!("cannot read '{f}'"))),
                    },
                    None => a["overrides"].clone(),
                };
                if a["replace"] == true {
                    keys.clear();
                }
                let given: Vec<(String, String)> = given.as_object().into_iter().flatten().map(|(k, v)| (k.clone(), v.as_str().unwrap_or("").to_string())).collect();
                let unknown: Vec<&String> = given.iter().map(|g| &g.0).filter(|k| !known(k)).collect();
                let r = json!({"conflicts": [], "imported": given.len(), "invalid": [], "panels": 0, "unknown": unknown});
                keys.extend(given);
                Ok(r)
            }
            "shortcuts.export" => {
                let file = text(a, "file");
                let v = json!({"overrides": keys, "panels": {}});
                match std::fs::write(&file, v.to_string()) {
                    Ok(()) => Ok(json!({"bindings": rows.len(), "file": file, "overrides": keys.len(), "panels": 0})),
                    Err(e) => bad("refused", format!("{file}: {e}")),
                }
            }
            "shortcuts.preset_apply" => {
                let maps: [(&str, &str, &[(&str, &str)]); 2] = [
                    ("accessibility", "Accessibility", &[("window.command_palette", "Ctrl+Shift+P"), ("transport.record", "Ctrl+R"), ("control.undo", "Ctrl+Z"), ("control.redo", "Ctrl+Shift+Z"), ("project.save", "Ctrl+S"), ("project.open", "Ctrl+O"), ("app.help", "F1")]),
                    ("ableton-live", "Ableton Live", &[("transport.record", "F9"), ("control.undo", "Ctrl+Z"), ("control.redo", "Ctrl+Shift+Z"), ("project.save", "Ctrl+S"), ("project.open", "Ctrl+O")]),
                ];
                let want = text(a, "preset");
                let Some((id, name, map)) = maps.iter().find(|m| m.0 == want) else { return Some(bad("not_found", format!("no shortcut preset '{want}' (shortcuts.preset_list names accessibility, ableton-live, fl-studio, logic-pro)"))) };
                keys.clear();
                let (mut mapped, mut unknown) = (Vec::new(), Vec::new());
                for (c, k) in map.iter() {
                    match rows.iter().find(|r| r.1 == *c) {
                        Some(r) => {
                            keys.insert(r.0.clone(), k.to_string());
                            mapped.push(*c);
                        }
                        None => unknown.push(*c),
                    }
                }
                Ok(json!({"backup": "shortcuts-backup.json", "conflicts": [], "imported": mapped.len(), "invalid": [], "mapped": mapped, "name": name, "preset": id, "unknown": unknown}))
            }
            "shortcuts.bind_plugin" => {
                let dev = a["device"].as_str().unwrap_or("");
                if dev.strip_prefix("dev-").is_none_or(|n| n.is_empty() || !n.bytes().all(|b| b.is_ascii_digit())) {
                    return Some(bad("invalid_args", format!("'{dev}' is not a device id of the form dev-<n>")));
                }
                let new = text(a, "keys");
                if new.is_empty() {
                    return Some(bad("invalid_args", "name the keys (Unbind on its row removes a binding)"));
                }
                let mut all: Vec<Value> = super::library::plugins()["devices"].as_array().cloned().unwrap_or_default();
                all.extend(super::mixer::effects());
                let Some(d) = all.iter().find(|d| d["id"] == dev) else { return Some(bad("not_found", format!("no device {dev} (the build lists {} devices)", all.len()))) };
                let scope = text(a, "scope");
                let panel = match scope.as_str() { "arranger" => "Arranger", "note_editor" => "Note Editor", "automation_editor" => "Automation Editor", _ => "Perform" };
                // Stored, and in no list without the panel's window: as measured, `previous` stays empty too.
                self.panels.insert(format!("{scope}/{}", text(d, "name")), new.clone());
                Ok(json!({"cleared": [], "device": d["name"], "display_name": d["display_name"], "id": format!("{panel} \u{25b8} Load Plug-in \u{25b8} {}", text(d, "name")), "keys": new, "previous": "", "scope": scope}))
            }
            _ => return None,
        })
    }
}

/// Another front end's layouts, by name: (kind, data). A name in the library without one is the Qt window's.
pub type Layouts = BTreeMap<String, (String, Value)>;

pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let s = &p.w16.shell;
    match cmd {
        "window.layout_get" => Some(match a["name"].as_str() {
            Some(n) if s.layouts.iter().any(|l| l == n) => {
                let (kind, data) = p.w20.layouts.get(n).cloned().unwrap_or(("qt".into(), json!({"view": "arrange"})));
                Ok(json!({"name": n, "kind": kind, "data": data}))
            }
            Some(n) => bad("not_found", format!("no saved layout '{n}'")),
            None if s.project_layout => {
                let (kind, data) = p.w20.project_layout.clone().unwrap_or(("qt".into(), json!({"view": "arrange"})));
                Ok(json!({"name": "", "kind": kind, "data": data}))
            }
            None => bad("not_found", "this project remembers no layout"),
        }),
        "window.layout_list" => {
            let kinds: serde_json::Map<String, Value> = s.layouts.iter().map(|l| (l.clone(), json!(p.w20.layouts.get(l).map_or("qt", |x| x.0.as_str())))).collect();
            let project = if s.project_layout { p.w20.project_layout.as_ref().map_or("qt", |x| x.0.as_str()) } else { "" };
            Some(Ok(json!({"kinds": kinds, "layouts": s.layouts, "max_layouts": 32, "project_layout": s.project_layout, "project_layout_kind": project, "project_layout_shown": false})))
        }
        "view.announcements" if a["level"].is_null() => Some(Ok(json!({"level": p.w20.level()}))),
        "shortcuts.list" | "shortcuts.export" => p.w20.clone().shortcuts(cmd, a),
        _ => None,
    }
}

pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if cmd == "view.announcements" {
        let previous = p.w20.level().to_string();
        let new = a["level"].as_str().unwrap_or("");
        if !["all", "errors", "off"].contains(&new) {
            return Some(bad("invalid_args", "level: value not in the allowed set"));
        }
        p.w20.announce = Some(new.into());
        return Some(Ok(json!({"level": new, "previous": previous})));
    }
    if KEY_EDITS.contains(&cmd) {
        return p.w20.shortcuts(cmd, a);
    }
    if !matches!(cmd, "window.layout_save" | "window.layout_project_save") {
        return None;
    }
    let (kind, data) = match (a["kind"].as_str(), a.get("data")) {
        (None, None) => return Some(bad("requires", "this instance has no window whose layout could be saved: a front end gives its own as 'kind' and 'data'")),
        (Some(k), Some(d)) if k != "qt" => (k.to_string(), d.clone()),
        _ => return Some(bad("invalid_args", "a front end's layout is its own 'kind' (not \"qt\") and its 'data'")),
    };
    if cmd == "window.layout_project_save" {
        let replaced = std::mem::replace(&mut p.w16.shell.project_layout, true);
        p.w20.project_layout = Some((kind, data));
        return Some(Ok(json!({"captures": ["data", "kind"], "changed": true, "replaced": replaced})));
    }
    let name = a["name"].as_str().unwrap_or("").trim().to_string();
    let there = p.w16.shell.layouts.contains(&name);
    if name.is_empty() {
        return Some(bad("invalid_args", "a layout needs a name"));
    }
    if there && a["replace"] == false {
        return Some(bad("refused", format!("a layout named '{name}' is saved already: choose another name, or replace it (Window Layouts > Replace)")));
    }
    if !there {
        p.w16.shell.layouts.push(name.clone());
        p.w16.shell.layouts.sort();
    }
    p.w20.layouts.insert(name.clone(), (kind, data));
    Some(Ok(json!({"captures": ["data", "kind"], "count": p.w16.shell.layouts.len(), "max_layouts": 32, "name": name, "replaced": there})))
}

/// What of this is stored with the project or the settings, and so journalled.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct FW20 {
    pub keys: BTreeMap<String, String>,
    /// Plug-in keys by panel: "scope/device".
    pub panels: BTreeMap<String, String>,
    /// The attached front end's actions: runtime state, kept across an undo (`mod.rs`).
    pub actions: Vec<Value>,
    pub layouts: Layouts,
    pub project_layout: Option<(String, Value)>,
    /// `view.announcements`; `None`: the default.
    pub announce: Option<String>,
}

impl FW20 {
    fn level(&self) -> &str {
        self.announce.as_deref().unwrap_or("all")
    }
}
