//! The shell lane's context help and per-frame work (wave 3, W10): what a control is (F1, What's
//! This?), Keep on Top, the task indicator's spoken ends and the smooth-scroll follow. `w10.rs` has
//! the state and commands.

use serde_json::json;

use crate::command::Command;
use crate::state::*;
use crate::w10::{SMOOTH, W10Cmd, ui_key};

/// What a control is, the command it runs, its key and the manual's section for it.
#[derive(Clone, Debug, PartialEq)]
pub struct ContextHelp {
    pub key: String,
    pub name: String,
    pub help: String,
    pub runs: Option<String>,
    pub shortcut: Option<String>,
    pub topic: &'static str,
}

/// The manual's section for a menu, as the Qt app resolves a control's topic from its command group.
pub fn topic_of(menu: MenuId) -> &'static str {
    match menu {
        MenuId::File => "projects",
        MenuId::Clip | MenuId::Track | MenuId::Navigate | MenuId::Range | MenuId::Snap => "arrange",
        MenuId::Notes => "notes",
        MenuId::Launcher => "launch",
        MenuId::Record => "record",
        MenuId::View | MenuId::Window => "customise",
        _ => "window",
    }
}

/// The controls named outside the menus: (key prefix, name, what it does, the action it runs, topic).
const CONTROLS: &[(&str, &str, &str, Option<&str>, &str)] = &[
    ("play", "Play / Stop", "Starts or stops the engine's transport.", Some("transport.play_stop"), "window"),
    ("rewind", "Return to start", "Moves the play head to bar 1.", Some("transport.rewind"), "window"),
    ("tempo", "Tempo", "The song's tempo in whole beats per minute; type a value and press Enter.", None, "window"),
    ("loop", "Loop", "Turns the arrangement loop on or off; drag the ruler's top strip to set it.", Some("transport.loop"), "arrange"),
    ("metronome", "Metronome", "Turns the click on or off.", Some("transport.metronome"), "record"),
    ("snap", "Snap", "Snaps edits to the grid; Alt bypasses it during one drag.", Some("edit.snap"), "arrange"),
    ("fader-", "Volume fader", "The channel's level; arrows step it, Shift+arrows finely.", None, "mix"),
    ("pan-", "Pan", "The channel's position between left and right.", None, "mix"),
    ("mute-", "Mute", "Silences the track.", Some("track.mute"), "mix"),
    ("solo-", "Solo", "Plays this track alone (with any other soloed).", Some("track.solo"), "mix"),
    ("arm-", "Record arm", "Arms the track to record its input.", None, "record"),
    ("clip-", "Clip", "A clip in the arrangement: drag to move, its edges to trim; Enter selects it.", None, "arrange"),
    ("note-", "Note", "A note in the piano roll: drag to move, its edges to resize.", None, "notes"),
    ("track-", "Track", "A track's header: click selects it, right-click opens the Track menu.", None, "arrange"),
    ("ruler", "Ruler", "Click to move the play head; Left and Right step by the grid.", None, "arrange"),
    ("lib-", "Browser item", "An item of the engine's library: Enter or a drag adds it to a track.", Some("browser.add_selected"), "window"),
    ("tab-", "Dock tab", "Opens its panel in the dock; Left and Right move between the tabs.", None, "window"),
    ("search-commands", "Search commands", "Finds any command by name, with its menu and shortcut.", Some("help.commands"), "window"),
    ("manual-", "Manual", "The product manual, browsable by section, with a find field.", Some("help.manual"), "access"),
];

/// What the control with key `key` is: a menu item names its action; other controls are found in
/// the table of named controls. `None`: nothing is recorded for that key.
pub fn describe(s: &App, key: &str) -> Option<ContextHelp> {
    let chord = |id: &str| crate::command::action(id).and_then(|a| s.prefs.rune.keys.chord(a)).map(|c| c.label());
    if let Some(a) = key.strip_prefix("mi-").and_then(crate::command::action) {
        return Some(ContextHelp { key: key.into(), name: a.title.into(), help: a.help.into(), runs: Some(format!("{} ({})", a.title, a.id)), shortcut: chord(a.id), topic: topic_of(a.menu) });
    }
    if let Some(m) = crate::ui::MENUS.iter().find(|m| m.1 == key) {
        let title = crate::command::menu_title(m.0);
        return Some(ContextHelp { key: key.into(), name: format!("{title} menu"), help: format!("Opens the {title} menu; the arrows move through it and Escape closes it."), runs: None, shortcut: None, topic: topic_of(m.0) });
    }
    let c = CONTROLS.iter().find(|c| if c.0.ends_with('-') { key.starts_with(c.0) } else { key == c.0 })?;
    let runs = c.3.and_then(crate::command::action).map(|a| format!("{} ({})", a.title, a.id));
    Some(ContextHelp { key: key.into(), name: c.1.into(), help: c.2.into(), runs, shortcut: c.3.and_then(chord), topic: c.4 })
}

