//! The shell panels in the dock (W1), each the engine's own state, read while the panel is on screen:
//!
//! - **Tasks** (Qt's TaskIndicator): `task.list` (renders, stem splits, mastering, indexing, plug-in
//!   scans) with state, progress and Cancel (`task.cancel`), Clear finished (`task.clear_finished`), and
//!   `app.tasks`' other background work (peak reads) with Cancel (`app.task_cancel`).
//! - **Undo history** (Qt's UndoHistoryPanel): the engine's counts and bounds (`control.undo_depth`),
//!   Undo and Redo through Rune's own history, the command record newest first
//!   (`control.transactions`, "(xN, one step)", "cannot be undone"), Undo to Here (`control.history_jump`
//!   counted in journal steps, as the Qt panel counts them), the limits (`control.set_undo_depth`,
//!   `control.set_undo_coalescing`).
//! - **Workflows** (Qt's Workflows menu and its list): the recording line, each saved workflow with its
//!   steps, Run and Remove (asked first), the last run's outcome with Retry and Skip (`workflow.resume`),
//!   Record (a name) and Stop, where workflows are kept (`workflow.set_scope`), New Workflow (the generic
//!   form of `workflow.save`).
//! - **CPU** (Qt's CPU diagnostics dialog): `mixer.cpu_load`.

use std::collections::HashSet;

use rune::{Cursor, El, Tx, col, row, text, text_input};
use serde_json::{Value, json};

use crate::command::Command;
use crate::state::*;
use crate::surface::*;
use crate::surface_ui::SurfaceCmd;
use crate::theme::*;
use crate::ui::{button, label, on_cmd, section};

fn cmd(c: SurfaceCmd) -> Command {
    Command::Surface(c)
}
fn act(c: &str, args: Value, name: &str) -> Command {
    cmd(SurfaceCmd::Action(c.into(), args, name.into()))
}

/// The reads the dock's open panel follows.
pub fn wanted(s: &App) -> HashSet<ReadKind> {
    // W6: the status bar's workflow-recording indicator follows the status until the recording ends.
    let indicator: HashSet<ReadKind> = if crate::indicators::wants_workflow_status(s) { [ReadKind::WorkflowStatus].into() } else { HashSet::new() };
    if !s.show_dock {
        return indicator;
    }
    let mut w: HashSet<ReadKind> = match s.dock_tab {
        DockTab::Tasks => [ReadKind::Tasks, ReadKind::AppTasks].into(),
        DockTab::History => [ReadKind::UndoDepth, ReadKind::Transactions].into(),
        DockTab::Workflows => [ReadKind::Workflows, ReadKind::WorkflowStatus].into(),
        DockTab::Cpu => [ReadKind::CpuLoad].into(),
        _ => HashSet::new(),
    };
    w.extend(indicator);
    w
}

/// Once a frame (`poll`): follow what the open panel shows, stop following what it no longer shows.
/// True while something here needs frames (a run in flight, a panel following reads).
pub fn sync_watch(s: &mut App) -> bool {
    crate::surface_ui::open_pending(s);
    let Some(v) = s.engine.surface() else { return false };
    let want = wanted(s);
    let have = v.watching.clone();
    let active = v.runs.iter().any(|r| !r.finished());
    for k in want.difference(&have) {
        let _ = s.engine.surface_ask(SurfaceAsk::Watch(*k, true));
    }
    for k in have.difference(&want) {
        let _ = s.engine.surface_ask(SurfaceAsk::Watch(*k, false));
    }
    active || !want.is_empty()
}

impl App {
    pub fn run_shell(&mut self, c: SurfaceCmd) {
        match c {
            SurfaceCmd::WfRemove(name) => self.surface_ui.wf_confirm = Some(name),
            SurfaceCmd::WfConfirm(yes) => {
                if let (true, Some(name)) = (yes, self.surface_ui.wf_confirm.take()) {
                    self.run(act("workflow.remove", json!({"name": name}), "Remove workflow"));
                }
                self.surface_ui.wf_confirm = None;
            }
            SurfaceCmd::WfRecord => {
                let name = self.surface_ui.wf_name.text.trim().to_string();
                if name.is_empty() {
                    self.status = "Type a name for the workflow first".into();
                    return;
                }
                self.run(act("workflow.record_start", json!({"name": name}), "Record a workflow"));
            }
            SurfaceCmd::WfStop => self.run(act("workflow.record_stop", json!({}), "Stop recording the workflow")),
            SurfaceCmd::UndoRow(i) => self.surface_ui.undo_row = Some(i),
            SurfaceCmd::Limits => self.apply_limits(),
            _ => {}
        }
    }

