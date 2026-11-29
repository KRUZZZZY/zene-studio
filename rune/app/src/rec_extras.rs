//! The Record panel's W7 column (beside Q050-514's tracks, input and takes): the Record menu's
//! options (count-in, pre-roll and record mode; the metronome's sound; punch in and out; where a
//! route records from), MIDI recording on instrument tracks, retrospective capture of audio and
//! MIDI, the input level, a track's input channel and latency offset, sampler capture, and
//! restoring an interrupted capture. Every state shown is the engine's answer, read while the
//! panel is shown (the captures and the input level are polled: they move with no event).
//!
//! Input in tests is the Dummy device and its loopback TEST FIXTURE only: no real input device was
//! used for any of this, and nothing claims a microphone records.

use std::path::{Path, PathBuf};

use rune::{El, col, row};
use serde_json::{Value, json};
use zene_link::store::Scope;

use crate::command::Command;
use crate::model::*;
use crate::state::*;
use crate::theme::*;
use crate::tools::{ToolAsk, ToolEdit};
use crate::ui::{button, label, on_cmd, section, toggle};
use crate::w7::{RECORD_GROUPS, WKey, e_ticks, etrack};
use crate::w7_ui::{WCmd, got, key, why};

fn cmd(c: WCmd) -> Command {
    Command::W7(c)
}

/// Where this front end writes files the user asked for (retrospective takes, split channels):
/// beside the project ("<name> takes"), else `ZENE_RUNE_TAKES_DIR`, else `$XDG_STATE_HOME/zene-rune/
/// takes` (never the temporary folder: a take must outlive a reboot), as Q050-514's takes.
pub fn out_dir(s: &App) -> Option<PathBuf> {
    let file = s.engine.file_info().and_then(|f| f.file);
    let dir = match file {
        Some(f) => f.parent()?.join(format!("{} takes", f.file_stem().map(|x| x.to_string_lossy().into_owned()).unwrap_or_else(|| "project".into()))),
        None => match std::env::var_os("ZENE_RUNE_TAKES_DIR") {
            Some(d) => PathBuf::from(d),
            None => std::env::var_os("XDG_STATE_HOME").map(PathBuf::from).or_else(|| std::env::var_os("HOME").map(|h| PathBuf::from(h).join(".local/state")))?.join("zene-rune/takes"),
        },
    };
    std::fs::create_dir_all(&dir).ok()?;
    Some(dir)
}

/// A file name in `dir` that does not exist yet (names are never reused).
pub fn fresh(dir: &Path, base: &str, ext: &str) -> String {
    let safe: String = base.chars().map(|c| if c.is_alphanumeric() || " -_".contains(c) { c } else { '_' }).collect();
    (0..10_000).map(|i| if i == 0 { dir.join(format!("{safe}.{ext}")) } else { dir.join(format!("{safe} {i}.{ext}")) }).find(|p| !p.exists()).unwrap_or_else(|| dir.join(format!("{safe}.{ext}"))).display().to_string()
}

fn plain(cmd: &'static str, args: Value, refresh: Vec<WKey>) -> ToolAsk {
    ToolAsk::Do { cmd, args, refresh: refresh.into_iter().map(key).collect() }
}
fn edit(cmd: &'static str, args: Value, scopes: Vec<Scope>, refresh: Vec<WKey>) -> ToolAsk {
    ToolAsk::Edit(ToolEdit { cmd, args, scopes, refresh: refresh.into_iter().map(key).collect(), ..Default::default() })
}

/// How long a toggle's sent value stands in for the engine's (its reread takes milliseconds).
const TOGGLE_FRESH: std::time::Duration = std::time::Duration::from_secs(2);

/// The value a toggle press means: the opposite of the toggle's newest state, which is what this
/// toggle sent a moment ago until the engine's state says it (its reread takes milliseconds), else
/// the engine's state. A press made on a view drawn before that reread (a quick second press)
/// therefore undoes the first instead of repeating it. `_shown` is what the pressed view computed.
pub fn fresh_toggle(s: &mut App, key: String, cmd: &'static str, engine_on: bool, _shown: bool) -> bool {
    // A refused (or failed) reply to the toggle's command since it was sent ends the stand-in at once:
    // the engine's state is the truth again (the fifth field: the command's refusals when sent).
    let refused = s.engine.tools().and_then(|v| v.refusals.get(cmd).copied()).unwrap_or(0);
    s.w7.sent_toggles.retain(|t| t.2.elapsed() < TOGGLE_FRESH && !(t.0 == key && ((t.1 == engine_on && t.3) || refused > t.4)));
    let now_on = s.w7.sent_toggles.iter().find(|t| t.0 == key).map_or(engine_on, |t| t.1);
    let v = !now_on;
    s.w7.sent_toggles.retain(|t| t.0 != key);
    // Confirmed once the engine says `v` (the fourth field: the engine said otherwise when sent).
    s.w7.sent_toggles.push((key, v, std::time::Instant::now(), engine_on != v, refused));
    v
}

