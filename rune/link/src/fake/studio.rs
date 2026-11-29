//! The fake engine's wave-3 W12 surface: the live-code schedule clock (`livecode.*`), the theme's colour
//! roles (`theme.*`), the launcher's controller bindings (`session.bind*`), automation ramps and switches,
//! per-sample modulation, MPE input, plug-in folders and the script memory budget (journalled, in
//! [`FStudio`]); and the runtime state that is never journalled (in [`FStudioRt`]): the OSC server,
//! the collaboration session, Ableton Link, the MIDI clock and the Mackie Control surface.
//!
//! Shapes, words and undo behaviour are the real engine's, measured on `0.4.0-alpha.8831` in a sandbox
//! (probes in the W12 scratch directory: `shapes.py`, `shapes2.py`, `shapes3.py`, `undo_tops.py`).
//! Measured: `livecode.schedule`/`unschedule` and `script.set_memory_budget` are undone by one
//! `control.undo` (the engine's `control.undo_depth` does not count them; this fake does);
//! `theme.set_token`, `theme.import`, `session.bind*`/`unbind*`, `device.mpe_set`, `plugin.paths_set`,
//! `automation.switches` (with arguments) and an `automation.ramp_set` that changes the mode are one
//! step each; a call that changes nothing (`theme.reset` with no override, `device.mpe_set` to the
//! state it has, a ramp mode it already has) is none; `osc.*`, `collab.*` and `surface.mcu_*` are not
//! steps. NOT measured on a real engine (they would reach beyond this machine or a MIDI device):
//! `link.*` (multicast discovery), `collab.host`/`join` (a TCP port on every interface and a router
//! mapping), `clock.master_set`/`slave_set` and `surface.mcu_connect` (MIDI ports): their shapes are
//! taken from the engine's source (`ControlCommandsLink.cpp`, `CollabSession.cpp`,
//! `ControlCommandsSurface*.cpp`) and their undo class from its reversibility table (`link.*` and
//! `clock.*` are journalled there). The fake contacts nothing.

use std::collections::BTreeMap;

use serde_json::{Value, json};

use super::project::{FProject, Reply};

/// The engine's colour roles and the dark palette's colours (theme.export on `0.4.0-alpha.8831`).
pub const ROLES: &[(&str, &str)] = &[
    ("accent", "#2fc9b5"), ("accentHover", "#5ad8c7"), ("base", "#101114"), ("clipAutomation", "#9a7aea"), ("clipMidi", "#2fc9b5"), ("clipPattern", "#e6b34a"),
    ("clipSample", "#4a90e2"), ("control", "#292d33"), ("controlHover", "#33383f"), ("focusRing", "#7ab4ff"), ("gridBar", "#4a5059"), ("gridBeat", "#31353c"),
    ("gridStep", "#23262b"), ("keyBlackRow", "#16181b"), ("keyWhiteRow", "#1c1f23"), ("meterHigh", "#ff5468"), ("meterLow", "#4fd98a"), ("meterMid", "#ffc24d"),
    ("panel", "#17191d"), ("play", "#4fd98a"), ("playhead", "#f2f4f7"), ("raised", "#1f2227"), ("record", "#ff5468"), ("scaleRow", "#1d2b2a"),
    ("selected", "#3b4149"), ("separator", "#2a2e34"), ("text", "#eceef1"), ("textDisabled", "#6a707a"), ("textMuted", "#a8afb9"), ("textOnAccent", "#0a0b0d"), ("warning", "#ffc24d"),
];

const NOTE: &str = "Saved. The interface keeps its current look until Zene Studio is restarted; the change applies from the next start.";

/// One scheduled Lua script.
#[derive(Clone, Debug, PartialEq)]
pub struct FSched {
    pub id: String,
    pub hook: String,
    pub budget: i64,
    pub source: String,
}

/// Journalled W12 state (with the project's journal, as the engine's undo stack holds it).
#[derive(Clone, Debug, PartialEq)]
pub struct FStudio {
    /// The answer of an update check made earlier in the session, for a test to place (the fake never
    /// makes a request): `app.update_check_get` reports it as its `result` while checks are allowed.
    pub update_result: Option<Value>,
    pub live: Vec<FSched>,
    pub live_next: u32,
    pub theme: BTreeMap<String, String>,
    pub binds: Vec<Value>,
    pub cmd_binds: Vec<Value>,
    /// read, write, punched_writes
    pub switches: (bool, bool, bool),
    /// Explicit ramp modes by (track, parameter).
    pub ramps: BTreeMap<(String, String), String>,
    pub mpe: bool,
    pub paths: BTreeMap<String, Vec<String>>,
    pub memory: i64,
    /// Per-sample route switches by (modulator, target index).
    pub per_sample: BTreeMap<(String, i64), bool>,
    /// Link: enabled, quantum, start/stop sync, session tempo.
    pub link: (bool, i64, bool, f64),
    /// MIDI clock: master (enabled, port), slave (enabled, follow tempo, source port, drift bound).
    pub master: (bool, String),
    pub slave: (bool, bool, String, i64),
}

