//! The fake engine's W5 commands (wave 2: files and projects, complete), answered as the real engine
//! answers them (measured on `0.4.0-alpha.8823+a400ea3`, probes in the W5 scratch folder): versions
//! and revisions, alternatives, settings and metadata, media (missing, relink, usage, cleanup,
//! collect), interchange (MIDI, DAWproject, AAF, MusicXML, tempo maps, tracks from another project),
//! the reference project, render extras (stems, sections, the queue), stems, scripts.
//!
//! Journalled project edits (settings, metadata, alternatives kept or removed, imports that are one
//! undo step, reference copies, range bounce) are `projects_edit.rs` and go through the fake's
//! snapshot journal like every edit. Commands here are session or FILE level: answered without a
//! journal step. Where the real engine journals a file-level act (relink, restoring a revision,
//! saving the default template), this fake does not: the real-engine test proves those steps.
//! Files are the fake's own JSON (`{"fake": "dawproject", ...}`), not the real formats: the real
//! formats are proven by the real-engine tests.

use std::path::{Path, PathBuf};

use serde_json::{Value, json};

use super::imp::State;
use super::project::FProject;

type Reply = Result<Value, (&'static str, String)>;

/// Project-level W5 state, kept inside the project (journalled and saved with it).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct FW5 {
    pub metadata: Vec<(String, String)>,
    pub master_volume: i64,
    pub master_pitch: i64,
    pub pan_law: String,
    pub doc_type: String,
    pub alternatives: Vec<String>,
    pub active: String,
    pub undo_history: String,
    /// The main file while the session is an alternative (`project.alternative_switch "main"` goes back to it).
    pub main: Option<PathBuf>,
    /// The reference project: (file, its tracks as (name, kind, clips as (name, length))). Interface
    /// state in the engine; carried across opens by `files.rs`.
    pub reference: Option<(PathBuf, Vec<(String, String, Vec<(String, i64)>)>)>,
}

impl FW5 {
    pub fn fresh() -> FW5 {
        FW5 { master_volume: 100, pan_law: "balance".into(), doc_type: "production".into(), active: "main".into(), undo_history: "default".into(), ..Default::default() }
    }
    pub fn to_json(&self) -> Value {
        json!({"metadata": self.metadata.iter().map(|(k, v)| json!([k, v])).collect::<Vec<_>>(), "master_volume": self.master_volume, "master_pitch": self.master_pitch, "pan_law": self.pan_law, "doc_type": self.doc_type, "alternatives": self.alternatives})
    }
    pub fn from_json(v: &Value) -> FW5 {
        let mut w = FW5::fresh();
        if v.is_null() {
            return w;
        }
        w.metadata = v["metadata"].as_array().into_iter().flatten().filter_map(|p| Some((p[0].as_str()?.to_string(), p[1].as_str()?.to_string()))).collect();
        w.master_volume = v["master_volume"].as_i64().unwrap_or(100);
        w.master_pitch = v["master_pitch"].as_i64().unwrap_or(0);
        w.pan_law = v["pan_law"].as_str().unwrap_or("balance").into();
        w.doc_type = v["doc_type"].as_str().unwrap_or("production").into();
        w.alternatives = v["alternatives"].as_array().into_iter().flatten().filter_map(|x| x.as_str().map(String::from)).collect();
        w
    }
    pub fn meta(&self, k: &str) -> String {
        self.metadata.iter().find(|m| m.0 == k).map(|m| m.1.clone()).unwrap_or_default()
    }
}

/// Session-level W5 state (not project state): the template folder and the render queue.
#[derive(Debug, Default)]
pub struct FW5Session {
    pub workdir: Option<PathBuf>,
    pub queue: Vec<Value>,
    pub next_job: i64,
}

pub fn err(kind: &'static str, m: impl Into<String>) -> (&'static str, String) {
    (kind, m.into())
}

