//! The fake engine's W17 commands (wave 5): a track's own knobs (`track.param_*`), the song's
//! controllers (`songcontroller.*`), name / mute / solo of the Pattern Editor's tracks, and a bus's
//! freeze. Shapes, refusals and undo steps are the real engine's, measured on
//! `0.4.0-alpha.8854+0274469` (`build/zene-w4`; the probes are in the lane's scratch folder):
//!
//! - `param_set` of either kind makes no undo step for the value the knob has; it clamps and rounds nothing.
//!   A Pattern Editor track has the same knobs. A run on one knob inside 400 ms is one step, and a value sent
//!   again keeps no run open (`build/zene-w8`; W19).
//! - A track knob's `default` is what a reset goes back to; an undo leaves it alone (`build/zene-w8`).
//! - `songcontroller.add` numbers a nameless LFO by the list ("Controller 1"); `remove` refuses a
//!   connected controller and a peak controller; `connect` takes any device parameter
//!   (`inst/<i>`, `fx-<n>/<i>`) of a track or of a channel, or a track's own knob (`param`), and refuses one
//!   already connected. `drives` gives the full names, which `target` finds again (the first of a name).
//! - A mute or rename of a Pattern Editor track to what it is already is still a step.
//!
//! Measured on the engine of wave 5 (`build/zene-w5`, 970 commands): an instrument track's 83 knobs with their
//! `choices` (`track_params.json`: the engine's rows without their values), `songcontroller.rename` / `.move` (a step
//! only when something changes), and `clip.list` / `plugin.*` on a Pattern Editor track. [`FW17::w4`] is the engine
//! before it: eight knobs, neither command, no reach into a Pattern Editor track's devices and clips.

use std::collections::BTreeMap;

use serde_json::{Value, json};

use super::project::{FClip, FProject, Reply};

#[derive(Clone, Debug, PartialEq)]
pub struct FController {
    uid: u64,
    pub name: String,
    pub kind: &'static str,
    /// base, speed, amount, phase, wave, multiplier.
    pub values: [f64; 6],
    /// The user wave's file; empty for none.
    pub wave: String,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FW17 {
    /// (track, parameter) -> value, where it is not the default.
    pub knobs: BTreeMap<(String, String), f64>,
    /// (track, `env.*.lfo.wave`) -> its user wave's file.
    pub waves: BTreeMap<(String, String), String>,
    pub controllers: Vec<FController>,
    next: u64,
    /// (track or channel, parameter id) -> the controller's uid.
    pub wires: BTreeMap<(String, String), u64>,
    /// Frozen buses.
    pub frozen: Vec<String>,
    /// Answer as `build/zene-w4`.
    pub w4: bool,
}

type R<T> = Result<T, (&'static str, String)>;

fn bad<T>(m: impl Into<String>) -> R<T> {
    Err(("invalid_args", m.into()))
}
fn refused<T>(m: impl Into<String>) -> R<T> {
    Err(("refused", m.into()))
}
fn missing<T>(m: impl Into<String>) -> R<T> {
    Err(("not_found", m.into()))
}
fn s<'a>(a: &'a Value, k: &str) -> R<&'a str> {
    a[k].as_str().ok_or(("invalid_args", format!("args: missing required property '{k}'")))
}

pub fn is_pattern_track(p: &FProject, id: &str) -> bool {
    p.w13.pattern_tracks.iter().any(|t| t.id == id)
}

fn kind_of(p: &FProject, id: &str) -> R<String> {
    p.tracks.iter().find(|t| t.id == id).map(|t| t.kind.clone()).or_else(|| p.w13.pattern_tracks.iter().find(|t| t.id == id).map(|t| t.kind.clone()))
        .ok_or(("not_found", format!("no track {id} (the song has {})", p.tracks.len())))
}

/// A track's knobs without their values, in the engine's order: an instrument's 83, a sample track's two.
fn knobs(p: &FProject, kind: &str) -> Vec<Value> {
    let all: Vec<Value> = serde_json::from_str(include_str!("track_params.json")).unwrap_or_default();
    let count = match kind { "instrument" if p.w17.w4 => 8, "instrument" => all.len(), "sample" => 2, _ => 0 };
    all.into_iter().take(count).collect()
}

fn knob_json(p: &FProject, track: &str, k: &Value) -> Value {
    let mut j = k.clone();
    let param = k["param"].as_str().unwrap_or("");
    let key = (track.to_string(), param.to_string());
    j["value"] = p.w17.knobs.get(&key).map_or(k["default"].clone(), |v| json!(v));
    j["automated"] = json!(false);
    if param.ends_with("lfo.wave") {
        j["file"] = json!(p.w17.waves.get(&key).cloned().unwrap_or_default());
    }
    j
}