impl Default for FStudio {
    fn default() -> Self {
        FStudio { update_result: None, live: Vec::new(), live_next: 1, theme: BTreeMap::new(), binds: Vec::new(), cmd_binds: Vec::new(), switches: (true, true, false), ramps: BTreeMap::new(), mpe: false,
            paths: BTreeMap::new(), memory: 67_108_864, per_sample: BTreeMap::new(), link: (false, 4, false, 120.0), master: (false, String::new()), slave: (false, false, String::new(), 10) }
    }
}

/// Runtime W12 state: never journalled, never saved.
#[derive(Clone, Debug, Default)]
pub struct FStudioRt {
    /// The OSC server: (address, port, scope).
    pub osc: Option<(String, i64, String)>,
    pub osc_ports: i64,
    /// The collaboration session: "idle", "hosting" or "joined"; name, port, peers (id, name, role).
    pub collab: String,
    pub collab_name: String,
    pub collab_port: i64,
    pub peers: Vec<(i64, String, String)>,
    pub notice: String,
    /// The Mackie Control surface: (input, output, bank).
    pub mcu: Option<(String, String, i64)>,
    /// The launcher's controller input (`session.bindings_connect`).
    pub controller: Option<String>,
}

/// The MIDI ports a sandboxed engine reports (ALSA's system ports and Midi Through; measured).
pub const MIDI_IN: &[&str] = &["0:0 System:Timer", "0:1 System:Announce", "14:0 Midi Through:Midi Through Port-0"];
pub const MIDI_OUT: &[&str] = &["14:0 Midi Through:Midi Through Port-0"];

fn colors(s: &FStudio) -> Vec<Value> {
    ROLES.iter().map(|(n, c)| match s.theme.get(*n) {
        Some(o) => json!({"name": n, "color": o, "overridden": true}),
        None => json!({"name": n, "color": c, "overridden": false}),
    }).collect()
}

fn theme_json(s: &FStudio) -> Value {
    json!({"applies": "next_start", "applies_note": NOTE, "colors": colors(s), "contrast_failures": [], "overrides": s.theme, "palette": "dark", "restart_pending": false, "restart_required": true})
}

fn hex(c: &str) -> Option<[f64; 3]> {
    let h = c.strip_prefix('#').filter(|h| h.len() == 6)?;
    let v = u32::from_str_radix(h, 16).ok()?;
    Some([(v >> 16) as f64, ((v >> 8) & 255) as f64, (v & 255) as f64])
}

fn luminance(c: [f64; 3]) -> f64 {
    let l = |x: f64| {
        let x = x / 255.0;
        if x <= 0.03928 { x / 12.92 } else { ((x + 0.055) / 1.055).powf(2.4) }
    };
    0.2126 * l(c[0]) + 0.7152 * l(c[1]) + 0.0722 * l(c[2])
}

fn ratio(a: &str, b: &str) -> f64 {
    let (Some(a), Some(b)) = (hex(a), hex(b)) else { return 21.0 };
    let (x, y) = (luminance(a) + 0.05, luminance(b) + 0.05);
    if x > y { x / y } else { y / x }
}

/// A subset of the engine's declared text/surface pairs (the fake checks these; the engine has more).
const PAIRS: &[(&str, &str, &str, f64)] = &[("text on base", "text", "base", 4.5), ("text on panel", "text", "panel", 4.5), ("accent text on panel", "accent", "panel", 4.5), ("text on accent", "textOnAccent", "accent", 4.5)];

fn color_of(over: &BTreeMap<String, String>, role: &str) -> String {
    over.get(role).cloned().unwrap_or_else(|| ROLES.iter().find(|r| r.0 == role).map(|r| r.1.to_string()).unwrap_or_default())
}

/// The engine's contrast refusal, in its words, for the pairs a change breaks.
fn contrast(before: &BTreeMap<String, String>, after: &BTreeMap<String, String>) -> Result<(), (&'static str, String)> {
    let bad: Vec<String> = PAIRS.iter().filter_map(|(name, fg, bg, need)| {
        let r = ratio(&color_of(after, fg), &color_of(after, bg));
        (r < *need && ratio(&color_of(before, fg), &color_of(before, bg)) >= *need).then(|| format!("'{name}' {r:.2}:1 ({} on {}, needs {need}:1)", color_of(after, fg), color_of(after, bg)))
    }).collect();
    if bad.is_empty() {
        return Ok(());
    }
    Err(("refused", format!("this change puts text or a control below WCAG AA contrast: {}. Choose another colour, or pass allow_low_contrast true ('Allow low contrast') to keep it anyway", bad.join("; "))))
}

