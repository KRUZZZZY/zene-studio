//! The Project panel's Render, Stems and Scripts views (wave 2, W5).
//!
//! - **Render**: named render presets (add with the engine's sample-rate window and choices, remove;
//!   applying one is the render question's, Q050-513), the export options that outlive one render
//!   (dither, resampling quality, the EBU R128 loudness report), stems (one file per unmuted track),
//!   the named sections as files, the background render queue (add, follow, cancel, clear) and a bounce
//!   of the engine's time range onto a new track.
//! - **Stems**: the offline separator's state and model, separation jobs of an audio file (start,
//!   follow, cancel), their four stems written to a folder or placed on four new tracks.
//! - **Scripts**: the Lua scripts the build ships, a script file or a line of Lua run with an optional
//!   instruction budget, and the memory budget.

use rune::{El, row};
use serde_json::{Value, json};

use crate::desk_ui::{btn, column, note};
use crate::proj::*;
use crate::proj_ui::{act, chips, field, outcome, path_field, read};
use crate::state::*;
use crate::theme::*;
use crate::ui::{label, section};

fn strings(v: &Value) -> Vec<String> {
    v.as_array().into_iter().flatten().filter_map(|x| x.as_str().map(String::from)).collect()
}

pub fn render_view(s: &App, t: &Theme) -> El {
    let cat = s.engine.surface().and_then(|v| v.catalog());
    let mut pre = column(t, "re-presets", "Render presets", Some(330.0));
    match read(s, "export.preset_list", &json!({})) {
        Ok(v) => {
            let list = v["presets"].as_array().cloned().unwrap_or_default();
            if list.is_empty() {
                pre = pre.child(note(t, "No presets saved yet."));
            }
            for p in &list {
                let n = p["name"].as_str().unwrap_or("").to_string();
                let words = format!("{n}: {} Hz, {}-bit, {}", p["sample_rate"], p["bit_depth"].as_str().unwrap_or("?"), p["stereo_mode"].as_str().unwrap_or("?"));
                pre = pre.child(row().key(format!("preset-{n}")).role("group").label(words.clone()).gap(4.0).center_y().w_full().child(label(words, T_SMALL, t.text).grow(1.0).truncate())
                    .child(btn(t, format!("preset-remove-{n}"), "Remove", format!("Remove the preset {n} (Undo puts it back)"), act("rp.remove", &n))));
            }
            let st = &v["settings"];
            pre = pre.child(note(t, format!("The next render: {} Hz, {}-bit, {}{}", st["sample_rate"], st["bit_depth"].as_str().unwrap_or("?"), st["stereo_mode"].as_str().unwrap_or("?"), v["applied_preset"].as_str().map_or(String::new(), |p| format!(" (preset {p})")))));
        }
        Err(e) => pre = pre.child(note(t, e)),
    }
    let (lo, hi) = range(cat, "export.preset_add", "sample_rate");
    pre = pre.child(section(t, "New preset")).child(row().gap(4.0).child(field(s, t, "rp.name", "Preset name", "name", 120.0)).child(field(s, t, "rp.rate", &format!("Sample rate ({} to {} Hz)", lo.unwrap_or(44100.0), hi.unwrap_or(192000.0)), "Hz", 90.0)))
        .child(chips(s, t, "rp.bit_depth", "Bit depth", &choices(cat, "export.preset_add", "bit_depth"), None, None))
        .child(chips(s, t, "rp.stereo_mode", "Stereo mode", &choices(cat, "export.preset_add", "stereo_mode"), None, None))
        .child(btn(t, "rp-add".into(), "Save preset", "Save the named render preset (one undo step)".into(), act("rp.add", ""))).child(outcome(s, t, "rp"));
    let mut opt = column(t, "re-options", "Export options", Some(300.0));
    match read(s, "export.get_settings", &json!({})) {
        Ok(v) => {
            opt = opt.child(chips(s, t, "re.dither", "Dither", &strings(&v["dither_mode_choices"]), v["dither_mode"].as_str(), Some("re.dither")))
                .child(chips(s, t, "re.src", "Resampling", &strings(&v["src_quality_choices"]), v["src_quality"].as_str(), Some("re.src")))
                .child(chips(s, t, "re.loudness", "Loudness report", &["off".to_string(), "on".to_string()], Some(if v["loudness_report"] == true { "on" } else { "off" }), Some("re.loudness")))
                .child(note(t, "Each change is an engine undo step; they apply to every later render and export."));
        }
        Err(e) => opt = opt.child(note(t, e)),
    }
    let mut jobs = column(t, "re-jobs", "Stems, sections, queue", None)
        .child(chips(s, t, "re.format", "Format", &choices(cat, "render.stems", "format"), Some(s.proj.choice("re.format").unwrap_or("wav")), Some("re.format")))
        .child(section(t, "Stems (one file per unmuted track)")).child(row().gap(4.0).child(path_field(s, t, "re.stems_dir", "Folder for the stems", 170.0)).child(field(s, t, "re.tail", "Tail in bars", "tail 1", 60.0)))
        .child(btn(t, "re-stems".into(), "Export stems", "Render every unmuted track to its own file".into(), act("re.stems", "")))
        .child(section(t, "Sections (one file per named section)")).child(path_field(s, t, "re.sections_dir", "Folder for the sections", 170.0))
        .child(btn(t, "re-sections".into(), "Export sections", "Render each named section to its own file".into(), act("re.sections", "")))
        .child(section(t, "Render queue (in the background)")).child(path_field(s, t, "re.queue_out", "File to render to", 170.0))
        .child(btn(t, "re-queue".into(), "Queue a render", "Queue a render of the session as it is now".into(), act("re.queue", "")));
    match read(s, "render.queue_list", &json!({})) {
        Ok(v) => {
            for j in v["jobs"].as_array().into_iter().flatten() {
                let id = j["job"].as_i64().unwrap_or(0).to_string();
                let st = j["state"].as_str().unwrap_or("?");
                let p = j["progress"].as_f64().unwrap_or(-1.0);
                let words = format!("Job {id}: {} to {} - {st}{}{}", j["kind"].as_str().unwrap_or(""), j["out"].as_str().unwrap_or(""), if p >= 0.0 { format!(", {:.0}%", p * 100.0) } else { String::new() }, j["error"].as_str().filter(|e| !e.is_empty()).map_or(String::new(), |e| format!(" ({e})")));
                let mut r = row().key(format!("job-{id}")).role("listitem").label(words.clone()).gap(4.0).center_y().w_full().child(label(words, T_SMALL, t.text).grow(1.0).truncate());
                if matches!(st, "queued" | "running") {
                    r = r.child(btn(t, format!("job-cancel-{id}"), "Cancel", format!("Cancel job {id}"), act("re.queue_cancel", &id)));
                }
                jobs = jobs.child(r);
            }
            if v["jobs"].as_array().is_some_and(|a| !a.is_empty()) {
                jobs = jobs.child(btn(t, "re-queue-clear".into(), "Clear finished", "Remove the finished jobs from the queue".into(), act("re.queue_clear", "")));
            }
        }
        Err(e) => jobs = jobs.child(note(t, e)),
    }
    let range_words = match read(s, "range.get", &json!({})) {
        Ok(r) if r["active"] == true => format!("The time range: ticks {} to {} over {} track(s)", r["start"], r["end"], r["tracks"].as_array().map_or(0, Vec::len)),
        Ok(_) => "No time range is set (the Range menu or the Range tool sets one)".into(),
        Err(e) => e,
    };
    jobs = jobs.child(section(t, "Bounce the time range to a new track")).child(note(t, range_words)).child(path_field(s, t, "re.bounce_out", "Bounce file (optional)", 170.0))
        .child(chips(s, t, "re.mute", "Mute the bounced tracks", &["yes".to_string(), "no".to_string()], Some(s.proj.choice("re.mute").unwrap_or("yes")), None))
        .child(btn(t, "re-bounce".into(), "Bounce range", "Render the range's tracks into one file on a new audio track (one undo step)".into(), act("re.bounce", ""))).child(outcome(s, t, "re"));
    row().grow(1.0).min_w(0.0).h_full().gap(1.0).child(pre).child(opt).child(jobs)
}

