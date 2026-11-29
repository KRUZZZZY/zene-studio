//! The project model: plain data, cloneable, comparable. Nothing here knows about Rune.
//! Time is integer ticks so snapping and undo comparisons are exact.

use std::sync::Arc;

/// Ticks per quarter-note beat.
pub const TPB: i64 = 480;
pub const BEATS_PER_BAR: i64 = 4;
pub const BAR: i64 = TPB * BEATS_PER_BAR;
/// Peak samples kept per beat of synthesised demo audio.
pub const PEAKS_PER_BEAT: usize = 24;

pub type TrackId = u32;
pub type ClipId = u32;
pub type NoteId = u32;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum TrackKind {
    Audio,
    Instrument,
    Bus,
    Master,
    /// Engine track types the UI shows but cannot edit yet (Q050-507: shown honestly, read-only).
    Pattern,
    Automation,
    Other,
}

impl TrackKind {
    /// Tracks that own a timeline lane (every kind but the mixer-only strips).
    pub fn is_lane(self) -> bool {
        !matches!(self, TrackKind::Bus | TrackKind::Master)
    }
    /// Lanes the UI can put clips on and edit.
    pub fn is_editable_lane(self) -> bool {
        matches!(self, TrackKind::Audio | TrackKind::Instrument)
    }
}

#[derive(Clone, Debug, PartialEq)]
pub struct Track {
    pub id: TrackId,
    pub name: String,
    pub kind: TrackKind,
    /// Index into the theme's track palette.
    pub color: usize,
    pub volume_db: f32,
    /// -1 (left) to 1 (right).
    pub pan: f32,
    pub mute: bool,
    pub solo: bool,
    /// The bus this strip feeds; `None` feeds the master.
    pub output: Option<TrackId>,
    /// What plays the notes, for instrument tracks (a label only: nothing is hosted).
    pub source: String,
    /// It has a mixer strip of its own (fader, pan, meter). With an engine, a track has one only
    /// when it alone feeds a mixer channel; a track on the master or on a shared channel has none.
    pub strip: bool,
    /// Hidden from the arranger (W2: the engine's `track.set_visible`, or inside a collapsed folder).
    /// It still plays and keeps its mixer strip; only the lanes leave it out.
    pub hidden: bool,
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Note {
    pub id: NoteId,
    /// Ticks from the clip's start.
    pub start: i64,
    pub len: i64,
    pub pitch: u8,
    pub vel: u8,
}

/// Synthesised demo peaks standing in for an audio file's overview. Not audio.
#[derive(Clone, Debug)]
pub struct Peaks(pub Arc<[f32]>);

impl PartialEq for Peaks {
    fn eq(&self, other: &Self) -> bool {
        // The pointer check is the fast path undo comparisons take; the slices decide otherwise.
        Arc::ptr_eq(&self.0, &other.0) || self.0 == other.0
    }
}

/// One answer, placed on the clip: bucket `i` starts `rel_start + i * ticks_per_bucket` (UI ticks)
/// after the clip's start; `vals` are min, max pairs.
#[derive(Clone, Debug, PartialEq)]
pub struct Wave {
    pub vals: Arc<[f32]>,
    pub rel_start: f64,
    pub ticks_per_bucket: f64,
    pub reversed: bool,
    /// Warp markers exist: the linear mapping does not hold (drawn as such, labelled).
    pub warped: bool,
    /// The source frames `[start, end)` the buckets cover.
    pub frames: (i64, i64),
}

impl Wave {
    pub fn buckets(&self) -> usize {
        self.vals.len() / 2
    }
    /// (min, max) over UI ticks `[a, b)` from the clip's start; `None` where there is no audio.
    pub fn range(&self, a: f64, b: f64) -> Option<(f32, f32)> {
        let n = self.buckets();
        if n == 0 || self.ticks_per_bucket <= 0.0 {
            return None;
        }
        let first = ((a - self.rel_start) / self.ticks_per_bucket).floor().max(0.0) as usize;
        let last = (((b - self.rel_start) / self.ticks_per_bucket).ceil().max(0.0) as usize).min(n);
        if first >= last {
            return None;
        }
        let (mut lo, mut hi) = (f32::MAX, f32::MIN);
        for i in first..last {
            let j = if self.reversed { n - 1 - i } else { i };
            lo = lo.min(self.vals[2 * j]);
            hi = hi.max(self.vals[2 * j + 1]);
        }
        Some((lo, hi))
    }
}

/// The bucket count a clip `px` points wide asks for: one bucket per 2 points, a power of two
/// (so small zoom changes reuse an answer), 8..8192 (the engine's bound).
pub fn wave_buckets(px: f32) -> u32 {
    let want = (px / 2.0).max(8.0) as u32;
    want.next_power_of_two().clamp(8, 8192)
}

#[derive(Clone, Debug, PartialEq)]
pub enum ClipKind {
    /// `offset` is how far into the source the clip starts, in ticks.
    Audio { peaks: Peaks, offset: i64 },
    Midi { notes: Vec<Note> },
    /// A clip of a kind the UI cannot show or edit yet (pattern, automation): drawn as a plain block.
    Other { kind: String },
}

#[derive(Clone, Debug, PartialEq)]
pub struct Clip {
    pub id: ClipId,
    pub track: TrackId,
    pub start: i64,
    pub len: i64,
    pub name: String,
    pub gain_db: f32,
    pub muted: bool,
    pub kind: ClipKind,
}

impl Clip {
    pub fn end(&self) -> i64 {
        self.start + self.len
    }
    pub fn is_midi(&self) -> bool {
        matches!(self.kind, ClipKind::Midi { .. })
    }
    pub fn notes(&self) -> &[Note] {
        match &self.kind {
            ClipKind::Midi { notes } => notes,
            ClipKind::Audio { .. } | ClipKind::Other { .. } => &[],
        }
    }
    pub fn notes_mut(&mut self) -> Option<&mut Vec<Note>> {
        match &mut self.kind {
            ClipKind::Midi { notes } => Some(notes),
            ClipKind::Audio { .. } | ClipKind::Other { .. } => None,
        }
    }
    /// The demo peak (0..1) at `tick` ticks into the clip.
    pub fn peak_at(&self, tick: i64) -> f32 {
        match &self.kind {
            ClipKind::Audio { peaks, offset } => {
                let i = ((tick + offset).max(0) as usize * PEAKS_PER_BEAT) / TPB as usize;
                peaks.0.get(i).copied().unwrap_or(0.0)
            }
            ClipKind::Midi { .. } | ClipKind::Other { .. } => 0.0,
        }
    }
}

/// The arrangement loop, `[start, end)` in ticks, and whether the transport plays round it.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct LoopRegion {
    pub enabled: bool,
    pub start: i64,
    pub end: i64,
}