    fn apply_limits(&mut self) {
        let parse = |t: &str, lo: i64, hi: i64, what: &str| -> Result<Option<i64>, String> {
            let t = t.trim();
            if t.is_empty() {
                return Ok(None);
            }
            match t.parse::<i64>() {
                Ok(n) if (lo..=hi).contains(&n) => Ok(Some(n)),
                _ => Err(format!("{what}: \"{t}\" is not a whole number from {lo} to {hi} (refused, not clamped)")),
            }
        };
        let steps = parse(&self.surface_ui.limit_steps.text, 1, 100_000, "Undo steps kept");
        let ms = parse(&self.surface_ui.limit_ms.text, 0, 10_000, "Merge window");
        match (steps, ms) {
            (Err(e), _) | (_, Err(e)) => self.status = e,
            (Ok(a), Ok(b)) => {
                if let Some(n) = a {
                    self.run(act("control.set_undo_depth", json!({"steps": n}), "Undo steps kept"));
                }
                if let Some(n) = b {
                    self.run(act("control.set_undo_coalescing", json!({"window_ms": n}), "Merge window"));
                }
            }
        }
    }
}

/// The dock tab's side line.
pub fn side_text(s: &App) -> String {
    let Some(v) = s.engine.surface() else { return "No engine: the demo has no background tasks, history record or workflows".into() };
    match s.dock_tab {
        DockTab::Tasks => format!("{} running", v.read(ReadKind::Tasks).and_then(|t| t["active"].as_i64()).unwrap_or(0)),
        DockTab::History => v.read(ReadKind::UndoDepth).map_or("Reading the engine's undo stack ...".into(), depth_text),
        DockTab::Workflows => v.read(ReadKind::Workflows).map_or(String::new(), |w| format!("{} workflow(s), kept {}", w["count"].as_i64().unwrap_or(0), scope_words(w["scope"].as_str().unwrap_or("")))),
        DockTab::Cpu => v.read(ReadKind::CpuLoad).map_or(String::new(), |c| format!("engine {:.1}%", c["engine_percent"].as_f64().unwrap_or(0.0))),
        _ => String::new(),
    }
}

fn scope_words(s: &str) -> &'static str {
    if s == "project" { "with each project" } else { "shared by every project" }
}

pub fn depth_text(d: &Value) -> String {
    format!("{} step(s) to undo, {} to redo - kept within {} steps and {:.0} MB ({:.1} KB held); {} step(s) evicted by the bound",
        d["depth"].as_i64().unwrap_or(0), d["redo_depth"].as_i64().unwrap_or(0), d["cap_steps"].as_i64().unwrap_or(0),
        d["cap_bytes"].as_f64().unwrap_or(0.0) / 1048576.0, d["retained_bytes"].as_f64().unwrap_or(0.0) / 1024.0, d["evicted"].as_i64().unwrap_or(0))
}

/// One record row as the Qt panel words it.
pub fn transaction_text(tx: &Value) -> String {
    let n = tx["commands"].as_i64().unwrap_or(1);
    let mut s = crate::surface_model::title_of(tx["command"].as_str().unwrap_or("?"));
    if n > 1 {
        s += &format!("  (x{n}, one step)");
    }
    if tx["reversible"] == Value::Bool(false) {
        s += "  - cannot be undone";
    }
    s
}

/// Journal steps back to (and including) record row `row` (rows newest first). The Qt panel counts them
/// in-process from the journal's step serials (`ProjectJournal::retainedStepsFrom`); a socket client
/// cannot: `control.undo_depth` reports no step serial (engine gap, W1 report). So this is the Qt panel's
/// own fallback, one journal step per record row, exact while the rows above are all still undoable.
pub fn steps_back_to(row: usize) -> i64 {
    row as i64 + 1
}