fn path_arg(a: &Value, k: &str) -> Result<PathBuf, (&'static str, String)> {
    a[k].as_str().filter(|p| !p.is_empty()).map(PathBuf::from).ok_or(err("invalid_args", format!("args: missing required property '{k}'")))
}

/// A fake interchange file: `{"fake": kind, ...}`.
pub fn read_fake(p: &Path, kind: &str) -> Result<Value, (&'static str, String)> {
    let text = std::fs::read_to_string(p).map_err(|_| err("not_found", format!("cannot read '{}'", p.display())))?;
    let v: Value = serde_json::from_str(&text).map_err(|_| err("refused", format!("'{}' is not a {kind} file", p.display())))?;
    if v["fake"] != kind {
        return Err(err("refused", format!("'{}' is not a {kind} file", p.display())));
    }
    Ok(v)
}

fn write_fake(p: &Path, v: Value, overwrite: bool) -> Result<u64, (&'static str, String)> {
    if p.exists() && !overwrite {
        return Err(err("refused", format!("'{}' exists: pass overwrite: true to replace it", p.display())));
    }
    let text = v.to_string();
    std::fs::write(p, &text).map_err(|e| err("io", format!("could not write '{}': {e}", p.display())))?;
    Ok(text.len() as u64)
}

fn rev_paths(file: &Path) -> Vec<(String, PathBuf)> {
    (0..3).map(|i| (format!("rev{i}"), PathBuf::from(format!("{}.rev{i}", file.display())))).filter(|(_, p)| p.exists()).collect()
}

/// Rotate the keep-3 revision set before `file` is replaced (as `project.save` does).
pub fn rotate(file: &Path) {
    if !file.exists() {
        return;
    }
    let r = |i: u32| PathBuf::from(format!("{}.rev{i}", file.display()));
    let _ = std::fs::rename(r(1), r(2));
    let _ = std::fs::rename(r(0), r(1));
    let _ = std::fs::copy(file, r(0));
}

fn rev_json(id: &str, p: &Path) -> Value {
    let bytes = std::fs::metadata(p).map_or(-1, |m| m.len() as i64);
    json!({"id": id, "source": if id == "live" { "project" } else { "rotation" }, "path": p.display().to_string(), "bytes": bytes, "sha256": crate::media::sha256_file(p).unwrap_or_default(), "timestamp": "2026-11-29T00:00:00Z"})
}

fn ref_json(w: &FW5) -> Value {
    match &w.reference {
        None => json!({"open": false}),
        Some((p, tracks)) => json!({"open": true, "path": p.display().to_string(), "stale": false, "channels": [{"index": 0, "name": "Master", "devices": []}],
            "tracks": tracks.iter().enumerate().map(|(i, (n, k, clips))| json!({"index": i, "name": n, "type": k, "devices": [], "clips": clips.iter().enumerate().map(|(j, (cn, len))| json!({"index": j, "kind": "midiclip", "name": cn, "length": len, "position": 0})).collect::<Vec<_>>()})).collect::<Vec<_>>()}),
    }
}

fn kind_number(k: &str) -> i64 {
    match k {
        "instrument" => 0,
        "pattern" => 1,
        "sample" => 2,
        "automation" => 5,
        _ => 6,
    }
}

