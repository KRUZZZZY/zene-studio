//! The mixer's engine facts beside the UI model (Q050-511): what a strip's channel is, where it
//! sends, its device chains, whether another track's solo silences it, and the effect catalogue.
//!
//! The UI model (`model::Track`) keeps what the user edits continuously (volume, pan, mute, solo:
//! diffed and streamed by `zene_sync`). Everything here is read from the engine's store at each
//! projection (`build`) and changed only through [`MixerIntent`]s the engine carries out, so a
//! device chain or a channel assignment is never a UI guess. Engine ids travel back unchanged: the
//! UI never builds one.
//!
//! The parameter list is the generic seam Q050-515 replaces with the full parameter view: it reads
//! [`DeviceView::params`] and sends [`MixerIntent::Param`], nothing else.

use std::collections::HashMap;

use serde_json::Value;
#[cfg(unix)]
use serde_json::json;
#[cfg(unix)]
use zene_link::store::model::EProject;
#[cfg(unix)]
use zene_link::{Completion, Connection};

use crate::model::TrackId;
#[cfg(unix)]
use crate::zene_view::{CH_BASE, ViewMaps};

/// A mixer or device edit the engine carries out (each one UI step; the engine's undo steps are
/// stated per variant).
#[derive(Clone, Debug, PartialEq)]
pub enum MixerIntent {
    /// A channel of its own for a track on the master or a shared channel: `mixer.add_channel`
    /// then `track.set_mixer_channel` (two engine undo steps, undone together).
    OwnChannel { track: TrackId, local: u32 },
    /// An empty channel (a bus to route tracks into): `mixer.add_channel`, one step.
    AddChannel { local: u32 },
    /// `mixer.remove_channel` (its tracks go to the master), one step.
    RemoveChannel { channel: String },
    /// `track.set_mixer_channel`: the track feeds `channel` (an engine id, the master included).
    RouteTrack { track: TrackId, channel: String },
    /// `plugin.load {target, device}`, one step.
    Insert { target: String, device: String, name: String, local: u32 },
    Remove { target: String, plugin: String },
    Bypass { target: String, plugin: String, bypass: bool },
    /// To slot `position` (0 first) of its chain.
    Move { target: String, plugin: String, position: usize },
    /// `plugin.param_set` by index, in the engine's range (it refuses anything outside).
    Param { target: String, plugin: String, index: i64, value: f64 },
}

#[derive(Clone, Debug, PartialEq)]
pub struct ParamView {
    pub index: i64,
    pub name: String,
    pub value: f64,
    pub min: f64,
    pub max: f64,
    pub step: f64,
    pub boolean: bool,
    pub read_only: bool,
}

#[derive(Clone, Debug, PartialEq)]
pub struct DeviceView {
    pub id: String,
    pub name: String,
    pub enabled: bool,
    /// Sent, not yet named by the engine.
    pub pending: bool,
    pub params: Vec<ParamView>,
}

#[derive(Clone, Debug, PartialEq)]
pub struct ChainView {
    /// The engine target (`trk-<n>` or `ch-<n>`).
    pub target: String,
    /// "Track effects" or "Channel inserts".
    pub title: String,
    pub devices: Vec<DeviceView>,
}