fn live_json(s: &FStudio) -> Value {
    let list: Vec<Value> = s.live.iter().map(|x| json!({"budget": x.budget, "budget_exceeded": 0, "errors": 0, "fires": 0, "hook": x.hook, "id": x.id, "last_error": "", "last_error_kind": "", "last_fire_ticks": -1, "source_bytes": x.source.len()})).collect();
    json!({"count": list.len(), "counters": {"budget_exceeded": 0, "busy_skips": 0, "coalesced": 0, "errors": 0, "fires": 0, "regrids": 0}, "next_bar_ticks": 0, "next_beat_ticks": 0, "playing": false, "poll_ms": 25, "position_ticks": 0, "schedules": list, "ticks_per_bar": 0, "ticks_per_beat": 0})
}

fn link_json(s: &FStudio) -> Value {
    let (on, q, ss, tempo) = s.link;
    json!({"enabled": on, "model": "ableton-link", "peer_count": 0, "peers": [], "quantum": q, "quantum_choices": [1, 4, 64], "start_stop_sync": ss, "session_tempo": tempo, "tempo_is_local": true,
        "beat": 0.0, "phase_beats": 0.0, "engine_tempo": tempo, "engine_phase_beats": 0.0, "phase_error_beats": 0.0, "transport": {"available": true, "reason": ""}})
}

fn clock_json(s: &FStudio, tempo: i64) -> Value {
    let (m_on, m_port) = (&s.master.0, &s.master.1);
    let (s_on, follow, src, drift) = (&s.slave.0, &s.slave.1, &s.slave.2, &s.slave.3);
    json!({"last_pulse_age_ms": -1, "lock_timeout_ms": 500, "mtc": "absent", "pulses_per_quarter": 24, "tempo": tempo, "ticks_per_beat": 12, "ticks_per_pulse": 2,
        "master": {"emitted": {"clock": 0, "continue": 0, "song_position": 0, "start": 0, "stop": 0, "time_code": 0}, "emitted_total": 0, "enabled": m_on, "last_emitted": "", "last_emitted_ticks": 0, "monitor": [], "period_ms": 5.8, "port": m_port, "port_ready": !m_port.is_empty()},
        "slave": {"drift_bound_ms": drift, "drift_ms": 0, "enabled": s_on, "follow_tempo": follow, "ignored": 0, "interval_ms": 0, "locked": false, "messages": {"clock": 0, "continue": 0, "song_position": 0, "start": 0, "stop": 0, "time_code": 0}, "pulses": 0, "song_position": -1, "source_port": src, "tempo_bpm": 0, "tempo_error_bound_bpm": 0, "time_code": -1, "window_ms": 0}})
}

fn ramp_entries(p: &FProject) -> Vec<Value> {
    let st = super::arrange::read(p, "automation.get_state", &json!({"automated_only": true})).and_then(Result::ok).unwrap_or_default();
    let mut out = Vec::new();
    for t in st["tracks"].as_array().into_iter().flatten() {
        let track = t["id"].as_str().unwrap_or("").to_string();
        for x in t["parameters"].as_array().into_iter().flatten().filter(|x| x["automated"] == true) {
            let param = x["id"].as_str().unwrap_or("").to_string();
            let set = p.w12.ramps.get(&(track.clone(), param.clone()));
            out.push(json!({"track": track, "parameter": param, "clip": format!("{}>>{}", t["name"].as_str().unwrap_or(""), x["name"].as_str().unwrap_or("")), "clip_type": "automationclip",
                "mode": set.map_or("block", |m| m.as_str()), "mode_source": if set.is_some() { "explicit" } else { "default" }, "frames": 0, "knots": 0, "moves_inside_block": false, "ramp_live": false, "refused_knots": 0}));
        }
    }
    out
}

fn paths_json(s: &FStudio, format: &str) -> Value {
    json!({"format": format, "dirs": s.paths.get(format).cloned().unwrap_or_default(), "defaults": [format!("/fake/home/.{format}")], "searched": [], "applies": if format == "lv2" { "next_start" } else { "rescan" }})
}

