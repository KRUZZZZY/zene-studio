//! Files and projects, complete (wave 2, W5): the dock's **Project** panel and the File menu's
//! workflows beyond New/Open/Save (Q050-512) and Render (Q050-513): the start view (new, document
//! types, templates, recent), versions (revisions, alternatives), project settings and metadata,
//! media (missing files and relink, usage and cleanup, collect), interchange (MIDI, DAWproject, AAF,
//! MusicXML, tempo maps, tracks from another project), the reference project, render extras
//! (presets, dither, resampling, loudness report, stems, sections, the render queue, range bounce)
//! and Lua scripts. Stem separation is the Audio tools' (W7, `audio_view.rs`). No drawing here (`proj_ui*.rs`), no engine I/O (`zene_proj.rs`),
//! the actions are built in `proj_run.rs`.
//!
//! **The engine is the source of truth.** Each view shows the replies of the engine's own reads, as
//! last answered, asked only while the view is on screen and again after any event or answered act.
//! An act is one engine command run on a connection of its own (the command surface's runner, W1),
//! so a long job (a stem render, a DAWproject export) never holds the commands connection; it is
//! named in the journal mirror when the catalogue says it makes an undo step (`step_rules`), and its
//! outcome (or the engine's refusal, in its own words) is shown under the view. Commands that replace
//! the session (a template, a document type, an alternative) go through the File path (`FileOp`):
//! the unsaved-changes question, the history reset and the recent list follow.

use std::path::PathBuf;

use serde_json::Value;

/// Why the Project panel is empty without an engine.
pub const NO_PROJ: &str = "Project files, versions, media and interchange are the engine's: the demo has none (start with --engine-bin)";

/// The panel's views, in the chooser's order.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ProjView {
    Start,
    Versions,
    Settings,
    Media,
    Exchange,
    Reference,
    Render,
    Script,
}

impl ProjView {
    pub const ALL: [ProjView; 8] = [ProjView::Start, ProjView::Versions, ProjView::Settings, ProjView::Media, ProjView::Exchange, ProjView::Reference, ProjView::Render, ProjView::Script];
    pub fn id(self) -> &'static str {
        match self {
            ProjView::Start => "start",
            ProjView::Versions => "versions",
            ProjView::Settings => "settings",
            ProjView::Media => "media",
            ProjView::Exchange => "exchange",
            ProjView::Reference => "reference",
            ProjView::Render => "render",
            ProjView::Script => "script",
        }
    }
    pub fn title(self) -> &'static str {
        match self {
            ProjView::Start => "Start",
            ProjView::Versions => "Versions",
            ProjView::Settings => "Settings",
            ProjView::Media => "Media",
            ProjView::Exchange => "Import / Export",
            ProjView::Reference => "Reference",
            ProjView::Render => "Render",
            ProjView::Script => "Scripts",
        }
    }
    pub fn parse(id: &str) -> Option<ProjView> {
        ProjView::ALL.into_iter().find(|v| v.id() == id)
    }
}

