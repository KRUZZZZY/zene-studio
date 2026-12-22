//! The fake engine's browser beyond the first library (wave 3, W10): file tags and categories, smart
//! collections, the browser history (`browser.browse`, `browser.history`, `browser.history_go`), the
//! remembered sources, the library index and `browser.similar`, `browser.load`, the plug-in pickers'
//! organisation (`plugin.organise`, `plugin.organisation`), a neutral row's instrument
//! (`track.set_role`) and the arranger cross-hair (`view.crosshair`, read through
//! `settings.get ui/crosshair`). The answers and refusals copy the real engine's, measured on
//! `0.4.0-alpha.8831` (`~/.cache/zene-tmp/rune-w10/probe/probe4.out`, `probe5.out`, `probe6.out`).
//!
//! One difference, on purpose: the real engine undoes a tag or category edit through a paired
//! command (class `snapshot`, `control.undo_depth`'s `depth` unchanged); here they are ordinary
//! journal steps. Both announce an edit and both are undone by `control.undo`.

use serde_json::{Value, json};

use super::library::{self as lib, LibEntry};
use super::project::{FProject, Reply};

/// What is kept with the configuration and journalled (undone by the project snapshot).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct FBrowse {
    /// Smart collections: (name, query).
    pub collections: Vec<(String, Value)>,
    /// Sorted plug-ins: (key, favourite, hidden, folder).
    pub organised: Vec<(String, bool, bool, String)>,
    /// Neutral rows that keep an instrument role: (track, instrument).
    pub kept_roles: Vec<(String, String)>,
}

/// Session state: never journalled, never announced.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct FSession {
    pub history: Vec<Value>,
    pub position: i64,
    pub started: bool,
    /// The source remembered per view (arrange, edit, mix).
    pub sources: [String; 3],
    /// Paths in the index (`browser.reindex`), and how often it was built.
    pub index: Vec<String>,
    pub built: i64,
}

fn s<'a>(a: &'a Value, k: &str) -> &'a str {
    a[k].as_str().unwrap_or("")
}

fn refused(m: String) -> (&'static str, String) {
    ("refused", m)
}

fn missing(m: String) -> (&'static str, String) {
    ("not_found", m)
}

fn entry_mut<'a>(p: &'a mut FProject, path: &str, cmd: &str) -> Result<&'a mut LibEntry, (&'static str, String)> {
    p.library.iter_mut().find(|e| e.path == path).ok_or(missing(format!("{cmd}: {path}: no such file")))
}

const CONTEXTS: [&str; 3] = ["arrange", "edit", "mix"];

fn status(se: &FSession) -> Value {
    json!({"analysed": se.index.len(), "built_ms": se.built, "dirs": [], "entries": se.index.len(), "error": "", "limit": 50000, "running": false, "scanned": se.index.len(), "store_path": "/fake/browser-index.json", "truncated": false})
}

/// One of the four list commands `browser.browse` runs.
fn run(se: &FSession, p: &FProject, cmd: &str, a: &Value) -> Reply {
    match cmd {
        "browser.query" => lib::query(&p.library, a),
        "browser.index_query" => {
            let indexed: Vec<LibEntry> = p.library.iter().filter(|e| se.index.contains(&e.path)).cloned().collect();
            lib::query(&indexed, a)
        }
        "browser.collection_run" => {
            let name = s(a, "name");
            let q = p.browse.collections.iter().find(|c| c.0 == name).map(|c| c.1.clone()).ok_or(missing(format!("no collection '{name}'")))?;
            let mut q = q;
            for k in ["limit", "offset"] {
                if !a[k].is_null() {
                    q[k] = a[k].clone();
                }
            }
            let mut r = lib::query(&p.library, &q)?;
            r["collection"] = json!(name);
            Ok(r)
        }
        "browser.similar" => {
            let path = s(a, "path");
            let me = p.library.iter().find(|e| e.path == path).ok_or(missing(format!("browser.similar: {path}: no such file")))?;
            let limit = a["limit"].as_i64().unwrap_or(10) as usize;
            let mut others: Vec<(f64, &LibEntry)> = p.library.iter().filter(|e| e.path != path && e.kind == "audio" && se.index.contains(&e.path)).map(|e| ((e.duration_s - me.duration_s).abs(), e)).collect();
            others.sort_by(|x, y| x.0.total_cmp(&y.0));
            let items: Vec<Value> = others.iter().take(limit).map(|(d, e)| json!({"name": e.name, "path": e.path, "kind": e.kind, "tags": e.tags, "category": e.category, "distance": d})).collect();
            Ok(json!({"compared": others.len(), "items": items, "path": path}))
        }
        x => Err(("invalid_args", format!("command: '{x}' is not one of browser.query, browser.index_query, browser.collection_run, browser.similar"))),
    }
}

