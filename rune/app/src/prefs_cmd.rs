//! What the Preferences window's controls do (wave 2, W6): `PrefsCmd`, carried out by
//! `App::run_prefs`. Engine settings are the engine's commands (sent through the desk link, never
//! waited for; refusals in the engine's words); Rune's own settings change here and are written to
//! Rune's settings file at once.

use rune::{Key, KeyEvent, Tx};
use serde_json::{Value, json};

use crate::command::{Chord, Command};
use crate::keymap::{self, KeyMap};
use crate::keys_engine;
use crate::prefs::*;
use crate::state::App;

/// The product's page, as the Qt app's Online Help opens it (`src/gui/ControlCommandsShell.cpp`'s
/// `kHelpUrl`: the engine's `app.online_help` needs a display and a person, so Rune opens it itself).
pub const HELP_URL: &str = "https://github.com/KRUZZZZY/zene-studio";

#[derive(Clone, Debug, PartialEq)]
pub enum PrefsCmd {
    /// Open the window at a page (or switch to it), and close it.
    Open(Page),
    Close,
    /// One engine command from a page, named for the history and the status line.
    Act { cmd: String, args: Value, label: String },
    /// Start (or stop: `None`) typing the value of engine setting `key`, from `text`.
    Edit(Option<(String, String)>),
    /// The typed value of the setting being edited: `settings.set`.
    Submit,
    /// Show one of the engine's settings pages (`None`: all of them).
    SettingsPage(Option<String>),
    /// Type into a field (scripts and tests).
    Type(Field, String),
    PresetSave,
    SettingsExport,
    SettingsImport,
    Theme(ThemeChoice),
    TextSize(f32),
    Announce(Announce),
    /// Wait for a key for this action; cancel waiting.
    Capture(&'static str),
    CaptureCancel,
    /// Bind an action to a chord (`None`: no key). A clash with another action asks first.
    Bind(&'static str, Option<Chord>),
    /// Take the clashing chord (the other action is left without a key), or keep things as they were.
    ClashReplace,
    ClashCancel,
    ResetKey(&'static str),
    ResetKeys,
    /// Close Preferences and play a guided tour (W20).
    Tour(String),
    /// The keys of Rune's settings file into the engine's key map (W20).
    KeysMove,
    KeysExport,
    KeysImport,
    LayoutSave,
    LayoutApply(String),
    LayoutRemove(String),
    ProjectLayoutSave,
    ProjectLayoutApply,
    ProjectLayoutClear,
    FullScreen,
    /// Speak the play position now.
    SayPosition,
    /// Open a link in the system browser (recorded only, outside the binary).
    Link(String),
    /// Send the typed question to `app.ask`.
    Ask,
    /// Close the window, then run this (a command answer's form, the command reference).
    Then(Box<Command>),
}

impl App {
    fn prefs_changed(&mut self, what: String) {
        match self.prefs.persist() {
            Ok(()) => self.prefs.said = what,
            Err(e) => self.prefs.said = format!("{what}, but Rune's settings file could not be written: {e}"),
        }
        self.status = self.prefs.said.clone();
        self.prefs.to_say.push((self.prefs.said.clone(), false));
    }

    fn act(&mut self, cmd: &str, args: Value, label: &str) {
        match self.engine.desk_act(cmd, &args, label) {
            Ok(()) => self.prefs.said = format!("{label}: sent"),
            Err(e) => self.prefs.said = e,
        }
        self.status = self.prefs.said.clone();
    }

    fn refuse(&mut self, why: String) {
        self.prefs.said = why.clone();
        self.prefs.to_say.push((why.clone(), true));
        self.status = why;
    }

    fn bind(&mut self, id: &'static str, chord: Option<Chord>) {
        if let Some(other) = chord.and_then(|c| self.prefs.keys().conflict(id, c)) {
            let c = chord.unwrap_or(Chord { primary: false, shift: false, key: crate::command::ChordKey::Space });
            self.prefs.clash = Some(Clash { id, chord: c, other: other.id });
            self.refuse(format!("{} is already {}'s key. Replace takes it (that action is left without a key); Cancel keeps both as they are", c.label(), other.title));
            return;
        }
        if keys_engine::on(self) {
            return self.engine_bind(id, chord, false);
        }
        self.prefs.rune.keys.set(id, chord);
        let title = crate::command::action(id).map_or(id, |a| a.title);
        self.prefs_changed(match chord {
            Some(c) => format!("{title} is now {}", c.label()),
            None => format!("{title} has no key now"),
        });
    }

    fn keys_file(&mut self, export: bool) {
        let path = self.prefs.path.text.trim().to_string();
        if path.is_empty() {
            return self.refuse("Type the file's path first: nothing was written or read".into());
        }
        if keys_engine::on(self) {
            if let Err(why) = self.engine_keys_file(&path, export) {
                self.refuse(why);
            }
            return;
        }
        if export {
            let text = serde_json::to_string_pretty(&self.prefs.rune.keys.export()).unwrap_or_default();
            match std::fs::write(&path, text) {
                Ok(()) => self.prefs_changed(format!("The key map was written to {path}")),
                Err(e) => self.refuse(format!("{path}: {e}")),
            }
            return;
        }
        let read = std::fs::read_to_string(&path).map_err(|e| vec![format!("{path}: {e}")]).and_then(|t| serde_json::from_str::<Value>(&t).map_err(|e| vec![format!("{path}: {e}")])).and_then(|v| KeyMap::import(&v));
        match read {
            Ok(k) => {
                self.prefs.rune.keys = k;
                self.prefs_changed(format!("The key map was read from {path}"));
            }
            Err(errs) => self.refuse(format!("The key map was not imported (nothing changed): {}", errs.join("; "))),
        }
    }

    fn named(&mut self) -> Option<String> {
        let n = self.prefs.name.text.trim().to_string();
        if n.is_empty() {
            self.refuse("Type a name first: nothing was saved".into());
            return None;
        }
        Some(n)
    }

    fn engine_path(&mut self, cmd: &str, label: &str) {
        let p = self.prefs.path.text.trim().to_string();
        if p.is_empty() {
            return self.refuse("Type the file's path first: nothing was sent".into());
        }
        self.act(cmd, json!({"file": p}), label);
    }

    fn layouts(&mut self, c: PrefsCmd) {
        match c {
            PrefsCmd::LayoutSave => {
                let Some(n) = self.named() else { return };
                let l = self.current_layout();
                self.prefs.rune.layouts.retain(|x| x.0 != n);
                self.prefs.rune.layouts.push((n.clone(), l));
                self.prefs_changed(format!("Layout \"{n}\" saved"));
            }
            PrefsCmd::LayoutApply(n) => match self.prefs.rune.layouts.iter().find(|x| x.0 == n).map(|x| x.1.clone()) {
                Some(l) => {
                    self.apply_layout(&l);
                    self.prefs_changed(format!("Layout \"{n}\" applied"));
                }
                None => self.refuse(format!("There is no saved layout \"{n}\"")),
            },
            PrefsCmd::LayoutRemove(n) => {
                self.prefs.rune.layouts.retain(|x| x.0 != n);
                self.prefs_changed(format!("Layout \"{n}\" removed"));
            }
            PrefsCmd::ProjectLayoutSave | PrefsCmd::ProjectLayoutApply | PrefsCmd::ProjectLayoutClear => {
                let Some(file) = self.layout_project() else {
                    return self.refuse("This project has no file yet: save it first, then its layout can be kept with it".into());
                };
                let found = self.prefs.rune.project_layouts.iter().find(|x| x.0 == file).map(|x| x.1.clone());
                match (c, found) {
                    (PrefsCmd::ProjectLayoutSave, _) => {
                        let l = self.current_layout();
                        self.prefs.rune.project_layouts.retain(|x| x.0 != file);
                        self.prefs.rune.project_layouts.push((file.clone(), l));
                        self.prefs_changed(format!("This layout is kept for {file}"));
                    }
                    (PrefsCmd::ProjectLayoutApply, Some(l)) => {
                        self.apply_layout(&l);
                        self.prefs_changed(format!("The layout kept for {file} applied"));
                    }
                    (PrefsCmd::ProjectLayoutClear, Some(_)) => {
                        self.prefs.rune.project_layouts.retain(|x| x.0 != file);
                        self.prefs_changed(format!("The layout kept for {file} was removed"));
                    }
                    _ => self.refuse(format!("No layout is kept for {file}")),
                }
            }
            _ => {}
        }
    }

    pub fn run_prefs(&mut self, c: PrefsCmd) {
        match c {
            PrefsCmd::Open(p) => {
                self.menu = None;
                self.palette = None;
                self.prefs.open = Some(p);
            }
            PrefsCmd::Close => {
                self.prefs.open = None;
                self.prefs.capture = None;
                self.prefs.clash = None;
                self.prefs.editing = None;
            }
            PrefsCmd::Act { cmd, args, label } => self.act(&cmd, args, &label),
            PrefsCmd::Edit(None) => self.prefs.editing = None,
            PrefsCmd::Edit(Some((key, text))) => {
                self.prefs.edit = rune::TextEdit::new(&text);
                self.prefs.edit.focused = true;
                self.prefs.editing = Some(key);
            }
            PrefsCmd::Submit => {
                let Some(key) = self.prefs.editing.take() else { return self.refuse("No setting is being typed into".into()) };
                let value = self.prefs.edit.text.trim().to_string();
                self.act("settings.set", json!({"key": key, "value": value}), &format!("Setting {key}"));
            }
            PrefsCmd::SettingsPage(p) => self.prefs.settings_page = p,
            PrefsCmd::Type(f, text) => *self.prefs.field(f) = rune::TextEdit::new(&text),
            PrefsCmd::PresetSave => {
                if let Some(n) = self.named() {
                    self.act("settings.preset_save", json!({"name": n}), "Save Settings Preset");
                }
            }
            PrefsCmd::SettingsExport => self.engine_path("settings.export", "Export Settings"),
            PrefsCmd::SettingsImport => self.engine_path("settings.import", "Import Settings"),
            PrefsCmd::Theme(t) => {
                self.prefs.rune.theme = t;
                self.theme = match t {
                    ThemeChoice::Light => Some(false),
                    ThemeChoice::Dark | ThemeChoice::HighContrast => Some(true),
                    ThemeChoice::System => None,
                };
                let name = THEMES.iter().find(|x| x.0 == t).map_or("", |x| x.2);
                self.prefs_changed(format!("Theme: {name}"));
            }
            PrefsCmd::TextSize(z) => match TEXT_SIZES.iter().find(|x| (**x - z).abs() < 1e-3) {
                Some(z) => {
                    self.prefs.rune.text_size = *z;
                    self.prefs_changed(format!("Interface size {}%", (z * 100.0).round()));
                }
                None => self.refuse(format!("{}% is not a size Rune offers ({})", (z * 100.0).round(), TEXT_SIZES.iter().map(|x| format!("{}%", (x * 100.0).round())).collect::<Vec<_>>().join(", "))),
            },
            PrefsCmd::Announce(a) if self.prefs.engine_announce.is_some() => {
                if let Some(x) = ANNOUNCE.iter().find(|x| x.0 == a) {
                    self.engine_announce(x.1, x.2);
                }
            }
            PrefsCmd::Announce(a) => {
                self.prefs.rune.announce = a;
                let name = ANNOUNCE.iter().find(|x| x.0 == a).map_or("", |x| x.2);
                self.prefs_changed(format!("Announcements: {name}"));
            }
            PrefsCmd::Capture(id) => {
                self.prefs.capture = Some(id);
                self.prefs.clash = None;
                self.prefs.said = format!("Press the new key for {} (Escape cancels)", crate::command::action(id).map_or(id, |a| a.title));
            }
            PrefsCmd::CaptureCancel => {
                self.prefs.capture = None;
                self.prefs.said = "The key was not changed".into();
            }
            PrefsCmd::Bind(id, chord) => self.bind(id, chord),
            PrefsCmd::ClashReplace => {
                if let Some(cl) = self.prefs.clash.take() {
                    if keys_engine::on(self) {
                        return self.engine_bind(cl.id, Some(cl.chord), true);
                    }
                    self.prefs.rune.keys.set(cl.other, None);
                    self.bind(cl.id, Some(cl.chord));
                }
            }
            PrefsCmd::ClashCancel => {
                self.prefs.clash = None;
                self.prefs.said = "Nothing was changed".into();
            }
            PrefsCmd::ResetKey(id) if keys_engine::on(self) => self.engine_reset_key(id),
            PrefsCmd::ResetKeys if keys_engine::on(self) => self.engine_reset_keys(),
            PrefsCmd::Tour(name) => {
                self.run_prefs(PrefsCmd::Close);
                crate::previews::run(self, crate::previews::PvCmd::Tour(name));
            }
            PrefsCmd::KeysMove => self.engine_take_own_keys(),
            PrefsCmd::ResetKey(id) => {
                self.prefs.rune.keys.reset(id);
                let clashes = self.prefs.rune.keys.clashes();
                if clashes.is_empty() {
                    self.prefs_changed(format!("{} has its default key again", crate::command::action(id).map_or(id, |a| a.title)));
                } else {
                    // Another action took the default meanwhile: the default goes to this one, the other loses it.
                    let d = crate::command::action(id).and_then(|a| a.chord);
                    if let Some(other) = d.and_then(|c| self.prefs.rune.keys.conflict(id, c)) {
                        self.prefs.rune.keys.set(other.id, None);
                    }
                    self.prefs_changed(format!("{} has its default key again; the action that had it is left without a key", crate::command::action(id).map_or(id, |a| a.title)));
                }
            }
            PrefsCmd::ResetKeys => {
                self.prefs.rune.keys = KeyMap::default();
                self.prefs_changed("Every key is back to its default".into());
            }
            PrefsCmd::KeysExport => self.keys_file(true),
            PrefsCmd::KeysImport => self.keys_file(false),
            c @ (PrefsCmd::LayoutSave | PrefsCmd::LayoutApply(_) | PrefsCmd::LayoutRemove(_) | PrefsCmd::ProjectLayoutSave | PrefsCmd::ProjectLayoutApply | PrefsCmd::ProjectLayoutClear) => self.layouts(c),
            PrefsCmd::FullScreen => {
                self.prefs.fullscreen_asked = true;
                self.status = if self.prefs.fullscreen { "Leaving full screen".into() } else { "Full screen".into() };
            }
            PrefsCmd::SayPosition => {
                let words = format!("Position {}, {}", self.live.position.get(), self.live.clock.get());
                self.status = words.clone();
                self.prefs.to_say.push((words, false));
            }
            PrefsCmd::Link(url) => {
                // The Help menu's Online Help names no page: the product's.
                let url = if url.is_empty() { HELP_URL.to_string() } else { url };
                self.status = format!("Opening {url} in the system browser");
                self.prefs.links.push(url);
            }
            PrefsCmd::Then(c) => {
                self.run_prefs(PrefsCmd::Close);
                self.run(*c);
            }
            PrefsCmd::Ask => {
                let q = self.prefs.ask.text.trim().to_string();
                if q.is_empty() {
                    return self.refuse("Type a question first".into());
                }
                self.prefs.asked = Some(q);
            }
        }
    }
}

/// Keys while the window is open: a key being captured for a binding, Escape (cancel the capture,
/// the clash question or the typing, else close). Everything else is the focused control's (Tab,
/// arrows, Space and Enter on buttons): never a project shortcut behind the window.
pub fn on_key(s: &mut App, ev: &KeyEvent, _tx: &mut Tx) -> bool {
    if let Some(id) = s.prefs.capture {
        if ev.key == Key::Escape {
            s.run(Command::Prefs(PrefsCmd::CaptureCancel));
            return true;
        }
        if matches!(ev.key, Key::Tab) {
            return false;
        }
        match keymap::chord_from_event(ev) {
            Ok(c) => {
                s.prefs.capture = None;
                s.run(Command::Prefs(PrefsCmd::Bind(id, Some(c))));
            }
            Err(e) => s.prefs.said = e,
        }
        return true;
    }
    if ev.key == Key::Escape {
        escape(s);
        return true;
    }
    crate::access::enter_presses(ev, _tx)
}

/// Escape (or the modal's own dismiss): cancel the key capture, the clash question or the typing
/// first; only then close the window.
pub fn escape(s: &mut App) {
    let c = if s.prefs.capture.is_some() {
        PrefsCmd::CaptureCancel
    } else if s.prefs.clash.is_some() {
        PrefsCmd::ClashCancel
    } else if s.prefs.editing.is_some() {
        PrefsCmd::Edit(None)
    } else {
        PrefsCmd::Close
    };
    s.run(Command::Prefs(c));
}

/// Script lines: `prefs.open PAGE`, `prefs.close`, `prefs.type FIELD TEXT`, `prefs.theme NAME`,
/// `prefs.size PERCENT`, `prefs.announce LEVEL`, `prefs.page NAME`, `prefs.bind ID CHORD`,
/// `prefs.layout_save`, `prefs.layout_apply NAME`, `prefs.ask`.
pub fn parse(id: &str, rest: &str) -> Result<PrefsCmd, String> {
    let r = rest.trim();
    let field = |f: &str| match f {
        "search" => Ok(Field::Search),
        "shortcuts" => Ok(Field::Shortcuts),
        "name" => Ok(Field::Name),
        "path" => Ok(Field::Path),
        "ask" => Ok(Field::Ask),
        _ => Err(format!("{id}: no field '{f}'")),
    };
    Ok(match id {
        "prefs.open" => PrefsCmd::Open(Page::parse(if r.is_empty() { "settings" } else { r }).ok_or(format!("{id}: no page '{r}'"))?),
        "prefs.close" => PrefsCmd::Close,
        "prefs.type" => {
            let (f, text) = r.split_once(' ').unwrap_or((r, ""));
            PrefsCmd::Type(field(f)?, text.to_string())
        }
        "prefs.theme" => PrefsCmd::Theme(THEMES.iter().find(|t| t.1 == r).map(|t| t.0).ok_or(format!("{id}: no theme '{r}'"))?),
        "prefs.size" => PrefsCmd::TextSize(r.parse::<f32>().map_err(|e| format!("{id}: {e}"))? / 100.0),
        "prefs.announce" => PrefsCmd::Announce(ANNOUNCE.iter().find(|a| a.1 == r).map(|a| a.0).ok_or(format!("{id}: no level '{r}'"))?),
        "prefs.page" => PrefsCmd::SettingsPage((!r.is_empty()).then(|| r.to_string())),
        "prefs.bind" => {
            let (a, c) = r.split_once(' ').ok_or(format!("{id}: an action id and a chord"))?;
            let act = crate::command::action(a).ok_or(format!("{id}: no action '{a}'"))?;
            PrefsCmd::Bind(act.id, if c == "none" { None } else { Some(keymap::parse_chord(c)?) })
        }
        "prefs.layout_save" => PrefsCmd::LayoutSave,
        "prefs.layout_apply" => PrefsCmd::LayoutApply(r.to_string()),
        "prefs.ask" => PrefsCmd::Ask,
        "prefs.preset_save" => PrefsCmd::PresetSave,
        _ => return Err(format!("unknown command: {id}")),
    })
}
