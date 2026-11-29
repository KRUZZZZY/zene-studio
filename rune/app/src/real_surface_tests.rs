//! W1 on the real engine (gated on `ZENE_ENGINE_BIN`; prints `DID NOT RUN` without it). One engine in
//! a sandbox (own HOME, Dummy audio device: NO SOUND), no audio or MIDI device enumerated by the tests.
//!
//! - `real_engine_every_command_has_a_form_and_safe_reads_answer`: the UI reads the engine's whole
//!   `control.commands_list`; EVERY command gets a form, and a schema-valid value made for each of its
//!   required arguments passes the form's own check (nothing is sent for those); then a safe read-only
//!   subset (no required argument, not mutating, nothing declared, a read verb, and no device, file,
//!   network, render or window command) is run through the form one by one and each answer or refusal
//!   is recorded with the engine's kind. Evidence: `$ZENE_ENGINE_EVIDENCE/real-surface/forms.json`.
//! - `real_engine_generic_edits_tasks_history_and_workflows`: a mutating command from the form (the
//!   tempo) reaches the engine, shows in the UI, is named by Undo and undone; a refused one shows the
//!   engine's reason; a slow plug-in scan (`plugin.scan_start {pace_ms: 1000}`, the build tree's plug-ins,
//!   read only) shows in Background tasks and is cancelled from there; the undo history lists the record
//!   and Undo to Here walks back; a workflow is recorded, run, stopped at a failing step, skipped and
//!   removed. Evidence: `$ZENE_ENGINE_EVIDENCE/real-surface/shell.json`, protocol logs.

use std::path::PathBuf;
use std::time::{Duration, Instant};

use rune::{Env, Runtime};
use serde_json::{Map, Value, json};
use zene_link::runtime::Sandbox;
use zene_link::transport::default_transport;
use zene_link::{ConnOptions, Connection, EngineSpec, Session, SessionOptions};

use crate::command::Command;
use crate::engine::Engine;
use crate::state::*;
use crate::surface::*;
use crate::surface_model::*;
use crate::surface_ui::SurfaceCmd;
use crate::ui;
use crate::zene::ZeneEngine;

const T: Duration = Duration::from_secs(120);

struct Rig {
    rt: Runtime<App>,
    second: Connection,
    ev: PathBuf,
}

impl Drop for Rig {
    /// A failed test must not leave its engine running (the link keeps an engine with unsaved changes
    /// alive by design): discard and stop it.
    fn drop(&mut self) {
        let _ = self.link().exit(zene_link::ExitChoice::Discard);
    }
}

