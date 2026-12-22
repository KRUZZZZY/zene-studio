//! W8: the arranger's bars and beats from the engine's time signature and tempo map. Before the
//! map's first time-signature change the project's time signature (`project.settings`) holds; each
//! map event that carries a time signature starts a new stretch of bars there (when the map is
//! active, as the engine plays it). Ticks are musical, so a tempo change moves no grid line; the
//! tempo lane (`tempo_lane.rs`) draws the tempo itself. Without an engine (the demo) it is 4/4.

use crate::arrange_model::ArrangeView;
use crate::model::TPB;

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Seg {
    /// UI ticks.
    pub start: i64,
    pub num: i64,
    pub den: i64,
    /// The bar number (1-based) at `start`.
    pub bar: i64,
}

impl Seg {
    pub fn beat(&self) -> i64 {
        (TPB * 4 / self.den.max(1)).max(1)
    }
    pub fn bar_len(&self) -> i64 {
        self.beat() * self.num.max(1)
    }
}

#[derive(Clone, Debug, PartialEq)]
pub struct Metre {
    pub segs: Vec<Seg>,
}

impl Default for Metre {
    fn default() -> Metre {
        Metre { segs: vec![Seg { start: 0, num: 4, den: 4, bar: 1 }] }
    }
}

impl Metre {
    pub fn of(v: Option<&ArrangeView>) -> Metre {
        let Some(v) = v else { return Metre::default() };
        let (n, d) = v.sig.unwrap_or((4, 4));
        let mut segs = vec![Seg { start: 0, num: n, den: d, bar: 1 }];
        if v.tempo.active {
            let mut evs: Vec<(i64, (i64, i64))> = v.tempo.events.iter().filter_map(|e| e.sig.map(|s| (e.tick, s))).collect();
            evs.sort_by_key(|e| e.0);
            for (tick, (n, d)) in evs {
                let last = *segs.last().unwrap_or(&segs[0]);
                if tick <= last.start {
                    if let Some(l) = segs.last_mut() { *l = Seg { num: n, den: d, ..last }; }
                    continue;
                }
                let bars = (tick - last.start + last.bar_len() - 1) / last.bar_len();
                segs.push(Seg { start: tick, num: n, den: d, bar: last.bar + bars });
            }
        }
        Metre { segs }
    }
    /// The stretch in force at `tick`.
    pub fn at(&self, tick: i64) -> Seg {
        *self.segs.iter().rev().find(|s| s.start <= tick).unwrap_or(&self.segs[0])
    }
    /// The bar lines from `t0` to `t1` (UI ticks), with their bar numbers.
    pub fn bars(&self, t0: i64, t1: i64) -> Vec<(i64, i64)> {
        self.lines(t0, t1, |s| s.bar_len()).into_iter().map(|(t, s)| (t, s.bar + (t - s.start) / s.bar_len())).collect()
    }
    /// The beat lines from `t0` to `t1`, each saying whether it starts a bar.
    pub fn beats(&self, t0: i64, t1: i64) -> Vec<(i64, bool)> {
        self.lines(t0, t1, |s| s.beat()).into_iter().map(|(t, s)| (t, (t - s.start) % s.bar_len() == 0)).collect()
    }
    fn lines(&self, t0: i64, t1: i64, step: impl Fn(&Seg) -> i64) -> Vec<(i64, Seg)> {
        let mut out = Vec::new();
        for (i, s) in self.segs.iter().enumerate() {
            let end = self.segs.get(i + 1).map_or(i64::MAX, |n| n.start);
            if end <= t0 || s.start > t1 {
                continue;
            }
            let st = step(s).max(1);
            let mut t = s.start + ((t0.max(s.start) - s.start) / st) * st;
            while t < end && t <= t1 && out.len() < 4096 {
                if t >= t0 {
                    out.push((t, *s));
                }
                t += st;
            }
        }
        out
    }
    /// "bar.beat" of `tick` in this metre.
    pub fn bar_beat(&self, tick: i64) -> String {
        let s = self.at(tick);
        let rel = tick - s.start;
        format!("{}.{}", s.bar + rel / s.bar_len(), (rel % s.bar_len()) / s.beat() + 1)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::arrange_model::{TempoEvent, TempoMap};

    #[test]
    fn bars_follow_the_project_signature_and_the_maps_changes() {
        let mut v = ArrangeView { sig: Some((3, 4)), ..Default::default() };
        let m = Metre::of(Some(&v));
        assert_eq!(m.bars(0, 3 * 1440), [(0, 1), (1440, 2), (2880, 3), (4320, 4)]);
        assert_eq!(m.beats(0, 1440).iter().filter(|b| b.1).count(), 2);
        // A 6/8 change at engine tick 288 (UI 2880, bar 3) once the map is on.
        v.tempo = TempoMap { known: true, active: true, events: vec![TempoEvent { tick: 2880, bpm: Some(140), sig: Some((6, 8)), ramp: false }], ..Default::default() };
        let m = Metre::of(Some(&v));
        assert_eq!(m.at(3000).num, 6);
        assert_eq!(m.bars(2880, 2880 + 2 * 1440), [(2880, 3), (4320, 4), (5760, 5)]);
        assert_eq!(m.bar_beat(2880 + 240), "3.2", "eighth-note beats");
        v.tempo.active = false;
        assert_eq!(Metre::of(Some(&v)).segs.len(), 1, "an inactive map is not played");
    }
}
