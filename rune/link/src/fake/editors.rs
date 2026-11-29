//! The fake engine's plug-in editor windows (Q050-515), in the shapes the real engine answers with
//! `--engine --editors` on an X display (measured 2026-11-29 on `0.4.0-alpha.8823+a400ea3`):
//! `plugin.editor_open` (placement fields in the reply only when the call gave `parent` or `on_top`;
//! an open editor asked again with the same placement is brought forward; another placement closes
//! and reopens it), `plugin.editor_close` (`was_open`), `plugin.editor_get_state`, and the
//! `plugin_editor` event lines (no `seq`) a subscribed connection receives.
//!
//! Interface state, not project state: nothing here is journalled or saved. Which devices have an
//! editor of their own follows the engine: hosted CLAP and VST3 plug-ins do, the built-ins refuse
//! ("this plug-in has no editor of its own"). Windows are numbers; nothing is drawn.

use serde_json::{Value, json};

use super::project::{FProject, Reply};

/// Plug-in keys whose devices open an editor of their own (the engine's hosted formats).
pub const WITH_EDITOR: &[&str] = &["clapeffect", "clapinstrument", "vst3effect", "vst3instrument"];

#[derive(Clone, Debug, PartialEq)]
pub struct FEditor {
    pub target: String,
    pub plugin: String,
    pub name: String,
    pub window: u64,
    pub parent: Option<u64>,
    pub on_top: bool,
}

#[derive(Clone, Debug)]
pub struct FEditors {
    /// `None`: editors can open. `Some(reason)`: the engine started without them (the reason is
    /// `control.ping`'s `editors_reason` and `plugin.editor_get_state`'s `reason`).
    pub unavailable: Option<String>,
    pub open: Vec<FEditor>,
    /// Foreign windows that are "not there" (a dead parent is refused `not_found`).
    pub dead_windows: Vec<u64>,
    next_window: u64,
}

impl Default for FEditors {
    fn default() -> Self {
        FEditors { unavailable: None, open: Vec::new(), dead_windows: Vec::new(), next_window: 0x40_0007 }
    }
}

/// An event line for `e` (without the subscription field, which the writer does not add here).
pub fn event_line(kind: &str, reason: &str, e: &FEditor, session: &str, project_seq: u64) -> String {
    format!("{}\n", json!({"event": "plugin_editor", "kind": kind, "reason": reason, "target": e.target, "plugin": e.plugin, "name": e.name, "window": e.window, "parent": e.parent, "on_top": e.on_top, "session": session, "project_seq": project_seq}))
}

/// The device `plugin` on `target` (its plug-in key and readable name), as the engine resolves it.
fn device(p: &FProject, target: &str, plugin: &str) -> Result<(String, String), (&'static str, String)> {
    if !p.tracks.iter().any(|t| t.id == target) && !p.channels.iter().any(|c| c.id == target) {
        return Err(("not_found", format!("no track or channel {target}")));
    }
    if plugin == "inst" {
        return p.instruments.get(target).map(|d| (d.plugin.clone(), d.name.clone())).ok_or(("not_found", format!("target {target} carries no instrument")));
    }
    p.chains.get(target).and_then(|c| c.iter().find(|d| d.id == plugin)).map(|d| (d.plugin.clone(), d.name.clone())).ok_or(("not_found", format!("no device {plugin} on {target}")))
}

impl FEditors {
    pub fn ping_fields(&self) -> Value {
        match &self.unavailable {
            None => json!({"editors": true}),
            Some(r) => json!({"editors": false, "editors_reason": r}),
        }
    }

    pub fn state(&self) -> Value {
        let editors: Vec<Value> = self.open.iter().map(|e| json!({"target": e.target, "plugin": e.plugin, "name": e.name, "window": e.window, "parent": e.parent, "on_top": e.on_top})).collect();
        let mut v = json!({"editors": editors, "editors_available": self.unavailable.is_none(), "window_system": if self.unavailable.is_none() { "x11" } else { "none" }});
        if let Some(r) = &self.unavailable {
            v["reason"] = json!(r);
        }
        v
    }

