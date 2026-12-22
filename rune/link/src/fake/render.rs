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
    /// W19: the encoder a preset sets, if it does.
    bit_rate: Option<i64>,
    level: Option<i64>,
}

/// W19: the bit rates and the highest FLAC level the engine's encoders take (`export.get_settings`, measured).
pub const BIT_RATES: &[i64] = &[64, 128, 160, 192, 256, 320];
pub const LEVEL_MAX: i64 = 8;

/// W19: the encoder settings of a request beside its format, refused in the engine's words.
pub fn encoder(a: &Value, format: &str) -> Result<(), (&'static str, String)> {
    let bad = |m: String| Err(("invalid_args", m));
    if let Some(b) = a["bit_rate"].as_i64() {
        if !BIT_RATES.contains(&b) {
            return bad("bit_rate: value not in the allowed set".into());
        }
        if !format.is_empty() && !["mp3", "ogg"].contains(&format) {
            return bad(format!("bit_rate is for mp3 and ogg: a {format} file has none"));
        }
    }
    if let Some(l) = a["compression_level"].as_i64() {
        if l > LEVEL_MAX {
            return bad(format!("compression_level: {l} is above the maximum {LEVEL_MAX}"));
        }
        if !format.is_empty() && format != "flac" {
            return bad(format!("compression_level is for flac: a {format} file has none"));
        }
    }
    Ok(())
}

pub struct Renders {
    tasks: Mutex<Vec<Task>>,
    cancel: Mutex<Vec<i64>>,
    next: AtomicU64,
    delay_ms: AtomicU64,
    lie: Mutex<Lie>,
    presets: Mutex<(Vec<Preset>, Option<String>)>,
    pub applied: AtomicBool,
    /// W5: the export options that outlive one render: (dither mode, resampling quality, loudness report).
    opts: Mutex<(String, String, bool)>,
}

fn now_ms() -> i64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map_or(0, |d| d.as_millis() as i64)
}

/// The engine's export option choices (`export.get_settings`, measured).
const DITHER: &[&str] = &["off", "tpdf", "noise_shaped"];
const SRC: &[&str] = &["linear", "sinc_fastest", "sinc_medium", "sinc_best"];

