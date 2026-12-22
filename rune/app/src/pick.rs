//! The system file dialog (wave 2, W5), through Rune's `native-file-dialog` feature: the XDG desktop
//! portal's file chooser on Linux, the system dialogs on macOS and Windows. A typed path stays the
//! way that works everywhere (the keyboard, headless runs, tests, a desktop without a portal): the
//! dialog only fills the path field in, and a dialog that cannot open says why and leaves the field
//! to be typed. Tests never open a real dialog: a headless Rune runtime keeps the request pending
//! until the test answers it (`Runtime::resolve_file_dialog`).

use std::path::PathBuf;

use rune::{FileDialogOptions, Tx};

use crate::command::Command;
use crate::proj::*;
use crate::project_file::DialogKind;
use crate::state::*;

/// The dialog a field asks for: (kind, title, file filters).
fn spec(key: &str) -> (PickKind, String, Vec<(String, Vec<String>)>) {
    let f = |n: &str, e: &[&str]| vec![(n.to_string(), e.iter().map(|x| x.to_string()).collect())];
    let folder = |title: &str| (PickKind::Folder, title.to_string(), Vec::new());
    match key {
        "start.template" => (PickKind::Open, "Choose a project template".into(), f("Templates", &["mpt"])),
        "ex.import" => (PickKind::Open, "Import a MIDI or Hydrogen file".into(), f("MIDI and Hydrogen", &["mid", "midi", "kar", "h2song"])),
        "ex.tracks_from" | "ref.path" => (PickKind::Open, "Choose a project".into(), f("Projects", &["mmpz", "mmp"])),
        "ex.daw_in" => (PickKind::Open, "Import a DAWproject file".into(), f("DAWproject", &["dawproject"])),
        "ex.daw_out" => (PickKind::Save, "Export DAWproject".into(), f("DAWproject", &["dawproject"])),
        "ex.aaf_in" => (PickKind::Open, "Import an AAF session".into(), f("AAF", &["aaf"])),
        "ex.aaf_media" => folder("Folder for the AAF's media"),
        "ex.tempo_in" => (PickKind::Open, "Import a tempo map".into(), f("MIDI", &["mid", "midi"])),
        "ex.midi" | "ex.tempo_out" => (PickKind::Save, "Export a MIDI file".into(), f("MIDI", &["mid"])),
        "ex.xml" => (PickKind::Save, "Export MusicXML".into(), f("MusicXML", &["musicxml", "xml"])),
        "re.stems_dir" => folder("Folder for the stems"),
        "re.sections_dir" => folder("Folder for the sections"),
        "re.queue_out" => (PickKind::Save, "Render to".into(), f("Audio", &["wav", "flac", "ogg", "mp3"])),
        "sc.path" => (PickKind::Open, "Run a Lua script".into(), f("Lua", &["lua"])),
        "pt.master_dir" => folder("Folder for the mastering candidates"),
        "pt.measure" => (PickKind::Open, "Measure a rendered file".into(), f("Audio", &["wav", "flac", "ogg", "mp3"])),
        k if k.starts_with("media.to:") => (PickKind::Open, "Where is this file now?".into(), Vec::new()),
        _ => (PickKind::Open, "Choose a file".into(), Vec::new()),
    }
}

impl App {
    /// Ask for the system file dialog for field `key` (`@file`: the open File question's path).
    pub fn ask_pick(&mut self, key: &str) {
        let pick = if key == "@file" {
            let Some(d) = &self.file_dialog else { return };
            let save = matches!(d.kind, DialogKind::SaveAs { .. });
            let typed = PathBuf::from(d.path.text.trim());
            let (dir, name) = if save { (typed.parent().map(PathBuf::from), typed.file_name().map(|n| n.to_string_lossy().into_owned())) } else { (Some(typed.clone()).filter(|p| p.is_dir()).or(typed.parent().map(PathBuf::from)), None) };
            Pick { to: PickFor::FileDialog, kind: if save { PickKind::Save } else { PickKind::Open }, title: if save { "Save the project as".into() } else { "Open a project".into() }, dir, name, filters: vec![("Projects".into(), vec!["mmpz".into(), "mmp".into()])] }
        } else {
            let (kind, title, filters) = spec(key);
            let typed = PathBuf::from(self.proj.text(key).trim());
            let dir = typed.parent().map(PathBuf::from).filter(|d| d.is_dir()).or_else(|| self.engine.file_info().and_then(|i| i.file).and_then(|f| f.parent().map(PathBuf::from)));
            Pick { to: PickFor::Field(key.to_string()), kind, title, dir, name: typed.file_name().map(|n| n.to_string_lossy().into_owned()), filters }
        };
        self.proj.pick = Some(pick);
        self.status = "Opening the system file dialog (the typed path works too)".into();
    }