const LFO: [(&str, &str, &str, f64, f64, f64, f64); 6] = [
    ("base", "Base value", "float", 0.5, 0.0, 1.0, 0.0010000000474974513), ("speed", "Oscillator speed", "float", 2.0, 0.009999999776482582, 20.0, 9.999999747378752e-05),
    ("amount", "Oscillator amount", "float", 1.0, -1.0, 1.0, 0.004999999888241291), ("phase", "Oscillator phase", "float", 0.0, 0.0, 360.0, 4.0),
    ("wave", "Oscillator waveform", "int", 0.0, 0.0, 7.0, 1.0), ("multiplier", "Frequency Multiplier", "int", 0.0, 0.0, 2.0, 1.0),
];

fn lfo_param(c: &FController, i: usize) -> Value {
    let (param, name, kind, _, lo, hi, step) = LFO[i];
    let mut j = json!({"param": param, "display_name": name, "type": kind, "value": c.values[i], "min": lo, "max": hi, "step": step});
    match param {
        "wave" => {
            j["choices"] = json!(["Sine", "Triangle", "Saw", "Square", "Moog saw", "Exponential", "White noise", "User wave"]);
            j["file"] = json!(c.wave);
        }
        "multiplier" => j["choices"] = json!(["x1", "x100", "/100"]),
        _ => {}
    }
    j
}

/// The knob a `param_set` is for: a run on one is one undo step.
pub fn knob_of(cmd: &str, a: &Value) -> Option<String> {
    match cmd {
        "track.param_set" => Some(format!("{}/{}", a["track"], a["param"])),
        "songcontroller.param_set" => Some(format!("{}/{}", a["index"], a["param"])),
        _ => None,
    }
}

fn ctl_json(p: &FProject, i: usize) -> Value {
    let c = &p.w17.controllers[i];
    let params: Vec<Value> = if c.kind == "lfo" { (0..6).map(|k| lfo_param(c, k)).collect() } else { Vec::new() };
    let drives: Vec<String> = p.w17.wires.iter().filter(|w| *w.1 == c.uid).map(|w| full_name(p, &w.0.0, &w.0.1)).collect();
    json!({"index": i, "name": c.name, "type": c.kind, "connections": drives.len(), "drives": drives, "params": params})
}

fn at(p: &FProject, a: &Value) -> R<usize> {
    let i = a["index"].as_i64().ok_or(("invalid_args", "args: missing required property 'index'".to_string()))?;
    usize::try_from(i).ok().filter(|i| *i < p.w17.controllers.len())
        .ok_or(("not_found", format!("there is no controller at index {i} (the song has {}; songcontroller.list numbers them from 0)", p.w17.controllers.len())))
}

/// The song's own parameters a mapping names by `target`, with their ranges; their owner here is [`SONG`].
const SONG_KNOBS: [(&str, f64, f64); 3] = [("Tempo", 10.0, 999.0), ("Master pitch", -12.0, 12.0), ("Master volume", 0.0, 200.0)];
pub const SONG: &str = "song";
/// How a song controller owns its knobs in the maps: by its uid, which a move in the list leaves alone.
const CTL: &str = "ctl#";

/// The place in the list of the controller that owns a knob, and which of its knobs `id` is.
fn lfo_at(p: &FProject, owner: &str, id: &str) -> Option<(usize, usize)> {
    let uid = owner.strip_prefix(CTL)?.parse::<u64>().ok()?;
    Some((p.w17.controllers.iter().position(|c| c.uid == uid)?, LFO.iter().position(|l| l.0 == id)?))
}

/// How the engine names a mapped parameter's place: `index` + `param`, `track` + `param` or `parameter`; the song's own by
/// their name only.
pub fn place(p: &FProject, t: &str, id: &str) -> Value {
    match lfo_at(p, t, id) {
        Some((i, _)) => json!({"index": i, "param": id}),
        None if t == SONG => json!({}),
        None if id.contains('/') => json!({"track": t, "parameter": id}),
        None => json!({"track": t, "param": id}),
    }
}