#[derive(Clone, Debug, PartialEq)]
pub struct SendView {
    pub to: String,
    pub amount: f64,
    pub pre_fader: bool,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct StripInfo {
    /// The engine channel the strip controls (its own, or the bus/master's).
    pub channel: Option<String>,
    /// For a track: the channel it feeds (engine id and name), the master included.
    pub feeds: Option<(String, String)>,
    /// Silenced by another track's solo (the engine's `muted_by_solo`), apart from its own mute.
    pub by_solo: bool,
    pub sends: Vec<SendView>,
    pub chains: Vec<ChainView>,
}

#[derive(Clone, Debug, PartialEq)]
pub struct EffectEntry {
    /// The catalogue's `dev-<n>` (what `plugin.load` takes).
    pub device: String,
    pub name: String,
    /// Why it cannot be inserted, as the engine says (`None`: loadable).
    pub problem: Option<String>,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct MixerView {
    pub strips: HashMap<TrackId, StripInfo>,
    /// Every channel a track can feed: (engine id, name), the master first.
    pub channels: Vec<(String, String)>,
    /// The tracks soloed now, by name (for "silenced by the solo of ...").
    pub soloists: Vec<String>,
    pub catalog: Vec<EffectEntry>,
    /// Why the catalogue is empty (still being read, or the engine's refusal).
    pub catalog_note: Option<String>,
    /// The device chains have been read at least once.
    pub chains_known: bool,
    /// Bumped with every rebuild (the view re-runs).
    pub version: u64,
}

impl MixerView {
    pub fn strip(&self, id: TrackId) -> Option<&StripInfo> {
        self.strips.get(&id)
    }
    pub fn device(&self, target: &str, plugin: &str) -> Option<&DeviceView> {
        self.strips.values().flat_map(|s| s.chains.iter()).filter(|c| c.target == target).flat_map(|c| c.devices.iter()).find(|d| d.id == plugin)
    }
}

/// The effect catalogue: one `plugin.list {kind: effect}` per connection (built-ins, LADSPA, LV2...).
#[cfg(unix)]
#[derive(Default)]
pub struct Catalog {
    pub entries: Vec<EffectEntry>,
    pub note: Option<String>,
    req: Option<u64>,
    pub version: u64,
}

#[cfg(unix)]
impl Catalog {
    pub fn start(&mut self, conn: &Connection) {
        self.entries.clear();
        self.note = Some("Reading the engine's effects...".into());
        self.req = conn.send("plugin.list", json!({"kind": "effect"})).ok();
        self.version += 1;
    }
    pub fn on_completion(&mut self, c: &Completion) -> bool {
        if self.req != Some(c.id) {
            return false;
        }
        self.req = None;
        self.version += 1;
        match &c.result {
            Ok(v) => {
                self.entries = parse_catalog(v);
                self.note = self.entries.is_empty().then(|| "The engine lists no effects".to_string());
            }
            Err(e) => self.note = Some(format!("The engine's effect list could not be read: {e}")),
        }
        true
    }
}

pub fn parse_catalog(v: &Value) -> Vec<EffectEntry> {
    let mut out: Vec<EffectEntry> = v["devices"]
        .as_array()
        .into_iter()
        .flatten()
        .filter(|d| d["kind"].as_str().is_none_or(|k| k == "effect"))
        .filter_map(|d| {
            let device = d["id"].as_str().filter(|x| !x.is_empty())?.to_string();
            let name = d["display_name"].as_str().filter(|x| !x.is_empty()).or(d["name"].as_str()).unwrap_or(&device).to_string();
            let problem = (d["loadable"].as_bool() == Some(false)).then(|| d["reason"].as_str().filter(|r| !r.is_empty()).unwrap_or("the engine reports it as not loadable (missing or failed to load)").to_string());
            Some(EffectEntry { device, name, problem })
        })
        .collect();
    // Built-ins first (the engine lists formats in its own order); a stable order for the picker.
    out.sort_by_key(|e| e.problem.is_some());
    out
}

#[cfg(unix)]
fn chain(v: &EProject, target: &str, title: &str) -> ChainView {
    let devices = v.chains.get(target).map_or(Vec::new(), |list| {
        list.iter()
            .map(|d| DeviceView {
                id: d.id.clone(),
                name: d.name.clone(),
                enabled: d.enabled,
                pending: d.id.starts_with('~'),
                params: d.params.iter().map(|p| ParamView { index: p.index, name: p.name.clone(), value: p.value, min: p.min, max: p.max, step: p.step, boolean: p.kind == "boolean", read_only: p.read_only }).collect(),
            })
            .collect()
    });
    ChainView { target: target.to_string(), title: title.to_string(), devices }
}

/// The mixer facts of `v` for the UI strips `maps` names.
#[cfg(unix)]
pub fn build(v: &EProject, maps: &ViewMaps, catalog: &Catalog) -> MixerView {
    let name_of = |ch: &str| v.channel(ch).map_or_else(|| ch.to_string(), |c| c.name.clone());
    let sends = |ch: &str| v.channel(ch).map_or(Vec::new(), |c| c.routes.iter().map(|r| SendView { to: name_of(&r.to), amount: r.amount, pre_fader: r.pre_fader }).collect());
    let mut strips = HashMap::new();
    for (id, trk) in &maps.tracks {
        let Some(t) = v.track(trk) else { continue };
        let own = maps.channel(*id).map(String::from);
        let mut chains = Vec::new();
        if matches!(t.kind.as_str(), "instrument" | "sample") {
            chains.push(chain(v, trk, "Track effects"));
        }
        if let Some(ch) = &own {
            chains.push(chain(v, ch, "Channel inserts"));
        }
        let info = StripInfo {
            feeds: t.channel.as_ref().map(|c| (c.clone(), name_of(c))),
            by_solo: t.muted_by_solo,
            sends: own.as_deref().map(sends).unwrap_or_default(),
            channel: own,
            chains,
        };
        strips.insert(*id, info);
    }
    for (id, ch) in maps.channels.iter().filter(|(id, _)| **id >= CH_BASE && !maps.tracks.contains_key(id)) {
        strips.insert(*id, StripInfo { channel: Some(ch.clone()), feeds: None, by_solo: false, sends: sends(ch), chains: vec![chain(v, ch, "Channel inserts")] });
    }
    let mut channels: Vec<(String, String)> = v.channels.iter().map(|c| (c.id.clone(), c.name.clone())).collect();
    channels.sort_by_key(|c| !v.channel(&c.0).is_some_and(|x| x.is_master));
    MixerView {
        strips,
        channels,
        soloists: v.tracks.iter().filter(|t| t.soloed).map(|t| t.name.clone()).collect(),
        catalog: catalog.entries.clone(),
        catalog_note: catalog.note.clone(),
        chains_known: v.chains_known,
        version: 0,
    }
}

/// A value as the engine's step allows: `v` moved by `steps` steps, kept inside min..max.
pub fn param_step(p: &ParamView, steps: f64) -> f64 {
    let step = if p.boolean { 1.0 } else if p.step > 0.0 { p.step } else { (p.max - p.min) / 100.0 };
    let v = p.value + steps * step;
    let v = if p.step > 0.0 { ((v - p.min) / p.step).round() * p.step + p.min } else { v };
    v.clamp(p.min, p.max)
}

/// A parameter's value as text (a boolean is On/Off; a number keeps its step's precision).
pub fn param_text(p: &ParamView) -> String {
    if p.boolean {
        return if p.value >= 0.5 { "On".into() } else { "Off".into() };
    }
    let decimals = if p.step >= 1.0 || p.step <= 0.0 { 0 } else { (-p.step.log10()).ceil().clamp(0.0, 4.0) as usize };
    format!("{:.*}", decimals, p.value)
}
