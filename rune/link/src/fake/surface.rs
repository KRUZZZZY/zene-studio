//! The fake engine's command catalogue and shell commands (W1), mirroring the real engine
//! (`0.4.0-alpha.8823`, measured 2026-11-29 in a sandbox; replies and refusals copied from it):
//!
//! - `control.commands_list`: a subset of the real catalogue with the real schemas (`commands.json`,
//!   cut from the engine's own answer), enough for the forms the tests drive.
//! - `task.list` / `app.tasks` / `task.cancel` / `app.task_cancel` / `task.clear_finished`: tasks a
//!   test adds, or `plugin.scan_start`'s, which runs until cancelled (the real scan finishes by itself;
//!   a test wants it to stay up long enough to be cancelled).
//! - `workflow.*`: recording (every journalled command but undo, redo and the workflow commands
//!   becomes a step), save, list, run (steps through the engine as themselves, stopping at the first
//!   that fails; the fake runs them before it answers, the engine on its next turn), status, resume
//!   (retry or skip), remove, scope.
//! - `control.transactions` (one record per journal step, kept after undo as the engine keeps it),
//!   `control.history_jump` (undo or redo in turn), `control.set_undo_depth` and
//!   `control.set_undo_coalescing` (reported back by `control.undo_depth`).
//! - Commands the engine's serve mode refuses because they need its window answer `requires` with the
//!   engine's words, as the real engine answers (`window.get_state`, `task.show`, `app.help`).

use serde_json::{Value, json};

pub const CATALOGUE: &str = include_str!("commands.json");

