//! The File commands on the engine (Q050-512): `project.new`, `project.open`, `project.save`,
//! `project.recent` and `project.missing_assets`, queued and carried out one at a time on the
//! commands connection, after the frame's edits (so a Save after an edit includes it). Nothing is
//! waited for: a save holds the engine's control thread for its length (about 0.5 s on a 61-track
//! project, measured), and the UI shows "Saving" meanwhile. A failed operation changes nothing,
//! drops the operations queued after it (a Save before an Open that failed must not open), and
//! says the engine's reason; the engine words read and write failures alike ("could not be read
//! or parsed", "refused to write"), so the link adds what it can see itself (permission denied, a
//! missing folder) without guessing beyond it.

use std::collections::VecDeque;
use std::path::{Path, PathBuf};
use std::time::Instant;

use serde_json::{Value, json};
use zene_link::{Completion, Connection, LinkError};

use crate::project_file::{FileOp, RecentItem};
use crate::zene_recovery::Recovery;

struct Pending {
    id: u64,
    op: FileOp,
    path: Option<PathBuf>,
    /// The project's file when it was sent (a Save As leaves it behind).
    prev: Option<PathBuf>,
    sent: Instant,
}

#[derive(Default)]
pub struct FileLink {
    queue: VecDeque<FileOp>,
    pending: Option<Pending>,
    recent_req: Option<u64>,
    missing_req: Option<u64>,
    pub recent: Vec<RecentItem>,
    pub missing: Vec<String>,
    /// Why the engine refuses to save this session (a partial load).
    pub read_only: Option<String>,
    /// The session came from a recovery copy of this file (`None` inside: an untitled project).
    pub recovered_from: Option<Option<PathBuf>>,
    /// The project was replaced by one of these operations (the UI's own history goes).
    replaced: bool,
    messages: Vec<String>,
    /// Milliseconds from request to reply, per kind (measurements).
    pub save_ms: Vec<f32>,
    pub open_ms: Vec<f32>,
    /// Every finished operation and its outcome (tests).
    pub outcomes: Vec<(FileOp, Result<Value, String>)>,
    pub recovery: Recovery,
}

fn name(p: &Path) -> String {
    p.file_name().map_or_else(|| p.display().to_string(), |n| n.to_string_lossy().into_owned())
}

/// What the link can see itself about a file the engine could not read.
fn read_hint(p: &Path) -> Option<String> {
    match std::fs::metadata(p) {
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => None,
        Err(e) => Some(format!("Rune cannot read it either: {e}")),
        Ok(m) if m.is_dir() => Some("it is a folder, not a project file".into()),
        Ok(_) => match std::fs::File::open(p) {
            Err(e) if e.kind() == std::io::ErrorKind::PermissionDenied => Some("permission denied: the file is not readable".into()),
            Err(e) => Some(format!("Rune cannot open it either: {e}")),
            Ok(_) => None,
        },
    }
}

/// What the link can see itself about a file the engine could not write.
fn write_hint(p: &Path) -> Option<String> {
    let dir = p.parent()?;
    match std::fs::metadata(dir) {
        Err(_) => Some(format!("the folder {} does not exist", dir.display())),
        Ok(m) if !m.is_dir() => Some(format!("{} is not a folder", dir.display())),
        Ok(m) if m.permissions().readonly() => Some(format!("the folder {} is read-only", dir.display())),
        Ok(_) => {
            // Ask the file system the way the write would: create and remove a probe beside it.
            let probe = dir.join(format!(".zene-rune-write-probe-{}", std::process::id()));
            match std::fs::OpenOptions::new().write(true).create_new(true).open(&probe) {
                Err(e) if e.kind() == std::io::ErrorKind::PermissionDenied => Some(format!("permission denied: the folder {} is not writable", dir.display())),
                Err(e) => Some(format!("writing beside it fails too: {e}")),
                Ok(_) => {
                    let _ = std::fs::remove_file(&probe);
                    None
                }
            }
        }
    }
}

/// A new document's devices this build does not have (`project.new_document`'s `missing_devices`).
fn missing_devices(v: &Value) -> String {
    let m: Vec<&str> = v["missing_devices"].as_array().into_iter().flatten().filter_map(|d| d.as_str()).collect();
    if m.is_empty() { String::new() } else { format!("; this build lacks its device(s) {}, left out", m.join(", ")) }
}

fn reason(e: &LinkError) -> String {
    match e {
        LinkError::Remote { message, .. } => message.clone(),
        e => e.to_string(),
    }
}