/// Reads of the journalled W12 state.
pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let s = &p.w12;
    Some(Ok(match cmd {
        "livecode.get_state" => live_json(s),
        "livecode.get_source" => {
            let id = a["id"].as_str().unwrap_or("");
            let Some(x) = s.live.iter().find(|x| x.id == id) else { return Some(Err(("not_found", format!("no scheduled script '{id}'")))) };
            json!({"budget": x.budget, "hook": x.hook, "id": x.id, "source": x.source, "source_bytes": x.source.len()})
        }
        "theme.get" => theme_json(s),
        "theme.export" => {
            let file = a["file"].as_str().unwrap_or("");
            let colours: serde_json::Map<String, Value> = colors(s).iter().map(|c| (c["name"].as_str().unwrap_or("").to_string(), c["color"].clone())).collect();
            let text = serde_json::to_string_pretty(&json!({"colors": colours, "format": "zene-theme", "palette": "dark"})).unwrap_or_default();
            if let Err(e) = std::fs::write(file, text) {
                return Some(Err(("io", format!("cannot write '{file}': {e}"))));
            }
            json!({"colors": ROLES.len(), "file": file})
        }
        "session.bindings" => json!({"bindings": s.binds, "connected": false, "learning": {}}),
        "session.command_bindings" => {
            let targets: Vec<Value> = s.cmd_binds.iter().map(|b| {
                let mut t = b.clone();
                let (kind, name) = if b["workflow"].is_string() { ("workflow", b["workflow"].clone()) } else { ("command", b["command"].clone()) };
                t["target"] = json!(kind);
                t["name"] = name;
                t["resolved"] = json!(true);
                t
            }).collect();
            json!({"bindings": s.cmd_binds, "connected": false, "targets": targets, "workflow_scope": "shared", "workflows": []})
        }
        "automation.ramp_get" => {
            let list = ramp_entries(p);
            json!({"count": list.len(), "live_ramp_count": 0, "parameters": list, "ramp_capacity": 32, "sample_accurate_count": 0, "unaddressable_object_count": 0})
        }
        "automation.switches" if a.as_object().is_none_or(|o| o.is_empty()) => json!({"read": s.switches.0, "write": s.switches.1, "punched_writes": s.switches.2}),
        "device.mpe_get_state" => json!({"enabled": s.mpe, "axes": {"pitch": true, "pressure": true, "timbre": true}, "channels": 16, "default_bend_range_semitones": 48, "applies_to": "incoming MIDI; the input path is exactly what it was before MPE existed while this is off"}),
        "plugin.paths_get" => {
            let all: Vec<Value> = ["vst3", "clap", "lv2"].iter().map(|f| paths_json(s, f)).collect();
            json!({"formats": all})
        }
        "meter.speak" => {
            let ch = a["channel"].as_str().unwrap_or("");
            let Some(c) = p.channels.iter().find(|c| c.id == ch) else { return Some(Err(("not_found", format!("no mixer channel {ch} (the mixer has {})", p.channels.len())))) };
            json!({"channel": ch, "name": c.name, "peak_db": -120, "master_lufs": null, "master_lufs_available": false, "tap_armed": false,
                "spoken": format!("Channel {} peak -120.0 dBFS. Master short-term loudness unavailable: the master loudness tap is not armed.", c.name)})
        }
        "link.get_state" => link_json(s),
        "clock.get_state" => clock_json(s, p.tempo),
        _ => return None,
    }))
}

fn bind_key(b: &Value) -> (i64, i64) {
    (b["key"].as_i64().unwrap_or(-1), b["channel"].as_i64().unwrap_or(-1))
}

fn bind(s: &mut FStudio, a: &Value) -> Reply {
    let action = a["action"].as_str().unwrap_or("");
    let ch = a["channel"].as_i64().unwrap_or(-1);
    let mut b = json!({"action": action, "channel": ch, "key": a["key"]});
    match action {
        "slot" if a["track"].is_i64() && a["scene"].is_i64() => {
            b["track"] = a["track"].clone();
            b["scene"] = a["scene"].clone();
        }
        "scene" if a["scene"].is_i64() => b["scene"] = a["scene"].clone(),
        "stop_all" => {}
        _ => return Err(("invalid_args", "a slot needs 'track' and 'scene', a scene needs 'scene'".into())),
    }
    s.binds.retain(|x| bind_key(x) != bind_key(&b));
    s.binds.push(b);
    Ok(json!({"bindings": s.binds}))
}

/// A command binding's identity: trigger, number, channel.
fn cmd_key(b: &Value) -> (String, i64, i64) {
    let n = if b["trigger"] == "cc" { b["controller"].as_i64() } else { b["key"].as_i64() };
    (b["trigger"].as_str().unwrap_or("").to_string(), n.unwrap_or(-1), b["channel"].as_i64().unwrap_or(-1))
}

