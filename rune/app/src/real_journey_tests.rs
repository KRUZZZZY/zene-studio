//! Q050-516 on the real engine (gated on `ZENE_ENGINE_BIN`; prints `DID NOT RUN` without it): the
//! first-session journey through the UI's own commands on a serve-mode engine in a sandbox (own HOME,
//! own `--config`, Dummy audio device: NO SOUND), measured for the adoption packet:
//!
//! - start: spawn to the engine's Ready, and to the UI's first usable model;
//! - each journey step: from the command to the UI settled on the engine's answer (UI-observed);
//! - frame wall times of the headless view (no GPU work: the window's rendering is not in them);
//! - memory: the engine's VmRSS and VmHWM at the start and the end; this test process's (the UI model,
//!   view and link, plus the test harness: an upper bound for the UI without its GPU and window);
//! - the accessibility tree at each step on real engine data (a11y_tests::violations).
//!
//! Evidence: `$ZENE_ENGINE_EVIDENCE/real-journey/metrics.json`. Measurements, with one assertion per
//! step that it happened in the engine; budgets are compared in rune/ADOPTION-PACKET.md, not here.

use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use rune::{Env, Runtime};
use serde_json::{Value, json};
use zene_link::runtime::Sandbox;
use zene_link::transport::default_transport;
use zene_link::{ConnOptions, Connection, EngineSpec, Session, SessionOptions};

use crate::command::Command;
use crate::engine::Engine;
use crate::export::{ExportCmd, RangeChoice};
use crate::library::LibKind;
use crate::model::*;
use crate::state::*;
use crate::ui;
use crate::zene::ZeneEngine;

const T: Duration = Duration::from_secs(60);
const FRAME: Duration = Duration::from_millis(16);

fn kb(pid: &str, field: &str) -> Option<u64> {
    let text = std::fs::read_to_string(format!("/proc/{pid}/status")).ok()?;
    text.lines().find(|l| l.starts_with(field)).and_then(|l| l.split_whitespace().nth(1)).and_then(|v| v.parse().ok())
}

fn memory(pid: &str) -> Value {
    json!({"vm_rss_mb": kb(pid, "VmRSS:").map(|k| k as f64 / 1024.0), "vm_hwm_mb": kb(pid, "VmHWM:").map(|k| k as f64 / 1024.0)})
}

fn pct(v: &[f64], p: f64) -> f64 {
    let mut v = v.to_vec();
    if v.is_empty() {
        return 0.0;
    }
    v.sort_by(|a, b| a.partial_cmp(b).unwrap());
    v[((v.len() - 1) as f64 * p).round() as usize]
}

fn spread(v: &[f64]) -> Value {
    json!({"n": v.len(), "p50": pct(v, 0.5), "p95": pct(v, 0.95), "max": pct(v, 1.0)})
}

struct Rig {
    rt: Runtime<App>,
    second: Connection,
    frames_ms: Vec<f64>,
    steps: Vec<Value>,
    a11y: Vec<String>,
}