    /// `plugin.editor_open` / `plugin.editor_close`. Returns the reply and the event lines to write
    /// (kind, reason, editor).
    pub fn command(&mut self, p: &FProject, cmd: &str, a: &Value) -> (Reply, Vec<(&'static str, &'static str, FEditor)>) {
        let mut events = Vec::new();
        let r = self.run(p, cmd, a, &mut events);
        (r, events)
    }

    fn run(&mut self, p: &FProject, cmd: &str, a: &Value, events: &mut Vec<(&'static str, &'static str, FEditor)>) -> Reply {
        let (target, plugin) = (a["target"].as_str().unwrap_or(""), a["plugin"].as_str().unwrap_or(""));
        if let Some(r) = &self.unavailable {
            return Err(("requires", format!("plug-in editors need a display: {r}")));
        }
        let (key, name) = device(p, target, plugin)?;
        let at = self.open.iter().position(|e| e.target == target && e.plugin == plugin);
        if cmd == "plugin.editor_close" {
            let was_open = at.is_some();
            if let Some(i) = at {
                events.push(("closed", "command", self.open.remove(i)));
            }
            return Ok(json!({"target": target, "plugin": plugin, "name": name, "open": false, "was_open": was_open}));
        }
        let placed = a.get("parent").is_some() || a.get("on_top").is_some();
        let parent = match &a["parent"] {
            Value::Null => None,
            v => match v.as_u64().filter(|n| *n > 0 && *n <= 0xffff_ffff) {
                Some(n) => Some(n),
                None => return Err(("invalid_args", format!("parent: {v} is not an X11 window id"))),
            },
        };
        let on_top = a["on_top"].as_bool().unwrap_or(false);
        if !WITH_EDITOR.contains(&key.as_str()) {
            return Err(("refused", format!("{target}/{plugin} ({name}): this plug-in has no editor of its own")));
        }
        if let Some(n) = parent.filter(|n| self.dead_windows.contains(n)) {
            return Err(("not_found", format!("parent window 0x{n:x} is not a window on this display")));
        }
        if let Some(i) = at {
            // Brought forward; another placement closes it and opens it there.
            if placed && (self.open[i].parent != parent || self.open[i].on_top != on_top) {
                events.push(("closed", "command", self.open.remove(i)));
            } else {
                return Ok(reply(&self.open[i], &name, placed));
            }
        }
        let e = FEditor { target: target.into(), plugin: plugin.into(), name: name.clone(), window: self.next_window, parent, on_top };
        self.next_window += 0x11;
        self.open.push(e.clone());
        events.push(("opened", "command", e.clone()));
        Ok(reply(&e, &name, placed))
    }

    /// The editors a removed device or a replaced project takes with it (reason `host`).
    pub fn gone(&mut self, p: &FProject) -> Vec<FEditor> {
        let (keep, gone): (Vec<FEditor>, Vec<FEditor>) = std::mem::take(&mut self.open).into_iter().partition(|e| device(p, &e.target, &e.plugin).is_ok());
        self.open = keep;
        gone
    }

    /// The user closed `target`/`plugin`'s editor from its own window (the title bar's close).
    pub fn close_from_window(&mut self, target: &str, plugin: &str) -> Option<FEditor> {
        let i = self.open.iter().position(|e| e.target == target && e.plugin == plugin)?;
        Some(self.open.remove(i))
    }
}

fn reply(e: &FEditor, name: &str, placed: bool) -> Value {
    let mut v = json!({"target": e.target, "plugin": e.plugin, "name": name, "open": true});
    if placed {
        v["window"] = json!(e.window);
        v["parent"] = json!(e.parent);
        v["on_top"] = json!(e.on_top);
        v["window_system"] = json!("x11");
    }
    v
}
