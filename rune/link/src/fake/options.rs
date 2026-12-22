//! The fake engine's device options and track extras of wave 3 (W9), as measured on the real engine
//! (`0.4.0-alpha.8831`, W9 probes p28-p31 in the W9 scratch folder):
//!
//! - `plugin.options {target, plugin}` reports an effect's `keep_running`, `generic_editor`,
//!   `latency_override` (-1: its own; the schema's -1..1048576), `editor_scale` (0.5..3, refused
//!   outside), its `aliases` and `folded`; with a setting it sets it (one undo step). An instrument
//!   (`inst`) is refused.
//! - `plugin.param_rename` gives a parameter (by `index` or `name`) an alias; an empty alias removes
//!   it; the reply is the options.
//! - `plugin.impulse_load` is a Convolution Reverb's (any other device is refused), the file must
//!   exist; `plugin.record` / `plugin.recorder_land` are a Recorder's: recording makes no undo step
//!   and does not modify the project, landing the take adds an audio track (one step) and is refused
//!   while there is no take.
//! - `track.set_delay {track}` reports an instrument track's note delay, with `delay_ms` (0..500)
//!   sets it; a sample track is refused.
//! - `plugin.open_file` opens a file in the track's instrument: the Audio File Processor takes audio
//!   files (and its track takes the file's name), any other fake instrument refuses the extension;
//!   the path must exist.
//!
//! Not mirrored: the real engine records no undo step for a setting that changes nothing (the same
//! option or alias again); the fake records one.

use serde_json::{Value, json};

use super::project::{FProject, Reply};

#[derive(Clone, Debug, PartialEq)]
pub struct FOptions {
    /// `target/plugin`.
    pub key: String,
    pub keep_running: bool,
    pub generic_editor: bool,
    pub latency_override: i64,
    pub editor_scale: f64,
    pub aliases: Vec<(String, String)>,
    pub impulse: String,
    pub recording: bool,
    pub take: String,
}

impl FOptions {
    fn new(key: &str) -> FOptions {
        FOptions { key: key.into(), keep_running: false, generic_editor: false, latency_override: -1, editor_scale: 1.0, aliases: Vec::new(), impulse: String::new(), recording: false, take: String::new() }
    }
}

fn bad(m: String) -> (&'static str, String) {
    ("invalid_args", m)
}

fn s(a: &Value, k: &str) -> String {
    a[k].as_str().unwrap_or("").to_string()
}

/// The device a command addresses: (key, plug-in name, parameter names), or the engine's refusal.
fn device(p: &FProject, a: &Value) -> Result<(String, String, Vec<String>), (&'static str, String)> {
    let (t, id) = (s(a, "target"), s(a, "plugin"));
    if id == "inst" {
        return Err(bad("'inst' is an instrument, not an effect: it has no unload or bypass. Read it with dsp.get_state, address its parameters with plugin.param_get / plugin.param_set and save it with plugin.preset_save / plugin.state_save".into()));
    }
    let chain = p.chains.get(&t).map(Vec::as_slice).unwrap_or(&[]);
    let d = chain.iter().find(|d| d.id == id).ok_or(("not_found", format!("no device {id} on {t} (its own chain carries {})", chain.len())))?;
    Ok((format!("{t}/{id}"), d.plugin.clone(), d.params.iter().map(|x| x.name.clone()).collect()))
}

fn of<'a>(p: &'a FProject, key: &str) -> Option<&'a FOptions> {
    p.desk.devices.rackx.options.iter().find(|o| o.key == key)
}

fn of_mut<'a>(p: &'a mut FProject, key: &str) -> &'a mut FOptions {
    let list = &mut p.desk.devices.rackx.options;
    if !list.iter().any(|o| o.key == key) {
        list.push(FOptions::new(key));
    }
    list.iter_mut().find(|o| o.key == key).unwrap()
}

fn report(p: &FProject, a: &Value, key: &str) -> Value {
    let o = of(p, key).cloned().unwrap_or_else(|| FOptions::new(key));
    let aliases: serde_json::Map<String, Value> = o.aliases.iter().map(|(n, al)| (n.clone(), json!(al))).collect();
    json!({"target": a["target"], "plugin": a["plugin"], "aliases": aliases, "editor_scale": o.editor_scale, "folded": p.desk.devices.rackx.folded.contains(&key.to_string()),
        "generic_editor": o.generic_editor, "keep_running": o.keep_running, "latency_override": o.latency_override})
}

