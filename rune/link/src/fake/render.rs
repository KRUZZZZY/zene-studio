//! The fake's render tasks and export settings (Q050-513), copied from the engine's observed
//! behaviour (`0.4.0-alpha.8823`): `render.render` is listed in `task.list` while it runs (kind
//! `render`, title `Render <file>`, state `running`, `progress` -1, cancellable), ends `done`,
//! `failed` or `cancelled`; `task.cancel` ends a running render, which answers `refused` with "the
//! render was cancelled from the task list" and leaves the destination as it was; cancelling an
//! ended task is refused. `export.preset_list` and `export.preset_apply` keep the render settings
//! (sample rate, bit depth, stereo mode) the next render reports. The render always writes a 16-bit
//! WAV at the applied rate: the fake has no encoders, so a FLAC/Ogg/MP3 request gets WAV bytes,
//! which the link's file check must refuse to call success.
//!
//! Test hooks: a render delay that can be changed while serving, a render that "succeeds" without
//! writing (or writes an empty file) so the link's file check is exercised.

use std::path::Path;
use std::sync::Mutex;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use serde_json::{Value, json};

use super::project::FProject;

type Reply = Result<Value, (&'static str, String)>;

/// What a render that claims success does to the file (`Renders::lie`).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Lie {
    None,
    /// Answer success and write nothing.
    NoFile,
    /// Answer success and leave an empty file.
    Empty,
}

#[derive(Clone, Debug)]
struct Task {
    id: i64,
    title: String,
    state: String,
    status: String,
    started_ms: i64,
    finished_ms: i64,
}

#[derive(Clone, Debug)]
struct Preset {
    name: String,
    rate: u32,
    depth: String,
    stereo: String,
}

pub struct Renders {
    tasks: Mutex<Vec<Task>>,
    cancel: Mutex<Vec<i64>>,
    next: AtomicU64,
    delay_ms: AtomicU64,
    lie: Mutex<Lie>,
    presets: Mutex<(Vec<Preset>, Option<String>)>,
    pub applied: AtomicBool,
}

fn now_ms() -> i64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map_or(0, |d| d.as_millis() as i64)
}

impl Renders {
    pub fn new(delay: Duration) -> Renders {
        let presets = vec![Preset { name: "Master 48k".into(), rate: 48_000, depth: "24".into(), stereo: "stereo".into() }];
        Renders { tasks: Mutex::new(Vec::new()), cancel: Mutex::new(Vec::new()), next: AtomicU64::new(1), delay_ms: AtomicU64::new(delay.as_millis() as u64), lie: Mutex::new(Lie::None), presets: Mutex::new((presets, None)), applied: AtomicBool::new(false) }
    }
    pub fn set_delay(&self, d: Duration) {
        self.delay_ms.store(d.as_millis() as u64, Ordering::SeqCst);
    }
    pub fn set_lie(&self, l: Lie) {
        *self.lie.lock().unwrap() = l;
    }
    /// The running renders' task ids.
    pub fn running(&self) -> Vec<i64> {
        self.tasks.lock().unwrap().iter().filter(|t| t.state == "running").map(|t| t.id).collect()
    }

    fn settings(&self) -> (u32, String, String, Option<String>) {
        let p = self.presets.lock().unwrap();
        match p.1.as_ref().and_then(|n| p.0.iter().find(|x| &x.name == n)) {
            Some(x) => (x.rate, x.depth.clone(), x.stereo.clone(), Some(x.name.clone())),
            None => (44_100, "16".into(), "jointstereo".into(), None),
        }
    }

    fn settings_json(&self) -> Value {
        let (rate, depth, stereo, name) = self.settings();
        json!({"active": name.is_some(), "applied_preset": name, "sample_rate": rate, "bit_depth": depth, "stereo_mode": stereo, "name": name.clone().unwrap_or_default(), "format": "", "channels": "", "path": ""})
    }