/// The Record panel's and the Audio panel's actions.
pub fn act(s: &mut App, c: WCmd) {
    let sel_track = s.focus_track();
    let punch = vec![WKey::Punch];
    let (ask, label): (ToolAsk, Option<&'static str>) = match c {
        WCmd::Form(f) => {
            if !s.record_shown() {
                s.show_w4(crate::tools_ui::Panel::Capture);
            }
            s.tools.open = Some(f);
            return;
        }
        WCmd::PunchHere(edge) => (edit("transport.punch_here", json!({"edge": edge}), vec![], punch), Some(if edge == "in" { "Punch In Here" } else { "Punch Out Here" })),
        WCmd::PunchClear => (edit("transport.punch_clear", json!({}), vec![], punch), Some("Clear Punch")),
        WCmd::PunchFromLoop => {
            let Some(l) = s.project.loop_region else {
                s.status = "The engine reports no loop to take the punch region from".into();
                return;
            };
            (edit("transport.punch_set", json!({"start": e_ticks(l.start), "end": e_ticks(l.end), "enabled": true}), vec![], punch), Some("Punch Region"))
        }
        WCmd::ArmAll(on) => {
            if on {
                let tracks: Vec<String> = s.project.tracks.iter().filter(|t| t.kind == TrackKind::Audio).filter_map(|t| etrack(t.id)).collect();
                if tracks.is_empty() {
                    s.status = "There is no audio track to arm".into();
                    return;
                }
                (plain("track.set_arm_many", json!({"tracks": tracks, "armed": true}), vec![]), None)
            } else {
                (plain("record.disarm_all", json!({}), vec![WKey::MidiCapture]), None)
            }
        }
        WCmd::MidiArm(t, on) => {
            let Some(et) = etrack(t) else { return };
            let engine_on = got(s, WKey::MidiCapture).and_then(|v| v["armed_tracks"].as_array()).is_some_and(|a| a.iter().any(|x| x["track"] == et.as_str()));
            let on = fresh_toggle(s, format!("midi-arm-{et}"), "track.set_midi_arm", engine_on, on);
            (plain("track.set_midi_arm", json!({"track": et, "armed": on}), vec![WKey::MidiCapture]), None)
        }
        WCmd::MidiCommit => (plain("record.midi_capture_commit", json!({}), vec![WKey::MidiCapture]), None),
        WCmd::RetroArm(on) => {
            let engine_on = got(s, WKey::Retro).is_some_and(|v| v["armed"] == true);
            let on = fresh_toggle(s, "retro-arm".into(), "record.retro_capture_arm", engine_on, on);
            (plain("record.retro_capture_arm", json!({"armed": on}), vec![WKey::Retro]), None)
        }
        WCmd::MidiRetroArm(on) => {
            let engine_on = got(s, WKey::MidiRetro).is_some_and(|v| v["armed"] == true);
            let on = fresh_toggle(s, "midi-retro-arm".into(), "midi.retro_capture_arm", engine_on, on);
            (plain("midi.retro_capture_arm", json!({"armed": on}), vec![WKey::MidiRetro]), None)
        }
        WCmd::RetroWrite => {
            let Some(dir) = out_dir(s) else {
                s.status = "No folder to write the take into (save the project first)".into();
                return;
            };
            let file = fresh(&dir, "retrospective take", "wav");
            s.w7.retro_file = Some(file.clone());
            (plain("record.retro_capture_to_take", json!({"file": file}), vec![WKey::Retro]), None)
        }
        WCmd::RetroPlace => {
            let (Some(file), Some(t)) = (s.w7.retro_file.clone(), sel_track.filter(|t| s.project.track(*t).is_some_and(|t| t.kind == TrackKind::Audio)).and_then(etrack)) else {
                s.status = "Write the retained audio first, then select the audio track it goes on".into();
                return;
            };
            let at = e_ticks(s.position());
            (edit("clip.import_file", json!({"path": file, "track": t, "position": at}), vec![Scope::Clips(t)], vec![]), Some("Place Retrospective Take"))
        }
        WCmd::SamplerStop => (plain("record.sampler_capture_stop", json!({}), vec![WKey::Sampler]), None),
        WCmd::Restore(offer) => (plain("record.recovery_restore", json!({"take": offer["take"]}), vec![]), None),
        WCmd::FreezeAll => {
            let tracks: Vec<String> = s.project.tracks.iter().filter(|t| matches!(t.kind, TrackKind::Audio | TrackKind::Instrument)).filter_map(|t| etrack(t.id)).collect();
            (edit("freeze.tracks", json!({"tracks": tracks}), vec![Scope::Tracks, Scope::Mixer], vec![WKey::Tracks]), Some("Freeze Tracks"))
        }
        WCmd::VideoRemove(id) => (edit("video.clip_remove", json!({"clip": id}), vec![], vec![WKey::Video]), Some("Remove Video Clip")),
        WCmd::VideoHere(id) => {
            let at = e_ticks(s.position());
            (edit("video.set_offset", json!({"clip": id, "offset": at}), vec![], vec![WKey::Video]), Some("Move Video Clip"))
        }
        WCmd::StemCancel(job) => (plain("stem.job_cancel", json!({"job_id": job}), vec![WKey::StemJobs]), None),
        WCmd::StemWrite(job) => {
            s.tools.values.insert(("stem.job_result", "job_id"), job.to_string());
            let out = s.tools.values.get(&("stem.job_result", "out")).cloned().unwrap_or_default();
            if out.trim().is_empty() {
                s.run(Command::Proj(crate::proj::ProjCmd::BrowseTool { tool: "stem.job_result", field: "out", folder: true, then: Some("stem.job_result") }));
            } else {
                s.run(Command::Tools(crate::tools_ui::TCmd::Run("stem.job_result")));
            }
            return;
        }
        WCmd::StemDownload => (plain("stem.model_download", json!({}), vec![WKey::Stem, WKey::StemModel]), None),
        WCmd::StemTracks(job) => (edit("stem.tracks_create", json!({"job_id": job}), vec![Scope::Tracks, Scope::Mixer], vec![WKey::StemJobs]), Some("Stems to Tracks")),
        _ => return,
    };
    s.w7_send(ask, label);
}

