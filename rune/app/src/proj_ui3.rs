//! The Project panel's Render and Scripts views (wave 2, W5).
//!
//! - **Render**: named render presets (add with the engine's sample-rate window and choices, remove;
//!   applying one is the render question's, Q050-513), the export options that outlive one render
//!   (dither, resampling quality, the EBU R128 loudness report), stems (one file per unmuted track),
//!   the named sections as files, the background render queue (add, follow, cancel, clear) and a bounce
//!   of the engine's time range onto a new track.
//!   Stem separation is one line here: it opens the Audio tools' Stems section (W7, `audio_view.rs`).
//! - **Scripts**: the Lua scripts the build ships, a script file or a line of Lua run with an optional
//!   instruction budget, and the memory budget.

use rune::{El, row};
use serde_json::{Value, json};

use crate::desk_ui::{btn, column, note};
use crate::export_more::encoder_words;
use crate::proj::*;
use crate::proj_ui::{act, chips, field, outcome, path_field, read};
use crate::state::*;
use crate::theme::*;
use crate::ui::{label, section};

fn strings(v: &Value) -> Vec<String> {
    v.as_array().into_iter().flatten().filter_map(|x| x.as_str().map(String::from)).collect()
}

/// The choice that leaves an encoder setting to the preset or the engine.
const AS_SET: &str = "as set";

fn as_set<'a>(all: impl Iterator<Item = &'a i64>) -> Vec<String> {
    std::iter::once(AS_SET.to_string()).chain(all.map(i64::to_string)).collect()
}