impl FileLink {
    pub fn push(&mut self, op: FileOp) -> Result<(), String> {
        if self.queue.len() >= 8 {
            return Err("Too many file operations are waiting; wait for them to finish".into());
        }
        self.queue.push_back(op);
        Ok(())
    }

    /// A file operation is queued or in flight, as the user reads it.
    pub fn busy(&self) -> Option<String> {
        let op = self.pending.as_ref().map(|p| &p.op).or(self.queue.front())?;
        let target = self.pending.as_ref().and_then(|p| p.path.as_deref()).map(name);
        Some(match (op, target) {
            (FileOp::Save | FileOp::SaveAs(_), Some(n)) => format!("Saving {n}"),
            (FileOp::Save | FileOp::SaveAs(_), None) => "Saving".into(),
            (FileOp::Open(_) | FileOp::Revert | FileOp::Recover, Some(n)) => format!("Opening {n}"),
            (FileOp::New | FileOp::NewFrom(_) | FileOp::NewDocument(_), _) => "Starting a new project".into(),
            (FileOp::SaveVersion | FileOp::SaveV2(_), _) => "Saving".into(),
            _ => "Opening".into(),
        })
    }

    pub fn idle(&self) -> bool {
        self.pending.is_none() && self.queue.is_empty() && self.recent_req.is_none() && self.missing_req.is_none() && self.recovery.idle()
    }

    pub fn take_messages(&mut self) -> Vec<String> {
        let mut m = std::mem::take(&mut self.messages);
        m.extend(self.recovery.take_messages());
        m
    }
    pub fn take_replaced(&mut self) -> bool {
        std::mem::take(&mut self.replaced)
    }

    /// Ask the engine for its recent projects (after every Ready and every open or save).
    pub fn refresh_recent(&mut self, conn: &Connection) {
        if self.recent_req.is_none() {
            self.recent_req = conn.send("project.recent", json!({})).ok();
        }
    }

    /// Send the next queued operation if none is in flight. `file` is the project's file now.
    pub fn pump(&mut self, conn: &Connection, file: Option<&Path>) {
        if self.pending.is_some() {
            return;
        }
        let Some(op) = self.queue.pop_front() else { return };
        let (cmd, args, path) = match &op {
            FileOp::New => ("project.new", json!({}), None),
            FileOp::Open(p) => ("project.open", json!({"path": p}), Some(p.clone())),
            FileOp::Revert => match file {
                Some(f) => ("project.open", json!({"path": f}), Some(f.to_path_buf())),
                None => return self.fail(&op, "Revert needs a saved file: this project has never been saved".into()),
            },
            FileOp::Save => match file {
                Some(f) if self.recovered_from.is_none() => ("project.save", json!({}), Some(f.to_path_buf())),
                _ => return self.fail(&op, "This project has no file of its own yet: use Save As".into()),
            },
            FileOp::SaveAs(p) => ("project.save", json!({"path": p}), Some(p.clone())),
            FileOp::SaveV2(p) => ("project.save", json!({"path": p, "format": "v2"}), Some(p.clone())),
            FileOp::NewFrom(t) => ("project.new", json!({"template": t}), None),
            FileOp::NewDocument(kind) => ("project.new_document", json!({"type": kind}), None),
            FileOp::SaveVersion => match file {
                Some(f) if self.recovered_from.is_none() => ("project.save_version", json!({}), Some(f.to_path_buf())),
                _ => return self.fail(&op, "Save as New Version needs a file of its own: save the project first".into()),
            },
            FileOp::Switch(name) => ("project.alternative_switch", json!({"name": name, "save_current": false}), None),
            FileOp::SwitchProject { path, keep_reference } => {
                let mut a = json!({"save_current": false});
                if let Some(p) = path {
                    a["path"] = json!(p);
                }
                if *keep_reference {
                    a["keep_as_reference"] = json!(true);
                }
                ("project.switch", a, path.clone())
            }
            FileOp::RestoreReopen(id) => match file {
                Some(f) if self.recovered_from.is_none() => ("revisions.restore", json!({"id": id, "project": f, "reload": true}), Some(f.to_path_buf())),
                _ => return self.fail(&op, "Restore and reopen needs the project's own file: save the project first".into()),
            },
            FileOp::Recover => match self.recovery.offer.clone() {
                Some(o) => ("project.open", json!({"path": o.copy}), Some(o.copy.clone())),
                None => return self.fail(&op, "There is no recovery copy to open".into()),
            },
            FileOp::DiscardRecovery => {
                let m = self.recovery.discard_offer();
                self.messages.push(m);
                return;
            }
        };
        match conn.send(cmd, args) {
            Ok(id) => self.pending = Some(Pending { id, op, path, prev: file.map(Path::to_path_buf), sent: Instant::now() }),
            Err(e) => {
                // Not sent (a dropped connection): offered again next frame.
                self.queue.push_front(op);
                let _ = e;
            }
        }
    }

