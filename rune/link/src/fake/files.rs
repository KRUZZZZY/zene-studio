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
            "coalescing": {"enabled": true, "window_ms": 400, "commands": ["clip.move", "clip.resize", "mixer.set_pan", "mixer.set_volume", "plugin.param_set", "songcontroller.param_set", "track.param_set"]},
        })),
        "project.new" | "project.new_document" => new_project(st, cmd, args),
        "project.save_version" => save_version(st),
        "project.alternative_switch" => switch(st, args),
        "project.open" => open(st, args),
        "project.switch" => switch_project(st, args),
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

/// W16: `project.switch` as the engine answers it (measured, `rune-w16/probe/p15.out`): `path`, or
/// `index` into the recent projects other than the open one (0 when left out); the session is saved
/// first when it changed and has a file, unless `save_current` is false (then an unsaved session is
/// kept as one undo step, as `project.open` keeps it). The reply is the open's, with `left`.
fn switch_project(st: &mut State, args: &Value) -> Reply {
    let current = st.project.file.clone();
    let path = match args["path"].as_str() {
        Some(p) if !Path::new(p).exists() => return Err(("not_found", format!("no project file '{p}'"))),
        Some(p) => PathBuf::from(p),
        None => {
            let others: Vec<&PathBuf> = st.recent.iter().filter(|p| Some(*p) != current.as_ref()).collect();
            let i = args["index"].as_i64().unwrap_or(0);
            match usize::try_from(i).ok().and_then(|i| others.get(i)) {
                Some(p) => (*p).clone(),
                None => return Err(("not_found", format!("no recent project {i} to switch to ({} others)", others.len()))),
            }
        }
    };
    if args["save_current"] != false && st.project.modified {
        if let Some(f) = &current {
            st.project.save(f).map_err(|e| ("io", e.to_string()))?;
            st.project.modified = false;
        }
    }
    let mut r = open(st, &json!({"path": path.display().to_string()}))?;
    r["left"] = json!(current.map(|f| f.display().to_string()).unwrap_or_default());
    Ok(r)
}

/// Replace the session with `p`; the library and the reference project (interface state) stay.
fn replace(st: &mut State, mut p: FProject) -> FProject {
    p.library = std::mem::take(&mut st.project.library);
    p.w5.reference = st.project.w5.reference.take();
    // W6: the engine's configuration is not project state: it stays across new and open.
    p.prefs = st.project.prefs.clone();
    // W20: so are the layout library, the look and the stored keys; the project's own layout is not.
    let own = p.w16.shell.project_layout;
    p.w16.shell = super::w16_shell::FShell { project_layout: own, ..st.project.w16.shell.clone() };
    p.w20 = super::w20::FW20 { project_layout: p.w20.project_layout.take(), ..st.project.w20.clone() };
    std::mem::replace(&mut st.project, p)
}

/// `project.new` (with a `template` file, or the default) and `project.new_document {type}` (W5).
fn new_project(st: &mut State, cmd: &str, args: &Value) -> Reply {
    let template = args["template"].as_str().filter(|t| !t.is_empty());
    let mut p = match template {
        Some(t) => {
            let mut p = FProject::load(Path::new(t)).map_err(|_| ("not_found", format!("there is no template at '{t}'")))?;
            p.file = None;
            p
        }
        None => FProject::with_tracks(&["Bass".to_string(), "Keys".to_string()], 120),
    };
    let kind = args["type"].as_str().unwrap_or("production").to_string();
    if cmd == "project.new_document" {
        if !["production", "mastering", "live"].contains(&kind.as_str()) {
            return Err(("invalid_args", format!("args: property 'type' must be one of production, mastering, live (got '{kind}')")));
        }
        p.w5.doc_type = kind.clone();
    }
    p.w5.alternatives.clear();
    replace(st, p);
    st.partial = None;
    clear_journal(st);
    Ok(if cmd == "project.new_document" {
        json!({"document_type": kind, "file": "", "template": "built-in", "track_count": st.project.tracks.len(), "missing_devices": []})
    } else {
        json!({"file": "", "template": template.unwrap_or(""), "track_count": st.project.tracks.len()})
    })
}

