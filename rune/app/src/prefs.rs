//! Preferences (wave 2, W6): the state behind the Preferences window, and Rune's own settings file.
//!
//! Two kinds of setting live behind one window (`prefs_ui.rs`):
//!
//! - **The engine's** (the Settings catalogue, audio and MIDI devices, the crash reporter, safe
//!   start, update checks, help): read and written with the engine's own commands through the desk
//!   link (`zene_desk.rs`: reads asked only while their page is shown, asked again after any answered
//!   act or `project_changed` event; acts never waited for; refusals in the engine's words). Every
//!   value shown is the engine's answer. Settings the engine reads at start say so.
//! - **Rune's own**, which the engine has no command for or which belong to a window (the engine's
//!   `shortcuts.*`, `window.layout_save`, `window.fullscreen`, `app.tour` answer `requires` in serve
//!   mode, measured): the theme, the text size, the announcement level, the key map (`keymap.rs`)
//!   and saved layouts. They are kept in Rune's settings file, `settings.json` under
//!   the user's settings folder ([`crate::folders`]); `--rune-settings PATH` names another.
//!   Tests use a file in their sandbox; an `App` built without a file keeps them in memory only.

use std::path::{Path, PathBuf};

use rune::TextEdit;
use serde_json::{Value, json};

use crate::command::Chord;
use crate::keymap::KeyMap;
use crate::state::{App, Density, DockTab};

/// The pages of the Preferences window, in its sidebar's order.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Page {
    Settings,
    Audio,
    Shortcuts,
    Appearance,
    Layouts,
    Access,
    Privacy,
    Updates,
    Help,
    /// W12: each plug-in format's folders and the MIDI interface in use (`studio_ui2::folders`).
    Folders,
    /// W12: the user's own theme colours (`studio_theme::page`).
    Colours,
}

pub const PAGES: &[(Page, &str, &str)] = &[
    (Page::Settings, "settings", "Settings"),
    (Page::Audio, "audio", "Audio and MIDI"),
    (Page::Shortcuts, "shortcuts", "Keyboard Shortcuts"),
    (Page::Appearance, "appearance", "Appearance"),
    (Page::Layouts, "layouts", "Layouts and Window"),
    (Page::Access, "access", "Accessibility"),
    (Page::Privacy, "privacy", "Privacy and Diagnostics"),
    (Page::Updates, "updates", "Updates"),
    (Page::Help, "help", "Help and About"),
    (Page::Folders, "folders", "Folders, MIDI and Import"),
    (Page::Colours, "colours", "Colours"),
];

impl Page {
    pub fn id(self) -> &'static str {
        PAGES.iter().find(|p| p.0 == self).map_or("settings", |p| p.1)
    }
    pub fn title(self) -> &'static str {
        PAGES.iter().find(|p| p.0 == self).map_or("Settings", |p| p.2)
    }
    pub fn parse(s: &str) -> Option<Page> {
        PAGES.iter().find(|p| p.1 == s).map(|p| p.0)
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ThemeChoice {
    System,
    Light,
    Dark,
    HighContrast,
}

pub const THEMES: &[(ThemeChoice, &str, &str)] = &[
    (ThemeChoice::System, "system", "Follow the system"),
    (ThemeChoice::Light, "light", "Light"),
    (ThemeChoice::Dark, "dark", "Dark"),
    (ThemeChoice::HighContrast, "high_contrast", "High contrast"),
];

/// What Rune says through the screen reader's live region (the Qt app's View > Announcements).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Announce {
    All,
    Errors,
    Off,
}

pub const ANNOUNCE: &[(Announce, &str, &str)] = &[(Announce::All, "all", "All"), (Announce::Errors, "errors", "Errors only"), (Announce::Off, "off", "Off")];

/// The interface sizes offered (a page zoom of the whole window: text, controls and gaps).
pub const TEXT_SIZES: &[f32] = &[0.9, 1.0, 1.1, 1.25, 1.5];

/// How many announcements the log keeps.
pub const LOG_KEPT: usize = 50;

/// Which panels show and how: what a saved layout restores.
#[derive(Clone, Debug, PartialEq)]
pub struct Layout {
    pub browser: bool,
    pub inspector: bool,
    pub dock: bool,
    pub tab: String,
    pub density: String,
}