/// Session and file level W5 commands. `Some((reply, announce))`: `announce` says the engine sends a
/// `project_changed` edit event for it although it records no step (measured).
pub fn handle(st: &mut State, cmd: &str, a: &Value) -> Option<(Reply, bool)> {
    let r = match cmd {
        "settings.get" if a["key"] == "paths/workingdir" => Ok(match &st.w5.workdir {
            Some(d) => json!({"key": "paths/workingdir", "present": true, "value": format!("{}/", d.display())}),
            None => json!({"key": "paths/workingdir", "present": false, "value": ""}),
        }),
        "project.settings" if a.as_object().is_none_or(|o| o.is_empty()) => Ok(settings_json(&st.project)),
        "project.metadata" if a.as_object().is_none_or(|o| o.is_empty()) => Ok(meta_json(&st.project.w5)),
        "project.undo_history" => Ok(json!({"setting": st.project.w5.undo_history, "enabled": st.project.w5.undo_history == "on", "default_enabled": false, "max_steps": 20})),
        "project.set_undo_history" => match a["setting"].as_str() {
            Some(s @ ("on" | "off" | "default")) => {
                st.project.w5.undo_history = s.into();
                return Some((Ok(json!({"setting": s, "enabled": s == "on"})), true));
            }
            _ => Err(err("invalid_args", "args: property 'setting' must be one of on, off, default")),
        },
        "project.alternatives" => Ok(json!({"active": st.project.w5.active, "main": st.project.file.as_ref().map(|f| f.display().to_string()).unwrap_or_default(),
            "alternatives": st.project.w5.alternatives.iter().map(|n| json!({"name": n, "active": *n == st.project.w5.active, "exists": true, "file": alt_file(&st.project, n).map(|f| f.display().to_string()).unwrap_or_default()})).collect::<Vec<_>>()})),
        "revisions.list" => revisions(st, a),
        "revisions.compare" => compare(st, a),
        "revisions.restore" => return Some(announced(restore(st, a))),
        "project.relink" if a["dry_run"] != true => return Some(announced(relink(st, a))),
        "project.relink" => relink(st, a),
        "project.media_usage" => media_usage(st, a),
        "project.media_cleanup" => media_cleanup(st, a),
        "project.collect_media" => collect(st, a),
        "project.import" => return Some(announced(import(st, a))),
        "project.import_tracks" if a["list"] == true => path_arg(a, "path").and_then(|p| FProject::load(&p).map_err(|_| err("refused", format!("'{}' could not be read", p.display()))))
            .map(|p| json!({"tracks": p.tracks.iter().enumerate().map(|(i, t)| json!({"index": i, "name": t.name, "type": kind_number(&t.kind)})).collect::<Vec<_>>()})),
        "project.export_midi" => path_arg(a, "path").and_then(|p| write_fake(&p, json!({"fake": "midi", "tracks": st.project.track_names(), "tempo": st.project.tempo}), true).map(|b| json!({"bytes": b, "path": p.display().to_string()}))),
        // The tempo map's MIDI file is W8's fake (`arrange.rs` keeps what it "wrote" by path); read back here.
        "interchange.smf_read" => path_arg(a, "path").and_then(|p| st.project.arr.smf.get(p.to_string_lossy().as_ref()).cloned().ok_or(err("not_found", format!("cannot read the MIDI file '{}'", p.display()))))
            .map(|evs| json!({"event_count": evs.len(), "events": evs.iter().map(|(t, b, n, d)| json!({"tick": t, "bpm": b, "numerator": n, "denominator": d})).collect::<Vec<_>>(), "importable": true, "importability_error": "", "rounded_events": 0})),
        "dawproject.export" => path_arg(a, "path").and_then(|p| write_fake(&p, json!({"fake": "dawproject", "tracks": st.project.track_names(), "tempo": st.project.tempo}), a["overwrite"] == true)
            .map(|b| json!({"bytes": b, "format_version": "1.0", "clip_count": st.project.clips.len(), "loss": {"audio_clips_skipped": st.project.clips.iter().filter(|c| c.kind == "audio").count(), "pan_not_written": 0}}))),
        "dawproject.read" => path_arg(a, "path").and_then(|p| read_fake(&p, "dawproject")).map(|v| json!({"format_version": "1.0", "application_name": "Zene Studio", "application_version": "fake-1", "clip_count": 0, "mixer_channel_count": 1,
            "model": {"tracks": v["tracks"]}, "loss": {"audio_clips_skipped": 0}})),
        "clip.export_musicxml" => {
            let clip = a["clip"].as_str().unwrap_or("");
            match st.project.clips.iter().find(|c| c.id == clip) {
                None => Err(err("not_found", format!("no clip '{clip}'"))),
                Some(_) => path_arg(a, "path").and_then(|p| write_fake(&p, json!({"fake": "musicxml", "clip": clip}), true)).map(|_| json!({"clip": clip, "notes": st.project.notes.iter().filter(|n| n.clip == clip).count(), "path": a["path"]})),
            }
        }
        "interchange.aaf_convention" => Ok(json!({"available": true, "formats_read": ["aaf"], "library": "LibAAF", "omf_supported": false})),
        "interchange.aaf_read" => path_arg(a, "path").and_then(|p| read_fake(&p, "aaf")).map(|v| json!({"composition_name": "fake", "product_name": "fake", "track_count": v["tracks"].as_array().map_or(0, Vec::len), "clip_count": v["tracks"].as_array().map_or(0, Vec::len), "marker_count": 0, "embedded_media": 0, "missing_media": v["missing"], "loss": {}})),
        "reference.open" => {
            let p = match path_arg(a, "path") {
                Ok(p) => p,
                Err(e) => return Some((Err(e), false)),
            };
            match FProject::load(&p) {
                Ok(r) => {
                    let tracks = r.tracks.iter().map(|t| (t.name.clone(), t.kind.clone(), Vec::new())).collect();
                    st.project.w5.reference = Some((p, tracks));
                    Ok(ref_json(&st.project.w5))
                }
                Err(_) => Err(err("refused", format!("'{}' could not be read as a project", p.display()))),
            }
        }
        "reference.get_state" => Ok(ref_json(&st.project.w5)),
        "reference.close" => {
            st.project.w5.reference = None;
            Ok(json!({"open": false}))
        }
        _ => return super::projects_jobs::handle(st, cmd, a),
    };
    Some((r, false))
}