fn panel(t: &Theme, key: &str, name: &str) -> El {
    row().key(key.to_string()).role("region").label(name.to_string()).grow(1.0).min_h(0.0).w_full().gap(1.0).fill(t.line)
}
fn column(t: &Theme, key: &str, title: &str, w: Option<f32>) -> El {
    let c = col().key(key.to_string()).h_full().min_h(0.0).padding(8.0).gap(4.0).fill(t.panel).scroll(rune::ScrollSpec { stick_bottom: false }).child(section(t, title));
    match w {
        Some(w) => c.w(w),
        None => c.grow(1.0).min_w(0.0),
    }
}
fn small(t: &Theme, b: El, key: String, name: String, c: Command) -> El {
    let _ = t;
    on_cmd(b.key(key).h(24.0).px(8.0).label(name), c)
}
fn btn(t: &Theme, key: String, name: &str, c: Command) -> El {
    small(t, button(t).border(1.0, t.line).child(label(name, T_LABEL, t.text)), key, name.to_string(), c)
}
fn say(t: &Theme, words: String, key: &str) -> El {
    text(words).font(T_SMALL).color(t.text_dim).w_full().wrap().key(key.to_string())
}
fn no_engine(t: &Theme, key: &str, name: &str) -> El {
    panel(t, key, name).child(col().grow(1.0).h_full().padding(14.0).fill(t.panel).child(label("No engine: the demo has none (start with --engine-bin).", T_BODY, t.text_dim)))
}
fn read_err(v: &SurfaceView, k: ReadKind) -> Option<String> {
    v.reads.get(&k).and_then(|r| r.as_ref().err().cloned())
}

pub fn tasks_view(s: &App, t: &Theme) -> El {
    let Some(v) = s.engine.surface() else { return no_engine(t, "tasks-panel", "Background tasks") };
    let mut c = column(t, "tasks-list", "Background tasks", None).role("list").label("Background tasks");
    let tasks = v.read(ReadKind::Tasks).and_then(|x| x["tasks"].as_array().cloned()).unwrap_or_default();
    if tasks.is_empty() {
        c = c.child(say(t, read_err(v, ReadKind::Tasks).unwrap_or_else(|| "No background jobs. Renders from the render queue, stem splits, mastering runs, library indexing and plug-in scans show here while they run.".into()), "tasks-empty"));
    }
    for x in &tasks {
        let id = x["id"].as_i64().unwrap_or(-1);
        let title = x["title"].as_str().unwrap_or("?").to_string();
        let p = x["progress"].as_f64().unwrap_or(-1.0);
        let prog = if p < 0.0 { "progress not reported".to_string() } else { format!("{:.0}%", p * 100.0) };
        let st = x["state"].as_str().unwrap_or("?");
        let words = format!("{title}: {st}, {prog}{}", x["status"].as_str().filter(|s| !s.is_empty()).map_or(String::new(), |s| format!(" ({s})")));
        let mut r = row().key(format!("task-{id}")).role("listitem").label(words.clone()).center_y().gap(8.0).w_full().child(label(words, T_BODY, t.text).grow(1.0).truncate());
        if x["cancellable"] == Value::Bool(true) && matches!(st, "running" | "queued") {
            r = r.child(btn(t, format!("task-cancel-{id}"), &format!("Cancel {title}"), act("task.cancel", json!({"id": id}), "Cancel task")));
        }
        c = c.child(r);
    }
    c = c.child(btn(t, "tasks-clear".into(), "Clear finished", act("task.clear_finished", json!({}), "Clear finished tasks")));
    let mut other = column(t, "tasks-other", "Other background work", Some(360.0));
    for x in v.read(ReadKind::AppTasks).and_then(|x| x["tasks"].as_array().cloned()).unwrap_or_default() {
        let id = x["id"].as_str().unwrap_or("").to_string();
        let words = format!("{}: {} ({})", x["label"].as_str().unwrap_or("?"), x["state"].as_str().unwrap_or("?"), x["kind"].as_str().unwrap_or(""));
        let mut r = row().key(format!("apptask-{id}")).center_y().gap(6.0).w_full().child(label(words.clone(), T_SMALL, t.text).grow(1.0).truncate().label(words));
        if matches!(x["state"].as_str(), Some("running" | "queued")) {
            r = r.child(btn(t, format!("apptask-cancel-{id}"), "Cancel", act("app.task_cancel", json!({"id": id}), "Cancel task")));
        }
        other = other.child(r);
    }
    panel(t, "tasks-panel", "Background tasks").child(c).child(other)
}

