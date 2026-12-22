//! The Project panel's Media, Import / Export and Reference views (wave 2, W5).
//!
//! - **Media**: the files the saved project uses that are not on disk, each relinked to a file the
//!   user picks (the engine's dry run shows what changes first; the project is reopened from the
//!   relinked file); the media inventory with usage counts and the unused files of the managed media
//!   folder (removed only after a question naming them: it cannot be undone); collect media.
//! - **Import / Export**: a MIDI or Hydrogen file imported into the session, tracks from another
//!   project (listed first, ticked, copied), the session as MIDI, DAWproject (read first: what the file
//!   holds and what the format could not carry), AAF (read first: tracks, clips, missing media),
//!   MusicXML of the selected clip, the tempo map as a MIDI conductor track.
//! - **Reference**: another project opened beside this one, browsed, and its tracks, clips and devices
//!   copied in.

use rune::{El, row};
use serde_json::{Value, json};

use crate::desk_ui::{btn, column, note};
use crate::proj_ui::{act, check, outcome, path_field, read, summary};
use crate::state::*;
use crate::theme::*;
use crate::ui::{label, section};

pub fn media_wants(s: &App, file: Option<&str>, w: &mut Vec<(String, Value)>) {
    let Some(f) = file else { return };
    w.push(("project.missing_assets".into(), json!({"project": f})));
    w.push(("project.media_usage".into(), json!({"project": f})));
    if let Some(from) = s.proj.choice("media.preview") {
        let to = s.proj.text(&format!("media.to:{from}"));
        if let Ok(to) = crate::project_file::typed_path(to) {
            w.push(("project.relink".into(), json!({"project": f, "from": from, "to": to, "dry_run": true})));
        }
    }
    let clean = s.proj.set("media.clean");
    if !clean.is_empty() {
        w.push(("project.media_cleanup".into(), json!({"project": f, "paths": clean, "dry_run": true})));
    }
}

pub fn exchange_wants(s: &App, w: &mut Vec<(String, Value)>) {
    w.push(("interchange.aaf_convention".into(), json!({})));
    let typed = |k: &str| crate::project_file::typed_path(s.proj.text(k)).ok();
    if let Some(p) = typed("ex.tracks_from") {
        w.push(("project.import_tracks".into(), json!({"path": p, "list": true})));
    }
    if let Some(p) = typed("ex.daw_in") {
        w.push(("dawproject.read".into(), json!({"path": p})));
    }
    if let Some(p) = typed("ex.aaf_in") {
        w.push(("interchange.aaf_read".into(), json!({"path": p})));
    }
    if let Some(p) = typed("ex.tempo_in") {
        w.push(("interchange.smf_read".into(), json!({"path": p})));
    }
}