pub fn stems_view(s: &App, t: &Theme) -> El {
    let cat = s.engine.surface().and_then(|v| v.catalog());
    let mut st = column(t, "st-state", "Stem separation", Some(360.0));
    match read(s, "stem.get_state", &json!({})) {
        Ok(v) => {
            let ok = v["available"] == true;
            st = st.child(label(format!("{} ({})", if ok { "Ready to separate" } else { "Not available" }, v["backend"].as_str().unwrap_or("?")), T_SMALL, if ok { t.text } else { t.mute }));
            if let Some(e) = v["error"].as_str().filter(|e| !e.is_empty()) {
                st = st.child(note(t, e));
            }
            st = st.child(note(t, format!("Offline only: the model needs {} s of look-ahead.", v["lookahead_seconds"])));
        }
        Err(e) => st = st.child(note(t, e)),
    }
    if let Ok(m) = read(s, "stem.model_get_state", &json!({})) {
        st = st.child(note(t, format!("Model: {} ({}){}", m["spec"]["name"].as_str().unwrap_or("?"), if m["present"] == true { "present" } else { "missing" }, m["path"].as_str().map_or(String::new(), |p| format!(" at {p}"))))).child(if m["download_allowed"] == true {
            btn(t, "st-download".into(), "Download the model", "Fetch the pinned model file (checked against its SHA-256)".into(), act("st.download", ""))
        } else {
            note(t, format!("Download: {}", m["download_reason"].as_str().unwrap_or("not allowed")))
        });
    }
    st = st.child(section(t, "Separate an audio file")).child(path_field(s, t, "st.source", "Audio file to separate", 200.0))
        .child(chips(s, t, "st.quality", "Quality", &choices(cat, "stem.job_start", "quality"), None, None))
        .child(btn(t, "st-start".into(), "Separate", "Queue a four-stem separation (drums, bass, other, vocals)".into(), act("st.start", "")));
    let mut jobs = column(t, "st-jobs", "Separation jobs", None).child(path_field(s, t, "st.out", "Folder for written stems", 200.0));
    match read(s, "stem.job_status", &json!({})) {
        Ok(v) => {
            let list = v["jobs"].as_array().cloned().unwrap_or_default();
            if list.is_empty() {
                jobs = jobs.child(note(t, "No separation jobs in this session."));
            }
            for j in &list {
                let id = j["job_id"].as_i64().or(j["id"].as_i64()).unwrap_or(0).to_string();
                let state = j["state"].as_str().unwrap_or("?");
                let words = format!("Job {id}: {state}, {:.0}% - {}", j["progress"].as_f64().unwrap_or(0.0) * 100.0, j["source"].as_str().unwrap_or(""));
                let mut r = row().key(format!("stjob-{id}")).role("listitem").label(words.clone()).gap(4.0).center_y().w_full().child(label(words, T_SMALL, t.text).grow(1.0).truncate());
                if matches!(state, "queued" | "running") {
                    r = r.child(btn(t, format!("st-cancel-{id}"), "Cancel", format!("Cancel job {id}"), act("st.cancel", &id)));
                }
                if state == "completed" {
                    r = r.child(btn(t, format!("st-write-{id}"), "Write files", format!("Write job {id}'s four stems into the folder"), act("st.result", &id)))
                        .child(btn(t, format!("st-tracks-{id}"), "To tracks", format!("Put job {id}'s stems on four new tracks (one undo step)"), act("st.tracks", &id)));
                }
                jobs = jobs.child(r);
            }
        }
        Err(e) => jobs = jobs.child(note(t, e)),
    }
    row().grow(1.0).min_w(0.0).h_full().gap(1.0).child(st).child(jobs.child(outcome(s, t, "st")))
}

