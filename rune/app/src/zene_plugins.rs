//! The engine side of plug-in editors and parameter streaming (Q050-515); the rules are in
//! `plugins.rs`.
//!
//! - **Editors** are mirrored from the engine: `plugin.editor_get_state` after every new connection
//!   (a restarted engine has none open; a reconnected one may), the replies to this UI's
//!   `plugin.editor_open`/`_close`, and the `plugin_editor` event lines (another client's editors, a
//!   window closed from its own title bar, a device or project that went). Nothing is assumed open
//!   that the engine has not said is open.
//! - **Placement**: transient for Rune's window when Rune's window is an X11 window and the engine's
//!   editors are X11 windows (`parent`), otherwise on top of every window (`on_top`). A parent the
//!   engine cannot find (`not_found`: Rune and the engine on different displays) is retried on top,
//!   and the status says so.
//! - **Values from an editor**: a plug-in's own window changes its parameters with no event at all,
//!   so each device with an open editor is reread (`dsp.get_state {target}`, through the store) every
//!   [`EDITOR_POLL`]: at most two reads a second per open editor, none when none is open.
//! - **Streaming** (a parameter drag): at most one `plugin.param_set` per parameter in flight, the
//!   newest value waiting, a value held still resent every [`RESEND`] so the engine's 400 ms merge
//!   keeps the drag ONE undo step; at the drag's end the last value goes at once, so it belongs to the
//!   UI step recorded then.

use std::time::{Duration, Instant};

use serde_json::json;
use zene_link::editors::{self, EditorEventKind, EditorsState, Placement};
use zene_link::proto::Ping;
use zene_link::store::Change;
use zene_link::{Completion, Connection, LinkError};

use crate::mixer_model::{DeviceView, ParamView};
use crate::plugins::{Ask, DeviceKey, EditorView, PluginsView, native_window};
use crate::zene::ZeneEngine;

/// How often a device with an open editor is reread.
pub const EDITOR_POLL: Duration = Duration::from_millis(500);
/// A streamed value held still is sent again this often (inside the engine's 400 ms merge window).
pub const RESEND: Duration = Duration::from_millis(250);
/// How long an editor asked for before Rune's window exists waits for the window's id.
pub const WINDOW_WAIT: Duration = Duration::from_secs(5);

#[derive(Default)]
pub struct EditorLink {
    state: EditorsState,
    /// Why the engine has no editors, from `control.ping` (before `plugin.editor_get_state` answers).
    ping_reason: Option<String>,
    state_req: Option<u64>,
    /// Opens waiting for Rune's window to exist (asked by a script before it was made).
    deferred: Vec<(DeviceKey, Instant)>,
    /// Requests in flight: id -> (device, "opening"/"closing", the placement asked for).
    pending: Vec<(u64, DeviceKey, &'static str, Placement)>,
    notes: Vec<(DeviceKey, String)>,
    last_poll: Option<Instant>,
    messages: Vec<String>,
    view: PluginsView,
    built: (u64, u64),
    version: u64,
    /// Streaming: the value waiting for the one in flight, and the last value sent (and when).
    waiting: Option<Change>,
    last_sent: Option<(Change, Instant)>,
    streaming: bool,
    /// `plugin.param_set` requests sent for drags (measurement).
    pub stream_sent: u64,
    /// Device rereads asked because an editor was open (measurement).
    pub polls: u64,
}

fn same_param(a: &Change, b: &Change) -> bool {
    matches!((a, b), (Change::ParamSet { target: t1, plugin: p1, index: i1, .. }, Change::ParamSet { target: t2, plugin: p2, index: i2, .. }) if t1 == t2 && p1 == p2 && i1 == i2)
}

fn key(target: &str, plugin: &str) -> DeviceKey {
    (target.to_string(), plugin.to_string())
}

fn sentence(e: &LinkError) -> String {
    match e {
        LinkError::Remote { message, .. } => message.clone(),
        e => e.to_string(),
    }
}

impl EditorLink {
    /// A new engine connection: forget what the previous one said and ask again.
    pub fn on_new_connection(&mut self, conn: &Connection, ping: Option<&Ping>) {
        self.state = EditorsState::default();
        self.pending.clear();
        self.ping_reason = ping.filter(|p| p.editors == Some(false)).map(|p| p.editors_reason.clone());
        if let Some(p) = ping.filter(|p| p.editors.is_some()) {
            self.state.available = p.editors;
        }
        self.state_req = conn.send("plugin.editor_get_state", json!({})).ok();
        self.version += 1;
    }