/// The browser's session commands (history, sources, index): `None` when `cmd` is not one.
pub fn session(se: &mut FSession, p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if !se.started {
        se.started = true;
        se.position = -1;
    }
    let stamp = |se: &FSession, mut r: Value| {
        r["entry"] = se.history[se.position as usize].clone();
        r["history_position"] = json!(se.position);
        r["history_size"] = json!(se.history.len());
        r
    };
    Some(match cmd {
        "browser.browse" => {
            let command = s(a, "command").to_string();
            let args = if a["args"].is_object() { a["args"].clone() } else { json!({}) };
            let r = match run(se, p, &command, &args) {
                Ok(r) => r,
                Err(e) => return Some(Err(e)),
            };
            let mut e = json!({"args": args, "command": command});
            if let Some(l) = a["label"].as_str() {
                e["label"] = json!(l);
            }
            if a["replace"] == true && se.position >= 0 {
                se.history[se.position as usize] = e;
            } else {
                // A step after going back drops the forward history.
                se.history.truncate((se.position + 1) as usize);
                se.history.push(e);
                if se.history.len() > 64 {
                    se.history.remove(0);
                }
                se.position = se.history.len() as i64 - 1;
            }
            Ok(stamp(se, r))
        }
        "browser.history" => Ok(json!({"entries": se.history, "limit": 64, "position": se.position})),
        "browser.history_go" => {
            let to = se.position + a["step"].as_i64().unwrap_or(-1);
            if to < 0 || to >= se.history.len() as i64 {
                return Some(Err(refused("the browser history has no entry there".into())));
            }
            let e = se.history[to as usize].clone();
            match run(se, p, s(&e, "command"), &e["args"]) {
                Ok(r) => {
                    se.position = to;
                    Ok(stamp(se, r))
                }
                Err(e) => Err(e),
            }
        }
        "browser.sources" => Ok(json!({"sources": {"arrange": se.sources[0], "edit": se.sources[1], "mix": se.sources[2]}})),
        "browser.remember_source" => match CONTEXTS.iter().position(|c| *c == s(a, "context")) {
            Some(i) => {
                se.sources[i] = s(a, "source").to_string();
                Ok(json!({"context": s(a, "context"), "source": s(a, "source")}))
            }
            None => Err(("invalid_args", format!("context: '{}' is not one of arrange, mix, edit", s(a, "context")))),
        },
        "browser.index_status" => Ok(status(se)),
        "browser.reindex" => {
            let root = s(a, "root");
            se.index = p.library.iter().filter(|e| root.is_empty() || e.root == root).map(|e| e.path.clone()).collect();
            se.built += 1;
            Ok(status(se))
        }
        "browser.index_query" | "browser.similar" => run(se, p, cmd, a),
        _ => return None,
    })
}

fn organised_json(e: &(String, bool, bool, String)) -> Value {
    let name = lib::plugins()["devices"].as_array().into_iter().flatten().find(|d| d["name"] == e.0.as_str()).and_then(|d| d["display_name"].as_str().map(String::from)).unwrap_or_default();
    json!({"favourite": e.1, "folder": e.3, "hidden": e.2, "key": e.0, "name": name})
}

pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    Some(match cmd {
        "browser.collections" => Ok(json!({"collections": p.browse.collections.iter().map(|c| json!({"name": c.0, "query": c.1})).collect::<Vec<_>>(), "store_path": "/fake/browser-collections.json"})),
        "browser.collection_run" => run(&FSession::default(), p, cmd, a),
        "plugin.organisation" => {
            let folder = s(a, "folder");
            let entries: Vec<Value> = p.browse.organised.iter().filter(|e| folder.is_empty() || e.3 == folder).map(organised_json).collect();
            let mut folders: Vec<&str> = p.browse.organised.iter().map(|e| e.3.as_str()).filter(|f| !f.is_empty()).collect();
            folders.sort();
            folders.dedup();
            Ok(json!({"entries": entries, "folders": folders}))
        }
        _ => return None,
    })
}

