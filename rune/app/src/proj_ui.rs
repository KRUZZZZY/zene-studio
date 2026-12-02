//! The dock's Project panel (wave 2, W5): the view chooser and the shared pieces (typed fields with
//! the system file dialog beside them, choice chips, check boxes, the confirmation strip, the result
//! line of a section's last run), the reads each view needs, and the Start, Versions and Settings
//! views. Media, interchange and reference are `proj_ui2.rs`; render, stems and scripts `proj_ui3.rs`.

use rune::{El, col, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk_ui::{btn, chip, column, note};
use crate::proj::*;
use crate::state::*;
use crate::surface::RunState;
use crate::theme::*;
use crate::ui::{button, label, on_cmd, section};

pub fn pc(c: ProjCmd) -> Command {
    Command::Proj(c)
}
pub fn act(a: &str, arg: &str) -> Command {
    pc(ProjCmd::Act(a.to_string(), arg.to_string()))
}

fn edit_field(s: &mut App) -> &mut rune::TextEdit {
    &mut s.proj.edit
}

/// A typed field: pressed, it is typed into; Enter keeps the text (settings and metadata apply it).
pub fn field(s: &App, t: &Theme, key: &str, name: &str, hint: &str, w: f32) -> El {
    if s.proj.editing.as_deref() == Some(key) {
        return crate::ui::entry(t, &format!("pedit-{key}"), name, w, &s.proj.edit, edit_field, |s, _| {
            let k = s.proj.editing.clone().unwrap_or_default();
            s.run(pc(ProjCmd::Submit(k)));
            s.proj.editing.is_none()
        });
    }
    let v = s.proj.text(key);
    let shown = if v.is_empty() { hint.to_string() } else { v.to_string() };
    let words = format!("{name}: {}", if v.is_empty() { "empty".to_string() } else { v.to_string() });
    on_cmd(button(t).key(format!("pf-{key}")).w(w).h(22.0).label(words.clone()).help(format!("{words}. Press to type")).child(label(shown, T_SMALL, if v.is_empty() { t.text_faint } else { t.text }).truncate()), pc(ProjCmd::Edit(Some((key.to_string(), v.to_string())))))
}

/// A path field and the system file dialog that fills it ("Browse...").
pub fn path_field(s: &App, t: &Theme, key: &str, name: &str, w: f32) -> El {
    row().gap(4.0).center_y().child(field(s, t, key, name, "type a full path, or Browse", w))
        .child(btn(t, format!("pb-{key}"), "Browse...", format!("{name}: choose with the system file dialog"), pc(ProjCmd::Browse(key.to_string()))))
}

/// A row of the engine's choices for `slot` (radio-like chips); `run` makes each an action.
pub fn chips(s: &App, t: &Theme, slot: &str, title: &str, values: &[String], current: Option<&str>, run: Option<&str>) -> El {
    let mut r = row().key(format!("pc-{slot}")).role("radiogroup").label(title.to_string()).w_full().flex_wrap().gap(3.0).center_y().child(label(format!("{title}:"), T_SMALL, t.text_dim));
    if values.is_empty() {
        return r.child(label("reading the engine's choices ...", T_SMALL, t.text_faint));
    }
    let lit = current.map(String::from).or_else(|| s.proj.choice(slot).map(String::from));
    for v in values {
        let on = lit.as_deref() == Some(v.as_str());
        let c = match run {
            Some(a) => act(a, v),
            None => pc(ProjCmd::Choose(slot.to_string(), v.clone())),
        };
        r = r.child(chip(t, format!("pc-{slot}-{v}"), v, format!("{title}: {v}"), on, c));
    }
    r
}

/// A check box in a list: `value` in the set `slot`.
pub fn check(s: &App, t: &Theme, slot: &str, value: &str, words: &str, toggle_act: &str) -> El {
    let on = s.proj.set(slot).iter().any(|v| v == value);
    let b = crate::ui::toggle(t, on, t.accent).key(format!("pk-{slot}-{value}")).role("checkbox").label(words.to_string()).help(words.to_string())
        .child(label(if on { "[x]" } else { "[ ]" }, T_SMALL, if on { t.on_accent } else { t.text_dim }));
    row().gap(6.0).center_y().w_full().child(on_cmd(b, act(toggle_act, value))).child(label(words.to_string(), T_SMALL, t.text).truncate().grow(1.0))
}

/// The engine's answer to read `cmd`, or why it failed, or that it is being read.
pub fn read<'a>(s: &'a App, cmd: &str, args: &Value) -> Result<&'a Value, String> {
    let v = s.engine.proj().ok_or(NO_PROJ.to_string())?;
    v.get(cmd, args).ok_or_else(|| v.failure(cmd, args).map_or("Reading the engine's answer ...".to_string(), |f| format!("The engine refused: {f}")))
}

