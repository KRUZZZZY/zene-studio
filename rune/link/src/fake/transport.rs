//! The fake engine's transport: a play head that moves with the wall clock at the project's tempo
//! and goes round the arrangement loop, `mixer.meters` (one read for every channel and the play
//! head), the metronome switch, and an offline `render.render` that writes a WAV file.
//!
//! Copied from the engine where the link depends on it (measured 2026-11-28): stopping puts the
//! play head back where playback started; `position` is the sub-tick play head, always in
//! `[position_ticks, position_ticks + 1)`; the loop wraps only a play head that is inside it; the
//! metronome state is reported only by `transport.set_metronome`'s reply (`previous`). The meters
//! are not audio: a channel reads 0.25 RMS while a note of an unmuted track on it is under the play
//! head, the master the loudest of them, everything else 0. The render is a 440 Hz tone wherever a
//! note sounds and digital silence elsewhere, at 44.1 kHz, 16-bit stereo.

use std::sync::Mutex;
use std::time::Instant;

use serde_json::{Value, json};

use super::project::{FProject, Reply};

/// Ticks a beat (the engine's resolution).
const TPB: f64 = 48.0;
pub const RENDER_RATE: u32 = 44_100;

#[derive(Clone, Debug)]
pub struct Clock {
    pub playing: bool,
    /// Where playback started (stop returns here) and the play head at `since`.
    start: f64,
    anchor: f64,
    since: Instant,
    pub metronome: bool,
    /// `transport.audition_start` in progress: (the track soloed, the play state to put back).
    pub audition: Option<(Option<String>, f64, bool)>,
}

impl Default for Clock {
    fn default() -> Self {
        Clock { playing: false, start: 0.0, anchor: 0.0, since: Instant::now(), metronome: false, audition: None }
    }
}

impl Clock {
    pub fn position(&self, p: &FProject) -> f64 {
        if !self.playing {
            return self.anchor;
        }
        let run = self.since.elapsed().as_secs_f64() * p.tempo as f64 / 60.0 * TPB;
        let x = self.anchor + run;
        let (ls, le) = (p.loop_start as f64, p.loop_end as f64);
        if p.loop_enabled && le > ls && self.anchor < le && x >= le {
            ls + (x - le) % (le - ls)
        } else {
            x
        }
    }

    /// Re-anchor at the current position (before a tempo or loop change takes effect).
    fn rebase(&mut self, p: &FProject) {
        self.anchor = self.position(p);
        self.since = Instant::now();
    }
}

fn transport_json(c: &Clock, p: &FProject) -> Value {
    let pos = c.position(p);
    json!({"playing": c.playing, "paused": false, "position_ticks": pos.floor() as i64, "position": pos, "tempo": p.tempo})
}

/// Answer a transport or meter command; `None` if `cmd` is not one.
pub fn handle<S>(no_meters: bool, clock: &Mutex<Clock>, state: &Mutex<S>, project: impl Fn(&S) -> &FProject, cmd: &str, args: &Value) -> Option<Reply> {
    let st = state.lock().unwrap();
    let p = project(&st);
    let mut c = clock.lock().unwrap();
    Some(Ok(match cmd {
        "transport.get_state" => {
            let mut v = transport_json(&c, p);
            v["master_volume"] = json!(100);
            v
        }
        "mixer.meters" if no_meters => return Some(Err(("not_found", "no command 'mixer.meters'".into()))),
        "mixer.meters" => {
            let on = if c.playing { p.sounding_channels(c.position(p)) } else { Vec::new() };
            let level = |ch: &str, master: bool| if (master && !on.is_empty()) || on.iter().any(|x| x == ch) { 0.25 } else { 0.0 };
            let chans: Vec<Value> = p.channels.iter().map(|ch| {
                let l = level(&ch.id, ch.master);
                json!({"channel": ch.id, "rms_left": l, "rms_right": l, "pre_peak_left": l * 1.4, "pre_peak_right": l * 1.4, "clipped": false, "gain_reduction_db": 0.0})
            }).collect();
            json!({"count": chans.len(), "channels": chans, "transport": transport_json(&c, p)})
        }
        "transport.play" => {
            if !c.playing {
                c.start = c.anchor;
                c.since = Instant::now();
                c.playing = true;
            }
            json!({"playing": true})
        }
        "transport.stop" => {
            c.playing = false;
            c.anchor = c.start;
            json!({"playing": false})
        }
        "transport.seek" => {
            let Some(t) = args["ticks"].as_i64().filter(|t| *t >= 0) else {
                return Some(Err(("invalid_args", "'ticks' must be a non-negative integer".into())));
            };
            c.anchor = t as f64;
            c.start = t as f64;
            c.since = Instant::now();
            json!({"position_ticks": t})
        }
        // As the engine: play from a position with every other track silenced; stop puts the
        // transport and the play position back. Session state, never journalled (nothing is heard
        // from the fake).
        "transport.audition_start" => {
            let Some(t) = args["position"].as_i64().filter(|t| *t >= 0) else {
                return Some(Err(("invalid_args", "args: missing required property 'position'".into())));
            };
            let track = args["track"].as_str().map(String::from);
            if c.audition.is_none() {
                c.audition = Some((track.clone(), c.anchor, c.playing));
            }
            c.anchor = t as f64;
            c.start = t as f64;
            c.since = Instant::now();
            c.playing = true;
            json!({"auditioning": true, "position": t, "track": track})
        }
        "transport.audition_stop" => {
            if let Some((_, at, playing)) = c.audition.take() {
                c.anchor = at;
                c.start = at;
                c.since = Instant::now();
                c.playing = playing;
            }
            json!({"auditioning": false})
        }
        "transport.set_metronome" => {
            let Some(on) = args["enabled"].as_bool() else {
                return Some(Err(("invalid_args", "'enabled' is required".into())));
            };
            let previous = c.metronome;
            c.metronome = on;
            json!({"enabled": on, "previous": previous})
        }
        // A tempo or loop edit is the project's (journalled there); the play head must not jump.
        "transport.set_tempo" | "transport.loop_set" => {
            c.rebase(p);
            return None;
        }
        _ => return None,
    }))
}