fn organise(p: &mut FProject, a: &Value) -> Reply {
    let key = match (a["device"].as_str(), a["key"].as_str()) {
        (Some(d), _) => {
            let all = lib::plugins();
            let n = all["devices"].as_array().map_or(0, Vec::len);
            all["devices"].as_array().into_iter().flatten().find(|x| x["id"] == d).and_then(|x| x["name"].as_str().map(String::from)).ok_or(missing(format!("no device {d} (the build lists {n} devices)")))?
        }
        (None, Some(k)) => k.to_string(),
        _ => return Err(("invalid_args", "name the plug-in by 'device' or 'key'".into())),
    };
    let mut e = p.browse.organised.iter().find(|e| e.0 == key).cloned().unwrap_or((key.clone(), false, false, String::new()));
    if let Some(v) = a["favourite"].as_bool() {
        e.1 = v;
    }
    if let Some(v) = a["hidden"].as_bool() {
        e.2 = v;
    }
    if let Some(v) = a["folder"].as_str() {
        e.3 = v.to_string();
    }
    p.browse.organised.retain(|x| x.0 != key);
    // An entry with nothing set is not listed (measured).
    if e.1 || e.2 || !e.3.is_empty() {
        p.browse.organised.push(e.clone());
    }
    Ok(organised_json(&e))
}

/// The ONE fake of `track.set_role` (wave-4 integration: `extras.rs` had a second, shadowed copy that changed
/// the type with none of the engine's rules). The refusals and the reply (the row's state with its new
/// `role` and `type`, and the role it keeps while neutral) are the engine's, measured again on
/// 0.4.0-alpha.8838 (probe p1.py of the integration).
fn set_role(p: &mut FProject, a: &Value) -> Reply {
    let t = s(a, "track").to_string();
    let kind = p.tracks.iter().find(|x| x.id == t).map(|x| x.kind.clone()).ok_or(missing(format!("no track {t} (the song has {})", p.tracks.len())))?;
    let kept = p.browse.kept_roles.iter().find(|k| k.0 == t).map(|k| k.1.clone());
    match (s(a, "role"), kind.as_str()) {
        ("neutral", "neutral") => return Err(refused("the row already has the neutral role (plugin.load changes the instrument of an instrument row)".into())),
        ("neutral", "instrument") => {
            let inst = p.instruments.get(&t).map_or("tripleoscillator".to_string(), |d| d.plugin.clone());
            p.browse.kept_roles.push((t.clone(), inst));
        }
        ("instrument", "neutral") => match (kept, a["instrument"].as_str()) {
            (Some(k), Some(_)) => return Err(("invalid_args", format!("this row keeps its instrument role ({k}); omit 'instrument' to give it back, then change it with plugin.load"))),
            (Some(_), None) => p.browse.kept_roles.retain(|k| k.0 != t),
            (None, None) => return Err(("invalid_args", "name the 'instrument' plug-in this row should play".into())),
            (None, Some(i)) => {
                if !lib::plugins()["devices"].as_array().into_iter().flatten().any(|d| d["name"] == i && d["kind"] == "instrument") {
                    return Err(("invalid_args", format!("'{i}' is not an instrument plug-in of this build")));
                }
            }
        },
        ("instrument", "instrument") => return Err(refused("the row already has the instrument role (plugin.load changes the instrument of an instrument row)".into())),
        (r, _) => return Err(("invalid_args", format!("role '{r}' is not neutral or instrument"))),
    }
    let role = s(a, "role").to_string();
    if let Some(tr) = p.tracks.iter_mut().find(|x| x.id == t) {
        tr.kind = role.clone();
    }
    let mut v = p.tracks.iter().enumerate().find(|x| x.1.id == t).map_or(json!({"id": t}), |(i, tr)| p.track_json(tr, i));
    v["track"] = json!(t);
    v["role"] = json!(role);
    if let Some(k) = p.browse.kept_roles.iter().find(|k| k.0 == t) {
        v["kept_roles"] = json!([{"automation_links": 0, "instrument": k.1, "role": "instrument"}]);
    }
    Ok(v)
}

