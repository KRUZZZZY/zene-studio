//! The play head the UI draws while an engine plays (Q050-508): the engine's sub-tick position
//! from its telemetry samples, run on at the sample's tempo between samples.
//!
//! Rules (each has a test below):
//! - **Truth is the engine's.** Every accepted sample re-anchors the play head at the position the
//!   engine reported, placed at the middle of the read's round trip.
//! - **Bounded run-on.** Between samples the play head runs at the tempo for at most one poll
//!   period past the newest sample's arrival, then waits: an engine that stops answering (a save
//!   holding its control thread) freezes the play head, it never runs away.
//! - **No rubber band.** A sample a little behind what is already drawn (the run-on overshot by
//!   less than `max_back`) holds the drawn position until the engine catches up, instead of pulling
//!   the play head back. A larger difference is a real jump (another client seeked, the engine
//!   stopped and went back to where play started) and snaps.
//! - **Loop-aware.** Inside an enabled loop the run-on wraps at the loop end, and "behind" is
//!   measured round the loop, so a wrap seen by the engine before or after the UI is not a jump.
//! - **Stale samples never win.** A sample older (by sequence) than one already taken, or read
//!   before the latest snap (a seek this UI sent), is ignored.
//!
//! Times are seconds on one monotonic clock (`f64`), positions engine ticks (`f64`, sub-tick).

/// Engine ticks per beat.
const TPB: f64 = 48.0;

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Sample {
    /// Increases with every read.
    pub seq: u64,
    /// When the read was sent and when its reply arrived.
    pub sent: f64,
    pub got: f64,
    pub playing: bool,
    pub position: f64,
    pub tempo: f64,
}

#[derive(Clone, Copy, Debug, PartialEq)]
struct Anchor {
    pos: f64,
    at: f64,
    /// Run on no later than this.
    until: f64,
    playing: bool,
    tempo: f64,
}

#[derive(Clone, Debug)]
pub struct Playhead {
    anchor: Option<Anchor>,
    /// Run-on allowance past the newest sample's arrival: one poll period.
    pub period: f64,
    loop_: Option<(f64, f64)>,
    last_seq: u64,
    /// Samples read before this time are older than the latest snap.
    accept_after: f64,
    /// While the engine is behind what is drawn: the drawn position, held.
    hold: Option<f64>,
    shown: f64,
    /// Samples ignored as stale or out of order, for the measurements.
    pub stale: u64,
}

impl Playhead {
    pub fn new(period: f64) -> Playhead {
        Playhead { anchor: None, period, loop_: None, last_seq: 0, accept_after: f64::NEG_INFINITY, hold: None, shown: 0.0, stale: 0 }
    }

    /// The enabled loop `[start, end)`, or `None`.
    pub fn set_loop(&mut self, l: Option<(f64, f64)>) {
        self.loop_ = l.filter(|(s, e)| e > s);
    }

    #[cfg(test)]
    pub fn playing(&self) -> bool {
        self.anchor.is_some_and(|a| a.playing)
    }

    /// How far back a sample may be and still be treated as run-on overshoot: two poll periods at
    /// the tempo, at least a tenth of a beat.
    fn max_back(&self, tempo: f64) -> f64 {
        (2.0 * self.period * tempo / 60.0 * TPB).max(TPB / 10.0)
    }

    pub fn sample(&mut self, s: &Sample, now: f64) {
        if s.seq <= self.last_seq || s.sent < self.accept_after {
            self.stale += 1;
            return;
        }
        self.last_seq = s.seq;
        let at = (s.sent + s.got) / 2.0;
        let next = Anchor { pos: s.position, at, until: s.got.max(at) + self.period, playing: s.playing, tempo: s.tempo };
        let was = self.anchor;
        self.anchor = Some(next);
        self.hold = None;
        if !(s.playing && was.is_some_and(|a| a.playing)) {
            return;
        }
        // Behind what is drawn by a little: hold until the engine catches up.
        let fresh = self.raw(now);
        let ahead = self.forward(self.shown, fresh);
        if ahead < 0.0 && -ahead <= self.max_back(s.tempo) {
            self.hold = Some(self.shown);
        }
    }

