//! Rune's own key map (wave 2, W6). The engine's `shortcuts.*` belong to the Qt window: serve mode
//! answers `shortcuts.list` with `requires` (measured on `0.4.0-alpha.8823`), so Rune keeps its own
//! bindings. The defaults are the chords of `command::ACTIONS`; a person's changes are overrides kept
//! in Rune's settings file (`prefs.rs`). One rule decides what a key does, for the menus, the palette,
//! the window's keys and the editor: [`KeyMap::chord`] and [`KeyMap::action_for`].
//!
//! A chord is written `Primary+Shift+K` in the settings file and in exported key maps (`Primary` is
//! Ctrl, Cmd on macOS), so a file moves between platforms; menus show the platform's word
//! (`Chord::label`).

use rune::{Key, KeyEvent};
use serde_json::{Value, json};

use crate::command::{ACTIONS, Action, Chord, ChordKey};

/// The format tag of an exported key map file.
pub const FILE_FORMAT: &str = "zene-rune-keys";

/// The keys a binding may use, said when a captured key cannot be bound.
pub const BINDABLE: &str = "letters, digits, punctuation, Space, Delete, Home, Enter, the arrow keys and F2 to F24, alone or with Ctrl (Cmd on macOS) and Shift";

/// A chord in the file form: `Primary+Shift+K`, `Space`, `Shift+Left`.
pub fn chord_text(c: &Chord) -> String {
    let k = match c.key {
        ChordKey::Char(ch) => ch.to_uppercase().to_string(),
        ChordKey::Space => "Space".into(),
        ChordKey::Delete => "Delete".into(),
        ChordKey::Home => "Home".into(),
        ChordKey::Left => "Left".into(),
        ChordKey::Right => "Right".into(),
        ChordKey::Escape => "Escape".into(),
        ChordKey::Enter => "Enter".into(),
        ChordKey::Up => "Up".into(),
        ChordKey::Down => "Down".into(),
        ChordKey::F(n) => format!("F{n}"),
    };
    format!("{}{}{k}", if c.primary { "Primary+" } else { "" }, if c.shift { "Shift+" } else { "" })
}

/// The file form back to a chord (`Ctrl+` and `Cmd+` are read as `Primary+`), or why not.
pub fn parse_chord(text: &str) -> Result<Chord, String> {
    let mut primary = false;
    let mut shift = false;
    let parts: Vec<&str> = text.trim().split('+').collect();
    let (last, mods) = match parts.split_last() {
        Some((l, m)) if !l.is_empty() => (*l, m),
        // `Primary++` is the plus key: the last part is empty.
        _ if text.ends_with("++") => ("+", &parts[..parts.len().saturating_sub(2)]),
        _ => return Err(format!("'{text}' names no key")),
    };
    for m in mods {
        match m.to_ascii_lowercase().as_str() {
            "primary" | "ctrl" | "cmd" => primary = true,
            "shift" => shift = true,
            other => return Err(format!("'{text}': '{other}' is not a modifier Rune's key map takes (Primary, Ctrl, Cmd, Shift)")),
        }
    }
    let key = match last.to_ascii_lowercase().as_str() {
        "space" => ChordKey::Space,
        "delete" | "del" => ChordKey::Delete,
        "home" => ChordKey::Home,
        "left" => ChordKey::Left,
        "right" => ChordKey::Right,
        "escape" | "esc" => ChordKey::Escape,
        "enter" | "return" => ChordKey::Enter,
        "up" => ChordKey::Up,
        "down" => ChordKey::Down,
        s if s.len() > 1 && s.starts_with('f') && s[1..].parse::<u8>().is_ok_and(|n| (1..=24).contains(&n)) => ChordKey::F(s[1..].parse().unwrap_or(1)),
        s if s.chars().count() == 1 => ChordKey::Char(s.chars().next().unwrap_or(' ')),
        _ => return Err(format!("'{text}': '{last}' is not a key Rune's key map takes ({BINDABLE})")),
    };
    Ok(Chord { primary, shift, key })
}

