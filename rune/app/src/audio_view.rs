//! The Audio panel (W7): what the Qt app's audio-clip menu, track menu, bus menu, Stems and Video
//! offer, on the engine. The selected clip's and track's state first (frozen or not, the clip's
//! file), then the forms (`w7.rs` `AUDIO_GROUPS`): clip processing (time scale, varispeed, remove
//! silence, audio to MIDI, slice to an instrument, print through a chain), freeze and bounce,
//! tempo and key detection, stem separation (the model's state in the engine's words, jobs with
//! Cancel and Stems to Tracks; a model is never downloaded by a test) and the video track (clips
//! with Move here and Remove; headless there is no video playback to prove, and nothing claims it).

use rune::{El, col, row};

use crate::command::Command;
use crate::state::*;
use crate::theme::*;
use crate::ui::{button, label, on_cmd, section};
use crate::w7::{AUDIO_GROUPS, WKey, etrack};
use crate::w7_ui::{WCmd, got, why};

fn cmd(c: WCmd) -> Command {
    Command::W7(c)
}

fn small(t: &Theme, k: String, title: &str, name: String, c: WCmd) -> El {
    on_cmd(button(t).key(k).h(22.0).px(6.0).label(name).border(1.0, t.line).child(label(title, T_SMALL, t.text)), cmd(c))
}

pub fn side_text(s: &App) -> String {
    let frozen = got(s, WKey::Tracks).and_then(|v| v["tracks"].as_array()).map_or(0, |a| a.iter().filter(|x| x["frozen"] == true).count());
    let videos = got(s, WKey::Video).map_or(0, |v| v["clip_count"].as_i64().unwrap_or(0));
    let stems = match got(s, WKey::Stem) {
        Some(v) if v["available"] == true => "stem separation ready".to_string(),
        Some(_) => "stem separation not ready".to_string(),
        None => "stems: reading".to_string(),
    };
    format!("{frozen} frozen tracks · {videos} video clips · {stems}")
}

fn track_state(s: &App, t: &Theme) -> El {
    let Some(tr) = s.focus_track().and_then(|id| s.project.track(id)) else {
        return label("Select a track for freeze and bounce, or an audio clip for the clip tools.", T_SMALL, t.text_faint).wrap();
    };
    let et = etrack(tr.id).unwrap_or_default();
    let row_v = got(s, WKey::Tracks).and_then(|v| v["tracks"].as_array()).and_then(|a| a.iter().find(|x| x["id"] == et.as_str()).cloned());
    let words = match row_v {
        Some(r) if r["frozen"] == true => format!("{}: FROZEN (plays {} from {} to {} ticks; {} clips muted by it)", tr.name, r["frozen_audio"].as_str().unwrap_or("its render"), r["frozen_start_ticks"], r["frozen_end_ticks"], r["frozen_muted_clips"]),
        Some(_) => format!("{}: not frozen", tr.name),
        None => format!("{}: {}", tr.name, why(s, WKey::Tracks)),
    };
    label(words, T_SMALL, t.text_dim).wrap().key("audio-track-state")
}

fn clip_state(s: &App, t: &Theme) -> Option<El> {
    let c = s.sel_audio_clip()?;
    let v = got(s, WKey::ClipState(c))?;
    let path = v["path"].as_str().filter(|p| !p.is_empty()).unwrap_or("no file: the audio is held in the project");
    Some(label(format!("Clip {c}: {} frames at {} Hz, {}", v["frames"], v["sample_rate"], path), T_SMALL, t.text_dim).wrap().key("audio-clip-state"))
}

