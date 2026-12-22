//! Project files and the engine's history as the UI sees them (Q050-512): the types the engine
//! boundary carries, and the File commands with their questions (unsaved changes, overwrite,
//! revert). Every operation is the engine's (`project.new`, `project.open`, `project.save`),
//! queued and never waited for; the engine side is `zene_file.rs`, the history `zene_journal.rs`,
//! the dialogs are drawn by `file_ui.rs`.
//!
//! The one dirty rule (`zene_link::ProjectInfo::modified`): the engine's `modified` flag OR any
//! `project_changed` event since the last save, open or new, except `transport.seek` (journalled
//! but not saved). The engine's flag alone misses tempo, mute and clip edits (measured).

use std::path::{Path, PathBuf};

use rune::TextEdit;

use crate::command::Command;
use crate::state::App;

pub const NO_FILES: &str = "The demo has no project files: start Zene with --engine-bin to open and save real projects";

/// The project's file and state, from the engine link.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct FileInfo {
    /// `None`: never saved (a new project).
    pub file: Option<PathBuf>,
    /// The one dirty rule (module comment).
    pub modified: bool,
    /// The engine has answered at least once (false: the worst is assumed).
    pub known: bool,
    /// A file operation in flight, as the user should read it ("Saving song.mmpz").
    pub busy: Option<String>,
    /// The session was opened from a recovery copy of this file: Save asks where (Save As).
    pub recovered_from: Option<PathBuf>,
    /// Why the engine will refuse to save this session (a partial load), if it said.
    pub read_only: Option<String>,
    /// Files the project refers to that are not on disk (`project.missing_assets` after an open).
    pub missing: Vec<String>,
}

impl FileInfo {
    /// The project's name as the title shows it.
    pub fn name(&self) -> String {
        self.file.as_ref().and_then(|f| f.file_name()).map_or_else(|| "Untitled".to_string(), |n| n.to_string_lossy().into_owned())
    }
}

#[derive(Clone, Debug, PartialEq)]
pub enum FileOp {
    New,
    Open(PathBuf),
    Save,
    SaveAs(PathBuf),
    /// Reopen the project's own file, dropping unsaved changes.
    Revert,
    /// Open the recovery copy on offer.
    Recover,
    /// Delete the recovery copy on offer (the user chose to).
    DiscardRecovery,
    /// W5: a new project from a template file (`project.new {template}`).
    NewFrom(PathBuf),
    /// W5: a new document of a type (`project.new_document`: production, mastering, live).
    NewDocument(String),
    /// W5: save as the next version of the file (`project.save_version`); that becomes the file.
    SaveVersion,
    /// W5: Save As the opt-in v2 container (`project.save {format: v2}`).
    SaveV2(PathBuf),
    /// W5: switch to an alternative of the project (`project.alternative_switch`, its own save
    /// question first, so `save_current` is false).
    Switch(String),
    /// W16: put a revision back over the project's file and reopen it in one engine call
    /// (`revisions.restore {id, reload: true}`): the session becomes the revision.
    RestoreReopen(String),
    /// W16: switch to another project (`project.switch`, its own save question first, so
    /// `save_current` is false): `path`, or the most recent other one; `keep_reference` keeps the
    /// project being left open as the reference project.
    SwitchProject { path: Option<PathBuf>, keep_reference: bool },
}

#[derive(Clone, Debug, PartialEq)]
pub struct RecentItem {
    pub path: PathBuf,
    pub exists: bool,
}

/// The engine's history, for the Undo and Redo controls.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct HistoryInfo {
    pub can_undo: bool,
    pub can_redo: bool,
    /// The next step's name ("Move clips", "Rename Track (another connection)").
    pub undo_label: Option<String>,
    pub redo_label: Option<String>,
    /// Why Undo is not offered although the engine has steps (a save on top).
    pub undo_blocked: Option<String>,
    /// The engine's own counts: steps kept, the bound, steps the bound has dropped.
    pub depth: u32,
    pub redo_depth: u32,
    pub cap: u32,
    pub evicted: u32,
}

