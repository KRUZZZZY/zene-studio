//! The fake engine's content library (Q050-509): `browser.roots/sources/categories/tags/query`,
//! `browser.preview`/`preview_stop` (session state only: nothing plays), `plugin.list`, and the
//! waveform lane's `sample.peaks` over a deterministic synthetic signal, with the engine's
//! `status: "building"` answer for a wide range of a source not seen before.
//!
//! The entries are made up (no file is read): a test can describe a missing, unreadable or
//! unsupported item and see what the client does with it. The shapes follow the engine's schemas
//! (`control.commands_list`); the real-engine tests are the evidence for the real library.

use serde_json::{Value, json};

use crate::b64;

#[derive(Clone, Debug, PartialEq)]
pub struct LibEntry {
    pub path: String,
    pub name: String,
    /// `audio`, `midi`, `preset`, `project` (what `browser.query` reports as `kind`).
    pub kind: String,
    /// The root it is under (`factory-samples`, `factory-presets`, ...).
    pub root: String,
    pub tags: Vec<String>,
    pub category: String,
    pub duration_s: f64,
    pub sample_rate: i64,
    pub tempo: Option<f64>,
    pub key: Option<String>,
    pub valid: bool,
    pub error: Option<String>,
    /// MIDI files: (position, length, key) in engine ticks.
    pub notes: Vec<(i64, i64, i64)>,
    /// `sample.peaks` answers `building` for a wide range until this many requests were made.
    pub building_answers: u32,
}

impl LibEntry {
    pub fn audio(root: &str, name: &str, secs: f64) -> LibEntry {
        LibEntry { path: format!("/fake/{root}/{name}.wav"), name: name.into(), kind: "audio".into(), root: root.into(), tags: Vec::new(), category: String::new(), duration_s: secs, sample_rate: 44100, tempo: None, key: None, valid: true, error: None, notes: Vec::new(), building_answers: 0 }
    }
    pub fn midi(root: &str, name: &str, notes: Vec<(i64, i64, i64)>) -> LibEntry {
        LibEntry { path: format!("/fake/{root}/{name}.mid"), kind: "midi".into(), notes, duration_s: 2.0, ..LibEntry::audio(root, name, 0.0) }
    }
    pub fn preset(name: &str) -> LibEntry {
        LibEntry { path: format!("/fake/factory-presets/{name}.xpf"), kind: "preset".into(), duration_s: 0.0, ..LibEntry::audio("factory-presets", name, 0.0) }
    }
    pub fn frames(&self) -> i64 {
        (self.duration_s * self.sample_rate as f64).round() as i64
    }
    /// Its length on the timeline at `tempo` (48 ticks a beat); MIDI files span their notes.
    pub fn length_ticks(&self, tempo: i64) -> i64 {
        match self.kind.as_str() {
            "midi" => self.notes.iter().map(|n| n.0 + n.1).max().unwrap_or(192).max(1),
            _ => ((self.duration_s * tempo.max(1) as f64 / 60.0 * 48.0).round() as i64).max(1),
        }
    }
    fn item(&self) -> Value {
        let mut meta = json!({"valid": self.valid});
        if self.kind == "audio" {
            meta = json!({"valid": self.valid, "duration_seconds": self.duration_s, "sample_rate": self.sample_rate, "channels": 2, "frames": self.frames(), "format": "wav"});
        }
        if let Some(e) = &self.error {
            meta["error"] = json!(e);
        }
        let mut v = json!({"name": self.name, "path": self.path, "kind": self.kind, "tags": self.tags, "category": self.category, "metadata": meta, "size_bytes": if self.kind == "audio" { self.frames() * 4 + 44 } else { 41 }, "tempo_known": self.tempo.is_some()});
        if let Some(t) = self.tempo {
            v["tempo_bpm"] = json!(t);
        }
        if let Some(k) = &self.key {
            v["key"] = json!(k);
        }
        v
    }
}

/// The library a fake engine starts with: audio of two lengths, a long recording (its peaks build
/// first), a MIDI file, a preset, an unreadable file and an unsupported one.
pub fn default_library() -> Vec<LibEntry> {
    let mut v = vec![
        LibEntry { tags: vec!["drums".into(), "loop".into()], tempo: Some(120.0), ..LibEntry::audio("factory-samples", "Kick Loop", 2.0) },
        LibEntry { tags: vec!["drums".into()], ..LibEntry::audio("factory-samples", "Snare Hit", 0.4) },
        LibEntry { tags: vec!["bass".into()], key: Some("A".into()), ..LibEntry::audio("factory-samples", "Bass Riff", 4.0) },
        LibEntry { building_answers: 2, ..LibEntry::audio("user-samples", "Long Take", 600.0) },
        LibEntry::midi("factory-samples", "Chord Prog", vec![(0, 24, 60), (0, 24, 64), (48, 24, 62), (96, 48, 67)]),
        LibEntry::preset("Warm Pad"),
        LibEntry { valid: false, error: Some("not a WAV file: bad header".into()), ..LibEntry::audio("user-samples", "Broken", 1.0) },
        LibEntry { kind: "project".into(), path: "/fake/user-projects/Song.mmpz".into(), ..LibEntry::audio("user-projects", "Song", 0.0) },
    ];
    for e in v.iter_mut().filter(|e| e.kind == "audio") {
        e.category = "samples".into();
    }
    v
}

pub const ROOTS: &[(&str, &str)] = &[("user-samples", "My samples"), ("factory-samples", "Factory samples"), ("factory-presets", "Factory presets"), ("user-projects", "My projects")];

