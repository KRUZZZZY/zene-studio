//! The fake engine's mixer and device chains (Q050-511): track solo as the engine does it
//! (exclusive; the other tracks are muted *by the solo*, `muted_by_solo`, apart from their own mute
//! `muted_own`), channel routing of tracks, channel removal, the meters' clip latch, and effect
//! devices on tracks and channels (`plugin.load`/`unload`/`bypass`/`move`/`param_set`,
//! `dsp.get_state`), answered in the real engine's shapes (measured 2026-11-28 on `e4b9b1a`).
//!
//! Copied engine quirks the link depends on: a mute sent to a track another's solo silences writes
//! the solo-driven mute (its own mute is not kept); `plugin.load` takes the catalogue's `dev-<n>`
//! (a plug-in key is refused); `mixer.clear_clips` is meter state, not an undo step.

use serde_json::{Value, json};

use super::project::{FProject, Reply};

/// One parameter: name, value, min, max, step, type.
#[derive(Clone, Debug, PartialEq)]
pub struct FParam {
    pub name: String,
    pub value: f64,
    pub min: f64,
    pub max: f64,
    pub step: f64,
    pub kind: &'static str,
    /// The plug-in owns it (a meter, an output): `plugin.param_set` refuses it.
    pub read_only: bool,
}

#[derive(Clone, Debug, PartialEq)]
pub struct FDevice {
    pub id: String,
    pub plugin: String,
    pub name: String,
    pub enabled: bool,
    pub params: Vec<FParam>,
    /// W19: the file a Neural Amp holds and when it was opened (the engine loads it on a thread of its own).
    pub model: Option<(String, std::time::Instant)>,
}

impl FDevice {
    /// The level this device applies to a signal (linear): an enabled amplifier's Volume/100.
    pub fn gain(&self) -> f64 {
        if !self.enabled || self.plugin != "amplifier" {
            return 1.0;
        }
        self.params.iter().find(|p| p.name == "Volume").map_or(1.0, |p| p.value / 100.0)
    }
}

/// The effect catalogue (`plugin.list`): two built-ins and one that does not load.
pub fn effects() -> Vec<Value> {
    vec![
        json!({"id": "dev-10", "display_name": "Amplifier", "name": "amplifier", "kind": "effect", "format": "builtin", "vendor": "Zene Studio", "loadable": true}),
        json!({"id": "dev-11", "display_name": "BassBooster", "name": "bassbooster", "kind": "effect", "format": "builtin", "vendor": "Zene Studio", "loadable": true}),
        json!({"id": "dev-12", "display_name": "Broken Reverb", "name": "brokenreverb", "kind": "effect", "format": "lv2", "vendor": "", "loadable": false}),
        // A hosted CLAP effect: it has an editor of its own (Q050-515; `super::editors::WITH_EDITOR`).
        json!({"id": "dev-13", "display_name": "LMMS CLAP Test Gain", "name": "org.lmms.test.clap-gain", "kind": "effect", "format": "clap", "vendor": "LMMS contributors", "loadable": true, "plugin": "clapeffect"}),
        // W9: an effect without an audio-ports model: a chain of these renders through its routing
        // graph and can be re-wired (`super::patcher`).
        json!({"id": "dev-15", "display_name": "Convolution Reverb", "name": "convolutionreverb", "kind": "effect", "format": "builtin", "vendor": "Zene Studio", "loadable": true}),
        json!({"id": "dev-16", "display_name": "Recorder", "name": "insertrecorder", "kind": "effect", "format": "builtin", "vendor": "Zene Studio", "loadable": true}),
        json!({"id": "dev-14", "display_name": "Neural Amp Modeler", "name": "neuralamp", "kind": "effect", "format": "builtin", "vendor": "Zene Studio", "loadable": true}),
    ]
}