fn line(t: &Theme, k: &str, text: String) -> El {
    label(text, T_SMALL, t.text_dim).wrap().key(k.to_string())
}

fn small(t: &Theme, k: &str, title: &str, name: String, c: WCmd) -> El {
    on_cmd(button(t).key(k.to_string()).h(22.0).px(6.0).label(name).border(1.0, t.line).child(label(title, T_SMALL, t.text)), cmd(c))
}

fn punch_words(v: &Value) -> String {
    if v["punch_armed"] == true {
        format!("Punch: armed, {} to {}{}", bar_beat(v["punch_begin"].as_i64().unwrap_or(0) * 10), bar_beat(v["punch_end"].as_i64().unwrap_or(0) * 10), if v["punch_active"] == true { "; the play head is inside it" } else { "" })
    } else if v["punch_end"].as_i64().unwrap_or(0) > 0 {
        format!("Punch: set to {} - {}, not armed", bar_beat(v["punch_begin"].as_i64().unwrap_or(0) * 10), bar_beat(v["punch_end"].as_i64().unwrap_or(0) * 10))
    } else {
        "Punch: none (recording captures from the play head)".into()
    }
}

fn options(s: &App, t: &Theme, mut c: El) -> El {
    c = c.child(match got(s, WKey::RecOptions) {
        Some(v) => line(t, "rec-options", format!("Count-in {} bars, pre-roll {} bars, mode {}: {}", v["count_in_bars"], v["pre_roll_bars"], v["mode_label"].as_str().or(v["mode"].as_str()).unwrap_or("?"), v["mode_scope"].as_str().unwrap_or(""))),
        None => line(t, "rec-options", why(s, WKey::RecOptions)),
    });
    if let Some(v) = got(s, WKey::Metronome) {
        c = c.child(line(t, "rec-metronome", format!("Metronome: {} sound, level {}, accent {}, {}", v["sound"].as_str().unwrap_or("?"), v["level"], if v["accent"] == true { "on" } else { "off" }, if v["record_only"] == true { "only while recording" } else { "always when on" })));
    }
    c = c.child(match got(s, WKey::Punch) {
        Some(v) => line(t, "rec-punch", punch_words(v)),
        None => line(t, "rec-punch", why(s, WKey::Punch)),
    });
    c.child(row().gap(4.0).flex_wrap()
        .child(small(t, "rec-punch-in", "Punch in here", "Punch in at the play head (to the song's end)".into(), WCmd::PunchHere("in")))
        .child(small(t, "rec-punch-out", "Punch out here", "Punch out at the play head".into(), WCmd::PunchHere("out")))
        .child(small(t, "rec-punch-loop", "Punch = loop", "Make the loop region the punch region".into(), WCmd::PunchFromLoop))
        .child(small(t, "rec-punch-clear", "Clear punch", "Forget the punch region".into(), WCmd::PunchClear)))
        .child(row().gap(4.0).flex_wrap()
            .child(small(t, "rec-arm-all", "Arm all audio", "Arm every audio track for recording".into(), WCmd::ArmAll(true)))
            .child(small(t, "rec-disarm-all", "Disarm all", "Disarm every track (each take is closed and kept)".into(), WCmd::ArmAll(false))))
}

