//! The Project Tools lists (wave 3, W11): the Qt app's "list of things, act on one" surfaces
//! (`CommandListDialog` with the specs of `src/gui/CommandLists.cpp`) as data, the same list
//! command, columns, summary fields, row actions and the buttons under the list. Each row action is
//! a registered engine command with the row's fields as arguments; an action that asks goes
//! through the command's form with those fields filled in; one that cannot be taken back asks first.
//! Pure: the views are `ptools_ui.rs`, the runs `ptools_run.rs`.

use serde_json::{Value, json};

/// An action on the selected row: `cmd` with `fixed` (JSON text) plus each `(argument, row field)`.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct RowAct {
    pub label: &'static str,
    pub cmd: &'static str,
    pub from_row: &'static [(&'static str, &'static str)],
    pub fixed: &'static str,
    /// Through the command's form, the row's fields filled in.
    pub ask: bool,
    /// Asked first, naming the row (it cannot be taken back, or it replaces the session).
    pub confirm: bool,
    /// The reply is the point (a comparison, a report): it is shown in the results.
    pub show: bool,
}

/// A button under the list that is not about one row (Add, Collect, Rescan ...).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Extra {
    pub label: &'static str,
    pub cmd: &'static str,
    pub fixed: &'static str,
    pub ask: bool,
    pub confirm: bool,
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct ListSpec {
    pub id: &'static str,
    pub title: &'static str,
    pub list: &'static str,
    /// The list command's arguments (JSON); `"$file"` is the project's saved file.
    pub args: &'static str,
    /// A list argument a find field sets (the clip list's `name`); otherwise the find field filters
    /// the rows shown.
    pub filter_arg: Option<&'static str>,
    pub key: &'static str,
    /// Rows one level down: under each item, each of these keys' arrays (or one object), each row
    /// carrying its parent's `id`/`label` fields as `parent_id`/`parent_label`.
    pub nested: &'static [&'static str],
    pub columns: &'static [&'static str],
    pub summary: &'static [&'static str],
    pub actions: &'static [RowAct],
    pub extras: &'static [Extra],
}

const fn a(label: &'static str, cmd: &'static str, from_row: &'static [(&'static str, &'static str)], fixed: &'static str) -> RowAct {
    RowAct { label, cmd, from_row, fixed, ask: false, confirm: false, show: false }
}
const fn ask(mut r: RowAct) -> RowAct {
    r.ask = true;
    r
}
const fn sure(mut r: RowAct) -> RowAct {
    r.confirm = true;
    r
}
const fn show(mut r: RowAct) -> RowAct {
    r.show = true;
    r
}
const fn x(label: &'static str, cmd: &'static str, fixed: &'static str, ask: bool) -> Extra {
    Extra { label, cmd, fixed, ask, confirm: false }
}
const fn xsure(mut e: Extra) -> Extra {
    e.confirm = true;
    e
}
const fn spec(id: &'static str, title: &'static str, list: &'static str, key: &'static str, columns: &'static [&'static str]) -> ListSpec {
    ListSpec { id, title, list, args: "{}", filter_arg: None, key, nested: &[], columns, summary: &[], actions: &[], extras: &[] }
}

const ID: &[(&str, &str)] = &[("id", "id")];
const DEVICE: &[(&str, &str)] = &[("device", "id")];
const PATH: &[(&str, &str)] = &[("path", "path")];
const GROUP: &[(&str, &str)] = &[("group", "id")];
const NAME: &[(&str, &str)] = &[("name", "name")];
const SONG: &[(&str, &str)] = &[("song", "song")];
const CLIP: &[(&str, &str)] = &[("clip", "clip")];
const TRACK: &[(&str, &str)] = &[("track", "track")];
const JOB: &[(&str, &str)] = &[("job", "job")];
const SECTION: &[(&str, &str)] = &[("section", "section")];
const HOSTED: &[(&str, &str)] = &[("target", "target"), ("plugin", "device")];