/// A reply in a few words: its scalars and list sizes, the losses a format could not carry, a log.
pub fn summary(v: &Value) -> String {
    let Some(o) = v.as_object() else { return v.to_string() };
    let mut out: Vec<String> = Vec::new();
    for (k, x) in o {
        let w = match x {
            Value::String(s) if !s.is_empty() && s.len() < 120 => format!("{k}: {s}"),
            Value::Number(n) => format!("{k}: {n}"),
            Value::Bool(b) => format!("{k}: {}", if *b { "yes" } else { "no" }),
            Value::Array(a) if k == "log" => format!("log: {}", a.iter().filter_map(|l| l.as_str()).collect::<Vec<_>>().join(" / ")),
            Value::Array(a) if a.iter().all(|e| e.is_string()) && a.len() <= 6 => format!("{k}: {}", a.iter().filter_map(|l| l.as_str()).collect::<Vec<_>>().join(", ")),
            Value::Array(a) => format!("{k}: {} item(s)", a.len()),
            Value::Object(m) if k == "loss" => {
                let lost: Vec<String> = m.iter().filter(|(_, n)| n.as_i64().unwrap_or(0) > 0).map(|(n, c)| format!("{} {c}", n.replace('_', " "))).collect();
                format!("not carried: {}", if lost.is_empty() { "nothing".into() } else { lost.join(", ") })
            }
            _ => continue,
        };
        out.push(w);
        if out.len() >= 10 {
            break;
        }
    }
    out.join("; ")
}

/// The last run of `section` and its outcome (the engine's refusal in its own words).
pub fn outcome(s: &App, t: &Theme, sec: &str) -> El {
    let Some(seq) = s.proj.run_of(sec) else { return col() };
    let Some(r) = s.engine.surface().and_then(|v| v.runs.iter().find(|r| r.seq == seq)) else { return col() };
    let words = match &r.state {
        RunState::Done(v) => format!("{}: done. {}", crate::surface_model::title_of(&r.cmd), summary(v)),
        _ => r.sentence(),
    };
    let failed = matches!(r.state, RunState::Failed { .. });
    label(words.clone(), T_SMALL, if failed { t.mute } else { t.text_dim }).wrap().key(format!("pr-{sec}")).role("status").label(words)
}

/// The question asked before an act that cannot be taken back: Yes / No.
fn confirm(t: &Theme, q: &Confirm) -> El {
    row().key("proj-confirm").role("alertdialog").label(q.text.clone()).w_full().gap(8.0).padding(6.0).fill(t.bg).center_y()
        .child(label(q.text.clone(), T_SMALL, t.text).wrap().grow(1.0).min_w(0.0))
        .child(btn(t, "proj-confirm-no".into(), "No", "No: change nothing".into(), pc(ProjCmd::Confirm(false))))
        .child(btn(t, "proj-confirm-yes".into(), "Yes", "Yes: carry it out".into(), pc(ProjCmd::Confirm(true))))
}

