//! The engine's audition behind the piano roll's preview (Q050-510): `transport.audition_start
//! {position, track}` plays from a position with every other track silenced, `transport.audition_stop`
//! puts the mutes, the transport and the play position back (not a project edit, nothing journalled).
//! The engine has no single-note preview command; this is the nearest it offers. Sent without
//! waiting; the state shown is the engine's answer (`auditioning`). Nothing here is ever called
//! audible: the engine plays on its own audio device, which in every test is the silent Dummy device.

use serde_json::json;
use zene_link::{Completion, Connection};

#[derive(Default)]
pub struct Audition {
    /// The engine's answer: an audition runs.
    pub on: bool,
    pending: Option<u64>,
}

impl Audition {
    /// Start (`Some((track, engine tick))`) or stop (`None`).
    pub fn send(&mut self, conn: &Connection, at: Option<(String, i64)>) -> Result<(), String> {
        let r = match at {
            Some((track, pos)) => conn.send("transport.audition_start", json!({"position": pos, "track": track})),
            None => conn.send("transport.audition_stop", json!({})),
        };
        self.pending = Some(r.map_err(|e| format!("not sent: {e}"))?);
        Ok(())
    }

    /// Its reply, if `c` is one: the engine's state is taken; a refusal is said.
    pub fn on_completion(&mut self, c: &Completion) -> Option<String> {
        if self.pending != Some(c.id) {
            return None;
        }
        self.pending = None;
        Some(match &c.result {
            Ok(v) => {
                self.on = v["auditioning"].as_bool().unwrap_or(false);
                if self.on { "The engine is auditioning the clip's track from the note (on its audio device; nothing is heard on a silent device)".into() } else { "Audition stopped: the engine put the transport back".into() }
            }
            Err(e) => format!("The engine refused the audition: {e}"),
        })
    }
}