/// An instrument for a track (Q050-515): `tripleoscillator` (a built-in: no editor of its own, a
/// boolean and a read-only parameter added for the tests' sake) or `vst3instrument` (hosted: it has
/// an editor), with the parameters the engine reports for them (measured, abridged).
pub fn instrument(plugin: &str) -> FDevice {
    let p = |name: &str, value: f64, min: f64, max: f64, step: f64, kind: &'static str, read_only: bool| FParam { name: name.into(), value, min, max, step, kind, read_only };
    let (name, params) = match plugin {
        // W9: the Audio File Processor (it opens a sample file: `plugin.open_file`), abridged.
        "audiofileprocessor" => ("AudioFileProcessor", vec![p("Amplify", 100.0, 0.0, 500.0, 1.0, "number", false), p("Start of sample", 0.0, 0.0, 1.0, 0.0000001, "number", false), p("Reverse sample", 0.0, 0.0, 1.0, 1.0, "boolean", false), p("Loop mode", 0.0, 0.0, 2.0, 1.0, "number", false)]),
        // W9: a second built-in, for a layer (`super::layers`), abridged.
        "kicker" => ("Kicker", vec![p("Start frequency", 150.0, 5.0, 1000.0, 1.0, "number", false), p("End frequency", 40.0, 5.0, 1000.0, 1.0, "number", false), p("Gain", 1.0, 0.1, 5.0, 0.05, "number", false), p("Start from note", 1.0, 0.0, 1.0, 1.0, "boolean", false)]),
        // W9: the one built-in that can run in a client process (`super::hosting`), abridged.
        "zynaddsubfx" => ("ZynAddSubFX", vec![p("Portamento", 0.0, 0.0, 127.0, 1.0, "number", false), p("Filter frequency", 64.0, 0.0, 127.0, 1.0, "number", false), p("Filter resonance", 64.0, 0.0, 127.0, 1.0, "number", false), p("Run in a separate process", 0.0, 0.0, 1.0, 1.0, "boolean", false)]),
        "vst3instrument" => ("Zene VST3 Test Instrument", vec![p("Level", 0.5, 0.0, 1.0, 0.01, "number", false), p("Meter", 0.0, 0.0, 1.0, 0.01, "number", true)]),
        _ => ("TripleOscillator", vec![
            p("Osc 1 volume", 33.0, 0.0, 200.0, 1.0, "number", false),
            p("Osc 1 panning", 0.0, -100.0, 100.0, 1.0, "number", false),
            p("Osc 1 coarse detuning", 0.0, -24.0, 24.0, 1.0, "number", false),
            p("Osc 1 wave shape", 0.0, 0.0, 7.0, 1.0, "number", false),
            p("Osc 2 volume", 33.0, 0.0, 200.0, 1.0, "number", false),
            p("Osc 2 muted", 0.0, 0.0, 1.0, 1.0, "boolean", false),
            p("Output level", 0.0, 0.0, 1.0, 0.01, "number", true),
        ]),
    };
    FDevice { id: "inst".into(), plugin: plugin.into(), name: name.into(), enabled: true, params, model: None }
}

fn params_of(plugin: &str) -> Vec<FParam> {
    let p = |name: &str, value: f64, min: f64, max: f64, step: f64, kind: &'static str| FParam { name: name.into(), value, min, max, step, kind, read_only: false };
    let mut v = vec![p("Effect enabled", 1.0, 0.0, 1.0, 1.0, "boolean"), p("Wet/Dry mix", 1.0, -1.0, 1.0, 0.01, "number")];
    match plugin {
        "amplifier" => v.extend([p("Volume", 100.0, 0.0, 200.0, 0.1, "number"), p("Panning", 0.0, -100.0, 100.0, 0.1, "number")]),
        "neuralamp" => v.extend([p("Decay", 1.0, 1.0, 8000.0, 100.0, "number"), p("Numerator", 4.0, 1.0, 32.0, 1.0, "number"), p("Denominator", 4.0, 1.0, 32.0, 1.0, "number")]),
        _ => v.extend([p("Frequency", 100.0, 50.0, 200.0, 1.0, "number"), p("Gain", 1.0, 0.1, 5.0, 0.05, "number")]),
    }
    v
}

fn bad(msg: String) -> (&'static str, String) {
    ("invalid_args", msg)
}

fn param_json(k: usize, p: &FParam) -> Value {
    let mut v = json!({"index": k, "name": p.name, "value": p.value, "min": p.min, "max": p.max, "step": p.step, "type": p.kind});
    if p.read_only {
        v["read_only"] = json!(true);
    }
    v
}

