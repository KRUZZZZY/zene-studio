//! What Rune says without being asked (wave 3, W12), beside W6's tempo and play-position words, each
//! through the one announcement path (`Prefs::to_say`, spoken as the user's level allows and logged):
//!
//! - **Launcher changes** (the Qt app's `SessionAnnouncements.cpp`): from the engine's
//!   `session.get_state`, "Verse playing" when two or more cells of a scene start together, else
//!   "Bass, scene 2: Riff playing"; the same for stopping (a whole scene only when every cell it had
//!   playing stopped). The first read only seeds. The state is the launcher's own read; while the
//!   transport plays and every announcement is wanted it is read even with the launcher hidden.
//! - **Song transitions** (`AccessibleAnnouncements.cpp`): "Recording" and "Recording stopped", "Saved
//!   song.mmpz", "Opened song.mmpz", and "Not done: ..." (assertive) when an edit is refused.
//! - **Peak crossings** (`MeterSpeech.cpp`): with the engine's peak watch on (`meter.set_peak_watch`),
//!   "Master peak -3.2 dBFS crossed the -6.0 dBFS threshold." once each time the master's level rises
//!   from below the threshold to at or above it (and the same for the armed inputs' level); it arms
//!   again when the level falls below.

use serde_json::{Value, json};

use crate::model::TrackKind;
use crate::prefs::Announce;
use crate::state::App;
use crate::tools::ToolKey;

/// What was last seen, to tell a change from a state.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Seen {
    /// (tracks, scenes, playing scene per track or -1); `None` until the first read.
    session: Option<(usize, usize, Vec<i64>)>,
    rec: bool,
    busy: Option<String>,
    status: String,
    master_high: bool,
    input_high: bool,
}

/// The launcher state is wanted while the transport plays and every announcement is wanted.
pub fn tools_wants(s: &App) -> Vec<ToolKey> {
    if s.engine.tools().is_some() && s.playing() && s.prefs.rune.announce == Announce::All {
        vec![ToolKey::Session]
    } else {
        Vec::new()
    }
}

/// The peak watch's switch and threshold (read again after any edit). Asked only once the catalogue
/// has been read for a panel: this read alone never makes Rune read the 0.9 MB catalogue, and nothing
/// is read at start-up (so the peak watch is followed from the first panel that needed the catalogue).
pub fn desk_wants(s: &App) -> Vec<(String, Value)> {
    let catalogue = s.engine.surface().and_then(|v| v.catalog()).is_some();
    // The user's own theme colours are followed on the same terms (`studio_theme.rs`).
    let mut w = crate::studio_theme::desk_wants(s);
    if catalogue && s.engine.desk().is_some() && s.prefs.rune.announce == Announce::All {
        w.push(("meter.set_peak_watch".into(), json!({})));
    }
    w
}

fn say(s: &mut App, text: String, error: bool) {
    s.prefs.to_say.push((text, error));
}

fn column_title(s: &App, track: usize) -> String {
    let songs: Vec<&str> = s.project.tracks.iter().filter(|t| !matches!(t.kind, TrackKind::Master | TrackKind::Bus)).map(|t| t.name.as_str()).collect();
    songs.get(track).filter(|n| !n.trim().is_empty()).map_or(format!("Track {}", track + 1), |n| n.to_string())
}

fn scene_label(v: &Value, scene: usize) -> String {
    let name = v["scenes"][scene]["name"].as_str().unwrap_or("").trim();
    if name.is_empty() { format!("Scene {}", scene + 1) } else { name.to_string() }
}

fn cell_name(v: &Value, track: usize, scene: usize) -> String {
    v["slots"].as_array().into_iter().flatten().find(|x| x["track"].as_u64() == Some(track as u64) && x["scene"].as_u64() == Some(scene as u64))
        .and_then(|x| x["name"].as_str()).map(str::trim).filter(|n| !n.is_empty()).unwrap_or("clip").to_string()
}

/// The sentences for one launcher change: `was` and `now` hold each track's playing scene (or -1).
pub fn session_words(s: &App, v: &Value, was: &[i64], now: &[i64]) -> Vec<String> {
    let mut out = Vec::new();
    let started: Vec<usize> = (0..now.len()).filter(|&t| now[t] >= 0 && now[t] != was[t]).collect();
    let stopped: Vec<usize> = (0..now.len()).filter(|&t| now[t] < 0 && was[t] >= 0).collect();
    let count = |list: &[usize], of: &[i64], sc: i64| list.iter().filter(|&&t| of[t] == sc).count();
    let mut said = Vec::new();
    for &t in &started {
        let sc = now[t];
        if count(&started, now, sc) >= 2 && !said.contains(&sc) {
            said.push(sc);
            out.push(format!("{} playing", scene_label(v, sc as usize)));
        }
    }
    for &t in started.iter().filter(|&&t| !said.contains(&now[t])) {
        out.push(format!("{}, scene {}: {} playing", column_title(s, t), now[t] + 1, cell_name(v, t, now[t] as usize)));
    }
    let mut said = Vec::new();
    for &t in &stopped {
        let sc = was[t];
        let had = was.iter().filter(|&&x| x == sc).count();
        if had > 1 && count(&stopped, was, sc) == had && !said.contains(&sc) {
            said.push(sc);
            out.push(format!("{} stopped", scene_label(v, sc as usize)));
        }
    }
    for &t in stopped.iter().filter(|&&t| !said.contains(&was[t])) {
        out.push(format!("{}, scene {}: {} stopped", column_title(s, t), was[t] + 1, cell_name(v, t, was[t] as usize)));
    }
    out
}