/// The chord a pressed key makes, for capturing a new binding (`Err`: why it cannot be bound).
pub fn chord_from_event(ev: &KeyEvent) -> Result<Chord, String> {
    let m = ev.mods;
    if m.alt {
        return Err(format!("Alt chords are not bound in Rune's key map (it takes {BINDABLE})"));
    }
    let key = match &ev.key {
        Key::Command(c) => ChordKey::Char(c.to_ascii_lowercase()),
        Key::Text(t) if t == " " => ChordKey::Space,
        Key::Text(t) if t.chars().count() == 1 => ChordKey::Char(t.chars().next().unwrap_or(' ').to_ascii_lowercase()),
        Key::Delete | Key::Backspace => ChordKey::Delete,
        Key::Home => ChordKey::Home,
        Key::Left => ChordKey::Left,
        Key::Right => ChordKey::Right,
        Key::Up => ChordKey::Up,
        Key::Down => ChordKey::Down,
        Key::Enter => ChordKey::Enter,
        Key::Function(1) => return Err("F1 opens the help for the focused control and Shift+F1 is What's This?: they stay as they are".into()),
        Key::Function(6) => return Err("F6 moves between the window's regions: it stays as it is".into()),
        Key::Function(n) => ChordKey::F(*n),
        k => return Err(format!("{k:?} cannot be bound: Rune's key map takes {BINDABLE}")),
    };
    // A typed capital is Shift held; punctuation keeps the character the layout gave.
    let shifted_text = matches!(&ev.key, Key::Text(t) if t.chars().next().is_some_and(char::is_uppercase));
    Ok(Chord { primary: m.cmd, shift: m.shift || shifted_text, key })
}

/// The person's changes to the default bindings: (action id, chord or `None` for unbound).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct KeyMap {
    pub overrides: Vec<(String, Option<Chord>)>,
}