    fn fail(&mut self, op: &FileOp, why: String) {
        self.queue.clear();
        self.messages.push(why.clone());
        self.outcomes.push((op.clone(), Err(why)));
    }

    /// A reply, if it is one of ours.
    pub fn on_completion(&mut self, c: &Completion, conn: &Connection) -> bool {
        if self.recovery.on_completion(c) {
            return true;
        }
        if self.recent_req == Some(c.id) {
            self.recent_req = None;
            if let Ok(v) = &c.result {
                self.recent = v["projects"].as_array().into_iter().flatten()
                    .filter_map(|p| p["path"].as_str().map(|s| RecentItem { path: PathBuf::from(s), exists: p["exists"].as_bool().unwrap_or(true) }))
                    .collect();
            }
            return true;
        }
        if self.missing_req == Some(c.id) {
            self.missing_req = None;
            self.missing = match &c.result {
                Ok(v) => v["missing"].as_array().into_iter().flatten().filter_map(|m| m["path"].as_str().or(m["raw"].as_str()).map(String::from)).collect(),
                Err(_) => Vec::new(),
            };
            if !self.missing.is_empty() {
                let n = self.missing.len();
                let list = self.missing.iter().take(3).map(|m| m.as_str()).collect::<Vec<_>>().join(", ");
                self.messages.push(format!("{n} file{} this project uses {} missing: {list}{}. The project keeps the references; nothing was removed.", if n == 1 { "" } else { "s" }, if n == 1 { "is" } else { "are" }, if n > 3 { ", ..." } else { "" }));
            }
            return true;
        }
        if self.pending.as_ref().map(|p| p.id) != Some(c.id) {
            return false;
        }
        let p = self.pending.take().unwrap();
        let ms = p.sent.elapsed().as_secs_f32() * 1000.0;
        let target = p.path.clone().unwrap_or_default();
        // A restore answers whether it also reopened the session.
        let result = match (&p.op, &c.result) {
            (FileOp::RestoreReopen(id), Ok(v)) if v["reloaded"] != true => Err(format!("revision {id} was put back over the file, but the engine did not reopen it: {}", v["reload_note"].as_str().unwrap_or("it gave no reason"))),
            (_, Ok(v)) => Ok(v.clone()),
            (_, Err(e)) => Err(reason(e)),
        };
        match &result {
            Ok(v) => {
                match &p.op {
                    FileOp::Save | FileOp::SaveAs(_) | FileOp::SaveV2(_) | FileOp::SaveVersion => {
                        crate::zene::keep(&mut self.save_ms, ms);
                        let file = v["file"].as_str().map(PathBuf::from).unwrap_or(target.clone());
                        if let Some(prev) = v["previous_file"].as_str() {
                            self.messages.push(format!("Saved as the new version {} ({} stays as it was)", file.display(), prev));
                        }
                        let first = v["revision_kept"] == false;
                        self.messages.push(format!("Saved {} ({} bytes, {ms:.0} ms){}", file.display(), v["bytes"].as_i64().unwrap_or(0), if first { "" } else { "; the replaced version is kept as a revision" }));
                        if let Some(orig) = self.recovered_from.take() {
                            // The recovered session is now a file of its own: its copy may go.
                            self.recovery.forget_copy_of(orig.as_deref());
                        }
                        self.recovery.saved(Some(&file));
                        if p.prev.as_ref() != Some(&file) {
                            self.recovery.saved(p.prev.as_deref());
                        }
                    }
                    FileOp::New | FileOp::Open(_) | FileOp::Revert | FileOp::Recover | FileOp::NewFrom(_) | FileOp::NewDocument(_) | FileOp::Switch(_) | FileOp::RestoreReopen(_) | FileOp::SwitchProject { .. } => {
                        crate::zene::keep(&mut self.open_ms, ms);
                        self.replaced = true;
                        self.read_only = (v["partial"] == true).then(|| {
                            let skipped: Vec<&str> = v["not_loaded"].as_array().into_iter().flatten().filter_map(|s| s.as_str()).collect();
                            format!("opened without {}: the engine refuses to save it (reopen it whole to save)", skipped.join(", "))
                        });
                        let undo_open = v["checkpoint"]["taken"] == true;
                        let words = match &p.op {
                            FileOp::New => "Started a new project (no file until it is saved)".to_string(),
                            FileOp::NewFrom(t) => format!("Started a new project from the template {} (no file until it is saved)", t.display()),
                            FileOp::NewDocument(k) => format!("Started a new {k} document from its template{} (no file until it is saved)", missing_devices(v)),
                            FileOp::Switch(n) => format!("Switched to the alternative {n} ({})", v["file"].as_str().unwrap_or("")),
                            FileOp::SwitchProject { keep_reference, .. } => format!("Switched to {} ({} tracks){}", v["file"].as_str().unwrap_or(""), v["track_count"].as_i64().unwrap_or(0),
                                if *keep_reference { format!("; {} is kept open as the reference project", v["left"].as_str().unwrap_or("the project left")) } else { String::new() }),
                            FileOp::Recover => format!("Opened the recovery copy {}: Save asks where to put it", target.display()),
                            FileOp::Revert => format!("Reverted to {} as last saved", target.display()),
                            FileOp::RestoreReopen(id) => format!("Put revision {id} back over {} and reopened it; the file it replaced is kept as revision rev0", target.display()),
                            _ => format!("Opened {} ({} tracks, {ms:.0} ms)", target.display(), v["track_count"].as_i64().unwrap_or(0)),
                        };
                        let restored = matches!(p.op, FileOp::RestoreReopen(_));
                        let undo = if undo_open && restored { ". One Undo puts the file and the session back" } else if undo_open { ". The replaced unsaved session is one engine undo step (Undo Open)" } else { "" };
                        let unclaimed = v["unclaimed_count"].as_i64().unwrap_or(0);
                        let kept = if unclaimed > 0 { format!(". {unclaimed} part{} this build does not read are kept as they are and saved back", if unclaimed == 1 { "" } else { "s" }) } else { String::new() };
                        self.messages.push(format!("{words}{undo}{kept}"));
                        if let Some(r) = &self.read_only {
                            self.messages.push(format!("This session was {r}"));
                        }
                        self.recovered_from = match &p.op {
                            FileOp::Recover => Some(self.recovery.offer.as_ref().and_then(|o| o.original.clone())),
                            _ => None,
                        };
                        if matches!(p.op, FileOp::Recover) {
                            self.recovery.opened_offer();
                        }
                        self.missing.clear();
                        let opened = match &p.op {
                            FileOp::Switch(_) | FileOp::SwitchProject { .. } => v["file"].as_str().map(PathBuf::from),
                            FileOp::New | FileOp::NewFrom(_) | FileOp::NewDocument(_) => None,
                            _ => Some(target.clone()),
                        };
                        if let Some(f) = opened {
                            self.missing_req = conn.send("project.missing_assets", json!({"project": f})).ok();
                        }
                    }
                    _ => {}
                }
                self.outcomes.push((p.op.clone(), Ok(v.clone())));
                self.refresh_recent(conn);
            }
            Err(e) => {
                let mut why = e.clone();
                let hint = match &p.op {
                    FileOp::Save | FileOp::SaveAs(_) | FileOp::SaveV2(_) | FileOp::SaveVersion => write_hint(&target),
                    FileOp::Open(_) | FileOp::Revert | FileOp::Recover => read_hint(&target),
                    _ => None,
                };
                if let Some(h) = hint {
                    why = format!("{why} ({h})");
                }
                let what = match &p.op {
                    FileOp::Save | FileOp::SaveAs(_) | FileOp::SaveV2(_) | FileOp::SaveVersion => format!("Not saved: {why}. Nothing was written: the project and its file are as they were"),
                    FileOp::New | FileOp::NewFrom(_) | FileOp::NewDocument(_) => format!("No new project: {why}. The project is unchanged"),
                    FileOp::RestoreReopen(_) => format!("Restore and reopen: {why}"),
                    FileOp::SwitchProject { .. } => format!("Not switched: {why}. The project is unchanged"),
                    _ => format!("Not opened: {why}. The project is unchanged"),
                };
                self.fail(&p.op, what);
            }
        }
        true
    }
}
