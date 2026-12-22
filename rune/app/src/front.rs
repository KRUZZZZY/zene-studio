//! Rune as the engine's front end (wave 5, W20; decision D1). An engine without a window hands the
//! commands that need an interface (`window.*`, `arrangement.zoom`, `plugin.selected_load` ...) to the
//! front end attached to it: an agent, a script or a controller drives this window through the engine.
//!
//! - [`HANDLES`] is what Rune answers, and only that: every other interface command keeps the
//!   engine's own refusal. A part of a command this window lacks is an error with the reason.
//! - A request is answered in the frame that sees it ([`poll`]), from the state the views draw, so
//!   the reply is what is on screen. Where the answer is the engine's (loading a device onto the
//!   selection, a saved layout), Rune asks the engine and passes the answer on ([`Then`]).
//! - The connection's side (attach, detach, replies, the engine's key map) is `zene_front.rs`.

use rune::Tx;
use serde_json::{Value, json};

use crate::arrange_cmd::{ArrCmd, Tool};
use crate::command::{ACTIONS, Command};
use crate::desk::DeskCmd;
use crate::model::*;
use crate::prefs::Page;
use crate::prefs_cmd::PrefsCmd;
use crate::previews::For;
use crate::state::*;
use crate::tools_ui::Panel as W4;
use crate::w10::{Tab as T10, View, W10Cmd};
use crate::w16::Tab as T16;

/// The name Rune attaches with, and the `kind` of its layouts.
pub const NAME: &str = "Rune";
pub const KIND: &str = "rune";

/// The interface commands Rune answers.
pub const HANDLES: &[&str] = &[
    "window.get_state", "window.select", "window.set_view", "window.toggle", "window.focus_panel", "window.pin", "window.fullscreen", "window.stay_on_top",
    "window.layout_apply", "window.layout_project_apply",
    "window.command_palette", "window.settings", "window.shortcuts", "window.start_hub", "window.undo_history", "window.tempo_map", "window.modulators",
    "window.livecode", "window.large_clock", "window.tuner", "window.tool_menu", "window.ask", "task.show", "collab.show_panel", "app.about", "app.tour", "window.phase_scope", "app.help",
    "arrangement.zoom", "arrangement.zoom_back", "arrangement.zoom_forward", "arrangement.zoom_toggle", "arrangement.scroll", "arrangement.set_tool", "arrangement.nudge",
    "plugin.selected_load",
];

/// Why a request is not carried out: the protocol's error kind and a sentence.
#[derive(Clone, Debug, PartialEq)]
pub struct Refusal {
    pub kind: String,
    pub message: String,
}

pub type Answer = Result<Value, Refusal>;

fn no(kind: &str, message: impl Into<String>) -> Refusal {
    Refusal { kind: kind.into(), message: message.into() }
}

/// An interface command another connection sent.
#[derive(Clone, Debug, PartialEq)]
pub struct Request {
    pub id: String,
    pub command: String,
    pub args: Value,
}

/// What the engine's answer to a question of ours is for.
#[derive(Clone, Debug, PartialEq)]
pub enum Then {
    /// It is the caller's answer, as it is.
    Pass,
    /// A saved layout (`window.layout_get`): apply it. `true`: the project's.
    Layout(bool),
    /// The layout library after a project was opened: its own layout is put on screen.
    Opened,
    /// The tracks this window copied (`project.copy_tracks`): their name and the engine's payload.
    Tracks(String),
    /// A tour, the phase scope or a video picture (`previews.rs`).
    Preview(crate::previews::For),
}

/// A question to the engine, for a request (`reply`) or for this window's own user (`None`).
#[derive(Clone, Debug, PartialEq)]
pub struct Ask {
    pub reply: Option<String>,
    pub cmd: String,
    pub args: Value,
    pub then: Then,
}

#[derive(Clone, Debug, PartialEq)]
pub enum Work {
    Request(Request),
    Answered(Ask, Answer),
}

/// Whether the engine hands its interface commands to this window.
#[derive(Clone, Debug, PartialEq, Default)]
pub enum Attach {
    #[default]
    Waiting,
    On,
    /// Not attached, in the engine's words (another front end is, or this engine has a window).
    Refused(String),
    /// An engine from before `interface.attach`.
    Unsupported,
}

/// One action's keys in the engine's map (`shortcuts.list`), as it words them ("Ctrl+Shift+K").
#[derive(Clone, Debug, PartialEq)]
pub struct KeyRow {
    pub id: String,
    pub keys: String,
    pub overridden: bool,
}