impl Rig {
    fn start(name: &str) -> Option<Rig> {
        let Some(bin) = std::env::var_os("ZENE_ENGINE_BIN").map(PathBuf::from) else {
            eprintln!("DID NOT RUN {name}: set ZENE_ENGINE_BIN (see rune/README.md)");
            return None;
        };
        let base = std::env::var_os("ZENE_ENGINE_EVIDENCE").map(PathBuf::from).unwrap_or_else(|| std::env::temp_dir().join(format!("zene-rune-real-{}", std::process::id())));
        let ev = base.join("real-surface").join(name);
        let _ = std::fs::remove_dir_all(&ev);
        std::fs::create_dir_all(&ev).unwrap();
        let sb = Sandbox::create(&ev.join("sandbox")).unwrap();
        let spec = EngineSpec { config: Some(sb.config.clone()), env: sb.env.clone(), cwd: Some(sb.root.clone()), ..EngineSpec::new(&bin) };
        let opts = SessionOptions { runtime_dir: Some(PathBuf::from(format!("/tmp/zrs-{}-{}", std::process::id(), name.len()))), log_dir: Some(ev.join("ui")), ready_timeout: T, spawn_timeout: T, state_poll: Duration::from_millis(200), ..Default::default() };
        let mut e = ZeneEngine::start(Session::supervise(spec, opts));
        let model = crate::engine::Engine::take_reload(&mut e).expect("the first model");
        let mut app = App::with(model, Box::new(e));
        app.zoom_fit();
        let mut rt = Runtime::new(app, ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
        rt.on_key = Some(crate::on_key);
        rt.poll = Some(crate::poll);
        let sock = rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap().session.socket_path();
        let second = Connection::open(&*default_transport(), &sock, ConnOptions::default()).unwrap();
        let mut r = Rig { rt, second, ev };
        r.settle();
        Some(r)
    }
    fn frame(&mut self) {
        self.rt.frame(1.0 / 60.0);
        std::thread::sleep(Duration::from_millis(8));
    }
    fn link(&mut self) -> &mut ZeneEngine {
        self.rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap()
    }
    fn run(&mut self, c: Command) {
        self.rt.update(|s, _| s.run(c));
    }
    fn sc(&mut self, c: SurfaceCmd) {
        self.run(Command::Surface(c));
    }
    fn settle(&mut self) {
        let (mut quiet, t0) = (0, Instant::now());
        while quiet < 4 {
            self.frame();
            quiet = if self.link().busy() { 0 } else { quiet + 1 };
            assert!(t0.elapsed() < T, "not settled; status {}", self.rt.state.status);
        }
    }
    fn until(&mut self, what: &str, f: impl Fn(&mut Rig) -> bool) {
        let t0 = Instant::now();
        while !f(self) {
            assert!(t0.elapsed() < T, "timed out waiting for {what}; status {:?}", self.rt.state.status);
            self.frame();
        }
    }
    fn call(&self, cmd: &str, args: Value) -> Value {
        self.second.call(cmd, args.clone(), T).unwrap_or_else(|e| panic!("{cmd} {args}: {e}"))
    }
    fn catalog(&mut self) -> Catalog {
        self.sc(SurfaceCmd::Show(DockTab::Commands));
        self.until("the catalogue", |r| r.rt.state.engine.surface().is_some_and(|v| v.catalog().is_some()));
        self.rt.state.engine.surface().unwrap().catalog().unwrap().clone()
    }
    /// Pick a command, fill its fields by name, send it from the form; the finished run.
    fn form(&mut self, id: &str, fields: &[(&str, &str)]) -> Run {
        self.sc(SurfaceCmd::Pick(id.into()));
        for (n, v) in fields {
            self.sc(SurfaceCmd::Set(n.to_string(), v.to_string()));
        }
        self.sc(SurfaceCmd::Send);
        let seq = self.rt.state.surface_ui.run.unwrap_or_else(|| panic!("{id} not sent: {:?}", self.rt.state.surface_ui.problem));
        self.until(&format!("{id} answered"), |r| r.rt.state.engine.surface().and_then(|v| v.run(seq)).is_some_and(Run::finished));
        self.rt.state.engine.surface().unwrap().run(seq).unwrap().clone()
    }
    fn read(&mut self, k: ReadKind) -> Value {
        self.rt.state.engine.surface().and_then(|v| v.read(k)).cloned().unwrap_or(Value::Null)
    }
    fn click(&mut self, key: &str) {
        let (x, y) = self.rt.find(key).unwrap_or_else(|| panic!("no element {key}"));
        self.rt.pointer_move(x, y);
        self.rt.pointer_down(x, y);
        self.rt.pointer_up(x, y);
        self.frame();
        self.frame();
    }
}

/// A value the schema accepts, for a required argument (ids from the project when it names one).
fn sample(f: &Field, ids: &[(IdKind, String, String)]) -> String {
    let pick = |k: IdKind| ids.iter().find(|x| x.0 == k || (k == IdKind::Target && x.0 == IdKind::Track)).map_or("x".to_string(), |x| x.1.clone());
    match &f.kind {
        FieldKind::Integer { min, max } => format!("{}", min.unwrap_or(0.0).max(0.0).min(max.unwrap_or(f64::MAX)) as i64),
        FieldKind::Number { min, max } => format!("{}", min.unwrap_or(0.0).max(0.0).min(max.unwrap_or(f64::MAX))),
        FieldKind::Bool => "true".into(),
        FieldKind::Choice(c) => c.first().cloned().unwrap_or_default(),
        FieldKind::Text => "x".into(),
        FieldKind::Path => "/nonexistent/w1.wav".into(),
        FieldKind::Id(k) => pick(*k),
        FieldKind::Json => json_sample(&f.schema).to_string(),
    }
}

fn json_sample(s: &Schema) -> Value {
    if let Some(c) = s.choices.first() {
        return c.clone();
    }
    match s.types.first().map(String::as_str) {
        Some("array") => Value::Array(s.items.as_deref().map(|i| vec![json_sample(i)]).unwrap_or_default()),
        Some("object") => Value::Object(s.required.iter().map(|r| (r.clone(), s.props.iter().find(|p| p.0 == *r).map_or(json!(0), |p| json_sample(&p.1)))).collect::<Map<_, _>>()),
        Some("integer") | Some("number") => json!(s.min.unwrap_or(0.0).max(0.0) as i64),
        Some("boolean") => json!(true),
        Some("null") => Value::Null,
        _ => json!("x"),
    }
}

/// Read-only commands safe to run here: no device enumeration (audio, MIDI), no files, network,
/// renders, scans or the engine's windows.
fn safe_read(c: &CommandSpec) -> bool {
    const VERBS: &[&str] = &["get_state", "list", "status", "get", "report", "overview", "depth", "transactions", "roots", "tags", "categories", "sources", "version", "ping", "modes", "options", "state", "usage", "spacers", "collections", "history", "bindings", "families", "locks"];
    const DENY: &[&str] = &["audio.", "midi.", "meter.inputs", "mixer.hardware", "update_check", "telemetry", "crash", "download", "upload", "collab.", "remote.", "osc.", "link.", "surface.mcu", "quit", "export", "render", "bounce", "preview", "peaks", "play", "record", "scan", "reindex", "similar", "thumbnail", "spectrogram", "audible", "measure", "handoff", "commands_list", "surface_report", "id_contract", "window."];
    let verb = c.id.split_once('.').map_or("", |x| x.1);
    !c.mutating && c.requires.is_empty() && c.args.required.is_empty()
        && VERBS.iter().any(|v| verb == *v || verb.ends_with(&format!("_{v}")))
        && !DENY.iter().any(|d| c.id.contains(d))
}

#[test]
fn real_engine_every_command_has_a_form_and_safe_reads_answer() {
    let Some(mut r) = Rig::start("forms") else { return };
    let cat = r.catalog();
    let ids = r.rt.state.engine.surface().unwrap().ids.clone();
    let mut rows = Vec::new();
    let mut fields_total = 0;
    for c in &cat.commands {
        let f = form(c);
        assert_eq!(f.len(), c.args.props.len(), "{}: one field per argument", c.id);
        fields_total += f.len();
        let texts: Vec<String> = f.iter().map(|x| if x.required { sample(x, &ids) } else { String::new() }).collect();
        let args = build_args(&f, &texts).unwrap_or_else(|e| panic!("{}: a schema-valid value was refused by the form: {e:?}", c.id));
        rows.push(json!({"id": c.id, "fields": f.iter().map(|x| json!({"name": x.name, "kind": format!("{:?}", x.kind), "required": x.required})).collect::<Vec<_>>(), "sample_args": args}));
    }
    let mut ran = Vec::new();
    let (mut done, mut refused) = (0, 0);
    for c in cat.commands.iter().filter(|c| safe_read(c)) {
        let run = r.form(&c.id, &[]);
        let outcome = match &run.state {
            RunState::Done(_) => {
                done += 1;
                json!({"id": c.id, "ok": true, "ms": run.took_ms})
            }
            RunState::Failed { kind, message } => {
                assert_ne!(kind, "link", "{}: the link failed: {message}", c.id);
                refused += 1;
                json!({"id": c.id, "ok": false, "kind": kind, "message": message})
            }
            s => panic!("{}: {s:?}", c.id),
        };
        ran.push(outcome);
    }
    eprintln!("real-surface: {} commands in {} groups, {fields_total} fields; {} safe reads run: {done} answered, {refused} refused", cat.commands.len(), cat.groups.len(), ran.len());
    std::fs::write(r.ev.join("forms.json"), serde_json::to_string_pretty(&json!({"engine_version": r.call("control.ping", json!({}))["version"], "commands": cat.commands.len(), "groups": cat.groups.len(), "fields": fields_total, "forms": rows, "safe_reads": ran, "answered": done, "refused": refused})).unwrap()).unwrap();
    assert!(cat.commands.len() >= 900, "the whole surface: {}", cat.commands.len());
    assert!(ran.len() >= 60 && done * 10 >= ran.len() * 8, "{done} of {} safe reads answered", ran.len());
}

#[test]
fn real_engine_generic_edits_tasks_history_and_workflows() {
    let Some(mut r) = Rig::start("shell") else { return };
    let mut m = json!({"engine_version": r.call("control.ping", json!({}))["version"], "audio_device": "Dummy (no sound output)"});
    let _ = r.catalog();
    // A mutating command from the form: the engine, the UI, Undo's name, Undo.
    let before = r.call("transport.get_state", json!({}))["tempo"].as_i64().unwrap();
    let run = r.form("transport.set_tempo", &[("bpm", "137")]);
    assert!(matches!(run.state, RunState::Done(_)), "{run:?}");
    assert_eq!(r.call("transport.get_state", json!({}))["tempo"], 137);
    r.until("the UI's tempo", |r| r.rt.state.project.tempo == 137.0);
    r.settle();
    let h = r.rt.state.engine.history().unwrap();
    assert!(h.undo_label.as_deref().is_some_and(|l| l.contains("Set Tempo")), "{h:?}");
    m["undo_label"] = json!(h.undo_label);
    r.run(Command::Undo);
    r.settle();
    assert_eq!(r.call("transport.get_state", json!({}))["tempo"].as_i64(), Some(before), "undone in the engine");
    r.until("the UI's tempo back", move |r| r.rt.state.project.tempo == before as f32);
    // A refusal, in the engine's words.
    let run = r.form("track.rename", &[("track", "trk-999"), ("name", "x")]);
    assert!(matches!(&run.state, RunState::Failed { kind, .. } if kind == "not_found"), "{run:?}");
    m["refusal"] = json!(run.sentence());
    // A slow scan in Background tasks, cancelled from there.
    let run = r.form("plugin.scan_start", &[("pace_ms", "1000")]);
    assert!(matches!(run.state, RunState::Done(_)), "{run:?}");
    r.sc(SurfaceCmd::Show(DockTab::Tasks));
    r.until("the scan in the panel", |r| r.read(ReadKind::Tasks)["tasks"].as_array().is_some_and(|a| a.iter().any(|t| t["kind"] == "plugin_scan" && t["state"] == "running")));
    r.settle();
    let id = r.read(ReadKind::Tasks)["tasks"].as_array().unwrap().iter().find(|t| t["kind"] == "plugin_scan").unwrap()["id"].as_i64().unwrap();
    r.click(&format!("task-cancel-{id}"));
    r.until("the scan cancelled", |r| r.call("task.list", json!({}))["tasks"].as_array().unwrap().iter().any(|t| t["id"] == id && t["state"] == "cancelled"));
    m["task_cancelled"] = json!(id);
    // The undo history: the record, Undo to Here.
    for bpm in ["121", "122", "123"] {
        r.form("transport.set_tempo", &[("bpm", bpm)]);
    }
    r.sc(SurfaceCmd::Show(DockTab::History));
    r.until("the record", |r| r.read(ReadKind::Transactions)["count"].as_i64().unwrap_or(0) >= 3);
    r.settle();
    let depth0 = r.call("control.undo_depth", json!({}))["depth"].as_i64().unwrap();
    r.sc(SurfaceCmd::UndoRow(1));
    r.sc(SurfaceCmd::Jump(-crate::shell_ui::steps_back_to(1)));
    r.settle();
    assert_eq!(r.call("control.undo_depth", json!({}))["depth"].as_i64().unwrap(), depth0 - 2);
    assert_eq!(r.call("transport.get_state", json!({}))["tempo"], 121);
    r.until("the UI's tempo after the jump", |r| r.rt.state.project.tempo == 121.0);
    m["history_jump"] = json!({"depth_before": depth0, "steps": -2});
    // Workflows: record, run, a failing step skipped, remove.
    r.sc(SurfaceCmd::Show(DockTab::Workflows));
    r.settle();
    r.rt.update(|s, _| s.surface_ui.wf_name = rune::TextEdit::new("w1-real"));
    r.sc(SurfaceCmd::WfRecord);
    r.settle();
    r.form("transport.set_tempo", &[("bpm", "150")]);
    r.sc(SurfaceCmd::WfStop);
    r.sc(SurfaceCmd::Show(DockTab::Workflows));
    r.settle();
    r.until("the workflow listed", |r| r.read(ReadKind::Workflows)["workflows"].as_array().is_some_and(|a| a.iter().any(|w| w["name"] == "w1-real")));
    r.form("transport.set_tempo", &[("bpm", "120")]);
    r.sc(SurfaceCmd::Action("workflow.run".into(), json!({"name": "w1-real"}), "Run workflow".into()));
    r.until("the workflow ran", |r| r.call("transport.get_state", json!({}))["tempo"] == 150);
    let steps = r#"[{"command": "transport.set_tempo", "args": {"bpm": 99}}, {"command": "track.rename", "args": {"track": "trk-999", "name": "x"}}]"#;
    assert!(matches!(r.form("workflow.save", &[("name", "w1-broken"), ("steps", steps)]).state, RunState::Done(_)));
    r.sc(SurfaceCmd::Show(DockTab::Workflows));
    r.sc(SurfaceCmd::Action("workflow.run".into(), json!({"name": "w1-broken"}), "Run workflow".into()));
    r.until("stopped at step 2", |r| r.read(ReadKind::WorkflowStatus)["resumable"] == true);
    m["workflow_stopped"] = r.read(ReadKind::WorkflowStatus)["message"].clone();
    r.settle();
    r.click("wf-skip");
    r.until("finished after the skip", |r| r.read(ReadKind::WorkflowStatus)["skipped_steps"].as_array().is_some_and(|a| !a.is_empty()) && r.read(ReadKind::WorkflowStatus)["resumable"] == false);
    r.sc(SurfaceCmd::WfRemove("w1-broken".into()));
    r.sc(SurfaceCmd::WfConfirm(true));
    r.until("removed", |r| r.call("workflow.list", json!({}))["workflows"].as_array().unwrap().iter().all(|w| w["name"] != "w1-broken"));
    // CPU diagnostics: the engine's mixer.cpu_load, read while the panel shows.
    r.sc(SurfaceCmd::Show(DockTab::Cpu));
    r.until("the CPU load", |r| r.read(ReadKind::CpuLoad)["engine_percent"].is_number());
    r.settle();
    let line = r.rt.elements().into_iter().find(|e| e.key.as_deref() == Some("cpu-line")).and_then(|e| e.text).unwrap_or_default();
    assert!(line.starts_with("Engine ") && line.contains("late periods"), "{line}");
    m["cpu_line"] = json!(line);
    m["requests_on_commands_connection"] = json!(r.link().surface.requests);
    std::fs::write(r.ev.join("shell.json"), serde_json::to_string_pretty(&m).unwrap()).unwrap();
}
