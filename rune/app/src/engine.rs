//! The engine boundary. The UI never keeps its own transport clock or meter values: it sends
//! `EngineCommand`s and reads an `EngineSnapshot`. The only implementation here is `SimEngine`,
//! which produces NO AUDIO. It advances a clock and derives meter levels from the demo clips
//! under the playhead, so the interface has something honest to display.
//!
//! A later experiment can implement `Engine` over Zene's JSON-RPC control socket: the command
//! names follow that surface (`transport.play`, `transport.stop`, `transport.seek`,
//! `transport.set_tempo`), and the snapshot maps onto `transport.get_state` plus `meter.get_state`.

use crate::model::*;

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum EngineCommand {
    Play,
    Stop,
    Seek(i64),
    SetTempo(f32),
    /// The metronome click on or off (the engine's `transport.set_metronome`; the simulation has none).
    Metronome(bool),
}

/// A structural edit the engine carries out itself (Q050-509), so the UI does not imitate it in its
/// model: the engine's split, duplicate and file import name what they create and apply the overlap
/// rule; the UI shows the result from the engine's report. `u32`s are local ids the UI allocated
/// for what is created, so the selection can follow them to the engine's ids.
#[derive(Clone, Debug, PartialEq)]
pub enum Intent {
    /// Split each clip at `at` (UI ticks); the right part is the local id.
    Split { parts: Vec<(ClipId, u32)>, at: i64 },
    /// Copy each clip to a start (UI ticks), as the local id.
    Duplicate { parts: Vec<(ClipId, u32, i64)> },
    /// Put a library item on a track (`None`: a new track) at `tick` (UI ticks).
    AddContent { item: crate::library::LibItem, track: Option<TrackId>, tick: i64, local: u32 },
    /// The mixer and its devices (Q050-511): carried out by the engine, one UI step each.
    Mixer(crate::mixer_model::MixerIntent),
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct EngineSnapshot {
    pub playing: bool,
    /// Fractional ticks, so the playhead moves smoothly between grid positions.
    pub position: f64,
    /// Per strip: (track, level 0..1, held peak 0..1).
    pub meters: Vec<(TrackId, f32, f32)>,
    /// The metronome switch; `None` when the engine has not said (it reports it only when set).
    pub metronome: Option<bool>,
    /// Per strip: (track, held pre-fader peak in dB since the last clear, the latched clip light).
    /// Empty when the engine reports neither (the simulation).
    pub peaks: Vec<(TrackId, f32, bool)>,
}

impl EngineSnapshot {
    pub fn meter(&self, id: TrackId) -> (f32, f32) {
        self.meters.iter().find(|m| m.0 == id).map_or((0.0, 0.0), |m| (m.1, m.2))
    }
    pub fn meters_idle(&self) -> bool {
        self.meters.iter().all(|m| m.1 < 0.002 && m.2 < 0.002)
    }
}

pub trait Engine {
    fn send(&mut self, command: EngineCommand);
    /// Advance to `now` (seconds on the app clock). Returns whether anything changed.
    fn advance(&mut self, now: f64, project: &Project) -> bool;
    fn snapshot(&self) -> &EngineSnapshot;
    /// One line for the status bar, so the UI never implies more than the engine does.
    fn describe(&self) -> &'static str;
    /// The short form shown in the status bar itself.
    fn label(&self) -> &'static str {
        "Simulated playback, no audio"
    }
    /// The line above the mixer: where its meter levels come from.
    fn meters_note(&self) -> &'static str {
        "Meters are simulated from demo data. Drag a fader, or focus it and use the arrow keys."
    }
    /// Model corrections the engine has for the UI since the last frame: real waveform
    /// overviews for clips the UI created from a file. Not an undo step.
    fn take_model_patch(&mut self) -> Vec<(ClipId, Peaks)> {
        Vec::new()
    }
    /// The tempo values this engine takes (the real engine: whole BPM).
    fn tempo_rule(&self) -> TempoRule {
        TempoRule::DEMO
    }
    /// A sentence about how this engine's state reaches the UI (the telemetry source), for the
    /// engine chip's tooltip.
    fn link_detail(&self) -> Option<String> {
        None
    }
    /// A pointer gesture is in progress (true) or over (false). An engine may hold back edits
    /// that only make sense once the gesture ends.
    fn gesture(&mut self, _active: bool) {}
    /// The engine link's status, for an engine behind a link (`None`: the simulation).
    fn link_status(&self) -> Option<&zene_link::Status> {
        None
    }
    /// A whole new model read from the engine after it (re)connected; replaces the UI's project.
    fn take_reload(&mut self) -> Option<Project> {
        None
    }
    /// Sentences the user must see once (what a crash lost, a refused save).
    fn take_notices(&mut self) -> Vec<String> {
        Vec::new()
    }
    /// A newer model of the same project from the engine (its changes, a confirmed or refused
    /// edit), with (local id, engine id) pairs for objects the engine has just named. Not an undo
    /// step; the selection follows the remaps.
    fn take_update(&mut self) -> Option<(Project, Vec<(u32, u32)>)> {
        None
    }
    /// One-line results for the status bar (an undo done in the engine, a refused edit).
    fn take_messages(&mut self) -> Vec<String> {
        Vec::new()
    }
    /// Undo and redo belong to the engine's journal (`journal`), not the UI's snapshots.
    fn owns_history(&self) -> bool {
        false
    }
    /// Close a UI history step: send what the UI changed in `ui` now, and return a token for the
    /// engine edits that belong to the step (0 when the engine keeps no journal).
    fn mark(&mut self, _ui: &Project) -> u64 {
        0
    }
    /// The name the UI gave step `token` (its Undo label).
    fn name_step(&mut self, _token: u64, _label: &str) {}
    /// Ask the engine to undo (`false`) or redo (`true`) the UI step `token` (0: whatever its journal holds).
    fn journal(&mut self, _token: u64, _redo: bool, _label: &str) {}
    /// UI steps an undo also unwound (the engine had merged them into one journal step).
    fn take_absorbed(&mut self) -> Vec<u64> {
        Vec::new()
    }
    /// The engine's content library, as last answered (`None`: this engine has none; the browser
    /// shows the demo's).
    fn library(&self) -> Option<&crate::library::LibView> {
        None
    }
    /// Search the library anew.
    fn library_query(&mut self, _filter: &crate::library::LibFilter) {}
    /// Read the next page of the current search.
    fn library_more(&mut self) {}
    /// Audition a file through the engine (`None` stops it).
    fn library_preview(&mut self, _path: Option<&str>) {}
    /// Audition (`transport.audition_start`): play `track` alone from `at` (UI ticks); `None` stops it.
    /// `Err` says why it cannot (the demo has no audio engine, so it has no audition).
    fn audition(&mut self, _at: Option<(TrackId, i64)>) -> Result<(), String> {
        Err("Audition is not available in the demo: there is no audio engine and no sound is ever made here".into())
    }
    /// Whether the engine says an audition runs (`None`: this engine has no audition).
    fn auditioning(&self) -> Option<bool> {
        None
    }
    /// Mark an item as failed for a reason found before anything was sent.
    fn library_fail(&mut self, _key: &str, _why: &str) {}
    /// The engine's waveform for an audio clip, as close to `buckets` as is cached (`None`: not
    /// read yet, or this engine has none: the demo draws its own synthesised overview).
    fn wave(&self, _clip: ClipId, _buckets: u32) -> Option<Wave> {
        None
    }
    /// The audio clips on screen and the bucket counts their widths need, once per frame.
    fn want_waves(&mut self, _wants: &[(ClipId, u32)]) {}
    /// Why the engine gave no waveform for a clip.
    fn wave_failure(&self, _clip: ClipId) -> Option<String> {
        None
    }
    /// Bumped when a waveform arrived (the view re-runs).
    fn waves_version(&self) -> u64 {
        0
    }
    /// Nothing is in flight: no edit unanswered, no read, no library page or waveform requested.
    fn idle(&self) -> bool {
        true
    }
    /// As `idle`, but for what only the UI's next frame can take: before the first frame that waits for ever.
    fn settled(&self) -> bool {
        self.idle()
    }
    /// This engine draws real waveforms (a clip without one shows a placeholder, never demo art).
    fn real_waves(&self) -> bool {
        false
    }
    /// The UI shows a clip's details: read what the engine has not said about it yet (its file).
    fn need_clip_facts(&mut self, _clip: ClipId) {}
    /// Where an audio clip's sound comes from (its file), as the engine reports it.
    fn clip_source(&self, _clip: ClipId) -> Option<String> {
        None
    }
    /// The engine applies the arranger's overlap rule itself: the UI must not trim neighbours.
    fn owns_overlap(&self) -> bool {
        false
    }
    /// Carry out a structural edit in the engine (`None`: this engine has none; the UI edits its
    /// model). `Err` says why it was refused before anything was sent.
    fn intent(&mut self, _ui: &Project, _intent: &Intent) -> Option<Result<(), String>> {
        None
    }
    /// The engine is connected and its project is still being read.
    fn loading(&self) -> bool {
        false
    }
    /// What closing the window needs (see `zene_link::Session::exit_check`).
    fn exit_check(&mut self) -> zene_link::ExitCheck {
        zene_link::ExitCheck::NoEngine
    }
    fn exit(&mut self, _choice: zene_link::ExitChoice) -> Result<zene_link::ExitOutcome, zene_link::LinkError> {
        Ok(zene_link::ExitOutcome::Stopped { exit: None })
    }
    /// Stop the engine only if nothing is unsaved (see `zene_link::Session::stop_if_clean`).
    fn stop_if_clean(&mut self) -> Result<zene_link::ExitOutcome, zene_link::LinkError> {
        Ok(zene_link::ExitOutcome::Stopped { exit: None })
    }
    /// The mixer's engine facts the UI model does not carry (Q050-511): each strip's channel,
    /// sends, device chains and solo state, and the effect catalogue. `None`: no engine mixer (the
    /// simulation has no devices).
    fn mixer_view(&self) -> Option<&crate::mixer_model::MixerView> {
        None
    }
    /// Clear every channel's clip light and held peak (meter state: not an undo step).
    fn clear_clips(&mut self) {}
    /// The project's file and the one dirty rule (Q050-512). `None`: this engine has no project
    /// files (the demo).
    fn file_info(&self) -> Option<crate::project_file::FileInfo> {
        None
    }
    /// Queue a file operation in the engine (carried out in order, never waited for). `Err` says
    /// why it cannot be queued.
    fn file_op(&mut self, _op: crate::project_file::FileOp) -> Result<(), String> {
        Err(crate::project_file::NO_FILES.into())
    }
    /// The engine's recent projects, as last answered.
    fn recent(&self) -> Vec<crate::project_file::RecentItem> {
        Vec::new()
    }
    /// The engine's history: what Undo and Redo would do next, and whether they can (`None`: no
    /// engine journal; the UI's own snapshot steps are the history).
    fn history(&self) -> Option<crate::project_file::HistoryInfo> {
        None
    }
    /// What Undo (`false`) or Redo (`true`) acts on in the engine's journal now. `own_top` is the
    /// newest step this UI recorded (its token), which may not have reached the engine yet.
    fn undo_target(&self, _redo: bool, _own_top: Option<u64>) -> crate::project_file::UndoTarget {
        crate::project_file::UndoTarget::Nothing
    }
    /// The engine replaced its project (new, open, revert, restart): the UI's own history steps
    /// are gone with it. Returns true once per replacement.
    fn take_history_reset(&mut self) -> bool {
        false
    }
    /// A recovery copy the UI may offer to open (Q050-512).
    fn recovery_offer(&self) -> Option<crate::project_file::RecoveryOffer> {
        None
    }
    /// Recording (Q050-514): the input, the armed tracks, a pass and its takes, as the engine reports
    /// them. `None`: this engine records nothing (the demo).
    fn recording(&self) -> Option<&crate::record_model::RecordView> {
        None
    }
    /// Ask the engine for a recording operation (sent, not waited for). `Ok`: the status sentence;
    /// `Err`: why it was refused before anything was sent.
    fn record_op(&mut self, _ui: &Project, _op: &crate::record_model::RecordOp) -> Result<String, String> {
        Err(crate::record_model::NO_RECORDING.into())
    }
    fn reconnect(&mut self) {}
    fn restart(&mut self) {}
    /// The engine's renderer (Q050-513); `None`: no engine, so no render.
    fn renderer(&mut self) -> Option<&mut crate::export::Renderer> {
        None
    }
    fn renderer_ref(&self) -> Option<&crate::export::Renderer> {
        None
    }
    /// Plug-in editor windows and the instruments' parameters (Q050-515); `None`: no engine plug-ins.
    fn plugins(&self) -> Option<&crate::plugins::PluginsView> {
        None
    }
    /// Ask the engine about plug-ins (open or close an editor, stream a parameter drag). `Ok` carries
    /// what to say; `Err` why nothing was sent.
    fn plugin_ask(&mut self, _ask: crate::plugins::Ask) -> Result<String, String> {
        Err("Plug-ins are the engine's: the demo's simulation has none (start with --engine-bin)".into())
    }
    /// The engine's whole command surface, the commands run through the generic form and the shell
    /// panels' reads (W1, `surface.rs`); `None`: no engine (the demo has no command surface).
    fn surface(&self) -> Option<&crate::surface::SurfaceView> {
        None
    }
    /// Ask the engine side of the command surface (`Ok(seq)` names a run). `Err`: why nothing was sent.
    fn surface_ask(&mut self, _ask: crate::surface::SurfaceAsk) -> Result<u64, String> {
        Err("The engine's commands are not available in the demo: there is no engine (start with --engine-bin)".into())
    }
    /// The desk panels' engine answers (wave 1, W3: sends, routing, VCA, devices, modulators...);
    /// `None`: no engine (the demo has no desk beyond its strips).
    fn desk(&self) -> Option<&crate::desk::DeskView> {
        None
    }
    /// The reads the panels on screen need (once a frame).
    fn desk_want(&mut self, _reads: &[(String, serde_json::Value)]) {}
    /// One desk command (sent, never waited for). `Err`: why nothing was sent.
    fn desk_act(&mut self, _cmd: &str, _args: &serde_json::Value, _label: &str) -> Result<(), String> {
        Err(crate::desk::NO_DESK.into())
    }
    /// W19: a value of a knob being turned: one request in flight, the newest value waiting (`last`: sent at once).
    fn knob_stream(&mut self, _cmd: &'static str, _args: serde_json::Value, _label: &str, _last: bool) -> Result<(), String> {
        Err(crate::desk::NO_DESK.into())
    }
    /// W19: the turn is over: a value still waiting goes now.
    fn knob_end(&mut self) -> Result<(), String> {
        Ok(())
    }
    /// W2: the arrangement's engine views (markers, sections, locations, tempo map, folders, clip
    /// facts, automation). `None`: no engine (the demo has none of them).
    fn arrange(&self) -> Option<&crate::arrange_model::ArrangeView> {
        None
    }
    /// Carry out an arrangement op: `Ok` names the undo step to record (`None`: nothing journalled)
    /// and what to say; `Err` why nothing was sent.
    fn arrange_op(&mut self, _ui: &Project, _op: &crate::arrange_model::ArrOp) -> Result<(Option<&'static str>, String), String> {
        Err(crate::arrange_model::NO_ENGINE.into())
    }
    /// What the UI shows (selected clips, the inspected track) and whether it needs the enumerations.
    fn arrange_focus(&mut self, _clips: &[ClipId], _track: Option<TrackId>, _enums: bool) {}
    /// Clips a recalled saved selection brought back, for the UI to select.
    fn take_arrange_select(&mut self) -> Option<Vec<ClipId>> {
        None
    }
    /// W18: the lyric, slide and mute marks of a clip's notes, by engine note id (`note-7`); only notes that have one.
    fn note_marks(&self, _clip: ClipId) -> Option<&std::collections::HashMap<String, zene_link::store::model::NoteMark>> {
        None
    }
    /// Engine views beyond the store (W4: note properties, steps, harmony, tuning, the launcher);
    /// `None`: no engine (the demo).
    fn tools(&self) -> Option<&crate::tools::ToolsView> {
        None
    }
    /// Ask for views, an edit or a command (`tools.rs`). `Err` says why nothing was sent.
    fn tool(&mut self, _ask: crate::tools::ToolAsk) -> Result<String, String> {
        Err(crate::tools::NO_TOOLS.into())
    }
    /// The Project panel's engine answers (W5: recent, revisions, settings, media, interchange
    /// previews, reference, render options and queue, stems, scripts); `None`: no engine.
    fn proj(&self) -> Option<&crate::proj::ProjView2> {
        None
    }
    /// The reads the Project panel's shown view needs (once a frame).
    fn proj_want(&mut self, _reads: &[(String, serde_json::Value)]) {}
    /// Read everything the Project panel shows again (files on disk changed outside the engine).
    fn proj_refresh(&mut self) {}
    /// W20 (`front.rs`): the interface requests the engine handed to this window since the last frame, and
    /// the engine's answers to the questions asked for them.
    fn front_take(&mut self) -> Vec<crate::front::Work> {
        Vec::new()
    }
    fn front_reply(&mut self, _request: &str, _answer: crate::front::Answer) {}
    /// Ask the engine something whose answer comes back through `front_take`. `Err`: why nothing was sent.
    fn front_ask(&mut self, _ask: crate::front::Ask) -> Result<(), String> {
        Err(crate::desk::NO_DESK.into())
    }
    fn front_state(&self) -> Option<&crate::front::FrontState> {
        None
    }
    fn as_any(&mut self) -> &mut dyn std::any::Any;
}