/// The reads the shown view needs (none while the panel is hidden).
pub fn wants(s: &App) -> Vec<(String, Value)> {
    // W11: the Tools panel reads through the same link (one dock tab is shown at a time).
    if s.show_dock && s.dock_tab == DockTab::Tools && s.engine.proj().is_some() {
        return crate::ptools::wants(s);
    }
    if !s.show_dock || s.dock_tab != DockTab::Project || s.engine.proj().is_none() {
        return Vec::new();
    }
    let file = s.engine.file_info().and_then(|i| i.file).map(|f| f.display().to_string());
    let r = |c: &str, a: Value| (c.to_string(), a);
    let mut w = Vec::new();
    match s.proj.view() {
        ProjView::Start => w.extend([r("project.recent", json!({})), r("settings.get", json!({"key": "paths/workingdir"}))]),
        ProjView::Versions => {
            w.extend([r("project.alternatives", json!({}))]);
            if let Some(f) = &file {
                w.push(r("revisions.list", json!({"project": f})));
                if let Some(id) = s.proj.choice("ver.compare") {
                    w.push(r("revisions.compare", json!({"project": f, "a": id, "b": "live"})));
                }
            }
        }
        ProjView::Settings => w.extend([r("project.settings", json!({})), r("project.metadata", json!({})), r("project.undo_history", json!({}))]),
        ProjView::Media => crate::proj_ui2::media_wants(s, file.as_deref(), &mut w),
        ProjView::Exchange => crate::proj_ui2::exchange_wants(s, &mut w),
        ProjView::Reference => w.push(r("reference.get_state", json!({}))),
        ProjView::Render => w.extend([r("export.get_settings", json!({})), r("export.preset_list", json!({})), r("render.queue_list", json!({}))]),
        ProjView::Script => w.push(r("script.list", json!({}))),
    }
    w
}

pub fn side_text(s: &App) -> String {
    if s.engine.proj().is_none() {
        return NO_PROJ.into();
    }
    let file = s.engine.file_info().and_then(|i| i.file).map_or("never saved".to_string(), |f| f.display().to_string());
    format!("{}: {file}", s.proj.view().title())
}

pub fn view(s: &App, t: &Theme) -> El {
    let body = row().key("project-panel").role("region").label("Project").grow(1.0).min_h(0.0).w_full().gap(1.0).fill(t.line);
    if s.engine.proj().is_none() {
        return body.child(col().grow(1.0).padding(14.0).fill(t.panel).child(label(NO_PROJ, T_BODY, t.text_dim).wrap()));
    }
    let v = s.proj.view();
    let mut chooser = col().key("proj-chooser").role("radiogroup").label("Project view").w(112.0).h_full().padding(6.0).gap(3.0).fill(t.panel).scroll(rune::ScrollSpec { stick_bottom: false });
    for x in ProjView::ALL {
        chooser = chooser.child(chip(t, format!("proj-view-{}", x.id()), x.title(), format!("Show {}", x.title()), v == x, pc(ProjCmd::Show(Some(x)))));
    }
    let content = match v {
        ProjView::Start => start_view(s, t),
        ProjView::Versions => versions_view(s, t),
        ProjView::Settings => settings_view(s, t),
        ProjView::Media => crate::proj_ui2::media_view(s, t),
        ProjView::Exchange => crate::proj_ui2::exchange_view(s, t),
        ProjView::Reference => crate::proj_ui2::reference_view(s, t),
        ProjView::Render => crate::proj_ui3::render_view(s, t),
        ProjView::Script => crate::proj_ui3::script_view(s, t),
    };
    chooser = chooser.child(btn(t, "proj-refresh".into(), "Refresh", "Read the shown view again (files on disk can change without the engine saying so)".into(), pc(ProjCmd::Refresh)));
    let mut right = col().grow(1.0).min_w(0.0).h_full();
    if let Some(q) = &s.proj.confirm {
        right = right.child(confirm(t, q));
    }
    // A view wider than the dock (several columns at a large interface size) scrolls sideways; a
    // focused control is scrolled into view.
    body.child(chooser).child(right.child(row().key("proj-content").grow(1.0).min_h(0.0).w_full().gap(1.0).scroll_x().child(content)))
}

/// The `.mpt` files in the user's template folder (`<working dir>/templates`, the folder the Qt
/// Templates menu lists; the engine has no command that lists templates).
pub fn templates(s: &App) -> Vec<std::path::PathBuf> {
    let Ok(v) = read(s, "settings.get", &json!({"key": "paths/workingdir"})) else { return Vec::new() };
    let Some(dir) = v["value"].as_str().filter(|d| !d.is_empty()) else { return Vec::new() };
    let mut out: Vec<_> = std::fs::read_dir(std::path::Path::new(dir).join("templates")).into_iter().flatten().flatten().map(|e| e.path()).filter(|p| p.extension().and_then(|e| e.to_str()) == Some("mpt")).collect();
    out.sort();
    out
}