/// What the link knows, for the views.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct FrontState {
    pub attach: Attach,
    /// The engine's key map, once read.
    pub keys: Option<Vec<KeyRow>>,
    /// `view.announcements`, once read: what a screen reader is told is the engine's preference.
    pub announce: Option<String>,
    /// Bumped with every change.
    pub version: u64,
    /// Bumped with every new connection: questions asked before it have no answer coming.
    pub connection: u64,
}

/// The focus a command gave a panel. A panel shown for it can take some frames to have a control (it
/// reads the engine first): it is asked for again until one has the focus.
struct Focus {
    panel: &'static Panel,
    /// What had the focus before.
    was: Option<String>,
    /// The control that took it: the panel has the focus while this one keeps it.
    key: Option<String>,
    frames: u8,
}

/// The interface's side: the panel a command focused, and what was last seen of the link.
#[derive(Default)]
pub struct FrontUi {
    focused: Option<Focus>,
    seen: u64,
    /// The layout on screen before a project's own took its place (`ws_layouts::apply`).
    pub aside: Option<Value>,
    /// Copied tracks: (their name, the payload `project.paste_tracks` takes). The engine without a
    /// window has no clipboard of its own; this one lasts from project to project.
    pub tracks: Option<(String, String)>,
}

// ---- panels ----------------------------------------------------------------------------------

#[derive(Clone, Copy, Debug, PartialEq)]
enum Place {
    Center,
    Browser,
    Inspector,
    Dock(DockTab),
}

/// A shell panel: its id (Qt's `window.get_state` ids where Qt has the panel, then Rune's own), its
/// title, the key of its region (focus goes to the first control in it), and where it is.
struct Panel {
    id: &'static str,
    title: &'static str,
    region: &'static str,
    place: Place,
}

const fn p(id: &'static str, title: &'static str, region: &'static str, place: Place) -> Panel {
    Panel { id, title, region, place }
}
const fn d(id: &'static str, title: &'static str, region: &'static str, tab: DockTab) -> Panel {
    p(id, title, region, Place::Dock(tab))
}

static PANELS: &[Panel] = &[
    p("arranger", "Arrangement", "arrangement", Place::Center),
    p("browser", "Browser", "browser", Place::Browser),
    p("inspector", "Inspector", "inspector", Place::Inspector),
    d("mixer", "Mixer", "mixer", DockTab::Mixer),
    d("detail", "Piano Roll", "piano-roll", DockTab::PianoRoll),
    d("devices", "Devices", "devices-panel", DockTab::Devices),
    d("launcher", "Launcher", "launcher", DockTab::W4(W4::Launcher)),
    d("project_notes", "Project Notes", "notes-panel", DockTab::W16(T16::Notes)),
    d("microtuner", "Harmony and Tuning", "harmony", DockTab::W4(W4::Harmony)),
    d("record", "Record", "record-panel", DockTab::Record),
    d("routing", "Routing", "routing-panel", DockTab::Routing),
    d("arrange_tools", "Arrangement Tools", "arrange-panel", DockTab::Arrange),
    d("steps", "Step Grid", "steps", DockTab::W4(W4::Steps)),
    d("takes", "Take Lanes", "takes-panel", DockTab::W4(W4::Takes)),
    d("sample", "Sample Editor", "sample-panel", DockTab::W4(W4::Sample)),
    d("audio", "Audio Tools", "audio-panel", DockTab::W4(W4::Audio)),
    d("record_options", "Record Options", "capture-panel", DockTab::W4(W4::Capture)),
    d("manual", "Manual", "manual-panel", DockTab::W10(T10::Manual)),
    d("clock", "Large Clock", "tab-clock", DockTab::W10(T10::Clock)),
    d("lists", "Item Lists", "lists-panel", DockTab::W16(T16::Lists)),
    d("workspace", "Workspace", "ws-panel", DockTab::W16(T16::Workspace)),
    d("commands", "Commands", "commands-panel", DockTab::Commands),
    d("tasks", "Tasks", "tab-tasks", DockTab::Tasks),
    d("history", "Undo History", "tab-history", DockTab::History),
    d("workflows", "Workflows", "tab-workflows", DockTab::Workflows),
    d("cpu", "CPU Load", "tab-cpu", DockTab::Cpu),
    d("project", "Project", "project-panel", DockTab::Project),
    d("tools", "Project Tools", "tools-panel", DockTab::Tools),
    d("studio", "Studio", "studio", DockTab::Studio),
    d("tracks", "Track Manager", "tm-panel", DockTab::W10(T10::Tracks)),
    d("library", "Library", "lib-panel", DockTab::W10(T10::Library)),
];

