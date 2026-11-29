//! The fake engine's project files and journal reads (Q050-512), as the engine answers them
//! (measured on `0.4.0-alpha.8818`, see `rune/README.md`): `project.new`, `project.open` (refusals,
//! a partial load, the checkpoint an open over unsaved changes takes), `project.save` (refusals, a
//! partial session refused), `project.recent`, `project.missing_assets`, `project.handoff` (a copy
//! that changes nothing in the session) and `control.undo_depth`. The files are the fake's own JSON,
//! not the product format: the real format is proven by the real-engine tests.

use std::path::{Path, PathBuf};

use serde_json::{Value, json};

use super::imp::State;
use super::project::FProject;

type Reply = Result<Value, (&'static str, String)>;

fn clear_journal(st: &mut State) {
    st.undo.clear();
    st.redo.clear();
    st.undo_cmds.clear();
    st.redo_cmds.clear();
    st.undo_n.clear();
    st.redo_n.clear();
    st.last_step = None;
    st.save_on_top = None;
}

fn remember(st: &mut State, path: &Path) {
    st.recent.retain(|p| p != path);
    st.recent.insert(0, path.to_path_buf());
    st.recent.truncate(10);
}

pub(super) fn handle(st: &mut State, cmd: &str, args: &Value) -> Reply {
    match cmd {
        "control.undo_depth" => Ok(json!({
            "depth": st.undo.len(), "redo_depth": st.redo.len(), "can_undo": !st.undo.is_empty() || st.save_on_top.is_some(),
            "can_redo": !st.redo.is_empty(), "cap_steps": 100, "evicted": st.evicted, "bounded": st.evicted > 0,
            "coalescing": {"enabled": true, "window_ms": 400, "commands": ["clip.move", "clip.resize", "mixer.set_pan", "mixer.set_volume", "plugin.param_set"]},
        })),
        "project.new" => {
            let lib = std::mem::take(&mut st.project.library);
            let prefs = std::mem::take(&mut st.project.prefs);
            st.project = FProject::with_tracks(&["Bass".to_string(), "Keys".to_string()], 120);
            st.project.library = lib;
            st.project.prefs = prefs;
            st.partial = None;
            clear_journal(st);
            Ok(json!({"file": "", "template": "", "track_count": st.project.tracks.len()}))
        }
        "project.open" => open(st, args),
        "project.save" => save(st, args),
        "project.recent" => {
            let current = st.project.file.clone();
            let list: Vec<Value> = st.recent.iter().filter(|p| Some(*p) != current.as_ref()).enumerate()
                .map(|(i, p)| json!({"index": i, "path": p.display().to_string(), "name": p.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default(), "exists": p.exists()}))
                .collect();
            Ok(json!({"current": current.map(|f| f.display().to_string()).unwrap_or_default(), "projects": list}))
        }
        "project.missing_assets" => {
            let missing: Vec<Value> = st.missing.iter().map(|p| json!({"path": p, "raw": p, "missing": true, "exists": false, "tag": "sampleclip", "error": "not on disk"})).collect();
            Ok(json!({"file": args["project"], "missing": missing, "missing_count": st.missing.len(), "reference_count": st.missing.len()}))
        }
        "project.handoff" => {
            let dir = PathBuf::from(args["dir"].as_str().ok_or(("invalid_args", "'dir' is required".to_string()))?);
            std::fs::create_dir_all(dir.join("media")).map_err(|e| ("io", format!("{}: {e}", dir.display())))?;
            let name = st.project.file.as_ref().and_then(|f| f.file_name()).map_or("project.mmpz".into(), |n| n.to_string_lossy().into_owned());
            let file = dir.join(&name);
            // A copy: the session's own file name and modified flag are untouched.
            let mut copy = st.project.clone();
            copy.save(&file).map_err(|e| ("io", format!("{}: {e}", file.display())))?;
            std::fs::write(dir.join("HANDOFF.json"), json!({"project": name, "tempo": st.project.tempo}).to_string()).map_err(|e| ("io", e.to_string()))?;
            Ok(json!({"dir": dir.display().to_string(), "file": file.display().to_string(), "project": name, "media": [], "media_failed": [], "media_missing": 0}))
        }
        _ => Err(("not_found", format!("no command '{cmd}'"))),
    }
}

fn open(st: &mut State, args: &Value) -> Reply {
    let raw = args["path"].as_str().unwrap_or("");
    let path = PathBuf::from(raw);
    if !path.exists() {
        return Err(("not_found", format!("no such project file: {raw}")));
    }
    let mut p = FProject::load(&path).map_err(|_| ("refused", format!("{raw}: the project file could not be read or parsed (see the log for the parser's line/column report)")))?;
    let lib = std::mem::take(&mut st.project.library);
    p.library = lib;
    p.prefs = st.project.prefs.clone();
    let skipped: Vec<String> = args["sections"].as_array().into_iter().flatten().filter_map(|v| v.as_str()).filter(|s| *s == "mixer").map(String::from).collect();
    // As the engine (A16, Q050-044): an open over unsaved changes keeps the displaced session as
    // one undo step; over a saved one it keeps nothing.
    let taken = st.project.modified;
    let displaced = std::mem::replace(&mut st.project, p);
    clear_journal(st);
    if taken {
        st.undo.push(displaced);
        st.undo_cmds.push("project.open".into());
        st.undo_n.push(1);
    }
    st.partial = (!skipped.is_empty()).then(|| skipped.join(", "));
    remember(st, &path);
    Ok(json!({
        "file": path.display().to_string(), "track_count": st.project.tracks.len(), "tempo": st.project.tempo,
        "checkpoint": {"taken": taken, "undoable": taken},
        "partial": !skipped.is_empty(), "not_loaded": skipped, "not_loaded_count": skipped.len(), "error_count": 0, "errors": [],
    }))
}

fn save(st: &mut State, args: &Value) -> Reply {
    let path = match args["path"].as_str() {
        Some(p) => PathBuf::from(p),
        None => st.project.file.clone().ok_or(("invalid_args", "no 'path' given and the session has no project file yet".to_string()))?,
    };
    if let Some(skipped) = &st.partial {
        return Err(("refused", format!("{}: this session was loaded PARTIALLY: 1 section(s) are not in memory ({skipped}), so saving would write a document missing them. Reopen the project without \"sections\" to save it.", path.display())));
    }
    let first = !path.exists();
    if st.project.save(&path).is_err() {
        return Err(("refused", format!("the engine refused to write {}", path.display())));
    }
    st.save_on_top = Some(!first);
    remember(st, &path);
    let bytes = std::fs::metadata(&path).map_or(0, |m| m.len());
    Ok(json!({"saved": true, "file": path.display().to_string(), "bytes": bytes, "format": "legacy", "revision_kept": !first}))
}