pub fn history_view(s: &App, t: &Theme) -> El {
    let Some(v) = s.engine.surface() else { return no_engine(t, "history-panel", "Undo history") };
    let depth = v.read(ReadKind::UndoDepth);
    let mut left = column(t, "history-summary", "Undo history", Some(380.0))
        .child(say(t, depth.map_or_else(|| read_err(v, ReadKind::UndoDepth).unwrap_or("Reading ...".into()), depth_text), "history-depth"));
    let (can_undo, can_redo) = s.engine.history().map_or((false, false), |h| (h.can_undo && h.undo_blocked.is_none(), h.can_redo));
    let hb = |key: &str, name: &str, on: bool, c: Command| {
        let b = btn(t, key.into(), name, c).disabled(!on);
        if on { b } else { b.opacity(0.4) }
    };
    left = left.child(row().gap(6.0).child(hb("history-undo", "Undo", can_undo, Command::Undo)).child(hb("history-redo", "Redo", can_redo, Command::Redo)));
    let edit = |key: &'static str, name: &'static str, e: &rune::TextEdit, f: fn(&mut App) -> &mut rune::TextEdit| {
        row().center_y().gap(6.0).child(label(name, T_SMALL, t.text_dim).w(150.0)).child(row().w(90.0).h(24.0).px(6.0).radius(4.0).fill(t.bg).border(1.0, t.line).focus_within_ring(2.0, 0.0, t.accent)
            .child(text_input(e, T_BODY).key(key).single_line().grow(1.0).color(t.text).caret(t.accent, t.accent.alpha(0.3)).label(name).on_edit(f).on_submit(|s: &mut App, _tx: &mut Tx| s.run(cmd(SurfaceCmd::Limits)))))
    };
    let cur = depth.map(|d| (d["cap_steps"].as_i64().unwrap_or(0), d["coalescing"]["window_ms"].as_i64().unwrap_or(0)));
    left = left.child(section(t, "Limits"))
        .child(say(t, cur.map_or(String::new(), |(a, b)| format!("Now: {a} steps kept; repeated edits merged within {b} ms.")), "history-limits-now"))
        .child(edit("history-steps", "Undo steps kept", &s.surface_ui.limit_steps, |s| &mut s.surface_ui.limit_steps))
        .child(edit("history-merge", "Merge within (ms)", &s.surface_ui.limit_ms, |s| &mut s.surface_ui.limit_ms))
        .child(btn(t, "history-apply".into(), "Apply limits", cmd(SurfaceCmd::Limits)));
    // W10: the memory limit and saving the history with the project (the Qt panel's Keep MB and Save rows).
    left = crate::w10_ui::undo_extras(s, t, left);
    let txs = v.read(ReadKind::Transactions).and_then(|x| x["transactions"].as_array().cloned()).unwrap_or_default();
    let mut list = col().key("history-records").role("listbox").label("Recorded commands, newest first").gap(1.0);
    for (i, tx) in txs.iter().rev().enumerate() {
        let on = s.surface_ui.undo_row == Some(i);
        let words = transaction_text(tx);
        let b = row().key(format!("history-row-{i}")).role("option").focus_selected(on).checked(on).focusable(true).cursor(Cursor::Pointer).label(words.clone()).help(tx["mechanism"].as_str().unwrap_or("").to_string()).h(24.0).px(6.0).radius(4.0).center_y()
            .child(label(words, T_BODY, t.text).truncate());
        list = list.child(on_cmd(if on { b.fill(t.control) } else { b.hover(t.control_hover) }, cmd(SurfaceCmd::UndoRow(i))));
    }
    if txs.is_empty() {
        list = list.child(say(t, "No command recorded yet.".into(), "history-empty"));
    }
    let back = match s.surface_ui.undo_row {
        Some(i) => btn(t, "history-jump".into(), "Undo to Here", cmd(SurfaceCmd::Jump(-steps_back_to(i)))),
        None => btn(t, "history-jump".into(), "Undo to Here", Command::Surface(SurfaceCmd::Group(None))).disabled(true).opacity(0.4),
    };
    let right = column(t, "history-list", "Recorded commands, newest first", None).child(list).child(row().gap(6.0).child(back))
        .child(say(t, "The record lists the edits made through commands (this window's, other clients', agents' and scripts'). Undo to Here undoes the chosen command and every one after it in the engine's journal; after it, Undo goes one engine step at a time until new edits are made.".into(), "history-note"));
    panel(t, "history-panel", "Undo history").child(left).child(right)
}