/// Rune's own settings, as its settings file keeps them.
#[derive(Clone, Debug, PartialEq)]
pub struct RuneSettings {
    pub theme: ThemeChoice,
    pub text_size: f32,
    pub announce: Announce,
    pub keys: KeyMap,
    pub layouts: Vec<(String, Layout)>,
    /// Layouts kept for a project file (its path).
    pub project_layouts: Vec<(String, Layout)>,
}

impl Default for RuneSettings {
    fn default() -> Self {
        RuneSettings { theme: ThemeChoice::System, text_size: 1.0, announce: Announce::All, keys: KeyMap::default(), layouts: Vec::new(), project_layouts: Vec::new() }
    }
}

pub fn layout_json(l: &Layout) -> Value {
    json!({"browser": l.browser, "inspector": l.inspector, "dock": l.dock, "tab": l.tab, "density": l.density})
}

pub fn layout_of(v: &Value) -> Option<Layout> {
    Some(Layout { browser: v["browser"].as_bool()?, inspector: v["inspector"].as_bool()?, dock: v["dock"].as_bool()?, tab: v["tab"].as_str()?.into(), density: v["density"].as_str()?.into() })
}

fn layouts_json(ls: &[(String, Layout)]) -> Value {
    Value::Object(ls.iter().map(|(n, l)| (n.clone(), layout_json(l))).collect())
}

fn layouts_of(v: &Value) -> Vec<(String, Layout)> {
    v.as_object().into_iter().flatten().filter_map(|(n, l)| layout_of(l).map(|l| (n.clone(), l))).collect()
}

impl RuneSettings {
    pub fn to_json(&self) -> Value {
        let theme = THEMES.iter().find(|t| t.0 == self.theme).map_or("system", |t| t.1);
        let announce = ANNOUNCE.iter().find(|a| a.0 == self.announce).map_or("all", |a| a.1);
        json!({"format": "zene-rune-settings", "version": 1, "theme": theme, "text_size": self.text_size, "announce": announce,
            "keys": self.keys.to_json(), "layouts": layouts_json(&self.layouts), "project_layouts": layouts_json(&self.project_layouts)})
    }

    /// Read a settings file's contents; what cannot be read keeps its default and is said.
    pub fn from_json(v: &Value) -> (RuneSettings, Vec<String>) {
        let mut s = RuneSettings::default();
        let mut notes = Vec::new();
        if let Some(t) = v["theme"].as_str() {
            match THEMES.iter().find(|x| x.1 == t) {
                Some(x) => s.theme = x.0,
                None => notes.push(format!("theme '{t}' is not one Rune has")),
            }
        }
        if let Some(z) = v["text_size"].as_f64() {
            match TEXT_SIZES.iter().find(|x| (**x as f64 - z).abs() < 1e-3) {
                Some(x) => s.text_size = *x,
                None => notes.push(format!("text size {z} is not one Rune offers")),
            }
        }
        if let Some(a) = v["announce"].as_str() {
            match ANNOUNCE.iter().find(|x| x.1 == a) {
                Some(x) => s.announce = x.0,
                None => notes.push(format!("announcement level '{a}' is not one Rune has")),
            }
        }
        if !v["keys"].is_null() {
            match KeyMap::from_json(&v["keys"]) {
                Ok(k) => s.keys = k,
                Err(e) => notes.push(format!("the key map was not taken: {}", e.join("; "))),
            }
        }
        s.layouts = layouts_of(&v["layouts"]);
        s.project_layouts = layouts_of(&v["project_layouts"]);
        (s, notes)
    }

    pub fn load(path: &Path) -> Result<(RuneSettings, Vec<String>), String> {
        match std::fs::read_to_string(path) {
            Ok(text) => serde_json::from_str::<Value>(&text).map(|v| RuneSettings::from_json(&v)).map_err(|e| format!("{}: not a settings file ({e})", path.display())),
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => Ok((RuneSettings::default(), Vec::new())),
            Err(e) => Err(format!("{}: {e}", path.display())),
        }
    }

