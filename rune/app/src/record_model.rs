//! Recording (Q050-514): what the UI shows about the audio input, the armed tracks, a recording
//! pass and the takes it produced, and the operations it can ask of the engine. Plain data and
//! pure rules (every platform); the engine side is `zene_record.rs` (unix), the view `record_ui.rs`.
//!
//! The engine is the source of truth for all of it: the device and its capture state
//! (`audio.device_list`, `record.input_get_state`), which tracks are armed and what their routes
//! wrote (`meter.inputs`, `record.get_state`), each track's monitoring (`track.list`), the take's
//! audio (`clip.get_state`, `sample.peaks`) and interrupted captures (`record.recovery_get_state`).
//! Nothing here is a copy the UI keeps instead of asking.

use crate::model::TrackId;

/// Below this peak a take is called silent (no input signal reached it).
pub const SILENT_DBFS: f32 = -90.0;

/// How a track treats its live input (`track.set_monitor`).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Monitor {
    Off,
    Auto,
    In,
}

impl Monitor {
    pub const ALL: [Monitor; 3] = [Monitor::Off, Monitor::Auto, Monitor::In];
    pub fn parse(s: &str) -> Option<Monitor> {
        match s {
            "off" => Some(Monitor::Off),
            "auto" => Some(Monitor::Auto),
            "in" => Some(Monitor::In),
            _ => None,
        }
    }
    pub fn wire(self) -> &'static str {
        match self {
            Monitor::Off => "off",
            Monitor::Auto => "auto",
            Monitor::In => "in",
        }
    }
    pub fn label(self) -> &'static str {
        match self {
            Monitor::Off => "Off",
            Monitor::Auto => "Auto",
            Monitor::In => "In",
        }
    }
    /// What the user hears, in words (the engine's rule, `track.set_monitor`).
    pub fn sentence(self) -> &'static str {
        match self {
            Monitor::Off => "the input is never heard",
            Monitor::Auto => "the input is heard while the track is armed and not playing a clip",
            Monitor::In => "the input is always heard",
        }
    }
}

/// The audio device and its capture side, as the engine reports them.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct InputInfo {
    /// The backend running now, the one the config names for the next start, and what was asked.
    pub device: String,
    pub configured: String,
    pub requested: String,
    /// The engine fell back to another backend; `failure` says why the requested one did not start.
    pub fallback: bool,
    pub failure: String,
    pub backends: Vec<String>,
    pub capture_capable: bool,
    pub capture_open: bool,
    pub capture_reason: String,
    pub capture_device: String,
    pub capture_channels: i64,
    pub capture_rate: i64,
    /// Frames staged on the stereo bus and the wide stage; channels the input meters saw.
    pub staged: i64,
    pub wide_staged: i64,
    pub channel_count: i64,
    pub recordable_channels: i64,
    pub route_count: i64,
    /// The captured channels the engine's stereo bus carries (0-based): what a take records.
    pub pair: (i64, i64),
    pub latency_frames: i64,
}

/// Whether recording now would capture anything, in words.
#[derive(Clone, Debug, PartialEq)]
pub enum Verdict {
    /// A capture device is open and delivering.
    Real(String),
    /// Frames arrive, but not from a capture device: the Dummy device's loopback test fixture.
    Fixture(String),
    /// Nothing would be captured (the take would be silent).
    Nothing(String),
}

impl Verdict {
    pub fn sentence(&self) -> &str {
        match self {
            Verdict::Real(s) | Verdict::Fixture(s) | Verdict::Nothing(s) => s,
        }
    }
    pub fn records(&self) -> bool {
        !matches!(self, Verdict::Nothing(_))
    }
}

impl InputInfo {
    /// Input frames are arriving at the engine.
    pub fn delivering(&self) -> bool {
        self.capture_open || self.staged > 0 || self.wide_staged > 0 || self.channel_count > 0
    }
    pub fn is_dummy(&self) -> bool {
        self.device.starts_with("Dummy")
    }
    pub fn pair_label(&self) -> String {
        format!("inputs {}/{}", self.pair.0 + 1, self.pair.1 + 1)
    }
    pub fn verdict(&self) -> Verdict {
        if self.capture_open {
            let dev = if self.capture_device.is_empty() { self.device.clone() } else { format!("{} ({})", self.device, self.capture_device) };
            return Verdict::Real(format!("Input open on {dev}: {} channels at {} Hz; a take records {}.", self.capture_channels, self.capture_rate, self.pair_label()));
        }
        if self.delivering() {
            let what = if self.is_dummy() {
                "the Dummy device's loopback test fixture (what the engine plays comes back as its input)"
            } else {
                "the engine's input bus, with no capture device reported open"
            };
            return Verdict::Fixture(format!("Input frames arrive from {what}. This is not a microphone or line input: a take made now is regression evidence, not recording proof."));
        }
        if self.capture_capable {
            let why = if self.capture_reason.is_empty() { "no reason given".to_string() } else { self.capture_reason.clone() };
            return Verdict::Nothing(format!("{} has an input, but it could not be opened ({why}): a take would be silent.", self.device));
        }
        if self.is_dummy() {
            return Verdict::Nothing("The Dummy device has no input: a take would be silent. Choose a device with an input below (it applies at the next engine start).".into());
        }
        Verdict::Nothing(format!("{} delivers no input frames (this backend has no capture path here): a take would be silent.", self.device))
    }
}