/// The journalled edits: `Some(Ok)` is one undo step, announced.
pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let path = s(a, "path").to_string();
    Some(match cmd {
        "browser.tag.add" => entry_mut(p, &path, cmd).and_then(|e| {
            let tag = s(a, "tag").to_string();
            if e.tags.contains(&tag) {
                return Err(refused(format!("{path} already carries the tag '{tag}': an edit that changes nothing is not an edit, and nothing was written")));
            }
            e.tags.push(tag.clone());
            Ok(json!({"action": "added", "path": path, "tag": tag, "tags": e.tags}))
        }),
        "browser.tag.remove" => entry_mut(p, &path, cmd).and_then(|e| {
            let tag = s(a, "tag").to_string();
            if !e.tags.contains(&tag) {
                return Err(missing(format!("{path} does not carry the tag '{tag}'")));
            }
            e.tags.retain(|t| *t != tag);
            Ok(json!({"action": "removed", "path": path, "tag": tag, "tags": e.tags}))
        }),
        "browser.category.set" => entry_mut(p, &path, cmd).and_then(|e| {
            let c = s(a, "category").to_string();
            if e.category == c {
                return Err(refused(format!("{path} already carries the category '{c}': an edit that changes nothing is not an edit, and nothing was written")));
            }
            e.category = c.clone();
            Ok(json!({"action": "set", "category": c, "path": path}))
        }),
        "browser.category.clear" => entry_mut(p, &path, cmd).and_then(|e| {
            if e.category.is_empty() {
                return Err(missing(format!("{path} carries no category")));
            }
            e.category.clear();
            Ok(json!({"action": "cleared", "category": "", "path": path}))
        }),
        "browser.collection_save" => {
            let name = s(a, "name").to_string();
            let mut q = a.clone();
            if let Some(o) = q.as_object_mut() {
                o.remove("name");
            }
            p.browse.collections.retain(|c| c.0 != name);
            p.browse.collections.push((name.clone(), q.clone()));
            Ok(json!({"name": name, "query": q}))
        }
        "browser.collection_remove" => {
            let name = s(a, "name").to_string();
            if !p.browse.collections.iter().any(|c| c.0 == name) {
                return Some(Err(missing(format!("no collection '{name}'"))));
            }
            p.browse.collections.retain(|c| c.0 != name);
            Ok(json!({"count": p.browse.collections.len(), "removed": name}))
        }
        "browser.load" => {
            let Some(e) = p.library.iter().find(|e| e.path == path).cloned() else { return Some(Err(missing(format!("browser.load: {path}: no such file")))) };
            if matches!(e.kind.as_str(), "project" | "midi") {
                return Some(Err(refused(format!("browser.load: {path}: project.open and project.import take a project or MIDI file"))));
            }
            let how = if s(a, "as") == "sample_track" { "sample_track" } else { "instrument" };
            let id = p.add_track(if how == "sample_track" { "sample" } else { "instrument" }, &e.name);
            p.modified = true;
            Ok(json!({"as": how, "kind": e.kind, "path": path, "track": id}))
        }
        // `plugin.open_file` is answered by `options.rs` (W9; wave-3 integration: one fake each).
        "plugin.organise" => organise(p, a),
        "track.set_role" => set_role(p, a).inspect(|_| p.modified = true),
        "view.crosshair" => {
            let cur = p.prefs.settings.get("ui/crosshair").is_some_and(|v| v.contains("true"));
            let on = a["enabled"].as_bool().unwrap_or(!cur);
            p.prefs.settings.insert("ui/crosshair".into(), format!("{{\"enabled\":{on}}}"));
            Ok(json!({"enabled": on}))
        }
        _ => return None,
    })
}

/// Undo or redo of a tag or category edit: each file's tags and category as the step's snapshot had them.
pub fn restore_tags(library: &mut [LibEntry], from: &[LibEntry]) {
    for e in library.iter_mut() {
        if let Some(o) = from.iter().find(|o| o.path == e.path) {
            e.tags = o.tags.clone();
            e.category = o.category.clone();
        }
    }
}