/// `window.toggle`'s editor names that are another panel here, or one view of a panel (its chooser's
/// slot and choice). Not here: `automation` (the arrangement draws it in its own lanes).
type Editor = (&'static str, &'static str, Option<(&'static str, &'static str)>);
const EDITORS: &[Editor] = &[("song", "arranger", None), ("piano_roll", "detail", None), ("classic_piano_roll", "detail", None), ("clip_launcher", "launcher", None),
    ("pattern", "arrange_tools", Some((crate::arr13::SLOT, "pattern"))), ("controller_rack", "devices", Some(("devices-view", "control")))];

/// Whether an editor of `window.toggle` shows: its panel, on its view when it is one.
fn editor_visible(s: &App, x: &Panel, on: Option<(&str, &str)>) -> bool {
    visible(s, x) && on.is_none_or(|(slot, v)| s.desk.choice(slot) == Some(v))
}

fn panel(id: &str) -> Option<&'static Panel> {
    PANELS.iter().find(|x| x.id == id)
}

fn panel_or(id: &str) -> Result<&'static Panel, Refusal> {
    panel(id).ok_or_else(|| no("not_found", format!("Rune has no panel '{id}' ({})", PANELS.iter().map(|x| x.id).collect::<Vec<_>>().join(", "))))
}

/// A panel's title.
pub fn title_of(id: &str) -> &'static str {
    panel(id).map_or("", |x| x.title)
}

/// A panel's element, for the guided tour.
pub fn region_of(id: &str) -> Option<&'static str> {
    panel(id).map(|x| x.region)
}

fn floats(s: &App, x: &Panel) -> bool {
    matches!(x.place, Place::Dock(t) if s.w10.floating.is_some_and(|f| f.0 == t))
}

fn visible(s: &App, x: &Panel) -> bool {
    match x.place {
        // The Mix and Edit views give the centre to the dock's panel.
        Place::Center => !crate::w10::dock_fills(s),
        Place::Browser => s.show_browser,
        Place::Inspector => s.show_inspector,
        Place::Dock(t) => (s.show_dock && s.dock_tab == t) || floats(s, x),
    }
}

/// Show or hide a panel; hiding the arrangement does nothing (it is the main panel, as in Qt).
fn set_visible(s: &mut App, x: &Panel, on: bool) {
    if visible(s, x) == on {
        return;
    }
    match x.place {
        Place::Center if on => s.run(Command::W10(W10Cmd::SetView(View::Arrange))),
        Place::Center => {}
        Place::Browser => s.show_browser = on,
        Place::Inspector => s.show_inspector = on,
        Place::Dock(t) if on => {
            s.dock_tab = t;
            s.show_dock = true;
        }
        Place::Dock(_) if floats(s, x) => s.w10.floating = None,
        Place::Dock(_) => s.show_dock = false,
    }
}

/// Show the panel with this id (the tour, and commands that open one).
pub fn show(s: &mut App, id: &str) -> bool {
    panel(id).map(|x| set_visible(s, x, true)).is_some()
}

fn view_word(s: &App) -> &'static str {
    match s.w10.view {
        View::Arrange => "arrange",
        View::Mix => "mix",
        View::Edit => "edit",
    }
}

// ---- answers ---------------------------------------------------------------------------------

fn trk(id: TrackId) -> String {
    format!("trk-{id}")
}

fn selection(s: &App) -> Value {
    let clip = s.sel.clips().first().and_then(|id| s.project.clip(*id));
    let track = s.focus_track().and_then(|id| s.project.track(id));
    let info = track.and_then(|t| s.engine.mixer_view().and_then(|m| m.strip(t.id)));
    let channel = info.and_then(|i| i.channel.clone().or_else(|| i.feeds.as_ref().map(|f| f.0.clone()))).unwrap_or_default();
    // A strip that is only a mixer channel has no track of its own in the engine.
    let track_id = track.filter(|t| !matches!(t.kind, TrackKind::Bus | TrackKind::Master)).map(|t| trk(t.id)).unwrap_or_default();
    let mut cards = Vec::new();
    let device = |target: &str, x: &crate::mixer_model::DeviceView| json!({"target": target, "plugin": x.id, "name": x.name, "enabled": x.enabled, "parameters": x.params.len(),
        "shown": s.fx_open.as_ref().is_some_and(|o| o.0 == target && o.1 == x.id)});
    if let Some(i) = s.engine.plugins().and_then(|v| v.instrument(&track_id)) {
        cards.push(device(&track_id, i));
    }
    for c in info.into_iter().flat_map(|i| &i.chains) {
        cards.extend(c.devices.iter().map(|x| device(&c.target, x)));
    }
    let clip_id = clip.map(|c| format!("clip-{}", c.id)).unwrap_or_default();
    json!({"track": track_id, "clip": clip_id, "channel": channel,
        "inspector": {"track": track_id, "clip": clip_id, "channel": channel, "name": clip.map(|c| c.name.clone()).or(track.map(|t| t.name.clone())).unwrap_or_default(),
            "muted": clip.map_or(track.is_some_and(|t| t.mute), |c| c.muted), "soloed": track.is_some_and(|t| t.solo)},
        "devices": {"track": track_id, "channel": channel, "cards": cards}})
}

