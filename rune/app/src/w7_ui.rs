//! The UI side of W7 (`w7.rs`): the panels' own state, the one command they go through
//! (`Command::W7`), the targets and reread scopes of the W7 forms, and the views each panel asks
//! the engine for once a frame. Every action becomes an engine command through the W4 tools link:
//! a journalled one is one engine undo step and one UI step named here; the others change no
//! history. Nothing is shown before the engine answers except a gesture in progress.

use serde_json::{Value, json};
use zene_link::store::Scope;

use crate::model::*;
use crate::state::App;
use crate::tool_table::{Kind, Src, Target, Tool};
use crate::tools::{ToolAsk, ToolEdit, ToolKey};
use crate::tools_ui::{Panel, TCmd};
use crate::w7::{WKey, e_ticks, eclip, etrack};

/// The W7 panels' interface state (nothing here is project state).
#[derive(Default)]
pub struct W7Ui {
    /// Take lanes: the lane row and the tick (engine ticks) the keyboard is at, and a marked start.
    pub lane_row: usize,
    pub cursor: i64,
    pub anchor: Option<i64>,
    /// A swipe along a lane in progress: (row, from, to) in engine ticks, sent at its end.
    pub swipe: Option<(usize, i64, i64)>,
    /// A composite edge dragged: (the boundary's tick, where it is now), sent at the end.
    pub edge: Option<(i64, i64)>,
    pub takes_rect: [f32; 4],
    /// The sample editor's clip (the selected audio clip when it was opened or selected).
    pub sample_clip: Option<ClipId>,
    /// The selected source frames `[from, to)`.
    pub sel: Option<(i64, i64)>,
    pub wave_rect: [f32; 4],
    /// A warp marker dragged: (its source frame, the clip-relative offset now, engine ticks).
    pub marker: Option<(i64, i64)>,
    pub spectro: bool,
    /// The source frames the waveform shows (`None`: all of them).
    pub view: Option<(i64, i64)>,
    /// The range gain the sample editor applies (dB).
    pub gain_db: f64,
    /// The panel widths the views were last drawn for (a layout that changes them reruns the view).
    pub seen_w: (f32, f32),
    /// The newest file retrospective capture wrote.
    pub retro_file: Option<String>,
    /// Integration fix: the value an engine-state toggle (MIDI arm, retrospective capture) last sent
    /// and when, so a second press before the engine's state is read again sends the opposite of the
    /// first instead of repeating it (`rec_extras::fresh_toggle`).
    pub sent_toggles: Vec<(String, bool, std::time::Instant, bool, u64)>,
}

