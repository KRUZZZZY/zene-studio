//! Telemetry: the transport and every channel's meter, read on a thread of its own (blocking calls
//! are fine there), never on the UI's frame.
//!
//! The source is [`AutoSource`]: on each new connection it reads `mixer.meters` (Q050-519: one
//! request for every strip and the play head with its sub-tick position). An engine that answers
//! that command as unknown (one from before Q050-519) gets [`PerStripPoll`] instead,
//! `transport.get_state` plus one `mixer.strip_get` per channel, and the status says which is in
//! use. It asks the command itself rather than reading `control.commands_list`: that reply is about
//! 855 KB (measured, 822 commands with their schemas) and would go into the protocol log on every
//! connection, to learn one bit that the first read answers anyway.
//!
//! Pace: every 8 ms while playing and 50 ms while stopped (`ZENE_TELEMETRY_US`,
//! `ZENE_TELEMETRY_IDLE_US`). Every sample carries the times its read was sent and answered, so the
//! UI can place it (the play head's run-on) and tell a sample read before its own seek from one
//! read after.

use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use serde_json::{Value, json};
use zene_link::{Connection, LinkError};

use crate::zene::{LinkLog, keep};

#[derive(Clone, Debug, Default)]
pub struct Telemetry {
    pub playing: bool,
    pub paused: bool,
    /// Engine ticks, sub-tick when the source has it (`mixer.meters`), whole otherwise.
    pub position: f64,
    pub tempo: f64,
    /// Channel id -> post-fader RMS (max of left and right), linear.
    pub levels: Vec<(String, f32)>,
    /// Channel id -> held pre-fader peak (max of left and right, linear, since the last clear) and
    /// the latched clip light (Q050-511).
    pub held: Vec<(String, f32, bool)>,
    /// When the read that produced this sample was sent, and when its answer arrived.
    pub sent_at: Option<Instant>,
    pub at: Option<Instant>,
    pub cycle_ms: f32,
    /// Counts up with every sample (0: none yet).
    pub samples: u64,
    /// Which read made it: `mixer.meters` or `per-strip polling`.
    pub source: &'static str,
}

/// One telemetry read. Runs on the telemetry thread.
pub trait TelemetrySource: Send {
    fn read(&mut self, conn: &Connection, channels: &[String]) -> Result<Telemetry, LinkError>;
    /// Requests the next read sends, for the measurements.
    fn requests_per_read(&self, channels: usize) -> usize;
    /// A new connection (or engine): forget what was learned about the old one.
    fn reset(&mut self) {}
    fn name(&self) -> &'static str;
}

const T: Duration = Duration::from_secs(2);

fn transport_fields(tr: &Value, t: &mut Telemetry) {
    t.playing = tr["playing"].as_bool().unwrap_or(false);
    t.paused = tr["paused"].as_bool().unwrap_or(false);
    t.position = tr["position"].as_f64().or_else(|| tr["position_ticks"].as_f64()).unwrap_or(0.0);
    t.tempo = tr["tempo"].as_f64().unwrap_or(120.0);
}

/// Every channel's held pre-fader peak and clip light from a `mixer.meters` channel list.
fn held(list: &Value) -> Vec<(String, f32, bool)> {
    list.as_array()
        .into_iter()
        .flatten()
        .filter_map(|c| {
            let p = c["pre_peak_left"].as_f64().unwrap_or(0.0).max(c["pre_peak_right"].as_f64().unwrap_or(0.0));
            Some((c["channel"].as_str()?.to_string(), p as f32, c["clipped"].as_bool().unwrap_or(false)))
        })
        .collect()
}

/// `mixer.meters`: one round trip for every channel and the transport.
pub struct MeterRead;

impl TelemetrySource for MeterRead {
    fn read(&mut self, conn: &Connection, _channels: &[String]) -> Result<Telemetry, LinkError> {
        let v = conn.call("mixer.meters", json!({}), T)?;
        let mut t = Telemetry { source: self.name(), ..Default::default() };
        transport_fields(&v["transport"], &mut t);
        t.levels = v["channels"]
            .as_array()
            .into_iter()
            .flatten()
            .filter_map(|c| {
                let id = c["channel"].as_str()?;
                let l = c["rms_left"].as_f64().unwrap_or(0.0).max(c["rms_right"].as_f64().unwrap_or(0.0));
                Some((id.to_string(), l as f32))
            })
            .collect();
        t.held = held(&v["channels"]);
        Ok(t)
    }
    fn requests_per_read(&self, _channels: usize) -> usize {
        1
    }
    fn name(&self) -> &'static str {
        "mixer.meters"
    }
}

/// `transport.get_state` plus `mixer.strip_get` for every channel: 1 + N round trips a read. The
/// fallback for an engine without `mixer.meters`.
pub struct PerStripPoll;