/// A parameter's full name: `Keys>Volume`, `Keys>Envelopes/LFOs>Cutoff frequency`, `Keys>>Osc 1 volume` (an
/// instrument's), `Dual Filter>Wet/Dry mix` (an effect's, whose chain it does not name).
pub fn full_name(p: &FProject, target: &str, id: &str) -> String {
    if target == SONG {
        return id.to_string();
    }
    // Measured: the kind of the controller, whatever its name is.
    if let Some((_, k)) = lfo_at(p, target, id) {
        return format!("LFO Controller>{}", LFO[k].1);
    }
    if let Some(c) = p.channels.iter().find(|c| c.id == target && !id.contains('/')) {
        return format!("{}>{}", c.name, if id == "pan" { "Panning" } else { "Volume" });
    }
    let track = p.tracks.iter().find(|t| t.id == target).map(|t| t.name.clone()).or_else(|| p.w13.pattern_tracks.iter().find(|t| t.id == target).map(|t| t.name.clone())).unwrap_or_default();
    if let Some((dev, i)) = id.split_once('/') {
        let i = i.parse::<usize>().unwrap_or(usize::MAX);
        let d = if dev == "inst" { p.instruments.get(target) } else { p.chains.get(target).and_then(|c| c.iter().find(|d| d.id == dev)) };
        let (dn, pn) = d.map_or(Default::default(), |d| (d.name.clone(), d.params.get(i).map_or(String::new(), |x| x.name.clone())));
        return if dev == "inst" { format!("{track}>>{pn}") } else { format!("{dn}>{pn}") };
    }
    let name = kind_of(p, target).ok().and_then(|k| knobs(p, &k).into_iter().find(|k| k["param"] == id)).and_then(|k| k["display_name"].as_str().map(String::from)).unwrap_or_default();
    let part = match id.split('.').take(2).collect::<Vec<_>>()[..] {
        ["filter", _] => "Envelopes/LFOs>",
        ["env", "vol"] => "Envelopes/LFOs>Volume>",
        ["env", "cut"] => "Envelopes/LFOs>Cutoff frequency>",
        ["env", _] => "Envelopes/LFOs>Resonance>",
        ["chord", _] => "Chords>",
        ["arp", _] => "Arpeggio>",
        ["tuning", _] => return format!("Microtuner>{name}"),
        ["midi", _] => return format!("{track}>{track}>{name}"),
        _ => "",
    };
    format!("{track}>{part}{name}")
}

/// The first parameter with this full name, as `controller.surface_state` and `drives` show it.
pub fn by_name(p: &FProject, name: &str) -> Option<(String, String)> {
    if SONG_KNOBS.iter().any(|k| k.0 == name) {
        return Some((SONG.into(), name.into()));
    }
    let tracks = p.tracks.iter().map(|t| (t.id.clone(), t.kind.clone())).chain(p.w13.pattern_tracks.iter().map(|t| (t.id.clone(), t.kind.clone())));
    let own = tracks.flat_map(|(t, k)| knobs(p, &k).into_iter().map(move |r| (t.clone(), r["param"].as_str().unwrap_or("").to_string())));
    let inst = p.instruments.iter().flat_map(|(t, d)| (0..d.params.len()).map(move |i| (t.clone(), format!("inst/{i}"))));
    let fx = p.chains.iter().flat_map(|(t, c)| c.iter().flat_map(move |d| (0..d.params.len()).map(move |i| (t.clone(), format!("{}/{i}", d.id)))));
    own.chain(inst).chain(fx).find(|(t, i)| full_name(p, t, i) == name)
}