/// A track whose record route is armed (`meter.inputs`, joined with `record.get_state`'s route).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Armed {
    pub track: String,
    pub ui: TrackId,
    pub name: String,
    pub route: i64,
    pub input_channel: i64,
    /// The route's backup file (mono, the input channel), journalled for crash recovery.
    pub file: String,
    pub frames: i64,
    pub write_errors: i64,
    pub overflow: i64,
    pub level_db: f32,
    pub clipped: bool,
}

/// Where a recording pass is.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub enum Phase {
    #[default]
    Idle,
    /// The record clips are being made and armed; the transport has not started.
    Preparing { at: i64 },
    /// The engine records from `at` (engine ticks).
    Recording { at: i64 },
    /// The transport stopped; the takes are being read.
    Landing,
}

impl Phase {
    pub fn busy(self) -> bool {
        !matches!(self, Phase::Idle)
    }
}

/// What became of a take.
#[derive(Clone, Debug, PartialEq)]
pub enum TakeState {
    /// Audio reached the clip.
    Landed,
    /// The clip holds frames, all below `SILENT_DBFS`.
    Silent,
    /// No frame reached the clip.
    Empty,
    /// The take is no longer in the project as recorded (the engine stopped, or the clip went).
    Gone(String),
}

/// One recorded take, identified by what the engine reports about it.
#[derive(Clone, Debug, PartialEq)]
pub struct Take {
    pub track: String,
    pub track_name: String,
    pub clip: String,
    /// The clip's id in the UI model (the engine id's number).
    pub ui_clip: u32,
    /// Where the take starts, engine ticks (48 a beat).
    pub start: i64,
    pub frames: i64,
    pub rate: i64,
    pub channels: i64,
    pub peak_db: Option<f32>,
    /// The clip was resized to the take's length: (from, to) engine ticks.
    pub fitted: Option<(i64, i64)>,
    /// The track's route file while it recorded (mono backup, kept on disk).
    pub backup: Option<String>,
    /// The WAV file the take is kept in (`clip.consolidate`); `None`: held in the session only.
    pub file: Option<String>,
    /// The take's clip holds its audio in the session's memory only and the engine would leave it
    /// out of a save (measured after an undo and redo of a recording: an engine defect).
    pub memory_only: bool,
    /// The input verdict when the pass started.
    pub input: String,
    pub state: TakeState,
}

impl Take {
    pub fn seconds(&self) -> f64 {
        if self.rate > 0 { self.frames as f64 / self.rate as f64 } else { 0.0 }
    }
    /// One line for the take list and the status bar.
    pub fn summary(&self) -> String {
        let at = engine_bar_beat(self.start);
        match &self.state {
            TakeState::Landed => format!("{}: take at {at}, {} ({} frames at {} Hz, {} ch), peak {}", self.track_name, fmt_secs(self.seconds()), self.frames, self.rate, self.channels, fmt_db(self.peak_db)),
            TakeState::Silent => format!("{}: SILENT take at {at}, {} (peak {}); no input signal reached it", self.track_name, fmt_secs(self.seconds()), fmt_db(self.peak_db)),
            TakeState::Empty => format!("{}: EMPTY take at {at}: no audio reached the clip", self.track_name),
            TakeState::Gone(why) => format!("{}: take at {at} ({}) {why}", self.track_name, fmt_secs(self.seconds())),
        }
    }
}

/// An interrupted capture the engine found on disk (`record.recovery_get_state`).
#[derive(Clone, Debug, PartialEq)]
pub struct Offer {
    pub take: String,
    pub frames: i64,
    pub rate: i64,
    pub channels: i64,
    pub updated: String,
}