fn start_view(s: &App, t: &Theme) -> El {
    let cat = s.engine.surface().and_then(|v| v.catalog());
    let mut new = column(t, "start-col", "Start", Some(330.0))
        .child(btn(t, "start-new".into(), "New empty project", "New empty project (the default template)".into(), act("start.new", "")));
    let docs = choices(cat, "project.new_document", "type");
    let mut r = row().w_full().flex_wrap().gap(3.0).center_y().child(label("New document:", T_SMALL, t.text_dim));
    for d in &docs {
        r = r.child(btn(t, format!("start-doc-{d}"), d, format!("New {d} document from its template"), act("start.doc", d)));
    }
    new = new.child(r).child(section(t, "From a template"));
    let list = templates(s);
    if list.is_empty() {
        new = new.child(note(t, "No templates in your template folder yet (Save as Default Template writes one there)."));
    }
    for p in list.iter().take(8) {
        let n = p.file_stem().map(|x| x.to_string_lossy().into_owned()).unwrap_or_default();
        new = new.child(btn(t, format!("start-tmpl-{n}"), &n, format!("New project from the template {n}"), act("start.template", &p.display().to_string())));
    }
    new = new.child(path_field(s, t, "start.template", "Template file (.mpt)", 190.0)).child(btn(t, "start-from-template".into(), "New from this template", "New project from the template file typed above".into(), act("start.template", "")))
        .child(btn(t, "start-default-template".into(), "Save as default template...", "Save this project as the default template (asks first)".into(), act("start.default_template", ""))).child(outcome(s, t, "start"));
    let mut recent = column(t, "start-recent", "Recent", None).child(btn(t, "start-open".into(), "Open...", "Open a project file".into(), act("start.open", "")));
    match read(s, "project.recent", &json!({})) {
        Ok(v) => {
            let items = v["projects"].as_array().cloned().unwrap_or_default();
            if items.is_empty() {
                recent = recent.child(note(t, "No recent projects other than this one."));
            }
            for p in items.iter().take(10) {
                let i = p["index"].as_i64().unwrap_or(0);
                let words = format!("{}{}", p["path"].as_str().unwrap_or("?"), if p["exists"] == false { " (missing)" } else { "" });
                recent = recent.child(btn(t, format!("start-recent-{i}"), &words, format!("Open recent project {words}"), act("start.recent", &i.to_string())));
            }
        }
        Err(e) => recent = recent.child(note(t, e)),
    }
    let learn = column(t, "start-learn", "Learn", Some(220.0)).child(btn(t, "start-palette".into(), "Find any action", "Find any action: the command palette".into(), act("start.palette", "")))
        .child(note(t, "Every menu item is in the command palette with its shortcut."))
        // W10: Learn's keyboard-shortcuts page and the manual (its quick start guides).
        .child(crate::desk_ui::btn(t, "start-shortcuts".into(), "Keyboard shortcuts", "Every key, changed in Preferences".into(), Command::Prefs(crate::prefs_cmd::PrefsCmd::Open(crate::prefs::Page::Shortcuts))))
        .child(crate::desk_ui::btn(t, "start-manual".into(), "Quick start guides", "The manual's quick start guides".into(), Command::W10(crate::w10::W10Cmd::ManualAt("quickstart"))));
    row().grow(1.0).min_w(0.0).h_full().gap(1.0).child(new).child(recent).child(learn)
}