    fn note(&mut self, k: DeviceKey, text: Option<String>) {
        self.notes.retain(|(x, _)| *x != k);
        if let Some(t) = text {
            self.notes.push((k, t));
        }
        self.version += 1;
    }

    fn upsert(&mut self, e: editors::OpenEditor) {
        self.state.open.retain(|x| !x.is(&e.target, &e.plugin));
        self.note(key(&e.target, &e.plugin), None);
        self.state.open.push(e);
        self.version += 1;
    }

    fn remove(&mut self, target: &str, plugin: &str, note: Option<String>) {
        self.state.open.retain(|x| !x.is(target, plugin));
        self.note(key(target, plugin), note);
    }

    /// Why editors cannot open here, with what to do; `None` while they can (or it is not known).
    fn unavailable(&self) -> Option<String> {
        if self.state.available != Some(false) {
            return None;
        }
        let why = self.state.reason.clone().or(self.ping_reason.clone()).unwrap_or_else(|| "the engine says it cannot open editor windows".into());
        Some(format!("Plug-in editor windows are off in this engine: {why}. Start Rune with --engine-editors (an X11 or XWayland display is needed), or use the parameter list"))
    }

    fn open_now(&mut self, conn: &Connection, target: &str, plugin: &str) -> Result<(), String> {
        let w = native_window();
        let parent = w.x11.filter(|_| matches!(self.state.window_system.as_str(), "x11" | ""));
        let placement = Placement { parent, on_top: parent.is_none() };
        let id = conn.send("plugin.editor_open", placement.open_args(target, plugin)).map_err(|e| format!("not sent: {e}"))?;
        self.pending.push((id, key(target, plugin), "opening", placement));
        self.version += 1;
        Ok(())
    }

    /// Opens asked before Rune's window existed: sent once its id is known (or the wait is over).
    fn pump_deferred(&mut self, conn: &Connection) {
        if self.deferred.is_empty() {
            return;
        }
        let w = native_window();
        let known = w.x11.is_some() || w.other.is_some() || !w.expected;
        for (k, at) in std::mem::take(&mut self.deferred) {
            if known || at.elapsed() >= WINDOW_WAIT {
                if let Err(e) = self.open_now(conn, &k.0, &k.1) {
                    self.messages.push(format!("The editor did not open: {e}"));
                }
            } else {
                self.deferred.push((k, at));
            }
        }
    }

    pub fn ask(&mut self, conn: &Connection, ask: &Ask) -> Result<String, String> {
        match ask {
            Ask::OpenEditor { target, plugin } => {
                if let Some(why) = self.unavailable() {
                    return Err(why);
                }
                let w = native_window();
                if w.expected && w.x11.is_none() && w.other.is_none() {
                    // Rune's window is not made yet (a command script runs before it): wait for its id,
                    // at most `WINDOW_WAIT`, so the editor can be placed beside it.
                    self.deferred.push((key(target, plugin), Instant::now()));
                    self.version += 1;
                    return Ok("The editor opens once Rune's window is up".into());
                }
                self.open_now(conn, target, plugin)?;
                Ok(if self.state.open.iter().any(|e| e.is(target, plugin)) { "Bringing its editor to the front".into() } else { "Opening its editor".into() })
            }
            Ask::CloseEditor { target, plugin } => {
                let id = conn.send("plugin.editor_close", json!({"target": target, "plugin": plugin})).map_err(|e| format!("not sent: {e}"))?;
                self.pending.push((id, key(target, plugin), "closing", Placement::default()));
                self.version += 1;
                Ok("Closing its editor".into())
            }
            Ask::Refresh => {
                self.state_req = conn.send("plugin.editor_get_state", json!({})).ok();
                Ok("Asking the engine which editors are open".into())
            }
            Ask::Stream { .. } | Ask::EndStream => Err("streamed values go through the engine's store".into()),
        }
    }