    /// Put the play head at `pos` now (a seek this UI sent). Samples read before now are stale.
    /// `playing` keeps running on from there at the last known tempo.
    pub fn snap(&mut self, pos: f64, now: f64) {
        let (playing, tempo) = self.anchor.map_or((false, 120.0), |a| (a.playing, a.tempo));
        self.anchor = Some(Anchor { pos, at: now, until: now + self.period, playing, tempo });
        self.accept_after = now;
        self.hold = None;
        self.shown = pos;
    }

    /// Stop running on (a stop this UI sent): the play head waits where it is for the engine.
    pub fn freeze(&mut self, now: f64) {
        let pos = self.position(now);
        if let Some(a) = &mut self.anchor {
            *a = Anchor { pos, at: now, until: now, playing: false, tempo: a.tempo };
        }
        self.hold = None;
    }

    /// Samples read before `t` must not move the play head (a seek's acknowledgement time).
    pub fn ignore_before(&mut self, t: f64) {
        self.accept_after = self.accept_after.max(t);
    }

    /// Let the next sample through whatever its age (a seek the engine refused).
    pub fn release(&mut self) {
        self.accept_after = f64::NEG_INFINITY;
    }

    /// Where to draw the play head at `now`.
    pub fn position(&mut self, now: f64) -> f64 {
        let r = self.raw(now);
        let out = match self.hold {
            Some(h) if self.forward(h, r) < 0.0 => h,
            _ => {
                self.hold = None;
                r
            }
        };
        self.shown = out;
        out
    }

    fn raw(&self, now: f64) -> f64 {
        let Some(a) = self.anchor else { return 0.0 };
        if !a.playing {
            return a.pos;
        }
        let dt = (now.min(a.until) - a.at).max(0.0);
        let x = a.pos + dt * a.tempo / 60.0 * TPB;
        match self.loop_ {
            Some((s, e)) if a.pos < e && x >= e => s + (x - e) % (e - s),
            _ => x,
        }
    }

