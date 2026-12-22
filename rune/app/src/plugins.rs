//! Plug-in editors and parameters in Rune (Q050-515): what the UI keeps, what it asks the engine,
//! and the rules for parameter values. No drawing here (`plugin_panel.rs`) and no engine I/O
//! (`zene_plugins.rs`).
//!
//! **Two paths to a device's settings.**
//! - A hosted plug-in (CLAP, VST3) keeps its OWN editor: a native window of the ENGINE process, opened
//!   beside Rune's window (`plugin.editor_open`). On X11 it is made transient for Rune's window, so
//!   the window manager keeps it above Rune; where Rune has no X11 window (native Wayland, Windows,
//!   macOS) it is asked to stay on top instead. Rune never draws a plug-in's interface.
//! - Every device (built-ins included, which have no editor of their own) has the generic parameter
//!   list: the engine's parameters in its own ranges and steps, edited by drag, arrow keys, typed
//!   value or a switch, with no bespoke view per plug-in.
//!
//! **The engine is the source of truth.** Values shown are the store's (the engine's replies and
//! events); the only UI-side value is the one under a drag in progress. A plug-in's own editor
//! changes parameters without any event, so while an editor is open its device is reread at a
//! bounded rate (`zene_plugins.rs`).
//!
//! **One undo step per gesture.** `plugin.param_set` is merged by the engine (same command, same
//! target, inside 400 ms: `control.undo_depth`'s `coalescing`), so a drag streams its values (at most
//! one request in flight, the newest waiting value replacing older ones, a held value resent before
//! the merge window closes) and the UI records ONE step when the drag ends.

use crate::mixer_model::{ParamView, param_step};

/// A device: its target (`trk-<n>`, `ch-<n>`) and id (`fx-<n>`, or `inst` for a track's instrument).
pub type DeviceKey = (String, String);

/// A plug-in action from the UI, the command layer or a script.
#[derive(Clone, Debug, PartialEq)]
pub enum PluginCmd {
    /// Open the device's own editor beside Rune's window, or bring an open one to the front.
    OpenEditor { target: String, plugin: String },
    CloseEditor { target: String, plugin: String },
    /// Ask the engine again which editors are open and whether they can open.
    Refresh,
    /// Show only the parameters whose name holds this text.
    Filter(String),
    /// A parameter drag: its first value (`begin: true`) or a later one.
    Drag { target: String, plugin: String, index: i64, value: f64, begin: bool },
    /// The drag ends (`cancel`: Escape or a cancelled pointer: the value from before it goes back).
    DragEnd { cancel: bool },
    /// Type a value for one parameter (the typed entry, a script line).
    Typed { target: String, plugin: String, index: i64, text: String },
    /// Edit this parameter's value in the typed entry.
    EditValue(Option<(String, String, i64)>),
}

/// What the UI asks the engine side for (`Engine::plugin_ask`).
#[derive(Clone, Debug, PartialEq)]
pub enum Ask {
    OpenEditor { target: String, plugin: String },
    CloseEditor { target: String, plugin: String },
    Refresh,
    /// One value of a drag: sent now if nothing for this parameter is in flight, else it waits
    /// (replacing any value that waited).
    Stream { target: String, plugin: String, index: i64, value: f64 },
    /// The drag is over: its last value goes now; nothing more is resent.
    EndStream,
}

/// One open editor window, as the engine reports it.
#[derive(Clone, Debug, PartialEq)]
pub struct EditorView {
    pub target: String,
    pub plugin: String,
    /// The window's title (the plug-in's own name).
    pub name: String,
    /// Transient for Rune's window (the window manager keeps it above Rune).
    pub parented: bool,
    pub on_top: bool,
}

/// The engine's editors and the instruments' parameters, for the view.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct PluginsView {
    /// Whether the engine can open editor windows (`None`: not known yet).
    pub available: Option<bool>,
    /// Why it cannot, in the engine's words (with what to do, added by the link).
    pub reason: Option<String>,
    pub open: Vec<EditorView>,
    /// Requests in flight: (device, "opening" or "closing").
    pub pending: Vec<(DeviceKey, &'static str)>,
    /// The latest word on a device's editor that is not "open": a refusal (no editor of its own, the
    /// engine's reason) or how it closed (from its own window, with the device).
    pub notes: Vec<(DeviceKey, String)>,
    /// Each instrument track's instrument (target `trk-<n>`): its name and parameters (device id `inst`).
    pub instruments: Vec<(String, crate::mixer_model::DeviceView)>,
    /// Bumped with every change (the view re-runs).
    pub version: u64,
}

impl PluginsView {
    pub fn editor(&self, target: &str, plugin: &str) -> Option<&EditorView> {
        self.open.iter().find(|e| e.target == target && e.plugin == plugin)
    }
    pub fn pending(&self, target: &str, plugin: &str) -> Option<&'static str> {
        self.pending.iter().find(|(k, _)| k.0 == target && k.1 == plugin).map(|(_, w)| *w)
    }
    pub fn note(&self, target: &str, plugin: &str) -> Option<&str> {
        self.notes.iter().find(|(k, _)| k.0 == target && k.1 == plugin).map(|(_, n)| n.as_str())
    }
    pub fn instrument(&self, target: &str) -> Option<&crate::mixer_model::DeviceView> {
        self.instruments.iter().find(|(t, _)| t == target).map(|(_, d)| d)
    }
}

