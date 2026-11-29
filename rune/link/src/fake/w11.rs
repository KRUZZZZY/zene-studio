//! The fake engine's W11 commands (wave 3): project options, the plug-in manager's organisation and
//! scan records, locks and subprojects, the mastering release and auto-master runs, the loudness
//! meter's reference, the masking report, hardware I/O, surround and downmix. Each answers in the
//! shape the real engine answered (probed on `0.4.0-alpha.8831`, 2026-11-29,
//! `~/.cache/zene-tmp/rune-w11/probe/p1.out`), with its rules: an option command with no arguments
//! reports, with arguments sets (one undo step, except `transport.low_latency` and
//! `monitor.control_room`, which the engine does not journal); `mixer.masking_report` takes 2..16
//! different channels and changes nothing; `mixer.apply_masking_proposal` writes the strip EQ as
//! one step, `applied: false` and no step when it equals the EQ; a hardware insert's latency ping
//! answers `measuring`; a surround export needs a surround master; `mastering.run` answers
//! `running` and its document appears in `mastering.get_state` (here after the next read: the fake
//! cannot render, so no candidate file is written). The spectra are a fixture: two channels that
//! both play audio clash in one band (the real analysis is the real-engine test's).

use std::collections::BTreeMap;

use serde_json::{Value, json};

use super::project::{FProject, Reply};

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FHw {
    pub output: String,
    pub insert: bool,
    pub send: String,
    pub ret: String,
    pub mix: f64,
    pub latency: i64,
    pub ping: String,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FPan {
    pub on: bool,
    pub x: f64,
    pub y: f64,
    pub lfe: f64,
    pub spread: f64,
}

/// Session state the engine does not journal (kept across an undo, as `overlap` is).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct FW11Session {
    pub low_latency: bool,
    pub dim: bool,
    pub mono: bool,
    pub cut: bool,
    /// `mastering.run`: (state, out_dir, genre, target), and how many reads until it completes.
    pub master: Option<(String, String, Value, Value)>,
    pub master_reads: u32,
    /// A test's stand-in for the loudness tap's readings (the fake renders no audio).
    pub live: Option<Value>,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FW11 {
    pub switches: (bool, bool, bool),
    pub latency_comp: bool,
    pub chase: bool,
    pub offset_ms: i64,
    pub swing: f64,
    pub grid: String,
    pub prefer: String,
    /// plugin.organise by device: (favourite, hidden, folder).
    pub organised: BTreeMap<String, (bool, bool, String)>,
    pub reference: Option<f64>,
    pub hw: BTreeMap<String, FHw>,
    pub format: BTreeMap<String, String>,
    pub pan: BTreeMap<String, FPan>,
    /// center dB, surround dB, keep LFE, LFE dB (None: the defaults).
    pub downmix: Option<(f64, f64, bool, f64)>,
    /// The release: (id, source, title, processing, fade in, fade out, gap).
    pub songs: Vec<(String, String, String, String, i64, i64, i64)>,
    pub next_song: u64,
    pub session: FW11Session,
}

/// Commands this module answers that the engine does not journal.
pub const NOT_JOURNALLED: &[&str] = &["transport.low_latency", "monitor.control_room", "mastering.run", "render.realtime"];
/// Preferences kept in the configuration file: one undo step, but the project is not modified.
pub const PREFERENCES: &[&str] = &["plugin.prefer_format", "plugin.organise", "transport.midi_options", "meter.set_reference"];

fn bad(m: impl Into<String>) -> (&'static str, String) {
    ("invalid_args", m.into())
}

fn channel(p: &FProject, a: &Value) -> Result<String, (&'static str, String)> {
    let c = a["channel"].as_str().ok_or(bad("'channel' is required"))?;
    if p.channels.iter().any(|x| x.id == c) {
        Ok(c.to_string())
    } else {
        Err(("not_found", format!("no mixer channel {c} (the mixer has {})", p.channels.len())))
    }
}

fn master_id(p: &FProject) -> String {
    p.channels.iter().find(|c| c.master).map_or("ch-0".into(), |c| c.id.clone())
}

/// The surround formats `mixer.channel_format` takes (its schema's enum, named first).
pub fn formats() -> Vec<String> {
    let mut v: Vec<String> = ["stereo", "lcr", "quad", "5.1", "7.1", "mono"].iter().map(|s| s.to_string()).collect();
    v.extend((2..=64).map(|n| format!("discrete-{n}")));
    v
}

fn roles(f: &str) -> Vec<&'static str> {
    match f {
        "lcr" => vec!["L", "R", "C"],
        "quad" => vec!["L", "R", "Ls", "Rs"],
        "5.1" => vec!["L", "R", "C", "LFE", "Ls", "Rs"],
        "7.1" => vec!["L", "R", "C", "LFE", "Lrs", "Rrs", "Ls", "Rs"],
        "mono" => vec!["M"],
        _ => vec!["L", "R"],
    }
}

