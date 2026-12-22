//! Rune's key map in the engine (W20; decision D2). While this window is attached (`front.rs`) its
//! actions are the engine's shortcut list: `shortcuts.list` says each one's keys, and every change made
//! here is `shortcuts.set`, `reset`, `import` or `preset_apply`, one undo step each. The map in use is
//! what the engine last answered (`Prefs::keys`), so a change by an agent, another connection or an undo
//! is followed the same way. Without such an engine the keys stay in Rune's settings file.
//!
//! The engine writes keys as Qt's portable text ("Ctrl+Shift+K", "Del"; Ctrl is Cmd on macOS). Keys this
//! window cannot bind (Alt chords, two-chord sequences) stay in the engine's map and are shown as kept
//! but unused; ids of other front ends' actions are kept too.

use serde_json::{Value, json};

use crate::command::{ACTIONS, Chord, ChordKey};
use crate::front::{Attach, KeyRow};
use crate::keymap::{self, KeyMap};
use crate::state::App;

/// The registry command an action runs, where one command is the same act: a shipped key map
/// (`shortcuts.preset_apply`) names its keys by these.
const COMMANDS: &[(&str, &str)] = &[
    ("file.new", "project.new"), ("file.open", "project.open"), ("file.save", "project.save"), ("file.start_hub", "window.start_hub"),
    ("control.undo", "control.undo"), ("control.redo", "control.redo"), ("transport.record", "transport.record"),
    ("help.commands", "window.command_palette"), ("help.manual", "app.help"), ("help.shortcuts", "window.shortcuts"), ("help.ask", "window.ask"),
    ("prefs.open", "window.settings"), ("view.fullscreen", "window.fullscreen"), ("window.keep_on_top", "window.stay_on_top"),
    ("arr.zoom_back", "arrangement.zoom_back"), ("arr.zoom_forward", "arrangement.zoom_forward"), ("arr.zoom_toggle", "arrangement.zoom_toggle"),
    ("window.large_clock", "window.large_clock"), ("window.tuner", "window.tuner"), ("studio.live", "window.livecode"), ("studio.collab", "collab.show_panel"),
    ("nav.tool_menu", "window.tool_menu"), ("help.tours", "app.tour"), ("window.phase_scope", "window.phase_scope"),
];

/// The label of the act that moves the settings file's keys.
const OWN: &str = "This window's own keys moved into the engine's key map";

/// A chord as the engine writes keys.
pub fn qt_text(c: &Chord) -> String {
    let k = match c.key {
        ChordKey::Delete => "Del".to_string(),
        ChordKey::Enter => "Return".into(),
        ChordKey::Escape => "Esc".into(),
        _ => return keymap::chord_text(c).replace("Primary+", "Ctrl+"),
    };
    format!("{}{}{k}", if c.primary { "Ctrl+" } else { "" }, if c.shift { "Shift+" } else { "" })
}

/// The engine's keys as a chord; `Err`: this window cannot bind them.
pub fn of_qt(text: &str) -> Result<Option<Chord>, String> {
    if text.is_empty() {
        return Ok(None);
    }
    keymap::parse_chord(text).map(Some)
}

/// Rune's actions, as `interface.attach` takes them.
pub fn actions() -> Value {
    ACTIONS.iter().map(|a| {
        let mut v = json!({"id": a.id, "title": a.title, "default_chord": a.chord.map_or(String::new(), |c| qt_text(&c))});
        if let Some((_, c)) = COMMANDS.iter().find(|c| c.0 == a.id) {
            v["command"] = json!(c);
        }
        v
    }).collect()
}

/// The engine's rows as Rune's bindings, and the keys this window cannot use: (action, keys).
pub fn map_of(rows: &[KeyRow]) -> (KeyMap, Vec<(String, String)>) {
    let mut map = KeyMap::default();
    let mut unused = Vec::new();
    for r in rows.iter().filter(|r| r.overridden && crate::command::action(&r.id).is_some()) {
        match of_qt(&r.keys) {
            Ok(c) => map.set(&r.id, c),
            Err(_) => {
                map.set(&r.id, None);
                unused.push((r.id.clone(), r.keys.clone()));
            }
        }
    }
    (map, unused)
}

