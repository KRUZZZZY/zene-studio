//! Plug-in editor windows (Q050-515), as the engine reports them (Q050-522).
//!
//! A hosted plug-in's own editor is a native window of the ENGINE process: `plugin.editor_open
//! {target, plugin, parent?, on_top?}` opens it (or brings an open one forward), `plugin.editor_close`
//! closes it, `plugin.editor_get_state` lists the open ones and says whether editors can open at all
//! (`editors_available`, with the `reason` when not), and a subscribed connection gets one
//! `plugin_editor` line per editor that opens or closes (`reason`: `command`, `window` for the
//! window's own close button, `host` when the device or project went or the engine quit). These lines
//! carry no `seq`: they are not project changes (`docs/PLUGIN-COMPATIBILITY.md`, "Editors beside a
//! front end's window").
//!
//! `parent` is a top-level window of the front end by its native id on the engine's window system;
//! the engine makes the editor a dialog transient for it, so the window manager keeps it above the
//! front end. Only X11 has that relation today: elsewhere `on_top` is the fallback (a front end on
//! native Wayland has no X11 id to give; macOS has no cross-process parent).
//!
//! An engine shows editors only when started `--engine --editors` with an X display it can reach
//! ([`ask_for_editors`]); otherwise `control.ping` says why (`editors`, `editors_reason`).
//!
//! Everything here is parsing and argument building: no state, no I/O.

use serde_json::{Value, json};

use crate::process::EngineSpec;

/// Where an editor goes: transient for the front end's window, or above every window.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Placement {
    /// The front end's top-level window, by its native id on the engine's window system.
    pub parent: Option<u64>,
    pub on_top: bool,
}

impl Placement {
    /// `plugin.editor_open`'s arguments. With neither field the call is what it was before Q050-522
    /// (no placement keys at all), so an older engine answers it unchanged.
    pub fn open_args(&self, target: &str, plugin: &str) -> Value {
        let mut a = json!({"target": target, "plugin": plugin});
        if let Some(p) = self.parent {
            a["parent"] = json!(p);
        }
        if self.on_top {
            a["on_top"] = json!(true);
        }
        a
    }
}

/// One open editor window.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct OpenEditor {
    /// `trk-<n>` or `ch-<n>`.
    pub target: String,
    /// `fx-<n>`, or `inst` for a track's instrument.
    pub plugin: String,
    /// The window's title: the plug-in's own name.
    pub name: String,
    pub window: Option<u64>,
    pub parent: Option<u64>,
    pub on_top: bool,
}

impl OpenEditor {
    fn parse(v: &Value) -> Option<OpenEditor> {
        let s = |k: &str| v[k].as_str().unwrap_or("").to_string();
        let target = s("target");
        let plugin = s("plugin");
        if target.is_empty() || plugin.is_empty() {
            return None;
        }
        Some(OpenEditor { target, plugin, name: s("name"), window: v["window"].as_u64(), parent: v["parent"].as_u64(), on_top: v["on_top"].as_bool().unwrap_or(false) })
    }
    pub fn is(&self, target: &str, plugin: &str) -> bool {
        self.target == target && self.plugin == plugin
    }
}

/// `plugin.editor_get_state`.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct EditorsState {
    /// Whether `plugin.editor_open` can open a window in this engine (`None`: not answered).
    pub available: Option<bool>,
    /// Why not, in the engine's words.
    pub reason: Option<String>,
    /// `x11`, `windows`, `cocoa`; the Qt platform when editors cannot embed; `none` without a GUI.
    pub window_system: String,
    /// In the order they opened.
    pub open: Vec<OpenEditor>,
}

