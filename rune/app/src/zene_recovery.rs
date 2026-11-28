//! Recovery copies (Q050-512). Serve mode keeps no autosave (`docs/ENGINE-SERVE.md`): after an
//! engine crash the edits since the last save are gone. The one engine command that writes a copy
//! of the session WITHOUT touching it is `project.handoff {dir}` (measured: no journal step, no
//! event, the project's file name and `modified` unchanged; it writes the product's own project
//! file, the media it uses under `media/`, and `HANDOFF.json`). `project.save {path}` would change
//! the file name, `project.save_version` too, and `project.save_as_template` records an undo step
//! and an event (so it would make the project look edited); none of those is used.
//!
//! While the project has unsaved changes, a copy is written at most every `interval` (default
//! 120 s, `ZENE_RUNE_RECOVERY_SECS`), never during a gesture, into `<root>/<project>-<hash>/next`
//! and swapped into `copy` once complete, so a crash mid-write leaves the previous copy whole.
//! A small `recovery.json` beside it names the original file and when it was written: that is the
//! only thing Rune adds; the copy itself is the engine's format. A copy whose media would exceed
//! 256 MiB is not kept (it would copy that much every interval) and the status says recovery is
//! off for the project. A save of the project, or Discard on close, deletes its copy. After an
//! engine restart (or at start-up) a copy newer than the project's file is offered: open it (Save
//! then asks where), keep it for later, or delete it. A copy opened that carries media is never
//! deleted by Rune (the recovered project's audio lives in it); the notice says so.

use std::path::{Path, PathBuf};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use serde_json::{Value, json};
use zene_link::{Completion, Connection};

use crate::project_file::RecoveryOffer;

const MAX_MEDIA: u64 = 256 * 1024 * 1024;

pub struct Recovery {
    root: Option<PathBuf>,
    pub interval: Duration,
    next_due: Option<Instant>,
    version_copied: Option<u64>,
    pending: Option<(u64, PathBuf, Instant, Option<PathBuf>)>,
    /// The copy on offer, and its folder.
    pub offer: Option<RecoveryOffer>,
    offer_dir: Option<PathBuf>,
    /// A folder the session was opened from (never deleted by Rune while it may hold its media).
    in_use: Option<PathBuf>,
    /// Why copies are not written for this project.
    pub off: Option<String>,
    /// The untitled project's folder name for this run.
    untitled: String,
    messages: Vec<String>,
    pub copies: u32,
    pub copy_ms: Vec<f32>,
}

impl Default for Recovery {
    fn default() -> Self {
        let secs = SystemTime::now().duration_since(UNIX_EPOCH).map_or(0, |d| d.as_secs());
        Recovery {
            root: None,
            interval: Duration::from_secs(std::env::var("ZENE_RUNE_RECOVERY_SECS").ok().and_then(|v| v.parse().ok()).unwrap_or(120)),
            next_due: None,
            version_copied: None,
            pending: None,
            offer: None,
            offer_dir: None,
            in_use: None,
            off: None,
            untitled: format!("untitled-{}-{secs}", std::process::id()),
            messages: Vec::new(),
            copies: 0,
            copy_ms: Vec::new(),
        }
    }
}

fn fnv(s: &str) -> u32 {
    s.bytes().fold(0x811c9dc5u32, |h, b| (h ^ b as u32).wrapping_mul(0x01000193))
}

fn now_secs() -> u64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map_or(0, |d| d.as_secs())
}

fn dir_bytes(d: &Path) -> u64 {
    std::fs::read_dir(d).into_iter().flatten().flatten().map(|e| match e.metadata() {
        Ok(m) if m.is_dir() => dir_bytes(&e.path()),
        Ok(m) => m.len(),
        Err(_) => 0,
    }).sum()
}