pub fn media_view(s: &App, t: &Theme) -> El {
    let Some(f) = s.engine.file_info().and_then(|i| i.file) else {
        return row().grow(1.0).h_full().child(column(t, "media-missing", "Media", None).child(note(t, "The media verbs read the project's saved file: save the project first.")));
    };
    let fs = f.display().to_string();
    let mut miss = column(t, "media-missing", "Missing files", None);
    match read(s, "project.missing_assets", &json!({"project": fs})) {
        Ok(v) => {
            let list = v["missing"].as_array().cloned().unwrap_or_default();
            miss = miss.child(label(format!("{} reference(s), {} missing", v["reference_count"].as_i64().unwrap_or(0), list.len()), T_SMALL, t.text_dim));
            for m in &list {
                let raw = m["raw"].as_str().or(m["path"].as_str()).unwrap_or("").to_string();
                let words = format!("{raw} ({}, used {}x)", m["tag"].as_str().unwrap_or(""), m["usage_count"].as_i64().unwrap_or(1));
                miss = miss.child(label(words, T_SMALL, t.text).wrap()).child(row().gap(4.0).center_y()
                    .child(path_field(s, t, &format!("media.to:{raw}"), &format!("New place of {raw}"), 200.0))
                    .child(btn(t, format!("media-preview-{raw}"), "Preview", format!("Show what relinking {raw} changes (writes nothing)"), act("media.preview", &raw)))
                    .child(btn(t, format!("media-relink-{raw}"), "Relink", format!("Point {raw} at the chosen file, then reopen the project"), act("media.relink", &raw))));
                if s.proj.choice("media.preview") == Some(raw.as_str()) {
                    let to = crate::project_file::typed_path(s.proj.text(&format!("media.to:{raw}"))).map(|p| p.display().to_string()).unwrap_or_default();
                    let words = match read(s, "project.relink", &json!({"project": fs, "from": raw, "to": to, "dry_run": true})) {
                        Ok(r) => format!("Would point {} reference(s) at {}", r["replaced"].as_i64().unwrap_or(0), r["stored_value"].as_str().unwrap_or("")),
                        Err(e) => e,
                    };
                    miss = miss.child(label(words.clone(), T_SMALL, t.text_dim).wrap().key("media-preview").role("status").label(words));
                }
            }
            if list.is_empty() {
                miss = miss.child(note(t, "Every file the project uses is on disk."));
            }
        }
        Err(e) => miss = miss.child(note(t, e)),
    }
    miss = miss.child(note(t, "Relink and Collect rewrite the saved file; the project is then reopened from it (they need no unsaved changes).")).child(outcome(s, t, "media"));
    let mut use_ = column(t, "media-usage", "Media in use", None);
    match read(s, "project.media_usage", &json!({"project": fs})) {
        Ok(v) => {
            use_ = use_.child(label(format!("{} file(s), {} outside the project folder, {} unused in {}", v["file_count"].as_i64().unwrap_or(0), v["external_count"].as_i64().unwrap_or(0), v["unused_count"].as_i64().unwrap_or(0), v["media_dir"].as_str().unwrap_or("media")), T_SMALL, t.text_dim).wrap());
            for x in v["files"].as_array().into_iter().flatten() {
                let path = x["path"].as_str().unwrap_or("").to_string();
                let words = format!("{} - {}, used {}x", x["name"].as_str().unwrap_or("?"), x["state"].as_str().unwrap_or(""), x["usage_count"].as_i64().unwrap_or(0));
                use_ = if x["cleanup_candidate"] == true { use_.child(check(s, t, "media.clean", &path, &format!("{words} (tick to remove)"), "media.check")) } else { use_.child(label(words, T_SMALL, t.text).truncate()) };
            }
        }
        Err(e) => use_ = use_.child(note(t, e)),
    }
    let clean = s.proj.set("media.clean");
    if !clean.is_empty() {
        let words = match read(s, "project.media_cleanup", &json!({"project": fs, "paths": clean, "dry_run": true})) {
            Ok(r) => format!("Would remove {} file(s); refused {}", r["removed"].as_array().map_or(0, Vec::len), r["refused"].as_array().map_or(0, Vec::len)),
            Err(e) => e,
        };
        use_ = use_.child(label(words, T_SMALL, t.text_dim).wrap().key("media-clean-preview"));
    }
    use_ = use_.child(row().gap(4.0).child(btn(t, "media-cleanup".into(), "Remove ticked...", "Remove the ticked unused files (asks first; cannot be undone)".into(), act("media.cleanup", "")))
        .child(btn(t, "media-collect".into(), "Collect media", "Copy every file from outside the project folder into its media folder and point the project at the copies".into(), act("media.collect", ""))));
    row().grow(1.0).min_w(0.0).h_full().gap(1.0).child(miss).child(use_)
}

fn preview(s: &App, t: &Theme, cmd: &str, field_key: &str, f: fn(&Value) -> String) -> El {
    let Ok(p) = crate::project_file::typed_path(s.proj.text(field_key)) else { return note(t, "") };
    let words = match read(s, cmd, &json!({"path": p})) {
        Ok(v) => f(v),
        Err(e) => e,
    };
    label(words.clone(), T_SMALL, t.text_dim).wrap().key(format!("ex-preview-{field_key}")).role("status").label(words)
}