fn downmix(w: &FW11) -> Value {
    let (c, s, lfe, l) = w.downmix.unwrap_or((-3.0103, -3.0103, false, 0.0));
    let g = |db: f64| 10f64.powf(db / 20.0);
    json!({"center_db": c, "center_gain": g(c), "surround_db": s, "surround_gain": g(s), "lfe": lfe, "lfe_db": l})
}

fn surround_ch(p: &FProject, id: &str) -> Value {
    let f = p.w11.format.get(id).cloned().unwrap_or_else(|| "stereo".into());
    let pan = p.w11.pan.get(id).cloned().unwrap_or_default();
    let name = p.channels.iter().find(|c| c.id == id).map_or(String::new(), |c| c.name.clone());
    let r = roles(&f);
    json!({"channel": id, "name": name, "format": f, "channels": r.len(), "channel_roles": r, "speakers": r, "discrete": f.starts_with("discrete"),
        "pan": {"enabled": pan.on, "x": pan.x, "y": pan.y, "lfe": pan.lfe, "spread": pan.spread}, "surround_sends": []})
}

fn io(label: &str, ch: &str, status: &str) -> Value {
    json!({"available": status == "ok" || status == "stereo_bus", "channels": ch, "label": label, "status": status})
}

fn hw_ch(p: &FProject, id: &str) -> Value {
    let h = p.w11.hw.get(id).cloned().unwrap_or_else(|| FHw { mix: 1.0, ping: "idle".into(), ..Default::default() });
    let name = p.channels.iter().find(|c| c.id == id).map_or(String::new(), |c| c.name.clone());
    // As the engine on a stereo device (the Dummy device has outputs 1/2 only).
    let out = if h.output.is_empty() { json!({"available": false, "channels": "none", "default": true, "label": "none", "status": "none"}) } else {
        let st = if h.output == "1/2" { "ok" } else { "stereo_backend" };
        let mut o = io(&h.output, &h.output, st);
        o["default"] = json!(false);
        o
    };
    let send = if h.send.is_empty() { io("Out 1/2", "1/2", "ok") } else { io(&h.send, &h.send, if h.send == "1/2" { "ok" } else { "stereo_backend" }) };
    let ret = if h.ret.is_empty() { io("In 1/2", "1/2", "stereo_bus") } else { io(&h.ret, &h.ret, if h.ret == "1/2" { "stereo_bus" } else { "beyond_device" }) };
    json!({"channel": id, "name": name, "cue_sends": [], "output": out,
        "insert": {"enabled": h.insert, "latency": h.latency.max(0), "latency_override": if h.latency != 0 { h.latency } else { -1 }, "measured": -1, "mix": h.mix, "ping": h.ping, "send": send, "return": ret}})
}

fn song_json(s: &(String, String, String, String, i64, i64, i64), i: usize, last: bool) -> Value {
    json!({"song": s.0, "index": i, "source": s.1, "title": s.2, "processing": s.3, "fade_in_ms": s.4, "fade_out_ms": s.5, "gap_ms": s.6, "gap_applies": !last, "exists": std::path::Path::new(&s.1).exists(),
        "file_name": std::path::Path::new(&s.1).file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default()})
}