pub fn render_view(s: &App, t: &Theme) -> El {
    let cat = s.engine.surface().and_then(|v| v.catalog());
    // W19: what the encoders take, as the engine publishes it (an older one publishes nothing: no such rows).
    let encoders = read(s, "export.get_settings", &json!({})).ok().and_then(crate::export::Encoders::parse);
    let format = s.proj.choice("re.format").unwrap_or("wav").to_string();
    let encoder = encoders.as_ref().and_then(|e| match format.as_str() {
        "flac" => Some(chips(s, t, "re.level", &format!("FLAC level (set: {})", e.level), &as_set((0..=e.level_max).collect::<Vec<_>>().iter()), Some(s.proj.choice("re.level").unwrap_or(AS_SET)), Some("re.level"))),
        f if crate::export_more::has_bit_rate(f) => Some(chips(s, t, "re.bit_rate", &format!("Bit rate in kbit/s (set: {})", e.bit_rate), &as_set(e.bit_rates.iter()), Some(s.proj.choice("re.bit_rate").unwrap_or(AS_SET)), Some("re.bit_rate"))),
        _ => None,
    });
    let mut pre = column(t, "re-presets", "Render presets", Some(330.0));
    match read(s, "export.preset_list", &json!({})) {
        Ok(v) => {
            let list = v["presets"].as_array().cloned().unwrap_or_default();
            if list.is_empty() {
                pre = pre.child(note(t, "No presets saved yet."));
            }
            for p in &list {
                let n = p["name"].as_str().unwrap_or("").to_string();
                let words = format!("{n}: {} Hz, {}-bit, {}", p["sample_rate"], p["bit_depth"].as_str().unwrap_or("?"), p["stereo_mode"].as_str().unwrap_or("?")) + &encoder_words(p["bit_rate"].as_i64(), p["compression_level"].as_i64());
                pre = pre.child(row().key(format!("preset-{n}")).role("group").label(words.clone()).gap(4.0).center_y().w_full().child(label(words, T_SMALL, t.text).grow(1.0).truncate())
                    .child(btn(t, format!("preset-remove-{n}"), "Remove", format!("Remove the preset {n} (Undo puts it back)"), act("rp.remove", &n))));
            }
            let st = &v["settings"];
            pre = pre.child(note(t, format!("The next render: {} Hz, {}-bit, {}{}{}", st["sample_rate"], st["bit_depth"].as_str().unwrap_or("?"), st["stereo_mode"].as_str().unwrap_or("?"), encoder_words(st["bit_rate"].as_i64(), st["compression_level"].as_i64()), v["applied_preset"].as_str().map_or(String::new(), |p| format!(" (preset {p})")))));
        }
        Err(e) => pre = pre.child(note(t, e)),
    }
    let (lo, hi) = range(cat, "export.preset_add", "sample_rate");
    pre = pre.child(section(t, "New preset")).child(row().gap(4.0).child(field(s, t, "rp.name", "Preset name", "name", 120.0)).child(field(s, t, "rp.rate", &format!("Sample rate ({} to {} Hz)", lo.unwrap_or(44100.0), hi.unwrap_or(192000.0)), "Hz", 90.0)))
        .child(chips(s, t, "rp.bit_depth", "Bit depth", &choices(cat, "export.preset_add", "bit_depth"), None, None))
        .child(chips(s, t, "rp.stereo_mode", "Stereo mode", &choices(cat, "export.preset_add", "stereo_mode"), None, None))
        .children(encoders.as_ref().map(|e| chips(s, t, "rp.bit_rate", "Bit rate of MP3 and Ogg", &as_set(e.bit_rates.iter()), Some(s.proj.choice("rp.bit_rate").unwrap_or(AS_SET)), None)))
        .children(encoders.as_ref().map(|e| chips(s, t, "rp.level", "FLAC compression level", &as_set((0..=e.level_max).collect::<Vec<_>>().iter()), Some(s.proj.choice("rp.level").unwrap_or(AS_SET)), None)))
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
        .children(encoder)
        .child(section(t, "Stems (one file per unmuted track)")).child(row().gap(4.0).child(path_field(s, t, "re.stems_dir", "Folder for the stems", 170.0)).child(field(s, t, "re.tail", "Tail in bars", "tail 1", 60.0)))
        .child(btn(t, "re-stems".into(), "Export stems", "Render every unmuted track to its own file".into(), act("re.stems", "")))
        .child(section(t, "Sections (one file per named section)")).child(path_field(s, t, "re.sections_dir", "Folder for the sections", 170.0))
        .children((encoders.is_some() && format != "wav").then(|| note(t, "The sections take their bit rate or level from the settings: the engine's command has no argument for them.")))
        .child(btn(t, "re-sections".into(), "Export sections", "Render each named section to its own file".into(), act("re.sections", "")))
        .child(section(t, "Render queue (in the background)")).child(path_field(s, t, "re.queue_out", "File to render to", 170.0))
        .child(btn(t, "re-queue".into(), "Queue a render", "Queue a render of the session as it is now".into(), act("re.queue", "")));
    match read(s, "render.queue_list", &json!({})) {
        Ok(v) => {
            for j in v["jobs"].as_array().into_iter().flatten() {
                let id = j["job"].as_i64().unwrap_or(0).to_string();
                let st = j["state"].as_str().unwrap_or("?");
                let p = j["progress"].as_f64().unwrap_or(-1.0);
                let words = format!("Job {id}: {} to {}{} - {st}{}{}", j["kind"].as_str().unwrap_or(""), j["out"].as_str().unwrap_or(""), encoder_words(j["bit_rate"].as_i64(), j["compression_level"].as_i64()), if p >= 0.0 { format!(", {:.0}%", p * 100.0) } else { String::new() }, j["error"].as_str().filter(|e| !e.is_empty()).map_or(String::new(), |e| format!(" ({e})")));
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
    // One range bounce and render, W8's (Range > Bounce Range to New Track, Render Range...): two
    // entry points, the same code (`nav_tools::range_out`), on the arrangement's time range.
    let range_words = match &s.arr.range {
        Some(r) => format!("The time range: bars {} to {} over {} track(s)", r.start / crate::model::BAR + 1, (r.end + crate::model::BAR - 1) / crate::model::BAR, r.tracks.len()),
        None => "No time range is set (the Range tool, or Range > Range from Loop)".into(),
    };
    jobs = jobs.child(section(t, "The time range")).child(note(t, range_words))
        .child(row().gap(4.0).child(btn(t, "re-bounce".into(), "Bounce range to new track", "Render the range's tracks into one audio clip on a new track (the sources are muted; one undo step): Range > Bounce Range to New Track".into(), crate::command::Command::Arr(crate::arrange_cmd::ArrCmd::RangeOut(false))))
            .child(btn(t, "re-range-render".into(), "Render range...", "Render the range's bars to a file: the render question with the bars filled in (Range > Render Range...)".into(), crate::command::Command::Arr(crate::arrange_cmd::ArrCmd::RangeOut(true))))).child(outcome(s, t, "re"))
        .child(btn(t, "re-separation".into(), "Stem separation (Audio tools)...", "Separate an audio clip or file into drums, bass, other and vocals: opens the Audio tools' Stems section".into(), crate::command::Command::Tools(crate::tools_ui::TCmd::Show(crate::tools_ui::Panel::Audio))));
    row().grow(1.0).min_w(0.0).h_full().gap(1.0).child(pre).child(opt).child(jobs)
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