pub(super) fn device_json(d: &FDevice, i: usize) -> Value {
    let params: Vec<Value> = d.params.iter().enumerate().map(|(k, p)| param_json(k, p)).collect();
    let mut v = json!({"id": d.id, "index": i, "plugin": d.plugin, "display_name": d.name, "enabled": d.enabled, "processing": d.enabled, "wet": 1, "latency_frames": 0, "parameters": params});
    if d.plugin == "neuralamp" {
        let (path, state, status) = model_json(d);
        v["model_path"] = json!(path);
        v["model_state"] = json!(state);
        v["model_status"] = json!(status);
    }
    v
}

/// W19: what a Neural Amp says of its model, in the engine's words (0.4.0-alpha, measured): it loads for a
/// moment, then it is there or it says why not, keeping the path. A file named `48k` stands for one trained
/// at another rate, `lstm` for another network.
fn model_json(d: &FDevice) -> (String, &'static str, String) {
    let Some((path, at)) = &d.model else { return (String::new(), "none", "no model loaded".into()) };
    if at.elapsed() < std::time::Duration::from_millis(120) {
        return (path.clone(), "loading", format!("loading {path}"));
    }
    match path {
        p if p.contains("48k") => (path.clone(), "failed", "load refused: model trained at 48000 Hz, engine runs at 44100 Hz; rate adaptation is not implemented".into()),
        p if p.contains("lstm") => (path.clone(), "failed", "load failed: unsupported architecture 'LSTM' (this build supports WaveNet A1 only)".into()),
        _ => (path.clone(), "loaded", format!("loaded {path} [WaveNet] arrays=1 weights=6 receptive=0 samples trained@44100 Hz")),
    }
}

/// A chain as `dsp.get_state` reports it; an instrument track's instrument rides along (`instrument`).
fn chain_json(target: &str, devices: &[FDevice], inst: Option<&FDevice>) -> Value {
    let mut v = json!({"id": target, "count": devices.len(), "devices": devices.iter().enumerate().map(|(i, d)| device_json(d, i)).collect::<Vec<_>>()});
    if let Some(d) = inst {
        v["instrument"] = json!({"id": "inst", "plugin": d.plugin, "display_name": d.name, "parameters": d.params.iter().enumerate().map(|(k, p)| param_json(k, p)).collect::<Vec<_>>()});
    }
    v
}

fn target_ok(p: &FProject, t: &str) -> bool {
    p.channels.iter().any(|c| c.id == t) || p.tracks.iter().any(|x| x.id == t && matches!(x.kind.as_str(), "instrument" | "sample"))
        // W17: a Pattern Editor track, on the engine of wave 5.
        || (!p.w17.w4 && super::w17::is_pattern_track(p, t))
        // W9: an audio clip's own chain (`clip-<n>`), as the engine (the clip effects dialog).
        || p.clips.iter().any(|c| c.id == t && c.kind == "audio")
}

/// A read this module answers, or `None`.
pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    Some(Ok(match cmd {
        "dsp.get_state" => match a["target"].as_str() {
            Some(t) if !target_ok(p, t) => return Some(Err(("not_found", format!("no track or channel '{t}'")))),
            Some(t) => json!({"count": 1, "chains": [chain_json(t, p.chains.get(t).map_or(&[][..], |v| v.as_slice()), p.instruments.get(t))]}),
            None => {
                let mut targets: Vec<&String> = p.chains.iter().filter(|(_, d)| !d.is_empty()).map(|(t, _)| t).chain(p.instruments.keys()).filter(|t| !super::w17::is_pattern_track(p, t)).collect();
                targets.sort();
                targets.dedup();
                let chains: Vec<Value> = targets.into_iter().map(|t| chain_json(t, p.chains.get(t).map_or(&[][..], |v| v.as_slice()), p.instruments.get(t))).collect();
                json!({"count": chains.len(), "chains": chains})
            }
        },
        // W9: a layer's instrument is addressed as plug-in `layer-<n>` (`super::layers`).
        "plugin.param_get" if a["plugin"].as_str().is_some_and(|x| x.starts_with("layer-")) => return super::layers::read(p, cmd, a),
        "plugin.param_get" => {
            let (d, i) = match find(p, a) {
                Ok(x) => x,
                Err(e) => return Some(Err(e)),
            };
            let k = a["index"].as_i64().unwrap_or(0) as usize;
            let Some(x) = d.params.get(k) else { return Some(Err(("not_found", format!("no parameter {k}")))) };
            let _ = i;
            json!({"plugin": d.id, "device_plugin": d.plugin, "parameter": {"index": k, "name": x.name, "value": x.value, "min": x.min, "max": x.max, "step": x.step, "type": x.kind}})
        }
        _ => return None,
    }))
}