pub fn workflows_view(s: &App, t: &Theme) -> El {
    let Some(v) = s.engine.surface() else { return no_engine(t, "workflows-panel", "Workflows") };
    let list = v.read(ReadKind::Workflows);
    let status = v.read(ReadKind::WorkflowStatus);
    let mut left = column(t, "workflows-list", "Workflows", None).role("list").label("Saved workflows");
    if let Some(rec) = status.map(|st| &st["recording"]).filter(|r| r["on"] == Value::Bool(true)) {
        left = left.child(text(format!("Recording workflow \"{}\": {} step(s) so far", rec["name"].as_str().unwrap_or(""), rec["steps"].as_i64().unwrap_or(0))).font(T_STRONG).color(t.mute).key("workflows-recording"));
    }
    let wfs = list.and_then(|l| l["workflows"].as_array().cloned()).unwrap_or_default();
    for w in &wfs {
        let name = w["name"].as_str().unwrap_or("").to_string();
        let steps: Vec<String> = w["steps"].as_array().map(|a| a.iter().map(|x| x["command"].as_str().unwrap_or("?").to_string()).collect()).unwrap_or_default();
        let words = format!("{name}: {} step(s) - {}", steps.len(), steps.join(", "));
        left = left.child(row().key(format!("wf-{name}")).role("listitem").label(words.clone()).gap(6.0).center_y().w_full()
            .child(label(words, T_BODY, t.text).grow(1.0).truncate())
            .child(btn(t, format!("wf-run-{name}"), &format!("Run {name}"), act("workflow.run", json!({"name": name}), "Run workflow")))
            .child(btn(t, format!("wf-remove-{name}"), &format!("Remove {name}"), cmd(SurfaceCmd::WfRemove(name.clone())))));
    }
    if wfs.is_empty() {
        left = left.child(say(t, read_err(v, ReadKind::Workflows).unwrap_or("No saved workflows. Record one, or make one with New Workflow.".into()), "workflows-empty"));
    }
    if let Some(name) = &s.surface_ui.wf_confirm {
        left = left.child(row().key("wf-confirm").role("alertdialog").label(format!("Remove workflow {name}?")).gap(6.0).center_y()
            .child(label(format!("Remove \"{name}\"? (one undo step)"), T_BODY, t.text))
            .child(btn(t, "wf-confirm-yes".into(), "Remove", cmd(SurfaceCmd::WfConfirm(true))))
            .child(btn(t, "wf-confirm-no".into(), "Keep", cmd(SurfaceCmd::WfConfirm(false)))));
    }
    let mut right = column(t, "workflows-actions", "Record and run", Some(420.0));
    if let Some(st) = status {
        if let Some(m) = st["message"].as_str() {
            right = right.child(say(t, m.to_string(), "workflows-outcome"));
        }
        if st["resumable"] == Value::Bool(true) {
            let n = st["failed"]["step"].as_i64().unwrap_or(0);
            right = right.child(row().gap(6.0)
                .child(btn(t, "wf-retry".into(), &format!("Retry Step {n}"), act("workflow.resume", json!({"skip": false}), "Retry the step")))
                .child(btn(t, "wf-skip".into(), &format!("Skip Step {n} and Continue"), act("workflow.resume", json!({"skip": true}), "Skip the step"))));
        }
    }
    let name = text_input(&s.surface_ui.wf_name, T_BODY).key("wf-name").single_line().grow(1.0).color(t.text).caret(t.accent, t.accent.alpha(0.3)).label("Workflow name")
        .placeholder("Name of the workflow to record", t.text_faint).on_edit(|s: &mut App| &mut s.surface_ui.wf_name).on_submit(|s: &mut App, _tx: &mut Tx| s.run(cmd(SurfaceCmd::WfRecord)));
    right = right.child(row().h(26.0).px(6.0).radius(4.0).fill(t.bg).border(1.0, t.line).focus_within_ring(2.0, 0.0, t.accent).child(name))
        .child(row().gap(6.0).flex_wrap()
            .child(btn(t, "wf-record".into(), "Record a Workflow", cmd(SurfaceCmd::WfRecord)))
            .child(btn(t, "wf-stop".into(), "Stop Recording", act("workflow.record_stop", json!({}), "Stop recording the workflow")))
            .child(btn(t, "wf-new".into(), "New Workflow...", cmd(SurfaceCmd::Pick("workflow.save".into())))));
    let scope = list.and_then(|l| l["scope"].as_str()).unwrap_or("");
    let mut keep = row().gap(6.0).role("radiogroup").label("Keep workflows");
    for (value, name) in [("shared", "Shared by Every Project"), ("project", "With Each Project")] {
        let on = scope == value;
        let b = button(t).h(24.0).px(8.0).checked(on);
        let b = if on { b.fill(t.accent).child(label(name, T_LABEL, t.on_accent)) } else { b.border(1.0, t.line).child(label(name, T_LABEL, t.text)) };
        keep = keep.child(small(t, b, format!("chip-wf-scope-{value}"), name.to_string(), act("workflow.set_scope", json!({"scope": value}), "Keep workflows")));
    }
    right = right.child(section(t, "Keep workflows")).child(keep);
    panel(t, "workflows-panel", "Workflows").child(left).child(right)
}