/// Ends of tasks not said yet: "<title>: done|failed|cancelled" (the Qt indicator's words), each once.
pub fn task_news(s: &mut App) -> Vec<(String, bool)> {
    let Some(v) = s.engine.desk().and_then(|d| d.get("task.list", &json!({}))).cloned() else { return Vec::new() };
    let first = !s.w10.tasks_seen;
    s.w10.tasks_seen = true;
    let mut out = Vec::new();
    for t in v["tasks"].as_array().into_iter().flatten() {
        let (id, st) = (t["id"].as_i64().unwrap_or(-1), t["state"].as_str().unwrap_or(""));
        if !matches!(st, "done" | "failed" | "cancelled") || s.w10.said.contains(&id) {
            continue;
        }
        s.w10.said.push(id);
        if s.w10.said.len() > 64 {
            s.w10.said.remove(0);
        }
        if !first {
            out.push((format!("{}: {st}", t["title"].as_str().unwrap_or("Task")), st == "failed"));
        }
    }
    out
}

thread_local! {
    static WINDOW: std::cell::RefCell<Option<rune::WindowHandle>> = const { std::cell::RefCell::new(None) };
}

/// Rune's window, for Keep on Top (`main` hands it over when the window exists).
pub fn note_window(h: &rune::WindowHandle) {
    WINDOW.with(|w| *w.borrow_mut() = Some(h.clone()));
}

/// Smooth scroll (the engine's `ui/smoothscroll`) is on: the arranger follows the play head
/// continuously instead of a page at a time.
pub fn smooth_follow(s: &App) -> bool {
    ui_key(s, SMOOTH) == Some(true)
}

/// Once a frame: Keep on Top asked of the window, ended tasks said, the smooth follow. True when the
/// view must run again.
pub fn poll(s: &mut App, tx: &mut rune::Tx) -> bool {
    let mut changed = false;
    if let Some(on) = s.w10.on_top_asked.take() {
        let done = WINDOW.with(|w| w.borrow().as_ref().map(|h| h.set_always_on_top(on)).is_some());
        if !done {
            s.status = "Keep on Top: there is no window to keep on top (headless)".into();
        }
    }
    for (words, failed) in task_news(s) {
        crate::prefs::say(s, tx, words, failed);
        changed = true;
    }
    if s.playing() && !s.arr.auto.no_follow && smooth_follow(s) {
        let pos = s.engine.snapshot().position;
        let before = s.scroll;
        s.set_scroll(pos - (s.lanes_width() as f64 / 3.0) / s.px_per_tick());
        changed |= (s.scroll - before).abs() > 1e-9;
    }
    changed
}

/// F1, Shift+F1 and Escape (out of What's This? or the tool menu). True when taken.
pub fn on_key(s: &mut App, ev: &rune::KeyEvent, tx: &mut rune::Tx) -> bool {
    match ev.key {
        rune::Key::Function(1) if ev.mods.shift => s.run(Command::W10(W10Cmd::WhatsThis(true))),
        rune::Key::Function(1) => {
            let key = tx.focused().map(str::to_owned);
            s.run(Command::W10(W10Cmd::HelpFor(key)));
        }
        rune::Key::Escape if s.w10.whats_this => s.run(Command::W10(W10Cmd::WhatsThis(false))),
        rune::Key::Escape if s.w10.tool_menu => s.w10.tool_menu = false,
        rune::Key::Escape if s.desk.bus_menu.is_some() => s.desk.bus_menu = None,
        rune::Key::Escape if s.w10.more.tools_menu => s.w10.more.tools_menu = false,
        _ => return false,
    }
    true
}

/// The described control a What's This? click landed in: the picked element's key, else the nearest
/// keyed ancestor on its path that has a description.
pub fn picked_key(s: &App, key: Option<&str>, path: &str) -> Option<String> {
    let segs = path.split(['/', '>', ' ']).filter(|x| !x.is_empty()).rev();
    key.into_iter().chain(segs).find(|k| describe(s, k).is_some()).map(str::to_owned)
}
