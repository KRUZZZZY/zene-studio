//! The playback evidence helper (Q050-508): ask the engine for an OFFLINE render of a range
//! (`render.render`) and measure the WAV it writes ([`crate::wav`]).
//!
//! It opens a connection of its own for the render: the engine answers `render.render` only when
//! the render child ends and sends that connection nothing else first, so sharing the UI's
//! connection would stall its telemetry for the whole render. Other connections are answered
//! while it runs (docs/RENDER-CHILD-WAIT.md in the engine tree).
//!
//! What it proves and what it does not: the engine's offline render of the project contains sound
//! (or silence) in the range. It is not an audible session and is never described as one.

use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use serde_json::{Value, json};

use crate::conn::{ConnOptions, Connection};
use crate::transport::default_transport;
use crate::wav::{WavStats, analyze};

#[derive(Clone, Debug)]
pub struct RenderCheck {
    pub out: PathBuf,
    /// The engine's reply (`frames`, `sample_rate`, `range`, `sha256`, ...).
    pub reply: Value,
    pub stats: WavStats,
    pub took: Duration,
}

impl RenderCheck {
    pub fn to_json(&self) -> Value {
        json!({"kind": "offline render (render.render), not an audible session", "out": self.out.display().to_string(), "took_ms": self.took.as_secs_f64() * 1000.0, "reply": self.reply, "wav": self.stats.to_json()})
    }
}

/// Render `[start, end)` engine ticks (or the whole project) of the engine at `socket` to `out`,
/// on a connection of its own, and measure the file. Blocks up to `timeout`: tests and the
/// developer flag only, never a UI frame.
pub fn render_check(socket: &Path, out: &Path, range: Option<(i64, i64)>, timeout: Duration) -> Result<RenderCheck, String> {
    let transport = default_transport();
    let conn = Connection::open(&*transport, socket, ConnOptions::default()).map_err(|e| format!("render check: cannot connect to {}: {e}", socket.display()))?;
    let mut args = json!({"out": out.display().to_string()});
    if let Some((s, e)) = range {
        args["start_ticks"] = json!(s);
        args["end_ticks"] = json!(e);
    }
    let t0 = Instant::now();
    let reply = conn.call("render.render", args, timeout).map_err(|e| format!("render.render: {e}"));
    let took = t0.elapsed();
    conn.close();
    let reply = reply?;
    let stats = analyze(out)?;
    Ok(RenderCheck { out: out.to_path_buf(), reply, stats, took })
}
