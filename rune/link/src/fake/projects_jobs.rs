//! The fake engine's W5 jobs (wave 2): stems and sections renders, the background render queue, the
//! default template, Lua scripts and two of the stem separator's replies (the rest are W7's), as the real engine answers them (measured on
//! `0.4.0-alpha.8823+a400ea3`; the separator as a sandbox with no model answers). Session or file
//! level: no journal step here (`projects.rs` says why).

use std::path::{Path, PathBuf};

use serde_json::{Value, json};

use super::imp::State;
use super::projects::err;

type Reply = Result<Value, (&'static str, String)>;

/// The separator's state with no model file (what a sandboxed engine reports).
const NO_MODEL: &str = "Model file not found: models/stems/htdemucs-fp16.onnx (the in-process ONNX Runtime backend was compiled in; set LMMS_STEM_MODEL or drop the model into the model directory)";

fn out_dir(a: &Value) -> Result<PathBuf, (&'static str, String)> {
    let p = PathBuf::from(a["out"].as_str().unwrap_or(""));
    if !p.is_absolute() {
        return Err(err("invalid_args", "'out' must be an absolute directory"));
    }
    std::fs::create_dir_all(&p).map_err(|e| err("io", format!("could not create '{}': {e}", p.display())))?;
    Ok(p)
}

fn format_of(a: &Value) -> Result<String, (&'static str, String)> {
    let f = a["format"].as_str().unwrap_or("wav");
    if !["wav", "flac", "ogg", "mp3"].contains(&f) {
        return Err(err("invalid_args", format!("args: property 'format' must be one of wav, flac, ogg, mp3 (got '{f}')")));
    }
    Ok(f.to_string())
}

fn safe(name: &str) -> String {
    name.chars().filter(|c| !"/\\:*?\"<>|".contains(*c)).collect::<String>().trim_start_matches('.').to_string()
}

pub fn handle(st: &mut State, cmd: &str, a: &Value) -> Option<(Reply, bool)> {
    let r = match cmd {
        "render.stems" => stems(st, a),
        "render.sections" => sections(st, a),
        "render.queue_add" => queue_add(st, a),
        "render.queue_list" => {
            // A queued render finishes between two looks (the real one takes about 0.2 s).
            for j in st.w5.queue.iter_mut().filter(|j| j["state"] == "running") {
                if let Some(out) = j["out"].as_str() {
                    let _ = std::fs::write(out, b"RIFF fake render");
                }
                j["state"] = json!("done");
                j["phase"] = json!("done");
                j["progress"] = json!(1);
                j["report"] = json!({"bytes": 16});
            }
            Ok(json!({"jobs": st.w5.queue, "open": st.w5.queue.iter().filter(|j| j["state"] == "running").count(), "running": false, "limit": 256}))
        }
        "render.queue_report" => match st.w5.queue.iter().find(|j| j["job"] == a["job"]) {
            Some(j) => Ok(j.clone()),
            None => Err(err("not_found", format!("no render-queue job {}", a["job"]))),
        },
        "render.queue_cancel" => match st.w5.queue.iter_mut().find(|j| j["job"] == a["job"]) {
            Some(j) if j["state"] == "running" => {
                j["state"] = json!("cancelled");
                Ok(j.clone())
            }
            Some(j) => Err(err("refused", format!("job {} has already ended ({})", a["job"], j["state"].as_str().unwrap_or("")))),
            None => Err(err("not_found", format!("no render-queue job {}", a["job"]))),
        },
        "render.queue_clear" => {
            let before = st.w5.queue.len();
            st.w5.queue.retain(|j| j["state"] == "running");
            Ok(json!({"removed": before - st.w5.queue.len()}))
        }
        "project.save_as_template" => {
            let Some(d) = st.w5.workdir.clone() else { return Some((Err(err("refused", "no template folder is configured")), false)) };
            let path = d.join("templates").join("default.mpt");
            let replaced = path.exists();
            let _ = std::fs::create_dir_all(path.parent().unwrap_or(Path::new("/")));
            let mut copy = st.project.clone();
            let saved = copy.save(&path).map_err(|e| err("io", e.to_string()));
            return Some(match saved {
                Ok(()) => (Ok(json!({"path": path.display().to_string(), "replaced": replaced})), true),
                Err(e) => (Err(e), false),
            });
        }
        "script.list" => Ok(json!({"count": 2, "scripts": [{"name": "controller-surface.lua", "bytes": 1739}, {"name": "hello.lua", "bytes": 32}]})),
        "script.run" => return Some(script(a)),
        "script.set_memory_budget" => match a["bytes"].as_i64() {
            Some(b) if b < 524_288 => Err(err("invalid_args", format!("bytes: {b} is below the minimum 524288"))),
            Some(b) => Ok(json!({"bytes": b})),
            None => Err(err("invalid_args", "args: missing required property 'bytes'")),
        },
        // The separator's state, model, status, start, cancel and tracks are W7's (`w7_rec.rs`); these two are W5's.
        "stem.model_download" => Err(err("refused", NO_MODEL)),
        "stem.job_result" => job_result(st, a),
        _ => return None,
    };
    Some((r, false))
}

fn stems(st: &State, a: &Value) -> Reply {
    let (dir, fmt) = (out_dir(a)?, format_of(a)?);
    let mut names = Vec::new();
    for (i, t) in st.project.tracks.iter().filter(|t| !t.muted).enumerate() {
        let n = format!("{:02}_{}.{fmt}", i + 1, safe(&t.name));
        let _ = std::fs::write(dir.join(&n), b"RIFF fake stem");
        names.push(n);
    }
    Ok(json!({"count": names.len(), "directory": dir.display().to_string(), "format": fmt, "stems": names, "tail_bars": a["tail_bars"].as_i64().unwrap_or(1), "sample_rate": 44100, "bit_depth": "16"}))
}

fn sections(st: &State, a: &Value) -> Reply {
    let (dir, fmt) = (out_dir(a)?, format_of(a)?);
    let secs = &st.project.arr.sections;
    if secs.is_empty() {
        return Err(err("refused", "the song has no named sections (section.add makes them)"));
    }
    let files: Vec<Value> = secs.iter().map(|(id, s0, s1, name)| {
        let p = dir.join(format!("{}.{fmt}", safe(name)));
        let _ = std::fs::write(&p, b"RIFF fake section");
        json!({"name": name, "path": p.display().to_string(), "section": id, "start_ticks": s0, "end_ticks": s1})
    }).collect();
    Ok(json!({"count": files.len(), "directory": dir.display().to_string(), "files": files, "format": fmt}))
}

fn queue_add(st: &mut State, a: &Value) -> Reply {
    let out = a["out"].as_str().unwrap_or("");
    if !Path::new(out).is_absolute() {
        return Err(err("invalid_args", "'out' must be an absolute path"));
    }
    let fmt = format_of(a)?;
    st.w5.next_job += 1;
    let j = json!({"job": st.w5.next_job, "kind": "render", "operation": "", "out": out, "format": fmt, "state": "running", "phase": "running", "progress": -1, "error": "", "report": {}});
    st.w5.queue.push(j.clone());
    Ok(j)
}

/// `script.run`: the fake runs only `print('...')` lines (enough to show a log); announced, no step.
fn script(a: &Value) -> (Reply, bool) {
    let src = match (a["source"].as_str(), a["name"].as_str(), a["path"].as_str()) {
        (Some(s), _, _) => s.to_string(),
        (None, Some(n), _) => format!("print('ran {n}')"),
        (None, None, Some(p)) => match std::fs::read_to_string(p) {
            Ok(s) => s,
            Err(_) => return (Err(err("not_found", format!("no such script file '{p}'"))), false),
        },
        _ => return (Err(err("invalid_args", "one of 'source', 'name' or 'path' is required")), false),
    };
    let log: Vec<String> = src.lines().filter_map(|l| l.trim().strip_prefix("print('").and_then(|r| r.strip_suffix("')")).map(String::from)).collect();
    if log.is_empty() && !src.trim().is_empty() {
        return (Err(err("script_error", "[string \"script\"]:1: syntax error (this fake runs print('...') lines only)")), false);
    }
    (Ok(json!({"ran": true, "log": log, "log_lines": log.len(), "changed_project": false})), true)
}

/// `stem.job_result`: a completed job (W7's fake jobs) writes `<stem>.wav` for the four stems;
/// another state is refused naming it, as the engine does.
fn job_result(st: &State, a: &Value) -> Reply {
    let id = a["job_id"].as_i64().unwrap_or(-1);
    let Some(j) = st.project.w7.rec.stem_jobs.iter().find(|j| j["job_id"] == id) else { return Err(err("not_found", format!("no stem job with id {id} was issued by this instance"))) };
    if j["state"] != "completed" {
        return Err(err("refused", format!("stem job {id} is {}, not completed", j["state"].as_str().unwrap_or("?"))));
    }
    let dir = out_dir(a)?;
    let files: Vec<Value> = ["drums", "bass", "other", "vocals"].iter().map(|n| {
        let p = dir.join(format!("{n}.wav"));
        let _ = std::fs::write(&p, b"RIFF fake stem");
        json!({"name": format!("{n}.wav"), "path": p.display().to_string()})
    }).collect();
    Ok(json!({"job_id": id, "directory": dir.display().to_string(), "files": files}))
}