impl Offer {
    pub fn summary(&self) -> String {
        let secs = if self.rate > 0 { self.frames as f64 / self.rate as f64 } else { 0.0 };
        let name = std::path::Path::new(&self.take).file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_else(|| self.take.clone());
        format!("{name}: {} recoverable ({} frames, {} ch, {} Hz), last written {}", fmt_secs(secs), self.frames, self.channels, self.rate, if self.updated.is_empty() { "?" } else { &self.updated })
    }
}

/// Everything the recording view shows.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct RecordView {
    /// `None` until the engine has answered.
    pub input: Option<InputInfo>,
    pub armed: Vec<Armed>,
    /// Monitoring per track (engine id), from `track.list`.
    pub monitors: Vec<(String, Monitor)>,
    pub phase: Phase,
    /// Newest last.
    pub takes: Vec<Take>,
    pub offers: Vec<Offer>,
    pub remaining_s: Option<f64>,
    /// The device and input pair a `audio.device_set`/`record.input_set` wrote for the next start.
    pub next_device: Option<String>,
    pub next_pair: Option<(i64, i64)>,
    /// Bumped whenever anything here changed (the view re-runs on it).
    pub version: u64,
}

impl RecordView {
    pub fn armed_track(&self, ui: TrackId) -> Option<&Armed> {
        self.armed.iter().find(|a| a.ui == ui)
    }
    pub fn monitor(&self, track: &str) -> Option<Monitor> {
        self.monitors.iter().find(|m| m.0 == track).map(|m| m.1)
    }
    pub fn recording(&self) -> bool {
        matches!(self.phase, Phase::Recording { .. })
    }
}

/// What the UI asks of the engine.
#[derive(Clone, Debug, PartialEq)]
pub enum RecordOp {
    Arm { track: TrackId, on: bool },
    Monitor { track: TrackId, mode: Monitor },
    /// Start a recording pass at `at` (UI ticks) on every armed audio track.
    Record { at: i64 },
    /// The backend for the next engine start.
    Device(String),
    /// The captured channel pair the stereo bus carries, from the next start (0-based).
    Pair(i64, i64),
    /// Put an interrupted capture on a new track (`record.recovery_place`).
    Place(String),
    /// Stop offering it; its file stays on disk (`record.recovery_discard`).
    Dismiss(String),
    /// Keep take `n` (index into `RecordView::takes`) as a WAV file again: its clip fitted to the
    /// whole take and consolidated into a file (one UI step). After the engine's redo of a recording,
    /// whose own redo neither fits the clip nor keeps the file.
    Keep(usize),
}

impl Take {
    /// The clip shows less than the take (engine ticks of clip length `len`): the rest is kept in
    /// the clip, but not heard. `None` when the whole take shows.
    pub fn hidden(&self, len: i64) -> Option<String> {
        let (_, fit) = self.fitted?;
        if len >= fit || !matches!(self.state, TakeState::Landed | TakeState::Silent) {
            return None;
        }
        let shown = self.seconds() * len as f64 / fit as f64;
        Some(format!("The clip shows {} of this {} take; the rest is kept in the clip but not heard (the engine's redo of a recording does not redo its fit). Keep as file fits the clip and keeps it all.", fmt_secs(shown), fmt_secs(self.seconds())))
    }
}

/// Why recording cannot be used at all (the demo).
pub const NO_RECORDING: &str = "Recording needs an engine: the demo has no audio input and records nothing";

/// The length, in engine ticks, a clip needs to show `frames` of audio at `frames_per_tick`.
pub fn fit_ticks(frames: i64, frames_per_tick: f64) -> i64 {
    if frames <= 0 || frames_per_tick <= 0.0 {
        return 1;
    }
    ((frames as f64 / frames_per_tick).ceil() as i64).max(1)
}

/// The peak of a `sample.peaks` reply's f32 values (min/max pairs), in dBFS (`None` with no values).
pub fn peak_dbfs(values: &[f32]) -> Option<f32> {
    let m = values.iter().filter(|v| v.is_finite()).fold(None, |a: Option<f32>, v| Some(a.unwrap_or(0.0).max(v.abs())))?;
    Some(if m <= 0.0 { -120.0 } else { (20.0 * m.log10()).max(-120.0) })
}

pub fn fmt_db(db: Option<f32>) -> String {
    match db {
        Some(d) if d <= -119.9 => "-inf dBFS".into(),
        Some(d) => format!("{d:.1} dBFS"),
        None => "unknown".into(),
    }
}