fn midi(s: &App, t: &Theme, mut c: El) -> El {
    c = c.child(label("MIDI recording: arm an instrument track, then Record captures what is played into it.", T_SMALL, t.text_faint).wrap());
    let st = got(s, WKey::MidiCapture);
    let armed: Vec<String> = st.and_then(|v| v["armed_tracks"].as_array()).map(|a| a.iter().filter_map(|x| x["track"].as_str().map(String::from)).collect()).unwrap_or_default();
    for tr in s.project.tracks.iter().filter(|t| t.kind == TrackKind::Instrument) {
        let Some(et) = etrack(tr.id) else { continue };
        let on = armed.contains(&et);
        c = c.child(row().gap(6.0).center_y().child(label(tr.name.clone(), T_SMALL, t.text).truncate().grow(1.0).min_w(0.0))
            .child(on_cmd(toggle(t, on, t.mute).key(format!("rec-midi-arm-{}", tr.id)).h(20.0).label(format!("MIDI arm {}: {}", tr.name, if on { "armed: Record captures the MIDI played into it" } else { "not armed" })).child(label("MIDI", T_SMALL, if on { t.on_accent } else { t.text_dim })), cmd(WCmd::MidiArm(tr.id, !on)))));
    }
    if let Some(v) = st {
        let pending = v["pending"] == true;
        c = c.child(line(t, "rec-midi-state", format!("{} armed; {}{}", armed.len(), if v["recording"] == true { "capturing now" } else { "not capturing" }, if pending { "; a capture is waiting to be committed" } else { "" })));
        if pending {
            c = c.child(small(t, "rec-midi-commit", "Commit MIDI take", "Leave the waiting MIDI capture in the arrangement".into(), WCmd::MidiCommit));
        }
    }
    c
}

fn retro(s: &App, t: &Theme, mut c: El) -> El {
    c = c.child(section(t, "Retrospective capture")).child(label("Keeps what was played without Record pressed.", T_SMALL, t.text_faint).wrap());
    if let Some(v) = got(s, WKey::Retro) {
        let on = v["armed"] == true;
        c = c.child(row().gap(6.0).center_y().child(on_cmd(toggle(t, on, t.accent).key("rec-retro-arm").h(20.0).label(format!("Retrospective audio capture: {}", if on { "armed" } else { "off" })).child(label("Audio", T_SMALL, if on { t.on_accent } else { t.text_dim })), cmd(WCmd::RetroArm(!on))))
            .child(label(format!("holds {:.1} of {:.1} s", v["window_seconds"].as_f64().unwrap_or(0.0), v["capacity_seconds"].as_f64().unwrap_or(0.0)), T_SMALL, t.text_dim).key("rec-retro-held")))
            .child(row().gap(4.0).flex_wrap()
                .child(small(t, "rec-retro-write", "Write take", "Write what the capture holds to a new WAV file".into(), WCmd::RetroWrite))
                .child(small(t, "rec-retro-place", "Put on track", "Put the written take on the selected audio track at the play head".into(), WCmd::RetroPlace)));
        if let Some(f) = &s.w7.retro_file {
            c = c.child(line(t, "rec-retro-file", format!("Last written: {f}")));
        }
    }
    if let Some(v) = got(s, WKey::MidiRetro) {
        let on = v["armed"] == true;
        c = c.child(row().gap(6.0).center_y().child(on_cmd(toggle(t, on, t.accent).key("rec-midi-retro-arm").h(20.0).label(format!("Retrospective MIDI capture: {}", if on { "armed" } else { "off" })).child(label("MIDI", T_SMALL, if on { t.on_accent } else { t.text_dim })), cmd(WCmd::MidiRetroArm(!on))))
            .child(label(format!("{} events, {:.1} s", v["events_buffered"], v["seconds_span"].as_f64().unwrap_or(0.0)), T_SMALL, t.text_dim).key("rec-midi-retro-held")));
    }
    c
}

