//! Real waveforms for audio clips (Q050-509, the engine's waveform lane Q050-523): per visible clip,
//! `sample.peaks {clip, buckets}` at the number of buckets its width on screen needs, min/max float32
//! per bucket over the clip's audible source frames, placed on the timeline with the mapping the
//! reply states (`docs/WAVEFORM-LANE.md` in the engine tree):
//!
//! `tick(p) = position + start_time_offset_ticks + (p - window.source_in + lead_frames) / frames_per_tick`
//!
//! - **The clip's own window.** The engine's default range for a clip is its whole audible source
//!   (measured: a split's right half reports the whole file with `start_time_offset_ticks` -128), so
//!   the first answer is used for its mapping; once the mapping is known, the clip asks for exactly
//!   the source frames under its own start and end (`start_frame`/`end_frame`), at the buckets its
//!   width needs.
//! - **Cached** by (clip, its geometry and the tempo, buckets, ranged or not); a clip moved, cut or
//!   resized (or a tempo change) asks again. While a finer answer is on its way the nearest one
//!   cached for the same geometry is drawn; with none, an honest placeholder (never demo art).
//! - **Bounded**: at most 4 requests in flight, at most 1,048,576 floats (4 MiB) kept, the least
//!   recently drawn evicted first. A `status: "building"` answer is asked again after `retry_ms`; a
//!   refusal is remembered per clip and said in its placeholder.
//! - **Never blocks the UI thread**: requests go out without waiting, replies come back with the
//!   other completions.

use std::collections::HashMap;
use std::sync::Arc;
use std::time::{Duration, Instant};

use serde_json::{Value, json};
use zene_link::{Completion, Connection};

pub use crate::model::Wave;

const MAX_IN_FLIGHT: usize = 4;
const MAX_FLOATS: usize = 1 << 20;

/// The geometry a wave was read for: (start, length, offset) in engine ticks, and the tempo (the
/// frames a tick covers follow it).
pub type Geometry = (i64, i64, i64, i64);

#[derive(Clone, Debug, PartialEq, Eq, Hash)]
struct Key {
    clip: String,
    geo: Geometry,
    buckets: u32,
    /// Asked for the clip's own source frames (`start_frame`/`end_frame`), not the default range.
    ranged: Option<(i64, i64)>,
}

/// How a clip's source frames reach its timeline, as a `sample.peaks` reply states it.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Mapping {
    pub source_in: f64,
    pub frames: f64,
    pub fpt: f64,
    pub sto: f64,
    pub lead: f64,
    pub reversed: bool,
}

impl Mapping {
    fn read(v: &Value) -> Option<Mapping> {
        let fpt = v["frames_per_tick"].as_f64().filter(|f| *f > 0.0)?;
        let start = v["start_frame"].as_f64()?;
        Some(Mapping {
            source_in: v["window"]["source_in"].as_f64().unwrap_or(start),
            frames: v["frames"].as_f64()?,
            fpt,
            sto: v["start_time_offset_ticks"].as_f64().unwrap_or(0.0),
            lead: v["lead_frames"].as_f64().unwrap_or(0.0),
            reversed: v["reversed"] == true,
        })
    }
    /// The buffer frames sounding in the clip's `[0, len)` engine ticks, clamped to the source;
    /// `None` when nothing of the source is under the clip.
    pub fn frames_for(&self, len: i64) -> Option<(i64, i64)> {
        let at = |t: f64| self.source_in + (t - self.sto) * self.fpt - self.lead;
        let (p0, p1) = (at(0.0).clamp(0.0, self.frames), at(len as f64).clamp(0.0, self.frames));
        let (a, b) = if self.reversed { (self.frames - p1, self.frames - p0) } else { (p0, p1) };
        let (a, b) = (a.floor() as i64, b.ceil() as i64);
        (b > a).then_some((a, b))
    }
}

#[derive(Default)]
pub struct WaveCache {
    entries: HashMap<Key, (Wave, u64)>,
    /// Per (clip, geometry): the mapping its first answer stated.
    mappings: HashMap<(String, Geometry), Mapping>,
    floats: usize,
    clock: u64,
    in_flight: HashMap<u64, Key>,
    retry: Vec<(Key, Instant)>,
    /// Per clip id: why the engine would not give its peaks.
    pub failed: HashMap<String, String>,
    pub requests: u64,
    pub bytes: u64,
    pub building_answers: u64,
    pub version: u64,
}

impl WaveCache {
    /// The best wave cached for `clip` at `geo`: one of the clip's own window first, then the
    /// nearest bucket count.
    pub fn get(&self, clip: &str, geo: Geometry, buckets: u32) -> Option<Wave> {
        let best = self.entries.iter().filter(|(k, _)| k.clip == clip && k.geo == geo).min_by_key(|(k, _)| (k.ranged.is_none(), (k.buckets as i64 - buckets as i64).abs()))?;
        Some(best.1.0.clone())
    }