/// A parameter drag in progress: the value shown (UI state until the engine confirms it).
#[derive(Clone, Debug, PartialEq)]
pub struct ParamDrag {
    pub target: String,
    pub plugin: String,
    pub index: i64,
    /// The engine's value when the drag started (Escape puts it back).
    pub from: f64,
    pub value: f64,
    /// A value of this drag reached the engine (its end records an undo step).
    pub sent: bool,
}

/// The plug-in panel's UI state (in `App::plugins`).
#[derive(Default)]
pub struct PluginUi {
    pub drag: Option<ParamDrag>,
    /// The parameter list's name filter.
    pub filter: rune::TextEdit,
    /// The parameter whose value the typed entry edits, and the entry.
    pub editing: Option<(String, String, i64)>,
    pub edit: rune::TextEdit,
}

/// Snap `v` to the parameter's step (from its minimum) and keep it inside min..max.
pub fn snap(p: &ParamView, v: f64) -> f64 {
    let v = if p.boolean { v.round() } else if p.step > 0.0 { ((v - p.min) / p.step).round() * p.step + p.min } else { v };
    // Rounding noise from the step (0.01 steps: 0.30000000000000004) is not a value the user chose.
    let v = (v * 1e6).round() / 1e6;
    v.clamp(p.min, p.max)
}

/// Where `v` sits in the parameter's range, 0..1 (the slider's position).
pub fn position(p: &ParamView, v: f64) -> f32 {
    if p.max <= p.min { 0.0 } else { ((v - p.min) / (p.max - p.min)).clamp(0.0, 1.0) as f32 }
}

/// The value a slider of `width` pixels gives for a drag of `dx` pixels from `from` (Shift: a quarter
/// of the speed for fine moves), snapped to the parameter's step.
pub fn dragged(p: &ParamView, from: f64, dx: f32, width: f32, fine: bool) -> f64 {
    let k = if fine { 0.25 } else { 1.0 };
    let span = p.max - p.min;
    snap(p, from + dx as f64 * k * span / width.max(1.0) as f64)
}

/// The value the arrow keys give: `steps` of the engine's step (a boolean flips).
pub fn stepped(p: &ParamView, steps: i32) -> f64 {
    if p.boolean {
        return if steps > 0 { 1.0 } else { 0.0 };
    }
    param_step(p, steps as f64)
}

/// A typed value, checked against the parameter: a number in its range (a boolean also takes
/// on/off/yes/no/true/false). Anything else is refused with the reason, never clamped.
pub fn parse_typed(p: &ParamView, text: &str) -> Result<f64, String> {
    let t = text.trim();
    if p.read_only {
        return Err(format!("{} is read-only: the plug-in reports it and the engine does not write it", p.name));
    }
    if p.boolean {
        return match t.to_ascii_lowercase().as_str() {
            "1" | "on" | "yes" | "true" => Ok(1.0),
            "0" | "off" | "no" | "false" => Ok(0.0),
            _ => Err(format!("{} is a switch: type on or off (1 or 0)", p.name)),
        };
    }
    let v: f64 = t.parse().map_err(|_| format!("\"{t}\" is not a number for {}", p.name))?;
    if !v.is_finite() || v < p.min || v > p.max {
        return Err(format!("{t} was not applied: {} goes from {} to {}", p.name, num(p.min), num(p.max)));
    }
    Ok(v)
}

/// A number without trailing zeros (for ranges in sentences).
pub fn num(v: f64) -> String {
    let s = format!("{v:.4}");
    let s = s.trim_end_matches('0').trim_end_matches('.');
    if s == "-0" { "0".into() } else { s.into() }
}

/// The parameters whose name holds `filter` (any case); all of them for an empty filter.
pub fn filtered<'a>(params: &'a [ParamView], filter: &str) -> Vec<&'a ParamView> {
    let f = filter.trim().to_lowercase();
    params.iter().filter(|p| f.is_empty() || p.name.to_lowercase().contains(&f)).collect()
}

/// Script lines: `editor.open T P`, `editor.close T P`, `editor.refresh`, `param.filter TEXT`,
/// `param.type T P INDEX VALUE`.
pub fn parse(id: &str, rest: &str) -> Result<PluginCmd, String> {
    let words: Vec<&str> = rest.split_whitespace().collect();
    let w = |i: usize| words.get(i).map(|s| s.to_string()).ok_or(format!("{id}: missing argument {}", i + 1));
    Ok(match id {
        "editor.open" => PluginCmd::OpenEditor { target: w(0)?, plugin: w(1)? },
        "editor.close" => PluginCmd::CloseEditor { target: w(0)?, plugin: w(1)? },
        "editor.refresh" => PluginCmd::Refresh,
        "param.filter" => PluginCmd::Filter(rest.trim().to_string()),
        "param.type" => PluginCmd::Typed { target: w(0)?, plugin: w(1)?, index: w(2)?.parse().map_err(|_| format!("{id}: the index is a number"))?, text: words.get(3..).map(|r| r.join(" ")).unwrap_or_default() },
        _ => return Err(format!("unknown command: {id}")),
    })
}

