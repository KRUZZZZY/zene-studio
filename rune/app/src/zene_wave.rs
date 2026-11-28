//! Real waveforms for audio clips (Q050-509, the engine's waveform lane Q050-523): per visible clip,
//! `sample.peaks {clip, buckets}` at the number of buckets its width on screen needs, min/max float32
//! per bucket over the clip's audible source frames, placed on the timeline with the mapping the
//! reply states (`docs/WAVEFORM-LANE.md` in the engine tree):
//!
//! `tick(p) = position + start_time_offset_ticks + (p - window.source_in + lead_frames) / frames_per_tick`
//!
//! - **Cached** by (clip, its geometry, buckets); a clip moved, trimmed or resized asks again. While a
//!   finer answer is on its way, the nearest one cached for the same geometry is drawn; with none, an
//!   honest placeholder (never demo art).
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

pub use crate::model::{Wave, wave_buckets as buckets_for};

const MAX_IN_FLIGHT: usize = 4;
const MAX_FLOATS: usize = 1 << 20;

/// The geometry a wave was read for: (start, length, offset), engine ticks.
pub type Geometry = (i64, i64, i64);

#[derive(Clone, Debug, PartialEq, Eq, Hash)]
struct Key {
    clip: String,
    geo: Geometry,
    buckets: u32,
}

#[derive(Default)]
pub struct WaveCache {
    entries: HashMap<Key, (Wave, u64)>,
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
    /// The best wave cached for `clip` at `geo`: the exact bucket count, else the nearest.
    pub fn get(&self, clip: &str, geo: Geometry, buckets: u32) -> Option<Wave> {
        let best = self.entries.iter().filter(|(k, _)| k.clip == clip && k.geo == geo).min_by_key(|(k, _)| (k.buckets as i64 - buckets as i64).abs())?;
        Some(best.1.0.clone())
    }

    /// Ask for what the visible clips need and the cache lacks (bounded); answers come later.
    pub fn want(&mut self, conn: &Connection, wants: &[(String, Geometry, u32)]) {
        let now = Instant::now();
        let mut due: Vec<Key> = self.retry.iter().filter(|r| r.1 <= now).map(|r| r.0.clone()).collect();
        self.retry.retain(|r| r.1 > now);
        self.clock += 1;
        for (clip, geo, b) in wants {
            let k = Key { clip: clip.clone(), geo: *geo, buckets: *b };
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
            if let Ok(id) = conn.send("sample.peaks", json!({"clip": k.clip, "buckets": k.buckets})) {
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

    /// Forget a clip's failure (it changed: its source may be readable now).
    pub fn clear_failure(&mut self, clip: &str) {
        self.failed.remove(clip);
    }
    /// Requests in flight or waiting for a retry.
    pub fn in_flight(&self) -> usize {
        self.in_flight.len() + self.retry.len()
    }
    pub fn floats(&self) -> usize {
        self.floats
    }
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
    // For a reversed clip, buffer frame f plays at frame `frames - 1 - f`: the range's play start is
    // the mirror of its end.
    let play_start = if reversed { frames - (start + range) } else { start };
    let rel_start = (sto + (play_start - source_in + lead) / fpt) * tick_scale;
    let ticks_per_bucket = range / buckets.max(1) as f64 / fpt * tick_scale;
    Some(Wave { vals: Arc::from(vals), rel_start, ticks_per_bucket, reversed, warped: v["warped"] == true })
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
        assert_eq!(buckets_for(300.0), 256);
        assert_eq!(buckets_for(1.0), 8);
        assert_eq!(buckets_for(1e6), 8192);
    }

    #[test]
    fn the_cache_is_bounded_and_drops_stale_geometry() {
        let mut c = WaveCache::default();
        let w = |n: usize| Wave { vals: Arc::from(vec![0.0f32; n]), rel_start: 0.0, ticks_per_bucket: 1.0, reversed: false, warped: false };
        c.insert(Key { clip: "clip-1".into(), geo: (0, 10, 0), buckets: 8 }, w(16));
        c.insert(Key { clip: "clip-1".into(), geo: (5, 10, 0), buckets: 8 }, w(16));
        assert_eq!(c.len(), 1, "the clip moved: the old geometry's answer is gone");
        assert!(c.get("clip-1", (0, 10, 0), 8).is_none());
        for i in 0..40 {
            c.insert(Key { clip: format!("clip-{}", i + 10), geo: (0, 1, 0), buckets: 8192 }, w(16384 * 2));
        }
        assert!(c.floats() <= MAX_FLOATS, "{} floats", c.floats());
    }
}