fn engine_ticks(ui: f64) -> i64 {
    (ui * 48.0 / TPB as f64).round() as i64
}

fn ui_ticks(engine: i64) -> i64 {
    engine * TPB / 48
}

fn state(s: &App, focused: &str) -> Value {
    let shown: Vec<&Panel> = PANELS.iter().filter(|x| visible(s, x)).collect();
    let open = |f: fn(&Place) -> bool| shown.iter().find(|x| f(&x.place)).map_or("", |x| x.id);
    let region = |x: &Panel| match x.place {
        Place::Center => "center",
        Place::Browser => "left",
        Place::Inspector => "right",
        Place::Dock(_) => "bottom",
    };
    let editors: Vec<Value> = PANELS.iter().map(|x| (x.id, x, None)).chain(EDITORS.iter().filter_map(|(e, id, on)| panel(id).map(|x| (*e, x, *on))))
        .map(|(e, x, on)| json!({"editor": e, "panel": x.id, "visible": editor_visible(s, x, on)}))
        .chain([json!({"editor": "perform", "panel": "launcher", "visible": performing(s)})]).collect();
    let note_editor = match s.pr_clip {
        Some(c) => json!({"clip": format!("clip-{c}"), "scroll_ticks": engine_ticks(s.pr_scroll), "pixels_per_beat": s.pr_ppb, "row_height": s.row_h(), "scroll_y": s.pr_scroll_y}),
        None => json!({"clip": ""}),
    };
    json!({"view": view_word(s), "focused": focused, "launcher": visible(s, panel("launcher").expect("a panel")),
        "panels": PANELS.iter().map(|x| json!({"id": x.id, "title": x.title, "region": region(x), "visible": visible(s, x), "available": true, "floating": floats(s, x)})).collect::<Vec<_>>(),
        "editors": editors, "tools": [], "note_editor": note_editor, "selection": selection(s),
        "regions": {"left": {"open": open(|x| *x == Place::Browser), "tabs": ["browser"]}, "right": {"open": open(|x| *x == Place::Inspector), "tabs": ["inspector"]},
            "bottom": {"open": open(|x| matches!(x, Place::Dock(_))), "tabs": PANELS.iter().filter(|x| matches!(x.place, Place::Dock(_))).map(|x| x.id).collect::<Vec<_>>()}}})
}

fn performing(s: &App) -> bool {
    s.tools.follow.perform && visible(s, panel("launcher").expect("a panel"))
}

fn toggle(s: &mut App, editor: &str) -> Answer {
    if editor == "perform" {
        // On but out of sight: the toggle brings it back rather than switching it off unseen.
        if !performing(s) {
            s.tools.follow.perform = false;
        }
        s.toggle_perform();
        return Ok(json!({"editor": editor, "panel": "launcher", "view": view_word(s), "visible": performing(s)}));
    }
    let (id, on) = EDITORS.iter().find(|e| e.0 == editor).map_or((editor, None), |e| (e.1, e.2));
    let x = panel(id).ok_or_else(|| no("not_found", format!("Rune has no '{editor}' panel: the arrangement draws a track's automation in its own lanes")))?;
    let want = !editor_visible(s, x, on);
    if let (true, Some((slot, v))) = (want, on) {
        s.desk.choose(slot, v);
    }
    set_visible(s, x, want);
    Ok(json!({"editor": editor, "panel": x.id, "view": view_word(s), "visible": editor_visible(s, x, on)}))
}

fn select(s: &mut App, a: &Value) -> Answer {
    let id = |k: &str, prefix: &str| a[k].as_str().map(|v| (v.to_string(), v.strip_prefix(prefix).and_then(|n| n.parse::<u32>().ok())));
    if let Some((name, n)) = id("clip", "clip-") {
        let c = n.filter(|n| s.project.clip(*n).is_some()).ok_or_else(|| no("not_found", format!("no clip '{name}' in this window's arrangement")))?;
        s.run(Command::SelectClip(c, false));
    } else if let Some((name, _)) = id("channel", "ch-") {
        let strip = s.engine.mixer_view().and_then(|m| m.strips.iter().find(|(_, i)| i.channel.as_deref() == Some(name.as_str())).map(|(t, _)| *t));
        let t = strip.ok_or_else(|| no("not_found", format!("no strip of its own for mixer channel '{name}': Rune selects a channel by its strip")))?;
        s.run(Command::SelectTrack(t));
    } else if let Some((name, n)) = id("track", "trk-") {
        if name.is_empty() {
            s.run(Command::Deselect);
        } else {
            let t = n.filter(|n| s.project.track(*n).is_some()).ok_or_else(|| no("not_found", format!("no track '{name}' in this window's arrangement")))?;
            s.run(Command::SelectTrack(t));
        }
    }
    Ok(selection(s))
}