impl LoopRegion {
    /// Bars 1 to 4, off: the demo's loop before anyone sets one.
    pub const DEFAULT: LoopRegion = LoopRegion { enabled: false, start: 0, end: 4 * BAR };
}

/// What tempo values the engine behind the UI takes. The real engine stores whole BPM only
/// (`transport.set_tempo` refuses 120.5), so the UI steps, enters and shows whole BPM with it.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct TempoRule {
    pub min: f32,
    pub max: f32,
    /// Only whole BPM.
    pub whole: bool,
}

impl TempoRule {
    /// The simulation: 0.1 BPM steps from 40 to 240.
    pub const DEMO: TempoRule = TempoRule { min: 40.0, max: 240.0, whole: false };
    /// The engine: whole BPM from 10 to 999 (`transport.set_tempo`'s schema).
    pub const ENGINE: TempoRule = TempoRule { min: 10.0, max: 999.0, whole: true };

    pub fn text(&self, bpm: f32) -> String {
        if self.whole { format!("{bpm:.0}") } else { format!("{bpm:.1}") }
    }
    /// A typed tempo, validated: the entry is never silently rounded or clamped (the contract's
    /// numeric-entry rule); the error says what the engine takes.
    pub fn parse(&self, text: &str) -> Result<f32, String> {
        let t = text.trim().trim_end_matches("bpm").trim_end_matches("BPM").trim();
        let v: f32 = t.parse().map_err(|_| format!("\"{}\" is not a tempo: type a number of beats per minute", text.trim()))?;
        if !v.is_finite() || v < self.min || v > self.max {
            return Err(format!("{t} BPM is outside {}..{} BPM", self.min, self.max));
        }
        if self.whole && v.fract().abs() > 1e-6 {
            return Err(format!("{t} BPM was not applied: the engine's tempo is whole BPM only (type {:.0} or {:.0})", v.floor(), v.ceil()));
        }
        if !self.whole && ((v * 10.0).fract().abs() > 1e-3) {
            return Err(format!("{t} BPM was not applied: tempo takes steps of 0.1 BPM"));
        }
        Ok(v)
    }
    /// How a step of `d` BPM from `bpm` lands, or `None` past the range.
    pub fn step(&self, bpm: f32, d: f32) -> Option<f32> {
        let v = if self.whole { (bpm + d).round() } else { ((bpm + d) * 10.0).round() / 10.0 };
        (v >= self.min && v <= self.max).then_some(v)
    }
}