/// A reply the engine announces with a `project_changed` event when it succeeds.
fn announced(r: Reply) -> (Reply, bool) {
    let ok = r.is_ok();
    (r, ok)
}

fn settings_json(p: &FProject) -> Value {
    json!({"tempo": p.tempo, "numerator": p.arr.sig.0, "denominator": p.arr.sig.1, "master_volume": p.w5.master_volume, "master_pitch": p.w5.master_pitch, "pan_law": p.w5.pan_law, "document_type": p.w5.doc_type, "file": p.file.as_ref().map(|f| f.display().to_string()).unwrap_or_default()})
}

pub fn settings_reply(p: &FProject) -> Value {
    settings_json(p)
}

fn meta_json(w: &FW5) -> Value {
    let m: serde_json::Map<String, Value> = ["album", "artist", "comment", "composer", "copyright", "genre", "title", "year"].iter().map(|k| (k.to_string(), json!(w.meta(k)))).collect();
    json!({"document_type": w.doc_type, "metadata": m})
}

pub fn meta_reply(w: &FW5) -> Value {
    meta_json(w)
}

pub fn alt_file(p: &FProject, name: &str) -> Option<PathBuf> {
    let f = p.file.as_ref()?;
    let stem = f.file_stem()?.to_string_lossy().into_owned();
    Some(f.with_file_name(format!("{stem}-alternatives")).join(format!("{name}.mmp")))
}

fn file_of(st: &State, a: &Value) -> Result<PathBuf, (&'static str, String)> {
    a["project"].as_str().filter(|p| !p.is_empty()).map(PathBuf::from).or_else(|| st.project.file.clone()).ok_or(err("invalid_args", "the session has no project file: pass 'project'"))
}

fn revisions(st: &State, a: &Value) -> Reply {
    let f = file_of(st, a)?;
    let list: Vec<Value> = rev_paths(&f).iter().map(|(id, p)| rev_json(id, p)).collect();
    Ok(json!({"count": list.len(), "file": f.display().to_string(), "revisions": list, "git": {"in_repository": false, "reason": "not a repository"}}))
}