    /// The system file dialog answered: the path goes into the field it was asked for.
    pub fn picked(&mut self, to: PickFor, r: Result<Option<PathBuf>, String>) {
        if self.prefs.open.is_some() {
            // Answered while the Preferences window is open: applied when it closes (`deliver`).
            self.proj.held = Some((to, r));
            return;
        }
        let path = match r {
            Ok(Some(p)) => p,
            Ok(None) => {
                self.proj.auto = None;
                self.status = "No file was chosen: nothing changed".into();
                return;
            }
            Err(e) => {
                self.proj.auto = None;
                let why = format!("The system file dialog could not open ({e}): type the full path instead");
                match to {
                    PickFor::FileDialog => {
                        if let Some(d) = &mut self.file_dialog {
                            d.problem = Some(why.clone());
                            d.path.focused = true;
                        }
                    }
                    PickFor::Field(k) => {
                        let text = self.proj.text(&k).to_string();
                        self.run(Command::Proj(ProjCmd::Edit(Some((k, text)))));
                    }
                    PickFor::Tool { tool, field, .. } => self.run(Command::Tools(crate::tools_ui::TCmd::EditField(Some((tool, field))))),
                }
                self.status = why;
                return;
            }
        };
        let text = path.display().to_string();
        match to {
            PickFor::FileDialog => {
                if let Some(d) = &mut self.file_dialog {
                    d.path = rune::TextEdit::new(&text);
                    self.run(Command::DialogOk);
                }
            }
            PickFor::Tool { tool, field, then } => {
                self.run(Command::Tools(crate::tools_ui::TCmd::Set { tool, field, value: text }));
                if let Some(form) = then {
                    self.run(Command::Tools(crate::tools_ui::TCmd::Run(form)));
                }
            }
            PickFor::Field(k) => {
                self.proj.editing = None;
                self.run(Command::Proj(ProjCmd::Set(k.clone(), text)));
                if let Some((_, a)) = self.proj.auto.take_if(|(f, _)| *f == k) {
                    self.run(Command::Proj(ProjCmd::Act(a, String::new())));
                }
            }
        }
    }
}

/// Once a frame (with the frame's `Tx`): hand a requested dialog to Rune. Its answer comes back as
/// a command on a later frame.
pub fn deliver(s: &mut App, tx: &mut Tx) {
    s.proj_follow();
    // The Preferences window (W6) is modal: a system dialog and its answer wait until it closes.
    if s.prefs.open.is_some() {
        return;
    }
    if let Some((to, r)) = s.proj.held.take() {
        s.picked(to, r);
    }
    let Some(p) = s.proj.pick.take() else { return };
    let mut o = FileDialogOptions { title: p.title, directory: p.dir, file_name: p.name, ..Default::default() };
    for (n, e) in &p.filters {
        let e: Vec<&str> = e.iter().map(String::as_str).collect();
        o = o.filter(n.clone(), &e);
    }
    let to = p.to;
    let answer = move |s: &mut App, r: rune::FileDialogResult, _: &mut Tx| s.run(Command::Proj(ProjCmd::Picked(to, r.map_err(|e| e.to_string()))));
    match p.kind {
        PickKind::Open => tx.open_file(o, answer),
        PickKind::Save => tx.save_file(o, answer),
        PickKind::Folder => tx.open_folder(o, answer),
    }
}