    /// `task.list`, `task.cancel`, `export.preset_list`, `export.preset_apply`, `export.get_settings`.
    pub fn handle(&self, cmd: &str, args: &Value) -> Option<Reply> {
        Some(match cmd {
            "task.list" => {
                let t = self.tasks.lock().unwrap();
                let list: Vec<Value> = t.iter().map(|t| json!({"id": t.id, "kind": "render", "title": t.title, "state": t.state, "status": t.status, "progress": if t.state == "running" { -1.0 } else { 1.0 },
                    "cancellable": t.state == "running", "started_ms": t.started_ms, "finished_ms": t.finished_ms})).collect();
                Ok(json!({"active": t.iter().filter(|t| t.state == "running").count(), "tasks": list}))
            }
            "task.cancel" => {
                let Some(id) = args["id"].as_i64() else { return Some(Err(("invalid_args", "args: missing required property 'id'".into()))) };
                let t = self.tasks.lock().unwrap();
                match t.iter().find(|t| t.id == id) {
                    None => Err(("not_found", format!("no task {id}"))),
                    Some(t) if t.state != "running" => Err(("refused", format!("task {id} has already ended ({})", t.state))),
                    Some(_) => {
                        self.cancel.lock().unwrap().push(id);
                        Ok(json!({"cancelling": true, "id": id}))
                    }
                }
            }
            "export.get_settings" => Ok(json!({"dither": false, "dither_mode": "off", "loudness_report": false, "src_quality": "linear"})),
            "export.preset_list" => {
                let p = self.presets.lock().unwrap();
                let list: Vec<Value> = p.0.iter().map(|x| json!({"name": x.name, "sample_rate": x.rate, "bit_depth": x.depth, "stereo_mode": x.stereo, "format": "", "channels": ""})).collect();
                drop(p);
                let s = self.settings_json();
                Ok(json!({"count": list.len(), "presets": list, "active": s["active"], "applied_preset": s["applied_preset"], "settings": s}))
            }
            "export.preset_apply" => {
                let name = args["name"].as_str().map(String::from);
                let mut p = self.presets.lock().unwrap();
                if let Some(n) = &name {
                    if !p.0.iter().any(|x| &x.name == n) {
                        return Some(Err(("not_found", format!("no render preset named '{n}'"))));
                    }
                }
                p.1 = name;
                drop(p);
                self.applied.store(true, Ordering::SeqCst);
                Ok(self.settings_json())
            }
            _ => return None,
        })
    }

    /// `render.render` (blocks this connection's thread, as the engine's deferred reply does).
    pub fn render(&self, project: &FProject, args: &Value) -> Reply {
        let out = args["out"].as_str().ok_or(("invalid_args", "args: missing required property 'out'".to_string()))?.to_string();
        if !Path::new(&out).is_absolute() {
            return Err(("invalid_args", "'out' must be an absolute path".into()));
        }
        let format = args["format"].as_str().unwrap_or("wav").to_string();
        if !["wav", "flac", "ogg", "mp3"].contains(&format.as_str()) {
            return Err(("invalid_args", format!("args: property 'format' must be one of wav, flac, ogg, mp3 (got '{format}')")));
        }
        let id = self.next.fetch_add(1, Ordering::SeqCst) as i64;
        let title = format!("Render {}", Path::new(&out).file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default());
        self.tasks.lock().unwrap().push(Task { id, title, state: "running".into(), status: String::new(), started_ms: now_ms(), finished_ms: 0 });
        let end = |state: &str, status: &str| {
            if let Some(t) = self.tasks.lock().unwrap().iter_mut().find(|t| t.id == id) {
                t.state = state.into();
                t.status = status.into();
                t.finished_ms = now_ms();
            }
        };
        let t0 = Instant::now();
        while t0.elapsed() < Duration::from_millis(self.delay_ms.load(Ordering::SeqCst)) {
            if self.cancel.lock().unwrap().contains(&id) {
                let why = "the render was cancelled from the task list";
                end("cancelled", why);
                return Err(("refused", format!("the render failed (exit 9): {why}")));
            }
            std::thread::sleep(Duration::from_millis(5));
        }
        let dir_ok = Path::new(&out).parent().is_some_and(|d| d.is_dir());
        if !dir_ok {
            let why = format!("Could not open file {out} for writing.");
            end("failed", &why);
            return Err(("refused", format!("the render failed (exit 1): {why}")));
        }
        let (rate, depth, stereo, preset) = self.settings();
        let mut a = args.clone();
        a["rate"] = json!(rate);
        let mut r = super::transport::render(project, &a).inspect_err(|e| end("failed", &e.1))?;
        match *self.lie.lock().unwrap() {
            Lie::NoFile => {
                let _ = std::fs::remove_file(&out);
            }
            Lie::Empty => {
                let _ = std::fs::write(&out, b"");
            }
            Lie::None => {
                let sha = crate::media::sha256_file(Path::new(&out)).unwrap_or_default();
                r["sha256"] = json!(sha);
            }
        }
        end("done", "");
        r["format"] = json!(format);
        r["bit_depth"] = json!(depth);
        r["stereo_mode"] = json!(stereo);
        r["applied_preset"] = json!(preset.unwrap_or_default());
        Ok(r)
    }
}
