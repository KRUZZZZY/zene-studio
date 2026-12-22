//! Carrying out the Project panel's actions (wave 2, W5): each named action reads the fields it needs,
//! checks them (refused with the reason, nothing sent, never clamped), and becomes one engine command
//! run through the command surface's runner (its own connection; journalled when the catalogue and
//! `step_rules` say it makes a step), a File operation (the unsaved-changes question first), or a
//! question asked first (`Confirm`) when it cannot be taken back.

use std::path::{Path, PathBuf};

use serde_json::{Value, json};

use crate::command::Command;
use crate::project_file::{FileOp, typed_path};
use crate::proj::*;
use crate::state::*;
use crate::surface::{Purpose, SurfaceAsk};

/// What an action becomes.
pub enum Plan {
    /// One engine command: (command, arguments, label for the status and the history).
    Run(&'static str, Value, String),
    /// A File operation that replaces the session (asks about unsaved changes first).
    Replace(FileOp),
    /// A File operation queued as it is (Save as New Version).
    Queue(FileOp),
    /// Ask first; carried out as `act arg` on yes.
    Ask(String),
    /// A UI command of another area.
    Ui(Command),
    /// Only UI state changed (a choice, a preview asked for).
    Nothing,
}

pub(crate) fn need(v: &str, what: &str) -> Result<String, String> {
    let t = v.trim();
    if t.is_empty() { Err(format!("Type {what} first: nothing was sent")) } else { Ok(t.to_string()) }
}

pub(crate) fn path_of(v: &str, what: &str) -> Result<PathBuf, String> {
    need(v, what)?;
    typed_path(v)
}

/// A whole number typed into `what`, inside the engine's documented range (refused outside it).
pub fn int_in(text: &str, what: &str, lo: Option<f64>, hi: Option<f64>) -> Result<i64, String> {
    let v: f64 = text.trim().parse().map_err(|_| format!("{text:?} is not a number for {what}: nothing was sent"))?;
    if v.fract() != 0.0 {
        return Err(format!("{what} takes a whole number, not {text}: nothing was sent"));
    }
    if lo.is_some_and(|l| v < l) || hi.is_some_and(|h| v > h) {
        let r = match (lo, hi) {
            (Some(l), Some(h)) => format!("{l} to {h}"),
            (Some(l), None) => format!("at least {l}"),
            (None, Some(h)) => format!("at most {h}"),
            _ => String::new(),
        };
        return Err(format!("{text} is outside {what}'s range ({r}): nothing was sent"));
    }
    Ok(v as i64)
}

impl App {
    fn proj_file(&self) -> Option<PathBuf> {
        self.engine.file_info().and_then(|i| i.file)
    }

    /// The saved file an act on the FILE needs; refused while the session has unsaved changes, since
    /// the act changes the file and the session is then reopened from it.
    fn saved_file(&self, what: &str) -> Result<PathBuf, String> {
        let info = self.engine.file_info().unwrap_or_default();
        let f = info.file.ok_or(format!("{what} works on the project's saved file: save the project first"))?;
        if info.modified {
            return Err(format!("{what} rewrites the saved file and the project is then reopened from it: save (or revert) the unsaved changes first"));
        }
        Ok(f)
    }

    fn selected_midi_clip(&self) -> Result<String, String> {
        match self.sel.clips() {
            [id] if self.project.clip(*id).is_some_and(|c| c.is_midi()) => Ok(format!("clip-{id}")),
            _ => Err("Select one MIDI clip in the arrangement first".into()),
        }
    }

    fn target_track(&self) -> Result<String, String> {
        self.focus_track().map(|t| format!("trk-{t}")).ok_or("Select the track to copy onto first".into())
    }

    /// A destination that exists is replaced only after a question (answered yes: `@replace` holds it).
    pub(crate) fn fresh_or_ask(&self, p: &Path) -> Option<String> {
        let ok = self.proj.text("@replace") == p.display().to_string();
        (p.exists() && !ok).then(|| format!("{} exists: replace it?", p.display()))
    }