/// The parameter a connect, disconnect, map, learn or flag names: where it is, and its full name. `param` is a track's own
/// knob, or a mixer channel's volume or pan.
pub fn parameter(p: &FProject, a: &Value) -> R<((String, String), String)> {
    if let Some(k) = a["param"].as_str() {
        if a.get("track").is_none() && a.get("index").is_some() {
            let i = at(p, a)?;
            let c = &p.w17.controllers[i];
            if c.kind != "lfo" || !LFO.iter().any(|l| l.0 == k) {
                return missing(format!("controller {i} ('{}', {}) has no knob '{k}' (an lfo has base, speed, amount, phase, wave, multiplier; other controllers have none here)", c.name, c.kind));
            }
            let t = format!("{CTL}{}", c.uid);
            return Ok(((t.clone(), k.to_string()), full_name(p, &t, k)));
        }
        let t = a["track"].as_str().unwrap_or("");
        if t.starts_with("ch-") {
            return match (p.channels.iter().any(|c| c.id == t), k) {
                (false, _) => missing(format!("no mixer channel '{t}'")),
                (_, "volume" | "pan") => Ok(((t.to_string(), k.to_string()), full_name(p, t, k))),
                _ => missing(format!("a mixer channel's 'param' is volume or pan, not '{k}'")),
            };
        }
        if !t.starts_with("trk-") {
            return bad(format!("'{t}' is not a track id of the form trk-<n>"));
        }
        let ks = knobs(p, &kind_of(p, t)?);
        if !ks.iter().any(|r| r["param"] == k) {
            return missing(format!("{t} has no parameter '{k}' (it has: {})", ks.iter().filter_map(|k| k["param"].as_str()).collect::<Vec<_>>().join(", ")));
        }
        return Ok(((t.to_string(), k.to_string()), full_name(p, t, k)));
    }
    let Some(t) = a["track"].as_str() else {
        let n = a["target"].as_str().unwrap_or("");
        return by_name(p, n).map(|k| (k, n.to_string())).ok_or(("not_found", format!("no parameter named '{n}' (give track + parameter, or the name controller.surface_state shows)")));
    };
    let id = a["parameter"].as_str().unwrap_or("");
    let Some((plugin, i)) = id.split_once('/').and_then(|(d, i)| Some((d, i.parse::<usize>().ok()?))) else {
        return bad(format!("'{id}' is not a parameter id of the form <plugin>/<index> (automation.get_state returns them)"));
    };
    if !p.channels.iter().any(|c| c.id == t) {
        kind_of(p, t)?;
    }
    let chain = p.chains.get(t);
    let dev = if plugin == "inst" { p.instruments.get(t) } else { chain.and_then(|c| c.iter().find(|d| d.id == plugin)) };
    let count = p.instruments.get(t).map_or(0, |d| d.params.len()) + chain.map_or(0, |c| c.iter().map(|d| d.params.len()).sum());
    match dev.filter(|d| i < d.params.len()) {
        Some(_) => Ok(((t.to_string(), id.to_string()), full_name(p, t, id))),
        None => missing(format!("no parameter {id} on {t} (it exposes {count})")),
    }
}

/// The least and the most of a parameter named as `parameter` answers it.
fn range_of(p: &FProject, t: &str, id: &str) -> Option<(f64, f64)> {
    if t == SONG {
        return SONG_KNOBS.iter().find(|k| k.0 == id).map(|k| (k.1, k.2));
    }
    if let Some((_, k)) = lfo_at(p, t, id) {
        return Some((LFO[k].4, LFO[k].5));
    }
    if t.starts_with("ch-") && !id.contains('/') {
        return Some(if id == "pan" { (-1.0, 1.0) } else { (0.0, 2.0) });
    }
    if let Some((dev, i)) = id.split_once('/') {
        let d = if dev == "inst" { p.instruments.get(t) } else { p.chains.get(t)?.iter().find(|d| d.id == dev) };
        return d?.params.get(i.parse::<usize>().ok()?).map(|x| (x.min, x.max));
    }
    knobs(p, &kind_of(p, t).ok()?).iter().find(|k| k["param"] == id).and_then(|k| Some((k["min"].as_f64()?, k["max"].as_f64()?)))
}

/// A controller moved (0 to 127): what is mapped to it takes its place in the range. The bodies of the
/// `parameter_moved` events the engine sends then; no undo step.
pub fn controller_moved(p: &mut FProject, cc: i64, ch: i64, at: i64) -> Vec<Value> {
    let maps: Vec<_> = p.arr.console.maps.iter().filter(|m| m.2 == cc && m.3 == ch).cloned().collect();
    maps.into_iter().filter_map(|(t, id, ..)| {
        let (lo, hi) = range_of(p, &t, &id)?;
        let v = lo + (hi - lo) * at as f64 / 127.0;
        let mut e = place(p, &t, &id);
        (e["event"], e["control"], e["controller"], e["channel"], e["value"]) = (json!("parameter_moved"), json!(full_name(p, &t, &id)), json!(cc), json!(ch), json!(v));
        if let Some((i, k)) = lfo_at(p, &t, &id) {
            p.w17.controllers[i].values[k] = if LFO[k].2 == "int" { v.round() } else { v };
            return Some(e);
        }
        if t == SONG {
            // Whole numbers all three.
            let n = v.round() as i64;
            match id.as_str() { "Tempo" => p.tempo = n, "Master pitch" => p.w5.master_pitch = n, _ => p.w5.master_volume = n }
            e["value"] = json!(n);
            return Some(e);
        }
        if let Some((dev, i)) = id.split_once('/') {
            let d = if dev == "inst" { p.instruments.get_mut(&t) } else { p.chains.get_mut(&t)?.iter_mut().find(|d| d.id == dev) };
            d?.params.get_mut(i.parse::<usize>().ok()?)?.value = v;
            return Some(e);
        }
        match (p.channels.iter_mut().find(|c| c.id == t), id.as_str()) {
            (Some(c), "pan") => c.pan = v,
            (Some(c), _) => c.volume = v,
            (None, _) => { p.w17.knobs.insert((t, id.clone()), v); }
        }
        Some(e)
    }).collect()
}