pub fn exchange_view(s: &App, t: &Theme) -> El {
    let mut imp = column(t, "ex-col-import", "Import", None)
        .child(section(t, "MIDI or Hydrogen file (adds tracks)")).child(path_field(s, t, "ex.import", "File to import", 200.0)).child(btn(t, "ex-import".into(), "Import...", "Import the file's tracks into the session (asks first: the engine cannot undo an import)".into(), act("ex.import", "")))
        .child(section(t, "Tracks from another project")).child(path_field(s, t, "ex.tracks_from", "Project to take tracks from", 200.0));
    if let Ok(p) = crate::project_file::typed_path(s.proj.text("ex.tracks_from")) {
        match read(s, "project.import_tracks", &json!({"path": p, "list": true})) {
            Ok(v) => {
                for x in v["tracks"].as_array().into_iter().flatten() {
                    let i = x["index"].as_i64().unwrap_or(0).to_string();
                    imp = imp.child(check(s, t, "ex.tracks", &i, &format!("{} {}", i, x["name"].as_str().unwrap_or("?")), "ex.tracks_check"));
                }
            }
            Err(e) => imp = imp.child(note(t, e)),
        }
    }
    imp = imp.child(btn(t, "ex-tracks-copy".into(), "Import ticked tracks", "Copy the ticked tracks (device, effects, clips, automation) into this project: one undo step".into(), act("ex.tracks_copy", "")))
        .child(section(t, "DAWproject")).child(path_field(s, t, "ex.daw_in", "DAWproject file to import", 200.0)).child(preview(s, t, "dawproject.read", "ex.daw_in", daw_words))
        .child(btn(t, "ex-daw-import".into(), "Import DAWproject", "Replace the tracks, tempo and mixer with the file's: one undo step".into(), act("ex.daw_import", "")));
    let aaf = read(s, "interchange.aaf_convention", &json!({})).ok().cloned();
    imp = imp.child(section(t, "AAF session"));
    if aaf.as_ref().is_some_and(|a| a["available"] == false) {
        imp = imp.child(note(t, "This engine build was configured without LibAAF: AAF cannot be imported."));
    } else {
        imp = imp.child(path_field(s, t, "ex.aaf_in", "AAF file to import", 200.0)).child(preview(s, t, "interchange.aaf_read", "ex.aaf_in", aaf_words))
            .child(path_field(s, t, "ex.aaf_media", "Folder for extracted media (optional)", 200.0))
            .child(btn(t, "ex-aaf-import".into(), "Import AAF", "Import the AAF's audio tracks, clips and markers".into(), act("ex.aaf_import", "")));
    }
    imp = imp.child(section(t, "Tempo map from a MIDI file")).child(path_field(s, t, "ex.tempo_in", "MIDI file with a tempo map", 200.0)).child(preview(s, t, "interchange.smf_read", "ex.tempo_in", smf_words))
        .child(btn(t, "ex-tempo-import".into(), "Import tempo map", "Replace the tempo map with the file's tempo and time-signature events: one undo step".into(), act("ex.tempo_import", "")));
    let exp = column(t, "ex-col-export", "Export", Some(340.0))
        .child(section(t, "MIDI file (notes)")).child(path_field(s, t, "ex.midi", "MIDI file to write", 200.0)).child(btn(t, "ex-midi".into(), "Export MIDI", "Write the session's notes as a Standard MIDI File".into(), act("ex.midi", "")))
        .child(section(t, "DAWproject")).child(path_field(s, t, "ex.daw_out", "DAWproject file to write", 200.0)).child(btn(t, "ex-daw-export".into(), "Export DAWproject", "Write the session as a .dawproject container (the reply says what the format could not carry)".into(), act("ex.daw_export", "")))
        .child(section(t, "MusicXML (the selected MIDI clip)")).child(path_field(s, t, "ex.xml", "MusicXML file to write", 200.0)).child(btn(t, "ex-xml".into(), "Export MusicXML", "Write the selected MIDI clip as a MusicXML score".into(), act("ex.xml", "")))
        .child(section(t, "Tempo map as MIDI")).child(path_field(s, t, "ex.tempo_out", "MIDI file for the tempo map", 200.0)).child(btn(t, "ex-tempo-export".into(), "Export tempo map", "Write the tempo map as a MIDI conductor track".into(), act("ex.tempo_export", "")))
        .child(outcome(s, t, "ex"));
    row().grow(1.0).min_w(0.0).h_full().gap(1.0).child(imp).child(exp)
}