    /// The plan for action `act` with item argument `arg`.
    pub fn proj_plan(&mut self, act: &str, arg: &str) -> Result<Plan, String> {
        let u = &self.proj;
        let t = |k: &str| u.text(k).to_string();
        let file = || self.proj_file().ok_or("Save the project first: it has no file yet".to_string());
        Ok(match act {
            // Start
            "start.new" => Plan::Ui(Command::NewProject),
            "start.open" => Plan::Ui(Command::OpenProject),
            "start.recent" => Plan::Ui(Command::OpenRecent(arg.parse().map_err(|_| "no such recent project")?)),
            "start.doc" => Plan::Replace(FileOp::NewDocument(arg.to_string())),
            "start.template" => {
                let p = if arg.is_empty() { path_of(&t("start.template"), "the template file (.mpt)")? } else { PathBuf::from(arg) };
                Plan::Replace(FileOp::NewFrom(p))
            }
            "start.palette" => Plan::Ui(Command::OpenPalette),
            "start.default_template" => Plan::Ask("Save this project as the default template every new project starts from? An existing default template is replaced (Undo puts it back).".into()),
            // Versions
            "ver.save_version" => {
                file()?;
                Plan::Queue(FileOp::SaveVersion)
            }
            "ver.compare" => {
                self.proj.choose("ver.compare", arg);
                Plan::Nothing
            }
            "ver.restore" => Plan::Ask(format!("Put revision {arg} back over {}? The file as it is now is kept as a revision first, and Undo puts it back. The open session is not changed until you reopen the file.", file()?.display())),
            "ver.restore_reopen" => {
                let f = file()?;
                let lost = if self.engine.file_info().is_none_or(|i| i.modified || !i.known) { " This project has unsaved changes: the reopened session does not have them, and that Undo brings them back." } else { "" };
                Plan::Ask(format!("Put revision {arg} back over {} and reopen it? The file as it is now is kept as a revision first (rev0). One Undo puts the file and the session back.{lost}", f.display()))
            }
            "ver.reopen" => Plan::Replace(FileOp::Open(file()?)),
            "ver.alt_save" => {
                Plan::Run("project.alternative_save", json!({"name": need(&t("ver.alt"), "a name for the alternative")?}), "Save Alternative".into())
            }
            "ver.alt_switch" => Plan::Replace(FileOp::Switch(arg.to_string())),
            "ver.alt_remove" => {
                Plan::Run("project.alternative_remove", json!({"name": arg}), "Remove Alternative".into())
            }
            // Settings and metadata: a typed field is applied when submitted (`apply_field`).
            a if a.starts_with("set.choose.") => {
                let (k, v) = (&a["set.choose.".len()..], arg);
                if k == "undo_history" {
                    return Ok(Plan::Run("project.set_undo_history", json!({"setting": v}), "Save Undo History".into()));
                }
                Plan::Run("project.settings", json!({k: v}), "Project Settings".into())
            }
            // Media
            "media.preview" => {
                self.proj.choose("media.preview", arg);
                Plan::Nothing
            }
            "media.relink" => {
                let f = self.saved_file("Relink")?;
                let (from, to) = (arg.to_string(), path_of(&t(&format!("media.to:{arg}")), "the file's new place")?);
                if !to.exists() {
                    return Err(format!("{} does not exist: nothing was sent", to.display()));
                }
                Plan::Run("project.relink", json!({"project": f, "from": from, "to": to}), "Relink Media".into())
            }
            "media.check" => {
                self.proj.toggle("media.clean", arg);
                Plan::Nothing
            }
            "media.cleanup" => {
                let paths = self.proj.set("media.clean");
                if paths.is_empty() {
                    return Err("Tick the unused files to remove first".into());
                }
                Plan::Ask(format!("Delete {} file(s) from the project's media folder for good? This cannot be undone: {}", paths.len(), paths.join(", ")))
            }
            "media.collect" => {
                Plan::Run("project.collect_media", json!({"project": self.saved_file("Collect Media")?}), "Collect Media".into())
            }
            // Interchange
            "ex.import" => {
                let p = path_of(&t("ex.import"), "the MIDI or Hydrogen file")?;
                Plan::Ask(format!("Import {}? Its tracks are added beside the existing ones. The engine cannot undo an import (its filters write with the journal paused): save first if you may want to go back.", p.display()))
            }
            "ex.tracks_check" => {
                self.proj.toggle("ex.tracks", arg);
                Plan::Nothing
            }
            "ex.tracks_copy" => {
                let p = path_of(&t("ex.tracks_from"), "the other project")?;
                let picked: Vec<i64> = self.proj.set("ex.tracks").iter().filter_map(|s| s.parse().ok()).collect();
                if picked.is_empty() {
                    return Err("Tick the tracks to import first".into());
                }
                Plan::Run("project.import_tracks", json!({"path": p, "tracks": picked}), "Import Tracks".into())
            }
            "ex.midi" => {
                self.export_plan("ex.midi", "project.export_midi", "the MIDI file to write", "Export MIDI", false)?
            }
            "ex.daw_export" => {
                self.export_plan("ex.daw_out", "dawproject.export", "the .dawproject file to write", "Export DAWproject", true)?
            }
            "ex.tempo_export" => {
                self.export_plan("ex.tempo_out", "interchange.smf_export", "the tempo-map MIDI file to write", "Export Tempo Map", true)?
            }
            "ex.xml" => {
                let clip = self.selected_midi_clip()?;
                let p = path_of(&t("ex.xml"), "the MusicXML file to write")?;
                if let Some(q) = self.fresh_or_ask(&p) {
                    return Ok(Plan::Ask(q));
                }
                Plan::Run("clip.export_musicxml", json!({"clip": clip, "path": p}), "Export MusicXML".into())
            }
            "ex.daw_import" => {
                Plan::Run("dawproject.import", json!({"path": path_of(&t("ex.daw_in"), "the .dawproject file")?}), "Import DAWproject".into())
            }
            "ex.tempo_import" => {
                Plan::Run("interchange.smf_import", json!({"path": path_of(&t("ex.tempo_in"), "the MIDI file")?}), "Import Tempo Map".into())
            }
            "ex.aaf_import" => {
                let mut a = json!({"path": path_of(&t("ex.aaf_in"), "the AAF file")?});
                if !t("ex.aaf_media").trim().is_empty() {
                    a["media_dir"] = json!(typed_path(&t("ex.aaf_media"))?);
                }
                Plan::Run("interchange.aaf_import", a, "Import AAF".into())
            }
            // Reference
            "ref.open" => {
                Plan::Run("reference.open", json!({"path": path_of(&t("ref.path"), "the project to open as the reference")?}), "Open Reference".into())
            }
            "ref.close" => {
                Plan::Run("reference.close", json!({}), "Close Reference".into())
            }
            "ref.copy_track" => {
                Plan::Run("reference.copy_tracks", json!({"tracks": [arg.parse::<i64>().map_err(|_| "no such track")?]}), "Copy Reference Track".into())
            }
            "ref.copy_clips" => {
                Plan::Run("reference.copy_clips", json!({"track": arg.parse::<i64>().map_err(|_| "no such track")?, "to": self.target_track()?}), "Copy Reference Clips".into())
            }
            "ref.copy_devices" => {
                Plan::Run("reference.copy_devices", json!({"track": arg.parse::<i64>().map_err(|_| "no such track")?, "to": self.target_track()?}), "Copy Reference Devices".into())
            }
            _ => return self.proj_plan_render(act, arg),
        })
    }