/// Read `plugin.editor_get_state`'s result.
pub fn parse_state(v: &Value) -> EditorsState {
    EditorsState {
        available: v["editors_available"].as_bool(),
        reason: v["reason"].as_str().filter(|r| !r.is_empty()).map(String::from),
        window_system: v["window_system"].as_str().unwrap_or("").to_string(),
        open: v["editors"].as_array().into_iter().flatten().filter_map(OpenEditor::parse).collect(),
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum EditorEventKind {
    Opened,
    Closed,
}

/// One `plugin_editor` event line.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct EditorEvent {
    pub kind: EditorEventKind,
    /// `command`, `window` (closed from its own window), `host` (the device or the project went, the
    /// engine quit) or `interface`.
    pub reason: String,
    pub editor: OpenEditor,
}

/// A `plugin_editor` event, or `None` for any other line.
pub fn parse_event(v: &Value) -> Option<EditorEvent> {
    if v["event"] != "plugin_editor" {
        return None;
    }
    let kind = match v["kind"].as_str()? {
        "opened" => EditorEventKind::Opened,
        "closed" => EditorEventKind::Closed,
        _ => return None,
    };
    Some(EditorEvent { kind, reason: v["reason"].as_str().unwrap_or("").to_string(), editor: OpenEditor::parse(v)? })
}

/// Start a supervised engine able to open editor windows: `--editors`, on Qt's X11 platform (the
/// only one editors embed in on Linux). The engine still decides: with no X display it starts
/// core-only and `control.ping` says why. A sandbox's `QT_QPA_PLATFORM=offscreen` is replaced.
pub fn ask_for_editors(spec: &mut EngineSpec) {
    if !spec.extra_args.iter().any(|a| a == "--editors") {
        spec.extra_args.push("--editors".into());
    }
    spec.env.retain(|(k, _)| k != "QT_QPA_PLATFORM");
    spec.env.push(("QT_QPA_PLATFORM".into(), "xcb".into()));
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn placement_args_add_only_what_was_asked() {
        assert_eq!(Placement::default().open_args("trk-1", "inst"), json!({"target": "trk-1", "plugin": "inst"}));
        assert_eq!(Placement { parent: Some(27262983), on_top: false }.open_args("trk-1", "fx-2"), json!({"target": "trk-1", "plugin": "fx-2", "parent": 27262983}));
        assert_eq!(Placement { parent: None, on_top: true }.open_args("ch-1", "fx-0"), json!({"target": "ch-1", "plugin": "fx-0", "on_top": true}));
    }

    #[test]
    fn state_and_events_parse_the_engines_shapes() {
        // Measured on 0.4.0-alpha.8823+a400ea3 (--engine --editors on a private Xvnc).
        let s = parse_state(&json!({"editors": [{"name": "LMMS CLAP Test Gain", "on_top": true, "parent": null, "plugin": "fx-12", "target": "trk-11", "window": 4194311}], "editors_available": true, "window_system": "x11"}));
        assert_eq!(s.available, Some(true));
        assert_eq!(s.open, vec![OpenEditor { target: "trk-11".into(), plugin: "fx-12".into(), name: "LMMS CLAP Test Gain".into(), window: Some(4194311), parent: None, on_top: true }]);
        let off = parse_state(&json!({"editors": [], "editors_available": false, "reason": "zene --engine started without --editors", "window_system": "none"}));
        assert_eq!((off.available, off.reason.as_deref(), off.window_system.as_str()), (Some(false), Some("zene --engine started without --editors"), "none"));
        let ev = parse_event(&json!({"event": "plugin_editor", "kind": "closed", "reason": "window", "target": "trk-3", "plugin": "fx-0", "name": "Compressor", "window": 44040199, "parent": 27262983, "on_top": false, "subscription": "sub-1", "session": "s", "project_seq": 12})).unwrap();
        assert_eq!((ev.kind, ev.reason.as_str(), ev.editor.parent), (EditorEventKind::Closed, "window", Some(27262983)));
        assert!(parse_event(&json!({"event": "project_changed", "seq": 3})).is_none());
        assert!(parse_event(&json!({"event": "plugin_editor", "kind": "moved", "target": "t", "plugin": "p"})).is_none());
    }

    #[test]
    fn asking_for_editors_replaces_the_offscreen_platform() {
        let mut spec = EngineSpec { env: vec![("HOME".into(), "/h".into()), ("QT_QPA_PLATFORM".into(), "offscreen".into())], ..EngineSpec::new("zene") };
        ask_for_editors(&mut spec);
        ask_for_editors(&mut spec);
        assert_eq!(spec.extra_args, vec!["--editors".to_string()]);
        assert_eq!(spec.env.iter().filter(|(k, _)| k == "QT_QPA_PLATFORM").map(|(_, v)| v.as_str()).collect::<Vec<_>>(), vec!["xcb"]);
        let argv: Vec<String> = spec.argv(std::path::Path::new("/s")).into_iter().map(|a| a.to_string_lossy().into_owned()).collect();
        assert_eq!(argv, vec!["--control-socket", "/s", "--engine", "--editors"]);
    }
}