/// The value of a parameter named as `parameter` answers it.
pub fn value_of(p: &FProject, t: &str, id: &str) -> f64 {
    if t == SONG {
        return match id { "Tempo" => p.tempo, "Master pitch" => p.w5.master_pitch, _ => p.w5.master_volume } as f64;
    }
    if let Some((i, k)) = lfo_at(p, t, id) {
        return p.w17.controllers[i].values[k];
    }
    if let Some(c) = p.channels.iter().find(|c| c.id == t && !id.contains('/')) {
        return if id == "pan" { c.pan } else { c.volume };
    }
    if let Some((dev, i)) = id.split_once('/') {
        let d = if dev == "inst" { p.instruments.get(t) } else { p.chains.get(t).and_then(|c| c.iter().find(|d| d.id == dev)) };
        return d.and_then(|d| d.params.get(i.parse::<usize>().ok()?)).map_or(0.0, |x| x.value);
    }
    let set = p.w17.knobs.get(&(t.to_string(), id.to_string())).copied();
    set.unwrap_or_else(|| kind_of(p, t).ok().and_then(|k| knobs(p, &k).into_iter().find(|k| k["param"] == id)).and_then(|k| k["default"].as_f64()).unwrap_or(0.0))
}

/// How the answers of the song controllers' commands name the parameter: as they were asked.
fn named(a: &Value, mut r: Value) -> Value {
    for k in ["track", "param", "parameter", "target"] {
        if !a[k].is_null() { r[k] = a[k].clone(); }
    }
    r
}

/// A peak controller, as its Peak Controller effect publishes one (a test's fixture).
pub fn add_peak(p: &mut FProject, name: &str) {
    p.w17.next += 1;
    p.w17.controllers.push(FController { uid: p.w17.next, name: name.into(), kind: "peak", values: [0.0; 6], wave: String::new() });
}

/// Whether a valid edit changed nothing (no undo step and no event).
pub fn noop(cmd: &str, r: &Value) -> bool {
    matches!(cmd, "track.param_set" | "songcontroller.param_set" | "songcontroller.move" | "songcontroller.rename" | "songcontroller.wave_set" | "track.lfo_wave_set") && r["changed"] == false
}

/// The clip a note command names, when a pattern plays it on a Pattern Editor track.
fn pattern_clip(p: &FProject, cmd: &str, a: &Value) -> Option<FClip> {
    let c = a["clip"].as_str().filter(|_| cmd.starts_with("note.") || cmd == "roll.get_state")?;
    let t = p.w13.pattern_tracks.iter().find(|t| t.kind == "instrument" && t.clips.iter().any(|x| x.1 == c))?;
    if p.clips.iter().any(|x| x.id == c) { return None; }
    Some(FClip { id: c.into(), track: t.id.clone(), start: 0, length: 192, name: String::new(), kind: "midi".into(), offset: 0, muted: false, gain_db: 0.0, path: None })
}

pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    // A pattern's clip is read and edited as a song clip's notes are, though the song does not list it.
    if let Some(c) = pattern_clip(p, cmd, a) {
        let mut q = p.clone();
        q.clips.push(c);
        return q.read(cmd, a);
    }
    Some(match cmd {
        "track.param_list" => (|| {
            let t = s(a, "track")?;
            let kind = kind_of(p, t)?;
            let ps: Vec<Value> = knobs(p, &kind).iter().map(|k| knob_json(p, t, k)).collect();
            Ok(json!({"track": t, "type": kind, "count": ps.len(), "params": ps}))
        })(),
        "songcontroller.list" => Ok(json!({"count": p.w17.controllers.len(), "controllers": (0..p.w17.controllers.len()).map(|i| ctl_json(p, i)).collect::<Vec<_>>()})),
        _ => return None,
    })
}