fn input(s: &App, t: &Theme, mut c: El) -> El {
    if let Some(v) = got(s, WKey::MeterInput) {
        let (l, r) = (v["peak_left_db"].as_f64().unwrap_or(-120.0), v["peak_right_db"].as_f64().unwrap_or(-120.0));
        let words = |d: f64| if d <= -119.0 { "no signal".to_string() } else { format!("{d:.1} dBFS") };
        c = c.child(line(t, "rec-input-level", format!("Input peak: left {}, right {}{}", words(l), words(r), if v["clipped"] == true { ", CLIPPED" } else { "" })));
    }
    if let (Some(p), Some(tr)) = (got(s, WKey::Pdc), s.focus_track().and_then(|t| s.project.track(t))) {
        c = c.child(line(t, "rec-latency", format!("Delay compensation: {} frames to the master; {} manual offset is set with Track Delay below", p["total_latency_frames"].as_i64().unwrap_or(0), tr.name)));
    }
    if let Some(v) = got(s, WKey::Sampler) {
        let state = v["state"].as_str().unwrap_or("?");
        c = c.child(line(t, "rec-sampler", format!("Sampler capture: {state}{}", if state == "idle" { String::new() } else { format!(", {:.2} of {:.2} s for {}", v["seconds"].as_f64().unwrap_or(0.0), v["target_seconds"].as_f64().unwrap_or(0.0), v["track"].as_str().unwrap_or("")) })));
        if state == "recording" {
            c = c.child(small(t, "rec-sampler-stop", "Stop sampler take", "End the sampler take now".into(), WCmd::SamplerStop));
        }
    }
    if let Some(rv) = s.engine.recording() {
        for (i, o) in rv.offers.iter().enumerate() {
            c = c.child(small(t, &format!("rec-restore-{i}"), "Restore (keep in place)", format!("Mark {} restored: the file stays where it is and is no longer offered", o.take), WCmd::Restore(json!({"take": o.take}))));
        }
    }
    c
}

pub fn side_text(s: &App) -> String {
    let punch = got(s, WKey::Punch).map_or("punch: reading".to_string(), |v| punch_words(v).to_lowercase());
    let opts = got(s, WKey::RecOptions).map_or(String::new(), |v| format!("count-in {} · pre-roll {} · {} · ", v["count_in_bars"], v["pre_roll_bars"], v["mode"].as_str().unwrap_or("?")));
    format!("{opts}{punch}")
}

/// The Record Options panel: the options and captures in columns that scroll on their own.
pub fn view(s: &App, t: &Theme) -> El {
    let body = row().key("capture-panel").role("region").label("Record options").grow(1.0).min_h(0.0).w_full().gap(1.0).fill(t.line);
    if s.engine.tools().is_none() {
        return body.child(col().grow(1.0).h_full().padding(14.0).fill(t.panel).child(label(crate::tools::NO_TOOLS, T_BODY, t.text_dim).wrap()));
    }
    let colm = |k: &str, title: &str| col().key(k.to_string()).grow(1.0).min_w(0.0).h_full().min_h(0.0).padding(10.0).gap(6.0).fill(t.panel).scroll(rune::ScrollSpec { stick_bottom: false }).child(section(t, title));
    let a = options(s, t, colm("capture-options", "Record options"));
    let b = retro(s, t, midi(s, t, colm("capture-captures", "Captures")));
    let c = input(s, t, colm("capture-forms", "Input")).child(crate::tool_form::groups(s, t, RECORD_GROUPS));
    body.child(a).child(b).child(c)
}
