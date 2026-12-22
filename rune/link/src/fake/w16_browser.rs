//! Wave 4, W16 (third part): the browser's waveform, preview output and Save to Library, answering
//! as the real engine does (measured on 0.4.0-alpha.8846, `~/.cache/zene-tmp/rune-w16/probe/p14.out`):
//! - `browser.peaks {path, buckets}`: a read; `peaks` is a list of `{min, max}`; a path that is no
//!   file is `not_found`, a file that is no audio is `refused` ("no peak map for ...").
//! - `browser.peaks_start {path}`: starts the analysis as a task and answers `{cached, task, task_id}`;
//!   no undo step. The fake has no task of its own for it (`task.list` does not show one here).
//! - `browser.preview_output`: no argument reads the mixer channel previews play on (the master at
//!   the start: `ch-1` in the real engine, `ch-0` in this fake); `channel` sets it (session state, no
//!   undo step); an unknown id is `not_found`.
//! - `browser.save_clip {clip, overwrite}`: one undo step; writes the clip into the user's library
//!   under `Clips/`; refused when the file exists unless `overwrite`. Only the `clip` form is
//!   mirrored (the launcher-cell form, `track` + `scene`, was not measured).

use serde_json::{Value, json};

use super::library::LibEntry;
use super::project::{FProject, Reply};

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FBrowser {
    /// The channel previews play on (`None`: the engine's start value, the master).
    pub output: Option<String>,
    /// Paths `browser.peaks_start` analysed (their peaks answer `cached`).
    pub analysed: Vec<String>,
    tasks: i64,
}

/// Session state: answered as edits, never an undo step.
pub const NOT_JOURNALLED: &[&str] = &["browser.peaks_start", "browser.preview_output"];

fn file<'a>(p: &'a FProject, a: &Value) -> Result<&'a LibEntry, (&'static str, String)> {
    let path = a["path"].as_str().ok_or(("invalid_args", "args: missing required property 'path'".to_string()))?;
    p.library.iter().find(|e| e.path == path).ok_or(("not_found", format!("{path} is not a file (the browser addresses files, not directories)")))
}

fn peaks(p: &FProject, a: &Value) -> Reply {
    let e = file(p, a)?;
    if e.kind != "audio" || !e.valid {
        return Err(("refused", format!("no peak map for {}: Format not recognised.", e.path)));
    }
    let (n, b) = (e.frames().max(1), a["buckets"].as_i64().unwrap_or(2048).clamp(1, 2048));
    let vals = super::library::peaks(n, 0, n, b);
    let list: Vec<Value> = vals.chunks(2).map(|c| json!({"min": c[0], "max": c[1]})).collect();
    Ok(json!({"bucket_frames": (n / b).max(1), "buckets": list.len(), "cached": p.w16.browser.analysed.contains(&e.path), "channels": 2, "duration_seconds": e.duration_s,
        "frames": n, "path": e.path, "peaks": list, "sample_rate": e.sample_rate}))
}

pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    match cmd {
        "browser.peaks" => Some(peaks(p, a)),
        "browser.preview_output" if a.get("channel").is_none() => Some(Ok(json!({"channel": p.w16.browser.output.clone().or_else(|| p.channels.iter().find(|c| c.master).map(|c| c.id.clone())).unwrap_or_default()}))),
        _ => None,
    }
}

fn save_clip(p: &mut FProject, a: &Value) -> Reply {
    let Some(id) = a["clip"].as_str().filter(|_| a.get("track").is_none() && a.get("scene").is_none()) else {
        return Err(("invalid_args", "exactly one of 'clip' (an arrangement clip) or the pair 'track' + 'scene' (a launcher cell) is required - neither alone, and never both".into()));
    };
    let Some(c) = p.clips.iter().find(|c| c.id == id) else { return Err(("not_found", format!("no clip {id} (the song has {})", p.clips.len()))) };
    let midi = c.kind == "midi";
    let name = if c.name.is_empty() { "Clip".to_string() } else { c.name.clone() };
    let path = format!("/fake/user-samples/Clips/{name}.{}", if midi { "mid" } else { "wav" });
    let tags: Vec<String> = a["tags"].as_array().into_iter().flatten().filter_map(|t| t.as_str().map(String::from)).collect();
    let old = p.library.iter().position(|e| e.path == path);
    if old.is_some() && a["overwrite"] != true {
        return Err(("refused", format!("{path} exists; pass overwrite to replace it")));
    }
    let mut e = if midi { LibEntry::midi("user-samples", &name, Vec::new()) } else { LibEntry::audio("user-samples", &name, 1.0) };
    e.path = path.clone();
    e.tags = tags.clone();
    match old {
        Some(i) => p.library[i] = e,
        None => p.library.push(e),
    }
    Ok(json!({"bytes": 41, "kind": if midi { "midi" } else { "audio" }, "path": path, "tags": tags}))
}

pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    Some(match cmd {
        "browser.peaks_start" => file(p, a).map(|e| e.path.clone()).map(|path| {
            let cached = p.w16.browser.analysed.contains(&path);
            if !cached {
                p.w16.browser.analysed.push(path.clone());
            }
            p.w16.browser.tasks += 1;
            json!({"cached": cached, "path": path, "task": format!("peak-{}", p.w16.browser.tasks), "task_id": p.w16.browser.tasks})
        }),
        "browser.preview_output" => {
            let ch = a["channel"].as_str().unwrap_or("");
            let others = p.channels.len();
            if p.channels.iter().any(|c| c.id == ch) {
                p.w16.browser.output = Some(ch.to_string());
                Ok(json!({"channel": ch}))
            } else {
                Err(("not_found", format!("no mixer channel {ch} (the mixer has {others})")))
            }
        }
        "browser.save_clip" => save_clip(p, a),
        _ => return None,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_browsers_waveform_output_and_clip_saving_answer_as_the_engine_does() {
        let mut p = FProject::with_tracks(&["Keys".to_string()], 120);
        let audio = p.library.iter().find(|e| e.kind == "audio" && e.valid).unwrap().path.clone();
        let other = p.library.iter().find(|e| e.kind != "audio").unwrap().path.clone();
        let r = read(&p, "browser.peaks", &json!({"path": audio, "buckets": 8})).unwrap().unwrap();
        assert_eq!((r["buckets"].clone(), r["peaks"].as_array().unwrap().len(), r["cached"].clone()), (json!(8), 8, json!(false)));
        assert!(r["peaks"][3]["min"].as_f64().unwrap() <= r["peaks"][3]["max"].as_f64().unwrap());
        assert_eq!(read(&p, "browser.peaks", &json!({"path": "/nowhere.wav"})).unwrap().unwrap_err().1, "/nowhere.wav is not a file (the browser addresses files, not directories)");
        assert_eq!(read(&p, "browser.peaks", &json!({"path": other})).unwrap().unwrap_err().0, "refused");
        assert_eq!(edit(&mut p, "browser.peaks_start", &json!({"path": audio})).unwrap().unwrap()["cached"], false);
        assert_eq!(edit(&mut p, "browser.peaks_start", &json!({"path": audio})).unwrap().unwrap(), json!({"cached": true, "path": audio, "task": "peak-2", "task_id": 2}));
        assert_eq!(read(&p, "browser.peaks", &json!({"path": audio, "buckets": 4})).unwrap().unwrap()["cached"], true);
        assert_eq!(read(&p, "browser.preview_output", &json!({})).unwrap().unwrap(), json!({"channel": "ch-0"}));
        assert!(read(&p, "browser.preview_output", &json!({"channel": "ch-1"})).is_none(), "setting is not a read");
        let n = p.channels.len();
        assert_eq!(edit(&mut p, "browser.preview_output", &json!({"channel": "ch-77"})).unwrap().unwrap_err().1, format!("no mixer channel ch-77 (the mixer has {n})"));
        let ch = p.add_channel("Cue");
        assert_eq!(edit(&mut p, "browser.preview_output", &json!({"channel": ch})).unwrap().unwrap(), json!({"channel": ch}));
        assert_eq!(read(&p, "browser.preview_output", &json!({})).unwrap().unwrap()["channel"], json!(ch));
        assert_eq!(edit(&mut p, "browser.save_clip", &json!({})).unwrap().unwrap_err().0, "invalid_args");
        assert_eq!(edit(&mut p, "browser.save_clip", &json!({"clip": "clip-99"})).unwrap().unwrap_err().1, format!("no clip clip-99 (the song has {})", p.clips.len()));
        assert!(edit(&mut p, "track.add", &json!({})).is_none());
    }
}