pub fn script_view(s: &App, t: &Theme) -> El {
    let mut list = column(t, "sc-list", "Scripts", Some(340.0));
    match read(s, "script.list", &json!({})) {
        Ok(v) => {
            for x in v["scripts"].as_array().into_iter().flatten() {
                let n = x["name"].as_str().unwrap_or("").to_string();
                list = list.child(row().key(format!("script-{n}")).gap(4.0).center_y().w_full().child(label(n.clone(), T_SMALL, t.text).grow(1.0).truncate())
                    .child(btn(t, format!("script-run-{n}"), "Run", format!("Run the shipped script {n}"), act("sc.run_named", &n))));
            }
        }
        Err(e) => list = list.child(note(t, e)),
    }
    let run = column(t, "sc-run", "Run Lua", None)
        .child(path_field(s, t, "sc.path", "Lua script file", 220.0)).child(btn(t, "sc-run-file".into(), "Run script", "Run the Lua file in the engine".into(), act("sc.run_file", "")))
        .child(field(s, t, "sc.source", "A line of Lua", "print('hello')", 280.0)).child(btn(t, "sc-run-source".into(), "Run line", "Run the typed line of Lua".into(), act("sc.run_source", "")))
        .child(row().gap(4.0).child(field(s, t, "sc.budget", "Instruction budget (empty: the engine's)", "budget", 140.0)).child(field(s, t, "sc.memory", "Memory budget in bytes", "bytes", 120.0))
            .child(btn(t, "sc-memory".into(), "Set memory budget", "Set the memory a script run may hold".into(), act("sc.memory", ""))))
        .child(note(t, "A script run is not an undo step in the engine: save first if it may change the project."))
        .child(outcome(s, t, "sc"));
    row().grow(1.0).min_w(0.0).h_full().gap(1.0).child(list).child(run)
}