fn compare(st: &State, a: &Value) -> Reply {
    let f = file_of(st, a)?;
    let side = |id: &str| -> Result<PathBuf, (&'static str, String)> {
        if id == "live" { Ok(f.clone()) } else { rev_paths(&f).into_iter().find(|r| r.0 == id).map(|r| r.1).ok_or(err("not_found", format!("no revision '{id}'"))) }
    };
    let (ida, idb) = (a["a"].as_str().unwrap_or(""), a["b"].as_str().unwrap_or("live"));
    let (pa, pb) = (side(ida)?, side(idb)?);
    let (ba, bb) = (std::fs::read(&pa).unwrap_or_default(), std::fs::read(&pb).unwrap_or_default());
    Ok(json!({"a": rev_json(ida, &pa), "b": rev_json(idb, &pb), "file": f.display().to_string(),
        "comparison": {"identical": ba == bb, "size_delta": bb.len() as i64 - ba.len() as i64, "element_delta": 0, "differing_tags": [], "readable": true}}))
}

fn restore(st: &mut State, a: &Value) -> Result<Value, (&'static str, String)> {
    let f = file_of(st, a)?;
    let id = a["id"].as_str().unwrap_or("");
    let src = rev_paths(&f).into_iter().find(|r| r.0 == id).map(|r| r.1).ok_or(err("not_found", format!("no revision '{id}' of {}", f.display())))?;
    let bytes = std::fs::read(&src).map_err(|e| err("io", e.to_string()))?;
    rotate(&f);
    std::fs::write(&f, &bytes).map_err(|e| err("io", e.to_string()))?;
    let mut r = json!({"restored": true, "id": id, "file": f.display().to_string(), "bytes": bytes.len(), "reloaded": false});
    // As the engine: `reload` reopens the project that is open; any other file is restored, and the reply says why no session was.
    if a["reload"] == true && st.project.file.as_deref() == Some(f.as_path()) {
        super::files::reopen_restored(st, &f)?;
        r["reloaded"] = json!(true);
        r["checkpoint"] = json!({"taken": true, "undoable": true, "note": ""});
    } else if a["reload"] == true {
        r["reload_note"] = json!("the file restored is not the project open in this session, so there was no session to reload");
    }
    Ok(r)
}

/// The file half of undoing or redoing a `revisions.restore`: either way the other file is revision 0.
pub fn swap_with_rev0(file: &Path) {
    if let Ok(bytes) = std::fs::read(format!("{}.rev0", file.display())) {
        rotate(file);
        let _ = std::fs::write(file, bytes);
    }
}

fn relink(st: &mut State, a: &Value) -> Reply {
    let (from, to) = (a["from"].as_str().unwrap_or(""), a["to"].as_str().unwrap_or(""));
    if !Path::new(to).exists() {
        return Err(err("not_found", format!("no such file to relink to: {to}")));
    }
    if !st.missing.iter().any(|m| m == from) {
        return Err(err("not_found", format!("no reference '{from}' in the project")));
    }
    let dry = a["dry_run"] == true;
    if !dry {
        st.missing.retain(|m| m != from);
    }
    Ok(json!({"before": [from], "after": [to], "replaced": 1, "dry_run": dry, "stored_value": to, "file": file_of(st, a)?.display().to_string()}))
}

/// The files of the project's managed media folder and what references them.
fn media_files(st: &State, f: &Path, dir: &str) -> (PathBuf, Vec<Value>) {
    let media = f.parent().unwrap_or(Path::new("/")).join(dir);
    let used: Vec<String> = st.project.clips.iter().filter_map(|c| c.path.clone()).collect();
    let mut files: Vec<Value> = used.iter().map(|p| {
        let ext = !Path::new(p).starts_with(&media);
        json!({"name": Path::new(p).file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default(), "path": p, "state": if ext { "external" } else { "used" }, "usage_count": 1, "cleanup_candidate": false, "exists": Path::new(p).exists(), "external": ext, "missing": !Path::new(p).exists()})
    }).collect();
    let mut on_disk: Vec<PathBuf> = std::fs::read_dir(&media).into_iter().flatten().flatten().map(|e| e.path()).filter(|p| p.is_file()).collect();
    on_disk.sort();
    for p in on_disk.iter().filter(|p| !used.contains(&p.display().to_string())) {
        files.push(json!({"name": p.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default(), "path": p.display().to_string(), "state": "unused", "usage_count": 0, "cleanup_candidate": true, "exists": true, "external": false, "missing": false}));
    }
    (media, files)
}