fn sequence(p: &FProject) -> Value {
    let n = p.w11.songs.len();
    json!({"count": n, "document_type": "production", "max_songs": 512, "processing_names": ["none", "streaming-14", "streaming-16", "streaming-14-ceiling-2", "streaming-16-dynamics", "ebu-r128"],
        "songs": p.w11.songs.iter().enumerate().map(|(i, s)| song_json(s, i, i + 1 == n)).collect::<Vec<_>>()})
}

/// Channels whose tracks play an audio clip (the clips the masking analysis reads).
fn clips_into(p: &FProject, ch: &str) -> usize {
    let m = master_id(p);
    p.tracks.iter().filter(|t| t.channel.clone().unwrap_or_else(|| m.clone()) == ch)
        .map(|t| p.clips.iter().filter(|c| c.track == t.id && c.kind == "audio" && !c.muted).count()).sum()
}

fn masking(p: &FProject, a: &Value) -> Reply {
    let ids: Vec<String> = a["channels"].as_array().map(|v| v.iter().filter_map(|x| x.as_str().map(String::from)).collect()).unwrap_or_default();
    let mut uniq = ids.clone();
    uniq.sort();
    uniq.dedup();
    if uniq.len() < 2 || uniq.len() > 16 || uniq.len() != ids.len() {
        return Err(bad("'channels' names 2..16 different channels"));
    }
    for c in &ids {
        channel(p, &json!({"channel": c}))?;
    }
    let pr = |c: &str| a["priorities"][c].as_str().unwrap_or("middle").to_string();
    let rank = |s: &str| match s { "front" => 2, "back" => 0, _ => 1 };
    let chans: Vec<Value> = ids.iter().map(|c| json!({"channel": c, "clips": clips_into(p, c), "name": p.channels.iter().find(|x| &x.id == c).map_or("", |x| x.name.as_str()), "priority": pr(c), "unanalysed_tracks": []})).collect();
    let mut clashes = Vec::new();
    for (i, x) in ids.iter().enumerate() {
        for y in &ids[i + 1..] {
            if clips_into(p, x) == 0 || clips_into(p, y) == 0 {
                continue;
            }
            // Equal priority: the later (the fixture's quieter) channel is cut.
            let (target, keep, why) = match rank(&pr(x)).cmp(&rank(&pr(y))) {
                std::cmp::Ordering::Less => (x, y, "lower priority"),
                std::cmp::Ordering::Greater => (y, x, "lower priority"),
                std::cmp::Ordering::Equal => (y, x, "equal priority: the quieter channel in this range"),
            };
            clashes.push(json!({"a": x, "b": y, "a_db": -4.26, "b_db": -34.13, "low_hz": 378.3, "high_hz": 485.6, "centre_hz": 428.6, "cut_db": -6, "target": target, "protect": keep, "reason": why,
                "strip_eq": {"channel": target, "mid": -6, "mid_freq": 429}}));
        }
    }
    Ok(json!({"bands": 24, "low_hz": 40, "high_hz": 16000, "threshold_db": a["threshold_db"].as_f64().unwrap_or(12.0), "channels": chans, "clashes": clashes}))
}

fn mastering_state(p: &FProject) -> Value {
    let Some((state, dir, genre, target)) = &p.w11.session.master else {
        return json!({"state": "idle", "has_run": false, "last_run": null, "candidates": [], "files": [], "files_present": 0, "error": null, "session_empty": p.clips.is_empty()});
    };
    let names = ["streaming-14", "streaming-16", "streaming-14-ceiling-2", "streaming-16-dynamics", "ebu-r128"];
    let lufs = [-14.0, -16.0, -14.0, -16.0, -23.0];
    let cands: Vec<Value> = if state == "completed" { names.iter().enumerate().map(|(i, n)| json!({"name": n, "genre": genre, "delivery_target": target, "file": format!("{dir}/{:02}_{n}.wav", i + 1),
        "loudness_pass": true, "true_peak_pass": true, "metrics": {"lufs_i": lufs[i], "true_peak_dbtp": lufs[i] + 5.0, "crest_factor_db": 4.9, "short_term_max_lufs": lufs[i] + 0.1}})).collect() } else { Vec::new() };
    json!({"state": state, "has_run": state == "completed", "last_run": if state == "completed" { json!({"out_dir": dir, "candidates": cands.clone()}) } else { Value::Null }, "candidates": cands, "files": [], "files_present": 0, "error": null, "session_empty": false})
}

