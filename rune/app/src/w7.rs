//! Recording, takes and audio editing (wave 2, W7): the engine views the Takes, Sample and Audio
//! panels and the Record panel's extra sections read, and the forms they offer.
//!
//! Everything goes through the W4 tools link (`tools.rs`, `zene_tools.rs`): a view here is a
//! `ToolKey::W7(WKey)`, read once and again when an event of its groups, an undo or redo or an own
//! edit makes it stale (a few that move without an event are polled while shown); a form is a
//! `tool_table::Tool` run through `Command::Tools`. Edits the engine journals go through the store
//! (`Change::Op`, one engine undo step each, part of the UI step that sent them); the commands it
//! does not journal (audition, captures, arming, reads that write a file) are sent as they are.
//! Every value shown is the engine's answer; refusals keep the engine's words.

use serde_json::{Value, json};

use crate::model::{ClipId, TrackId};
use crate::tool_table::{Field, Kind, Src, Target, Tool};

/// One engine view of this lane. Ids are the UI's; `zene_tools` maps them.
#[derive(Clone, Debug, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub enum WKey {
    /// `comp.get_state {track}`: take lanes, the composite and what each segment resolves to.
    Comp(TrackId),
    /// `clip.get_state {clip}`: frames, rate, channels, the source window, the file.
    ClipState(ClipId),
    /// `sample.peaks {clip, buckets, start_frame, end_frame}`: the frames in view, min/max pairs.
    Peaks(ClipId, u32, i64, i64),
    /// `warp.list {clip}`: markers, tempo mode, stretch mode.
    Warp(ClipId),
    /// `clip.transients {clip}`.
    Transients(ClipId),
    /// `sample.spectrogram {clip, rows, bands}`.
    Spectro(ClipId),
    Punch,
    RecOptions,
    Metronome,
    MidiCapture,
    Retro,
    MidiRetro,
    Sampler,
    MeterInput,
    Pdc,
    /// `track.list`: each track's frozen state.
    Tracks,
    Video,
    Stem,
    StemModel,
    StemJobs,
    Detect,
}

pub const SPECTRO_ROWS: u32 = 96;
pub const SPECTRO_BANDS: u32 = 32;

impl WKey {
    /// Read again this often while shown (ms); 0: only when something says it changed.
    pub fn poll_ms(&self) -> u64 {
        match self {
            WKey::MeterInput => 100,
            WKey::Sampler => 250,
            WKey::Retro | WKey::MidiRetro | WKey::MidiCapture | WKey::StemJobs => 500,
            _ => 0,
        }
    }
    /// The engine groups whose events make this view stale.
    pub fn groups(&self) -> &'static [&'static str] {
        match self {
            WKey::Comp(_) => &["comp", "clip", "track", "record", "range"],
            WKey::ClipState(_) | WKey::Peaks(..) | WKey::Transients(_) | WKey::Spectro(_) => &["sample", "clip", "warp", "range"],
            WKey::Warp(_) => &["warp", "clip", "sample"],
            WKey::Punch | WKey::RecOptions | WKey::Metronome => &["transport"],
            WKey::Pdc => &["pdc", "mixer", "track", "plugin"],
            WKey::Tracks => &["track", "freeze", "bounce"],
            WKey::Video => &["video"],
            WKey::Detect => &["detect", "transport"],
            WKey::MidiCapture => &["track", "record"],
            _ => &["record"],
        }
    }
    /// The request that reads it, given the engine ids of its clip or track.
    pub fn request(&self, clip: impl Fn(ClipId) -> Result<String, String>, track: impl Fn(TrackId) -> Result<String, String>) -> Result<(&'static str, Value), String> {
        Ok(match self {
            WKey::Comp(t) => ("comp.get_state", json!({"track": track(*t)?})),
            WKey::ClipState(c) => ("clip.get_state", json!({"clip": clip(*c)?})),
            WKey::Peaks(c, b, from, to) => ("sample.peaks", json!({"clip": clip(*c)?, "buckets": b, "encoding": "json", "channels": "mix", "start_frame": from, "end_frame": to})),
            WKey::Warp(c) => ("warp.list", json!({"clip": clip(*c)?})),
            WKey::Transients(c) => ("clip.transients", json!({"clip": clip(*c)?})),
            WKey::Spectro(c) => ("sample.spectrogram", json!({"clip": clip(*c)?, "rows": SPECTRO_ROWS, "bands": SPECTRO_BANDS})),
            WKey::Punch => ("transport.punch_get_state", json!({})),
            WKey::RecOptions => ("transport.record_options", json!({})),
            WKey::Metronome => ("transport.metronome_options", json!({})),
            WKey::MidiCapture => ("record.midi_capture_status", json!({})),
            WKey::Retro => ("record.retro_capture_status", json!({})),
            WKey::MidiRetro => ("midi.retro_capture_status", json!({})),
            WKey::Sampler => ("record.sampler_capture_status", json!({})),
            WKey::MeterInput => ("meter.input", json!({})),
            WKey::Pdc => ("pdc.report", json!({})),
            WKey::Tracks => ("track.list", json!({})),
            WKey::Video => ("video.get_state", json!({})),
            WKey::Stem => ("stem.get_state", json!({})),
            WKey::StemModel => ("stem.model_get_state", json!({})),
            WKey::StemJobs => ("stem.job_status", json!({})),
            WKey::Detect => ("detect.get_state", json!({})),
        })
    }
}

