//! W9: a layer's instrument opened from the layer rack (the Qt layer rack's Open button,
//! `LayerRackPanel.cpp`): the parameters of layer `layer-<n>` of the selected instrument track, in
//! their groups (the instrument panel's rule, `synth_ui::groups`), each stepped by the engine's step
//! (a boolean a switch); the engine refuses a value outside the range in its words.
//!
//! The engine has no read that lists a layer's parameters (`dsp.get_state` reports the track's own
//! instrument only): each is read with `plugin.param_get {plugin: layer-<n>, index}`, a block of
//! indexes at a time until the engine says there is no such index, and every set is
//! `plugin.param_set` on that plug-in id (one undo step). The base layer is the track's own
//! instrument: its panel is the Synth view.

use rune::El;
use serde_json::{Value, json};

use crate::desk::DeskView;
use crate::desk_ui::{column, note};
use crate::mixer_model::ParamView;
use crate::state::*;
use crate::theme::*;
use crate::ui::section;

/// More parameters than this are not read (Monstro, the largest built-in, has 123).
const MOST: i64 = 256;

/// The layer whose instrument is open (`layer-<n>`).
pub fn open(s: &App) -> Option<String> {
    s.desk.choice("ins-layer-open").filter(|x| x.starts_with("layer-") && *x != "layer-0").map(String::from)
}

fn get(tr: &str, layer: &str, i: i64) -> Value {
    json!({"target": tr, "plugin": layer, "index": i})
}

/// The parameters read so far: every index from 0 up to the first not answered.
fn read(d: &DeskView, tr: &str, layer: &str) -> Vec<Value> {
    (0..MOST).map_while(|i| d.get("plugin.param_get", &get(tr, layer, i)).map(|v| v["parameter"].clone())).collect()
}

/// Indexes asked ahead of the ones answered (several reads fly at once: the desk's bound).
const AHEAD: i64 = 32;

/// The reads of an open layer: what is shown, and a block of further indexes until the engine
/// refuses one (then exactly the parameters it has).
pub fn wants(s: &App, tr: &str) -> Vec<(String, Value)> {
    let (Some(layer), Some(d)) = (open(s), s.engine.desk()) else { return Vec::new() };
    let n = read(d, tr, &layer).len() as i64;
    let done = n >= MOST || d.failure("plugin.param_get", &get(tr, &layer, n)).is_some();
    (0..if done { n } else { (n + AHEAD).min(MOST) }).map(|i| ("plugin.param_get".to_string(), get(tr, &layer, i))).collect()
}

pub fn layer_col(s: &App, t: &Theme, d: &DeskView, tr: &str, layer: &str, name: &str) -> El {
    let mut c = column(t, "ins-layer", &format!("{layer}: {name}"), Some(330.0));
    let ps = read(d, tr, layer);
    let n = ps.len() as i64;
    match d.failure("plugin.param_get", &get(tr, layer, n)) {
        Some(why) if n == 0 => return c.child(note(t, why.to_string())),
        None if n < MOST => c = c.child(note(t, format!("Reading the parameters ({n} so far)..."))),
        _ => {}
    }
    let views: Vec<ParamView> = ps.iter().map(|p| ParamView { index: p["index"].as_i64().unwrap_or(0), name: p["name"].as_str().unwrap_or("").to_string(), value: p["value"].as_f64().unwrap_or(0.0), min: p["min"].as_f64().unwrap_or(0.0), max: p["max"].as_f64().unwrap_or(1.0), step: p["step"].as_f64().unwrap_or(0.0), boolean: p["type"] == "boolean", read_only: p["read_only"] == true }).collect();
    for (g, members) in crate::synth_ui::groups(&views) {
        let rows: Vec<Value> = members.iter().filter_map(|m| ps.iter().find(|p| p["index"].as_i64() == Some(m.index)).cloned()).collect();
        c = c.child(section(t, &g)).child(crate::clipfx_ui::params(s, t, "layer", "Layer Parameter", tr, layer, &format!("{name} {g}"), &rows));
    }
    let _ = s;
    c
}