fn versions_view(s: &App, t: &Theme) -> El {
    let file = s.engine.file_info().and_then(|i| i.file);
    let mut revs = column(t, "ver-revisions", "Revisions of the saved file", None)
        .child(btn(t, "ver-save-version".into(), "Save as New Version", "Save as the next version of the file (name-01, -02, ...): that becomes the project's file".into(), act("ver.save_version", "")));
    let Some(f) = file else {
        return row().grow(1.0).h_full().child(revs.child(note(t, "The project has no file yet: save it once, then its revisions, versions and alternatives show here.")));
    };
    let fs = f.display().to_string();
    match read(s, "revisions.list", &json!({"project": fs})) {
        Ok(v) => {
            let list = v["revisions"].as_array().cloned().unwrap_or_default();
            if list.is_empty() {
                revs = revs.child(note(t, "No revisions yet: each save keeps the file it replaces (three are kept)."));
            }
            for x in &list {
                let id = x["id"].as_str().unwrap_or("").to_string();
                let words = format!("{id} ({}, {}, {})", x["source"].as_str().unwrap_or(""), x["timestamp"].as_str().unwrap_or(""), bytes(x["bytes"].as_i64().unwrap_or(-1)));
                revs = revs.child(row().key(format!("rev-{id}")).role("group").label(words.clone()).gap(4.0).center_y().w_full().child(label(words, T_SMALL, t.text).truncate().grow(1.0))
                    .child(btn(t, format!("rev-compare-{id}"), "Compare", format!("Compare {id} with the file now"), act("ver.compare", &id)))
                    .child(btn(t, format!("rev-restore-{id}"), "Restore...", format!("Put {id} back over the file (asks first)"), act("ver.restore", &id)))
                    .child(btn(t, format!("rev-reopen-{id}"), "Restore and reopen...", format!("Put {id} back over the file and reopen it, so the session is the revision (asks first)"), act("ver.restore_reopen", &id))));
            }
            if let Some(g) = v["git"]["reason"].as_str().filter(|_| v["git"]["in_repository"] == false) {
                revs = revs.child(note(t, format!("git: {g}")));
            }
        }
        Err(e) => revs = revs.child(note(t, e)),
    }
    if let Some(id) = s.proj.choice("ver.compare") {
        let words = match read(s, "revisions.compare", &json!({"project": fs, "a": id, "b": "live"})) {
            Ok(c) => compare_words(id, c),
            Err(e) => e,
        };
        revs = revs.child(label(words.clone(), T_SMALL, t.text_dim).wrap().key("ver-compare-result").role("status").label(words));
    }
    revs = revs.child(btn(t, "ver-reopen".into(), "Reopen the file", "Reopen the project's file (after a restore; asks about unsaved changes)".into(), act("ver.reopen", ""))).child(outcome(s, t, "ver"));
    let mut alts = column(t, "ver-alternatives", "Alternatives", Some(330.0));
    match read(s, "project.alternatives", &json!({})) {
        Ok(v) => {
            let active = v["active"].as_str().unwrap_or("main").to_string();
            alts = alts.child(label(format!("This session is: {active}"), T_SMALL, t.text_dim));
            if active != "main" {
                alts = alts.child(btn(t, "alt-main".into(), "Switch to main", "Switch back to the main file".into(), act("ver.alt_switch", "main")));
            }
            for a in v["alternatives"].as_array().into_iter().flatten() {
                let n = a["name"].as_str().unwrap_or("").to_string();
                let mut r = row().key(format!("alt-{n}")).role("group").label(format!("Alternative {n}")).gap(4.0).center_y().w_full().child(label(format!("{n}{}", if a["exists"] == false { " (file missing)" } else { "" }), T_SMALL, t.text).grow(1.0).truncate());
                if n != active {
                    r = r.child(btn(t, format!("alt-switch-{n}"), "Switch", format!("Switch to alternative {n}"), act("ver.alt_switch", &n)))
                        .child(btn(t, format!("alt-remove-{n}"), "Remove", format!("Take {n} off the list (its file stays)"), act("ver.alt_remove", &n)));
                }
                alts = alts.child(r);
            }
        }
        Err(e) => alts = alts.child(note(t, e)),
    }
    alts = alts.child(field(s, t, "ver.alt", "Alternative name", "name", 200.0)).child(btn(t, "alt-save".into(), "Keep as alternative", "Keep the session as it is now as the named alternative".into(), act("ver.alt_save", "")));
    row().grow(1.0).min_w(0.0).h_full().gap(1.0).child(revs).child(alts)
}