/// Qt's zoom scale: 100 is 128 pixels a bar.
fn zoom_of(ppb: f32) -> i64 {
    (ppb as f64 * 4.0 / 1.28).round() as i64
}

fn zoomed(s: &App, before: f32, anchor: i64) -> Value {
    json!({"anchor": anchor, "forward": s.arr.zoom_fwd.len(), "history": s.arr.zoom_back.len(), "pixels_per_bar": s.ppb as f64 * 4.0, "previous_zoom": zoom_of(before), "zoom": zoom_of(s.ppb)})
}

/// The tick a zoom keeps in place, as `arrangement.zoom` names it.
fn anchor(s: &App, a: &Value) -> i64 {
    if let Some(t) = a["anchor_tick"].as_i64() {
        return ui_ticks(t);
    }
    let left = s.x_to_tick(0.0);
    let right = s.x_to_tick(s.lanes_width());
    let sel = s.sel.clips().iter().filter_map(|c| s.project.clip(*c)).map(|c| c.start).min().or(s.arr.range.as_ref().map(|r| r.start));
    let head = Some(s.engine.snapshot().position).filter(|x| (left..=right).contains(x)).map(|x| x as i64);
    let middle = ((left + right) / 2.0) as i64;
    match a["anchor"].as_str() {
        Some("start") => left as i64,
        Some("view") => middle,
        Some("playhead") => s.engine.snapshot().position as i64,
        Some("selection") => sel.unwrap_or(middle),
        _ => sel.or(head).unwrap_or(middle),
    }
}

fn zoom(s: &mut App, a: &Value) -> Answer {
    let before = s.ppb;
    if let (Some(lo), Some(hi)) = (a["start"].as_i64(), a["end"].as_i64()) {
        if hi <= lo {
            return Err(no("invalid_args", "'end' must be after 'start'"));
        }
        s.zoom_span(ui_ticks(lo), ui_ticks(hi));
        return Ok(zoomed(s, before, lo));
    }
    if let Some(fit) = a["fit"].as_str() {
        match fit {
            "loop" if s.project.loop_region.is_none() => return Err(no("refused", "there is no loop region")),
            "loop" => s.run(Command::Arr(ArrCmd::ZoomLoop)),
            "selection" if s.arr.range.is_none() && s.sel.clips().is_empty() => return Err(no("refused", "nothing is selected: no time range and no clip")),
            "selection" => s.run(Command::Arr(ArrCmd::ZoomSelection)),
            _ => {
                let end = s.project.length;
                s.zoom_span(0, end);
            }
        }
        return Ok(zoomed(s, before, engine_ticks(s.scroll)));
    }
    let to = match (a["pixels_per_bar"].as_f64(), a["step"].as_i64()) {
        (Some(px), _) if px > 0.0 => px as f32 / 4.0,
        (None, Some(n)) => before * 1.25f32.powi(n.clamp(-30, 30) as i32),
        _ => return Err(no("invalid_args", "give 'pixels_per_bar' (above 0), 'step', 'start' and 'end', or 'fit'")),
    };
    let at = anchor(s, a);
    s.remember_zoom();
    let x = s.tick_to_x(at as f64);
    s.ppb = to.clamp(2.5, 160.0);
    s.set_scroll(at as f64 - x as f64 / s.px_per_tick());
    Ok(zoomed(s, before, engine_ticks(at as f64)))
}

/// One step of the zoom history; refused, with its words, when there is none.
fn zoom_step(s: &mut App, c: ArrCmd, possible: bool, why: &str) -> Answer {
    if !possible {
        return Err(no("refused", why));
    }
    let before = s.ppb;
    s.run(Command::Arr(c));
    Ok(zoomed(s, before, engine_ticks(s.scroll)))
}

pub const TOOLS: &[(&str, Tool)] = &[("draw", Tool::Draw), ("knife", Tool::Knife), ("select", Tool::Select), ("range", Tool::Range), ("audition", Tool::Audition), ("zoom", Tool::Zoom), ("smart", Tool::Smart)];