/// Reads (no journal step).
pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let w = &p.w11;
    let empty = a.as_object().is_none_or(|o| o.is_empty());
    Some(Ok(match cmd {
        "automation.switches" if empty => json!({"read": w.switches.0, "write": w.switches.1, "punched_writes": w.switches.2}),
        "automation.latency_compensation" if empty => json!({"enabled": w.latency_comp, "compensated_clips": 0, "largest_latency_frames": 0}),
        "transport.midi_options" if empty => json!({"chase": w.chase, "offset_ms": w.offset_ms}),
        "transport.groove" if empty => json!({"grid": if w.grid.is_empty() { "16th" } else { w.grid.as_str() }, "swing": w.swing}),
        "plugin.prefer_format" if empty => json!({"format": w.prefer}),
        "meter.set_reference" if empty => json!({"reference_dbfs": w.reference.unwrap_or(-18.0)}),
        "mixer.downmix_options" if empty => downmix(w),
        "meter.get_state" => {
            let armed = p.arr.console.armed;
            let live = w.session.live.clone().filter(|_| armed).unwrap_or_else(|| json!({"enabled": armed, "blocks_fed": 0, "integrated_lufs": null, "momentary_lufs": null, "short_term_lufs": null, "short_term_max_lufs": null, "true_peak_dbtp": null}));
            json!({"armed": armed, "live": live, "target": {"integrated_lufs": -23, "reference_dbfs": w.reference.unwrap_or(-18.0), "streaming_reference_lufs": -14, "tolerance_lu": 0.5, "true_peak_max_dbtp": -1}})
        }
        "plugin.organisation" => json!({"entries": w.organised.iter().map(|(k, v)| json!({"key": k, "favourite": v.0, "hidden": v.1, "folder": v.2})).collect::<Vec<_>>(), "folders": []}),
        "plugin.scan_cache_list" => {
            let q = &p.desk.devices.quarantine;
            let mut e = vec![json!({"path": "/plugins/libamplifier.so", "status": "has-descriptor", "name": "amplifier", "author": "Zene Studio", "error": ""})];
            e.extend(q.iter().map(|x| json!({"path": x.0, "status": "load-failed", "name": "", "author": "", "error": x.1})));
            json!({"count": e.len(), "load_failed_count": q.len(), "entries": e})
        }
        "project.locks" => json!({"tracks": [], "clips": []}),
        "project.subprojects" => json!({"count": 0, "subprojects": []}),
        "mastering.sequence_list" => sequence(p),
        "mastering.get_state" => mastering_state(p),
        "mixer.masking_report" => return Some(masking(p, a)),
        "mixer.hardware_get" => {
            let ids: Vec<String> = match a["channel"].as_str() { Some(_) => match channel(p, a) { Ok(c) => vec![c], Err(e) => return Some(Err(e)) }, None => p.channels.iter().map(|c| c.id.clone()).collect() };
            let cues: Vec<Value> = ["A", "B", "C", "D"].iter().map(|c| json!({"cue": c, "name": format!("Cue {c}"), "level": 1, "follow_listen": true, "output": {"available": false, "channels": "none", "label": "none", "status": "none"}})).collect();
            json!({"channels": ids.iter().map(|c| hw_ch(p, c)).collect::<Vec<_>>(), "cues": cues, "device_outputs": 2, "listen_to": "main"})
        }
        "mixer.surround_get" => {
            let ids: Vec<String> = match a["channel"].as_str() { Some(_) => match channel(p, a) { Ok(c) => vec![c], Err(e) => return Some(Err(e)) }, None => p.channels.iter().map(|c| c.id.clone()).collect() };
            json!({"channels": ids.iter().map(|c| surround_ch(p, c)).collect::<Vec<_>>(), "downmix": downmix(w), "formats": formats()})
        }
        // The fake measures nothing (no BS.1770 meter here): the real shape, readings null, said so.
        "meter.measure_file" => {
            let path = a["path"].as_str().unwrap_or("");
            if !std::path::Path::new(path).is_file() {
                return Some(Err(("not_found", format!("meter.measure_file: no file at {path}"))));
            }
            json!({"path": path, "measured": false, "integrated_lufs": null, "true_peak_dbtp": null, "short_term_max_lufs": null, "verdict": "NOT MEASURED", "note": "the fake engine measures no audio"})
        }
        "livecode.get_state" => json!({"count": 0, "schedules": [], "counters": {"fires": 0, "errors": 0}, "playing": false, "poll_ms": 25}),
        _ => return None,
    }))
}