fn find<'a>(p: &'a FProject, a: &Value) -> Result<(&'a FDevice, usize), (&'static str, String)> {
    let t = a["target"].as_str().unwrap_or("");
    let id = a["plugin"].as_str().unwrap_or("");
    p.chains.get(t).and_then(|c| c.iter().position(|d| d.id == id).map(|i| (&c[i], i))).ok_or_else(|| ("not_found", format!("no device '{id}' on '{t}'")))
}

/// An edit this module carries out, or `None`.
pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let s = |k: &str| a[k].as_str().unwrap_or("").to_string();
    Some(Ok(match cmd {
        "track.set_solo" => {
            let (t, on) = (s("track"), a["solo"].as_bool().unwrap_or(false));
            if !p.tracks.iter().any(|x| x.id == t) {
                return Some(Err(("not_found", format!("no track '{t}'"))));
            }
            for x in p.tracks.iter_mut() {
                if x.id == t {
                    x.soloed = on;
                    x.by_solo = false;
                    x.muted = x.muted_own && !on;
                } else if on && x.kind != "automation" {
                    x.soloed = false;
                    x.by_solo = !x.muted_own;
                    x.muted = true;
                } else if !on {
                    x.by_solo = false;
                    x.muted = x.muted_own;
                }
            }
            json!({"track": t, "soloed": on, "tracks": p.tracks.iter().map(|x| json!({"id": x.id, "muted": x.muted, "soloed": x.soloed})).collect::<Vec<_>>()})
        }
        "track.set_mute" => {
            let (t, m) = (s("track"), a["muted"].as_bool().unwrap_or(false));
            let Some(x) = p.tracks.iter_mut().find(|x| x.id == t) else { return Some(Err(("not_found", format!("no track '{t}'")))) };
            if x.by_solo {
                // As the engine: the solo-driven mute is written; the track's own mute is not kept.
                x.muted = m;
                x.by_solo = m;
            } else {
                x.muted_own = m;
                x.muted = m;
            }
            json!({"track": t, "muted": m})
        }
        "track.set_mixer_channel" => {
            let (t, ch) = (s("track"), s("channel"));
            if !p.channels.iter().any(|c| c.id == ch) {
                return Some(Err(("not_found", format!("no channel '{ch}'"))));
            }
            let Some(x) = p.tracks.iter_mut().find(|x| x.id == t) else { return Some(Err(("not_found", format!("no track '{t}'")))) };
            if !matches!(x.kind.as_str(), "instrument" | "sample") {
                return Some(Err(bad(format!("only instrument and sample tracks have a channel; '{t}' is a {} track", x.kind))));
            }
            let prev = x.channel.replace(ch.clone()).unwrap_or_default();
            json!({"track": t, "channel": ch, "previous": prev})
        }
        "mixer.remove_channel" => {
            let ch = s("channel");
            match p.channels.iter().find(|c| c.id == ch) {
                None => return Some(Err(("not_found", format!("no channel '{ch}'")))),
                Some(c) if c.master => return Some(Err(("refused", "the master channel cannot be removed".into()))),
                Some(_) => {}
            }
            p.channels.retain(|c| c.id != ch);
            for t in p.tracks.iter_mut().filter(|t| t.channel.as_deref() == Some(ch.as_str())) {
                t.channel = Some("ch-0".into());
            }
            p.chains.remove(&ch);
            json!({"removed": ch, "count": p.channels.len()})
        }
        "mixer.clear_clips" => json!({"cleared": p.channels.len()}),
        "plugin.load" => {
            // The one fake of `plugin.load`: a parallel chain's device is the rack's (`racks.rs`).
            if a["chain"].as_i64().unwrap_or(0) > 0 {
                return Some(super::racks::load_into_chain(p, a));
            }
            let (t, dev) = (s("target"), s("device"));
            if !dev.starts_with("dev-") {
                return Some(Err(bad(format!("'{dev}' is not a device id of the form dev-<n>"))));
            }
            let Some(e) = effects().into_iter().find(|e| e["id"] == dev.as_str()) else { return Some(Err(("not_found", format!("no device {dev}")))) };
            if e["loadable"] != true {
                return Some(Err(("refused", format!("{} could not be loaded: its plug-in is missing", e["display_name"].as_str().unwrap_or("")))));
            }
            if !target_ok(p, &t) {
                return Some(Err(("not_found", format!("no track or channel '{t}'"))));
            }
            let plugin = e["plugin"].as_str().or(e["name"].as_str()).unwrap_or("").to_string();
            let id = p.next_id("fx");
            let d = FDevice { id: id.clone(), name: e["display_name"].as_str().unwrap_or("").into(), params: params_of(&plugin), plugin: plugin.clone(), enabled: true, model: None };
            let chain = p.chains.entry(t.clone()).or_default();
            let at = a["position"].as_u64().map_or(chain.len(), |x| (x as usize).min(chain.len()));
            chain.insert(at, d);
            json!({"id": id, "target": t, "device": dev, "plugin": plugin, "display_name": e["display_name"], "kind": "effect", "index": at, "chain": 0})
        }
        "plugin.param_set" if a["plugin"] == "inst" => {
            let t = s("target");
            let Some(d) = p.instruments.get_mut(&t) else { return Some(Err(("not_found", format!("target {t} carries no instrument")))) };
            return Some(set_param(d, &t, a));
        }
        "plugin.unload" | "plugin.bypass" | "plugin.move" | "plugin.param_set" => {
            let (t, id) = (s("target"), s("plugin"));
            let Some(chain) = p.chains.get_mut(&t) else { return Some(Err(("not_found", format!("no device '{id}' on '{t}'")))) };
            let Some(i) = chain.iter().position(|d| d.id == id) else { return Some(Err(("not_found", format!("no device '{id}' on '{t}'")))) };
            match cmd {
                "plugin.unload" => {
                    let d = chain.remove(i);
                    json!({"removed": id, "plugin": d.plugin, "index": i, "target": t, "reversible": true, "count": chain.len()})
                }
                "plugin.bypass" => {
                    let off = a["bypass"].as_bool().unwrap_or(false);
                    chain[i].enabled = !off;
                    json!({"plugin": id, "target": t, "enabled": !off, "processing": !off})
                }
                "plugin.move" => {
                    let d = chain.remove(i);
                    let to = (a["position"].as_u64().unwrap_or(0) as usize).min(chain.len());
                    chain.insert(to, d);
                    json!({"plugin": id, "from": i, "position": to})
                }
                _ => {
                    let out = match set_param(&mut chain[i], &t, a) {
                        Ok(v) => v,
                        Err(e) => return Some(Err(e)),
                    };
                    if a["index"].as_i64() == Some(0) {
                        chain[i].enabled = a["value"].as_f64().unwrap_or(0.0) >= 0.5;
                    }
                    out
                }
            }
        }
        _ => return None,
    }))
}

