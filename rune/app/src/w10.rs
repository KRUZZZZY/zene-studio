//! The shell (wave 3, W10): the manual and context help, the Arrange / Mix / Edit views, floating
//! panels, the large clock and the track manager, the tool menu, the view toggles that follow the
//! engine's `ui/*` keys, the time format, the task indicator and the header's project buttons.
//! Views are in `w10_ui.rs`; the manual's text is `manual.rs`.
//!
//! Engine reads go through the desk link (`zene_desk.rs`, one read/act mechanism): [`wants`] names
//! the reads the shown parts need, each read once and again when an event or an answered act makes
//! it stale. The engine's `window.*` commands are its Qt window's interface state and answer
//! `requires` in serve mode (measured, `~/.cache/zene-tmp/rune-w10/probe/probe1.out`), so the views,
//! floating panels, pins, keep-on-top and the tool menu are Rune's own, as `window.*` describes them.

use rune::TextEdit;
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::DeskCmd;
use crate::manual::Manual;
use crate::state::*;
pub use crate::w10_help::*;

/// The dock tabs this lane adds.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Tab {
    /// The manual browsable by section, its find field, the context help card.
    Manual,
    /// The large clock (Window > Large Clock).
    Clock,
    /// The track manager (Window > Track Manager): `track.overview` with row actions.
    Tracks,
    /// The library browser: sources, places, folders, tags, collections, plug-ins (`w10_lib.rs`).
    Library,
}

/// The shell's three views (Qt's View > Arrange / Mix / Edit, `window.set_view`).
#[derive(Clone, Copy, Debug, PartialEq, Eq, Default)]
pub enum View {
    #[default]
    Arrange,
    Mix,
    Edit,
}

impl View {
    pub fn word(self) -> &'static str {
        match self {
            View::Arrange => "Arrange",
            View::Mix => "Mix",
            View::Edit => "Edit",
        }
    }
}