impl HistoryInfo {
    /// The history line under the Edit menu: the engine's bound, said plainly.
    pub fn summary(&self) -> String {
        let evicted = if self.evicted > 0 { format!("; {} older step{} dropped by the bound", self.evicted, if self.evicted == 1 { "" } else { "s" }) } else { String::new() };
        format!("Engine history: {} step{} to undo, {} to redo (keeps at most {}{evicted})", self.depth, if self.depth == 1 { "" } else { "s" }, self.redo_depth, self.cap)
    }
}

#[derive(Clone, Debug, PartialEq)]
pub enum UndoTarget {
    /// The UI's own step (its token): it may be several engine commands.
    Own(u64),
    /// One engine step this UI did not record (another connection's, a seek), with its name.
    Engine(String),
    /// Not offered, and why.
    Blocked(String),
    Nothing,
}

/// A recovery copy (`project.handoff` folder) from an earlier session of this project.
#[derive(Clone, Debug, PartialEq)]
pub struct RecoveryOffer {
    /// The project file inside the copy.
    pub copy: PathBuf,
    /// The file the session had when the copy was made (`None`: never saved).
    pub original: Option<PathBuf>,
    /// When it was written, as a sentence ("at 14:02 UTC, 2 min before the engine stopped").
    pub when: String,
}

/// The questions the File commands ask.
#[derive(Clone, Debug, PartialEq)]
pub enum DialogKind {
    /// Type the project to open (the recent list is beside it).
    Open,
    /// Name the file to save as; `then` runs after a successful save.
    SaveAs { then: Option<FileOp> },
    /// A file exists at `path`: replace it?
    Overwrite { path: PathBuf, then: Option<FileOp> },
    /// The project has unsaved changes and `next` would replace it.
    Unsaved { next: FileOp },
    /// Revert drops the unsaved changes.
    Revert,
    /// A recovery copy exists.
    Recovery(RecoveryOffer),
}

#[derive(Clone, Debug, PartialEq)]
pub struct FileDialog {
    pub kind: DialogKind,
    /// The path field (Open, Save As).
    pub path: TextEdit,
    /// Why the last answer did not go through, shown in the dialog.
    pub problem: Option<String>,
}

impl FileDialog {
    pub fn new(kind: DialogKind, path: &str) -> FileDialog {
        let mut t = TextEdit::new(path);
        t.focused = matches!(kind, DialogKind::Open | DialogKind::SaveAs { .. });
        FileDialog { kind, path: t, problem: None }
    }
}