/// The alias of parameter `name` of the device `target/plugin` (empty: none).
pub fn alias(p: &FProject, target: &str, plugin: &str, name: &str) -> String {
    of(p, &format!("{target}/{plugin}")).and_then(|o| o.aliases.iter().find(|x| x.0 == name)).map(|x| x.1.clone()).unwrap_or_default()
}

const SETTINGS: &[&str] = &["keep_running", "generic_editor", "latency_override", "editor_scale"];

fn delay(p: &FProject, a: &Value) -> Result<(String, i64), (&'static str, String)> {
    let t = s(a, "track");
    let tr = p.tracks.iter().find(|x| x.id == t).ok_or(("not_found", format!("no track '{t}'")))?;
    if tr.kind != "instrument" {
        return Err(bad("'track' is an instrument track".into()));
    }
    Ok((t.clone(), p.desk.devices.rackx.delays.iter().find(|d| d.0 == t).map_or(0, |d| d.1)))
}

pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    Some(match cmd {
        "plugin.options" if !SETTINGS.iter().any(|k| a.get(*k).is_some()) => device(p, a).map(|(key, _, _)| report(p, a, &key)),
        "track.set_delay" if a.get("delay_ms").is_none() => delay(p, a).map(|(t, ms)| json!({"track": t, "delay_ms": ms})),
        _ => return None,
    })
}

pub fn file_ok(path: &str) -> bool {
    super::net::absolute(path) && !path.starts_with("/nope")
}

fn record(p: &mut FProject, cmd: &str, a: &Value) -> Reply {
    let (key, plugin, _) = device(p, a)?;
    if plugin != "insertrecorder" {
        return Err(("refused", format!("{} is not a Recorder", s(a, "plugin"))));
    }
    if cmd == "plugin.recorder_land" {
        let take = of(p, &key).map(|o| o.take.clone()).filter(|t| !t.is_empty()).ok_or(("not_found", "the Recorder has no take on disk".to_string()))?;
        let id = p.add_track("sample", "take");
        return Ok(json!({"take": take, "track": id}));
    }
    let o = of_mut(p, &key);
    let on = a["on"].as_bool().unwrap_or(!o.recording);
    if on {
        o.take = a["file"].as_str().map(String::from).unwrap_or_else(|| "/fake/Recordings/take.wav".into());
    }
    o.recording = on;
    Ok(json!({"dropped": 0, "frames": 0, "plugin": a["plugin"], "recording": on, "take": o.take, "target": a["target"]}))
}

fn options(p: &mut FProject, a: &Value) -> Reply {
    let (key, _, _) = device(p, a)?;
    if let Some(z) = a["editor_scale"].as_f64() {
        if !(0.5..=3.0).contains(&z) {
            return Err(bad("'editor_scale' is a zoom between 0.5 and 3".into()));
        }
    }
    if let Some(l) = a["latency_override"].as_i64() {
        if l < -1 {
            return Err(bad(format!("latency_override: {l} is below the minimum -1")));
        }
        if l > 1048576 {
            return Err(bad(format!("latency_override: {l} is above the maximum 1048576")));
        }
    }
    let o = of_mut(p, &key);
    if let Some(v) = a["keep_running"].as_bool() { o.keep_running = v; }
    if let Some(v) = a["generic_editor"].as_bool() { o.generic_editor = v; }
    if let Some(v) = a["latency_override"].as_i64() { o.latency_override = v; }
    if let Some(v) = a["editor_scale"].as_f64() { o.editor_scale = v; }
    Ok(report(p, a, &key))
}

fn rename(p: &mut FProject, a: &Value) -> Reply {
    let (key, _, names) = device(p, a)?;
    let name = match (a["index"].as_i64(), a["name"].as_str()) {
        (Some(i), _) => names.get(i as usize).cloned().ok_or(("not_found", format!("no parameter index {i} on this device (it has {} parameters)", names.len())))?,
        (None, Some(n)) => names.iter().find(|x| x.as_str() == n).cloned().ok_or(("not_found", format!("no parameter '{n}' on this device")))?,
        (None, None) => return Err(bad("name the parameter by 'name' or 'index'".into())),
    };
    let al = s(a, "alias");
    let o = of_mut(p, &key);
    o.aliases.retain(|x| x.0 != name);
    if !al.is_empty() {
        o.aliases.push((name, al));
    }
    Ok(report(p, a, &key))
}