    /// Signed distance from `from` to `to`, measured forward round the loop when both are in it.
    fn forward(&self, from: f64, to: f64) -> f64 {
        match self.loop_ {
            Some((s, e)) if (s..e).contains(&from) && (s..e).contains(&to) => {
                let len = e - s;
                let d = (to - from).rem_euclid(len);
                if d > len / 2.0 { d - len } else { d }
            }
            _ => to - from,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// 120 BPM: 96 engine ticks a second.
    const RATE: f64 = 96.0;
    const P: f64 = 0.008;

    fn s(seq: u64, t: f64, playing: bool, pos: f64) -> Sample {
        // A 1 ms round trip ending at `t`.
        Sample { seq, sent: t - 0.001, got: t, playing, position: pos, tempo: 120.0 }
    }

    #[test]
    fn it_runs_on_between_samples_for_at_most_one_period() {
        let mut p = Playhead::new(P);
        p.sample(&s(1, 1.0, true, 100.0), 1.0);
        let mid = 0.9995; // the round trip's middle
        assert!((p.position(1.004) - (100.0 + (1.004 - mid) * RATE)).abs() < 1e-9);
        // Past the newest arrival plus one period it waits.
        let cap = 100.0 + (1.0 + P - mid) * RATE;
        assert!((p.position(1.5) - cap).abs() < 1e-9, "{}", p.position(1.5));
        // The engine stops answering for 500 ms: the play head never runs away.
        for i in 0..50 {
            assert!(p.position(1.0 + i as f64 * 0.01) <= cap + 1e-9);
        }
    }

    #[test]
    fn a_slightly_late_sample_holds_instead_of_pulling_back_and_a_real_jump_snaps() {
        let mut p = Playhead::new(P);
        p.sample(&s(1, 1.0, true, 100.0), 1.0);
        let drawn = p.position(1.008);
        // The engine was a little slower than the run-on guessed.
        p.sample(&s(2, 1.008, true, drawn - 0.3 - (0.0005 * RATE)), 1.008);
        assert!((p.position(1.008) - drawn).abs() < 1e-9, "held, not pulled back");
        // ... and moves on as soon as the engine's position passes it.
        assert!(p.position(1.012) > drawn);
        // Another client seeked far back: that is a jump, shown at once.
        p.sample(&s(3, 1.016, true, 10.0), 1.016);
        assert!(p.position(1.016) < 11.0);
    }

    #[test]
    fn the_loop_wraps_the_run_on_and_a_wrap_is_not_a_jump_either_way() {
        let mut p = Playhead::new(P);
        p.set_loop(Some((0.0, 192.0)));
        p.sample(&s(1, 1.0, true, 191.5), 1.0);
        let x = p.position(1.008);
        assert!(x < 1.0, "wrapped round the loop end: {x}");
        // The engine had not wrapped yet when it was read: behind round the loop, so held.
        p.sample(&s(2, 1.008, true, 191.6), 1.008);
        assert!((p.position(1.008) - x).abs() < 1e-9, "no rubber band back across the wrap");
        // The engine wrapped first: ahead round the loop, taken.
        let mut q = Playhead::new(P);
        q.set_loop(Some((0.0, 192.0)));
        q.sample(&s(1, 1.0, true, 190.0), 1.0);
        let before = q.position(1.004);
        q.sample(&s(2, 1.006, true, 0.5), 1.006);
        let after = q.position(1.006);
        assert!(after < 2.0 && before > 190.0, "{before} -> {after}");
        // A play head outside the loop is not wrapped.
        let mut r = Playhead::new(P);
        r.set_loop(Some((0.0, 192.0)));
        r.sample(&s(1, 1.0, true, 300.0), 1.0);
        assert!(r.position(1.005) > 300.0);
    }

    #[test]
    fn seek_stop_and_stale_or_reordered_samples() {
        let mut p = Playhead::new(P);
        p.sample(&s(5, 1.0, true, 100.0), 1.0);
        // A seek while playing: drawn at once, runs on from there.
        p.snap(1000.0, 1.002);
        assert!((p.position(1.002) - 1000.0).abs() < 1e-9);
        assert!(p.position(1.006) > 1000.0);
        // A sample read before the seek arrives late: ignored.
        p.sample(&Sample { seq: 6, sent: 1.001, got: 1.003, playing: true, position: 100.5, tempo: 120.0 }, 1.003);
        assert!(p.position(1.003) > 999.0);
        // Out of order (an older seq): ignored.
        p.sample(&s(4, 1.010, true, 7.0), 1.010);
        assert_eq!(p.stale, 2);
        // The engine's first sample after the seek takes over.
        p.sample(&s(7, 1.010, true, 1001.0), 1.010);
        assert!((p.position(1.010) - (1001.0 + 0.0005 * RATE)).abs() < 1e-6);
        // Stop: frozen at once, then the engine's position (back where play started) wins.
        p.freeze(1.012);
        let f = p.position(1.012);
        assert_eq!(p.position(1.5), f);
        p.sample(&s(8, 1.02, false, 100.0), 1.02);
        assert_eq!(p.position(1.03), 100.0);
        assert!(!p.playing());
    }

    #[test]
    fn a_tempo_change_mid_play_takes_the_new_rate_from_the_next_sample() {
        let mut p = Playhead::new(P);
        p.sample(&s(1, 1.0, true, 100.0), 1.0);
        let mut fast = s(2, 1.008, true, 100.0 + 0.008 * RATE);
        fast.tempo = 240.0;
        p.sample(&fast, 1.008);
        let a = p.position(1.009);
        let b = p.position(1.010);
        assert!(((b - a) - 0.001 * 192.0).abs() < 1e-6, "{}", b - a);
    }
}