/// Who asked for a native file dialog, so its answer goes back there.
#[derive(Clone, Debug, PartialEq)]
pub enum PickFor {
    /// The path field of the open File question (Open, Save As).
    FileDialog,
    /// A path field of the Project panel.
    Field(String),
    /// A field of a W4/W7 tool form (`TCmd::Set`), and the form to run once it is filled.
    Tool { tool: &'static str, field: &'static str, then: Option<&'static str> },
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PickKind {
    Open,
    Save,
    Folder,
}

/// A native file dialog to show: the next `poll` hands it to Rune (`Tx::open_file` and friends).
/// The typed path stays the keyboard and headless way: the dialog only fills it in.
#[derive(Clone, Debug, PartialEq)]
pub struct Pick {
    pub to: PickFor,
    pub kind: PickKind,
    pub title: String,
    pub dir: Option<PathBuf>,
    pub name: Option<String>,
    pub filters: Vec<(String, Vec<String>)>,
}

/// A Project panel action from a button, the command layer or a script.
#[derive(Clone, Debug, PartialEq)]
pub enum ProjCmd {
    /// Show the panel (and a view).
    Show(Option<ProjView>),
    /// Start typing into field `key` (`None`: stop), its text set to `text`.
    Edit(Option<(String, String)>),
    /// The typed text of field `key` was submitted: it is kept as the field's value.
    Submit(String),
    /// Set a field's value directly (scripts, a pick).
    Set(String, String),
    /// A choice chip: `slot` set to `value`.
    Choose(String, String),
    /// A check box in a list: `value` in or out of the set `slot`.
    Toggle(String, String),
    /// Ask the system file dialog for field `key` (`@file`: the File question's path).
    Browse(String),
    /// The system file dialog answered.
    Picked(PickFor, Result<Option<PathBuf>, String>),
    /// A named action whose arguments come from the fields (`proj_run.rs`), with an item argument.
    Act(String, String),
    /// Answer the confirmation on show (yes: carry it out).
    Confirm(bool),
    /// The Save As question: version number up (`true`) or down in the typed name.
    Version(bool),
    /// A File or Window menu item (`proj_run::menu_item`).
    Menu(&'static str),
    /// The system file dialog for a tool form's field (`folder`: a folder), then run `then`.
    BrowseTool { tool: &'static str, field: &'static str, folder: bool, then: Option<&'static str> },
    /// Read the shown view again (files on disk change without the engine saying so).
    Refresh,
}

/// A question asked before an act that cannot be taken back (or replaces a file).
#[derive(Clone, Debug, PartialEq)]
pub struct Confirm {
    pub text: String,
    pub act: String,
    pub arg: String,
}

/// What the UI keeps for the Project panel: the view, typing, field values, choices and the
/// runs it started. Nothing of the project itself.
#[derive(Default)]
pub struct ProjUi {
    pub view: Option<ProjView>,
    pub editing: Option<String>,
    pub edit: rune::TextEdit,
    pub texts: Vec<(String, String)>,
    pub choices: Vec<(String, String)>,
    pub sets: Vec<(String, Vec<String>)>,
    pub confirm: Option<Confirm>,
    /// The newest run of each section: (section, run seq), for the result lines.
    pub runs: Vec<(String, u64)>,
    /// A native dialog to show at the next poll.
    pub pick: Option<Pick>,
    /// Save As writes the opt-in v2 container (`project.save` format v2).
    pub save_v2: bool,
    /// A menu item asked the system dialog for a field and then the action: (field, action).
    pub auto: Option<(String, String)>,
    /// A run that rewrites the saved file (relink, collect): when it is done the file is reopened.
    pub reopen: Option<u64>,
    /// A system dialog's answer that came while the Preferences window was open (applied after).
    pub held: Option<(PickFor, Result<Option<PathBuf>, String>)>,
}

impl ProjUi {
    pub fn view(&self) -> ProjView {
        self.view.unwrap_or(ProjView::Start)
    }
    pub fn text(&self, key: &str) -> &str {
        self.texts.iter().find(|t| t.0 == key).map_or("", |t| t.1.as_str())
    }
    pub fn set_text(&mut self, key: &str, v: &str) {
        self.texts.retain(|t| t.0 != key);
        self.texts.push((key.to_string(), v.to_string()));
    }
    pub fn choice(&self, slot: &str) -> Option<&str> {
        self.choices.iter().find(|c| c.0 == slot).map(|c| c.1.as_str())
    }
    pub fn choose(&mut self, slot: &str, value: &str) {
        self.choices.retain(|c| c.0 != slot);
        self.choices.push((slot.to_string(), value.to_string()));
    }
    pub fn set(&self, slot: &str) -> Vec<String> {
        self.sets.iter().find(|s| s.0 == slot).map(|s| s.1.clone()).unwrap_or_default()
    }
    pub fn toggle(&mut self, slot: &str, value: &str) {
        let mut v = self.set(slot);
        if let Some(i) = v.iter().position(|x| x == value) {
            v.remove(i);
        } else {
            v.push(value.to_string());
        }
        self.sets.retain(|s| s.0 != slot);
        self.sets.push((slot.to_string(), v));
    }
    pub fn clear_set(&mut self, slot: &str) {
        self.sets.retain(|s| s.0 != slot);
    }
    pub fn run_of(&self, section: &str) -> Option<u64> {
        self.runs.iter().find(|r| r.0 == section).map(|r| r.1)
    }
    pub fn ran(&mut self, section: &str, seq: u64) {
        self.runs.retain(|r| r.0 != section);
        self.runs.push((section.to_string(), seq));
    }
}

/// The engine's answers the Project panel shows.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct ProjView2 {
    pub reads: Vec<(String, Value)>,
    pub failed: Vec<(String, String)>,
    pub version: u64,
}

impl ProjView2 {
    pub fn get(&self, cmd: &str, args: &Value) -> Option<&Value> {
        let k = crate::desk::rkey(cmd, args);
        self.reads.iter().find(|r| r.0 == k).map(|r| &r.1)
    }
    pub fn failure(&self, cmd: &str, args: &Value) -> Option<&str> {
        let k = crate::desk::rkey(cmd, args);
        self.failed.iter().find(|r| r.0 == k).map(|r| r.1.as_str())
    }
}

/// The Save As question's version buttons, as the Qt versioned save dialog does them
/// (`VersionedSaveDialog::changeFileNameVersion`): a trailing `-NN` or ` NN` before the extension is
/// counted up or down (keeping its width); a name without one gets `-01` on the way up and is left
/// alone on the way down. `None`: nothing to change (no number to take down, or 0 to go below).
pub fn bump_version(path: &str, up: bool) -> Option<String> {
    let base_at = path.rfind('/').map_or(0, |i| i + 1);
    let (dir, name) = path.split_at(base_at);
    let (stem, ext) = match name.rfind('.') {
        Some(i) if i > 0 => (&name[..i], &name[i..]),
        _ => (name, ""),
    };
    let digits = stem.chars().rev().take_while(char::is_ascii_digit).count();
    let sep_at = stem.len() - digits;
    let has = digits > 0 && sep_at > 0 && matches!(stem.as_bytes()[sep_at - 1], b'-' | b' ');
    if !has {
        return up.then(|| format!("{dir}{stem}-01{ext}"));
    }
    let n: u64 = stem[sep_at..].parse().ok()?;
    let m = if up { n.checked_add(1)? } else { n.checked_sub(1)? };
    Some(format!("{dir}{}{:0w$}{ext}", &stem[..sep_at], m, w = digits))
}

/// A script line: `proj.show VIEW`, `proj.set FIELD TEXT`, `proj.choose SLOT VALUE`, `proj.toggle
/// SLOT VALUE`, `proj.act ACTION [ARG]`, `proj.menu ITEM`, `proj.yes`, `proj.no`, `proj.browse FIELD`.
pub fn parse(id: &str, rest: &str) -> Result<ProjCmd, String> {
    let rest = rest.trim();
    let (a, b) = rest.split_once(char::is_whitespace).map_or((rest, ""), |(a, b)| (a, b.trim()));
    Ok(match id {
        "proj.show" => ProjCmd::Show(if rest.is_empty() { None } else { Some(ProjView::parse(rest).ok_or(format!("proj.show: no view '{rest}'"))?) }),
        "proj.set" => ProjCmd::Set(a.to_string(), b.to_string()),
        "proj.choose" => ProjCmd::Choose(a.to_string(), b.to_string()),
        "proj.toggle" => ProjCmd::Toggle(a.to_string(), b.to_string()),
        "proj.act" => ProjCmd::Act(a.to_string(), b.to_string()),
        "proj.browse" => ProjCmd::Browse(a.to_string()),
        "proj.yes" => ProjCmd::Confirm(true),
        "proj.refresh" => ProjCmd::Refresh,
        "proj.no" => ProjCmd::Confirm(false),
        "proj.version_up" => ProjCmd::Version(true),
        "proj.version_down" => ProjCmd::Version(false),
        _ => return Err(format!("unknown command: {id}")),
    })
}

/// Plain words for a byte count.
pub fn bytes(n: i64) -> String {
    match n {
        n if n < 0 => "size unknown".into(),
        n if n < 10_000 => format!("{n} bytes"),
        n if n < 10_000_000 => format!("{} kB", n / 1000),
        n => format!("{:.1} MB", n as f64 / 1e6),
    }
}

/// The enumeration of `cmd`'s argument `arg` in the engine's catalogue (empty until it is read).
pub fn choices(cat: Option<&crate::surface_model::Catalog>, cmd: &str, arg: &str) -> Vec<String> {
    let Some(spec) = cat.and_then(|c| c.get(cmd)) else { return Vec::new() };
    let Some((_, s)) = spec.args.props.iter().find(|p| p.0 == arg) else { return Vec::new() };
    let list = if s.choices.is_empty() { s.items.as_ref().map(|i| i.choices.clone()).unwrap_or_default() } else { s.choices.clone() };
    list.iter().filter_map(|v| v.as_str().map(String::from)).collect()
}

/// The `minimum`/`maximum` of `cmd`'s argument `arg` in the catalogue.
pub fn range(cat: Option<&crate::surface_model::Catalog>, cmd: &str, arg: &str) -> (Option<f64>, Option<f64>) {
    cat.and_then(|c| c.get(cmd)).and_then(|spec| spec.args.props.iter().find(|p| p.0 == arg)).map_or((None, None), |(_, s)| (s.min, s.max))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn version_buttons_count_like_the_qt_versioned_save_dialog() {
        assert_eq!(bump_version("/a/song.mmpz", true).as_deref(), Some("/a/song-01.mmpz"));
        assert_eq!(bump_version("/a/song.mmpz", false), None, "no number: nothing to take down");
        assert_eq!(bump_version("/a/song-09.mmpz", true).as_deref(), Some("/a/song-10.mmpz"));
        assert_eq!(bump_version("/a/song 3.mmp", false).as_deref(), Some("/a/song 2.mmp"));
        assert_eq!(bump_version("/a/song-00.mmpz", false), None);
        assert_eq!(bump_version("/a/mix2.mmpz", true).as_deref(), Some("/a/mix2-01.mmpz"), "digits with no separator are part of the name");
        assert_eq!(bump_version("/a.b/song", true).as_deref(), Some("/a.b/song-01"), "a dot in a folder name is not an extension");
    }

    #[test]
    fn ui_state_keeps_typing_choices_and_sets() {
        let mut u = ProjUi::default();
        u.set_text("x", "1");
        u.set_text("x", "2");
        assert_eq!(u.text("x"), "2");
        u.toggle("tracks", "3");
        u.toggle("tracks", "4");
        u.toggle("tracks", "3");
        assert_eq!(u.set("tracks"), vec!["4".to_string()]);
        assert_eq!(ProjView::parse("media"), Some(ProjView::Media));
        assert_eq!(bytes(88244), "88 kB");
    }
}