    /// Written whole to a new file and renamed over the old one, so a crash never leaves half a file.
    pub fn save(&self, path: &Path) -> Result<(), String> {
        if let Some(d) = path.parent() {
            std::fs::create_dir_all(d).map_err(|e| format!("{}: {e}", d.display()))?;
        }
        let tmp = path.with_extension("json.tmp");
        let text = serde_json::to_string_pretty(&self.to_json()).unwrap_or_default();
        std::fs::write(&tmp, text).and_then(|_| std::fs::rename(&tmp, path)).map_err(|e| format!("{}: {e}", path.display()))
    }
}

/// The default settings file, in the user's settings folder ([`crate::folders`]).
pub fn default_file() -> Option<PathBuf> {
    crate::folders::config().map(|d| d.join("settings.json"))
}

/// Text fields of the window.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Field {
    Search,
    Shortcuts,
    Name,
    Path,
    Ask,
}

/// A rebinding that clashes with another action, waiting for Replace or Cancel.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Clash {
    pub id: &'static str,
    pub chord: Chord,
    pub other: &'static str,
}

/// The Preferences window's state and Rune's settings.
#[derive(Default)]
pub struct Prefs {
    pub rune: RuneSettings,
    /// The engine's key map as Rune's bindings (W20; `None`: this engine keeps none for a front end).
    pub engine_keys: Option<KeyMap>,
    /// Keys in the engine's map this window cannot bind: (action, keys), and the link version followed.
    pub unused_keys: Vec<(String, String)>,
    pub engine_seen: Option<u64>,
    pub engine_announce: Option<Announce>,
    /// The last change of a key sent to the engine and not answered yet (its label).
    pub key_act: Option<String>,
    /// Where Rune's settings are kept (`None`: in memory only).
    pub file: Option<PathBuf>,
    pub open: Option<Page>,
    pub search: TextEdit,
    /// The engine's settings page chosen in the Settings page (`None`: every page).
    pub settings_page: Option<String>,
    /// The engine setting whose value is being typed, and its text.
    pub editing: Option<String>,
    pub edit: TextEdit,
    pub shortcuts: TextEdit,
    pub name: TextEdit,
    pub path: TextEdit,
    pub ask: TextEdit,
    /// The question last sent to `app.ask`.
    pub asked: Option<String>,
    /// The action waiting for a key to be pressed for it.
    pub capture: Option<&'static str>,
    pub clash: Option<Clash>,
    /// Announcements made (text, spoken), newest last.
    pub log: Vec<(String, bool)>,
    /// Announcements to speak on the next frame (text, an error).
    pub to_say: Vec<(String, bool)>,
    /// A full-screen toggle asked for (the window's, carried out at the next frame).
    pub fullscreen_asked: bool,
    pub fullscreen: bool,
    /// Links asked to open. Only the binary opens them in the system browser (`open_links`); tests
    /// and headless runs record them here and nothing leaves the machine.
    pub links: Vec<String>,
    /// Every link handed on (opened by the binary; only recorded otherwise).
    pub links_opened: Vec<String>,
    pub open_links: bool,
    /// What the window last said happened (shown under its title).
    pub said: String,
}

impl Prefs {
    /// What a screen reader is told: the engine's preference while this window is attached to it, else Rune's own.
    pub fn announce(&self) -> Announce {
        self.engine_announce.unwrap_or(self.rune.announce)
    }
    /// The key map in use: the engine's while this window is attached to it (`keys_engine.rs`), else Rune's own.
    pub fn keys(&self) -> &KeyMap {
        self.engine_keys.as_ref().unwrap_or(&self.rune.keys)
    }
    /// Remember a change of Rune's own settings in its file (a failure is said, never hidden).
    pub fn persist(&mut self) -> Result<(), String> {
        match &self.file {
            Some(p) => self.rune.save(p),
            None => Ok(()),
        }
    }
    pub fn field(&mut self, f: Field) -> &mut TextEdit {
        match f {
            Field::Search => &mut self.search,
            Field::Shortcuts => &mut self.shortcuts,
            Field::Name => &mut self.name,
            Field::Path => &mut self.path,
            Field::Ask => &mut self.ask,
        }
    }
}