/// The keys stored for actions this window does not have (the Qt window's menus): kept through a reset.
fn others(rows: &[KeyRow]) -> Value {
    Value::Object(rows.iter().filter(|r| r.overridden && crate::command::action(&r.id).is_none()).map(|r| (r.id.clone(), json!(r.keys))).collect())
}

fn overrides(map: &KeyMap) -> Value {
    Value::Object(map.overrides.iter().map(|(id, c)| (id.clone(), json!(c.map_or(String::new(), |c| qt_text(&c))))).collect())
}

/// Whether the engine keeps this window's keys now.
pub fn on(s: &App) -> bool {
    s.prefs.engine_keys.is_some()
}

/// Once a frame: the engine's map when it changed; Rune's own again when the engine no longer keeps one.
pub fn follow(s: &mut App) -> bool {
    let answered = s.key_answer();
    let Some(f) = s.engine.front_state() else { return false };
    if s.prefs.engine_seen == Some(f.version) {
        return answered;
    }
    let version = f.version;
    let level = f.announce.as_deref().filter(|_| f.attach == Attach::On).and_then(|l| crate::prefs::ANNOUNCE.iter().find(|a| a.1 == l)).map(|a| a.0);
    let new = f.keys.as_deref().filter(|_| f.attach == Attach::On).map(map_of);
    s.prefs.engine_seen = Some(version);
    let (map, unused) = new.map_or((None, Vec::new()), |(m, u)| (Some(m), u));
    let changed = std::mem::replace(&mut s.prefs.engine_announce, level) != level || s.prefs.engine_keys != map || s.prefs.unused_keys != unused;
    s.prefs.engine_keys = map;
    s.prefs.unused_keys = unused;
    changed || answered
}

impl App {
    fn keys_act(&mut self, cmd: &str, args: Value, label: String) {
        match self.engine.desk_act(cmd, &args, &label) {
            Ok(()) => self.prefs.key_act = Some(label),
            Err(e) => self.key_said(e),
        }
    }

    fn key_said(&mut self, text: String) {
        self.prefs.said = text;
        self.status = self.prefs.said.clone();
        self.prefs.to_say.push((self.prefs.said.clone(), false));
    }

    /// The engine's answer to the last change of a key is said when it is there, a refusal in its words.
    fn key_answer(&mut self) -> bool {
        let Some(label) = self.prefs.key_act.clone() else { return false };
        let own = label == OWN;
        let answer = self.engine.desk().filter(|d| !d.pending.contains(&label)).and_then(|d| d.last.clone()).filter(|l| l.0 == label);
        let Some((_, refused)) = answer else { return false };
        self.prefs.key_act = None;
        let mut text = match &refused {
            None => label,
            Some(why) => format!("{label}: the engine refused it: {why}"),
        };
        if own && refused.is_none() {
            // Only now: a refused move must not lose them.
            self.prefs.rune.keys = KeyMap::default();
            if let Err(e) = self.prefs.persist() {
                text = format!("{text}, but Rune's settings file could not be written: {e}");
            }
        }
        self.key_said(text);
        true
    }

    /// Give an action a chord (`take`: from the action that has it).
    pub fn engine_bind(&mut self, id: &str, chord: Option<Chord>, take: bool) {
        let title = crate::command::action(id).map_or(id, |a| a.title);
        let label = chord.map_or(format!("{title} has no key now"), |c| format!("{title} is now {}", c.label()));
        let mut args = json!({"id": id, "keys": chord.map_or(String::new(), |c| qt_text(&c))});
        if take {
            args["force"] = json!(true);
        }
        self.keys_act("shortcuts.set", args, label);
    }