fn open_file(p: &mut FProject, a: &Value) -> Reply {
    let (t, path) = (s(a, "target"), s(a, "path"));
    // W15, measured on the real engine (0.4.0-alpha.8838): the target is resolved first, then the path
    // is checked, then whether the target's instrument opens such a file (a sample track, a channel
    // and an instrument that opens no files all get the same refusal).
    if t.starts_with("trk-") && !p.tracks.iter().any(|x| x.id == t) {
        return Err(("not_found", format!("no track {t} (the song has {})", p.tracks.len())));
    }
    if !file_ok(&path) {
        return Err(bad("'path' must be an absolute path to an existing file".into()));
    }
    let ext = path.rsplit_once('.').map_or("", |x| x.1).to_lowercase();
    // W19: an effect by its id; one of a parallel chain is found on its channel too, without `chain`.
    let id = s(a, "plugin");
    if !id.is_empty() && id != "inst" {
        let own = p.chains.get(&t).map_or(0, |c| c.len());
        let Some(d) = p.chains.get_mut(&t).and_then(|c| c.iter_mut().find(|d| d.id == id)) else {
            return Err(("not_found", format!("no device {id} on {t} (its own chain carries {own})")));
        };
        if d.plugin != "neuralamp" || ext != "nam" {
            return Err(("refused", format!("the device {id} does not open .{ext} files")));
        }
        d.model = Some((path.clone(), std::time::Instant::now()));
        return Ok(json!({"device_plugin": "neuralamp", "path": path, "plugin": id, "target": t}));
    }
    let Some(i) = p.instruments.get(&t).filter(|i| i.plugin == "audiofileprocessor" && ["wav", "ogg", "flac", "aif", "aiff", "mp3"].contains(&ext.as_str())) else {
        return Err(("refused", format!("the instrument on {t} does not open .{ext} files")));
    };
    let plugin = i.plugin.clone();
    // As the engine: the track takes the file's name.
    let stem = path.rsplit('/').next().unwrap_or("").rsplit_once('.').map_or("", |x| x.0).to_string();
    if let Some(tr) = p.tracks.iter_mut().find(|x| x.id == t) {
        tr.name = stem;
    }
    let files = &mut p.desk.devices.rackx.files;
    files.retain(|f| f.0 != t);
    files.push((t.clone(), path.clone()));
    Ok(json!({"device_plugin": plugin, "path": path, "plugin": "inst", "target": t}))
}

pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    Some(match cmd {
        "plugin.options" => options(p, a),
        "plugin.param_rename" => rename(p, a),
        "plugin.record" | "plugin.recorder_land" => record(p, cmd, a),
        "plugin.impulse_load" => device(p, a).and_then(|(key, plugin, _)| {
            if plugin != "convolutionreverb" {
                return Err(("refused", format!("{} is not a Convolution Reverb", s(a, "plugin"))));
            }
            let path = s(a, "path");
            if !file_ok(&path) {
                return Err(("not_found", format!("no such file: {path}")));
            }
            of_mut(p, &key).impulse = path.clone();
            Ok(json!({"impulse": path, "plugin": a["plugin"], "target": a["target"]}))
        }),
        "plugin.open_file" => open_file(p, a),
        "track.set_delay" => delay(p, a).and_then(|(t, _)| {
            let ms = a["delay_ms"].as_i64().unwrap_or(0);
            if ms > 500 {
                return Err(bad(format!("delay_ms: {ms} is above the maximum 500")));
            }
            if ms < 0 {
                return Err(bad(format!("delay_ms: {ms} is below the minimum 0")));
            }
            let d = &mut p.desk.devices.rackx.delays;
            d.retain(|x| x.0 != t);
            d.push((t.clone(), ms));
            Ok(json!({"track": t, "delay_ms": ms}))
        }),
        _ => return None,
    })
}