#[derive(Clone, Debug, PartialEq)]
pub enum W10Cmd {
    Show(Tab),
    /// Open the manual at a section id, or follow a link (`#id` in the manual, `https://` outside).
    Manual(String),
    /// The find field's next (`false`) or previous (`true`) match.
    Find(bool),
    /// F1: help for the control with the keyboard focus (its key).
    HelpFor(Option<String>),
    /// Shift+F1: What's This? mode (the next click on a control shows its description), or leave it.
    WhatsThis(bool),
    /// What's This?'s click landed on the control with this key (`None`: on nothing named).
    WhatsThisAt(Option<String>),
    SetView(View),
    /// Float the dock's open panel in a layer of its own, or put it back (Qt's Float or Dock Panel).
    Float,
    /// Pin the browser (`true`) or the inspector (`false`) open in every view, or unpin.
    Pin(bool),
    /// Keep Rune's window above other programs' windows, or not.
    OnTop,
    /// The arranger's tools and the note editor's at the pointer (Navigate > Tool Menu at Pointer).
    ToolMenu,
    /// Switch a `ui/*` key of the engine (`ui/smoothscroll`, `ui/printnotelabels`).
    UiKey(&'static str),
    /// The engine's position format (`transport.time_format`).
    TimeFormat(&'static str),
    /// Open the manual at this section (menus).
    ManualAt(&'static str),
    /// A track manager row action, a desk act (sent, the reply said in the engine's words).
    Act { cmd: String, args: Value, label: String },
    /// The track manager row picked (its engine id).
    Row(String),
    /// Apply the typed undo memory limit (MB) and the saved-history fields.
    UndoKeep,
    /// The Library panel (`w10_lib.rs`).
    Lib(crate::w10_lib::LibCmd),
    /// The Tools menu and the cross-hair (`w10_more.rs`).
    More(crate::w10_more::MoreCmd),
}

#[derive(Default)]
pub struct W10Ui {
    pub section: String,
    /// A block of the open section to bring into view (a link to an anchor, a found match).
    pub block: Option<usize>,
    pub find: TextEdit,
    pub hit: usize,
    pub context: Option<ContextHelp>,
    pub whats_this: bool,
    pub view: View,
    /// Each view's open dock tab and whether the dock shows (Qt: each view keeps its own panels).
    pub per_view: Vec<(View, DockTab, bool)>,
    /// The dock panel floating over the window, and where (window points).
    pub floating: Option<(DockTab, f32, f32)>,
    pub pin_browser: bool,
    pub pin_inspector: bool,
    pub on_top: bool,
    /// Asked of the window (`poll` applies it with the window handle).
    pub on_top_asked: Option<bool>,
    pub tool_menu: bool,
    pub row: Option<String>,
    pub rename: TextEdit,
    pub undo_mb: TextEdit,
    pub save_steps: TextEdit,
    pub save_mb: TextEdit,
    /// Demo (no engine): the two `ui/*` keys kept here.
    pub demo_keys: Vec<(&'static str, bool)>,
    /// Task ends already announced (ids), at most 64 kept.
    pub said: Vec<i64>,
    pub tasks_seen: bool,
    pub lib: crate::w10_lib::LibUi,
    pub more: crate::w10_more::MoreUi,
}

/// The desk acts this lane sends beyond the desk's groups (exact commands, `desk::refuse`).
pub const ACTS: &[&str] = &["transport.time_format", "project.set_undo_history", "control.set_undo_depth", "task.cancel",
    // The Library panel and the cross-hair.
    "browser.browse", "browser.history_go", "browser.tag.add", "browser.tag.remove", "browser.category.set", "browser.category.clear", "browser.collection_save",
    "browser.collection_remove", "browser.remember_source", "browser.reindex", "browser.load", "browser.preview", "browser.preview_stop", "view.crosshair",
    // W16: the waveform task, where previews play, Save to Library (`lib_tree.rs`).
    "browser.peaks_start", "browser.preview_output", "browser.save_clip",
    // W16: tracks between projects (`ws_engine.rs`).
    "project.copy_tracks", "project.paste_tracks"];
/// This lane's reads, which need no catalogue enumerations (`zene_desk::pump`).
pub const PLAIN: &[&str] = &["settings.get", "transport.time_format", "record.remaining", "task.list", "track.overview", "project.undo_history",
    "browser.roots", "browser.history", "browser.collections", "browser.tags", "browser.categories", "browser.sources", "browser.index_status", "browser.query",
    "browser.index_query", "browser.collection_run", "browser.similar", "plugin.list", "plugin.organisation",
    // W16: the user's theme colours are followed from the start (`studio_theme::desk_wants`).
    "theme.get"];

pub const SMOOTH: &str = "ui/smoothscroll";
pub const LABELS: &str = "ui/printnotelabels";
pub const UNDO_KEYS: [&str; 3] = ["undohistory/persist", "undohistory/steps", "undohistory/capmb"];

/// A key's value read from the engine (`settings.get`), or the demo's.
pub fn ui_key(s: &App, key: &str) -> Option<bool> {
    match s.engine.desk() {
        Some(d) => d.get("settings.get", &json!({"key": key})).map(|v| v["value"] == "1" || v["value"] == "true"),
        None => s.w10.demo_keys.iter().find(|k| k.0 == key).map(|k| k.1),
    }
}

/// Note names on the piano roll's notes: the engine's `ui/printnotelabels` (off until read, as in Qt;
/// the demo shows them).
pub fn note_labels(s: &App) -> bool {
    ui_key(s, LABELS).unwrap_or(s.engine.desk().is_none())
}

/// The engine reads the shown parts need (merged with the desk's in `poll`).
pub fn wants(s: &App) -> Vec<(String, Value)> {
    if s.engine.desk().is_none() || s.prefs.open.is_some() {
        return Vec::new();
    }
    let r = |c: &str, a: Value| (c.to_string(), a);
    let mut w = vec![r("settings.get", json!({"key": SMOOTH})), r("settings.get", json!({"key": LABELS})), r("transport.time_format", json!({})), r("record.remaining", json!({})),
        r("settings.get", json!({"key": crate::w10_more::CROSSHAIR}))];
    w.extend(crate::w10_lib::wants(s));
    // The task indicator: one read, again on events and answered acts, polled only while a task runs.
    if !(s.show_dock && s.dock_tab == DockTab::Tasks) {
        w.push(r("task.list", json!({})));
    }
    let shown = |tab: DockTab| (s.show_dock && s.dock_tab == tab) || s.w10.floating.is_some_and(|f| f.0 == tab);
    if shown(DockTab::W10(Tab::Tracks)) {
        w.push(r("track.overview", json!({})));
        // A neutral row's instrument is chosen from the build's instruments.
        if s.w10.row.is_some() {
            w.push(r("plugin.list", json!({"kind": "instrument"})));
        }
    }
    if shown(DockTab::History) {
        w.push(r("project.undo_history", json!({})));
        w.extend(UNDO_KEYS.iter().map(|k| r("settings.get", json!({"key": k}))));
    }
    w
}

/// The play position in the engine's format (`transport.time_format`): bar.beat.tick, ticks, or
/// min:sec through the tempo.
pub fn position_text(s: &App, pos: f64) -> String {
    match format(s) {
        // Engine ticks (48 a beat; the UI counts TPB a beat).
        "ticks" => format!("{}", (pos.max(0.0) * 48.0 / crate::model::TPB as f64).round() as i64),
        "time" => crate::model::clock_text(pos, s.project.tempo),
        _ => crate::model::bar_beat(pos as i64),
    }
}

/// The engine's time format (`bars_beats` until read).
pub fn format(s: &App) -> &str {
    s.engine.desk().and_then(|d| d.get("transport.time_format", &json!({}))).and_then(|v| v["format"].as_str()).unwrap_or("bars_beats")
}

/// The record readout's remaining time, as the Qt header words it ("42m", "1h 5m", "-").
pub fn remaining_text(v: Option<&Value>) -> String {
    match v.and_then(|v| v["seconds"].as_f64()) {
        Some(sec) if sec >= 3600.0 => format!("{}h {}m", (sec / 3600.0) as i64, ((sec % 3600.0) / 60.0) as i64),
        Some(sec) => format!("{}m", (sec / 60.0) as i64),
        None => "-".into(),
    }
}

impl App {
    pub fn run_w10(&mut self, c: W10Cmd) {
        match c {
            W10Cmd::Show(tab) => self.w10_show(DockTab::W10(tab)),
            W10Cmd::Manual(target) => self.manual_open(&target),
            W10Cmd::ManualAt(id) => self.manual_open(id),
            W10Cmd::Find(back) => self.manual_find(back),
            W10Cmd::HelpFor(key) => {
                let h = key.as_deref().and_then(|k| describe(self, k));
                self.status = match &h {
                    Some(h) => format!("Help for This: {} - {}", h.name, h.help),
                    None => format!("Help for This: no description is recorded for {}; the manual opens at The window", key.as_deref().unwrap_or("nothing focused")),
                };
                let topic = h.as_ref().map_or("window", |h| h.topic);
                self.w10.context = h;
                self.manual_open(topic);
            }
            W10Cmd::WhatsThis(on) => {
                self.w10.whats_this = on;
                self.status = if on { "What's This? Click a control to see what it does (Escape leaves)".into() } else { "Left What's This?".into() };
            }
            W10Cmd::WhatsThisAt(key) => {
                self.w10.whats_this = false;
                self.run_w10(W10Cmd::HelpFor(key));
            }
            W10Cmd::SetView(v) => self.set_view(v),
            W10Cmd::Float => self.float_panel(),
            W10Cmd::Pin(browser) => {
                let p = if browser { &mut self.w10.pin_browser } else { &mut self.w10.pin_inspector };
                *p = !*p;
                let on = *p;
                if on {
                    if browser { self.show_browser = true } else { self.show_inspector = true }
                }
                self.status = format!("{} {} in every view", if browser { "Browser" } else { "Inspector" }, if on { "pinned open" } else { "unpinned" });
            }
            W10Cmd::OnTop => {
                self.w10.on_top = !self.w10.on_top;
                self.w10.on_top_asked = Some(self.w10.on_top);
                self.status = if self.w10.on_top { "Keep on Top: the window stays above other programs' windows".into() } else { "Keep on Top off".into() };
            }
            W10Cmd::ToolMenu => {
                self.w10.tool_menu = !self.w10.tool_menu;
                self.menu = None;
            }
            W10Cmd::UiKey(key) => self.switch_key(key),
            W10Cmd::TimeFormat(f) => self.w10_act("transport.time_format", json!({"format": f}), "Time format"),
            W10Cmd::Act { cmd, args, label } => self.w10_act(&cmd, args, &label),
            W10Cmd::Row(id) => {
                self.w10.rename = TextEdit::new(self.project.tracks.iter().find(|t| format!("trk-{}", t.id) == id).map_or("", |t| t.name.as_str()));
                self.w10.row = Some(id);
            }
            W10Cmd::UndoKeep => self.undo_keep(),
            W10Cmd::Lib(c) => self.run_lib(c),
            W10Cmd::More(c) => self.run_more(c),
        }
    }

    fn w10_act(&mut self, cmd: &str, args: Value, label: &str) {
        if self.engine.desk().is_none() {
            self.status = format!("{label}: no engine (the demo has none; start with --engine-bin)");
            return;
        }
        self.run(Command::Desk(DeskCmd::Act { cmd: cmd.into(), args, label: label.into() }));
    }

    pub fn w10_show(&mut self, tab: DockTab) {
        if self.w10.floating.is_some_and(|f| f.0 == tab) {
            return;
        }
        if self.show_dock && self.dock_tab == tab {
            self.show_dock = false;
        } else {
            self.dock_tab = tab;
            self.show_dock = true;
        }
    }

    fn manual_open(&mut self, target: &str) {
        if target.starts_with("http") {
            self.run(Command::Prefs(crate::prefs_cmd::PrefsCmd::Link(target.to_string())));
            return;
        }
        let m = Manual::shipped();
        let id = if target.starts_with('#') { target.to_string() } else { format!("#{target}") };
        match m.target(&id) {
            Some((sec, block)) => {
                self.w10.section = sec.id.clone();
                self.w10.block = block;
            }
            None => self.status = format!("The manual has no section {target}"),
        }
        self.dock_tab = DockTab::W10(Tab::Manual);
        self.show_dock = true;
    }

    fn manual_find(&mut self, back: bool) {
        let hits = Manual::shipped().find(&self.w10.find.text);
        if hits.is_empty() {
            self.status = format!("Not in the manual: \"{}\"", self.w10.find.text.trim());
            return;
        }
        let n = hits.len();
        let cur = hits.iter().position(|h| h.0 == self.w10.section && Some(h.1) == self.w10.block);
        let i = match (cur, back) {
            (None, false) => 0,
            (None, true) => n - 1,
            (Some(i), false) => (i + 1) % n,
            (Some(i), true) => (i + n - 1) % n,
        };
        self.w10.hit = i;
        self.w10.section = hits[i].0.clone();
        self.w10.block = Some(hits[i].1);
        self.status = format!("Match {} of {n} in the manual", i + 1);
    }

    fn set_view(&mut self, v: View) {
        let old = self.w10.view;
        if old == v {
            self.status = format!("{} view already showing", v.word());
            return;
        }
        self.w10.per_view.retain(|p| p.0 != old);
        self.w10.per_view.push((old, self.dock_tab, self.show_dock));
        self.w10.view = v;
        let (tab, dock) = match (v, self.w10.per_view.iter().find(|p| p.0 == v)) {
            (View::Mix, _) => (DockTab::Mixer, true),
            (View::Edit, _) => (DockTab::PianoRoll, true),
            (View::Arrange, Some(p)) => (p.1, p.2),
            (View::Arrange, None) => (self.dock_tab, self.show_dock),
        };
        self.dock_tab = tab;
        self.show_dock = dock;
        // Unpinned side panels give the centre the width in Mix and Edit; pinned ones stay.
        let side = v == View::Arrange;
        self.show_browser = side || self.w10.pin_browser;
        self.show_inspector = side || self.w10.pin_inspector;
        crate::w10_lib::view_changed(self);
        self.status = format!("{} view", v.word());
    }

    fn float_panel(&mut self) {
        match self.w10.floating.take() {
            Some((tab, _, _)) => {
                self.dock_tab = tab;
                self.show_dock = true;
                self.status = format!("{} docked again", tab_name(tab));
            }
            None if self.show_dock => {
                let tab = self.dock_tab;
                self.w10.floating = Some((tab, 160.0, 120.0));
                self.dock_tab = if tab == DockTab::Mixer { DockTab::PianoRoll } else { DockTab::Mixer };
                self.show_dock = false;
                self.status = format!("{} floats in a panel of its own (Float or Dock Panel puts it back)", tab_name(tab));
            }
            None => self.status = "Float or Dock Panel: open a panel in the dock first".into(),
        }
    }

    fn switch_key(&mut self, key: &'static str) {
        let on = !ui_key(self, key).unwrap_or(key == LABELS && self.engine.desk().is_none());
        if self.engine.desk().is_none() {
            self.w10.demo_keys.retain(|k| k.0 != key);
            self.w10.demo_keys.push((key, on));
            return;
        }
        self.w10_act("settings.set", json!({"key": key, "value": if on { "1" } else { "0" }}), if key == SMOOTH { "Smooth scroll" } else { "Note labels" });
    }

    fn undo_keep(&mut self) {
        let num = |t: &TextEdit, lo: i64, hi: i64, what: &str| -> Result<Option<i64>, String> {
            match t.text.trim() {
                "" => Ok(None),
                x => x.parse::<i64>().ok().filter(|n| (lo..=hi).contains(n)).map(Some).ok_or(format!("{what}: \"{x}\" is not a whole number from {lo} to {hi} (refused, not clamped)")),
            }
        };
        let fields = [num(&self.w10.undo_mb, 1, 4096, "Undo memory (MB)"), num(&self.w10.save_steps, 1, 1000, "Saved steps"), num(&self.w10.save_mb, 1, 1024, "Saved size (MB)")];
        if let Some(Err(e)) = fields.iter().find(|f| f.is_err()) {
            self.status = e.clone();
            return;
        }
        let [mb, steps, cap] = fields.map(|f| f.ok().flatten());
        if let Some(mb) = mb {
            self.w10_act("control.set_undo_depth", json!({"bytes": mb * 1_048_576}), "Undo memory limit");
        }
        if let Some(n) = steps {
            self.w10_act("settings.set", json!({"key": UNDO_KEYS[1], "value": n.to_string()}), "Saved undo steps");
        }
        if let Some(n) = cap {
            self.w10_act("settings.set", json!({"key": UNDO_KEYS[2], "value": n.to_string()}), "Saved undo size");
        }
    }
}

pub fn tab_name(t: DockTab) -> &'static str {
    match t {
        DockTab::Mixer => "Mixer",
        DockTab::PianoRoll => "Piano Roll",
        DockTab::Record => "Record",
        DockTab::Routing => "Routing",
        DockTab::Devices => "Devices",
        DockTab::Arrange => "Arrangement",
        DockTab::W10(Tab::Manual) => "Manual",
        DockTab::W10(Tab::Clock) => "Clock",
        DockTab::W10(Tab::Tracks) => "Track Manager",
        DockTab::W10(Tab::Library) => "Library",
        DockTab::W16(crate::w16::Tab::Lists) => "Lists",
        DockTab::W16(crate::w16::Tab::Notes) => "Project Notes",
        DockTab::W16(crate::w16::Tab::Workspace) => "Workspace",
        DockTab::Tasks => "Tasks",
        DockTab::History => "Undo History",
        _ => "The panel",
    }
}

/// The menu check marks of this lane's items (`None`: not a toggle).
pub fn checked(s: &App, c: &W10Cmd) -> Option<bool> {
    Some(match c {
        W10Cmd::SetView(v) => s.w10.view == *v,
        W10Cmd::UiKey(k) => ui_key(s, k).unwrap_or(*k == LABELS && s.engine.desk().is_none()),
        W10Cmd::Pin(b) => if *b { s.w10.pin_browser } else { s.w10.pin_inspector },
        W10Cmd::OnTop => s.w10.on_top,
        W10Cmd::Float => s.w10.floating.is_some(),
        W10Cmd::TimeFormat(f) => format(s) == *f,
        W10Cmd::More(crate::w10_more::MoreCmd::Crosshair) => crate::w10_more::crosshair_on(s),
        _ => return None,
    })
}

/// Script lines: `w10.show manual|clock|tracks`, `w10.manual ID`, `w10.find TEXT`, `w10.view arrange|mix|edit`,
/// `w10.float`, `w10.help KEY`, `w10.format FORMAT`, `w10.toolmenu`.
pub fn parse(id: &str, rest: &str) -> Option<Result<Command, String>> {
    let c = match id {
        "w10.show" => W10Cmd::Show(match rest {
            "manual" => Tab::Manual,
            "clock" => Tab::Clock,
            "tracks" => Tab::Tracks,
            "library" => Tab::Library,
            x => return Some(Err(format!("w10.show: no panel {x}"))),
        }),
        "w10.manual" => W10Cmd::Manual(rest.to_string()),
        "w10.view" => W10Cmd::SetView(match rest {
            "mix" => View::Mix,
            "edit" => View::Edit,
            _ => View::Arrange,
        }),
        "w10.float" => W10Cmd::Float,
        "w10.help" => W10Cmd::HelpFor(Some(rest.to_string())),
        "w10.format" => W10Cmd::TimeFormat(match rest {
            "ticks" => "ticks",
            "time" => "time",
            _ => "bars_beats",
        }),
        "w10.toolmenu" => W10Cmd::ToolMenu,
        "w10.tools" => W10Cmd::More(crate::w10_more::MoreCmd::ToolsMenu),
        "w10.crosshair" => W10Cmd::More(crate::w10_more::MoreCmd::Crosshair),
        _ => return crate::w10_lib::parse(id, rest),
    };
    Some(Ok(Command::W10(c)))
}


/// In the Mix and Edit views the dock fills the centre (the mixer or the note editor is the main panel).
pub fn dock_fills(s: &App) -> bool {
    s.w10.view != View::Arrange && s.show_dock
}