/// "at 14:02:07 UTC (3 min ago)".
pub fn when(written: u64) -> String {
    let (h, m, s) = ((written / 3600) % 24, (written / 60) % 60, written % 60);
    let ago = now_secs().saturating_sub(written);
    let ago = if ago < 120 { format!("{ago} s ago") } else { format!("{} min ago", ago / 60) };
    format!("written at {h:02}:{m:02}:{s:02} UTC ({ago})")
}

impl Recovery {
    /// Where copies go (`None`: recovery copies are off, said by `off`).
    pub fn configure(&mut self, root: Option<PathBuf>) {
        self.off = root.is_none().then(|| "no recovery folder was given (--recovery-dir or ZENE_RUNE_RECOVERY_DIR)".to_string());
        self.root = root;
    }
    pub fn idle(&self) -> bool {
        self.pending.is_none()
    }
    pub fn take_messages(&mut self) -> Vec<String> {
        std::mem::take(&mut self.messages)
    }

    fn key_dir(&self, file: Option<&Path>) -> Option<PathBuf> {
        let root = self.root.as_ref()?;
        Some(match file {
            Some(f) => {
                let stem = f.file_stem().map_or("project".into(), |s| s.to_string_lossy().chars().map(|c| if c.is_alphanumeric() || c == '-' || c == '_' { c } else { '_' }).collect::<String>());
                root.join(format!("{stem}-{:08x}", fnv(&f.display().to_string())))
            }
            None => root.join(&self.untitled),
        })
    }

    /// Once per frame: write a copy when one is due. `version` changes whenever the project does.
    pub fn tick(&mut self, conn: &Connection, file: Option<&Path>, modified: bool, version: u64, quiet: bool) {
        if self.root.is_none() || self.off.is_some() || self.pending.is_some() || !modified {
            if !modified {
                self.next_due = None;
            }
            return;
        }
        if self.version_copied == Some(version) {
            return;
        }
        let due = *self.next_due.get_or_insert_with(|| Instant::now() + self.interval);
        if Instant::now() < due || !quiet {
            return;
        }
        let Some(key) = self.key_dir(file) else { return };
        let next = key.join("next");
        let _ = std::fs::remove_dir_all(&next);
        if let Err(e) = std::fs::create_dir_all(&key) {
            self.off = Some(format!("the recovery folder {} cannot be made: {e}", key.display()));
            self.messages.push(format!("Recovery copies are off: {}", self.off.clone().unwrap_or_default()));
            return;
        }
        if let Ok(id) = conn.send("project.handoff", json!({"dir": next})) {
            self.pending = Some((id, key, Instant::now(), file.map(Path::to_path_buf)));
            self.version_copied = Some(version);
            self.next_due = Some(Instant::now() + self.interval);
        }
    }

    pub fn on_completion(&mut self, c: &Completion) -> bool {
        if self.pending.as_ref().map(|p| p.0) != Some(c.id) {
            return false;
        }
        let (_, key, sent, original) = self.pending.take().unwrap();
        let next = key.join("next");
        match &c.result {
            Ok(v) => {
                let media = dir_bytes(&next.join("media"));
                if media > MAX_MEDIA {
                    let _ = std::fs::remove_dir_all(&next);
                    self.off = Some(format!("its media ({} MiB) is too large to copy every {} s; save often", media / (1024 * 1024), self.interval.as_secs()));
                    self.messages.push(format!("Recovery copies are off for this project: {}", self.off.clone().unwrap_or_default()));
                    return true;
                }
                let copy = key.join("copy");
                if self.in_use.as_deref() != Some(key.as_path()) {
                    let _ = std::fs::remove_dir_all(&copy);
                }
                if std::fs::rename(&next, &copy).is_ok() {
                    let project = v["project"].as_str().unwrap_or("project.mmpz");
                    let media_count = v["media"].as_array().map_or(0, Vec::len);
                    let meta = json!({"original": original, "copy": copy.join(project), "written_unix": now_secs(), "media": media_count, "by": "zene-rune"});
                    let _ = std::fs::write(key.join("recovery.json"), serde_json::to_string_pretty(&meta).unwrap_or_default());
                    self.copies += 1;
                    crate::zene::keep(&mut self.copy_ms, sent.elapsed().as_secs_f32() * 1000.0);
                }
            }
            Err(e) => self.messages.push(format!("Recovery copy not written: {e}")),
        }
        true
    }