fn bind_command(s: &mut FStudio, a: &Value) -> Reply {
    let mut b = json!({"trigger": a["trigger"], "channel": a["channel"].as_i64().unwrap_or(-1)});
    if a["trigger"] == "cc" { b["controller"] = a["controller"].clone() } else { b["key"] = a["key"].clone() }
    match (a["command"].as_str(), a["workflow"].as_str()) {
        (Some(c), _) if matches!(c, "transport.play" | "transport.stop" | "track.add" | "control.undo" | "control.redo" | "transport.record") => b["command"] = json!(c),
        (Some(c), _) => return Err(("invalid_args", format!("'{c}' needs arguments, and a MIDI control supplies none"))),
        (None, Some(w)) => return Err(("not_found", format!("no workflow '{w}': the library in use holds none (workflow.save makes one)"))),
        (None, None) => return Err(("invalid_args", "one of 'command' and 'workflow' is required".into())),
    }
    s.cmd_binds.retain(|x| cmd_key(x) != cmd_key(&b));
    s.cmd_binds.push(b);
    Ok(json!({"bindings": s.cmd_binds}))
}

fn schedule(s: &mut FStudio, a: &Value) -> Reply {
    let source = match (a["source"].as_str(), a["path"].as_str()) {
        (Some(src), None) => src.to_string(),
        (None, Some(path)) => std::fs::read_to_string(path).map_err(|e| ("invalid_args", format!("cannot read '{path}': {e}")))?,
        _ => return Err(("invalid_args", "exactly one of 'path' and 'source' is required".into())),
    };
    // The engine compiles the source (a syntax error is refused here); the fake cannot run Lua and
    // refuses unbalanced brackets, in the engine's words.
    let depth = source.chars().try_fold(0i64, |d, c| match c {
        '(' => Some(d + 1),
        ')' if d == 0 => None,
        ')' => Some(d - 1),
        _ => Some(d),
    });
    if depth != Some(0) {
        return Err(("invalid_args", "the source does not compile: (livecode):1: syntax error near <eof>".into()));
    }
    let id = a["id"].as_str().map(String::from).unwrap_or_else(|| format!("lc-{}", s.live_next));
    s.live_next += 1;
    let hook = a["hook"].as_str().unwrap_or("bar").to_string();
    let budget = a["budget"].as_i64().unwrap_or(0);
    let replaced = s.live.iter().any(|x| x.id == id);
    s.live.retain(|x| x.id != id);
    s.live.push(FSched { id: id.clone(), hook: hook.clone(), budget, source: source.clone() });
    Ok(json!({"budget": budget, "hook": hook, "id": id, "replaced": replaced, "scheduled": true, "source_bytes": source.len()}))
}

fn theme_edit(s: &mut FStudio, cmd: &str, a: &Value) -> Reply {
    let mut next = s.theme.clone();
    match cmd {
        "theme.set_token" => {
            let (name, color) = (a["name"].as_str().unwrap_or(""), a["color"].as_str().unwrap_or(""));
            if !ROLES.iter().any(|r| r.0 == name) {
                return Err(("invalid_args", format!("'{name}' is not a colour role")));
            }
            if color.is_empty() {
                next.remove(name);
            } else if hex(color).is_none() {
                return Err(("invalid_args", format!("'{color}' is not a colour of the form #rrggbb")));
            } else {
                next.insert(name.to_string(), color.to_lowercase());
            }
        }
        "theme.reset" => next.clear(),
        _ => {
            let colours = match a["file"].as_str() {
                Some(f) => {
                    let text = std::fs::read_to_string(f).map_err(|e| ("invalid_args", format!("cannot read '{f}': {}", if e.kind() == std::io::ErrorKind::NotFound { "No such file or directory".to_string() } else { e.to_string() })))?;
                    serde_json::from_str::<Value>(&text).map_err(|e| ("invalid_args", format!("'{f}' is not a theme: {e}")))?["colors"].clone()
                }
                None => a["colors"].clone(),
            };
            if a["replace"] == true {
                next.clear();
            }
            for (k, v) in colours.as_object().into_iter().flatten() {
                next.insert(k.clone(), v.as_str().unwrap_or("").to_lowercase());
            }
        }
    }
    if a["allow_low_contrast"] != true {
        contrast(&s.theme, &next)?;
    }
    let changed = next != s.theme;
    s.theme = next;
    if cmd == "theme.reset" {
        return Ok(json!({"changed": changed, "overrides": s.theme}));
    }
    let mut r = theme_json(s);
    r["changed"] = json!(changed);
    Ok(r)
}

fn ramp_set(p: &mut FProject, a: &Value) -> Reply {
    let (track, param, mode) = (a["track"].as_str().unwrap_or(""), a["parameter"].as_str().unwrap_or(""), a["mode"].as_str().unwrap_or(""));
    if !param.contains('/') {
        return Err(("invalid_args", format!("'{param}' is not a parameter id of the form <plugin>/<index> (automation.get_state returns them)")));
    }
    if !p.tracks.iter().any(|t| t.id == track) {
        return Err(("not_found", format!("no track {track} (the song has {})", p.tracks.len())));
    }
    let entry = ramp_entries(p).into_iter().find(|e| e["track"] == track && e["parameter"] == param);
    let Some(entry) = entry else { return Err(("not_found", format!("{track} has no automation for {param}"))) };
    let before = entry["mode"].as_str().unwrap_or("block").to_string();
    if before != mode {
        p.w12.ramps.insert((track.to_string(), param.to_string()), mode.to_string());
    }
    Ok(json!({"changed": before != mode, "mode": mode, "mode_before": before, "parameter": param, "track": track}))
}