fn set_value(given: &Value, name: &str, (lo, hi): (f64, f64), whole: bool, what: &str) -> R<f64> {
    let Some(v) = given.as_f64() else { return bad(format!("'value' must be a number{what}")) };
    if whole && v.fract() != 0.0 {
        return bad(format!("'{name}' takes a whole number, got {v}"));
    }
    if !(lo..=hi).contains(&v) {
        return bad(format!("value {v} is outside the range {lo}..{hi} of {}'{name}'", if what.is_empty() { "parameter " } else { "" }));
    }
    Ok(v)
}

fn track_param(p: &mut FProject, a: &Value) -> Reply {
    let (t, param) = (s(a, "track")?.to_string(), s(a, "param")?.to_string());
    let kind = kind_of(p, &t)?;
    let ks = knobs(p, &kind);
    let Some(k) = ks.iter().find(|k| k["param"] == param.as_str()) else {
        return missing(if ks.is_empty() { format!("{t} is a {kind} track, which has no parameters of its own (instrument and sample tracks do)") } else { format!("{t} has no parameter '{param}' (it has: {})", ks.iter().filter_map(|k| k["param"].as_str()).collect::<Vec<_>>().join(", ")) });
    };
    let name = k["display_name"].as_str().unwrap_or("");
    let range = (k["min"].as_f64().unwrap_or(0.0), k["max"].as_f64().unwrap_or(0.0));
    let v = set_value(&a["value"], name, range, k["type"] != "float", &format!(" for '{name}' (0 or 1 for a switch)"))?;
    let was = knob_json(p, &t, k)["value"].as_f64().unwrap_or(0.0);
    p.w17.knobs.insert((t.clone(), param), v);
    let mut r = knob_json(p, &t, k);
    r["track"] = json!(t);
    r["previous"] = json!(was);
    r["changed"] = json!(was != v);
    Ok(r)
}

/// `songcontroller.wave_set` / `track.lfo_wave_set`: an LFO's user wave and its shape, one step; an empty file takes the
/// wave off and leaves the shape.
fn wave_set(p: &mut FProject, a: &Value) -> Reply {
    let file = s(a, "file")?.to_string();
    let read = |file: &str| if file.is_empty() || super::options::file_ok(file) { Ok(()) } else { missing(format!("no such file: {file}")) };
    let (previous, was, now, r) = if a.get("index").is_some() {
        let i = at(p, a)?;
        let c = &mut p.w17.controllers[i];
        if c.kind != "lfo" {
            return refused(format!("'{}' is not an lfo: it has no wave", c.name));
        }
        read(&file)?;
        let was = c.values[4];
        if !file.is_empty() {
            c.values[4] = 7.0;
        }
        (std::mem::replace(&mut c.wave, file.clone()), was, c.values[4], json!({"index": i}))
    } else {
        let ((t, param), _) = parameter(p, a)?;
        if !param.ends_with("lfo.wave") {
            return bad(format!("'{param}' is not an LFO's wave (env.vol.lfo.wave, env.cut.lfo.wave, env.res.lfo.wave)"));
        }
        read(&file)?;
        let key = (t.clone(), param.clone());
        let was = p.w17.knobs.get(&key).copied().unwrap_or(0.0);
        let now = if file.is_empty() { was } else { 4.0 };
        p.w17.knobs.insert(key.clone(), now);
        (p.w17.waves.insert(key, file.clone()).unwrap_or_default(), was, now, json!({"track": t, "param": param}))
    };
    let mut r = r;
    (r["changed"], r["file"], r["previous"], r["wave"]) = (json!(previous != file || was != now), json!(file), json!(previous), json!(now));
    Ok(r)
}