fn compare_words(id: &str, c: &Value) -> String {
    let cmp = &c["comparison"];
    if cmp["identical"] == true {
        return format!("{id} and the file now are byte-identical");
    }
    let tags: Vec<String> = cmp["differing_tags"].as_array().into_iter().flatten().take(6).map(|d| format!("{} {:+}", d["tag"].as_str().unwrap_or("?"), d["delta"].as_i64().unwrap_or(0))).collect();
    format!("{id} against the file now: {} element(s) differ in count, {:+} bytes; tags: {}", cmp["element_delta"].as_i64().unwrap_or(0), cmp["size_delta"].as_i64().unwrap_or(0), if tags.is_empty() { "none".into() } else { tags.join(", ") })
}

fn settings_view(s: &App, t: &Theme) -> El {
    let cat = s.engine.surface().and_then(|v| v.catalog());
    let mut set = column(t, "proj-settings", "Project settings", Some(380.0));
    match read(s, "project.settings", &json!({})) {
        Ok(v) => {
            for (k, name) in [("tempo", "Tempo (BPM)"), ("numerator", "Beats per bar"), ("denominator", "Beat unit"), ("master_volume", "Master volume (%)"), ("master_pitch", "Master pitch (semitones)")] {
                let cur = v[k].as_i64().map(|n| n.to_string()).unwrap_or_default();
                let (lo, hi) = range(cat, "project.settings", k);
                let rule = match (lo, hi) { (Some(a), Some(b)) => format!(" ({a} to {b})"), _ => String::new() };
                set = set.child(row().gap(6.0).center_y().child(label(format!("{name}{rule}"), T_SMALL, t.text_dim).w(200.0)).child(value_field(s, t, &format!("set.{k}"), name, &cur)));
            }
            set = set.child(chips(s, t, "pan_law", "Pan law", &choices(cat, "project.settings", "pan_law"), v["pan_law"].as_str(), Some("set.choose.pan_law")))
                .child(chips(s, t, "document_type", "Document type", &choices(cat, "project.settings", "document_type"), v["document_type"].as_str(), Some("set.choose.document_type")));
        }
        Err(e) => set = set.child(note(t, e)),
    }
    if let Ok(u) = read(s, "project.undo_history", &json!({})) {
        // The schema publishes no enumeration for `setting`; its description names on, off and default.
        let mut ch = choices(cat, "project.set_undo_history", "setting");
        if ch.is_empty() {
            ch = ["on", "off", "default"].map(String::from).to_vec();
        }
        set = set.child(chips(s, t, "undo_history", "Save undo history with the project", &ch, u["setting"].as_str(), Some("set.choose.undo_history")));
    }
    set = set.child(outcome(s, t, "set"));
    let mut meta = column(t, "proj-metadata", "Metadata", None);
    match read(s, "project.metadata", &json!({})) {
        Ok(v) => {
            for k in ["title", "artist", "album", "genre", "year", "composer", "copyright", "comment"] {
                let cur = v["metadata"][k].as_str().unwrap_or("");
                meta = meta.child(row().gap(6.0).center_y().child(label(k, T_SMALL, t.text_dim).w(80.0)).child(value_field(s, t, &format!("meta.{k}"), k, cur)));
            }
        }
        Err(e) => meta = meta.child(note(t, e)),
    }
    meta = meta.child(outcome(s, t, "meta"));
    row().grow(1.0).min_w(0.0).h_full().gap(1.0).child(set).child(meta)
}

/// A field that shows the engine's current value and applies a typed one.
fn value_field(s: &App, t: &Theme, key: &str, name: &str, cur: &str) -> El {
    if s.proj.editing.as_deref() == Some(key) {
        return field(s, t, key, name, "", 220.0);
    }
    let words = format!("{name}: {cur}");
    on_cmd(button(t).key(format!("pf-{key}")).w(220.0).h(22.0).label(words.clone()).help(format!("{words}. Press to type a new value")).child(label(if cur.is_empty() { "(empty)".to_string() } else { cur.to_string() }, T_SMALL, t.text).truncate()), pc(ProjCmd::Edit(Some((key.to_string(), cur.to_string())))))
}