/// Whether a valid edit changed nothing (no undo step and no event, as the engine).
pub fn noop(cmd: &str, r: &Value) -> bool {
    matches!(cmd, "theme.reset" | "theme.set_token" | "theme.import" | "device.mpe_set" | "automation.ramp_set" | "plugin.paths_set" | "script.set_memory_budget") && r["changed"] == false
}

/// The journalled W12 edits.
pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let s = &mut p.w12;
    Some(match cmd {
        "livecode.schedule" => schedule(s, a),
        "livecode.unschedule" => {
            let id = a["id"].as_str().unwrap_or("");
            if !s.live.iter().any(|x| x.id == id) {
                return Some(Err(("not_found", format!("no scheduled script '{id}'"))));
            }
            s.live.retain(|x| x.id != id);
            Ok(json!({"id": id, "unscheduled": true}))
        }
        "theme.set_token" | "theme.import" | "theme.reset" => theme_edit(s, cmd, a),
        "session.bind" => bind(s, a),
        "session.unbind" => {
            let k = (a["key"].as_i64().unwrap_or(-1), a["channel"].as_i64().unwrap_or(-1));
            if !s.binds.iter().any(|b| bind_key(b) == k) {
                return Some(Err(("not_found", format!("no binding on key {}, channel {}", k.0, k.1))));
            }
            s.binds.retain(|b| bind_key(b) != k);
            Ok(json!({"bindings": s.binds}))
        }
        "session.bind_command" => bind_command(s, a),
        "session.unbind_command" => {
            let k = cmd_key(&json!({"trigger": a["trigger"], "key": a["key"], "controller": a["controller"], "channel": a["channel"].as_i64().unwrap_or(-1)}));
            if !s.cmd_binds.iter().any(|b| cmd_key(b) == k) {
                return Some(Err(("not_found", format!("no {} binding on {}, channel {}", k.0, k.1, k.2))));
            }
            s.cmd_binds.retain(|b| cmd_key(b) != k);
            Ok(json!({"bindings": s.cmd_binds}))
        }
        "automation.switches" => {
            for (i, k) in ["read", "write", "punched_writes"].iter().enumerate() {
                if let Some(v) = a[*k].as_bool() {
                    match i { 0 => s.switches.0 = v, 1 => s.switches.1 = v, _ => s.switches.2 = v }
                }
            }
            p.modified = true;
            Ok(json!({"read": p.w12.switches.0, "write": p.w12.switches.1, "punched_writes": p.w12.switches.2}))
        }
        "automation.ramp_set" => ramp_set(p, a),
        "device.mpe_set" => {
            let was = s.mpe;
            s.mpe = a["enabled"].as_bool().unwrap_or(false);
            Ok(json!({"enabled": s.mpe, "previous_enabled": was, "changed": was != s.mpe}))
        }
        "plugin.paths_set" => {
            let f = a["format"].as_str().unwrap_or("").to_string();
            let dirs: Vec<String> = a["dirs"].as_array().into_iter().flatten().filter_map(|d| d.as_str().map(String::from)).collect();
            let changed = s.paths.get(&f).cloned().unwrap_or_default() != dirs;
            s.paths.insert(f.clone(), dirs);
            let mut r = paths_json(s, &f);
            r["changed"] = json!(changed);
            Ok(r)
        }
        "script.set_memory_budget" => {
            let b = a["bytes"].as_i64().unwrap_or(0);
            if b < 524_288 {
                return Some(Err(("invalid_args", format!("bytes: {b} is below the minimum 524288"))));
            }
            let was = std::mem::replace(&mut s.memory, b);
            Ok(json!({"changed": was != b, "memory_budget": b, "previous_memory_budget": was, "min_memory_budget": 524_288, "max_memory_budget": 1_073_741_824}))
        }
        "modulator.per_sample_set" => {
            let key = (a["modulator"].as_str().unwrap_or("").to_string(), a["target"].as_i64().unwrap_or(-1));
            s.per_sample.insert(key, a["per_sample"].as_bool().unwrap_or(false));
            Ok(json!({"modulator": a["modulator"], "target": a["target"], "per_sample": a["per_sample"]}))
        }
        "link.set_enabled" => { s.link.0 = a["enabled"].as_bool().unwrap_or(false); Ok(link_json(s)) }
        "link.set_quantum" => { s.link.1 = a["quantum"].as_i64().unwrap_or(4); Ok(link_json(s)) }
        "link.set_start_stop_sync" => { s.link.2 = a["start_stop_sync"].as_bool().unwrap_or(false); Ok(link_json(s)) }
        "link.set_session_tempo" => { s.link.3 = a["bpm"].as_f64().unwrap_or(120.0); Ok(link_json(s)) }
        "clock.master_set" => {
            s.master.0 = a["enabled"].as_bool().unwrap_or(false);
            if let Some(port) = a["port"].as_str().filter(|x| !x.is_empty()) { s.master.1 = port.to_string(); }
            Ok(clock_json(s, p.tempo))
        }
        "clock.slave_set" => {
            s.slave.0 = a["enabled"].as_bool().unwrap_or(false);
            if let Some(f) = a["follow_tempo"].as_bool() { s.slave.1 = f; }
            if let Some(port) = a["source_port"].as_str() { s.slave.2 = port.to_string(); }
            if let Some(d) = a["drift_bound_ms"].as_i64() { s.slave.3 = d; }
            Ok(clock_json(s, p.tempo))
        }
        _ => return None,
    })
}