impl Renders {
    pub fn new(delay: Duration) -> Renders {
        let presets = vec![Preset { name: "Master 48k".into(), rate: 48_000, depth: "24".into(), stereo: "stereo".into(), bit_rate: None, level: None }];
        Renders { tasks: Mutex::new(Vec::new()), cancel: Mutex::new(Vec::new()), next: AtomicU64::new(1), delay_ms: AtomicU64::new(delay.as_millis() as u64), lie: Mutex::new(Lie::None), presets: Mutex::new((presets, None)), applied: AtomicBool::new(false), opts: Mutex::new(("off".into(), "linear".into(), false)) }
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

    /// The encoder the applied preset sets.
    fn encoders(&self) -> (Option<i64>, Option<i64>) {
        let p = self.presets.lock().unwrap();
        p.1.as_ref().and_then(|n| p.0.iter().find(|x| &x.name == n)).map_or((None, None), |x| (x.bit_rate, x.level))
    }

    fn opts_json(&self) -> Value {
        let o = self.opts.lock().unwrap();
        let (rate, level) = self.encoders();
        json!({"bit_rate": rate.unwrap_or(160), "bit_rate_choices": BIT_RATES, "compression_level": level.unwrap_or(5), "compression_level_max": LEVEL_MAX, "dither": o.0 != "off", "dither_mode": o.0, "dither_mode_choices": DITHER, "loudness_report": o.2, "src_quality": o.1, "src_quality_choices": SRC})
    }

    fn settings_json(&self) -> Value {
        let (rate, depth, stereo, name) = self.settings();
        let (bit_rate, level) = self.encoders();
        json!({"active": name.is_some(), "applied_preset": name, "bit_rate": bit_rate, "compression_level": level, "sample_rate": rate, "bit_depth": depth, "stereo_mode": stereo, "name": name.clone().unwrap_or_default(), "format": "", "channels": "", "path": ""})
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
            "export.get_settings" => Ok(self.opts_json()),
            "export.set_dither" => {
                let mode = args["mode"].as_str().map(String::from).or_else(|| args["dither"].as_bool().map(|d| if d { "tpdf".into() } else { "off".into() }));
                match mode {
                    Some(m) if DITHER.contains(&m.as_str()) => {
                        self.opts.lock().unwrap().0 = m;
                        Ok(self.opts_json())
                    }
                    Some(m) => Err(("invalid_args", format!("args: property 'mode' must be one of off, tpdf, noise_shaped (got '{m}')"))),
                    None => Err(("invalid_args", "one of 'mode' or 'dither' is required".into())),
                }
            }
            "export.set_src_quality" => match args["src_quality"].as_str() {
                Some(q) if SRC.contains(&q) => {
                    self.opts.lock().unwrap().1 = q.into();
                    Ok(self.opts_json())
                }
                q => Err(("invalid_args", format!("src_quality must be one of {} (got {q:?})", SRC.join(", ")))),
            },
            "export.set_loudness_report" => match args["enabled"].as_bool() {
                Some(on) => {
                    self.opts.lock().unwrap().2 = on;
                    Ok(self.opts_json())
                }
                None => Err(("invalid_args", "args: missing required property 'enabled'".into())),
            },
            "export.preset_add" => {
                let name = args["name"].as_str().unwrap_or("").trim().to_string();
                let rate = args["sample_rate"].as_i64().unwrap_or(0);
                if name.is_empty() {
                    return Some(Err(("invalid_args", "args: missing required property 'name'".into())));
                }
                if !(44_100..=192_000).contains(&rate) {
                    return Some(Err(("invalid_args", format!("sample_rate {rate} is outside 44100..192000"))));
                }
                if let Err(e) = encoder(args, args["format"].as_str().unwrap_or("")) {
                    return Some(Err(e));
                }
                let mut p = self.presets.lock().unwrap();
                let replaced = p.0.iter().any(|x| x.name == name);
                p.0.retain(|x| x.name != name);
                p.0.push(Preset { name: name.clone(), rate: rate as u32, depth: args["bit_depth"].as_str().unwrap_or("16").into(), stereo: args["stereo_mode"].as_str().unwrap_or("stereo").into(), bit_rate: args["bit_rate"].as_i64(), level: args["compression_level"].as_i64() });
                Ok(json!({"name": name, "replaced": replaced, "sample_rate": rate, "bit_depth": args["bit_depth"], "stereo_mode": args["stereo_mode"], "bit_rate": args["bit_rate"], "compression_level": args["compression_level"]}))
            }
            "export.preset_remove" => {
                let name = args["name"].as_str().unwrap_or("");
                let mut p = self.presets.lock().unwrap();
                if !p.0.iter().any(|x| x.name == name) {
                    return Some(Err(("not_found", format!("no render preset named '{name}'"))));
                }
                p.0.retain(|x| x.name != name);
                Ok(json!({"name": name, "count": p.0.len()}))
            }
            "export.preset_list" => {
                let p = self.presets.lock().unwrap();
                let list: Vec<Value> = p.0.iter().map(|x| json!({"name": x.name, "sample_rate": x.rate, "bit_depth": x.depth, "stereo_mode": x.stereo, "format": "", "channels": "", "bit_rate": x.bit_rate, "compression_level": x.level})).collect();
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
        encoder(args, &format)?;
        // As the engine (W11, measured): a surround export needs a surround master and a WAV.
        if args["channels"] == "surround" {
            let master = project.channels.iter().find(|c| c.master).map(|c| c.id.clone()).unwrap_or_default();
            if !project.w11.format.get(&master).is_some_and(|f| ["lcr", "quad", "5.1", "7.1"].contains(&f.as_str())) {
                return Err(("invalid_args", "a surround export needs a surround master bus, and the master is stereo: set the master's format (5.1, 7.1, quad or LCR) or export stereo".into()));
            }
            if format != "wav" {
                return Err(("invalid_args", "a surround export is WAV only".into()));
            }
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
        let (set, level) = self.encoders();
        r["bit_rate"] = json!(args["bit_rate"].as_i64().or(set).filter(|_| ["mp3", "ogg"].contains(&format.as_str())));
        r["compression_level"] = json!(args["compression_level"].as_i64().or(level).filter(|_| format == "flac"));
        r["loop_repeats"] = json!(args["loop_repeats"].as_i64().unwrap_or(1));
        r["stereo_mode"] = json!(stereo);
        r["applied_preset"] = json!(preset.unwrap_or_default());
        Ok(r)
    }
}
