//! The engine side of the Project panel's reads (wave 2, W5); what the panel shows and why is
//! `proj.rs`. Acts are not here: they run through the command surface's runner (W1), each on a
//! connection of its own.
//!
//! - **Reads** are asked for by the view on screen (`want`, once a frame, from `proj_ui::wants`): each
//!   is sent once on the commands connection, kept as last answered, and asked again only when it went
//!   stale. Nothing is read for a view that is not shown. At most [`MAX_READS`] are in flight.
//! - **Stale**: any `project_changed` or `project_replaced` event (this UI's, another connection's, an
//!   undo or redo), any answered run of the command surface and any finished file operation make
//!   every read stale; the old answer stays on screen until the new one comes. The render queue and
//!   the stem jobs are also asked again on a timer while shown ([`PERIODIC`]).
//! - **Previews** (a relink's or a cleanup's dry run, reading a DAWproject, AAF or MIDI file, listing
//!   another project's tracks, comparing revisions) are reads too: they write nothing.

use std::time::{Duration, Instant};

use serde_json::Value;
use zene_link::{Completion, Connection, LinkError};

use crate::desk::rkey;
use crate::proj::ProjView2;

pub const MAX_READS: usize = 6;
/// Monitor reads asked again while shown: (command, period).
pub const PERIODIC: &[(&str, Duration)] = &[("render.queue_list", Duration::from_millis(500)), ("stem.job_status", Duration::from_millis(500)),
    // W11: the loudness tap, a mastering run and a latency ping, while their Tools view is shown.
    ("meter.get_state", Duration::from_millis(200)), ("mastering.get_state", Duration::from_millis(500)), ("mixer.hardware_get", Duration::from_millis(500))];

#[derive(Clone, Copy, Debug, PartialEq)]
enum Fresh {
    Stale,
    InFlight { stale: bool },
    Fresh,
}

#[derive(Default)]
pub struct ProjLink {
    view: ProjView2,
    wanted: Vec<(String, Value)>,
    state: Vec<(String, Fresh, Option<Instant>)>,
    reads: Vec<(u64, String)>,
    /// Requests sent (measurement).
    pub sent: u64,
}

fn sentence(e: &LinkError) -> String {
    match e {
        LinkError::Remote { message, .. } => message.clone(),
        e => e.to_string(),
    }
}

impl ProjLink {
    pub fn on_new_connection(&mut self) {
        self.reads.clear();
        for s in &mut self.state {
            s.1 = Fresh::Stale;
        }
        self.view.version += 1;
    }

    pub fn want(&mut self, wanted: &[(String, Value)]) {
        if self.wanted.as_slice() != wanted {
            self.wanted = wanted.to_vec();
        }
    }

    /// Everything shown may have changed: ask again (the old answers stay until the new come).
    pub fn invalidate(&mut self) {
        for s in &mut self.state {
            s.1 = match s.1 {
                Fresh::InFlight { .. } => Fresh::InFlight { stale: true },
                _ => Fresh::Stale,
            };
        }
    }

    pub fn on_event(&mut self, ev: &Value) {
        if matches!(ev["event"].as_str(), Some("project_changed" | "project_replaced")) {
            self.invalidate();
        }
        // A MIDI controller on the song's tempo, pitch or volume, which the settings show.
        if ev["event"] == "parameter_moved" && ["track", "index"].iter().all(|k| ev[*k].is_null()) {
            self.invalidate();
        }
    }

    fn due(&self, key: &str, cmd: &str) -> bool {
        let Some(s) = self.state.iter().find(|s| s.0 == key) else { return true };
        match s.1 {
            Fresh::InFlight { .. } => false,
            Fresh::Stale => true,
            Fresh::Fresh => PERIODIC.iter().any(|(c, p)| *c == cmd && s.2.is_none_or(|t| t.elapsed() >= *p)),
        }
    }

    fn set(&mut self, key: &str, f: Fresh, answered: bool) {
        let at = if answered { Some(Instant::now()) } else { self.state.iter().find(|s| s.0 == key).and_then(|s| s.2) };
        self.state.retain(|s| s.0 != key);
        self.state.push((key.to_string(), f, at));
    }

    /// Once a frame: send the reads that are due.
    pub fn pump(&mut self, conn: &Connection) {
        for (cmd, args) in self.wanted.clone() {
            if self.reads.len() >= MAX_READS {
                break;
            }
            let key = rkey(&cmd, &args);
            if !self.due(&key, &cmd) {
                continue;
            }
            if let Ok(id) = conn.send(&cmd, args) {
                self.sent += 1;
                self.reads.push((id, key.clone()));
                self.set(&key, Fresh::InFlight { stale: false }, false);
            }
        }
    }

    /// A reply that is this module's; false otherwise.
    pub fn on_completion(&mut self, c: &Completion) -> bool {
        let Some(i) = self.reads.iter().position(|r| r.0 == c.id) else { return false };
        let (_, key) = self.reads.remove(i);
        let was_stale = matches!(self.state.iter().find(|s| s.0 == key).map(|s| s.1), Some(Fresh::InFlight { stale: true }));
        self.set(&key, if was_stale { Fresh::Stale } else { Fresh::Fresh }, true);
        self.view.reads.retain(|r| r.0 != key);
        self.view.failed.retain(|r| r.0 != key);
        match &c.result {
            Ok(v) => self.view.reads.push((key, v.clone())),
            Err(e) => self.view.failed.push((key, sentence(e))),
        }
        // Answers of reads no longer wanted are kept for a while, but not without bound.
        if self.view.reads.len() > 64 {
            self.view.reads.remove(0);
        }
        self.view.version += 1;
        true
    }

    pub fn view(&self) -> &ProjView2 {
        &self.view
    }

    /// A shown read not answered since it went stale (a monitor read's timed repeat of a value already
    /// shown is not waited for: it repeats while its view is open).
    pub fn busy(&self) -> bool {
        let first = |k: &str| !self.view.reads.iter().any(|r| r.0 == k) && !self.view.failed.iter().any(|r| r.0 == k);
        self.wanted.iter().any(|(c, a)| {
            let k = rkey(c, a);
            match self.state.iter().find(|s| s.0 == k).map(|s| s.1) {
                None | Some(Fresh::Stale) | Some(Fresh::InFlight { stale: true }) => true,
                Some(Fresh::InFlight { stale: false }) => first(&k) || !PERIODIC.iter().any(|(p, _)| p == c),
                Some(Fresh::Fresh) => false,
            }
        })
    }
}