    fn export_plan(&mut self, field: &str, cmd: &'static str, what: &str, label: &str, overwrite: bool) -> Result<Plan, String> {
        let p = path_of(self.proj.text(field), what)?;
        if let Some(q) = self.fresh_or_ask(&p) {
            return Ok(Plan::Ask(q));
        }
        let mut a = json!({"path": p});
        if overwrite && p.exists() {
            a["overwrite"] = json!(true);
        }
        Ok(Plan::Run(cmd, a, label.into()))
    }

    /// The confirmed form of an asked action.
    fn proj_confirmed(&mut self, act: &str, arg: &str) -> Result<Plan, String> {
        let t = |k: &str| self.proj.text(k).to_string();
        Ok(match act {
            "start.default_template" => {
                Plan::Run("project.save_as_template", json!({}), "Save as Default Template".into())
            }
            "ver.restore_reopen" => Plan::Queue(FileOp::RestoreReopen(arg.to_string())),
            "ver.restore" => {
                Plan::Run("revisions.restore", json!({"id": arg}), "Restore Revision".into())
            }
            "media.cleanup" => {
                Plan::Run("project.media_cleanup", json!({"project": self.saved_file("Cleanup")?, "paths": self.proj.set("media.clean"), "confirm": true}), "Remove Unused Media".into())
            }
            "ex.import" => {
                Plan::Run("project.import", json!({"path": path_of(&t("ex.import"), "the file")?}), "Import".into())
            }
            _ => {
                // A destination that exists: replace it, then carry the action out as asked.
                let field = match act {
                    "ex.midi" => "ex.midi",
                    "ex.daw_export" => "ex.daw_out",
                    "ex.tempo_export" => "ex.tempo_out",
                    "ex.xml" => "ex.xml",
                    "re.queue" => "re.queue_out",
                    _ => return Err(format!("no Project question {act}")),
                };
                self.proj.set_text("@replace", &typed_path(&t(field))?.display().to_string());
                let p = self.proj_plan(act, arg);
                self.proj.set_text("@replace", "");
                p?
            }
        })
    }