/// A path the user typed, made absolute (the engine refuses relative paths) with `~` expanded.
pub fn typed_path(text: &str) -> Result<PathBuf, String> {
    let t = text.trim();
    if t.is_empty() {
        return Err("Type a file path first".into());
    }
    let p = match t.strip_prefix("~/").or_else(|| t.strip_prefix(r"~\").filter(|_| cfg!(windows))) {
        Some(rest) => crate::folders::home().ok_or("~ cannot be expanded: the environment names no home folder")?.join(rest),
        None => PathBuf::from(t),
    };
    Ok(if p.is_absolute() { p } else { std::env::current_dir().map_err(|e| e.to_string())?.join(p) })
}

/// A Save As target with the product's extension: the engine appends `.mmpz` to any other name
/// but then reports the name without it (measured), so the UI never sends one without.
pub fn with_project_extension(p: PathBuf) -> PathBuf {
    match p.extension().and_then(|e| e.to_str()) {
        Some("mmpz" | "mmp") => p,
        _ => {
            let mut s = p.into_os_string();
            s.push(".mmpz");
            PathBuf::from(s)
        }
    }
}

/// A v2 container is written only to a path ending in exactly `.mmpz` (the engine refuses others).
pub fn v2_path(p: PathBuf) -> PathBuf {
    if p.extension().and_then(|e| e.to_str()) == Some("mmpz") { p } else { p.with_extension("mmpz") }
}

/// The folder a dialog starts in: the project's own, else the current directory.
fn start_dir(info: Option<&FileInfo>) -> String {
    let d = info.and_then(|i| i.recovered_from.clone().or_else(|| i.file.clone())).and_then(|f| f.parent().map(Path::to_path_buf)).or_else(|| std::env::current_dir().ok());
    d.map(|d| format!("{}{}", d.display(), std::path::MAIN_SEPARATOR)).unwrap_or_default()
}

impl App {
    /// The File commands and the answers to their questions.
    pub fn run_file(&mut self, c: Command) {
        let info = self.engine.file_info();
        if info.is_none() && !matches!(c, Command::DialogCancel) {
            self.status = NO_FILES.into();
            return;
        }
        let info = info.unwrap_or_default();
        if info.busy.is_some() && !matches!(c, Command::DialogCancel | Command::OpenProject | Command::SaveAs | Command::SaveAsV2) {
            self.status = format!("{} - wait for it to finish", info.busy.clone().unwrap_or_default());
            return;
        }
        match c {
            Command::NewProject => self.replace_with(&info, FileOp::New),
            Command::OpenProject => self.file_dialog = Some(FileDialog::new(DialogKind::Open, &start_dir(Some(&info)))),
            Command::OpenPath(text) => match typed_path(&text) {
                Ok(p) => {
                    self.file_dialog = None;
                    self.replace_with(&info, FileOp::Open(p));
                }
                Err(e) => self.dialog_problem(e),
            },
            Command::OpenRecent(i) => match self.engine.recent().get(i) {
                Some(r) => self.run_file(Command::OpenPath(r.path.display().to_string())),
                None => self.status = "No such recent project".into(),
            },
            Command::SaveProject => match (&info.file, &info.recovered_from) {
                (Some(_), None) => self.queue(vec![FileOp::Save]),
                _ => self.ask_save_as(&info, None),
            },
            Command::SaveAs => self.ask_save_as(&info, None),
            Command::SaveAsV2 => {
                self.ask_save_as(&info, None);
                self.proj.save_v2 = true;
            }
            Command::SaveAsPath(text) => {
                let then = match self.file_dialog.as_ref().map(|d| &d.kind) {
                    Some(DialogKind::SaveAs { then }) => then.clone(),
                    _ => None,
                };
                let v2 = self.proj.save_v2;
                match typed_path(&text).map(with_project_extension).map(|p| if v2 { v2_path(p) } else { p }) {
                    // Replacing another file is a destructive write: it names the file first.
                    Ok(p) if p.exists() && Some(&p) != info.file.as_ref() => {
                        self.file_dialog = Some(FileDialog::new(DialogKind::Overwrite { path: p, then }, ""));
                    }
                    Ok(p) => {
                        self.file_dialog = None;
                        let op = if v2 { FileOp::SaveV2(p) } else { FileOp::SaveAs(p) };
                        self.queue([Some(op), then].into_iter().flatten().collect());
                    }
                    Err(e) => self.dialog_problem(e),
                }
            }
            Command::RevertToSaved => match &info.file {
                None => self.status = "Revert needs a saved file: this project has never been saved".into(),
                Some(_) if info.modified => self.file_dialog = Some(FileDialog::new(DialogKind::Revert, "")),
                Some(f) => self.status = format!("Nothing to revert: {} has no unsaved changes", f.display()),
            },
            Command::OpenRecovery => {
                self.file_dialog = None;
                self.replace_with(&info, FileOp::Recover);
            }
            Command::DiscardRecovery => {
                self.file_dialog = None;
                self.queue(vec![FileOp::DiscardRecovery]);
            }
            Command::DialogOk => self.dialog_ok(&info),
            Command::DialogDiscard => {
                if let Some(FileDialog { kind: DialogKind::Unsaved { next }, .. }) = self.file_dialog.take() {
                    self.queue(vec![next]);
                }
            }
            Command::DialogCancel => {
                if self.file_dialog.take().is_some() {
                    self.status = "Nothing was changed".into();
                }
            }
            _ => {}
        }
    }

    fn dialog_problem(&mut self, e: String) {
        match &mut self.file_dialog {
            Some(d) => d.problem = Some(e.clone()),
            None => {}
        }
        self.status = e;
    }

    /// The default answer of the open question.
    fn dialog_ok(&mut self, info: &FileInfo) {
        let Some(d) = self.file_dialog.clone() else { return };
        match d.kind {
            DialogKind::Open => self.run_file(Command::OpenPath(d.path.text.clone())),
            DialogKind::SaveAs { .. } => self.run_file(Command::SaveAsPath(d.path.text.clone())),
            DialogKind::Overwrite { path, then } => {
                self.file_dialog = None;
                let op = if self.proj.save_v2 { FileOp::SaveV2(path) } else { FileOp::SaveAs(path) };
                self.queue([Some(op), then].into_iter().flatten().collect());
            }
            DialogKind::Unsaved { next } => {
                self.file_dialog = None;
                match (&info.file, &info.recovered_from) {
                    (Some(_), None) => self.queue(vec![FileOp::Save, next]),
                    _ => self.ask_save_as(info, Some(next)),
                }
            }
            DialogKind::Revert => {
                self.file_dialog = None;
                self.queue(vec![FileOp::Revert]);
            }
            DialogKind::Recovery(_) => self.run_file(Command::OpenRecovery),
        }
    }

    fn ask_save_as(&mut self, info: &FileInfo, then: Option<FileOp>) {
        self.proj.save_v2 = false;
        let suggestion = match info.recovered_from.as_ref().or(info.file.as_ref()) {
            Some(f) => f.display().to_string(),
            None => format!("{}untitled.mmpz", start_dir(Some(info))),
        };
        self.file_dialog = Some(FileDialog::new(DialogKind::SaveAs { then }, &suggestion));
    }

    /// W5: a File operation that replaces the project (asks about unsaved changes first).
    pub fn file_replace(&mut self, op: FileOp) {
        match self.engine.file_info() {
            Some(info) if info.busy.is_none() => self.replace_with(&info, op),
            Some(info) => self.status = format!("{} - wait for it to finish", info.busy.unwrap_or_default()),
            None => self.status = NO_FILES.into(),
        }
    }

    /// W5: a File operation queued as it is.
    pub fn file_queue(&mut self, op: FileOp) {
        self.queue(vec![op]);
    }

    /// `op` replaces the project: ask first when it has unsaved changes.
    fn replace_with(&mut self, info: &FileInfo, op: FileOp) {
        if info.modified || !info.known {
            self.file_dialog = Some(FileDialog::new(DialogKind::Unsaved { next: op }, ""));
        } else {
            self.queue(vec![op]);
        }
    }

    fn queue(&mut self, ops: Vec<FileOp>) {
        for op in ops {
            if let Err(e) = self.engine.file_op(op) {
                self.status = e;
                return;
            }
        }
    }

    /// Offer a recovery copy once, when the engine side has one and nothing else is asked.
    pub fn offer_recovery(&mut self) -> bool {
        if self.file_dialog.is_some() || self.exit_prompt.is_some() {
            return false;
        }
        match self.engine.recovery_offer() {
            Some(o) if self.recovery_seen.as_ref() != Some(&o.copy) => {
                self.recovery_seen = Some(o.copy.clone());
                self.file_dialog = Some(FileDialog::new(DialogKind::Recovery(o), ""));
                true
            }
            _ => false,
        }
    }

    /// The window title's project part: name, then the state in words (never colour alone).
    pub fn file_title(&self) -> Option<String> {
        let i = self.engine.file_info()?;
        let mut t = i.name();
        if i.recovered_from.is_some() {
            t.push_str(" (recovered copy)");
        }
        if let Some(b) = &i.busy {
            t.push_str(&format!(" - {}", b.to_lowercase()));
        } else if i.modified || !i.known {
            t.push_str(" - unsaved changes");
        }
        Some(t)
    }
}