/// `render.render {out, start_ticks?, end_ticks?}`: the whole song (to the bar after the last
/// clip's end, as the engine) or exactly the given span, written as a 16-bit stereo WAV.
pub fn render(p: &FProject, args: &Value) -> Reply {
    let out = args["out"].as_str().ok_or(("invalid_args", "'out' is required".to_string()))?;
    let (start, end) = match (args["start_ticks"].as_i64(), args["end_ticks"].as_i64()) {
        (Some(s), Some(e)) if e > s && s >= 0 => (s, e),
        // As the engine (measured, Q050-513): to the bar after the last clip's end.
        (None, None) => (0, (p.song_end() / (4 * TPB as i64) + 1) * 4 * TPB as i64),
        _ => return Err(("invalid_args", "pass start_ticks and end_ticks together, end after start".into())),
    };
    // The applied export preset's rate (fake/render.rs passes it); the render path's default otherwise.
    let rate = args["rate"].as_u64().map_or(RENDER_RATE, |r| r as u32);
    let secs_per_tick = 60.0 / p.tempo.max(1) as f64 / TPB;
    let frames = ((end - start) as f64 * secs_per_tick * rate as f64).round() as usize;
    let mut pcm = Vec::with_capacity(frames * 4);
    // Which ticks sound, computed once per tick rather than per frame.
    // W19: a range played again and again (`loop_repeats`; a whole song's loop section is not this fake's).
    let again = if args["start_ticks"].is_i64() { args["loop_repeats"].as_i64().unwrap_or(1).max(1) } else { 1 };
    let frames = frames * again as usize;
    let sounding: Vec<bool> = std::iter::repeat_n(start..end, again as usize).flatten().map(|t| !p.sounding_channels(t as f64 + 0.5).is_empty()).collect();
    for i in 0..frames {
        let t = i as f64 / rate as f64;
        let tick = ((t / secs_per_tick) as usize).min(sounding.len().saturating_sub(1));
        let v = if sounding.get(tick).copied().unwrap_or(false) { 0.3 * (2.0 * std::f64::consts::PI * 440.0 * t).sin() } else { 0.0 };
        let s = (v * 32767.0) as i16;
        pcm.extend_from_slice(&s.to_le_bytes());
        pcm.extend_from_slice(&s.to_le_bytes());
    }
    let bytes = crate::wav::pcm_bytes(&pcm, 2, rate, 16);
    std::fs::write(out, &bytes).map_err(|e| ("io", format!("{out}: {e}")))?;
    Ok(json!({"path": out, "format": "wav", "frames": frames, "sample_rate": rate, "channels": 2, "bit_depth": "16", "bytes": bytes.len(),
              "range": {"start_ticks": start, "end_ticks": end}}))
}