/// Every dock tab, for naming one in a layout.
pub fn dock_tabs() -> Vec<DockTab> {
    use crate::tools_ui::Panel;
    vec![DockTab::Mixer, DockTab::PianoRoll, DockTab::Record, DockTab::Commands, DockTab::Tasks, DockTab::History, DockTab::Workflows, DockTab::Cpu, DockTab::Routing, DockTab::Devices, DockTab::Arrange, DockTab::W4(Panel::Launcher), DockTab::W4(Panel::Steps), DockTab::W4(Panel::Harmony),
        // Integration: W5's Project tab and W7's four.
        DockTab::Project, DockTab::W4(Panel::Takes), DockTab::W4(Panel::Sample), DockTab::W4(Panel::Audio), DockTab::W4(Panel::Capture),
        // W11's Tools tab and W12's Studio tab.
        DockTab::Tools, DockTab::Studio,
        // W10's four (wave-3 integration: a saved layout names the tab it had open, whichever lane's).
        DockTab::W10(crate::w10::Tab::Manual), DockTab::W10(crate::w10::Tab::Clock), DockTab::W10(crate::w10::Tab::Tracks), DockTab::W10(crate::w10::Tab::Library),
        // W16 (wave 4): the item lists.
        DockTab::W16(crate::w16::Tab::Lists), DockTab::W16(crate::w16::Tab::Notes), DockTab::W16(crate::w16::Tab::Workspace)]
}

fn density_name(d: Density) -> &'static str {
    match d {
        Density::Compact => "compact",
        Density::Standard => "standard",
        Density::Tall => "tall",
        // W8's Fit Tracks height is worked out from the window: a layout keeps it as "fit".
        Density::Fit(_) => "fit",
    }
}

impl App {
    /// The window as it is now, as a layout.
    pub fn current_layout(&self) -> Layout {
        Layout { browser: self.show_browser, inspector: self.show_inspector, dock: self.show_dock, tab: format!("{:?}", self.dock_tab), density: density_name(self.density).into() }
    }
    /// Show the panels a layout names (a tab this build does not have keeps the current one).
    pub fn apply_layout(&mut self, l: &Layout) {
        self.show_browser = l.browser;
        self.show_inspector = l.inspector;
        self.show_dock = l.dock;
        if let Some(t) = dock_tabs().into_iter().find(|t| format!("{t:?}") == l.tab) {
            self.dock_tab = t;
        }
        self.density = match l.density.as_str() {
            "compact" => Density::Compact,
            "tall" => Density::Tall,
            _ => Density::Standard,
        };
    }
    /// The project file a per-project layout is kept for.
    pub fn layout_project(&self) -> Option<String> {
        self.engine.file_info()?.file.map(|f| f.display().to_string())
    }
    /// The theme to draw with: Rune's choice, else the system's appearance.
    pub fn theme_now(&self, system_dark: bool) -> crate::theme::Theme {
        match self.prefs.rune.theme {
            ThemeChoice::HighContrast => *crate::appearance::HIGH_CONTRAST,
            // W12: the user's own colours (theme.*) over Rune's light and dark palettes.
            _ => crate::studio_theme::apply(self, crate::theme::theme(self.theme.unwrap_or(system_dark))),
        }
    }
}

/// Speak queued announcements as the level allows, and log each. Errors are assertive.
pub fn say(s: &mut App, tx: &mut rune::Tx, text: String, error: bool) {
    let spoken = match s.prefs.announce() {
        Announce::All => true,
        Announce::Errors => error,
        Announce::Off => false,
    };
    if spoken {
        tx.announce(text.clone(), if error { rune::LiveRegion::Assertive } else { rune::LiveRegion::Polite });
    }
    s.prefs.log.push((text, spoken));
    if s.prefs.log.len() > LOG_KEPT {
        s.prefs.log.remove(0);
    }
}

/// Once a frame (`poll`): what the window's commands asked of the window (full screen, links,
/// announcements). True when something the view shows changed.
pub fn poll(s: &mut App, tx: &mut rune::Tx) -> bool {
    let mut changed = false;
    if std::mem::take(&mut s.prefs.fullscreen_asked) {
        tx.toggle_full_screen();
        s.prefs.fullscreen = !s.prefs.fullscreen;
        changed = true;
    }
    for url in std::mem::take(&mut s.prefs.links) {
        if s.prefs.open_links {
            if let Err(e) = tx.open_url(&url) {
                s.status = format!("{url} could not be opened: {e:?}");
            }
        }
        s.prefs.links_opened.push(url);
        changed = true;
    }
    for (text, error) in std::mem::take(&mut s.prefs.to_say) {
        say(s, tx, text, error);
        changed = true;
    }
    changed
}