/// The native window Rune's own window is, for placing editors beside it: its id on the window system
/// it was made on. Set by `main` when the window is created (`App::on_window`); empty headless.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct NativeWindow {
    /// A window will exist (the windowed app, not a headless snapshot or test).
    pub expected: bool,
    /// The X11 window id when Rune's window is an X11 window (on X11, or XWayland).
    pub x11: Option<u64>,
    /// Rune's window exists but is not an X11 window (native Wayland, Windows, macOS): no parent can
    /// be given, so editors stay on top instead.
    pub other: Option<&'static str>,
}

static WINDOW: std::sync::Mutex<NativeWindow> = std::sync::Mutex::new(NativeWindow { expected: false, x11: None, other: None });

#[cfg_attr(not(unix), allow(dead_code))]
pub fn native_window() -> NativeWindow {
    *WINDOW.lock().unwrap_or_else(|e| e.into_inner())
}

pub fn set_native_window(w: NativeWindow) {
    *WINDOW.lock().unwrap_or_else(|e| e.into_inner()) = w;
}

/// Read Rune's window's native id from its raw handle (`main`'s `on_window`).
pub fn note_window(h: &rune::WindowHandle) {
    use rune::raw_window_handle::RawWindowHandle as R;
    let found = h.with_raw_handle(|handle| match handle.as_raw() {
        R::Xlib(x) => (Some(x.window as u64), None),
        R::Xcb(x) => (Some(u64::from(x.window.get())), None),
        R::Wayland(_) => (None, Some("Wayland")),
        R::Win32(_) => (None, Some("Windows")),
        R::AppKit(_) => (None, Some("macOS")),
        _ => (None, Some("this window system")),
    });
    if let Ok((x11, other)) = found {
        set_native_window(NativeWindow { expected: true, x11, other });
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn p(min: f64, max: f64, step: f64, boolean: bool) -> ParamView {
        ParamView { index: 0, name: "Osc 1 volume".into(), value: 33.0, min, max, step, boolean, read_only: false }
    }

    #[test]
    fn values_snap_to_the_engines_step_and_stay_in_range() {
        let vol = p(0.0, 200.0, 1.0, false);
        assert_eq!(snap(&vol, 33.4), 33.0);
        assert_eq!(snap(&vol, 250.0), 200.0);
        let mix = p(-1.0, 1.0, 0.01, false);
        assert_eq!(snap(&mix, 0.304), 0.3);
        assert_eq!(dragged(&vol, 33.0, 100.0, 200.0, false), 133.0);
        assert_eq!(dragged(&vol, 33.0, 100.0, 200.0, true), 58.0);
        assert_eq!(dragged(&vol, 33.0, -999.0, 200.0, false), 0.0);
        assert_eq!(stepped(&vol, 3), 36.0);
        assert_eq!(stepped(&p(0.0, 1.0, 1.0, true), 1), 1.0);
        assert_eq!(position(&vol, 50.0), 0.25);
    }

    #[test]
    fn typed_values_are_checked_never_clamped() {
        let vol = p(0.0, 200.0, 1.0, false);
        assert_eq!(parse_typed(&vol, " 120 "), Ok(120.0));
        assert_eq!(parse_typed(&vol, "201"), Err("201 was not applied: Osc 1 volume goes from 0 to 200".into()));
        assert!(parse_typed(&vol, "loud").unwrap_err().contains("not a number"));
        assert_eq!(parse_typed(&p(0.0, 1.0, 1.0, true), "On"), Ok(1.0));
        assert!(parse_typed(&p(0.0, 1.0, 1.0, true), "0.5").unwrap_err().contains("switch"));
        let ro = ParamView { read_only: true, ..vol.clone() };
        assert!(parse_typed(&ro, "1").unwrap_err().contains("read-only"));
        assert_eq!(num(0.5), "0.5");
        assert_eq!(num(-24.0), "-24");
    }

    #[test]
    fn script_lines_and_the_filter() {
        assert_eq!(parse("editor.open", " trk-3 fx-4 "), Ok(PluginCmd::OpenEditor { target: "trk-3".into(), plugin: "fx-4".into() }));
        assert_eq!(parse("param.type", "trk-3 inst 0 120"), Ok(PluginCmd::Typed { target: "trk-3".into(), plugin: "inst".into(), index: 0, text: "120".into() }));
        assert!(parse("editor.close", "trk-3").is_err());
        let list = vec![p(0.0, 1.0, 0.1, false), ParamView { name: "Osc 2 panning".into(), ..p(0.0, 1.0, 0.1, false) }];
        assert_eq!(filtered(&list, "PAN").len(), 1);
        assert_eq!(filtered(&list, "").len(), 2);
    }
}