    /// Ask for what the visible clips need and the cache lacks (bounded); answers come later.
    pub fn want(&mut self, conn: &Connection, wants: &[(String, Geometry, u32)]) {
        let now = Instant::now();
        let mut due: Vec<Key> = self.retry.iter().filter(|r| r.1 <= now).map(|r| r.0.clone()).collect();
        self.retry.retain(|r| r.1 > now);
        self.clock += 1;
        for (clip, geo, b) in wants {
            let ranged = self.mappings.get(&(clip.clone(), *geo)).and_then(|m| m.frames_for(geo.1));
            let k = Key { clip: clip.clone(), geo: *geo, buckets: *b, ranged };
            // Drawn this frame: the least recently drawn are evicted first.
            for (ek, e) in self.entries.iter_mut() {
                if ek.clip == *clip && ek.geo == *geo {
                    e.1 = self.clock;
                }
            }
            if self.failed.contains_key(clip) || self.entries.contains_key(&k) || self.in_flight.values().any(|x| *x == k) || self.retry.iter().any(|r| r.0 == k) || due.contains(&k) {
                continue;
            }
            due.push(k);
        }
        for k in due {
            if self.in_flight.len() >= MAX_IN_FLIGHT {
                break;
            }
            let mut args = json!({"clip": k.clip, "buckets": k.buckets});
            if let Some((a, b)) = k.ranged {
                args["start_frame"] = json!(a);
                args["end_frame"] = json!(b);
            }
            if let Ok(id) = conn.send("sample.peaks", args) {
                self.requests += 1;
                self.in_flight.insert(id, k);
            }
        }
    }

    /// A reply that is the cache's; false if it is not.
    pub fn on_completion(&mut self, c: &Completion, tick_scale: f64) -> bool {
        let Some(k) = self.in_flight.remove(&c.id) else { return false };
        match &c.result {
            Ok(v) if v["status"] == "building" => {
                self.building_answers += 1;
                let ms = v["retry_ms"].as_u64().unwrap_or(250).clamp(20, 5000);
                self.retry.push((k, Instant::now() + Duration::from_millis(ms)));
            }
            Ok(v) => match place(v, tick_scale) {
                Some(w) => {
                    if let Some(m) = Mapping::read(v) {
                        if self.mappings.len() > 4096 {
                            self.mappings.clear();
                        }
                        self.mappings.insert((k.clip.clone(), k.geo), m);
                    }
                    self.bytes += v["bytes"].as_u64().unwrap_or(0);
                    self.insert(k, w);
                }
                None => {
                    self.failed.insert(k.clip, format!("the engine's peaks reply could not be read: {}", zene_link::proto::clip(&v.to_string())));
                    self.version += 1;
                }
            },
            Err(e) => {
                self.failed.insert(k.clip, e.to_string());
                self.version += 1;
            }
        }
        true
    }

    fn insert(&mut self, k: Key, w: Wave) {
        self.floats += w.vals.len();
        self.clock += 1;
        // A newer answer for the same clip and geometry supersedes nothing; other geometries of the
        // clip are stale (it moved or was cut) and go first.
        let stale: Vec<Key> = self.entries.keys().filter(|x| x.clip == k.clip && x.geo != k.geo).cloned().collect();
        for s in stale {
            if let Some((w, _)) = self.entries.remove(&s) {
                self.floats -= w.vals.len();
            }
        }
        self.entries.insert(k, (w, self.clock));
        while self.floats > MAX_FLOATS {
            let Some(old) = self.entries.iter().min_by_key(|(_, v)| v.1).map(|(k, _)| k.clone()) else { break };
            if let Some((w, _)) = self.entries.remove(&old) {
                self.floats -= w.vals.len();
            }
        }
        self.version += 1;
    }

    /// Forget everything about `clip`: its audio changed with no sign the cache can see (a recorded
    /// take landed in it, or an undo took one out, Q050-514). Answers still in flight are dropped.
    pub fn forget(&mut self, clip: &str) {
        let gone: Vec<Key> = self.entries.keys().filter(|k| k.clip == clip).cloned().collect();
        for k in gone {
            if let Some((w, _)) = self.entries.remove(&k) {
                self.floats -= w.vals.len();
            }
        }
        self.mappings.retain(|(c, _), _| c != clip);
        self.in_flight.retain(|_, k| k.clip != clip);
        self.retry.retain(|r| r.0.clip != clip);
        self.failed.remove(clip);
        self.version += 1;
    }