    /// Carry out a plan; `section` names where its outcome is shown.
    fn proj_do(&mut self, act: &str, arg: &str, plan: Plan) {
        let section = act.split('.').next().unwrap_or("").to_string();
        match plan {
            Plan::Run(cmd, args, label) => match self.engine.surface_ask(SurfaceAsk::Run { cmd: cmd.into(), args, purpose: Purpose::Action(label.clone()) }) {
                Ok(seq) => {
                    self.proj.ran(&section, seq);
                    if matches!(cmd, "project.relink" | "project.collect_media") {
                        self.proj.reopen = Some(seq);
                    }
                    self.status = format!("{label}: sent to the engine (nothing waits for it)");
                }
                Err(e) => self.status = e,
            },
            Plan::Replace(op) => self.file_replace(op),
            Plan::Queue(op) => self.file_queue(op),
            Plan::Ask(text) => self.proj.confirm = Some(Confirm { text, act: act.to_string(), arg: arg.to_string() }),
            Plan::Ui(c) => self.run(c),
            Plan::Nothing => {}
        }
    }

    pub fn run_proj(&mut self, c: ProjCmd) {
        if self.engine.surface().is_none() && !matches!(c, ProjCmd::Show(_) | ProjCmd::Edit(_) | ProjCmd::Picked(..) | ProjCmd::BrowseTool { .. }) {
            self.status = NO_PROJ.into();
            return;
        }
        match c {
            ProjCmd::Show(v) => {
                self.show_dock = true;
                self.dock_tab = DockTab::Project;
                if v.is_some() {
                    self.proj.view = v;
                }
            }
            ProjCmd::Edit(None) => self.proj.editing = None,
            ProjCmd::Edit(Some((key, text))) => {
                self.proj.edit = rune::TextEdit::new(&text);
                self.proj.edit.focused = true;
                self.proj.editing = Some(key);
            }
            ProjCmd::Submit(key) => {
                if self.proj.editing.as_deref() != Some(key.as_str()) {
                    return;
                }
                self.proj.editing = None;
                let text = self.proj.edit.text.clone();
                self.proj_set(&key, &text);
            }
            ProjCmd::Set(key, text) => self.proj_set(&key, &text),
            ProjCmd::Choose(slot, value) => self.proj.choose(&slot, &value),
            ProjCmd::Toggle(slot, value) => self.proj.toggle(&slot, &value),
            ProjCmd::Browse(key) => self.ask_pick(&key),
            ProjCmd::BrowseTool { tool, field, folder, then } => {
                let kind = if folder { PickKind::Folder } else { PickKind::Open };
                let title = if folder { "Choose a folder".to_string() } else { "Choose a file".to_string() };
                let filters = if folder { Vec::new() } else { vec![("Audio".to_string(), ["wav", "flac", "ogg", "mp3", "aiff"].map(String::from).to_vec())] };
                self.proj.pick = Some(Pick { to: PickFor::Tool { tool, field, then }, kind, title, dir: None, name: None, filters });
                self.status = "Opening the system file dialog (the typed field works too)".into();
            }
            ProjCmd::Picked(to, r) => self.picked(to, r),
            ProjCmd::Menu(item) => self.menu_item(item),
            ProjCmd::Refresh => {
                self.engine.proj_refresh();
                self.status = "Reading the project's files again".into();
            }
            ProjCmd::Act(act, arg) => match self.proj_plan(&act, &arg) {
                Ok(p) => self.proj_do(&act, &arg, p),
                Err(e) => self.status = e,
            },
            ProjCmd::Confirm(yes) => {
                let Some(q) = self.proj.confirm.take() else { return };
                if !yes {
                    self.status = "Nothing was changed".into();
                    return;
                }
                match self.proj_confirmed(&q.act, &q.arg) {
                    Ok(p) => self.proj_do(&q.act, &q.arg, p),
                    Err(e) => self.status = e,
                }
            }
            ProjCmd::Version(up) => {
                if let Some(d) = &mut self.file_dialog {
                    match bump_version(&d.path.text, up) {
                        Some(p) => d.path = rune::TextEdit::new(&p),
                        None => self.status = "There is no version number to take down in that name".into(),
                    }
                }
            }
        }
    }