fn media_usage(st: &State, a: &Value) -> Reply {
    let f = file_of(st, a)?;
    let (media, files) = media_files(st, &f, a["dir"].as_str().unwrap_or("media"));
    let unused: Vec<Value> = files.iter().filter(|x| x["cleanup_candidate"] == true).cloned().collect();
    Ok(json!({"file": f.display().to_string(), "media_dir": media.display().to_string(), "file_count": files.len(), "external_count": files.iter().filter(|x| x["external"] == true).count(), "unused_count": unused.len(), "unused": unused, "files": files, "missing_count": 0}))
}

fn media_cleanup(st: &State, a: &Value) -> Reply {
    let f = file_of(st, a)?;
    let (dry, confirm) = (a["dry_run"] == true, a["confirm"] == true);
    if !dry && !confirm {
        return Err(err("refused", "removing media is irreversible: show the paths to a human, then pass confirm: true (or pass dry_run: true to preview what would be removed)"));
    }
    let (_, files) = media_files(st, &f, a["dir"].as_str().unwrap_or("media"));
    let (mut removed, mut refused) = (Vec::new(), Vec::new());
    for p in a["paths"].as_array().into_iter().flatten().filter_map(|p| p.as_str()) {
        if files.iter().any(|x| x["path"] == p && x["cleanup_candidate"] == true) {
            if !dry {
                let _ = std::fs::remove_file(p);
            }
            let mut done = json!({"path": p});
            done[if dry { "would_remove" } else { "removed" }] = json!(true);
            removed.push(done);
        } else {
            refused.push(json!({"path": p, "reason": "not an unused file of the media folder"}));
        }
    }
    Ok(json!({"dry_run": dry, "removed": removed, "refused": refused, "file": f.display().to_string()}))
}

fn collect(st: &mut State, a: &Value) -> Reply {
    let f = file_of(st, a)?;
    let media = f.parent().unwrap_or(Path::new("/")).join(a["dir"].as_str().unwrap_or("media"));
    let _ = std::fs::create_dir_all(&media);
    let mut copied = Vec::new();
    for c in st.project.clips.iter_mut() {
        let Some(p) = c.path.clone().filter(|p| !Path::new(p).starts_with(&media) && Path::new(p).exists()) else { continue };
        let to = media.join(Path::new(&p).file_name().unwrap_or_default());
        if std::fs::copy(&p, &to).is_ok() {
            copied.push(json!({"from": p, "to": to.display().to_string()}));
            c.path = Some(to.display().to_string());
        }
    }
    Ok(json!({"copied": copied, "dir": media.display().to_string(), "failed": [], "missing": st.missing.len(), "project": f.display().to_string()}))
}

fn import(st: &mut State, a: &Value) -> Reply {
    let p = path_arg(a, "path")?;
    let ext = p.extension().and_then(|e| e.to_str()).unwrap_or("").to_lowercase();
    if !matches!(ext.as_str(), "mid" | "midi" | "kar" | "h2song") || !p.exists() {
        return Err(err("refused", format!("no import filter in this build takes '{}' (MIDI sequences and Hydrogen songs are the formats it reads)", p.display())));
    }
    let names: Vec<String> = read_fake(&p, "midi").ok().and_then(|v| v["tracks"].as_array().map(|t| t.iter().filter_map(|x| x.as_str().map(String::from)).collect())).unwrap_or_else(|| vec!["Imported".into()]);
    for n in &names {
        st.project.add_track("instrument", n);
    }
    st.project.modified = true;
    Ok(json!({"path": p.display().to_string(), "tracks_added": names.len(), "track_count": st.project.tracks.len()}))
}