pub fn cpu_view(s: &App, t: &Theme) -> El {
    let Some(v) = s.engine.surface() else { return no_engine(t, "cpu-panel", "CPU diagnostics") };
    let Some(c) = v.read(ReadKind::CpuLoad) else {
        return panel(t, "cpu-panel", "CPU diagnostics").child(column(t, "cpu-summary", "CPU diagnostics", None).child(say(t, read_err(v, ReadKind::CpuLoad).map_or("Reading mixer.cpu_load ...".into(), |e| format!("CPU load unavailable: {e}")), "cpu-reading")));
    };
    let pct = |x: &Value| format!("{:.2}%", x.as_f64().unwrap_or(0.0));
    let late = &c["late_periods"];
    let mut a = column(t, "cpu-summary", "CPU diagnostics", None)
        .child(say(t, format!("Engine {} - instruments {} - mixer {} - late periods: {}", pct(&c["engine_percent"]), pct(&c["synthesis_total_percent"]), pct(&c["total_percent"]), late["count"].as_i64().unwrap_or(0)), "cpu-line"))
        .child(section(t, "Mixer channels"));
    for ch in c["channels"].as_array().cloned().unwrap_or_default() {
        a = a.child(say(t, format!("{}: {}", ch["name"].as_str().unwrap_or("?"), pct(&ch["cpu_percent"])), "cpu-channel"));
    }
    a = a.child(section(t, "Instrument synthesis"));
    for tr in c["tracks"].as_array().cloned().unwrap_or_default() {
        a = a.child(say(t, format!("{} ({}): {}", tr["name"].as_str().unwrap_or("?"), tr["instrument"].as_str().unwrap_or(""), pct(&tr["synthesis_percent"])), "cpu-track"));
    }
    let mut b = column(t, "cpu-device", "Late periods and the audio device", Some(420.0));
    for m in late["marks"].as_array().cloned().unwrap_or_default() {
        b = b.child(say(t, format!("#{} at {}: took {:.2} ms of {:.2} ms ({})", m["serial"], m["position"].as_str().unwrap_or("?"), m["took_us"].as_f64().unwrap_or(0.0) / 1000.0, m["period_us"].as_f64().unwrap_or(0.0) / 1000.0, if m["playing"] == Value::Bool(true) { "playing" } else { "stopped" }), "cpu-late"));
    }
    let dev = &c["audio_device"];
    b = b.child(say(t, format!("Backend: {}", dev["backend"].as_str().unwrap_or("?")), "cpu-backend"));
    if let Some(m) = dev.as_object() {
        for (k, r) in m.iter().filter(|(_, r)| r.get("available").is_some()) {
            let val = if r["available"] == Value::Bool(true) { format!("{} {}", r["value"], r["unit"].as_str().unwrap_or("")) } else { "unavailable".into() };
            b = b.child(say(t, format!("{k}: {val}"), "cpu-reading"));
        }
    }
    panel(t, "cpu-panel", "CPU diagnostics").child(a).child(b)
}