fn controller(p: &mut FProject, cmd: &str, a: &Value) -> Reply {
    match cmd {
        "songcontroller.add" => {
            if a["type"].as_str().is_some_and(|t| t != "lfo") {
                return bad("type: value not in the allowed set");
            }
            let n = p.w17.controllers.len();
            p.w17.next += 1;
            let name = a["name"].as_str().filter(|n| !n.is_empty()).map_or(format!("Controller {}", n + 1), String::from);
            p.w17.controllers.push(FController { uid: p.w17.next, name, kind: "lfo", values: LFO.map(|l| l.3), wave: String::new() });
            Ok(ctl_json(p, n))
        }
        "songcontroller.remove" => {
            let i = at(p, a)?;
            let mut r = ctl_json(p, i);
            let name = r["name"].as_str().unwrap_or("").to_string();
            if r["type"] != "lfo" {
                return refused(format!("'{name}' is a peak controller, which songcontroller.remove does not remove (a peak controller goes with its Peak Controller effect: plugin.unload)"));
            }
            if r["connections"] != 0 {
                return refused(format!("'{name}' has {} connected parameter(s); removing it would drop them with no way back. Disconnect each first (songcontroller.disconnect)", r["connections"]));
            }
            // Its own knobs go with it, and their mappings.
            let own = format!("{CTL}{}", p.w17.controllers.remove(i).uid);
            p.arr.console.maps.retain(|m| m.0 != own);
            r["removed"] = json!(true);
            r["count"] = json!(p.w17.controllers.len());
            Ok(r)
        }
        "songcontroller.param_set" => {
            let i = at(p, a)?;
            let param = s(a, "param")?;
            let c = &mut p.w17.controllers[i];
            let Some(k) = LFO.iter().position(|l| l.0 == param).filter(|_| c.kind == "lfo") else {
                return missing(format!("controller {i} ('{}', {}) has no knob '{param}' (an lfo has base, speed, amount, phase, wave, multiplier; other controllers have none here)", c.name, c.kind));
            };
            let v = set_value(&a["value"], LFO[k].1, (LFO[k].4, LFO[k].5), LFO[k].2 == "int", "")?;
            let was = std::mem::replace(&mut c.values[k], v);
            let mut r = lfo_param(c, k);
            r["index"] = json!(i);
            r["previous"] = json!(was);
            r["changed"] = json!(was != v);
            Ok(r)
        }
        "songcontroller.connect" => {
            let i = at(p, a)?;
            let (key, name) = parameter(p, a)?;
            if p.w17.wires.contains_key(&key) {
                return refused(format!("'{name}' is already connected to a controller or mapped to MIDI; take that off first (songcontroller.disconnect, controller.unmap)"));
            }
            p.w17.wires.insert(key.clone(), p.w17.controllers[i].uid);
            Ok(named(a, json!({"connected": true, "control": name, "index": i})))
        }
        "songcontroller.disconnect" => {
            let (key, name) = parameter(p, a)?;
            let Some(uid) = p.w17.wires.remove(&key) else { return missing(format!("'{name}' is not connected to a song controller (a MIDI mapping is controller.unmap's)")) };
            Ok(named(a, json!({"connected": false, "control": name, "index": p.w17.controllers.iter().position(|c| c.uid == uid)})))
        }
        "songcontroller.rename" => {
            let i = at(p, a)?;
            let n = s(a, "name")?;
            if n.trim().is_empty() {
                return bad("'name' must not be empty");
            }
            let was = std::mem::replace(&mut p.w17.controllers[i].name, n.to_string());
            let changed = was != n;
            let mut r = ctl_json(p, i);
            r["changed"] = json!(changed);
            r["previous"] = json!(was);
            Ok(r)
        }
        _ => {
            let i = at(p, a)?;
            let n = p.w17.controllers.len();
            let Some(to) = a["to"].as_u64().map(|t| t as usize).filter(|t| *t < n) else { return bad(format!("'to' is a place in the list, 0..{}", n - 1)) };
            let c = p.w17.controllers.remove(i);
            p.w17.controllers.insert(to, c);
            let mut r = ctl_json(p, to);
            r["changed"] = json!(i != to);
            Ok(r)
        }
    }
}

/// Name, mute and solo of a Pattern Editor track (a song track's are `mixer.rs`'s and `project.rs`'s).
fn pattern_track(p: &mut FProject, cmd: &str, id: &str, a: &Value) -> Reply {
    let ts = &mut p.w13.pattern_tracks;
    let i = ts.iter().position(|t| t.id == id).unwrap_or_default();
    match cmd {
        "track.rename" => {
            let n = s(a, "name")?;
            if n.is_empty() {
                return bad("'name' must not be empty");
            }
            ts[i].name = n.to_string();
            Ok(json!({"track": id, "name": n}))
        }
        "track.set_mute" => {
            ts[i].muted = a["muted"].as_bool().ok_or(("invalid_args", "args: missing required property 'muted'".to_string()))?;
            Ok(json!({"track": id, "muted": ts[i].muted}))
        }
        _ => {
            let on = a["solo"].as_bool().ok_or(("invalid_args", "args: missing required property 'solo'".to_string()))?;
            let any = ts.iter().any(|t| t.soloed);
            for (k, t) in ts.iter_mut().enumerate() {
                if on && !any { t.before = t.muted; }
                t.soloed = on && k == i;
                t.muted = if on { k != i } else { t.before };
            }
            Ok(json!({"track": id, "soloed": on, "tracks": ts.iter().map(|t| json!({"id": t.id, "muted": t.muted, "soloed": t.soloed})).collect::<Vec<_>>()}))
        }
    }
}