fn daw_words(v: &Value) -> String {
    format!("DAWproject {} by {} {}: {} track(s), {} clip(s), {} mixer channel(s); {}", v["format_version"].as_str().unwrap_or("?"), v["application_name"].as_str().unwrap_or("?"), v["application_version"].as_str().unwrap_or(""),
        v["model"]["tracks"].as_array().map_or(v["track_count"].as_i64().unwrap_or(0) as usize, Vec::len), v["clip_count"].as_i64().unwrap_or(0), v["mixer_channel_count"].as_i64().unwrap_or(0), summary(&json!({"loss": v["loss"]})))
}

fn aaf_words(v: &Value) -> String {
    let missing = v["missing_media"].as_array().map_or(0, Vec::len);
    format!("AAF {} from {}: {} audio track(s), {} clip(s), {} marker(s), {} embedded and {missing} missing media file(s); {}", v["composition_name"].as_str().unwrap_or("?"), v["product_name"].as_str().unwrap_or("?"),
        v["track_count"].as_i64().unwrap_or(0), v["clip_count"].as_i64().unwrap_or(0), v["marker_count"].as_i64().unwrap_or(0), v["embedded_media"].as_i64().unwrap_or(0), summary(&json!({"loss": v["loss"]})))
}

fn smf_words(v: &Value) -> String {
    let ev: Vec<String> = v["events"].as_array().into_iter().flatten().take(6).map(|e| format!("tick {}: {} bpm {}/{}", e["tick"], e["bpm"], e["numerator"], e["denominator"])).collect();
    let why = v["importability_error"].as_str().filter(|e| !e.is_empty()).map_or(String::new(), |e| format!(" Not importable: {e}"));
    format!("{} tempo/metre event(s){}: {}.{why}", v["event_count"].as_i64().unwrap_or(0), if v["rounded_events"].as_i64().unwrap_or(0) > 0 { format!(", {} rounded onto the grid", v["rounded_events"]) } else { String::new() }, ev.join("; "))
}

pub fn reference_view(s: &App, t: &Theme) -> El {
    let mut c = column(t, "ref-panel", "Reference project", None).child(row().gap(4.0).center_y().child(path_field(s, t, "ref.path", "Project to open as the reference", 240.0))
        .child(btn(t, "ref-open".into(), "Open", "Open it beside this project (read only, never played or saved)".into(), act("ref.open", ""))));
    match read(s, "reference.get_state", &json!({})) {
        Ok(v) if v["open"] == true => {
            let target = s.focus_track().and_then(|id| s.project.track(id)).map_or("no track selected".to_string(), |tr| tr.name.clone());
            c = c.child(row().gap(6.0).center_y().child(label(format!("{}{}", v["path"].as_str().unwrap_or(""), if v["stale"] == true { " (the file changed since it was read)" } else { "" }), T_SMALL, t.text).grow(1.0).truncate())
                .child(btn(t, "ref-close".into(), "Close", "Close the reference project".into(), act("ref.close", ""))))
                .child(note(t, format!("Clips and devices are copied onto the selected track: {target}.")));
            for tr in v["tracks"].as_array().into_iter().flatten() {
                let i = tr["index"].as_i64().unwrap_or(0).to_string();
                let n = tr["name"].as_str().unwrap_or("?");
                let words = format!("{n} ({}, {} clip(s), {} device(s))", tr["type"].as_str().unwrap_or(""), tr["clips"].as_array().map_or(0, Vec::len), tr["devices"].as_array().map_or(0, Vec::len));
                c = c.child(row().key(format!("ref-track-{i}")).role("group").label(words.clone()).gap(4.0).center_y().w_full().child(label(words, T_SMALL, t.text).grow(1.0).truncate())
                    .child(btn(t, format!("ref-copy-{i}"), "Copy track", format!("Copy {n} into this project"), act("ref.copy_track", &i)))
                    .child(btn(t, format!("ref-clips-{i}"), "Copy clips", format!("Copy {n}'s clips onto the selected track"), act("ref.copy_clips", &i)))
                    .child(btn(t, format!("ref-devices-{i}"), "Copy devices", format!("Copy {n}'s devices onto the selected track"), act("ref.copy_devices", &i))));
            }
        }
        Ok(_) => c = c.child(note(t, "No reference project is open.")),
        Err(e) => c = c.child(note(t, e)),
    }
    row().grow(1.0).min_w(0.0).h_full().child(c.child(outcome(s, t, "ref")))
}