    /// A reply that is this module's; false otherwise.
    pub fn on_completion(&mut self, c: &Completion, conn: Option<&Connection>) -> bool {
        if self.state_req == Some(c.id) {
            self.state_req = None;
            if let Ok(v) = &c.result {
                self.state = editors::parse_state(v);
                self.version += 1;
            }
            return true;
        }
        let Some(i) = self.pending.iter().position(|p| p.0 == c.id) else { return false };
        let (_, k, what, placement) = self.pending.remove(i);
        self.version += 1;
        match (&c.result, what) {
            (Ok(v), "opening") => {
                let name = self.state.open.iter().find(|e| e.is(&k.0, &k.1)).map(|e| e.name.clone()).unwrap_or_else(|| v["name"].as_str().unwrap_or("").to_string());
                // The reply carries the placement only when one was asked for; an editor already open
                // keeps its own (the event or the state says it).
                let prev = self.state.open.iter().find(|e| e.is(&k.0, &k.1)).cloned();
                self.upsert(editors::OpenEditor {
                    target: k.0.clone(),
                    plugin: k.1.clone(),
                    name,
                    window: v["window"].as_u64().or(prev.as_ref().and_then(|p| p.window)),
                    parent: v["parent"].as_u64().or(if v.get("parent").is_some() { None } else { prev.as_ref().and_then(|p| p.parent) }),
                    on_top: v["on_top"].as_bool().unwrap_or(prev.is_some_and(|p| p.on_top)),
                });
            }
            (Ok(_), _) => self.remove(&k.0, &k.1, None),
            (Err(LinkError::Remote { kind, .. }), "opening") if kind == "not_found" && placement.parent.is_some() => {
                // Rune's window is not on the engine's display: on top instead, said.
                if let Some(conn) = conn {
                    let on_top = Placement { parent: None, on_top: true };
                    if let Ok(id) = conn.send("plugin.editor_open", on_top.open_args(&k.0, &k.1)) {
                        self.pending.push((id, k.clone(), "opening", on_top));
                        self.messages.push("The engine could not find Rune's window on its display: the editor opens on top of every window instead".into());
                    }
                }
            }
            (Err(e), "opening") => {
                let why = sentence(e);
                self.messages.push(format!("The editor did not open: {why}"));
                self.note(k, Some(why));
            }
            (Err(e), _) => self.messages.push(format!("The editor did not close: {}", sentence(e))),
        }
        true
    }

    /// A line from the events connection.
    pub fn on_event(&mut self, ev: &serde_json::Value) {
        let Some(e) = editors::parse_event(ev) else { return };
        match e.kind {
            EditorEventKind::Opened => self.upsert(e.editor),
            EditorEventKind::Closed => {
                let note = match e.reason.as_str() {
                    "window" => Some("Closed from its own window".to_string()),
                    "host" => Some("Closed by the engine: the device or the project it belonged to went".to_string()),
                    _ => None,
                };
                if let Some(n) = &note {
                    self.messages.push(format!("{}: {}", if e.editor.name.is_empty() { "A plug-in editor" } else { e.editor.name.as_str() }, n.to_lowercase()));
                }
                self.remove(&e.editor.target, &e.editor.plugin, note);
            }
        }
    }

    pub fn take_messages(&mut self) -> Vec<String> {
        std::mem::take(&mut self.messages)
    }

    pub fn view(&self) -> &PluginsView {
        &self.view
    }

    pub fn busy(&self) -> bool {
        // Not the deferred opens: they wait for Rune's window, which a headless settle never makes.
        !self.pending.is_empty() || self.state_req.is_some() || self.waiting.is_some()
    }

    /// The targets whose devices have an open editor (to reread their values).
    fn open_targets(&self) -> Vec<String> {
        let mut t: Vec<String> = self.state.open.iter().map(|e| e.target.clone()).collect();
        t.sort();
        t.dedup();
        t
    }