fn set_bool(v: &Value, k: &str, cur: bool) -> bool {
    v[k].as_bool().unwrap_or(cur)
}

/// Edits: one undo step each unless `NOT_JOURNALLED`.
pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    Some(match cmd {
        "automation.switches" => {
            let s = p.w11.switches;
            p.w11.switches = (set_bool(a, "read", s.0), set_bool(a, "write", s.1), set_bool(a, "punched_writes", s.2));
            Ok(json!({"read": p.w11.switches.0, "write": p.w11.switches.1, "punched_writes": p.w11.switches.2}))
        }
        "automation.latency_compensation" => {
            p.w11.latency_comp = set_bool(a, "enabled", p.w11.latency_comp);
            Ok(json!({"enabled": p.w11.latency_comp, "compensated_clips": 0, "largest_latency_frames": 0}))
        }
        "transport.midi_options" => {
            p.w11.chase = set_bool(a, "chase", p.w11.chase);
            p.w11.offset_ms = a["offset_ms"].as_i64().unwrap_or(p.w11.offset_ms);
            Ok(json!({"chase": p.w11.chase, "offset_ms": p.w11.offset_ms}))
        }
        "transport.groove" => {
            let sw = a["swing"].as_f64().unwrap_or(p.w11.swing);
            if !(0.0..=0.75).contains(&sw) {
                return Some(Err(bad("'swing' is 0..0.75 of a grid step")));
            }
            p.w11.swing = sw;
            if let Some(g) = a["grid"].as_str() { p.w11.grid = g.into(); }
            Ok(json!({"grid": if p.w11.grid.is_empty() { "16th" } else { p.w11.grid.as_str() }, "swing": sw}))
        }
        "plugin.prefer_format" => {
            p.w11.prefer = a["format"].as_str().unwrap_or("").into();
            Ok(json!({"format": p.w11.prefer}))
        }
        "plugin.organise" => {
            let d = a["device"].as_str().or(a["key"].as_str()).unwrap_or("").to_string();
            if d.is_empty() {
                return Some(Err(bad("name the plug-in by 'device' or 'key'")));
            }
            let mut e = p.w11.organised.get(&d).cloned().unwrap_or_default();
            e = (set_bool(a, "favourite", e.0), set_bool(a, "hidden", e.1), a["folder"].as_str().map_or(e.2, String::from));
            p.w11.organised.insert(d.clone(), e.clone());
            Ok(json!({"device": d, "favourite": e.0, "hidden": e.1, "folder": e.2}))
        }
        "meter.set_reference" => {
            let v = a["dbfs"].as_f64().unwrap_or(-18.0);
            if !(-30.0..=0.0).contains(&v) {
                return Some(Err(bad("'dbfs' is -30..0")));
            }
            p.w11.reference = Some(v);
            Ok(json!({"reference_dbfs": v}))
        }
        "mixer.apply_masking_proposal" => return Some(apply_masking(p, a)),
        "mixer.hardware_output" | "mixer.hardware_insert" | "mixer.hardware_insert_ping" => return Some(hardware(p, cmd, a)),
        "mixer.channel_format" | "mixer.surround_pan" | "mixer.downmix_options" => return Some(surround(p, cmd, a)),
        "mastering.song_add" | "mastering.song_set" | "mastering.song_move" | "mastering.song_remove" => return Some(songs(p, cmd, a)),
        _ => return session(p, cmd, a),
    })
}