    /// Once a frame: a run that rewrote the saved file finished, so the session is reopened from it
    /// (the act needed no unsaved changes; an open over any made since keeps them as Undo Open).
    pub fn proj_follow(&mut self) {
        // The panel's enumerations and ranges come from the one catalogue read a connection makes.
        let shown = self.show_dock && matches!(self.dock_tab, DockTab::Project | DockTab::Tools);
        if shown && self.engine.surface().is_some_and(|v| matches!(v.catalog, crate::surface::CatalogState::NotAsked)) {
            let _ = self.engine.surface_ask(SurfaceAsk::Catalog);
        }
        let Some(seq) = self.proj.reopen else { return };
        let state = self.engine.surface().and_then(|v| v.runs.iter().find(|r| r.seq == seq)).map(|r| r.state.clone());
        match state {
            Some(crate::surface::RunState::Done(_)) => {
                self.proj.reopen = None;
                if let Some(f) = self.proj_file() {
                    self.file_queue(FileOp::Open(f.clone()));
                    self.status = format!("Reopening {} to use the rewritten references", f.display());
                }
            }
            Some(crate::surface::RunState::Failed { .. }) | None => self.proj.reopen = None,
            _ => {}
        }
    }

    /// A File or Window menu item: show its view; the ones that start with a file ask the system
    /// dialog for it first and then carry the action out (the typed field stays the way without one).
    fn menu_item(&mut self, item: &str) {
        if item == "menu.dialog_browse" {
            return self.ask_pick("@file");
        }
        let now = match item {
            "menu.save_version" => Some("ver.save_version"),
            "menu.default_template" => Some("start.default_template"),
            _ => None,
        };
        if let Some(a) = now {
            if a == "start.default_template" {
                self.run_proj(ProjCmd::Show(Some(ProjView::Start)));
            }
            return self.run_proj(ProjCmd::Act(a.to_string(), String::new()));
        }
        let (view, pick): (ProjView, Option<(&str, &str)>) = match item {
            "menu.start" => (ProjView::Start, None),
            "menu.template" => (ProjView::Start, Some(("start.template", "start.template"))),
            "menu.import" => (ProjView::Exchange, Some(("ex.import", "ex.import"))),
            "menu.exchange" => (ProjView::Exchange, None),
            "menu.export_midi" => (ProjView::Exchange, Some(("ex.midi", "ex.midi"))),
            "menu.stems" => (ProjView::Render, Some(("re.stems_dir", "re.stems"))),
            "menu.render" => (ProjView::Render, None),
            "menu.script" => (ProjView::Script, Some(("sc.path", "sc.run_file"))),
            "menu.settings" => (ProjView::Settings, None),
            "menu.versions" => (ProjView::Versions, None),
            "menu.media" => (ProjView::Media, None),
            "menu.reference" => (ProjView::Reference, None),
            m => {
                self.status = format!("no Project menu item {m}");
                return;
            }
        };
        self.run_proj(ProjCmd::Show(Some(view)));
        if let Some((field, then)) = pick {
            self.proj.auto = Some((field.to_string(), then.to_string()));
            self.ask_pick(field);
        }
    }

    /// A field's value was typed (or picked): kept; settings and metadata fields apply at once.
    fn proj_set(&mut self, key: &str, text: &str) {
        self.proj.set_text(key, text);
        if key.starts_with("set.") || key.starts_with("meta.") {
            match self.field_apply(key, text) {
                Ok(p) => self.proj_do(key, "", p),
                Err(e) => self.status = e,
            }
        }
    }

    fn field_apply(&self, key: &str, text: &str) -> Result<Plan, String> {
        let cat = self.engine.surface().and_then(|v| v.catalog());
        if let Some(f) = key.strip_prefix("meta.") {
            return Ok(Plan::Run("project.metadata", json!({f: text.trim()}), "Project Metadata".into()));
        }
        let f = key.trim_start_matches("set.");
        let (lo, hi) = range(cat, "project.settings", f);
        let what = f.replace('_', " ");
        Ok(Plan::Run("project.settings", json!({f: int_in(text, &what, lo, hi)?}), "Project Settings".into()))
    }
}

#[cfg(test)]
mod tests {
    use super::int_in;

    #[test]
    fn typed_numbers_are_refused_outside_the_range_never_clamped() {
        assert_eq!(int_in("90", "master volume", Some(0.0), Some(200.0)), Ok(90));
        assert!(int_in("250", "master volume", Some(0.0), Some(200.0)).unwrap_err().contains("outside"));
        assert!(int_in("1.5", "tempo", None, None).unwrap_err().contains("whole"));
        assert!(int_in("fast", "tempo", None, None).is_err());
    }
}