#[derive(Clone, Debug, PartialEq)]
pub enum WCmd {
    // take lanes (`takes_view.rs`)
    LaneRow(i32),
    Cursor(i64),
    Mark,
    CompMarked,
    CycleHere(&'static str),
    /// Comp a lane over a range (engine ticks): `comp.select`.
    Comp { lane: i64, begin: i64, end: i64 },
    MoveEdge { tick: i64, to: i64 },
    Audition(Option<i64>),
    AddLane,
    RemoveLane(i64),
    Assign(i64),
    PlayAll(bool),
    SplitPasses,
    Rebuild,
    Consolidate,
    /// Choose which pass of a recorded take group plays (`comp.take_select`).
    UseTake { clip: String, lane: i64 },
    /// At the play head on the selected track (the Record menu's Next/Previous Take Here).
    TakeHere(&'static str),
    // the sample editor (`wave_edit.rs`)
    OpenSample,
    Select(Option<(i64, i64)>),
    SelectAll,
    /// Zoom the waveform: 1 in (to the selection, else half), -1 out (twice), 0 the whole source.
    Zoom(i32),
    RangeOp(&'static str),
    Gain(f64),
    Whole(&'static str),
    SplitStereo,
    Spectro,
    WarpAdd,
    WarpMove { frame: i64, offset: i64 },
    WarpRemove(i64),
    WarpQuantize,
    StretchNext,
    TempoMode,
    // the Record panel's extra sections (`rec_extras.rs`)
    /// Show the Record panel with one of its forms open (the Record menu's "..." items).
    Form(&'static str),
    PunchHere(&'static str),
    PunchClear,
    PunchFromLoop,
    ArmAll(bool),
    MidiArm(TrackId, bool),
    MidiCommit,
    RetroArm(bool),
    RetroWrite,
    RetroPlace,
    MidiRetroArm(bool),
    SamplerStop,
    Restore(Value),
    // the Audio panel (`audio_view.rs`)
    FreezeAll,
    VideoRemove(String),
    VideoHere(String),
    StemCancel(i64),
    StemTracks(i64),
    /// Fetch the separation model the engine names (it refuses when offline; tests never press it).
    StemDownload,
    /// Write a completed job's four stems into the Write Stems form's folder (integration with W5).
    StemWrite(i64),
}

pub fn key(k: WKey) -> ToolKey {
    ToolKey::W7(k)
}

/// The engine's answer for a view (`None` before it is read).
pub fn got(s: &App, k: WKey) -> Option<&Value> {
    s.engine.tools()?.get(&ToolKey::W7(k))
}

/// The engine's refusal of a read, or "Reading..." while it is awaited.
pub fn why(s: &App, k: WKey) -> String {
    s.engine.tools().and_then(|v| v.errors.get(&ToolKey::W7(k)).cloned()).unwrap_or_else(|| "Reading the engine's answer...".into())
}

fn edit(cmd: &'static str, args: Value, scopes: Vec<Scope>, refresh: Vec<WKey>) -> ToolAsk {
    ToolAsk::Edit(ToolEdit { cmd, args, scopes, refresh: refresh.into_iter().map(key).collect(), ..Default::default() })
}

fn plain(cmd: &'static str, args: Value, refresh: Vec<WKey>) -> ToolAsk {
    ToolAsk::Do { cmd, args, refresh: refresh.into_iter().map(key).collect() }
}

impl App {
    pub fn w7_panel(&self) -> Option<Panel> {
        self.w4_panel().filter(|p| matches!(p, Panel::Takes | Panel::Sample | Panel::Audio | Panel::Capture))
    }
    /// The Record Options panel (the Record menu's options, MIDI recording, captures) is shown.
    pub fn record_shown(&self) -> bool {
        self.w7_panel() == Some(Panel::Capture)
    }
    /// The one selected audio clip.
    pub fn sel_audio_clip(&self) -> Option<ClipId> {
        match &self.sel {
            crate::state::Selection::Clips(v) if v.len() == 1 => self.project.clip(v[0]).filter(|c| !c.is_midi() && matches!(c.kind, ClipKind::Audio { .. })).map(|c| c.id),
            _ => None,
        }
    }
    /// The sample editor's clip: the selected audio clip, else the one it last showed (while it exists).
    pub fn sample_clip(&self) -> Option<ClipId> {
        self.sel_audio_clip().or(self.w7.sample_clip.filter(|c| self.project.clip(*c).is_some()))
    }
    /// The track the take lanes show: the selected track when it is an audio or instrument track.
    pub fn takes_track(&self) -> Option<TrackId> {
        self.focus_track().filter(|t| self.project.track(*t).is_some_and(|t| matches!(t.kind, TrackKind::Audio | TrackKind::Instrument)))
    }
    pub(crate) fn w7_send(&mut self, ask: ToolAsk, label: Option<&'static str>) {
        self.run_tool(TCmd::Ask(ask, label));
    }
    fn w7_need_track(&mut self) -> Option<String> {
        let t = self.takes_track().and_then(etrack);
        if t.is_none() {
            self.status = "Select an audio or instrument track first".into();
        }
        t
    }
    fn w7_need_clip(&mut self) -> Option<(ClipId, String)> {
        let c = self.sample_clip().and_then(|c| eclip(c).map(|e| (c, e)));
        if c.is_none() {
            self.status = "Select one audio clip first (the sample editor works on its source)".into();
        }
        c
    }
    fn comp_keys(&self) -> Vec<WKey> {
        self.takes_track().map(WKey::Comp).into_iter().collect()
    }
    fn clip_scopes(&self, c: ClipId) -> Vec<Scope> {
        self.project.clip(c).and_then(|c| etrack(c.track)).map(|t| vec![Scope::Clips(t)]).unwrap_or_default()
    }

    pub fn run_w7(&mut self, c: WCmd) {
        match c {
            WCmd::LaneRow(_) | WCmd::Cursor(_) | WCmd::Mark | WCmd::CompMarked | WCmd::CycleHere(_) | WCmd::Comp { .. } | WCmd::MoveEdge { .. } | WCmd::Audition(_) | WCmd::AddLane | WCmd::RemoveLane(_) | WCmd::Assign(_) | WCmd::PlayAll(_) | WCmd::SplitPasses | WCmd::Rebuild | WCmd::Consolidate | WCmd::UseTake { .. } | WCmd::TakeHere(_) => self.run_takes(c),
            WCmd::OpenSample | WCmd::Select(_) | WCmd::SelectAll | WCmd::Zoom(_) | WCmd::RangeOp(_) | WCmd::Gain(_) | WCmd::Whole(_) | WCmd::SplitStereo | WCmd::Spectro | WCmd::WarpAdd | WCmd::WarpMove { .. } | WCmd::WarpRemove(_) | WCmd::WarpQuantize | WCmd::StretchNext | WCmd::TempoMode => self.run_sample(c),
            _ => self.run_record_audio(c),
        }
    }

    fn run_takes(&mut self, c: WCmd) {
        let rows = crate::takes_view::lanes(self);
        match c {
            WCmd::LaneRow(by) => self.w7.lane_row = (self.w7.lane_row as i32 + by).clamp(0, rows.len().saturating_sub(1) as i32) as usize,
            WCmd::Cursor(by) => self.w7.cursor = (self.w7.cursor + by).max(0),
            WCmd::Mark => self.w7.anchor = if self.w7.anchor.is_some() { None } else { Some(self.w7.cursor) },
            WCmd::CompMarked => {
                let (Some(a), Some(&lane)) = (self.w7.anchor, rows.get(self.w7.lane_row)) else {
                    self.status = "Mark a start first (Shift), move to the end, then Enter".into();
                    return;
                };
                let (b, e) = (a.min(self.w7.cursor), a.max(self.w7.cursor));
                self.w7.anchor = None;
                self.run_takes(WCmd::Comp { lane, begin: b, end: e });
            }
            WCmd::Comp { lane, begin, end } => {
                if end <= begin {
                    self.status = "That range is empty: nothing to comp".into();
                    return;
                }
                let Some(t) = self.w7_need_track() else { return };
                self.status = format!("Comping {} to {} from lane {}", bar_beat(begin * 10), bar_beat(end * 10), lane + 1);
                self.w7_send(edit("comp.select", json!({"track": t, "begin": begin, "end": end, "lane": lane}), vec![], self.comp_keys()), Some("Comp Takes"));
            }
            WCmd::CycleHere(dir) => {
                let Some(t) = self.w7_need_track() else { return };
                let tick = self.w7.cursor;
                self.w7_send(edit("comp.cycle", json!({"track": t, "tick": tick, "direction": dir}), vec![], self.comp_keys()), Some("Cycle Take"));
            }
            WCmd::TakeHere(dir) => {
                let Some(t) = self.w7_need_track() else { return };
                let tick = e_ticks(self.position());
                self.w7_send(edit("comp.cycle", json!({"track": t, "tick": tick, "direction": dir}), vec![], self.comp_keys()), Some("Cycle Take"));
            }
            WCmd::MoveEdge { tick, to } => {
                let Some(t) = self.w7_need_track() else { return };
                self.w7_send(edit("comp.move_edge", json!({"track": t, "tick": tick, "to": to}), vec![], self.comp_keys()), Some("Move Comp Edge"));
            }
            WCmd::Audition(lane) => {
                let Some(t) = self.w7_need_track() else { return };
                let tr = self.takes_track().unwrap_or(0);
                self.w7_send(plain("comp.audition", json!({"track": t, "lane": lane.unwrap_or(-1)}), vec![WKey::Comp(tr)]), None);
                self.status = match lane { Some(l) => format!("Auditioning lane {}: its takes play whole, the other lanes are silent (nothing is heard on the Dummy device)", l + 1), None => "Playing the comp again".into() };
            }
            WCmd::AddLane => {
                let Some(t) = self.w7_need_track() else { return };
                let name = format!("Take {}", rows.len() + 1);
                self.w7_send(edit("comp.lane_add", json!({"track": t, "name": name}), vec![], self.comp_keys()), Some("Add Take Lane"));
            }
            WCmd::RemoveLane(lane) => {
                let Some(t) = self.w7_need_track() else { return };
                self.w7_send(edit("comp.lane_remove", json!({"track": t, "lane": lane}), vec![], self.comp_keys()), Some("Remove Take Lane"));
            }
            WCmd::Assign(lane) => {
                let Some((cid, ec)) = self.sel_clip_any() else {
                    self.status = "Select the clip to put on this lane first".into();
                    return;
                };
                let scopes = self.clip_scopes(cid);
                self.w7_send(edit("comp.assign", json!({"clip": ec, "lane": lane}), scopes, self.comp_keys()), Some("Assign Take"));
            }
            WCmd::PlayAll(on) => {
                let Some(t) = self.w7_need_track() else { return };
                self.w7_send(edit("comp.play_all_takes", json!({"track": t, "enabled": on}), vec![], self.comp_keys()), Some("Play All Takes"));
            }
            WCmd::SplitPasses => {
                let Some((cid, ec)) = self.sel_clip_any() else {
                    self.status = "Select the loop-recorded clip first".into();
                    return;
                };
                let scopes = self.clip_scopes(cid);
                self.w7_send(edit("comp.split_passes", json!({"clip": ec}), scopes, self.comp_keys()), Some("Split Passes into Takes"));
            }
            WCmd::UseTake { clip, lane } => {
                let scopes = self.takes_track().and_then(etrack).map(Scope::Clips).into_iter().collect();
                self.w7_send(edit("comp.take_select", json!({"clip": clip, "lane": lane}), scopes, self.comp_keys()), Some("Use Take"));
            }
            WCmd::Rebuild => {
                let Some(t) = self.w7_need_track() else { return };
                self.w7_send(edit("comp.rebuild", json!({"track": t}), vec![], self.comp_keys()), Some("Rebuild Comp"));
            }
            WCmd::Consolidate => {
                let Some(t) = self.w7_need_track() else { return };
                let span = self.takes_track().and_then(|tr| got(self, WKey::Comp(tr))).map(|v| (v["composite"]["begin"].as_i64().unwrap_or(0), v["composite"]["end"].as_i64().unwrap_or(0)));
                match span {
                    Some((b, e)) if e > b => self.w7_send(edit("clip.consolidate", json!({"track": t, "start": b, "end": e}), vec![Scope::Clips(t.clone())], self.comp_keys()), Some("Consolidate Comp")),
                    _ => self.status = "There is no comp to consolidate yet: swipe a range on a lane first".into(),
                }
            }
            _ => {}
        }
    }

    /// The one selected clip of any kind, with its engine id.
    fn sel_clip_any(&self) -> Option<(ClipId, String)> {
        match &self.sel {
            crate::state::Selection::Clips(v) if v.len() == 1 => eclip(v[0]).map(|e| (v[0], e)),
            _ => None,
        }
    }

    fn run_sample(&mut self, c: WCmd) {
        if let WCmd::OpenSample = c {
            match self.sel_audio_clip() {
                Some(id) => {
                    self.w7.sample_clip = Some(id);
                    self.w7.sel = None;
                    self.w7.view = None;
                    if self.w7_panel() != Some(Panel::Sample) {
                        self.show_w4(Panel::Sample);
                    }
                }
                None => self.status = "Select one audio clip to open it in the sample editor".into(),
            }
            return;
        }
        match c {
            WCmd::Select(r) => {
                self.w7.sel = r.filter(|(a, b)| b > a);
                return;
            }
            WCmd::Spectro => {
                self.w7.spectro = !self.w7.spectro;
                return;
            }
            WCmd::Gain(by) => {
                self.w7.gain_db = ((self.w7.gain_db + by) * 10.0).round() / 10.0;
                return;
            }
            _ => {}
        }
        let Some((cid, ec)) = self.w7_need_clip() else { return };
        self.w7.sample_clip = Some(cid);
        crate::wave_edit::act(self, cid, ec, c);
    }

    fn run_record_audio(&mut self, c: WCmd) {
        crate::rec_extras::act(self, c);
    }
}

/// The values of the W7 choice fields.
pub fn choices(s: &App, kind: Kind) -> Vec<String> {
    let chans = s.engine.mixer_view().map(|m| m.channels.clone()).unwrap_or_default();
    match kind {
        Kind::Choice(Src::Buses) => chans.into_iter().skip(1).map(|c| c.0).collect(),
        Kind::Choice(Src::Targets) => s.project.tracks.iter().filter_map(|t| etrack(t.id)).chain(chans.into_iter().map(|c| c.0)).collect(),
        _ => Vec::new(),
    }
}

/// The selected track or clip as the form's target argument.
pub fn target(s: &App, tl: &Tool, e: &mut ToolEdit) -> Result<(), String> {
    match tl.target {
        Target::SelTrack | Target::SelTarget => {
            let t = s.focus_track().and_then(etrack).ok_or_else(|| format!("{}: select a track first", tl.title))?;
            e.args[if tl.target == Target::SelTarget { "target" } else { "track" }] = json!(t);
        }
        Target::AudioClip => {
            let c = s.sel_audio_clip().or(s.sample_clip()).and_then(eclip).ok_or_else(|| format!("{}: select one audio clip first", tl.title))?;
            e.args["clip"] = json!(c);
        }
        _ => {}
    }
    Ok(())
}

/// After the arguments: a file argument left empty takes the selected clip's file (detect, stems);
/// the store scopes and views each W7 command makes stale.
pub fn complete(s: &App, tl: &Tool, e: &mut ToolEdit) -> Result<(), String> {
    if !crate::w7::W7_TOOLS.iter().any(|x| x.cmd == tl.cmd) {
        return Ok(());
    }
    let file_arg = match tl.cmd {
        "detect.analyze" | "detect.apply" => Some("path"),
        "stem.job_start" => Some("source"),
        _ => None,
    };
    if tl.cmd == "sample.edit_range" && (e.args.get("from").is_none() || e.args.get("to").is_none()) {
        let (a, b) = s.w7.sel.ok_or("Edit a Range: type From and To, or select a range on the waveform")?;
        e.args["from"] = json!(a);
        e.args["to"] = json!(b);
    }
    if tl.cmd == "sample.edit_range" && e.args["op"] != "gain" {
        if let Some(o) = e.args.as_object_mut() {
            o.remove("gain_db");
        }
    }
    if let Some(a) = file_arg.filter(|a| e.args.get(*a).is_none()) {
        let path = s.sel_audio_clip().and_then(|c| got(s, WKey::ClipState(c))).and_then(|v| v["path"].as_str()).filter(|p| !p.is_empty());
        e.args[a] = json!(path.ok_or_else(|| format!("{}: type the audio file, or select an audio clip that plays a file", tl.title))?);
    }
    let track = e.args["track"].as_str().or(e.args["target"].as_str()).map(String::from)
        .or_else(|| e.args["clip"].as_str().and_then(|c| c.strip_prefix("clip-")).and_then(|n| n.parse().ok()).and_then(|c| s.project.clip(c)).and_then(|c| etrack(c.track)));
    let group = tl.cmd.split('.').next().unwrap_or("");
    let mut scopes = Vec::new();
    match group {
        "clip" | "comp" | "sample" | "warp" => scopes.extend(track.clone().map(Scope::Clips)),
        "freeze" | "bounce" | "stem" | "video" => scopes.extend([Scope::Tracks, Scope::Mixer]),
        "detect" => scopes.extend([Scope::Transport, Scope::Project]),
        "midi" => scopes.extend(track.clone().map(Scope::Clips)),
        _ => {}
    }
    if matches!(tl.cmd, "clip.audio_to_midi" | "clip.slice_to_instrument") {
        scopes.push(Scope::Tracks);
    }
    if group == "freeze" {
        scopes.extend(track.map(Scope::Clips));
    }
    e.scopes.extend(scopes);
    let refresh: Vec<WKey> = match group {
        "transport" => vec![WKey::Punch, WKey::RecOptions, WKey::Metronome],
        "freeze" | "bounce" => vec![WKey::Tracks],
        "stem" => vec![WKey::StemJobs, WKey::Stem],
        "video" => vec![WKey::Video],
        "detect" => vec![WKey::Detect],
        "pdc" => vec![WKey::Pdc],
        "record" | "midi" | "track" => vec![WKey::Retro, WKey::MidiRetro, WKey::Sampler, WKey::MidiCapture],
        _ => Vec::new(),
    };
    e.refresh.extend(refresh.into_iter().map(key));
    Ok(())
}

/// Once a frame: the drawn panels measure their width in `on_layout`; when it changed since they were
/// drawn, the view must run again (true) so the lanes and the waveform span the panel.
pub fn layout_changed(s: &mut App) -> bool {
    let now = (s.w7.takes_rect[2].round(), s.w7.wave_rect[2].round());
    if now == s.w7.seen_w {
        return false;
    }
    s.w7.seen_w = now;
    true
}

/// The catalogue is wanted while a W7 panel (forms with engine enumerations) is shown.
pub fn needs_schemas(s: &App) -> bool {
    s.w7_panel().is_some() || s.record_shown()
}

/// The views shown this frame.
pub fn wants(s: &App) -> Vec<ToolKey> {
    let mut w: Vec<WKey> = Vec::new();
    if s.record_shown() {
        w.extend([WKey::Punch, WKey::RecOptions, WKey::Metronome, WKey::MidiCapture, WKey::Retro, WKey::MidiRetro, WKey::Sampler, WKey::MeterInput, WKey::Pdc]);
    }
    match s.w7_panel() {
        Some(Panel::Takes) => w.extend(s.takes_track().map(WKey::Comp)),
        Some(Panel::Sample) => {
            if let Some(c) = s.sample_clip() {
                w.extend([WKey::ClipState(c), WKey::Warp(c), WKey::Transients(c)]);
                if let Some((a, b)) = crate::wave_edit::span(s, c) {
                    w.push(WKey::Peaks(c, crate::wave_edit::buckets(s), a, b));
                }
                if s.w7.spectro {
                    w.push(WKey::Spectro(c));
                }
            }
        }
        Some(Panel::Audio) => {
            w.extend([WKey::Tracks, WKey::Video, WKey::Stem, WKey::StemModel, WKey::StemJobs, WKey::Detect]);
            w.extend(s.sel_audio_clip().map(WKey::ClipState));
        }
        _ => {}
    }
    w.into_iter().map(key).collect()
}

pub fn side_text(s: &App, p: Panel) -> String {
    match p {
        Panel::Takes => crate::takes_view::side_text(s),
        Panel::Sample => crate::wave_edit::side_text(s),
        Panel::Capture => crate::rec_extras::side_text(s),
        _ => crate::audio_view::side_text(s),
    }
}

/// Script lines (`None`: not a W7 line): `takes.comp LANE BEGIN END` (engine ticks), `takes.audition
/// LANE|-`, `takes.add`, `takes.edge TICK TO`, `sample.open`, `sample.select FROM TO`, `sample.op OP`,
/// `sample.whole CMD`, `sample.spectro`, `view.takes`, `view.sample`, `view.audio`, `view.capture`.
pub fn parse(id: &str, rest: &str) -> Option<Result<crate::command::Command, String>> {
    let w: Vec<&str> = rest.split_whitespace().collect();
    let n = |i: usize| w.get(i).and_then(|x| x.parse::<i64>().ok()).ok_or(format!("{id}: missing number {}", i + 1));
    let wc = |c: Result<WCmd, String>| Some(c.map(crate::command::Command::W7));
    let show = |p| Some(Ok(crate::command::Command::Tools(TCmd::Show(p))));
    match id {
        "view.takes" => show(Panel::Takes),
        "view.sample" => show(Panel::Sample),
        "view.audio" => show(Panel::Audio),
        "view.capture" => show(Panel::Capture),
        "takes.comp" => wc((|| Ok(WCmd::Comp { lane: n(0)?, begin: n(1)?, end: n(2)? }))()),
        "takes.edge" => wc((|| Ok(WCmd::MoveEdge { tick: n(0)?, to: n(1)? }))()),
        "takes.audition" => wc(Ok(WCmd::Audition(w.first().and_then(|x| x.parse().ok())))),
        "takes.add" => wc(Ok(WCmd::AddLane)),
        "sample.open" => wc(Ok(WCmd::OpenSample)),
        "sample.select" => wc((|| Ok(WCmd::Select(Some((n(0)?, n(1)?)))))()),
        "sample.spectro" => wc(Ok(WCmd::Spectro)),
        "sample.op" => wc(crate::wave_edit::OPS.iter().find(|o| o.0 == rest.trim()).map(|o| WCmd::RangeOp(o.0)).ok_or(format!("{id}: no range operation '{}'", rest.trim()))),
        "sample.whole" => wc(crate::wave_edit::WHOLE.iter().find(|o| o.0 == rest.trim()).map(|o| WCmd::Whole(o.0)).ok_or(format!("{id}: no whole-source command '{}'", rest.trim()))),
        _ => None,
    }
}