fn help(s: &mut App, a: &Value, focused: Option<String>) -> Answer {
    if a["reference"] == true {
        s.run(Command::Surface(crate::surface_ui::SurfaceCmd::Show(DockTab::Commands)));
        if let Some(q) = a["query"].as_str() {
            s.run(Command::Surface(crate::surface_ui::SurfaceCmd::Filter(q.to_string())));
        }
        return Ok(json!({"shown": true, "reference": true}));
    }
    if a["whats_this"] == true {
        s.run(Command::W10(W10Cmd::WhatsThis(true)));
        return Ok(json!({"shown": true, "whats_this": true}));
    }
    if a["context"] == true {
        s.run(Command::W10(W10Cmd::HelpFor(focused)));
        let c = s.w10.context.as_ref().map(|h| json!({"name": h.name, "help": h.help, "topic": h.topic})).unwrap_or(json!({}));
        return Ok(json!({"shown": true, "topic": s.w10.section, "context": c}));
    }
    let topic = a["topic"].as_str().unwrap_or("quickstart");
    if crate::manual::Manual::shipped().target(&format!("#{topic}")).is_none() {
        return Err(no("not_found", format!("the manual has no section '{topic}'")));
    }
    s.run(Command::W10(W10Cmd::Manual(topic.to_string())));
    if let Some(q) = a["query"].as_str() {
        s.w10.find = rune::TextEdit::new(q);
        s.run(Command::W10(W10Cmd::Find(false)));
    }
    Ok(json!({"shown": true, "topic": s.w10.section}))
}