/// `freeze.bus` / `freeze.unfreeze_bus`: only a bus, only with something routed into it, and only where a note or a
/// sample plays (an empty song's render fails).
fn freeze(p: &mut FProject, cmd: &str, a: &Value) -> Reply {
    let ch = s(a, "channel")?.to_string();
    let Some(name) = p.channels.iter().find(|c| c.id == ch).map(|c| c.name.clone()) else { return missing(format!("no mixer channel {ch} (the mixer has {})", p.channels.len())) };
    let was = p.w17.frozen.contains(&ch);
    if cmd == "freeze.unfreeze_bus" {
        if !was {
            return refused(format!("{ch} is not frozen"));
        }
        p.w17.frozen.retain(|c| *c != ch);
        return Ok(json!({"audio": "", "audio_ready": false, "channel": ch, "frozen": false, "name": name}));
    }
    if !super::desk::is_bus(p, &ch) {
        return refused("only a bus can be frozen; freeze.track freezes a track");
    }
    if was {
        return refused("the bus is already frozen; unfreeze it first");
    }
    let into: Vec<String> = super::desk::routes(p).iter().filter(|r| r.to == ch).map(|r| r.from.clone()).collect();
    if into.is_empty() && !p.tracks.iter().any(|t| t.channel.as_deref() == Some(ch.as_str())) {
        return refused("nothing is routed to the bus: there is nothing to render");
    }
    if p.clips.is_empty() {
        return refused("the bus render failed (exit 1)");
    }
    p.w17.frozen.push(ch.clone());
    let path = format!("/fake/bounces/{ch}-frozen-bus.wav");
    Ok(json!({"audio": path, "path": path, "audio_ready": true, "bytes": 1208460, "channel": ch, "end_ticks": 384, "frames": 151040, "frozen": true, "name": name, "sample_rate": 44100, "start_ticks": 0}))
}

/// `plugin.load` of an instrument into a Pattern Editor track: it takes the place of the one there.
fn load_instrument(p: &mut FProject, a: &Value) -> Option<Reply> {
    let t = a["target"].as_str().filter(|t| !p.w17.w4 && is_pattern_track(p, t))?.to_string();
    let list = super::library::plugins();
    let dev = list["devices"].as_array()?.iter().find(|d| d["id"] == a["device"] && d["kind"] == "instrument")?;
    let new = super::mixer::instrument(dev["name"].as_str().unwrap_or(""));
    let was = p.instruments.insert(t.clone(), new.clone());
    if let Some(x) = p.w13.pattern_tracks.iter_mut().find(|x| x.id == t) { x.name = new.name.clone(); }
    Some(Ok(json!({"device": a["device"], "display_name": new.name, "id": "inst", "kind": "instrument", "plugin": new.plugin, "previous_plugin": was.map(|w| w.plugin), "target": t})))
}

pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if let Some(c) = pattern_clip(p, cmd, a) {
        let id = c.id.clone();
        p.clips.push(c);
        let r = p.edit(cmd, a);
        p.clips.retain(|c| c.id != id);
        return r.transpose();
    }
    if cmd == "plugin.load" {
        return load_instrument(p, a);
    }
    Some(match cmd {
        "track.param_get" => return read(p, "track.param_list", a).map(|r| r.and_then(|v| {
            let row = v["params"].as_array().into_iter().flatten().find(|x| x["param"] == a["param"]).cloned();
            row.ok_or(("not_found", format!("{} has no parameter '{}'", a["track"].as_str().unwrap_or(""), a["param"].as_str().unwrap_or(""))))
        })),
        "track.param_set" => track_param(p, a),
        "songcontroller.wave_set" | "track.lfo_wave_set" => wave_set(p, a),
        "songcontroller.rename" | "songcontroller.move" if p.w17.w4 => Err(("not_found", format!("no command '{cmd}'"))),
        "songcontroller.add" | "songcontroller.remove" | "songcontroller.param_set" | "songcontroller.connect" | "songcontroller.disconnect" | "songcontroller.rename" | "songcontroller.move" => controller(p, cmd, a),
        "track.rename" | "track.set_mute" | "track.set_solo" => {
            let id = a["track"].as_str().filter(|t| is_pattern_track(p, t))?.to_string();
            pattern_track(p, cmd, &id, a)
        }
        "freeze.bus" | "freeze.unfreeze_bus" => freeze(p, cmd, a),
        _ => return None,
    })
}