    /// The project was saved to `file`: its copy (and this run's untitled copy) are out of date.
    pub fn saved(&mut self, file: Option<&Path>) {
        for k in [self.key_dir(file), self.key_dir(None)].into_iter().flatten() {
            if self.in_use.as_deref() != Some(k.as_path()) {
                let _ = std::fs::remove_dir_all(&k);
            }
        }
        self.version_copied = None;
        self.next_due = None;
    }

    /// The user discarded the unsaved changes (close with Discard): the copy goes too.
    pub fn discarded(&mut self, file: Option<&Path>) {
        self.saved(file);
    }

    /// Look for a copy newer than `file` (or, for an untitled project, the newest untitled copy
    /// another run left), to offer it.
    pub fn scan(&mut self, file: Option<&Path>) {
        let Some(root) = self.root.clone() else { return };
        let mut best: Option<(u64, RecoveryOffer, PathBuf)> = None;
        for e in std::fs::read_dir(&root).into_iter().flatten().flatten() {
            let dir = e.path();
            if self.in_use.as_deref() == Some(dir.as_path()) || dir.file_name().is_some_and(|n| n.to_string_lossy() == self.untitled) {
                continue;
            }
            let Ok(text) = std::fs::read_to_string(dir.join("recovery.json")) else { continue };
            let Ok(meta) = serde_json::from_str::<Value>(&text) else { continue };
            let original = meta["original"].as_str().map(PathBuf::from);
            let copy = meta["copy"].as_str().map(PathBuf::from);
            let written = meta["written_unix"].as_u64().unwrap_or(0);
            let Some(copy) = copy.filter(|c| c.is_file()) else { continue };
            if original.as_deref() != file {
                continue;
            }
            // Older than the file's last save: the save already holds more.
            let saved = file.and_then(|f| std::fs::metadata(f).ok()).and_then(|m| m.modified().ok()).and_then(|t| t.duration_since(UNIX_EPOCH).ok()).map_or(0, |d| d.as_secs());
            if written < saved {
                continue;
            }
            if best.as_ref().is_none_or(|b| written > b.0) {
                best = Some((written, RecoveryOffer { copy, original, when: when(written) }, dir));
            }
        }
        if let Some((_, o, d)) = best {
            self.offer = Some(o);
            self.offer_dir = Some(d);
        }
    }

    pub fn opened_offer(&mut self) {
        self.in_use = self.offer_dir.take();
        self.offer = None;
    }

    pub fn discard_offer(&mut self) -> String {
        match self.offer_dir.take() {
            Some(d) => {
                self.offer = None;
                match std::fs::remove_dir_all(&d) {
                    Ok(()) => format!("Deleted the recovery copy {}", d.display()),
                    Err(e) => format!("The recovery copy {} could not be deleted: {e}", d.display()),
                }
            }
            None => "There is no recovery copy to delete".into(),
        }
    }

    /// A recovered session was saved as a file of its own: its copy can go, unless the project's
    /// audio is the copy's (`media` in it), which the saved project may still refer to.
    pub fn forget_copy_of(&mut self, _original: Option<&Path>) {
        let Some(d) = self.in_use.take() else { return };
        let media = std::fs::read_dir(d.join("copy").join("media")).map_or(0, |r| r.count());
        if media == 0 {
            let _ = std::fs::remove_dir_all(&d);
        } else {
            self.messages.push(format!("The recovery copy {} was kept: the saved project's audio files are the copies in its media folder", d.display()));
        }
    }
}