/// What a request comes to: an answer now, or a question to the engine whose answer decides.
enum Done {
    Now(Answer),
    Ask(&'static str, Value, Then),
}

/// `shown: true` after running `c`.
fn opens(s: &mut App, c: Command) -> Answer {
    s.run(c);
    Ok(json!({"shown": true}))
}

fn answer(s: &mut App, cmd: &str, a: &Value, tx: &mut Tx) -> Done {
    use Command as C;
    let focused_key = tx.focused().map(str::to_owned);
    Done::Now(match cmd {
        "window.get_state" => {
            let f = focused_panel(s, focused_key.as_deref());
            Ok(state(s, f))
        }
        "window.select" => select(s, a),
        "window.set_view" => {
            let want = match a["view"].as_str() {
                Some("mix") => View::Mix,
                Some("edit") => View::Edit,
                _ => View::Arrange,
            };
            let changed = s.w10.view != want;
            if changed {
                s.run(C::W10(W10Cmd::SetView(want)));
            }
            Ok(json!({"changed": changed, "view": view_word(s)}))
        }
        "window.toggle" => toggle(s, a["editor"].as_str().unwrap_or("")),
        "window.focus_panel" => focus(s, a["panel"].as_str().unwrap_or("next"), focused_key.as_deref(), tx),
        "window.pin" => match a["panel"].as_str().unwrap_or("") {
            side @ ("browser" | "inspector") => {
                let browser = side == "browser";
                let on = a["pinned"].as_bool().unwrap_or(true);
                if on != if browser { s.w10.pin_browser } else { s.w10.pin_inspector } {
                    s.run(C::W10(W10Cmd::Pin(browser)));
                }
                Ok(json!({"panel": side, "pinned": on}))
            }
            other => panel_or(other).and_then(|_| Err(no("refused", format!("Rune pins its two side panels, browser and inspector, not '{other}'")))),
        },
        "window.fullscreen" => {
            // The toggle is carried out at the end of this frame (`prefs::poll`).
            let now = s.prefs.fullscreen != s.prefs.fullscreen_asked;
            let want = a["enabled"].as_bool().unwrap_or(!now);
            if want != now {
                s.prefs.fullscreen_asked = !s.prefs.fullscreen_asked;
            }
            Ok(json!({"changed": want != now, "fullscreen": want}))
        }
        "window.stay_on_top" => {
            let want = a["enabled"].as_bool().unwrap_or(!s.w10.on_top);
            let changed = want != s.w10.on_top;
            if changed {
                s.run(C::W10(W10Cmd::OnTop));
            }
            Ok(json!({"changed": changed, "stay_on_top": want}))
        }
        "window.layout_apply" => return Done::Ask("window.layout_get", json!({"name": a["name"]}), Then::Layout(false)),
        "window.layout_project_apply" => return Done::Ask("window.layout_get", json!({}), Then::Layout(true)),
        "window.command_palette" => {
            s.run(C::OpenPalette);
            Ok(json!({"shown": true, "entries": ACTIONS.len()}))
        }
        "window.settings" => opens(s, C::Prefs(PrefsCmd::Open(Page::Settings))),
        "window.shortcuts" => {
            s.run(C::Prefs(PrefsCmd::Open(Page::Shortcuts)));
            Ok(json!({"shown": true, "entries": ACTIONS.iter().filter(|x| s.prefs.keys().chord(x).is_some()).count()}))
        }
        "window.start_hub" => {
            s.run(C::Proj(crate::proj::ProjCmd::Menu("menu.start")));
            Ok(json!({"shown": true, "recent": s.engine.recent().len()}))
        }
        "window.undo_history" => opens(s, C::Surface(crate::surface_ui::SurfaceCmd::Show(DockTab::History))),
        "window.tempo_map" => {
            show(s, "arrange_tools");
            s.desk.choose(crate::arr13::SLOT, "panel");
            Ok(json!({"shown": true}))
        }
        "window.modulators" => {
            show(s, "devices");
            opens(s, C::Desk(DeskCmd::Choose { slot: "devices-view".into(), value: "control".into() }))
        }
        "window.livecode" => studio(s, crate::studio::View::Live),
        "collab.show_panel" => studio(s, crate::studio::View::Collab),
        "window.large_clock" => {
            show(s, "clock");
            Ok(json!({"shown": true}))
        }
        "window.tuner" => {
            show(s, "microtuner");
            Ok(json!({"shown": true}))
        }
        "window.tool_menu" => {
            if !s.w10.tool_menu {
                s.run(C::W10(W10Cmd::ToolMenu));
            }
            Ok(json!({"shown": true, "entries": TOOLS.iter().map(|t| json!({"command": "arrangement.set_tool", "tool": t.0, "title": t.1.name()})).collect::<Vec<_>>()}))
        }
        "window.ask" => {
            s.run(C::Prefs(PrefsCmd::Open(Page::Help)));
            if let Some(q) = a["question"].as_str().filter(|q| !q.trim().is_empty()) {
                s.prefs.ask = rune::TextEdit::new(q);
                s.run(C::Prefs(PrefsCmd::Ask));
            }
            Ok(json!({"shown": true}))
        }
        "app.tour" => return Done::Ask("app.tour_get", json!({"name": a["name"].as_str().unwrap_or("first-beat")}), Then::Preview(For::Tour)),
        "window.phase_scope" => {
            let Some(ch) = crate::previews::scope_channel(s, a["channel"].as_str()) else { return Done::Now(Err(no("refused", "there is no mixer channel"))) };
            return Done::Ask("meter.scope", crate::previews::scope_args(&ch), Then::Preview(For::Scope(ch, true)));
        }
        "app.about" => opens(s, C::Prefs(PrefsCmd::Open(Page::Help))),
        "app.help" => help(s, a, focused_key),
        "task.show" => {
            let x = panel("tasks").expect("a panel");
            let want = a["shown"].as_bool().unwrap_or(!visible(s, x));
            set_visible(s, x, want);
            Ok(json!({"shown": want}))
        }
        "arrangement.zoom" => zoom(s, a),
        "arrangement.zoom_back" => {
            let ok = !s.arr.zoom_back.is_empty();
            zoom_step(s, ArrCmd::ZoomBack, ok, "there is nothing earlier in the zoom history")
        }
        "arrangement.zoom_forward" => {
            let ok = !s.arr.zoom_fwd.is_empty();
            zoom_step(s, ArrCmd::ZoomForward, ok, "there is nothing later in the zoom history")
        }
        "arrangement.zoom_toggle" => {
            let ok = s.arr.zoom_prev.is_some();
            zoom_step(s, ArrCmd::ZoomToggle, ok, "there is no earlier zoom to swap with")
        }
        "arrangement.scroll" => {
            s.set_scroll(ui_ticks(a["position"].as_i64().unwrap_or(0).max(0)) as f64);
            Ok(json!({"position": engine_ticks(s.scroll), "visible": engine_ticks(s.lanes_width() as f64 / s.px_per_tick())}))
        }
        "arrangement.set_tool" => match TOOLS.iter().find(|t| a["tool"] == t.0) {
            Some((id, tool)) => {
                s.run(C::Arr(ArrCmd::Tool(*tool)));
                Ok(json!({"tool": id}))
            }
            None => Err(no("invalid_args", format!("no tool {}", a["tool"]))),
        },
        "arrangement.nudge" => {
            let Some(c) = s.sel.clips().first().and_then(|id| s.project.clip(*id)) else { return Done::Now(Err(no("refused", "no clip is selected"))) };
            let by = a["amount"].as_i64().unwrap_or_else(|| engine_ticks(if s.snap_on { s.snap.ticks() } else { TPB } as f64)).max(1);
            let here = engine_ticks(c.start as f64);
            let to = if a["direction"] == "left" { (here - by).max(0) } else { here + by };
            if to == here {
                return Done::Now(Err(no("refused", "the clip is already at the start")));
            }
            return Done::Ask("clip.move", json!({"clip": format!("clip-{}", c.id), "track": trk(c.track), "position": to}), Then::Pass);
        }
        "plugin.selected_load" => {
            let sel = selection(s);
            // What was selected: a track, else the mixer channel of a strip.
            let target = [&sel["track"], &sel["channel"]].into_iter().find(|v| v.as_str().is_some_and(|x| !x.is_empty())).cloned();
            let Some(target) = target else { return Done::Now(Err(no("refused", "nothing is selected: select a track or a mixer strip first"))) };
            return Done::Ask("plugin.load", json!({"target": target, "device": a["device"]}), Then::Pass);
        }
        _ => Err(no("requires", format!("Rune does not answer '{cmd}'"))),
    })
}

fn studio(s: &mut App, v: crate::studio::View) -> Answer {
    show(s, "studio");
    opens(s, Command::Studio(crate::studio::StudioCmd::Show(Some(v))))
}

// ---- focus -----------------------------------------------------------------------------------

/// The panel a command focused, while the control that took the focus keeps it; else none is known.
fn focused_panel(s: &App, key: Option<&str>) -> &'static str {
    match &s.front.focused {
        Some(f) if f.key.is_some() && f.key.as_deref() == key => f.panel.id,
        _ => "",
    }
}