/// A route's per-sample switch as this fake's `modulator.get_state` reports it.
pub fn per_sample(p: &FProject, modulator: &str, target: usize) -> bool {
    p.w12.per_sample.get(&(modulator.to_string(), target as i64)).copied().unwrap_or(false)
}

fn osc_json(rt: &FStudioRt) -> Value {
    match &rt.osc {
        Some((addr, port, scope)) => json!({"address": addr, "available": true, "errors": 0, "last_error": "", "oversized": 0, "port": port, "prefix": "/zene/", "received": 0, "running": true, "scope": scope, "succeeded": 0}),
        None => json!({"available": true, "prefix": "/zene/", "running": false}),
    }
}

fn collab_json(rt: &FStudioRt) -> Value {
    let mut v = json!({"available": true, "mode": rt.collab_mode(), "tls_backend": "openssl", "last_notice": rt.notice, "undo": "shared: undo and redo walk the host's history for everyone, and re-sync the peers"});
    let peers: Vec<Value> = rt.peers.iter().map(|(id, n, r)| json!({"id": id, "name": n, "role": r, "connected": true, "connected_s": 1, "address": "127.0.0.1", "type": "peer"})).collect();
    if rt.collab == "hosting" {
        v["host"] = json!({"name": rt.collab_name, "listening": true, "port": rt.collab_port, "peers": peers, "seq": 0, "mapping": {"method": "none", "reachable": false}});
    }
    if rt.collab == "joined" {
        v["peer"] = json!({"name": rt.collab_name, "state": "connected", "host": "127.0.0.1", "role": "editor", "peer_id": 2, "peers": peers, "seq": 0, "has_project": true});
    }
    v
}

impl FStudioRt {
    fn collab_mode(&self) -> &str {
        if self.collab.is_empty() { "idle" } else { &self.collab }
    }
}

fn collab(rt: &mut FStudioRt, cmd: &str, a: &Value) -> Reply {
    let mode = rt.collab_mode().to_string();
    let busy = || Err(("refused", format!("a session is already {mode}; collab.stop or collab.leave it first")));
    match cmd {
        "collab.get_state" => Ok(collab_json(rt)),
        "collab.host" if a["consent"] != true => Err(("refused", "hosting opens a network port that peers with an invite can reach; pass consent: true to confirm".into())),
        "collab.host" if mode != "idle" => busy(),
        "collab.host" => {
            rt.collab = "hosting".into();
            rt.collab_name = a["name"].as_str().filter(|n| !n.is_empty()).unwrap_or("Zene Studio").to_string();
            rt.collab_port = a["port"].as_i64().unwrap_or(41740);
            let map = a["map_port"].as_bool().unwrap_or(true);
            rt.notice = format!("hosting on TCP port {}{}", rt.collab_port, if map { "; asking the router to open it" } else { " (LAN only)" });
            Ok(collab_json(rt))
        }
        "collab.invite" if mode != "hosting" => Err(("refused", "this instance is not hosting (collab.host first)".into())),
        "collab.invite" => {
            let role = a["role"].as_str().unwrap_or("editor");
            let address = if a["scope"] == "local" { "127.0.0.1" } else { "192.0.2.10" };
            Ok(json!({"invite": format!("ZENE1-FAKE-{role}-{address}-{}", rt.collab_port), "role": role, "address": address, "port": rt.collab_port, "warning": "", "secret": "the invite carries the session key: share it only with the person it is for"}))
        }
        "collab.join" if mode != "idle" => busy(),
        "collab.join" => {
            let inv = a["invite"].as_str().unwrap_or("");
            if !inv.starts_with("ZENE1-") {
                return Err(("invalid_args", "not an invite: it starts with ZENE1-".into()));
            }
            rt.collab = "joined".into();
            rt.collab_name = a["name"].as_str().unwrap_or("Zene Studio").to_string();
            rt.notice = "joined; the host's project is loading".into();
            Ok(collab_json(rt))
        }
        "collab.stop" if mode != "hosting" => Err(("refused", "this instance is not hosting".into())),
        "collab.stop" => {
            let n = rt.peers.len();
            rt.collab.clear();
            rt.peers.clear();
            rt.notice = format!("stopped hosting; {n} peer(s) disconnected and the router mapping removed");
            Ok(json!({"stopped": true, "disconnected": n}))
        }
        "collab.leave" if mode != "joined" => Err(("refused", "this instance has not joined a session".into())),
        "collab.leave" => {
            rt.collab.clear();
            rt.notice = "left the session".into();
            Ok(json!({"left": true}))
        }
        "collab.resync" if mode == "idle" => Err(("refused", "there is no session to re-sync".into())),
        "collab.resync" => Ok(json!({"resync": true})),
        "collab.set_role" if mode != "hosting" => Err(("refused", "this instance is not hosting".into())),
        _ => {
            let id = a["peer"].as_i64().unwrap_or(0);
            let Some(p) = rt.peers.iter_mut().find(|p| p.0 == id) else { return Err(("not_found", format!("no peer {id}"))) };
            p.2 = a["role"].as_str().unwrap_or("viewer").to_string();
            Ok(collab_json(rt))
        }
    }
}