fn session(s: &mut App) {
    let Some(v) = s.engine.tools().and_then(|t| t.get(&ToolKey::Session)).cloned() else { return };
    let (tracks, scenes) = (v["grid"]["tracks"].as_u64().unwrap_or(0) as usize, v["grid"]["scenes"].as_u64().unwrap_or(0) as usize);
    let mut now = vec![-1i64; tracks];
    for c in v["columns"].as_array().into_iter().flatten() {
        let (t, sc) = (c["track"].as_u64().or(c["column"].as_u64()).unwrap_or(u64::MAX) as usize, c["scene"].as_i64().unwrap_or(-1));
        if t < tracks && sc >= 0 && (sc as usize) < scenes && c["phase"].as_str().unwrap_or("playing") == "playing" {
            now[t] = sc;
        }
    }
    let was = match &s.studio.seen.session {
        Some((t0, s0, w)) if *t0 == tracks && *s0 == scenes => w.clone(),
        _ => {
            s.studio.seen.session = Some((tracks, scenes, now));
            return;
        }
    };
    if was != now {
        for w in session_words(s, &v, &was, &now) {
            say(s, w, false);
        }
        s.studio.seen.session = Some((tracks, scenes, now));
    }
}

fn transitions(s: &mut App) {
    let rec = s.engine.recording().is_some_and(|r| r.recording());
    if rec != s.studio.seen.rec {
        s.studio.seen.rec = rec;
        say(s, if rec { "Recording".into() } else { "Recording stopped".into() }, false);
    }
    let info = s.engine.file_info();
    let busy = info.as_ref().and_then(|i| i.busy.clone());
    if busy.is_none() {
        if let (Some(was), Some(i)) = (s.studio.seen.busy.clone(), info.as_ref()) {
            // The name the operation was made with ("Saving song.mmpz"), else the file's.
            let file = i.file.as_ref().and_then(|f| f.file_name()).map(|f| f.to_string_lossy().into_owned()).unwrap_or_default();
            let named = |verb: &str| was.strip_prefix(verb).map(str::trim).filter(|n| !n.is_empty()).unwrap_or(&file).to_string();
            if was.starts_with("Saving") && !i.modified {
                say(s, format!("Saved {}", named("Saving")).trim().to_string(), false);
            } else if was.starts_with("Opening") {
                say(s, format!("Opened {}", named("Opening")).trim().to_string(), false);
            }
        }
    }
    s.studio.seen.busy = busy;
    if s.status != s.studio.seen.status {
        s.studio.seen.status = s.status.clone();
        if s.status.contains("refused") {
            let words = format!("Not done: {}", s.status);
            say(s, words, true);
        }
    }
}

/// The words for a peak crossing, as the Qt app says them.
pub fn crossing(source: &str, peak_db: f64, threshold: f64) -> String {
    format!("{source} peak {peak_db:.1} dBFS crossed the {threshold:.1} dBFS threshold.")
}

fn peaks(s: &mut App) {
    let watch = s.engine.desk().and_then(|d| d.get("meter.set_peak_watch", &json!({}))).cloned();
    let Some(w) = watch.filter(|w| w["enabled"] == true) else {
        s.studio.seen.master_high = false;
        s.studio.seen.input_high = false;
        return;
    };
    let threshold = w["threshold_dbfs"].as_f64().unwrap_or(-6.0);
    let master = s.project.tracks.iter().find(|t| t.kind == TrackKind::Master).map(|t| t.id);
    let level = master.map(|id| s.engine.snapshot().meter(id).0).unwrap_or(0.0) as f64;
    let db = if level > 0.0 { 20.0 * level.log10() } else { -120.0 };
    let high = db >= threshold;
    if high && !s.studio.seen.master_high {
        say(s, crossing("Master", db, threshold), false);
    }
    s.studio.seen.master_high = high;
    let input = s.engine.recording().and_then(|r| r.armed.iter().map(|a| a.level_db as f64).reduce(f64::max));
    let high = input.is_some_and(|db| db >= threshold);
    if high && !s.studio.seen.input_high {
        say(s, crossing("Input", input.unwrap_or(-120.0), threshold), false);
    }
    s.studio.seen.input_high = high;
}

/// Once a frame (`poll`): queue what changed for the announcement path.
pub fn follow(s: &mut App) {
    let spoken = crate::studio::follow(s);
    crate::studio_theme::follow(s);
    if s.prefs.rune.announce == Announce::Off {
        return;
    }
    if let Some(words) = spoken {
        say(s, words, false);
    }
    session(s);
    transitions(s);
    peaks(s);
}