/// `project.save_version` (W5): the next free `<name>-NN` beside the file becomes the file.
fn save_version(st: &mut State) -> Reply {
    let f = st.project.file.clone().ok_or(("refused", "the session has no file yet: save it once with project.save first".to_string()))?;
    let (stem, ext) = (f.file_stem().map(|s| s.to_string_lossy().into_owned()).unwrap_or_default(), f.extension().map(|e| format!(".{}", e.to_string_lossy())).unwrap_or_default());
    let digits = stem.chars().rev().take_while(char::is_ascii_digit).count();
    let (base, n0) = match stem.len() - digits {
        i if digits > 0 && i > 0 && stem.as_bytes()[i - 1] == b'-' => (stem[..i - 1].to_string(), stem[i..].parse::<u32>().unwrap_or(0)),
        _ => (stem.clone(), 0),
    };
    let next = (n0 + 1..n0 + 1000).map(|n| f.with_file_name(format!("{base}-{n:02}{ext}"))).find(|p| !p.exists()).ok_or(("refused", "no free version number".to_string()))?;
    st.project.save(&next).map_err(|_| ("refused", format!("the engine refused to write {}", next.display())))?;
    remember(st, &next);
    Ok(json!({"file": next.display().to_string(), "previous_file": f.display().to_string()}))
}

/// `project.alternative_switch` (W5): save first unless `save_current` is false, then open the other
/// file as `project.open` does; the list of alternatives is carried across.
fn switch(st: &mut State, args: &Value) -> Reply {
    let name = args["name"].as_str().unwrap_or("").to_string();
    let main = if st.project.w5.active == "main" { st.project.file.clone() } else { st.project.w5.main.clone() };
    let target = if name == "main" {
        main.clone()
    } else {
        let mut p = st.project.clone();
        p.file = main.clone();
        super::projects::alt_file(&p, &name)
    };
    let target = target.filter(|t| t.exists()).ok_or(("not_found", format!("no alternative '{name}'")))?;
    if args["save_current"] != false {
        if let Some(f) = st.project.file.clone() {
            let _ = st.project.save(&f);
        }
    }
    let alts = st.project.w5.alternatives.clone();
    let mut v = open(st, &json!({"path": target}))?;
    st.project.w5.alternatives = alts;
    st.project.w5.active = name.clone();
    st.project.w5.main = main;
    v["alternative"] = json!(name);
    Ok(v)
}

/// The session replaced by the file `revisions.restore {reload: true}` just wrote. As the engine (measured on
/// `688da601a9`): the journal then holds that one step, for a session with nothing unsaved too.
pub fn reopen_restored(st: &mut State, path: &Path) -> Result<(), (&'static str, String)> {
    let p = FProject::load(path).map_err(|e| ("refused", format!("{}: {e}", path.display())))?;
    let displaced = replace(st, p);
    clear_journal(st);
    st.undo.push(displaced);
    st.undo_cmds.push("revisions.restore".into());
    st.undo_n.push(1);
    st.partial = None;
    Ok(())
}

fn open(st: &mut State, args: &Value) -> Reply {
    let raw = args["path"].as_str().unwrap_or("");
    let path = PathBuf::from(raw);
    if !path.exists() {
        return Err(("not_found", format!("no such project file: {raw}")));
    }
    let p = FProject::load(&path).map_err(|_| ("refused", format!("{raw}: the project file could not be read or parsed (see the log for the parser's line/column report)")))?;
    let skipped: Vec<String> = args["sections"].as_array().into_iter().flatten().filter_map(|v| v.as_str()).filter(|s| *s == "mixer").map(String::from).collect();
    // As the engine (A16, Q050-044): an open over unsaved changes keeps the displaced session as
    // one undo step; over a saved one it keeps nothing.
    let taken = st.project.modified;
    let displaced = replace(st, p);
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
    if args["format"] == "v2" && path.extension().and_then(|e| e.to_str()) != Some("mmpz") {
        return Err(("invalid_args", format!("format \"v2\" writes a container to a path ending in exactly \".mmpz\" (lowercase), and '{}' does not", path.display())));
    }
    let first = !path.exists();
    super::projects::rotate(&path);
    if st.project.save(&path).is_err() {
        return Err(("refused", format!("the engine refused to write {}", path.display())));
    }
    st.save_on_top = Some(!first);
    remember(st, &path);
    let bytes = std::fs::metadata(&path).map_or(0, |m| m.len());
    Ok(json!({"saved": true, "file": path.display().to_string(), "bytes": bytes, "format": "legacy", "revision_kept": !first}))
}