    /// The default key back; when another action has taken it meanwhile, that one is left without a key.
    pub fn engine_reset_key(&mut self, id: &str) {
        let Some(a) = crate::command::action(id) else { return };
        match a.chord.filter(|c| self.prefs.keys().conflict(id, *c).is_some()) {
            Some(c) => self.engine_bind(id, Some(c), true),
            None => self.keys_act("shortcuts.reset", json!({"id": id, "scope": ""}), format!("{} has its default key again", a.title)),
        }
    }

    /// Every key of this window back to its default: the map replaced by the other front ends' keys alone.
    pub fn engine_reset_keys(&mut self) {
        let keep = self.engine.front_state().and_then(|f| f.keys.as_deref()).map_or(json!({}), others);
        self.keys_act("shortcuts.import", json!({"overrides": keep, "replace": true}), "Every key is back to its default".into());
    }

    /// What a screen reader is told, kept by the engine (`view.announcements`).
    pub fn engine_announce(&mut self, id: &str, name: &str) {
        self.keys_act("view.announcements", json!({"level": id}), format!("Announcements: {name}"));
    }

    /// Write the map to a file, or read one: the engine's own format, or a key map Rune once exported.
    pub fn engine_keys_file(&mut self, path: &str, export: bool) -> Result<(), String> {
        if export {
            self.keys_act("shortcuts.export", json!({"file": path}), format!("The key map was written to {path}"));
            return Ok(());
        }
        let own = std::fs::read_to_string(path).ok().and_then(|t| serde_json::from_str::<Value>(&t).ok()).filter(|v| v["format"] == keymap::FILE_FORMAT);
        let args = match own {
            Some(v) => json!({"overrides": overrides(&KeyMap::import(&v).map_err(|e| format!("The key map was not imported (nothing changed): {}", e.join("; ")))?)}),
            None => json!({"file": path}),
        };
        self.keys_act("shortcuts.import", args, format!("The key map was read from {path}"));
        Ok(())
    }

    /// The keys Rune's settings file still holds from before the engine kept them, moved into it once.
    pub fn engine_take_own_keys(&mut self) {
        let args = json!({"overrides": overrides(&self.prefs.rune.keys)});
        self.keys_act("shortcuts.import", args, OWN.into());
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn every_default_chord_goes_to_the_engine_and_back_and_what_rune_cannot_bind_is_kept_aside() {
        for c in ACTIONS.iter().filter_map(|a| a.chord) {
            assert_eq!(of_qt(&qt_text(&c)), Ok(Some(c)), "{}", qt_text(&c));
        }
        assert_eq!(of_qt("F9").unwrap().map(|c| c.key), Some(ChordKey::F(9)));
        let row = |id: &str, keys: &str| KeyRow { id: id.into(), keys: keys.into(), overridden: true };
        let (m, unused) = map_of(&[row("clip.split", "Ctrl+Alt+K"), row("transport.record", "F9"), row("clip.duplicate", ""), row("File > Save", "Ctrl+S")]);
        assert_eq!(unused, vec![("clip.split".to_string(), "Ctrl+Alt+K".to_string())]);
        assert_eq!((m.chord_of("clip.split"), m.chord_of("clip.duplicate")), (None, None));
        assert_eq!(m.chord_of("transport.record").map(|c| qt_text(&c)), Some("F9".into()));
        assert_eq!(others(&[row("File > Save", "Ctrl+S"), row("clip.split", "K")]), json!({"File > Save": "Ctrl+S"}));
    }

    #[test]
    fn the_actions_name_only_commands_the_engine_has_and_every_named_action_exists() {
        let surface: Value = serde_json::from_str(include_str!("../../parity/control-surface.json")).unwrap();
        let ids: Vec<&str> = surface["commands"].as_array().unwrap().iter().filter_map(|c| c["id"].as_str()).collect();
        for (a, c) in COMMANDS {
            assert!(crate::command::action(a).is_some(), "no action {a}");
            assert!(ids.contains(c), "the engine has no {c}");
        }
        assert_eq!(actions().as_array().unwrap().len(), ACTIONS.len());
        for h in crate::front::HANDLES {
            assert!(ids.contains(h), "the engine has no {h}");
        }
    }
}