/// The commands the engine does not journal.
fn session(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let s = &mut p.w11.session;
    Some(match cmd {
        "transport.low_latency" => {
            s.low_latency = set_bool(a, "enabled", s.low_latency);
            Ok(json!({"enabled": s.low_latency, "bypassed": [], "instruments": [], "max_ms": 3, "scope": "armed"}))
        }
        "monitor.control_room" => {
            (s.dim, s.mono, s.cut) = (set_bool(a, "dim", s.dim), set_bool(a, "mono", s.mono), set_bool(a, "cut", s.cut));
            Ok(json!({"dim": s.dim, "mono": s.mono, "cut": s.cut, "dim_db": -20, "speaker": "A", "trims_db": [0, 0, 0]}))
        }
        "mastering.run" => {
            let dir = a["out_dir"].as_str().unwrap_or("").to_string();
            if !dir.starts_with('/') {
                return Some(Err(bad("'out_dir' must be an absolute folder")));
            }
            if s.master.as_ref().is_some_and(|m| m.0 == "running") {
                return Some(Err(("busy", "a mastering run is already in flight".into())));
            }
            s.master = Some(("running".into(), dir.clone(), a["genre"].clone(), a["delivery_target"].clone()));
            s.master_reads = 1;
            Ok(json!({"state": "running", "out_dir": dir, "genre": a["genre"], "delivery_target": a["delivery_target"], "poll": "mastering.get_state"}))
        }
        "render.realtime" => Err(("refused", "render.realtime: no hardware insert is on, so there is nothing to play through (an offline render, render.render, renders the dry signal)".into())),
        _ => return None,
    })
}

/// `mastering.get_state` after a run: the run completes on the next read (the fake renders nothing).
pub fn advance(p: &mut FProject) {
    let s = &mut p.w11.session;
    if let Some(m) = s.master.as_mut().filter(|m| m.0 == "running") {
        if s.master_reads == 0 { m.0 = "completed".into(); } else { s.master_reads -= 1; }
    }
}

fn apply_masking(p: &mut FProject, a: &Value) -> Reply {
    let e = a["strip_eq"].as_object().ok_or(bad("'strip_eq' must be an object"))?;
    let ch = channel(p, &Value::Object(e.clone()))?;
    let before = p.desk.eq.iter().find(|x| x.0 == ch).map_or([0.0, 0.0, 1000.0, 0.0], |x| x.1);
    let mut after = before;
    for (i, k) in ["low", "mid", "mid_freq", "high"].iter().enumerate() {
        if let Some(v) = e.get(*k).and_then(Value::as_f64) {
            let ok = if *k == "mid_freq" { (100.0..=10000.0).contains(&v) } else { (-18.0..=18.0).contains(&v) };
            if !ok {
                return Err(bad(format!("'{k}' is out of range")));
            }
            after[i] = v;
        }
    }
    let b = json!({"low": before[0], "mid": before[1], "mid_freq": before[2], "high": before[3]});
    let applied = after != before;
    p.desk.eq.retain(|x| x.0 != ch);
    p.desk.eq.push((ch.clone(), after));
    Ok(json!({"applied": applied, "before": b, "channel": ch, "low": after[0], "mid": after[1], "mid_freq": after[2], "high": after[3]}))
}

fn hardware(p: &mut FProject, cmd: &str, a: &Value) -> Reply {
    let ch = channel(p, a)?;
    let mut h = p.w11.hw.get(&ch).cloned().unwrap_or_else(|| FHw { mix: 1.0, ping: "idle".into(), ..Default::default() });
    match cmd {
        "mixer.hardware_output" => {
            let o = a["output"].as_str().ok_or(bad("'output' is required"))?;
            h.output = if o == "default" { String::new() } else { o.to_string() };
        }
        "mixer.hardware_insert" => {
            h.insert = set_bool(a, "enabled", h.insert);
            if let Some(s) = a["send"].as_str() { h.send = s.into(); }
            if let Some(r) = a["return"].as_str() { h.ret = r.into(); }
            h.mix = a["mix"].as_f64().unwrap_or(h.mix);
            h.latency = a["latency_frames"].as_i64().unwrap_or(h.latency);
        }
        _ if !h.insert => return Err(("refused", format!("{ch}'s hardware insert is off: switch it on before measuring its latency"))),
        _ => h.ping = "measuring".into(),
    }
    p.w11.hw.insert(ch.clone(), h);
    let v = hw_ch(p, &ch);
    Ok(if cmd == "mixer.hardware_output" { json!({"channel": ch, "output": v["output"]}) } else { let mut i = v["insert"].clone(); i["channel"] = json!(ch); i })
}