    /// Requests in flight or waiting for a retry.
    pub fn in_flight(&self) -> usize {
        self.in_flight.len() + self.retry.len()
    }
    #[cfg(test)]
    pub fn floats(&self) -> usize {
        self.floats
    }
    #[cfg(test)]
    pub fn len(&self) -> usize {
        self.entries.len()
    }
}

/// Read a `sample.peaks` reply for a clip: its values and where its buckets fall.
pub fn place(v: &Value, tick_scale: f64) -> Option<Wave> {
    let vals: Vec<f32> = match v["base64"].as_str() {
        Some(b) => zene_link::b64::decode_f32le(b).ok()?,
        None => v["values"].as_array()?.iter().filter_map(|x| x.as_f64().map(|f| f as f32)).collect(),
    };
    let buckets = vals.len() / 2;
    let fpt = v["frames_per_tick"].as_f64().filter(|f| *f > 0.0)?;
    let start = v["start_frame"].as_f64()?;
    let range = v["range_frames"].as_f64().or_else(|| Some(v["end_frame"].as_f64()? - start))?;
    let source_in = v["window"]["source_in"].as_f64().unwrap_or(start);
    let lead = v["lead_frames"].as_f64().unwrap_or(0.0);
    let sto = v["start_time_offset_ticks"].as_f64().unwrap_or(0.0);
    let reversed = v["reversed"] == true;
    let frames = v["frames"].as_f64().unwrap_or(start + range);
    let end = start + range;
    // For a reversed clip, buffer frame f plays at frame `frames - 1 - f`: the range's play start is
    // the mirror of its end.
    let play_start = if reversed { frames - (start + range) } else { start };
    let rel_start = (sto + (play_start - source_in + lead) / fpt) * tick_scale;
    let ticks_per_bucket = range / buckets.max(1) as f64 / fpt * tick_scale;
    Some(Wave { vals: Arc::from(vals), rel_start, ticks_per_bucket, reversed, warped: v["warped"] == true, frames: (start as i64, end as i64) })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_reply_is_placed_by_the_mapping_it_states() {
        let bytes: Vec<u8> = [-0.5f32, 0.5, -1.0, 1.0].iter().flat_map(|v| v.to_le_bytes()).collect();
        let v = json!({"base64": zene_link::b64::encode(&bytes), "bytes": 16, "start_frame": 1000, "range_frames": 2000, "frames": 10000, "frames_per_tick": 100.0,
                       "window": {"source_in": 500}, "lead_frames": 0, "start_time_offset_ticks": 0, "reversed": false, "warped": false});
        let w = place(&v, 10.0).unwrap();
        assert_eq!(w.buckets(), 2);
        assert!((w.rel_start - 50.0).abs() < 1e-9, "500 frames past the window's start = 5 engine ticks = 50 UI ticks");
        assert!((w.ticks_per_bucket - 100.0).abs() < 1e-9);
        assert_eq!(w.range(50.0, 150.0), Some((-0.5, 0.5)));
        assert_eq!(w.range(150.0, 250.0), Some((-1.0, 1.0)));
        assert_eq!(w.range(0.0, 40.0), None, "no audio before it");
        // A split's right half (measured): the default range is the whole file, the clip shows its
        // second half; its own window is asked for once the mapping is known.
        let m = Mapping { source_in: 0.0, frames: 101398.0, fpt: 393.75, sto: -128.0, lead: 0.0, reversed: false };
        assert_eq!(m.frames_for(129), Some((50400, 101194)));
        assert_eq!(crate::model::wave_buckets(300.0), 256);
        assert_eq!(crate::model::wave_buckets(1.0), 8);
        assert_eq!(crate::model::wave_buckets(1e6), 8192);
    }

    #[test]
    fn the_cache_is_bounded_and_drops_stale_geometry() {
        let mut c = WaveCache::default();
        let w = |n: usize| Wave { vals: Arc::from(vec![0.0f32; n]), rel_start: 0.0, ticks_per_bucket: 1.0, reversed: false, warped: false, frames: (0, 1) };
        c.insert(Key { clip: "clip-1".into(), geo: (0, 10, 0, 120), buckets: 8, ranged: None }, w(16));
        c.insert(Key { clip: "clip-1".into(), geo: (5, 10, 0, 120), buckets: 8, ranged: None }, w(16));
        assert_eq!(c.len(), 1, "the clip moved: the old geometry's answer is gone");
        assert!(c.get("clip-1", (0, 10, 0, 120), 8).is_none());
        for i in 0..40 {
            c.insert(Key { clip: format!("clip-{}", i + 10), geo: (0, 1, 0, 120), buckets: 8192, ranged: None }, w(16384 * 2));
        }
        assert!(c.floats() <= MAX_FLOATS, "{} floats", c.floats());
    }
}