    /// Rebuild the view when the editors or the store changed.
    fn build(&mut self, store_version: u64, instruments: impl FnOnce() -> Vec<(String, DeviceView)>) {
        let now = (self.version, store_version);
        if now == self.built {
            return;
        }
        let instruments = if store_version != self.built.1 || self.built == (0, 0) { instruments() } else { std::mem::take(&mut self.view.instruments) };
        self.built = now;
        self.view = PluginsView {
            available: self.state.available,
            reason: self.unavailable(),
            open: self.state.open.iter().map(|e| EditorView { target: e.target.clone(), plugin: e.plugin.clone(), name: e.name.clone(), parented: e.parent.is_some(), on_top: e.on_top }).collect(),
            pending: self.pending.iter().map(|p| (p.1.clone(), p.2)).collect(),
            notes: self.notes.clone(),
            instruments,
            version: self.view.version + 1,
        };
    }
}

/// The instruments of the store's view, as the UI's device views (id `inst`).
fn instrument_views(p: &zene_link::store::model::EProject) -> Vec<(String, DeviceView)> {
    let mut out: Vec<(String, DeviceView)> = p
        .instruments
        .iter()
        .map(|(t, d)| {
            let params = d.params.iter().map(|x| ParamView { index: x.index, name: x.name.clone(), value: x.value, min: x.min, max: x.max, step: x.step, boolean: x.kind == "boolean", read_only: x.read_only }).collect();
            (t.clone(), DeviceView { id: d.id.clone(), name: d.name.clone(), enabled: true, pending: false, params })
        })
        .collect();
    out.sort_by(|a, b| a.0.cmp(&b.0));
    out
}

impl ZeneEngine {
    /// Once per frame (after the store took the frame's replies and events): stream, poll, rebuild.
    pub fn pump_plugins(&mut self, conn: &Connection) {
        self.editors.pump_deferred(conn);
        if let Some(w) = self.editors.waiting.clone() {
            if !self.store.pending(|x| same_param(x, &w)) {
                self.editors.waiting = None;
                self.send_stream(conn, w);
            }
        }
        if self.editors.streaming && self.editors.waiting.is_none() {
            if let Some((c, at)) = self.editors.last_sent.clone() {
                if at.elapsed() >= RESEND && !self.store.pending(|x| same_param(x, &c)) {
                    self.send_stream(conn, c);
                }
            }
        }
        let due = self.editors.last_poll.is_none_or(|t| t.elapsed() >= EDITOR_POLL);
        if due && !self.editors.state.open.is_empty() {
            self.editors.last_poll = Some(Instant::now());
            for t in self.editors.open_targets() {
                self.store.refresh_devices(&t);
                self.editors.polls += 1;
            }
        }
        let version = self.store.version();
        let store = &self.store;
        self.editors.build(version, || instrument_views(&store.view()));
    }

    fn send_stream(&mut self, conn: &Connection, c: Change) {
        if self.send_change(conn, c.clone()).is_ok() {
            self.editors.stream_sent += 1;
            self.editors.last_sent = Some((c, Instant::now()));
        }
    }

    /// An `Ask` from the UI (see `plugins.rs`).
    pub fn plugin_ask_impl(&mut self, ask: crate::plugins::Ask) -> Result<String, String> {
        let conn = self.session.connection().cloned().ok_or("the engine is not connected")?;
        match ask {
            Ask::Stream { target, plugin, index, value } => {
                if plugin.starts_with('~') || target.starts_with('~') {
                    return Err("that device is not named by the engine yet; try again in a moment".into());
                }
                let c = Change::ParamSet { target, plugin, index, value };
                self.editors.streaming = true;
                if self.store.pending(|x| same_param(x, &c)) {
                    self.editors.waiting = Some(c);
                } else {
                    self.editors.waiting = None;
                    self.send_stream(&conn, c);
                }
                Ok(String::new())
            }
            Ask::EndStream => {
                self.editors.streaming = false;
                // The last value goes now, whatever is in flight: it belongs to the step closing now.
                if let Some(w) = self.editors.waiting.take() {
                    self.send_stream(&conn, w);
                }
                self.editors.last_sent = None;
                Ok(String::new())
            }
            other => self.editors.ask(&conn, &other),
        }
    }
}