pub fn fmt_secs(s: f64) -> String {
    if s < 60.0 {
        format!("{s:.1} s")
    } else {
        let m = (s / 60.0).floor();
        format!("{}:{:04.1}", m as i64, s - m * 60.0)
    }
}

/// Recording time left, in words ("25 h 40 min", "12 min").
pub fn fmt_remaining(s: f64) -> String {
    let m = (s / 60.0).floor() as i64;
    if m >= 60 { format!("{} h {} min", m / 60, m % 60) } else { format!("{m} min") }
}

/// Engine ticks (48 a beat, 4/4) as "bar 3 beat 2".
pub fn engine_bar_beat(engine_ticks: i64) -> String {
    let beats = engine_ticks.max(0) / 48;
    format!("bar {} beat {}", beats / 4 + 1, beats % 4 + 1)
}

/// The take's state from what the engine reported.
pub fn take_state(frames: i64, peak_db: Option<f32>) -> TakeState {
    if frames <= 0 {
        TakeState::Empty
    } else if peak_db.is_some_and(|p| p < SILENT_DBFS) {
        TakeState::Silent
    } else {
        TakeState::Landed
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_input_verdict_never_calls_a_fixture_or_a_silent_device_a_real_input() {
        let dummy = InputInfo { device: "Dummy (no sound output)".into(), ..Default::default() };
        assert!(matches!(dummy.verdict(), Verdict::Nothing(_)), "the Dummy device has no input");
        assert!(!dummy.verdict().records());
        let loopback = InputInfo { staged: 256, ..dummy.clone() };
        let v = loopback.verdict();
        assert!(matches!(v, Verdict::Fixture(_)) && v.sentence().contains("not a microphone"), "{v:?}");
        let refused = InputInfo { device: "ALSA".into(), capture_capable: true, capture_reason: "Device or resource busy".into(), ..Default::default() };
        assert!(matches!(&refused.verdict(), Verdict::Nothing(s) if s.contains("Device or resource busy")));
        let open = InputInfo { device: "ALSA".into(), capture_capable: true, capture_open: true, capture_device: "hw:1".into(), capture_channels: 2, capture_rate: 48000, pair: (0, 1), ..Default::default() };
        assert!(matches!(&open.verdict(), Verdict::Real(s) if s.contains("hw:1") && s.contains("48000 Hz") && s.contains("inputs 1/2")));
    }

    #[test]
    fn a_take_is_named_by_what_the_engine_reported() {
        assert_eq!(take_state(0, None), TakeState::Empty);
        assert_eq!(take_state(44_100, Some(-120.0)), TakeState::Silent);
        assert_eq!(take_state(44_100, Some(-6.0)), TakeState::Landed);
        let t = Take { track: "trk-5".into(), track_name: "Vox".into(), clip: "clip-9".into(), ui_clip: 9, start: 4 * 192 + 48, frames: 88_200, rate: 44_100, channels: 2, peak_db: Some(-6.02), fitted: None, backup: None, file: None, memory_only: false, input: String::new(), state: TakeState::Landed };
        assert_eq!(t.summary(), "Vox: take at bar 5 beat 2, 2.0 s (88200 frames at 44100 Hz, 2 ch), peak -6.0 dBFS");
        let s = Take { state: TakeState::Silent, peak_db: Some(-120.0), ..t.clone() };
        assert!(s.summary().contains("SILENT") && s.summary().contains("-inf dBFS"));
        let fitted = Take { fitted: Some((192, 384)), ..t.clone() };
        assert_eq!(fitted.hidden(384), None);
        assert!(fitted.hidden(192).is_some_and(|h| h.starts_with("The clip shows 1.0 s of this 2.0 s take")), "{:?}", fitted.hidden(192));
        assert_eq!(Take { state: TakeState::Empty, ..fitted }.hidden(192), None);
    }

    #[test]
    fn a_clip_is_fitted_to_its_take_and_peaks_read_in_dbfs() {
        // 120 BPM, 44.1 kHz: 459.375 frames a tick (measured on the engine).
        assert_eq!(fit_ticks(184_832, 459.375), 403);
        assert_eq!(fit_ticks(0, 459.375), 1);
        assert_eq!(peak_dbfs(&[-0.5, 0.5, -0.25, 0.25]).map(|d| (d * 100.0).round() / 100.0), Some(-6.02));
        assert_eq!(peak_dbfs(&[0.0, 0.0]), Some(-120.0));
        assert_eq!(peak_dbfs(&[]), None);
        assert_eq!(fmt_remaining(92_516.0), "25 h 41 min");
        assert_eq!(fmt_secs(75.25), "1:15.2");
    }
}