/// A typed position: `bar`, `bar.beat` or `bar.beat.tick` (1-based bars and beats, as the
/// readout writes it). Returns ticks.
pub fn parse_position(text: &str) -> Result<i64, String> {
    let t = text.trim();
    let parts: Vec<&str> = t.split('.').collect();
    let num = |s: &str| s.trim().parse::<i64>().map_err(|_| format!("\"{t}\" is not a position: type bar, bar.beat or bar.beat.tick, e.g. 5 or 5.3"));
    let (bar, beat, tick) = match parts.as_slice() {
        [b] => (num(b)?, 1, 0),
        [b, be] => (num(b)?, num(be)?, 0),
        [b, be, tk] => (num(b)?, num(be)?, num(tk)?),
        _ => return Err(format!("\"{t}\" is not a position: type bar, bar.beat or bar.beat.tick")),
    };
    if bar < 1 || !(1..=BEATS_PER_BAR).contains(&beat) || !(0..TPB).contains(&tick) {
        return Err(format!("\"{t}\" is not a position: bars start at 1, beats run 1..{BEATS_PER_BAR}, ticks 0..{}", TPB - 1));
    }
    Ok((bar - 1) * BAR + (beat - 1) * TPB + tick)
}

#[derive(Clone, Debug, PartialEq)]
pub struct Project {
    pub name: String,
    pub tempo: f32,
    /// `None`: the engine cannot report one (an engine without `transport.loop_get`).
    pub loop_region: Option<LoopRegion>,
    pub tracks: Vec<Track>,
    pub clips: Vec<Clip>,
    /// Song length in ticks (the ruler and playback end here).
    pub length: i64,
    pub next_id: u32,
}

impl Project {
    pub fn fresh_id(&mut self) -> u32 {
        self.next_id += 1;
        self.next_id
    }
    pub fn track(&self, id: TrackId) -> Option<&Track> {
        self.tracks.iter().find(|t| t.id == id)
    }
    pub fn track_mut(&mut self, id: TrackId) -> Option<&mut Track> {
        self.tracks.iter_mut().find(|t| t.id == id)
    }
    pub fn clip(&self, id: ClipId) -> Option<&Clip> {
        self.clips.iter().find(|c| c.id == id)
    }
    pub fn clip_mut(&mut self, id: ClipId) -> Option<&mut Clip> {
        self.clips.iter_mut().find(|c| c.id == id)
    }
    /// Tracks that own a timeline lane, in display order.
    pub fn lanes(&self) -> impl Iterator<Item = &Track> {
        self.tracks.iter().filter(|t| t.kind.is_lane() && !t.hidden)
    }
    pub fn lane_index(&self, id: TrackId) -> Option<usize> {
        self.lanes().position(|t| t.id == id)
    }
    pub fn lane_at(&self, index: usize) -> Option<&Track> {
        self.lanes().nth(index)
    }
    pub fn any_solo(&self) -> bool {
        self.tracks.iter().any(|t| t.solo)
    }
    /// Whether a strip is heard, given mute and solo across the project. A bus stays audible
    /// while any strip feeding it is soloed.
    pub fn audible(&self, t: &Track) -> bool {
        if t.mute {
            return false;
        }
        if !self.any_solo() || t.solo || t.kind == TrackKind::Master {
            return true;
        }
        match t.kind {
            TrackKind::Bus => self.tracks.iter().any(|c| c.output == Some(t.id) && c.solo),
            _ => t.output.and_then(|b| self.track(b)).is_some_and(|b| b.solo),
        }
    }
    /// A clip may live on a track of its own kind: audio on audio, notes on instruments.
    pub fn accepts(&self, track: TrackId, midi: bool) -> bool {
        self.track(track).is_some_and(|t| t.kind == if midi { TrackKind::Instrument } else { TrackKind::Audio })
    }

    /// The owner's overlap rule: a clip that lands on a neighbour trims it. `movers` win.
    pub fn trim_under(&mut self, movers: &[ClipId]) {
        let spans: Vec<(TrackId, i64, i64)> =
            movers.iter().filter_map(|&id| self.clip(id)).map(|c| (c.track, c.start, c.end())).collect();
        let mut added = Vec::new();
        for (track, s, e) in spans {
            let mut next = self.next_id;
            for c in self.clips.iter_mut().filter(|c| c.track == track && !movers.contains(&c.id)) {
                if c.end() <= s || c.start >= e {
                    continue;
                }
                if c.start >= s && c.end() <= e {
                    c.len = 0; // fully covered: removed below
                } else if c.start < s && c.end() > e {
                    // The mover lands inside: keep the head, and the tail as a new clip.
                    let mut tail = c.clone();
                    next += 1;
                    tail.id = next;
                    cut_head(&mut tail, e - c.start);
                    added.push(tail);
                    c.len = s - c.start;
                    drop_notes_past(c);
                } else if c.start < s {
                    c.len = s - c.start;
                    drop_notes_past(c);
                } else {
                    cut_head(c, e - c.start);
                }
            }
            self.next_id = next;
        }
        self.clips.retain(|c| c.len > 0);
        self.clips.extend(added);
    }
}