fn surround(p: &mut FProject, cmd: &str, a: &Value) -> Reply {
    if cmd == "mixer.downmix_options" {
        let (mut c, mut s, mut lfe, mut l) = if a["reset"] == true { (-3.0103, -3.0103, false, 0.0) } else { p.w11.downmix.unwrap_or((-3.0103, -3.0103, false, 0.0)) };
        c = a["center_db"].as_f64().unwrap_or(c);
        s = a["surround_db"].as_f64().unwrap_or(s);
        lfe = set_bool(a, "lfe", lfe);
        l = a["lfe_db"].as_f64().unwrap_or(l);
        p.w11.downmix = Some((c, s, lfe, l));
        return Ok(downmix(&p.w11));
    }
    let ch = channel(p, a)?;
    if cmd == "mixer.channel_format" {
        let f = a["format"].as_str().ok_or(bad("'format' is required"))?;
        if !formats().iter().any(|x| x == f) {
            return Err(bad(format!("unknown format '{f}'")));
        }
        p.w11.format.insert(ch.clone(), f.to_string());
    } else {
        let mut pan = p.w11.pan.get(&ch).cloned().unwrap_or_default();
        for (k, v) in [("x", &mut pan.x), ("y", &mut pan.y), ("lfe", &mut pan.lfe), ("spread", &mut pan.spread)] {
            if let Some(n) = a[k].as_f64() { *v = n; }
        }
        pan.on = a["enabled"].as_bool().unwrap_or(pan.on || a.get("x").is_some() || a.get("y").is_some());
        p.w11.pan.insert(ch.clone(), pan);
    }
    Ok(surround_ch(p, &ch))
}

fn songs(p: &mut FProject, cmd: &str, a: &Value) -> Reply {
    let w = &mut p.w11;
    if cmd == "mastering.song_add" {
        let src = a["source"].as_str().ok_or(bad("'source' is required"))?;
        if !std::path::Path::new(src).exists() {
            return Err(("not_found", format!("mastering.song_add: no audio file at {src}")));
        }
        w.next_song += 1;
        let id = format!("song-{}", w.next_song);
        let i = |k: &str| a[k].as_i64().unwrap_or(0);
        w.songs.push((id.clone(), src.into(), a["title"].as_str().unwrap_or("").into(), a["processing"].as_str().unwrap_or("none").into(), i("fade_in_ms"), i("fade_out_ms"), i("gap_ms")));
        return Ok(json!({"song": id, "source": src, "sequence": sequence(p)}));
    }
    let id = a["song"].as_str().ok_or(bad("'song' is required"))?.to_string();
    let at = w.songs.iter().position(|s| s.0 == id).ok_or(("not_found", format!("no song {id} in the release")))?;
    match cmd {
        "mastering.song_remove" => { w.songs.remove(at); }
        "mastering.song_move" => {
            let s = w.songs.remove(at);
            let to = (a["to"].as_i64().unwrap_or(0).max(0) as usize).min(w.songs.len());
            w.songs.insert(to, s);
        }
        _ => {
            let s = &mut w.songs[at];
            if let Some(t) = a["title"].as_str() { s.2 = t.into(); }
            if let Some(t) = a["processing"].as_str() { s.3 = t.into(); }
            for (k, v) in [("fade_in_ms", &mut s.4), ("fade_out_ms", &mut s.5), ("gap_ms", &mut s.6)] {
                if let Some(n) = a[k].as_i64() { *v = n; }
            }
        }
    }
    Ok(json!({"song": id, "sequence": sequence(p)}))
}