pub struct SimEngine {
    snap: EngineSnapshot,
    tempo: f32,
    last: Option<f64>,
}

impl SimEngine {
    pub fn new(tempo: f32) -> Self {
        SimEngine { snap: EngineSnapshot { metronome: Some(false), ..Default::default() }, tempo, last: None }
    }
}

/// Fader taper: decibels to a 0..1 level for the simulated meters.
fn gain(db: f32) -> f32 {
    if db <= -60.0 { 0.0 } else { 10f32.powf(db / 20.0) }
}

/// Meter deflection for a linear level, on a dB scale from -48 to +6.
pub fn meter_scale(level: f32) -> f32 {
    if level <= 0.0 { return 0.0; }
    let db = 20.0 * level.log10();
    ((db + 48.0) / 54.0).clamp(0.0, 1.0)
}

impl Engine for SimEngine {
    fn send(&mut self, command: EngineCommand) {
        match command {
            EngineCommand::Play => self.snap.playing = true,
            EngineCommand::Stop => self.snap.playing = false,
            EngineCommand::Seek(t) => self.snap.position = t.max(0) as f64,
            EngineCommand::SetTempo(t) => self.tempo = t,
            EngineCommand::Metronome(on) => self.snap.metronome = Some(on),
        }
    }

    fn advance(&mut self, now: f64, project: &Project) -> bool {
        let dt = self.last.map_or(0.0, |l| (now - l).clamp(0.0, 0.25));
        self.last = Some(now);
        let before = self.snap.clone();
        if self.snap.playing {
            let before = self.snap.position;
            self.snap.position += dt * self.tempo as f64 / 60.0 * TPB as f64;
            // Round the loop, as the engine plays it: only a play head that was inside it wraps.
            if let Some(l) = project.loop_region.filter(|l| l.enabled && l.end > l.start) {
                let (s, e) = (l.start as f64, l.end as f64);
                if before < e && self.snap.position >= e {
                    self.snap.position = s + (self.snap.position - e) % (e - s);
                }
            }
            if self.snap.position >= project.length as f64 {
                self.snap.position = project.length as f64;
                self.snap.playing = false;
            }
        }
        let pos = self.snap.position as i64;
        // The clips under the playhead, by track: one pass over the clips, not one per track.
        let mut under: std::collections::HashMap<TrackId, Vec<&Clip>> = std::collections::HashMap::new();
        if self.snap.playing {
            for c in project.clips.iter().filter(|c| !c.muted && c.start <= pos && pos < c.end()) {
                under.entry(c.track).or_default().push(c);
            }
        }
        // Source level for each lane: the loudest unmuted clip under the playhead.
        let mut raw: Vec<(TrackId, f32)> = Vec::with_capacity(project.tracks.len());
        for t in &project.tracks {
            let mut level = 0.0f32;
            if self.snap.playing && project.audible(t) {
                for c in under.get(&t.id).into_iter().flatten() {
                    let rel = pos - c.start;
                    let src = match &c.kind {
                        ClipKind::Audio { .. } => c.peak_at(rel),
                        ClipKind::Midi { notes } => notes
                            .iter()
                            .filter(|n| n.start <= rel && rel < n.start + n.len)
                            .map(|n| {
                                // A plucked envelope per note, scaled by velocity.
                                let age = (rel - n.start) as f32 / TPB as f32;
                                n.vel as f32 / 127.0 * (0.45 + 0.55 * (-age * 1.6).exp())
                            })
                            .fold(0.0, f32::max),
                        ClipKind::Other { .. } => 0.0,
                    };
                    level = level.max(src * gain(c.gain_db));
                }
                level *= gain(t.volume_db);
            }
            raw.push((t.id, level));
        }
        // Buses carry the loudest strip feeding them; the master carries everything unrouted.
        let feed = |target: Option<TrackId>, raw: &[(TrackId, f32)]| {
            project.tracks.iter().filter(|t| t.output == target && t.kind != TrackKind::Master)
                .filter_map(|t| raw.iter().find(|r| r.0 == t.id)).map(|r| r.1).fold(0.0, f32::max)
        };
        for t in project.tracks.iter().filter(|t| t.kind == TrackKind::Bus) {
            let v = if project.audible(t) { feed(Some(t.id), &raw) * gain(t.volume_db) } else { 0.0 };
            if let Some(r) = raw.iter_mut().find(|r| r.0 == t.id) { r.1 = v; }
        }
        for t in project.tracks.iter().filter(|t| t.kind == TrackKind::Master) {
            let v = if t.mute { 0.0 } else { feed(None, &raw) * gain(t.volume_db) };
            if let Some(r) = raw.iter_mut().find(|r| r.0 == t.id) { r.1 = v; }
        }
        // Ballistics: instant attack, ~18 dB/s release; the peak hold falls more slowly.
        let fall = (dt as f32) * 0.34;
        let mut meters = Vec::with_capacity(raw.len());
        for (id, level) in raw {
            let target = meter_scale(level);
            let (old, hold) = self.snap.meter(id);
            let now_level = if target >= old { target } else { (old - fall).max(target) };
            let now_hold = if now_level >= hold { now_level } else { (hold - fall * 0.35).max(now_level) };
            meters.push((id, now_level, now_hold));
        }
        self.snap.meters = meters;
        self.snap != before
    }

    fn snapshot(&self) -> &EngineSnapshot {
        &self.snap
    }

    fn describe(&self) -> &'static str {
        "Simulated playback: no audio engine, meters are derived from demo data"
    }

    fn as_any(&mut self) -> &mut dyn std::any::Any {
        self
    }
}