/// Every list, in the Project Tools menu's order (`ShellCommandMenus::populateProject` and
/// `LibraryCommandMenus::populateProject`), then the crash reports (Help > Crash Reports in Qt).
pub static LISTS: &[ListSpec] = &[
    ListSpec { args: r#"{"project":"$file","include_git":true}"#, summary: &["file", "count"],
        actions: &[sure(a("Restore", "revisions.restore", ID, r#"{"project":"$file"}"#)), show(a("Compare With Now", "revisions.compare", &[("a", "id")], r#"{"project":"$file","b":"live"}"#))],
        ..spec("revisions", "Revisions", "revisions.list", "revisions", &["id", "source", "timestamp", "bytes"]) },
    ListSpec { filter_arg: Some("name"), summary: &["count"], actions: &[a("Select", "clip.select", CLIP, "{}"), sure(a("Delete", "clip.delete", CLIP, "{}"))],
        ..spec("clips", "Clip List", "clip.list", "clips", &["name", "track_name", "start", "length", "kind"]) },
    ListSpec { actions: &[a("Select", "section.select", SECTION, "{}"), ask(a("Edit...", "section.set", SECTION, "{}")), sure(a("Remove", "section.remove", SECTION, "{}"))], extras: &[x("Add...", "section.add", "{}", true)],
        ..spec("sections", "Sections", "section.list", "sections", &["name", "start", "end", "color"]) },
    ListSpec { args: r#"{"project":"$file"}"#, summary: &["file", "missing_count", "present_count", "reference_count"],
        actions: &[ask(a("Relink...", "project.relink", &[("from", "raw")], r#"{"project":"$file"}"#))], extras: &[x("Collect Media...", "project.collect_media", r#"{"project":"$file"}"#, true)],
        ..spec("files", "Project Files", "project.missing_assets", "references", &["tag", "raw", "resolved", "exists", "missing"]) },
    ListSpec { nested: &["instrument", "devices"], summary: &["separate_process_count", "refused_count"],
        actions: &[a("Bypass", "plugin.bypass", HOSTED, r#"{"bypass":true}"#), a("Switch On", "plugin.bypass", HOSTED, r#"{"bypass":false}"#), a("Open Editor", "plugin.editor_open", HOSTED, "{}"), a("Restart Host", "oop.restart", HOSTED, "{}"), sure(a("Remove", "plugin.unload", HOSTED, "{}"))],
        ..spec("plugins", "Plug-ins in Project", "oop.get_state", "chains", &["label", "kind", "target", "device", "plugin"]) },
    ListSpec { actions: &[a("Add to Favourites", "plugin.organise", DEVICE, r#"{"favourite":true}"#), a("Remove from Favourites", "plugin.organise", DEVICE, r#"{"favourite":false}"#),
            a("Hide", "plugin.organise", DEVICE, r#"{"hidden":true}"#), a("Show", "plugin.organise", DEVICE, r#"{"hidden":false}"#), ask(a("Move to Folder...", "plugin.organise", DEVICE, "{}"))],
        extras: &[x("Rescan", "plugin.scan_start", "{}", false), x("Scan Progress", "plugin.scan_status", "{}", false), x("Cancel Scan", "plugin.scan_cancel", "{}", false),
            x("Plug-in Folders", "plugin.paths_get", "{}", false), x("Set Folders...", "plugin.paths_set", "{}", true), x("Organised Plug-ins", "plugin.organisation", "{}", false)],
        ..spec("manager", "Plug-in Manager", "plugin.list", "devices", &["display_name", "format", "kind", "vendor", "loadable", "id"]) },
    ListSpec { summary: &["count", "load_failed_count"], actions: &[ask(a("Quarantine...", "plugin.scan_cache_quarantine_add", PATH, "{}")), a("Release", "plugin.scan_cache_quarantine_remove", PATH, "{}")],
        extras: &[x("Rescan", "plugin.scan_start", "{}", false), x("Scan Progress", "plugin.scan_status", "{}", false), x("Cancel Scan", "plugin.scan_cancel", "{}", false)],
        ..spec("modules", "Plug-in Modules", "plugin.scan_cache_list", "entries", &["path", "status", "name", "author", "error"]) },
    ListSpec { actions: &[ask(a("Rename...", "vca.rename", GROUP, "{}")), sure(a("Remove", "vca.remove", GROUP, "{}")), ask(a("Add Track to Edit Set...", "vca.track_add", GROUP, "{}")),
            ask(a("Remove Track from Edit Set...", "vca.track_remove", GROUP, "{}")), a("Phase Lock On", "vca.set_phase_lock", GROUP, r#"{"locked":true}"#), a("Phase Lock Off", "vca.set_phase_lock", GROUP, r#"{"locked":false}"#)],
        extras: &[x("New Group...", "vca.create", "{}", true)],
        ..spec("groups", "Groups", "vca.list", "groups", &["id", "name", "gain", "muted", "soloed", "member_count"]) },
    ListSpec { summary: &["count", "max_grooves"], actions: &[ask(a("Rename...", "groove.rename", NAME, "{}")), sure(a("Remove", "groove.remove", NAME, "{}"))], extras: &[x("New Groove...", "groove.set", "{}", true)],
        ..spec("grooves", "Grooves", "groove.list", "templates", &["name", "length_ticks", "step_ticks", "slot_count"]) },
    ListSpec { summary: &["count", "document_type"],
        actions: &[ask(a("Edit...", "mastering.song_set", SONG, "{}")), a("Move to Top", "mastering.song_move", SONG, r#"{"to":0}"#), a("Move to Bottom", "mastering.song_move", SONG, r#"{"to":511}"#),
            ask(a("Move to Position...", "mastering.song_move", SONG, "{}")), sure(a("Remove", "mastering.song_remove", SONG, "{}"))],
        extras: &[x("Add Song...", "mastering.song_add", "{}", true)],
        ..spec("release", "Mastering Release", "mastering.sequence_list", "songs", &["index", "title", "processing", "fade_in_ms", "fade_out_ms", "gap_ms", "source"]) },
    spec("report", "Mastering Report", "mastering.get_state", "candidates", &["name", "genre", "delivery_target", "loudness_pass", "true_peak_pass", "file", "metrics"]),
    ListSpec { summary: &["previous_run_exited_cleanly", "safe_start", "skip_enabled", "skipped_count", "note"],
        extras: &[x("Acknowledge", "safestart.acknowledge", "{}", false), x("Skip Plug-ins Next Start", "safestart.set_skip", r#"{"enabled":true}"#, false),
            x("Load Plug-ins Next Start", "safestart.set_skip", r#"{"enabled":false}"#, false), xsure(x("Clear", "safestart.clear", "{}", false))],
        ..spec("safestart", "Safe Start", "safestart.get_state", "skipped", &["plugin", "file", "reason"]) },
    ListSpec { actions: &[a("Unlock", "track.set_locked", TRACK, r#"{"locked":false}"#)], ..spec("locked_tracks", "Locked Tracks", "project.locks", "tracks", &["name", "track"]) },
    ListSpec { actions: &[a("Unlock", "clip.set_locked", CLIP, r#"{"locked":false}"#)], ..spec("locked_clips", "Locked Clips", "project.locks", "clips", &["clip", "track"]) },
    ListSpec { summary: &["open", "running", "limit"], actions: &[a("Cancel", "render.queue_cancel", JOB, "{}"), show(a("Report", "render.queue_report", JOB, "{}"))],
        extras: &[x("Queue a Render...", "render.queue_add", "{}", true), x("Convert Files...", "render.convert", "{}", true), x("Clear Finished", "render.queue_clear", "{}", false)],
        ..spec("queue", "Render Queue", "render.queue_list", "jobs", &["job", "kind", "state", "out", "error"]) },
    ListSpec { summary: &["count"], actions: &[a("Cancel", "app.task_cancel", ID, "{}")], ..spec("tasks", "Background Tasks", "app.tasks", "tasks", &["kind", "state", "label", "progress"]) },
    ListSpec { summary: &["count"], actions: &[a("Render Again", "project.subproject_refresh", TRACK, "{}"), sure(a("Open Its Project", "project.open", PATH, "{}"))],
        extras: &[x("Add Subproject...", "project.subproject_add", "{}", true)],
        ..spec("subprojects", "Subprojects", "project.subprojects", "subprojects", &["track", "path", "stale", "exists"]) },
    ListSpec { summary: &["main", "active"], actions: &[sure(a("Switch To", "project.alternative_switch", NAME, "{}")), sure(a("Remove From List", "project.alternative_remove", NAME, "{}"))],
        extras: &[x("Keep the Session as an Alternative...", "project.alternative_save", "{}", true), x("Back to the Main File", "project.alternative_switch", r#"{"name":"main"}"#, false)],
        ..spec("alternatives", "Alternatives", "project.alternatives", "alternatives", &["name", "active", "exists", "file"]) },
    ListSpec { summary: &["count", "limit"],
        actions: &[a("Recall", "mixer.snapshot_recall", NAME, "{}"), a("Recall Faders Only", "mixer.snapshot_recall", NAME, r#"{"parts":["volume"]}"#), ask(a("Recall Parts...", "mixer.snapshot_recall", NAME, "{}")), sure(a("Remove", "mixer.snapshot_remove", NAME, "{}"))],
        extras: &[x("Store...", "mixer.snapshot_store", "{}", true)],
        ..spec("snapshots", "Mixer Snapshots", "mixer.snapshot_list", "snapshots", &["name", "channels"]) },
    ListSpec { summary: &["installed", "armed", "pending", "offered", "report_count", "report_directory", "previous_run_exited_cleanly"],
        extras: &[x("Keep (Acknowledge)", "crash.acknowledge_report", "{}", false), xsure(x("Discard", "crash.discard_report", "{}", false)), x("Send...", "crash.upload_report", "{}", false),
            x("Reporter On", "crash.enable", "{}", false), x("Reporter Off", "crash.disable", "{}", false)],
        ..spec("crash", "Crash Reports", "crash.list_reports", "reports", &["path", "exists", "bytes", "modified"]) },
    // The live-code schedule clock (release 0.4.0: "livecode clock"): the scripts it evaluates on each bar or beat.
    ListSpec { summary: &["count", "playing", "poll_ms", "next_bar_ticks"], actions: &[sure(a("Unschedule", "livecode.unschedule", ID, "{}"))], extras: &[x("Schedule a Script...", "livecode.schedule", "{}", true)],
        ..spec("livecode", "Live Code Schedule", "livecode.get_state", "schedules", &["id", "hook", "budget", "fires", "errors"]) },
];

pub fn find(id: &str) -> Option<&'static ListSpec> {
    LISTS.iter().find(|l| l.id == id)
}

/// `text` (JSON) with `"$file"` replaced by the project's file (dropped when there is none).
pub fn args_of(text: &str, file: Option<&str>) -> Value {
    let mut v: Value = serde_json::from_str(text).unwrap_or_else(|_| json!({}));
    if let Some(o) = v.as_object_mut() {
        let keys: Vec<String> = o.iter().filter(|(_, x)| x.as_str() == Some("$file")).map(|(k, _)| k.clone()).collect();
        for k in keys {
            match file {
                Some(f) => {
                    o.insert(k, json!(f));
                }
                None => {
                    o.remove(&k);
                }
            }
        }
    }
    v
}

/// The list command's arguments, the find text in the filter argument when the list has one.
pub fn list_args(l: &ListSpec, file: Option<&str>, find: &str) -> Value {
    let mut v = args_of(l.args, file);
    if let (Some(k), false) = (l.filter_arg, find.trim().is_empty()) {
        v[k] = json!(find.trim());
    }
    v
}

/// The rows a list result makes (`CommandListDialog`'s `listRows`).
pub fn rows(l: &ListSpec, listed: &Value) -> Vec<Value> {
    let top: Vec<Value> = listed[l.key].as_array().cloned().unwrap_or_default();
    if l.nested.is_empty() {
        return top;
    }
    let mut out = Vec::new();
    for item in &top {
        for k in l.nested {
            let under = match &item[*k] {
                Value::Array(v) => v.clone(),
                o @ Value::Object(_) => vec![o.clone()],
                _ => continue,
            };
            for mut r in under {
                if let Some(o) = r.as_object_mut() {
                    o.insert("parent_id".into(), item["id"].clone());
                    o.insert("parent_label".into(), item["label"].clone());
                    // A chain's device addresses its chain (`target`), as the Qt list reads it.
                    o.entry("target").or_insert_with(|| item["id"].clone());
                }
                out.push(r);
            }
        }
    }
    out
}

/// A cell's text: scalars as they are, lists and objects by their size.
pub fn cell(v: &Value) -> String {
    match v {
        Value::Null => String::new(),
        Value::String(s) => s.clone(),
        Value::Bool(b) => (if *b { "yes" } else { "no" }).into(),
        Value::Number(n) => n.as_f64().map_or(n.to_string(), |f| if f.fract() == 0.0 { format!("{}", f as i64) } else { format!("{f:.2}") }),
        Value::Array(a) => format!("{} item(s)", a.len()),
        Value::Object(o) => format!("{} value(s)", o.len()),
    }
}

/// The columns shown: the spec's, or every field of the first row when it names none.
pub fn columns(l: &ListSpec, rows: &[Value]) -> Vec<String> {
    if !l.columns.is_empty() {
        return l.columns.iter().map(|s| s.to_string()).collect();
    }
    rows.first().and_then(Value::as_object).map(|o| o.keys().cloned().collect()).unwrap_or_default()
}

/// Whether a row matches the find text (lists without a find argument of their own).
pub fn matches(row: &Value, cols: &[String], find: &str) -> bool {
    let f = find.trim().to_lowercase();
    f.is_empty() || cols.iter().any(|c| cell(&row[c.as_str()]).to_lowercase().contains(&f))
}

/// The arguments of `act` on `row`: its fixed ones, then each `(argument, field)` from the row.
pub fn act_args(act: &RowAct, row: &Value, file: Option<&str>) -> Value {
    let mut v = args_of(act.fixed, file);
    for (arg, field) in act.from_row {
        if !row[*field].is_null() {
            v[*arg] = row[*field].clone();
        }
    }
    v
}

/// The line above the table: the summary fields that are there.
pub fn summary(l: &ListSpec, listed: &Value) -> String {
    l.summary.iter().filter(|k| !listed[**k].is_null()).map(|k| format!("{}: {}", k.replace('_', " "), cell(&listed[*k]))).collect::<Vec<_>>().join("; ")
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn nested_rows_carry_their_chain_and_actions_take_the_row_fields() {
        let l = find("plugins").unwrap();
        let listed = json!({"chains": [{"id": "trk-2", "label": "Keys", "instrument": {"device": "inst", "plugin": "tripleoscillator"}, "devices": [{"device": "fx-1", "plugin": "amplifier"}]}]});
        let r = rows(l, &listed);
        assert_eq!(r.len(), 2);
        assert_eq!(r[1]["target"], "trk-2");
        assert_eq!(act_args(&l.actions[0], &r[1], None), json!({"bypass": true, "target": "trk-2", "plugin": "fx-1"}));
        let rev = find("revisions").unwrap();
        assert_eq!(list_args(rev, Some("/s.mmpz"), ""), json!({"project": "/s.mmpz", "include_git": true}));
        assert_eq!(list_args(rev, None, ""), json!({"include_git": true}), "no file: the argument is left to the engine");
        assert_eq!(list_args(find("clips").unwrap(), None, " riff "), json!({"name": "riff"}));
        assert!(matches(&json!({"name": "Bass"}), &["name".into()], "bas") && !matches(&json!({"name": "Bass"}), &["name".into()], "x"));
    }

    /// Each table entry against the engine's own argument schema (the fake's catalogue is cut from the
    /// real one): every argument it sends is one the command takes, and an act that does not go
    /// through the form sends everything the command requires.
    #[test]
    fn every_row_action_button_and_entry_fits_its_commands_argument_schema() {
        let cat: Value = serde_json::from_str(include_str!("../../link/src/fake/commands.json")).unwrap();
        let schema = |cmd: &str| cat["commands"].as_array().unwrap().iter().find(|c| c["id"] == cmd).map(|c| c["args_schema"].clone()).unwrap_or_else(|| panic!("{cmd} is not in the catalogue"));
        let check = |what: &str, cmd: &str, sent: Vec<String>, asks: bool| {
            let sc = schema(cmd);
            for k in &sent {
                assert!(!sc["properties"][k.as_str()].is_null(), "{what}: {cmd} takes no argument '{k}'");
            }
            if !asks {
                for r in sc["required"].as_array().into_iter().flatten().filter_map(Value::as_str) {
                    assert!(sent.iter().any(|k| k == r), "{what}: {cmd} requires '{r}', which is not sent and not asked for");
                }
            }
        };
        let keys = |fixed: &str| -> Vec<String> { serde_json::from_str::<Value>(fixed).unwrap().as_object().unwrap().keys().cloned().collect() };
        for l in LISTS {
            check(l.title, l.list, keys(l.args), false);
            if let Some(f) = l.filter_arg {
                check(l.title, l.list, vec![f.to_string()], true);
            }
            for a in l.actions {
                let sent = keys(a.fixed).into_iter().chain(a.from_row.iter().map(|x| x.0.to_string())).collect();
                check(&format!("{} > {}", l.title, a.label), a.cmd, sent, a.ask);
            }
            for e in l.extras {
                check(&format!("{} > {}", l.title, e.label), e.cmd, keys(e.fixed), e.ask);
            }
        }
        for e in crate::ptools::ENTRIES {
            check(e.label, e.cmd, keys(e.fixed), e.ask);
        }
        for c in crate::ptools::CHOICES {
            check(c.label, c.cmd, vec![c.key.to_string()], false);
        }
    }

    #[test]
    fn every_list_names_real_commands_and_unique_ids() {
        let cat: Value = serde_json::from_str(include_str!("../../link/src/fake/commands.json")).unwrap();
        let known: Vec<&str> = cat["commands"].as_array().unwrap().iter().filter_map(|c| c["id"].as_str()).collect();
        let mut ids: Vec<&str> = LISTS.iter().map(|l| l.id).collect();
        ids.sort();
        ids.dedup();
        assert_eq!(ids.len(), LISTS.len());
        for l in LISTS {
            let cmds = std::iter::once(l.list).chain(l.actions.iter().map(|a| a.cmd)).chain(l.extras.iter().map(|e| e.cmd));
            for c in cmds {
                assert!(known.contains(&c), "{}: {c} is not in the engine's catalogue", l.id);
            }
        }
    }
}