fn stems(s: &App, t: &Theme, mut c: El) -> El {
    c = c.child(section(t, "Stem separation"));
    match got(s, WKey::Stem) {
        Some(v) if v["available"] == true => c = c.child(label(format!("Ready: {} backend, {} model ({} bytes)", v["backend"].as_str().unwrap_or("?"), v["model_path"].as_str().unwrap_or(""), v["model_bytes"]), T_SMALL, t.text_dim).wrap().key("stem-state")),
        Some(v) => {
            c = c.child(label(format!("Not ready: {}", v["error"].as_str().unwrap_or("the engine gives no reason")), T_SMALL, t.mute).wrap().key("stem-state"));
            if let Some(m) = got(s, WKey::StemModel) {
                let spec = &m["spec"];
                let mb = spec["size_bytes"].as_f64().unwrap_or(0.0) / 1e6;
                c = c.child(label(format!("The model {} ({mb:.0} MB, {} licence, {}) is not in {}. {}", spec["name"].as_str().unwrap_or("?"), spec["license"].as_str().unwrap_or("?"), spec["model_card_url"].as_str().unwrap_or(""), m["dir"].as_str().unwrap_or("?"), m["download_reason"].as_str().filter(|r| !r.is_empty()).unwrap_or("")), T_SMALL, t.text_faint).wrap().key("stem-model"));
                // As the Qt app's question: the download is offered only when the engine allows it.
                if m["download_allowed"] == true {
                    c = c.child(small(t, "stem-download".into(), &format!("Download the model ({mb:.0} MB)"), format!("Download the stem separation model ({mb:.0} MB, {} licence) into {}", spec["license"].as_str().unwrap_or("?"), m["dir"].as_str().unwrap_or("?")), WCmd::StemDownload));
                }
            }
        }
        None => c = c.child(label(why(s, WKey::Stem), T_SMALL, t.text_faint)),
    }
    // Integration (W5's Project > Stems merged here): the system file dialog for the file to separate
    // (empty: the selected clip's) and for the folder written stems go to, and Write files per job.
    let browse = |key: &str, text: &str, name: &str, field: &'static str, tool: &'static str, folder: bool| {
        crate::ui::on_cmd(crate::ui::button(t).key(key.to_string()).h(22.0).label(name.to_string()).help(name.to_string()).child(label(text, T_SMALL, t.text)),
            Command::Proj(crate::proj::ProjCmd::BrowseTool { tool, field, folder, then: None }))
    };
    c = c.child(row().gap(6.0).flex_wrap()
        .child(browse("stem-browse-source", "Audio file...", "Choose the audio file to separate with the system file dialog (Split to Stems' Audio file; empty: the selected clip's)", "source", "stem.job_start", false))
        .child(browse("stem-browse-out", "Folder for written stems...", "Choose the folder Write Stems writes the four files into", "out", "stem.job_result", true)));
    for j in got(s, WKey::StemJobs).and_then(|v| v["jobs"].as_array()).into_iter().flatten() {
        let id = j["job_id"].as_i64().or(j["id"].as_i64()).unwrap_or(0);
        let state = j["state"].as_str().unwrap_or("?");
        let mut r = row().gap(6.0).center_y().key(format!("stem-job-{id}"))
            .child(label(format!("Job {id}: {state}, {:.0}%{}", j["progress"].as_f64().unwrap_or(0.0) * 100.0, j["error"].as_str().map_or(String::new(), |e| format!(" ({e})"))), T_SMALL, t.text).grow(1.0).min_w(0.0).truncate());
        if matches!(state, "queued" | "running") {
            r = r.child(small(t, format!("stem-cancel-{id}"), "Cancel", format!("Cancel stem job {id}"), WCmd::StemCancel(id)));
        }
        if state == "completed" {
            r = r.child(small(t, format!("stem-tracks-{id}"), "To tracks", format!("Put job {id}'s four stems on new audio tracks"), WCmd::StemTracks(id)))
                .child(small(t, format!("stem-write-{id}"), "Write files", format!("Write job {id}'s four stems as WAV files into the folder chosen above (asks for one when none is chosen)"), WCmd::StemWrite(id)));
        }
        c = c.child(r);
    }
    c
}

fn video(s: &App, t: &Theme, mut c: El) -> El {
    c = c.child(section(t, "Video"));
    let Some(v) = got(s, WKey::Video) else { return c.child(label(why(s, WKey::Video), T_SMALL, t.text_faint)) };
    if v["clip_count"].as_i64().unwrap_or(0) == 0 {
        c = c.child(label("No video is attached to the project. Add a clip below (the engine reads it with FFmpeg). Headless, no video playback is shown or proven.", T_SMALL, t.text_faint).wrap().key("video-none"));
    }
    for cl in v["clips"].as_array().into_iter().flatten() {
        let id = cl["id"].as_str().map(String::from).unwrap_or_else(|| cl["id"].to_string());
        let name = std::path::Path::new(cl["path"].as_str().unwrap_or("")).file_name().map_or("video".into(), |f| f.to_string_lossy().into_owned());
        let words = format!("{name}: from {} ({:.2} s), {:.2} s at {} fps{}", crate::model::bar_beat(cl["offset"].as_i64().unwrap_or(0) * 10), cl["offset_seconds"].as_f64().unwrap_or(0.0), cl["duration"].as_f64().unwrap_or(0.0), cl["fps"], if cl["exists"] == false { ", FILE MISSING" } else { "" });
        c = c.child(row().gap(6.0).center_y().key(format!("video-clip-{id}")).child(label(words, T_SMALL, t.text).grow(1.0).min_w(0.0).truncate())
            .child(small(t, format!("video-here-{id}"), "Move here", format!("Start video clip {name} at the play head"), WCmd::VideoHere(id.clone())))
            .child(small(t, format!("video-remove-{id}"), "Remove", format!("Take video clip {name} off the project (the file stays)"), WCmd::VideoRemove(id.clone()))));
    }
    c
}

fn detect(s: &App, t: &Theme, c: El) -> El {
    let Some(v) = got(s, WKey::Detect) else { return c };
    let key = &v["key"];
    let words = if key["present"] == true { format!("Detected key in the project: {} {}", key["tonic"].as_str().or(key["root"].as_str()).unwrap_or("?"), key["scale"].as_str().unwrap_or("")) } else { "No detected key in the project".into() };
    c.child(label(words, T_SMALL, t.text_dim).key("detect-state"))
}

pub fn view(s: &App, t: &Theme) -> El {
    let mut body = col().key("audio-panel").role("region").label("Audio tools").grow(1.0).min_h(0.0).w_full().padding(8.0).gap(4.0).scroll(rune::ScrollSpec { stick_bottom: false });
    if s.engine.tools().is_none() {
        return body.child(label(crate::tools::NO_TOOLS, T_LABEL, t.text_dim).wrap());
    }
    body = body.child(row().gap(6.0).center_y().flex_wrap().child(track_state(s, t))
        .child(small(t, "audio-freeze-all".into(), "Freeze all tracks", "Freeze every audio and instrument track as one background task".into(), WCmd::FreezeAll))
        .child(small(t, "audio-open-sample".into(), "Open in sample editor", "Open the selected audio clip in the sample editor".into(), WCmd::OpenSample)));
    if let Some(e) = clip_state(s, t) {
        body = body.child(e);
    }
    body = detect(s, t, body);
    body = stems(s, t, body);
    body = video(s, t, body);
    body.child(crate::tool_form::groups(s, t, AUDIO_GROUPS))
}