fn mcu(rt: &mut FStudioRt, cmd: &str, a: &Value) -> Reply {
    match cmd {
        "surface.mcu_ports" => Ok(json!({"inputs": MIDI_IN, "outputs": MIDI_OUT, "raw": false})),
        "surface.mcu_state" => Ok(match &rt.mcu {
            Some((i, o, b)) => json!({"connected": true, "input": i, "output": o, "bank": b, "strips": [], "events_in": 0, "events_out": 0}),
            None => json!({"connected": false}),
        }),
        "surface.mcu_connect" => {
            let (i, o) = (a["input"].as_str().unwrap_or(""), a["output"].as_str().unwrap_or(""));
            if !MIDI_IN.contains(&i) || !MIDI_OUT.contains(&o) {
                return Err(("not_found", format!("no MIDI port '{}' (surface.mcu_ports lists them)", if MIDI_IN.contains(&i) { o } else { i })));
            }
            rt.mcu = Some((i.into(), o.into(), a["bank"].as_i64().unwrap_or(0)));
            mcu(rt, "surface.mcu_state", a)
        }
        "surface.mcu_disconnect" => {
            let was = rt.mcu.take().is_some();
            Ok(json!({"connected": false, "was_connected": was}))
        }
        _ => {
            let Some(m) = rt.mcu.as_mut() else { return Err(("refused", "no control surface is connected (surface.mcu_connect)".into())) };
            m.2 = a["bank"].as_i64().unwrap_or(0);
            mcu(rt, "surface.mcu_state", a)
        }
    }
}

/// The runtime W12 commands (never journalled, never announced).
pub fn interface(rt: &mut FStudioRt, cmd: &str, a: &Value) -> Option<Reply> {
    Some(match cmd {
        "osc.get_state" => Ok(osc_json(rt)),
        "osc.start" => {
            let addr = a["address"].as_str().unwrap_or("127.0.0.1");
            if addr.parse::<std::net::IpAddr>().is_err() {
                return Some(Err(("refused", format!("'{addr}' is not an IP address (use 127.0.0.1 for this machine)"))));
            }
            let scope = a["scope"].as_str().unwrap_or("remote");
            if scope == "full" && !addr.starts_with("127.") {
                return Some(Err(("refused", format!("the 'full' scope is for this machine only: bind a loopback address, or use the 'remote' scope on {addr}"))));
            }
            rt.osc_ports += 1;
            let port = match a["port"].as_i64() { Some(0) | None => 40_000 + rt.osc_ports, Some(p) => p };
            rt.osc = Some((addr.to_string(), port, scope.to_string()));
            Ok(osc_json(rt))
        }
        "osc.stop" => {
            let was = rt.osc.take().is_some();
            Ok(json!({"available": true, "prefix": "/zene/", "running": false, "was_running": was}))
        }
        c if c.starts_with("collab.") => collab(rt, c, a),
        c if c.starts_with("surface.mcu_") => mcu(rt, c, a),
        "session.bindings_connect" => {
            let i = a["input"].as_str().unwrap_or("");
            rt.controller = Some(i.to_string());
            Ok(json!({"connected": true, "input": i, "subscribed": MIDI_IN.contains(&i)}))
        }
        _ => return None,
    })
}