impl KeyMap {
    /// The chord action `a` is bound to now.
    pub fn chord(&self, a: &Action) -> Option<Chord> {
        match self.overrides.iter().find(|o| o.0 == a.id) {
            Some((_, c)) => *c,
            None => a.chord,
        }
    }
    pub fn chord_of(&self, id: &str) -> Option<Chord> {
        crate::command::action(id).and_then(|a| self.chord(a))
    }
    /// The action a key event runs.
    pub fn action_for(&self, ev: &KeyEvent) -> Option<&'static Action> {
        ACTIONS.iter().find(|a| self.chord(a).is_some_and(|c| c.matches(ev)))
    }
    /// The action other than `id` already bound to `chord`.
    pub fn conflict(&self, id: &str, chord: Chord) -> Option<&'static Action> {
        ACTIONS.iter().find(|a| a.id != id && self.chord(a) == Some(chord))
    }
    /// Bind `id` to `chord` (`None`: unbind). A chord equal to the default drops the override.
    pub fn set(&mut self, id: &str, chord: Option<Chord>) {
        self.overrides.retain(|o| o.0 != id);
        if crate::command::action(id).is_some_and(|a| a.chord != chord) {
            self.overrides.push((id.to_string(), chord));
        }
    }
    /// Put `id` back to its default chord.
    pub fn reset(&mut self, id: &str) {
        self.overrides.retain(|o| o.0 != id);
    }
    pub fn is_changed(&self, id: &str) -> bool {
        self.overrides.iter().any(|o| o.0 == id)
    }

    /// The overrides as the settings file keeps them: `{id: "Primary+K" | null}`.
    pub fn to_json(&self) -> Value {
        let mut m = serde_json::Map::new();
        for (id, c) in &self.overrides {
            m.insert(id.clone(), c.as_ref().map_or(Value::Null, |c| json!(chord_text(c))));
        }
        Value::Object(m)
    }

    /// Read overrides: every entry is checked (a known action, a chord Rune can bind) and the
    /// whole map must leave no chord bound twice. `Err` lists every problem; nothing is taken then.
    pub fn from_json(v: &Value) -> Result<KeyMap, Vec<String>> {
        let Some(o) = v.as_object() else { return Err(vec!["the key map is not an object of action ids".into()]) };
        let mut map = KeyMap::default();
        let mut errs = Vec::new();
        for (id, c) in o {
            if crate::command::action(id).is_none() {
                errs.push(format!("'{id}' is not one of Rune's actions"));
                continue;
            }
            match c {
                Value::Null => map.set(id, None),
                Value::String(s) => match parse_chord(s) {
                    Ok(ch) => map.set(id, Some(ch)),
                    Err(e) => errs.push(format!("{id}: {e}")),
                },
                _ => errs.push(format!("{id}: a chord is a string such as \"Primary+K\", or null for none")),
            }
        }
        errs.extend(map.clashes());
        if errs.is_empty() { Ok(map) } else { Err(errs) }
    }

    /// Chords bound to two actions, as sentences (empty when every chord is bound once).
    pub fn clashes(&self) -> Vec<String> {
        let bound: Vec<(&str, Chord)> = ACTIONS.iter().filter_map(|a| self.chord(a).map(|c| (a.id, c))).collect();
        let mut out = Vec::new();
        for (i, (id, c)) in bound.iter().enumerate() {
            if let Some((other, _)) = bound[i + 1..].iter().find(|(_, d)| d == c) {
                out.push(format!("{} is bound to both {id} and {other}", chord_text(c)));
            }
        }
        out
    }

    /// An exported key map file: the format tag and every action's chord (defaults included, so the
    /// file says the whole map), `null` for unbound.
    pub fn export(&self) -> Value {
        let mut keys = serde_json::Map::new();
        for a in ACTIONS {
            keys.insert(a.id.into(), self.chord(a).map_or(Value::Null, |c| json!(chord_text(&c))));
        }
        json!({"format": FILE_FORMAT, "version": 1, "keys": keys})
    }

    /// A key map file read back. Entries equal to the defaults become no override.
    pub fn import(v: &Value) -> Result<KeyMap, Vec<String>> {
        if v["format"] != FILE_FORMAT {
            return Err(vec![format!("not a Rune key map file (its format is not \"{FILE_FORMAT}\")")]);
        }
        KeyMap::from_json(&v["keys"])
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use rune::Mods;

    #[test]
    fn chords_round_trip_through_the_file_form_and_bad_ones_are_refused_with_the_reason() {
        for a in ACTIONS.iter().filter_map(|a| a.chord) {
            assert_eq!(parse_chord(&chord_text(&a)).unwrap(), a, "{}", chord_text(&a));
        }
        assert_eq!(parse_chord("Ctrl+Shift+k").unwrap(), Chord { primary: true, shift: true, key: ChordKey::Char('k') });
        assert_eq!(parse_chord("Primary++").unwrap().key, ChordKey::Char('+'));
        assert!(parse_chord("Alt+K").unwrap_err().contains("not a modifier"));
        assert_eq!(parse_chord("F5").unwrap().key, ChordKey::F(5));
        assert!(parse_chord("Insert").unwrap_err().contains("not a key"));
        assert!(parse_chord("").is_err());
    }

    #[test]
    fn a_captured_key_becomes_a_chord_and_unbindable_keys_say_why() {
        let ctrl = Mods { cmd: true, ctrl: true, ..Mods::default() };
        assert_eq!(chord_from_event(&KeyEvent { key: Key::Command('k'), mods: Mods { shift: true, ..ctrl } }).unwrap(), Chord { primary: true, shift: true, key: ChordKey::Char('k') });
        assert_eq!(chord_from_event(&KeyEvent { key: Key::Text("Q".into()), mods: Mods::default() }).unwrap(), Chord { primary: false, shift: true, key: ChordKey::Char('q') });
        assert!(chord_from_event(&KeyEvent { key: Key::Text("q".into()), mods: Mods { alt: true, ..Mods::default() } }).is_err());
        assert!(chord_from_event(&KeyEvent { key: Key::Escape, mods: Mods::default() }).is_err());
    }

    #[test]
    fn overrides_rebind_unbind_reset_and_find_conflicts() {
        let mut m = KeyMap::default();
        let dup = crate::command::action("clip.duplicate").unwrap();
        let d = dup.chord.unwrap();
        assert_eq!(m.conflict("transport.metronome", d).map(|a| a.id), Some("clip.duplicate"));
        let k = Chord { primary: true, shift: true, key: ChordKey::Char('9') };
        assert!(m.conflict("clip.duplicate", k).is_none());
        m.set("clip.duplicate", Some(k));
        assert_eq!(m.chord(dup), Some(k));
        let ev = KeyEvent { key: Key::Command('9'), mods: Mods { cmd: true, ctrl: true, shift: true, ..Mods::default() } };
        assert_eq!(m.action_for(&ev).map(|a| a.id), Some("clip.duplicate"));
        let old = KeyEvent { key: Key::Command('d'), mods: Mods { cmd: true, ctrl: true, ..Mods::default() } };
        assert!(m.action_for(&old).is_none(), "the old chord does nothing now");
        m.set("clip.split", None);
        assert_eq!(m.chord_of("clip.split"), None);
        let back = KeyMap::from_json(&m.to_json()).unwrap();
        assert_eq!(back, m);
        m.reset("clip.duplicate");
        assert_eq!(m.chord(dup), Some(d));
        m.set("clip.split", crate::command::action("clip.split").unwrap().chord);
        assert!(!m.is_changed("clip.split"), "binding the default again drops the override");
    }

    #[test]
    fn an_imported_map_is_checked_whole_and_refused_with_every_problem() {
        let m = KeyMap::default();
        let file = m.export();
        assert_eq!(KeyMap::import(&file).unwrap(), KeyMap::default(), "the defaults export and import as no override");
        let mut bad = file.clone();
        bad["keys"]["clip.split"] = json!("Primary+D");
        bad["keys"]["no.such"] = json!("K");
        let errs = KeyMap::import(&bad).unwrap_err();
        assert!(errs.iter().any(|e| e.contains("no.such")), "{errs:?}");
        assert!(errs.iter().any(|e| e.contains("bound to both")), "{errs:?}");
        assert!(KeyMap::import(&json!({"keys": {}})).is_err(), "a file of another format is refused");
    }
}