pub fn roots() -> Value {
    let roots: Vec<Value> = ROOTS.iter().map(|(id, name)| json!({"id": id, "name": name, "path": format!("/fake/{id}"), "exists": true})).collect();
    json!({"count": roots.len(), "ids": ROOTS.iter().map(|r| r.0).collect::<Vec<_>>(), "roots": roots, "store_loaded": true})
}

pub fn tags(lib: &[LibEntry]) -> Value {
    let mut t: std::collections::BTreeMap<&str, usize> = Default::default();
    for e in lib {
        for x in &e.tags {
            *t.entry(x.as_str()).or_default() += 1;
        }
    }
    json!({"tags": t.iter().map(|(k, n)| json!({"tag": k, "count": n})).collect::<Vec<_>>(), "distinct": t.len(), "read_ok": true})
}

pub fn categories(lib: &[LibEntry]) -> Value {
    let mut t: std::collections::BTreeMap<&str, usize> = Default::default();
    for e in lib.iter().filter(|e| !e.category.is_empty()) {
        *t.entry(e.category.as_str()).or_default() += 1;
    }
    json!({"categories": t.iter().map(|(k, n)| json!({"category": k, "count": n})).collect::<Vec<_>>(), "distinct": t.len(), "read_ok": true})
}

pub fn query(lib: &[LibEntry], a: &Value) -> Result<Value, (&'static str, String)> {
    let limit = a["limit"].as_i64().unwrap_or(100);
    if !(1..=500).contains(&limit) {
        return Err(("invalid_args", format!("limit: {limit} is outside 1..500")));
    }
    let offset = a["offset"].as_i64().unwrap_or(0).max(0) as usize;
    let text = a["text"].as_str().unwrap_or("").to_lowercase();
    let tags: Vec<&str> = a["tags"].as_array().into_iter().flatten().filter_map(|t| t.as_str()).collect();
    // W10: `path` narrows to one folder, and must be absolute (the engine's sentence).
    let dir = a["path"].as_str().unwrap_or("");
    if !dir.is_empty() && !super::net::absolute(&dir) {
        return Err(("invalid_args", format!("'path' must be absolute: '{dir}' would resolve against the process's working directory, which is not the browser's")));
    }
    let hits: Vec<&LibEntry> = lib
        .iter()
        .filter(|e| text.is_empty() || e.name.to_lowercase().contains(&text))
        .filter(|e| dir.is_empty() || e.path.starts_with(dir))
        .filter(|e| a["kind"].as_str().is_none_or(|k| k.is_empty() || e.kind == k))
        .filter(|e| a["root"].as_str().is_none_or(|r| r.is_empty() || e.root == r))
        .filter(|e| a["category"].as_str().is_none_or(|c| c.is_empty() || e.category == c))
        .filter(|e| tags.iter().all(|t| e.tags.iter().any(|x| x == t)))
        .collect();
    let page: Vec<Value> = hits.iter().skip(offset).take(limit as usize).map(|e| e.item()).collect();
    Ok(json!({"items": page, "matched": hits.len(), "returned": page.len(), "truncated": false, "scanned": lib.len()}))
}

pub fn plugins() -> Value {
    json!({"devices": [
        {"id": "dev-1", "display_name": "TripleOscillator", "name": "tripleoscillator", "kind": "instrument", "format": "builtin", "vendor": "Zene Studio", "loadable": true},
        {"id": "dev-2", "display_name": "Kicker", "name": "kicker", "kind": "instrument", "format": "builtin", "vendor": "Zene Studio", "loadable": true},
        {"id": "dev-3", "display_name": "Missing Synth", "name": "missingsynth", "kind": "instrument", "format": "lv2", "vendor": "", "loadable": false},
    ], "count": 3, "total": 3})
}

/// The synthetic signal's level around frame `f` of a source `n` frames long (0..1).
fn level(f: f64, n: f64) -> f32 {
    let x = f / n.max(1.0);
    (0.15 + 0.8 * ((x * std::f64::consts::TAU * 3.0).sin() * 0.5 + 0.5)) as f32
}

/// `[min, max]` per bucket over `[start, end)` of a source of `n` frames, the engine's bucketing.
pub fn peaks(n: i64, start: i64, end: i64, buckets: i64) -> Vec<f32> {
    let range = end - start;
    let b = buckets.min(range).max(1);
    let mut out = Vec::with_capacity(b as usize * 2);
    for i in 0..b {
        let (a, z) = (start + range * i / b, start + range * (i + 1) / b);
        let v = level((a + z) as f64 / 2.0, n as f64);
        out.push(-v);
        out.push(v);
    }
    out
}

/// A `sample.peaks` reply over frames `[start, end)` of a source of `n` frames, as base64 f32le.
pub fn peaks_reply(n: i64, start: i64, end: i64, buckets: i64, extra: Value) -> Value {
    let vals = peaks(n, start, end, buckets);
    let bytes: Vec<u8> = vals.iter().flat_map(|v| v.to_le_bytes()).collect();
    let b = vals.len() as i64 / 2;
    let mut r = json!({"format": "f32le", "encoding": "base64", "base64": b64::encode(&bytes), "bytes": bytes.len(), "channels": 1, "channel_order": "mix",
        "buckets": b, "requested_buckets": buckets, "start_frame": start, "end_frame": end, "range_frames": end - start, "frames": n, "one_bucket_per_frame": b < buckets, "method": "scan"});
    if let (Some(o), Some(e)) = (r.as_object_mut(), extra.as_object()) {
        for (k, v) in e {
            o.insert(k.clone(), v.clone());
        }
    }
    r
}