fn focus(s: &mut App, want: &str, key: Option<&str>, tx: &mut Tx) -> Answer {
    let x = match want {
        "next" | "previous" => {
            let open: Vec<&Panel> = PANELS.iter().filter(|x| visible(s, x)).collect();
            let at = open.iter().position(|x| x.id == focused_panel(s, key));
            let n = open.len();
            if n == 0 {
                return Err(no("refused", "no panel is open"));
            }
            open[match (at, want) {
                (None, "next") => 0,
                (None, _) => n - 1,
                (Some(i), "next") => (i + 1) % n,
                (Some(i), _) => (i + n - 1) % n,
            }]
        }
        id => panel_or(id)?,
    };
    set_visible(s, x, true);
    s.front.focused = Some(Focus { panel: x, was: key.map(str::to_owned), key: None, frames: 30 });
    tx.focus(x.region, true);
    Ok(json!({"panel": x.id, "view": view_word(s)}))
}

// ---- once a frame ----------------------------------------------------------------------------

/// Answer what came in, and take over the engine's key map when it changed. `true`: the view changed.
pub fn poll(s: &mut App, tx: &mut Tx) -> bool {
    // The focus a command asked for has arrived: that control is the panel's while it keeps it.
    let mut again = false;
    if let Some(f) = s.front.focused.as_mut().filter(|f| f.frames > 0) {
        let now = tx.focused().map(str::to_owned);
        f.frames -= 1;
        if now.is_none() || (now == f.was && f.key.is_none()) {
            // Not there yet, or lost as the panel filled.
            tx.focus(f.panel.region, true);
            again = true;
        } else if f.key.is_none() {
            f.key = now;
        } else if f.key != now {
            // The user went on.
            f.frames = 0;
        }
    }
    let work = s.engine.front_take();
    let changed = again || !work.is_empty();
    for w in work {
        match w {
            Work::Request(r) => match answer(s, &r.command, &r.args, tx) {
                Done::Now(a) => s.engine.front_reply(&r.id, a),
                Done::Ask(cmd, args, then) => {
                    let ask = Ask { reply: Some(r.id.clone()), cmd: cmd.into(), args, then };
                    if let Err(why) = s.engine.front_ask(ask) {
                        s.engine.front_reply(&r.id, Err(no("refused", why)));
                    }
                }
            },
            Work::Answered(ask, a) => {
                let a = match ask.then {
                    Then::Pass => a,
                    Then::Tracks(name) => a.and_then(|v| crate::ws_engine::copied(s, name, &v)),
                    Then::Preview(what) => crate::previews::answered(s, what, a),
                    Then::Opened => a.map(|v| {
                        crate::ws_layouts::project_opened(s, &v);
                        v
                    }),
                    Then::Layout(project) => a.and_then(|v| crate::ws_layouts::apply(s, &v, project).map_err(|why| no("refused", why))).map(|mut applied| {
                        applied["state"] = state(s, "");
                        applied
                    }),
                };
                match ask.reply {
                    Some(id) => s.engine.front_reply(&id, a),
                    None => {
                        if let Err(why) = a {
                            s.w16.ws.said = why.message.clone();
                            s.status = why.message;
                        }
                    }
                }
            }
        }
    }
    let now = s.engine.front_state().map_or(0, |f| f.version);
    if now != s.front.seen {
        s.front.seen = now;
        return true;
    }
    changed
}