impl TelemetrySource for PerStripPoll {
    fn read(&mut self, conn: &Connection, channels: &[String]) -> Result<Telemetry, LinkError> {
        let tr = conn.call("transport.get_state", json!({}), T)?;
        let mut t = Telemetry { source: self.name(), ..Default::default() };
        transport_fields(&tr, &mut t);
        for ch in channels {
            if let Ok(m) = conn.call("mixer.strip_get", json!({"channel": ch}), T) {
                let m = &m["meters"];
                let l = m["rms_left"].as_f64().unwrap_or(0.0).max(m["rms_right"].as_f64().unwrap_or(0.0));
                t.levels.push((ch.clone(), l as f32));
                let p = m["pre_peak_left"].as_f64().unwrap_or(0.0).max(m["pre_peak_right"].as_f64().unwrap_or(0.0));
                t.held.push((ch.clone(), p as f32, m["clipped"].as_bool().unwrap_or(false)));
            }
        }
        Ok(t)
    }
    fn requests_per_read(&self, channels: usize) -> usize {
        1 + channels
    }
    fn name(&self) -> &'static str {
        "per-strip polling"
    }
}

/// Whether a refusal means "this engine has no such command" (rather than a passing failure,
/// which must not switch the source for good). The engine answers an unknown command with
/// `not_found`, "no command 'mixer.meters'" (measured 2026-11-28).
pub fn is_unknown_command(e: &LinkError) -> bool {
    match e {
        LinkError::Remote { kind, message, .. } => kind == "not_found" && message.contains("mixer.meters") || kind == "unknown_command" || message.to_lowercase().contains("unknown command"),
        _ => false,
    }
}

/// `mixer.meters` when the engine has it, per-strip polling when it answers it as unknown.
#[derive(Default)]
pub struct AutoSource {
    fallback: bool,
}

impl TelemetrySource for AutoSource {
    fn read(&mut self, conn: &Connection, channels: &[String]) -> Result<Telemetry, LinkError> {
        if !self.fallback {
            match MeterRead.read(conn, channels) {
                Err(e) if is_unknown_command(&e) => {
                    conn.log().note(format!("mixer.meters is not available ({e}); telemetry falls back to per-strip polling"));
                    self.fallback = true;
                }
                r => return r,
            }
        }
        PerStripPoll.read(conn, channels)
    }
    fn requests_per_read(&self, channels: usize) -> usize {
        if self.fallback { PerStripPoll.requests_per_read(channels) } else { 1 }
    }
    fn reset(&mut self) {
        self.fallback = false;
    }
    fn name(&self) -> &'static str {
        if self.fallback { PerStripPoll.name() } else { MeterRead.name() }
    }
}

/// How often telemetry is read: at display rate while playing, at 20 Hz while stopped (meters fall
/// to rest, and a 50 ms read still catches a seek or another client's play).
#[derive(Clone, Copy)]
pub struct Pace {
    pub playing: Duration,
    pub stopped: Duration,
}

impl Pace {
    pub fn from_env() -> Pace {
        let us = |k: &str, d: u64| Duration::from_micros(std::env::var(k).ok().and_then(|v| v.parse().ok()).unwrap_or(d));
        Pace { playing: us("ZENE_TELEMETRY_US", 8000), stopped: us("ZENE_TELEMETRY_IDLE_US", 50_000) }
    }
}

/// The connection the telemetry thread uses with the session generation it belongs to: replaced
/// on every new `Ready`, `None` while down.
pub type ConnSlot = Arc<Mutex<Option<(u64, Connection)>>>;

/// Everything the thread shares with the UI.
#[derive(Clone)]
pub struct TeleShared {
    pub slot: ConnSlot,
    pub tele: Arc<Mutex<Telemetry>>,
    pub channels: Arc<Mutex<Vec<String>>>,
    pub stop: Arc<AtomicBool>,
    pub log: Arc<Mutex<LinkLog>>,
    pub requests: Arc<AtomicU64>,
}

/// The telemetry thread: one `source.read` per period on the session's current connection.
pub fn spawn(sh: TeleShared, pace: Pace, mut source: Box<dyn TelemetrySource>) {
    let _ = std::thread::Builder::new().name("zene-telemetry".into()).spawn(move || {
        let mut seen_gen = 0;
        while !sh.stop.load(Ordering::Relaxed) {
            let t0 = Instant::now();
            let cur = sh.slot.lock().unwrap().clone();
            let Some((g, conn)) = cur.filter(|(_, c)| c.is_open()) else {
                std::thread::sleep(Duration::from_millis(50));
                continue;
            };
            if g != seen_gen {
                seen_gen = g;
                source.reset();
            }
            let list: Vec<String> = sh.channels.lock().unwrap().clone();
            let n = source.requests_per_read(list.len()) as u64;
            let read = source.read(&conn, &list);
            sh.requests.fetch_add(n, Ordering::Relaxed);
            let Ok(mut sample) = read else {
                std::thread::sleep(Duration::from_millis(50));
                continue;
            };
            let cycle = t0.elapsed().as_secs_f32() * 1000.0;
            let period = if sample.playing { pace.playing } else { pace.stopped };
            {
                let mut t = sh.tele.lock().unwrap();
                sample.sent_at = Some(t0);
                sample.at = Some(Instant::now());
                sample.cycle_ms = cycle;
                sample.samples = t.samples + 1;
                *t = sample;
            }
            {
                let mut l = sh.log.lock().unwrap();
                keep(&mut l.cycles, cycle);
                l.telemetry_requests = sh.requests.load(Ordering::Relaxed);
            }
            if let Some(rest) = period.checked_sub(t0.elapsed()) {
                std::thread::sleep(rest);
            }
        }
    });
}