fn cut_head(c: &mut Clip, by: i64) {
    c.start += by;
    c.len -= by;
    match &mut c.kind {
        ClipKind::Audio { offset, .. } => *offset += by,
        ClipKind::Midi { notes } => {
            notes.retain(|n| n.start >= by);
            notes.iter_mut().for_each(|n| n.start -= by);
        }
        ClipKind::Other { .. } => {}
    }
}

fn drop_notes_past(c: &mut Clip) {
    let len = c.len;
    if let ClipKind::Midi { notes } = &mut c.kind {
        notes.retain(|n| n.start < len);
    }
}

/// Bar.beat.tick, 1-based bars and beats, as every DAW ruler writes it.
pub fn bar_beat(tick: i64) -> String {
    let t = tick.max(0);
    format!("{}.{}.{:03}", t / BAR + 1, (t % BAR) / TPB + 1, t % TPB)
}

/// A length as bars and beats ("2 bars", "1 bar 2 beats", "3 beats", "1/16").
pub fn length_text(ticks: i64) -> String {
    let (bars, rest) = (ticks / BAR, ticks % BAR);
    let beats = rest as f32 / TPB as f32;
    let plural = |n: i64, w: &str| format!("{n} {w}{}", if n == 1 { "" } else { "s" });
    match (bars, rest) {
        (0, r) if r < TPB && r > 0 && TPB % r == 0 => format!("1/{}", BAR / r),
        (0, _) => format!("{} beat{}", trim_float(beats), if (beats - 1.0).abs() < 1e-3 { "" } else { "s" }),
        (b, 0) => plural(b, "bar"),
        (b, _) => format!("{} {} beat{}", plural(b, "bar"), trim_float(beats), if (beats - 1.0).abs() < 1e-3 { "" } else { "s" }),
    }
}

fn trim_float(v: f32) -> String {
    let s = format!("{v:.2}");
    s.trim_end_matches('0').trim_end_matches('.').to_string()
}

pub fn clock_text(tick: f64, tempo: f32) -> String {
    let secs = (tick / TPB as f64 * 60.0 / tempo as f64).max(0.0);
    format!("{}:{:04.1}", (secs / 60.0) as u32, secs % 60.0)
}

pub fn db_text(db: f32) -> String {
    if db <= -60.0 { "-inf".into() } else { format!("{db:+.1}") }
}

pub fn pan_text(pan: f32) -> String {
    let p = (pan * 100.0).round() as i32;
    match p {
        0 => "C".into(),
        p if p < 0 => format!("{}L", -p),
        p => format!("{p}R"),
    }
}

pub fn pitch_name(pitch: u8) -> String {
    const NAMES: [&str; 12] = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];
    format!("{}{}", NAMES[pitch as usize % 12], pitch as i32 / 12 - 1)
}

pub fn is_black_key(pitch: u8) -> bool {
    matches!(pitch % 12, 1 | 3 | 6 | 8 | 10)
}

/// The grid a drag or a click lands on.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Snap {
    Bar,
    Half,
    Beat,
    Eighth,
    Sixteenth,
}

impl Snap {
    pub const ALL: [Snap; 5] = [Snap::Bar, Snap::Half, Snap::Beat, Snap::Eighth, Snap::Sixteenth];
    pub fn ticks(self) -> i64 {
        match self {
            Snap::Bar => BAR,
            Snap::Half => BAR / 2,
            Snap::Beat => TPB,
            Snap::Eighth => TPB / 2,
            Snap::Sixteenth => TPB / 4,
        }
    }
    pub fn label(self) -> &'static str {
        match self {
            Snap::Bar => "1 bar",
            Snap::Half => "1/2",
            Snap::Beat => "1/4",
            Snap::Eighth => "1/8",
            Snap::Sixteenth => "1/16",
        }
    }
    pub fn finer(self) -> Snap {
        Snap::ALL[(Snap::ALL.iter().position(|s| *s == self).unwrap_or(0) + 1).min(4)]
    }
    pub fn coarser(self) -> Snap {
        Snap::ALL[Snap::ALL.iter().position(|s| *s == self).unwrap_or(0).saturating_sub(1)]
    }
}

pub fn snap_to(tick: i64, grid: i64) -> i64 {
    if grid <= 1 { tick } else { (tick as f64 / grid as f64).round() as i64 * grid }
}

pub fn snap_floor(tick: i64, grid: i64) -> i64 {
    if grid <= 1 { tick } else { tick.div_euclid(grid) * grid }
}