const fn f(name: &'static str, label: &'static str, kind: Kind, default: &'static str) -> Field {
    Field { name, label, kind, default }
}
const fn t(cmd: &'static str, title: &'static str, group: &'static str, target: Target, fields: &'static [Field], help: &'static str) -> Tool {
    Tool { cmd, title, group, target, journal: true, fields, help }
}
/// A command the engine does not journal (a read, a file written, a capture, arming).
const fn plain(mut x: Tool) -> Tool {
    x.journal = false;
    x
}

use Kind::*;
use Target::*;

/// The forms of this lane, by panel section.
pub static W7_TOOLS: &[Tool] = &[
    // ---- the Record panel: options and capture ----
    t("transport.record_options", "Count-In, Pre-Roll and Record Mode", "Record options", Project, &[f("count_in_bars", "Count-in bars", Int, "0"), f("pre_roll_bars", "Pre-roll bars", Int, "0"), f("mode", "Mode", Choice(Src::Schema), "overdub")], "How a recording pass starts (bars clicked or played before the play head) and what it keeps (overdub, replace, keep history). Project state: one undo step"),
    t("transport.metronome_options", "Metronome Sound and Level", "Record options", Project, &[f("level", "Level 0..2", Num, "1"), f("sound", "Sound", Choice(Src::Schema), "classic"), f("accent", "Accent bar", Bool, "true"), f("record_only", "Only while recording", Bool, "")], "How the metronome clicks (K switches it on). The engine journals a change as an undo step (measured)"),
    t("transport.punch_set", "Punch Region", "Record options", Project, &[f("start", "Punch in at", Pos, "2"), f("end", "Punch out at", Pos, "3"), f("enabled", "Armed", Bool, "true")], "The range a recording pass captures inside (bar.beat.tick). An empty range is refused by the engine. One undo step"),
    t("record.route_source", "Record From", "Record options", Project, &[f("route", "Route", Int, "0"), f("source", "Source", Choice(Src::Schema), "master"), f("channel", "Channel", Choice(Src::Buses), ""), f("tap", "Tap", Choice(Src::Schema), ""), f("side", "Side", Choice(Src::Schema), "")], "Where a record route takes its audio: the input (default), the master mix, or a mixer channel at a tap point. One undo step"),
    plain(t("track.set_arm", "Arm With Input Channel", "Input", SelTrack, &[f("armed", "Armed", Bool, "true"), f("input_channel", "Input channel (from 0)", Int, "0")], "Arm the selected audio track on a chosen input channel of the device (the panel's R arms on the stereo pair's first channel)")),
    t("pdc.set_offset", "Track Delay (Latency Offset)", "Input", SelTarget, &[f("offset_samples", "Samples", Int, "0")], "Play the selected track later (positive) or earlier (negative) by whole samples: the manual latency offset. One undo step"),
    plain(t("record.retro_capture_to_take", "Write the Retained Audio", "Capture", Project, &[f("file", "WAV file", Text, "")], "Write what retrospective capture has held (the take you did not press record for) to a new 24-bit WAV file")),
    t("midi.retro_capture_to_clip", "Capture MIDI into a Clip", "Capture", SelTrack, &[f("length", "Length (empty: all)", Ticks, "")], "Write the MIDI retrospective capture holds into a new clip on the selected instrument track. One undo step"),
    plain(t("record.sampler_capture", "Sampler Capture", "Capture", SelTrack, &[f("seconds", "Seconds (max 30)", Num, "2")], "Record the input straight into the selected track's AudioFileProcessor or SlicerT (bounded; Stop ends it early, Land keeps it)")),
    t("record.sampler_capture_land", "Land Sampler Take", "Capture", Project, &[f("file", "WAV file (empty: Recordings)", Text, "")], "Keep the finished sampler take as a WAV file (the engine journals it: one undo step, measured)"),
    // ---- the sample editor's typed range ----
    t("sample.edit_range", "Edit a Range (typed)", "Sample range", AudioClip, &[f("op", "Operation", Choice(Src::Schema), "gain"), f("from", "From frame (empty: the selection)", Int, ""), f("to", "To frame", Int, ""), f("gain_db", "Gain dB", Num, "-6")], "One range operation on source frames typed here, or on the selection drawn on the waveform when they are left empty. One undo step"),
    // ---- the Audio panel ----
    t("clip.time_scale", "Time Scale", "Clip audio", AudioClip, &[f("factor", "Factor 0.125..8", Num, "2")], "Scale the selected clip's content in time (2 = twice as long; pitch kept when its stretch mode keeps it)"),
    t("clip.speed", "Speed (Varispeed)", "Clip audio", AudioClip, &[f("from", "From %", Int, "100"), f("to", "To %", Int, ""), f("fade_in", "Tape start", Ticks, ""), f("fade_out", "Tape stop", Ticks, "")], "The clip's speed with the pitch going with it, ramped from one percentage to another"),
    t("clip.remove_silence", "Remove Silence", "Clip audio", AudioClip, &[f("threshold_db", "Below dB", Num, "-50"), f("min_length", "For at least", Ticks, "1/4")], "Cut out every stretch quieter than the threshold (the clip is split and the quiet pieces deleted)"),
    t("clip.audio_to_midi", "Audio to MIDI", "Clip audio", AudioClip, &[], "Find the notes of a monophonic line and write them onto a new instrument track"),
    t("clip.slice_to_instrument", "Slice to Instrument", "Clip audio", AudioClip, &[f("at", "Cut at", Choice(Src::Schema), "transients")], "Slice the clip into a new SlicerT track with a MIDI clip that plays the slices where they sat"),
    t("clip.process", "Process Through a Chain", "Clip audio", AudioClip, &[f("from", "Chain of", Choice(Src::Targets), ""), f("tail", "Tail seconds", Num, "")], "Print the clip through the devices of a track's or channel's chain: its source becomes the processed audio"),
    t("freeze.track", "Freeze Track", "Freeze and bounce", SelTrack, &[f("out", "WAV file (empty: beside the project)", Text, "")], "Render the selected track and play the render instead of its clips"),
    t("freeze.region", "Freeze Region", "Freeze and bounce", SelTrack, &[f("start", "From", Pos, "1"), f("end", "To", Pos, "2"), f("out", "WAV file (empty: beside the project)", Text, "")], "Freeze one range of the selected track; clips crossing its edges are cut"),
    t("freeze.unfreeze", "Unfreeze Track", "Freeze and bounce", SelTrack, &[], "The selected track plays its own clips again (the render stays on disk)"),
    t("freeze.bus", "Freeze Bus", "Freeze and bounce", Project, &[f("channel", "Bus", Choice(Src::Buses), ""), f("out", "WAV file (empty: beside the project)", Text, "")], "Render a mixer bus's input and play the render instead"),
    t("freeze.unfreeze_bus", "Unfreeze Bus", "Freeze and bounce", Project, &[f("channel", "Bus", Choice(Src::Buses), "")], "The bus plays its live inputs again"),
    plain(t("bounce.in_place", "Bounce to File", "Freeze and bounce", SelTrack, &[f("out", "WAV file (empty: beside the project)", Text, "")], "Render the selected track's own output to a WAV file (nothing in the project changes)")),
    t("bounce.land", "Bounce in Place", "Freeze and bounce", SelTrack, &[], "Render the selected track's output onto a new audio track (the source is muted)"),
    plain(t("detect.analyze", "Analyse Tempo and Key", "Detect", Project, &[f("path", "Audio file (empty: the selected clip's)", Text, ""), f("max_seconds", "Seconds", Num, "")], "What tempo, first hit and key the file implies (nothing changes)")),
    t("detect.apply", "Apply Detected Tempo and Key", "Detect", Project, &[f("path", "Audio file (empty: the selected clip's)", Text, ""), f("tempo", "Tempo", Bool, "true"), f("key", "Key", Bool, "true")], "Write the detected tempo into the tempo map and the key into the project. One undo step"),
    plain(t("stem.job_start", "Split to Stems", "Stems", Project, &[f("source", "Audio file (empty: the selected clip's)", Text, ""), f("quality", "Quality", Choice(Src::Schema), "standard")], "Queue an offline 4-stem separation (drums, bass, other, vocals); it needs the separation model")),
    plain(t("stem.job_result", "Write Stems", "Stems", Project, &[f("job_id", "Job", Int, "1"), f("out", "Folder", Text, "")], "Write a finished job's four stems as WAV files into a folder")),
    t("stem.tracks_create", "Stems to Tracks", "Stems", Project, &[f("job_id", "Job", Int, "1"), f("name", "Name", Text, ""), f("position", "At", Pos, "1")], "Put a finished job's four stems on four new audio tracks. One undo step"),
    t("video.clip_add", "Add Video Clip", "Video", Project, &[f("path", "Video file", Text, ""), f("offset", "At", Pos, "1")], "Add a video file to the project's video track at a song position. One undo step"),
    t("video.attach", "Attach Video (Replace)", "Video", Project, &[f("path", "Video file", Text, ""), f("offset", "At", Pos, "1")], "Replace the video track with this one file. One undo step"),
    t("video.detach", "Detach All Video", "Video", Project, &[], "Take every video clip off the project (the files stay). One undo step"),
    t("video.extract_audio", "Extract Video Audio", "Video", Project, &[f("out", "WAV file (empty: beside the project)", Text, "")], "Decode the first video clip's sound onto a new audio track"),
    plain(t("video.render_frames", "Render Video Frames", "Video", Project, &[f("from", "From", Pos, "1"), f("to", "To", Pos, "2"), f("out", "Folder", Text, ""), f("fps", "Frames a second", Num, "")], "Write the video track's frames over a song range as PNG files")),
    plain(t("video.window_show", "Video Window", "Video", Project, &[f("shown", "Shown", Bool, "true")], "Show the engine's video window (the engine has none in serve mode, and says so)")),
];

pub const RECORD_GROUPS: &[&str] = &["Record options", "Input", "Capture", "Automation trim", "MIDI ports"];
pub const AUDIO_GROUPS: &[&str] = &["Clip audio", "Freeze and bounce", "Detect", "Stems", "Video"];

/// The engine id of a UI clip or track (plain commands; one the engine has not named is refused).
pub fn eclip(c: ClipId) -> Option<String> {
    (c < 10_000_000).then(|| format!("clip-{c}"))
}
pub fn etrack(t: TrackId) -> Option<String> {
    (t < 5_000_000).then(|| format!("trk-{t}"))
}

/// Engine ticks (48 a beat) from UI ticks (480 a beat).
pub fn e_ticks(ui: i64) -> i64 {
    ui / crate::tools_ui::TS
}