type Reply = Result<Value, (&'static str, String)>;

#[derive(Clone, Debug)]
pub struct FTask {
    pub id: i64,
    pub kind: String,
    pub title: String,
    pub state: String,
    pub cancellable: bool,
}

#[derive(Clone, Debug, Default)]
pub struct FSurface {
    pub tasks: Vec<FTask>,
    next_task: i64,
    /// (name, steps) in the shared library, and in the project's.
    shared: Vec<(String, Vec<Value>)>,
    project: Vec<(String, Vec<Value>)>,
    scope_project: bool,
    recording: Option<(String, Vec<Value>)>,
    status: Option<Value>,
    /// (name, steps, index of the failed step) of the last run that stopped at a failure.
    resumable: Option<(String, Vec<Value>, usize, Vec<usize>, Vec<usize>)>,
    pub transactions: Vec<Value>,
    serial: u64,
    pub cap_steps: Option<i64>,
    /// W10: `control.set_undo_depth {bytes}`.
    pub cap_bytes: Option<i64>,
    pub window_ms: Option<i64>,
}

impl FSurface {
    /// Whether task `id` is one of these (render tasks are the renders').
    pub fn owns(&self, id: Option<i64>) -> bool {
        id.is_some_and(|id| self.tasks.iter().any(|t| t.id == id))
    }
    pub fn add_task(&mut self, kind: &str, title: &str, cancellable: bool) -> i64 {
        self.next_task = self.next_task.max(999) + 1;
        self.tasks.push(FTask { id: self.next_task, kind: kind.into(), title: title.into(), state: "running".into(), cancellable });
        self.next_task
    }
    fn lib(&mut self) -> &mut Vec<(String, Vec<Value>)> {
        if self.scope_project { &mut self.project } else { &mut self.shared }
    }
    fn scope(&self) -> &'static str {
        if self.scope_project { "project" } else { "shared" }
    }

    /// A journal step was recorded for `cmd` (`merged`: the engine merged it into the previous step).
    pub fn recorded(&mut self, cmd: &str, args: &Value, merged: bool) {
        if merged {
            if let Some(t) = self.transactions.last_mut() {
                t["commands"] = json!(t["commands"].as_i64().unwrap_or(1) + 1);
                return;
            }
        }
        self.serial += 1;
        self.transactions.push(json!({"step": self.serial, "command": cmd, "commands": 1, "class": "true_inverse", "reversible": true, "bytes": 100, "mechanism": "fake: a snapshot of the project", "before": {}}));
        if self.transactions.len() > 100 {
            self.transactions.remove(0);
        }
        if let Some((_, steps)) = self.recording.as_mut().filter(|_| !cmd.starts_with("workflow.") && cmd != "control.undo" && cmd != "control.redo") {
            steps.push(json!({"command": cmd, "args": args}));
        }
    }

    fn tasks_reply(&self) -> Value {
        let list: Vec<Value> = self.tasks.iter().map(|t| json!({"id": t.id, "kind": t.kind, "title": t.title, "state": t.state, "status": "", "progress": if t.state == "running" { -1.0 } else { 1.0 }, "cancellable": t.cancellable, "started_ms": 0, "finished_ms": 0})).collect();
        json!({"active": self.tasks.iter().filter(|t| t.state == "running" || t.state == "queued").count(), "tasks": list})
    }
    fn app_tasks(&self) -> Value {
        let list: Vec<Value> = self.tasks.iter().map(|t| json!({"id": format!("{}-{}", t.kind.replace('_', "-"), t.id), "kind": t.kind, "label": t.title, "state": t.state, "progress": 0})).collect();
        json!({"count": list.len(), "tasks": list})
    }
    fn cancel(&mut self, id: i64) -> Reply {
        let t = self.tasks.iter_mut().find(|t| t.id == id).ok_or(("not_found", format!("no task {id} (task.list)")))?;
        if !(t.cancellable && (t.state == "running" || t.state == "queued")) {
            return Err(("refused", format!("task {id} has ended or cannot be stopped")));
        }
        t.state = "cancelled".into();
        Ok(json!({"id": id, "cancelled": true}))
    }

    /// The shell commands that need no engine state but this one. `None`: not one of them.
    pub fn handle(&mut self, cmd: &str, args: &Value) -> Option<Reply> {
        Some(match cmd {
            "control.commands_list" => Ok(serde_json::from_str(CATALOGUE).expect("the fake catalogue is JSON")),
            "task.list" => Ok(self.tasks_reply()),
            "app.tasks" => Ok(self.app_tasks()),
            "task.cancel" => match args["id"].as_i64() {
                Some(id) => self.cancel(id),
                None => Err(("invalid_args", "args: missing required property 'id'".into())),
            },
            "app.task_cancel" => {
                let s = args["id"].as_str().unwrap_or("");
                match s.rsplit('-').next().and_then(|n| n.parse().ok()).filter(|n| self.tasks.iter().any(|t| t.id == *n && s.starts_with(&t.kind.replace('_', "-")))) {
                    Some(id) => self.cancel(id),
                    None => Err(("refused", format!("'{s}' cannot be cancelled from here"))),
                }
            }
            "task.clear_finished" => {
                let before = self.tasks.len();
                self.tasks.retain(|t| t.state == "running" || t.state == "queued");
                Ok(json!({"cleared": before - self.tasks.len()}))
            }
            "plugin.scan_start" => {
                let id = self.add_task("plugin_scan", "Rescan plug-ins", true);
                Ok(json!({"task": format!("plugin-scan-{id}"), "task_id": id, "total_files": 0, "catalogue_count": 0}))
            }
            "control.transactions" => Ok(json!({"cap_bytes": 262144, "cap_records": 100, "capped": false, "count": self.transactions.len(), "evicted": 0, "retained_bytes": 100 * self.transactions.len(), "transactions": self.transactions})),
            "control.set_undo_depth" => {
                let prev = self.cap_steps.unwrap_or(100);
                if let Some(n) = args["steps"].as_i64() {
                    self.cap_steps = Some(n);
                }
                // W10: the memory bound in bytes (the Qt panel's MB field).
                if let Some(n) = args["bytes"].as_i64() {
                    self.cap_bytes = Some(n);
                }
                Ok(json!({"cap_steps": self.cap_steps.unwrap_or(100), "previous_steps": prev, "dropped": 0}))
            }
            "control.set_undo_coalescing" => {
                if let Some(n) = args["window_ms"].as_i64() {
                    self.window_ms = Some(n);
                }
                Ok(json!({"enabled": true, "window_ms": self.window_ms.unwrap_or(400)}))
            }
            "window.get_state" | "window.tidy" | "task.show" | "window.undo_history" | "window.command_palette" => Err(("requires", format!("command '{cmd}' requires an interface: this instance has no main window"))),
            "app.help" => Err(("requires", format!("command '{cmd}' requires a display (headless instance)"))),
            "mixer.cpu_load" => Ok(json!({"engine_percent": 1.0, "total_percent": 0.1, "synthesis_total_percent": 0.0, "channels": [{"channel": "ch-0", "name": "Master", "cpu_percent": 0.1, "devices": []}], "tracks": [], "late_periods": {"count": 0, "held": 64, "marks": []}, "audio_device": {"backend": "Dummy (no sound output)", "xruns": {"available": false, "unit": "count"}}})),
            c if c.starts_with("workflow.") => return self.workflow(c, args),
            _ => return None,
        })
    }

    fn workflow(&mut self, cmd: &str, args: &Value) -> Option<Reply> {
        let name = args["name"].as_str().unwrap_or("").to_string();
        Some(match cmd {
            "workflow.list" => {
                let scope = self.scope();
                let wfs: Vec<Value> = self.lib().iter().map(|(n, s)| json!({"name": n, "step_count": s.len(), "steps": s})).collect();
                Ok(json!({"count": wfs.len(), "max_steps": 64, "max_workflows": 64, "scope": scope, "workflows": wfs}))
            }
            "workflow.status" => {
                let mut st = self.status.clone().unwrap_or_else(|| json!({"state": "idle"}));
                st["recording"] = match &self.recording {
                    Some((n, s)) => json!({"on": true, "name": n, "steps": s.len(), "dropped": 0, "replaces": false}),
                    None => json!({"on": false}),
                };
                Ok(st)
            }
            "workflow.record_start" if self.recording.is_some() => Err(("refused", "a workflow is already being recorded".into())),
            "workflow.record_start" => {
                self.recording = Some((name.clone(), Vec::new()));
                Ok(json!({"name": name, "recording": true, "replaces": false, "scope": self.scope()}))
            }
            "workflow.record_stop" => match self.recording.take() {
                None => Err(("refused", "no workflow is being recorded".into())),
                Some((n, s)) => Ok(self.save(&n, s)),
            },
            "workflow.save" => match args["steps"].as_array() {
                Some(s) if !s.is_empty() && s.len() <= 64 => Ok(self.save(&name, s.clone())),
                _ => Err(("invalid_args", "steps: 1..64 steps of {command, args}".into())),
            },
            "workflow.remove" => {
                let lib = self.lib();
                let before = lib.len();
                lib.retain(|(n, _)| *n != name);
                if lib.len() == before {
                    Err(("not_found", format!("no workflow '{name}'")))
                } else {
                    Ok(json!({"name": name, "count": lib.len(), "scope": self.scope()}))
                }
            }
            "workflow.set_scope" => {
                let prev = self.scope();
                self.scope_project = args["scope"] == "project";
                Ok(json!({"changed": prev != self.scope(), "previous": prev, "scope": self.scope()}))
            }
            // run and resume need the engine (their steps run as themselves): `run_steps`.
            _ => return None,
        })
    }

    fn save(&mut self, name: &str, steps: Vec<Value>) -> Value {
        let n = steps.len();
        let lib = self.lib();
        let replaced = lib.iter().any(|(x, _)| x == name);
        lib.retain(|(x, _)| x != name);
        lib.push((name.to_string(), steps));
        json!({"name": name, "replaced": replaced, "scope": self.scope(), "steps": n})
    }

    /// `workflow.run` / `workflow.resume`: the steps to run and from where (`Err`: the refusal).
    pub fn run_plan(&mut self, cmd: &str, args: &Value) -> Result<(String, Vec<Value>, usize, Vec<usize>, Vec<usize>), (&'static str, String)> {
        if cmd == "workflow.run" {
            let name = args["name"].as_str().unwrap_or("").to_string();
            let steps = self.lib().iter().find(|(n, _)| *n == name).map(|(_, s)| s.clone()).ok_or(("not_found", format!("no workflow '{name}'")))?;
            return Ok((name, steps, 0, Vec::new(), Vec::new()));
        }
        let (name, steps, failed, applied, mut skipped) = self.resumable.take().ok_or(("refused", "the last workflow run did not stop at a failing step: there is nothing to resume".to_string()))?;
        let from = if args["skip"] == Value::Bool(true) {
            skipped.push(failed + 1);
            failed + 1
        } else {
            failed
        };
        Ok((name, steps, from, applied, skipped))
    }

    /// The outcome of a run: `results` (ok or the refusal) per step from `from`.
    pub fn ran(&mut self, plan: (String, Vec<Value>, usize, Vec<usize>, Vec<usize>), results: Vec<Result<(), String>>) {
        let (name, steps, from, mut applied, skipped) = plan;
        let mut failed = None;
        for (i, r) in results.iter().enumerate() {
            match r {
                Ok(()) => applied.push(from + i + 1),
                Err(e) => failed = Some((from + i, e.clone())),
            }
        }
        let total = steps.len();
        let mut st = json!({"state": "done", "name": name, "from": from, "ran": results.len(), "total": total, "applied_steps": applied, "skipped_steps": skipped, "resumable": failed.is_some(), "stopped_at": failed.as_ref().map_or(-1, |f| (f.0 + 1) as i64)});
        match &failed {
            Some((i, e)) => {
                st["failed"] = json!({"step": i + 1, "command": steps[*i]["command"], "error": e, "name": steps[*i]["command"]});
                st["message"] = json!(format!("Workflow '{name}' stopped at step {} of {total}: {e}. Retry the step, or skip it and continue.", i + 1));
                self.resumable = Some((name, steps, *i, applied, skipped));
            }
            None => st["message"] = json!(format!("Workflow '{name}' finished.")),
        }
        self.status = Some(st);
    }
}