/// `plugin.param_set` on one device, with the engine's refusals: no such index, read-only, outside
/// the range, a fraction on a boolean.
pub(super) fn set_param(d: &mut FDevice, target: &str, a: &Value) -> Reply {
    let k = a["index"].as_i64().unwrap_or(-1);
    let v = a["value"].as_f64().unwrap_or(f64::NAN);
    let Some(x) = usize::try_from(k).ok().and_then(|k| d.params.get_mut(k)) else { return Err(("not_found", format!("no parameter {k}"))) };
    if x.read_only {
        return Err(("refused", format!("parameter '{}' is read-only (the plug-in reports it), so the host does not write it", x.name)));
    }
    if !(x.min..=x.max).contains(&v) {
        return Err(bad(format!("value {v} is outside the range {}..{} of parameter '{}'", x.min, x.max, x.name)));
    }
    if x.kind == "boolean" && v.fract() != 0.0 {
        return Err(bad(format!("parameter '{}' is a boolean: {v} is not 0 or 1", x.name)));
    }
    let prev = std::mem::replace(&mut x.value, v);
    Ok(json!({"plugin": d.id, "target": target, "previous": prev, "parameter": param_json(k as usize, x)}))
}

/// The product of every enabled amplifier on a channel's chain and its tracks' chains (the fake's
/// render applies it): what an inserted or bypassed effect does to the signal, in one number.
pub fn chain_gain(p: &FProject, target: &str) -> f64 {
    p.chains.get(target).map_or(1.0, |c| c.iter().map(FDevice::gain).product())
}