impl Rig {
    fn frame(&mut self) {
        let t0 = Instant::now();
        self.rt.frame(1.0 / 60.0);
        self.frames_ms.push(t0.elapsed().as_secs_f64() * 1000.0);
        std::thread::sleep(FRAME);
    }
    fn link(&mut self) -> &mut ZeneEngine {
        self.rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap()
    }
    fn settle(&mut self) {
        let (mut quiet, t0) = (0, Instant::now());
        while quiet < 3 {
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
    /// Run a command; the step's time is until `done` holds on the UI's model of the engine.
    fn step(&mut self, name: &str, c: Command, done: impl Fn(&mut Rig) -> bool) {
        let t0 = Instant::now();
        self.rt.update(|s, _| s.run(c));
        self.until(name, done);
        let ms = t0.elapsed().as_secs_f64() * 1000.0;
        self.settle();
        let v = crate::a11y_tests::violations(&self.rt, name);
        self.a11y.extend(v);
        self.steps.push(json!({"step": name, "ui_observed_ms": ms}));
    }
    fn call(&self, cmd: &str, args: Value) -> Value {
        self.second.call(cmd, args.clone(), T).unwrap_or_else(|e| panic!("{cmd} {args}: {e}"))
    }
}

fn base() -> Option<(PathBuf, PathBuf)> {
    let bin = std::env::var_os("ZENE_ENGINE_BIN").map(PathBuf::from)?;
    let base = std::env::var_os("ZENE_ENGINE_EVIDENCE").map(PathBuf::from).unwrap_or_else(|| std::env::temp_dir().join(format!("zene-rune-real-{}", std::process::id())));
    Some((bin, base))
}

fn start(bin: &Path, ev: &Path, m: &mut Value) -> (Rig, String) {
    let sb = Sandbox::create(&ev.join("sandbox")).unwrap();
    let spec = EngineSpec { config: Some(sb.config.clone()), env: sb.env.clone(), cwd: Some(sb.root.clone()), ..EngineSpec::new(bin) };
    let opts = SessionOptions { runtime_dir: Some(PathBuf::from(format!("/tmp/zrj-{}", std::process::id()))), log_dir: Some(ev.join("ui")), ready_timeout: T, spawn_timeout: T, state_poll: Duration::from_millis(200), ..Default::default() };
    let t0 = Instant::now();
    let mut e = ZeneEngine::start(Session::supervise(spec, opts));
    e.session.wait_ready(T).expect("the engine reaches Ready");
    let ready = t0.elapsed();
    let model = e.take_reload().expect("the first model");
    let first_model = t0.elapsed();
    let pid = e.session.pid().expect("a supervised engine has a pid").to_string();
    let sock = e.session.socket_path();
    let mut app = App::with(model, Box::new(e));
    app.zoom_fit();
    let mut rt = Runtime::new(app, ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
    rt.on_key = Some(crate::on_key);
    rt.poll = Some(crate::poll);
    let t1 = Instant::now();
    rt.frame(1.0 / 60.0);
    let first_frame = t1.elapsed();
    let second = Connection::open(&*default_transport(), &sock, ConnOptions::default()).unwrap();
    m["start"] = json!({"spawn_to_ready_ms": ready.as_secs_f64() * 1000.0, "spawn_to_first_model_ms": first_model.as_secs_f64() * 1000.0,
        "first_headless_frame_ms": first_frame.as_secs_f64() * 1000.0, "note": "headless view: no window, no GPU"});
    (Rig { rt, second, frames_ms: Vec::new(), steps: Vec::new(), a11y: Vec::new() }, pid)
}

#[test]
fn real_engine_first_session_journey_measured() {
    let Some((bin, base)) = base() else {
        eprintln!("DID NOT RUN real_engine_first_session_journey_measured: set ZENE_ENGINE_BIN (see rune/README.md)");
        return;
    };
    let ev = base.join("real-journey");
    let _ = std::fs::remove_dir_all(&ev);
    std::fs::create_dir_all(&ev).unwrap();
    let mut m = json!({"audio_device": "Dummy (no sound output): nothing was played", "machine_load": std::fs::read_to_string("/proc/loadavg").unwrap_or_default().trim()});
    let (mut r, pid) = start(&bin, &ev, &mut m);
    r.settle();
    m["engine_version"] = r.call("control.ping", json!({}))["version"].clone();
    m["memory_at_start"] = json!({"engine": memory(&pid), "ui_test_process": memory("self")});

    r.step("new project", Command::NewProject, |r| r.rt.state.project.tracks.iter().all(|t| t.kind == TrackKind::Master || t.kind == TrackKind::Bus) || r.rt.state.engine.file_info().is_some_and(|f| f.file.is_none()));
    r.step("instrument list", Command::LibKind(Some(LibKind::Instrument)), |r| r.rt.state.engine.library().is_some_and(|l| !l.items.is_empty()));
    let items = r.rt.state.engine.library().unwrap().items.clone();
    let inst = items.iter().find(|i| i.problem.is_none() && i.name.to_lowercase().contains("tripleosc")).or_else(|| items.iter().find(|i| i.problem.is_none())).expect("a loadable instrument").clone();
    r.rt.state.lib_sel = Some(inst.key.clone());
    let tracks0 = r.rt.state.project.tracks.len();
    r.step("add instrument track", Command::LibAddSelected, move |r| r.rt.state.project.tracks.len() > tracks0);
    let track = r.rt.state.project.tracks.iter().rev().find(|t| t.kind == TrackKind::Instrument).expect("the new instrument track").id;
    r.step("new MIDI clip", Command::NewMidiClip { track, tick: 0 }, move |r| r.rt.state.project.clips.iter().any(|c| c.track == track && c.is_midi()));
    let clip = r.rt.state.project.clips.iter().find(|c| c.track == track && c.is_midi()).unwrap().id;
    r.step("open piano roll", Command::OpenPianoRoll(clip), move |r| r.rt.state.pr_clip == Some(clip));
    for (i, pitch) in [60u8, 64, 67, 72].iter().enumerate() {
        let n = i + 1;
        r.step(&format!("add note {n}"), Command::AddNote { clip, start: i as i64 * TPB, len: TPB, pitch: *pitch, vel: 100 }, move |r| r.rt.state.project.clip(clip).is_some_and(|c| c.notes().len() == n));
    }
    let eclip = r.link().engine_clip(clip).unwrap_or_default().to_string();
    let notes = r.call("note.list", json!({"clip": eclip}));
    assert_eq!(notes["notes"].as_array().map_or(0, |a| a.len()), 4, "the engine holds the four notes: {notes}");
    r.step("loop bar 1", Command::SetLoop { start: 0, end: BAR }, |r| r.rt.state.project.loop_region.is_some_and(|l| l.end == BAR));
    r.step("play", Command::Play, |r| r.rt.state.playing());
    let playing_from = r.frames_ms.len();
    let t0 = Instant::now();
    while t0.elapsed() < Duration::from_secs(2) {
        r.frame();
    }
    let playing_frames = r.frames_ms[playing_from..].to_vec();
    r.step("stop", Command::Stop, |r| !r.rt.state.playing());
    r.step("mixer", Command::ShowMixer, |r| r.rt.state.dock_tab == DockTab::Mixer);
    r.step("own channel", Command::OwnChannel(track), move |r| r.rt.state.engine.mixer_view().and_then(|m| m.strip(track)).is_some_and(|s| s.channel.as_deref().is_some_and(|c| c != "ch-0")));
    r.step("fader -6 dB", Command::SetVolume(track, -6.0), move |r| r.rt.state.project.track(track).is_some_and(|t| (t.volume_db + 6.0).abs() < 0.05));
    r.until("the effect catalogue", |r| r.rt.state.engine.mixer_view().is_some_and(|m| !m.catalog.is_empty()));
    let amp = r.rt.state.engine.mixer_view().unwrap().catalog.iter().find(|e| e.name == "Amplifier").expect("the built-in Amplifier").device.clone();
    let ch = r.rt.state.engine.mixer_view().unwrap().strip(track).and_then(|s| s.channel.clone()).unwrap();
    r.step("insert effect", Command::InsertEffect { target: ch, device: amp }, move |r| r.rt.state.engine.mixer_view().and_then(|m| m.strip(track)).is_some_and(|s| s.chains.iter().any(|c| c.devices.iter().any(|d| d.name == "Amplifier"))));
    r.step("record panel", Command::ShowRecord, |r| r.rt.state.dock_tab == DockTab::Record && r.rt.state.engine.recording().is_some_and(|v| v.input.is_some()));
    let song = ev.join("journey.mmpz");
    let p = song.clone();
    r.step("save as", Command::SaveAsPath(song.display().to_string()), move |r| r.rt.state.engine.file_info().is_some_and(|f| f.file.as_ref() == Some(&p) && !f.modified));
    assert!(song.exists(), "the project file was written");
    // Render bar 1 offline (an offline render, never an audible check).
    r.rt.update(|s, _| s.run(Command::Export(ExportCmd::Open)));
    r.until("the engine's render settings", |r| r.link().render.info.settings.is_some());
    let wav = ev.join("journey.wav");
    for c in [ExportCmd::Format("wav".into()), ExportCmd::Path(wav.display().to_string()), ExportCmd::Range(RangeChoice::Bars), ExportCmd::Bars("1".into(), "1".into())] {
        r.rt.update(move |s, _| s.run(Command::Export(c)));
    }
    let t0 = Instant::now();
    r.rt.update(|s, _| s.run(Command::Export(ExportCmd::Start)));
    r.until("the render", |r| r.link().render.last.is_some() && !r.link().render.running());
    r.steps.push(json!({"step": "render bar 1 (offline)", "ui_observed_ms": t0.elapsed().as_secs_f64() * 1000.0}));
    assert!(wav.exists(), "the render wrote its file; status {}", r.rt.state.status);

    m["memory_at_end"] = json!({"engine": memory(&pid), "ui_test_process": memory("self")});
    let step_ms: Vec<f64> = r.steps.iter().filter_map(|s| s["ui_observed_ms"].as_f64()).collect();
    m["steps"] = json!(r.steps);
    m["step_ui_observed_ms"] = spread(&step_ms);
    m["frames_ms_whole_journey"] = spread(&r.frames_ms);
    m["frames_ms_while_playing"] = spread(&playing_frames);
    m["accessibility_violations_on_real_data"] = json!(r.a11y);
    std::fs::write(ev.join("metrics.json"), serde_json::to_string_pretty(&m).unwrap()).unwrap();
    eprintln!("real-journey metrics: {}", serde_json::to_string_pretty(&m).unwrap());
    assert!(r.a11y.is_empty(), "accessibility on the real engine: {:#?}", r.a11y);
    let _ = r.link().session.exit(zene_link::ExitChoice::Discard);
}
