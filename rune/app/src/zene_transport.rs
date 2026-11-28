//! Transport commands to the engine without blocking a frame (Q050-508): play, stop, seek and
//! the metronome switch, each sent at once and shown at once, then held to what the engine says.
//!
//! Rules:
//! - **Optimistic, then the engine's.** A command shows its effect at once (the Play button,
//!   the play head at a seek target). When its reply arrives, the command is confirmed and stays
//!   shown until a telemetry sample READ AFTER the reply arrives; from then on the engine's state
//!   is shown, whatever it is (another client's stop, an engine that did not start playing).
//! - **A refusal reverts and says why** (the reply's error is the notice), and the play head takes
//!   the next sample whatever its age.
//! - **No stale state.** Samples read before a seek's reply never move the play head
//!   ([`Playhead::ignore_before`]); a newer command supersedes an older one of the same kind.
//! - **Bounded.** At most `MAX_PENDING` commands wait for confirmation; a confirmed command no
//!   sample has covered within `CONFIRM_TIMEOUT` (telemetry stopped) is retired anyway.
//!
//! The engine has no pause (`transport.pause` does not exist; `paused` in its state is always
//! reported), and it reports the metronome only in `transport.set_metronome`'s reply, so the
//! switch shows "unknown" until it has been set from here.

use std::time::{Duration, Instant};

use serde_json::json;
use zene_link::{Completion, Connection};

use crate::playhead::{Playhead, Sample};
use crate::zene_telemetry::Telemetry;

const MAX_PENDING: usize = 64;
const CONFIRM_TIMEOUT: Duration = Duration::from_secs(2);

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Kind {
    Play,
    Stop,
    /// Engine ticks.
    Seek(i64),
    Metronome(bool),
}

impl Kind {
    fn command(&self) -> (&'static str, serde_json::Value) {
        match self {
            Kind::Play => ("transport.play", json!({})),
            Kind::Stop => ("transport.stop", json!({})),
            Kind::Seek(t) => ("transport.seek", json!({"ticks": t})),
            Kind::Metronome(on) => ("transport.set_metronome", json!({"enabled": on})),
        }
    }
    fn same_kind(&self, o: &Kind) -> bool {
        matches!((self, o), (Kind::Play | Kind::Stop, Kind::Play | Kind::Stop) | (Kind::Seek(_), Kind::Seek(_)) | (Kind::Metronome(_), Kind::Metronome(_)))
    }
}

#[derive(Clone, Debug)]
struct Pending {
    id: u64,
    kind: Kind,
    acked: Option<Instant>,
}

pub struct TransportLink {
    pending: Vec<Pending>,
    pub playhead: Playhead,
    /// The engine's playing flag from the newest sample.
    engine_playing: bool,
    metronome: Option<bool>,
    last_sample: u64,
    epoch: Instant,
    messages: Vec<String>,
    /// Commands refused by the engine, for the measurements and tests.
    pub refused: u64,
}

impl TransportLink {
    pub fn new(period: Duration) -> TransportLink {
        TransportLink { pending: Vec::new(), playhead: Playhead::new(period.as_secs_f64()), engine_playing: false, metronome: None, last_sample: 0, epoch: Instant::now(), messages: Vec::new(), refused: 0 }
    }

    /// Seconds on the play head's clock.
    pub fn secs(&self, t: Instant) -> f64 {
        t.saturating_duration_since(self.epoch).as_secs_f64()
    }

    /// A new connection: commands in flight on the old one are gone; the engine's state is read
    /// afresh by telemetry.
    pub fn reset(&mut self) {
        self.pending.clear();
        self.playhead.release();
        self.metronome = None;
    }

    /// Send a command now and show it at once.
    pub fn send(&mut self, conn: Option<&Connection>, kind: Kind) {
        let Some(conn) = conn else {
            self.messages.push(format!("{} was not sent: the engine is not connected", kind.command().0));
            return;
        };
        if self.pending.len() >= MAX_PENDING {
            self.messages.push("Too many transport commands are waiting for the engine; this one was not sent".into());
            return;
        }
        let (cmd, args) = kind.command();
        match conn.send(cmd, args) {
            Ok(id) => {
                let now = self.secs(Instant::now());
                match kind {
                    Kind::Seek(t) => self.playhead.snap(t as f64, now),
                    Kind::Stop => {
                        // Samples read before the stop still say playing: they must not restart the run-on.
                        self.playhead.freeze(now);
                        self.playhead.ignore_before(now);
                    }
                    _ => {}
                }
                self.pending.retain(|p| !(p.kind.same_kind(&kind) && p.acked.is_some()));
                self.pending.push(Pending { id, kind, acked: None });
            }
            Err(e) => self.messages.push(format!("{cmd} was not sent: {e}")),
        }
    }

    /// A reply; true if it was one of ours.
    pub fn on_completion(&mut self, c: &Completion) -> bool {
        let Some(i) = self.pending.iter().position(|p| p.id == c.id) else { return false };
        match &c.result {
            Ok(v) => {
                let now = Instant::now();
                if let Kind::Metronome(on) = self.pending[i].kind {
                    self.metronome = Some(v["enabled"].as_bool().unwrap_or(on));
                    self.pending.remove(i);
                    return true;
                }
                if let Kind::Seek(_) | Kind::Stop = self.pending[i].kind {
                    self.playhead.ignore_before(self.secs(now));
                }
                self.pending[i].acked = Some(now);
            }
            Err(e) => {
                let p = self.pending.remove(i);
                self.refused += 1;
                let (cmd, _) = p.kind.command();
                self.messages.push(format!("The engine refused {cmd}: {e}. The transport shows the engine's state."));
                if matches!(p.kind, Kind::Seek(_) | Kind::Stop) {
                    self.playhead.release();
                }
            }
        }
        true
    }

    /// A telemetry sample (call every frame; a sample already seen is skipped).
    pub fn on_sample(&mut self, t: &Telemetry) {
        if t.samples == self.last_sample || t.samples == 0 {
            return;
        }
        self.last_sample = t.samples;
        let (Some(sent), Some(got)) = (t.sent_at, t.at) else { return };
        let now = self.secs(Instant::now());
        self.engine_playing = t.playing;
        let s = Sample { seq: t.samples, sent: self.secs(sent), got: self.secs(got), playing: t.playing, position: t.position, tempo: t.tempo };
        self.playhead.sample(&s, now);
        // Confirmed commands this sample was read after are now covered by the engine's state.
        let mut not_started = false;
        self.pending.retain(|p| match p.acked {
            Some(a) if sent > a || a.elapsed() > CONFIRM_TIMEOUT => {
                not_started |= p.kind == Kind::Play && !t.playing && sent > a;
                false
            }
            _ => true,
        });
        if not_started {
            self.messages.push("The engine accepted Play but is not playing (it reports playing: false)".into());
        }
    }

    /// Playing as shown: the newest unconfirmed play or stop, else the engine's flag.
    pub fn playing(&self) -> bool {
        match self.pending.iter().rev().find(|p| matches!(p.kind, Kind::Play | Kind::Stop)) {
            Some(p) => p.kind == Kind::Play,
            None => self.engine_playing,
        }
    }

    pub fn metronome(&self) -> Option<bool> {
        match self.pending.iter().rev().find_map(|p| match p.kind { Kind::Metronome(on) => Some(on), _ => None }) {
            Some(on) => Some(on),
            None => self.metronome,
        }
    }

    pub fn pending(&self) -> usize {
        self.pending.len()
    }

    pub fn take_messages(&mut self) -> Vec<String> {
        std::mem::take(&mut self.messages)
    }
}
