//! Q050-515 on the real engine (gated on `ZENE_ENGINE_BIN`; prints `DID NOT RUN` without it). One
//! engine in a sandbox (own HOME, Dummy audio device: NO SOUND), started `--engine --editors` on a
//! PRIVATE headless X display this test starts itself (`Xvnc`, no TCP, no VNC port, a display number
//! from 150 up that nothing else holds) and stops; it never uses DISPLAY or WAYLAND_DISPLAY from the
//! environment. Without `Xvnc` the editor windows half prints `DID NOT RUN` and the engine runs
//! without editors (the unavailable path is checked instead). No render is made (a render child
//! ignores the sandbox's config: see the Q050-513 report), so audio is shown by the engine's meters.
//!
//! Fixture (through a second connection, as another client): Tri (TripleOscillator, a MIDI clip with
//! a note on every beat of bars 1-2, a channel of its own, an Amplifier on its track), Vst (the
//! in-tree VST3 test instrument) and Fx (a sample track with the in-tree CLAP gain effect). Then:
//! - the UI's instrument and effect parameters equal `dsp.get_state` read afresh (0 differences);
//! - a key step, a typed value and a 60-frame drag from the UI each reach the engine (ack times; the
//!   drag is ONE engine undo step and one UI step; one Undo restores it); another client's
//!   `plugin.param_set` shows in the UI;
//! - playing, Tri's meter moves; its three oscillators set to 0 from the UI, the meter rests;
//! - editors: the VST3 instrument's and the CLAP effect's open (on top: no Rune window here; the
//!   parent relation is `rune/ci/editor_check.py`'s job), come to the front (same window), close by
//!   button, close from another client (event), close with their device (`host`); the built-in
//!   Amplifier refuses with the engine's reason;
//! - automation: the UI's last parameter edit is the engine's `automation.last_touched`, a lane drawn
//!   on it survives save and reopen with the edited values;
//! - lifecycle: the engine killed, the restarted engine has no editor open and the UI says none.
//!
//! Evidence: `$ZENE_ENGINE_EVIDENCE/real-plugins/` (`metrics.json`, protocol logs, the project).

use std::path::{Path, PathBuf};
use std::process::{Child, Command as Proc, Stdio};
use std::time::{Duration, Instant};

use rune::{Env, Runtime};
use serde_json::{Value, json};
use zene_link::runtime::Sandbox;
use zene_link::transport::default_transport;
use zene_link::{ConnOptions, Connection, EngineSpec, Session, SessionOptions};

use crate::command::Command;
use crate::engine::Engine;
use crate::plugins::PluginCmd;
use crate::state::*;
use crate::ui;
use crate::zene::ZeneEngine;

const T: Duration = Duration::from_secs(60);
const FRAME: Duration = Duration::from_millis(16);

/// A headless Xvnc this test started (and only that one is ever stopped).
struct PrivateDisplay {
    child: Child,
    pub name: String,
    pub runtime: PathBuf,
}

impl PrivateDisplay {
    fn start(dir: &Path) -> Result<PrivateDisplay, String> {
        let taken = |n: u32| Path::new(&format!("/tmp/.X11-unix/X{n}")).exists() || Path::new(&format!("/tmp/.X{n}-lock")).exists();
        let n = (150 + std::process::id() % 40..199).find(|n| !taken(*n)).ok_or("no free display number from 150")?;
        let runtime = dir.join("xrun");
        std::fs::create_dir_all(&runtime).map_err(|e| e.to_string())?;
        let log = std::fs::File::create(dir.join("xvnc.log")).map_err(|e| e.to_string())?;
        let mut cmd = Proc::new("Xvnc");
        cmd.args([format!(":{n}"), "-SecurityTypes".into(), "None".into(), "-localhost".into(), "-rfbport".into(), "-1".into(), "-rfbunixpath".into(), dir.join("vnc.sock").display().to_string(), "-nolisten".into(), "tcp".into(), "-geometry".into(), "1600x1000".into(), "-depth".into(), "24".into()])
            .env_remove("DISPLAY").env_remove("WAYLAND_DISPLAY").stdout(Stdio::from(log.try_clone().map_err(|e| e.to_string())?)).stderr(Stdio::from(log));
        std::os::unix::process::CommandExt::process_group(&mut cmd, 0);
        let mut child = cmd.spawn().map_err(|e| format!("Xvnc: {e}"))?;
        let t0 = Instant::now();
        while t0.elapsed() < Duration::from_secs(10) {
            if std::os::unix::net::UnixStream::connect(format!("/tmp/.X11-unix/X{n}")).is_ok() {
                return Ok(PrivateDisplay { child, name: format!(":{n}"), runtime });
            }
            if child.try_wait().ok().flatten().is_some() {
                break;
            }
            std::thread::sleep(Duration::from_millis(50));
        }
        let _ = child.kill();
        let _ = child.wait();
        Err(format!("Xvnc did not come up on :{n} (log in {})", dir.display()))
    }

    /// The environment that puts an engine on this display and nowhere else: its own runtime
    /// directory (no Wayland socket, no session bus) and the audio servers silenced.
    fn env(&self) -> Vec<(String, String)> {
        let rt = self.runtime.display().to_string();
        vec![
            ("DISPLAY".into(), self.name.clone()),
            ("WAYLAND_DISPLAY".into(), "zene-no-wayland".into()),
            ("XDG_RUNTIME_DIR".into(), rt.clone()),
            ("XDG_SESSION_TYPE".into(), "x11".into()),
            ("DBUS_SESSION_BUS_ADDRESS".into(), format!("unix:path={rt}/no-session-bus")),
            ("PULSE_SERVER".into(), "unix:/nonexistent".into()),
            ("PIPEWIRE_REMOTE".into(), "/nonexistent".into()),
            ("JACK_NO_START_SERVER".into(), "1".into()),
            ("NO_AT_BRIDGE".into(), "1".into()),
        ]
    }
}

impl Drop for PrivateDisplay {
    fn drop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
    }
}

fn call(c: &Connection, cmd: &str, args: Value) -> Value {
    c.call(cmd, args.clone(), T).unwrap_or_else(|e| panic!("{cmd} {args}: {e}"))
}

struct Rig {
    rt: Runtime<App>,
    second: Connection,
}

impl Rig {
    fn frame(&mut self) {
        self.rt.frame(1.0 / 60.0);
        std::thread::sleep(FRAME);
    }
    fn link(&mut self) -> &mut ZeneEngine {
        self.rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap()
    }
    fn run(&mut self, c: Command) {
        self.rt.update(|s, _| s.run(c));
    }
    fn settle(&mut self) {
        let (mut quiet, t0) = (0, Instant::now());
        while quiet < 4 {
            self.frame();
            quiet = if self.link().busy() { 0 } else { quiet + 1 };
            assert!(t0.elapsed() < T, "not settled; status {}", self.rt.state.status);
        }
    }
    fn until(&mut self, what: &str, f: impl Fn(&mut Rig) -> bool) -> Duration {
        let t0 = Instant::now();
        while !f(self) {
            assert!(t0.elapsed() < T, "timed out waiting for {what}; status {:?}", self.rt.state.status);
            self.frame();
        }
        t0.elapsed()
    }
    fn id(&self, name: &str) -> crate::model::TrackId {
        self.rt.state.project.tracks.iter().find(|t| t.name == name).unwrap_or_else(|| panic!("no track {name}")).id
    }
    fn param(&self, target: &str, plugin: &str, index: i64) -> Option<f64> {
        self.rt.state.param_of(target, plugin, index).map(|p| p.value)
    }
    fn undo_depth(&self) -> i64 {
        call(&self.second, "control.undo_depth", json!({}))["depth"].as_i64().unwrap()
    }
    fn editors(&self) -> Vec<Value> {
        call(&self.second, "plugin.editor_get_state", json!({}))["editors"].as_array().cloned().unwrap_or_default()
    }
    /// Every parameter of `target` (its instrument and its devices) where the UI and the engine,
    /// read afresh on the second connection, differ.
    fn diffs(&mut self, target: &str) -> Vec<String> {
        self.settle();
        let v = call(&self.second, "dsp.get_state", json!({"target": target}));
        let mut out = Vec::new();
        for c in v["chains"].as_array().into_iter().flatten() {
            let mut devices: Vec<(&str, &Value)> = c["devices"].as_array().into_iter().flatten().map(|d| (d["id"].as_str().unwrap_or(""), d)).collect();
            if c["instrument"].is_object() {
                devices.push(("inst", &c["instrument"]));
            }
            for (id, d) in devices {
                for p in d["parameters"].as_array().into_iter().flatten() {
                    let (i, e) = (p["index"].as_i64().unwrap(), p["value"].as_f64().unwrap());
                    match self.param(target, id, i) {
                        Some(u) if (u - e).abs() < 1e-6 => {}
                        u => out.push(format!("{target}/{id} {} [{i}]: ui {u:?} engine {e}", p["name"])),
                    }
                }
            }
        }
        out
    }
    fn check(&mut self, target: &str, step: &str, steps: &mut Vec<Value>) {
        let d = self.diffs(target);
        steps.push(json!({"step": step, "target": target, "differences": d}));
        assert!(d.is_empty(), "after {step}: {d:?}");
    }
}

fn pct(v: &mut [f64], p: f64) -> f64 {
    if v.is_empty() {
        return 0.0;
    }
    v.sort_by(|a, b| a.partial_cmp(b).unwrap());
    v[((v.len() - 1) as f64 * p).round() as usize]
}

#[test]
fn real_engine_plugin_parameters_editors_automation_and_lifecycle() {
    let Some(bin) = std::env::var_os("ZENE_ENGINE_BIN").map(PathBuf::from) else {
        eprintln!("DID NOT RUN real_engine_plugin_parameters_editors_automation_and_lifecycle: set ZENE_ENGINE_BIN (see rune/README.md)");
        return;
    };
    let base = std::env::var_os("ZENE_ENGINE_EVIDENCE").map(PathBuf::from).unwrap_or_else(|| std::env::temp_dir().join(format!("zene-rune-real-{}", std::process::id())));
    let ev = base.join("real-plugins");
    let _ = std::fs::remove_dir_all(&ev);
    std::fs::create_dir_all(&ev).unwrap();
    eprintln!("real-plugins: evidence in {}", ev.display());
    let mut m = json!({"audio_device": "Dummy (no sound output): nothing was played; audio is shown by the engine's meters, no render was made"});
    let display = match PrivateDisplay::start(&ev) {
        Ok(d) => Some(d),
        Err(e) => {
            eprintln!("DID NOT RUN (editor windows) real_engine_plugin_parameters_editors_automation_and_lifecycle: {e}; the engine runs without editors");
            m["editor_windows"] = json!(format!("not run: {e}"));
            None
        }
    };
    let sb = Sandbox::create(&ev.join("sandbox")).unwrap();
    let mut spec = EngineSpec { config: Some(sb.config.clone()), env: sb.env.clone(), cwd: Some(sb.root.clone()), ..EngineSpec::new(&bin) };
    if let Some(d) = &display {
        zene_link::editors::ask_for_editors(&mut spec);
        spec.env.extend(d.env());
    }
    let opts = SessionOptions { runtime_dir: Some(PathBuf::from(format!("/tmp/zrp-{}", std::process::id()))), log_dir: Some(ev.join("ui")), ready_timeout: T, spawn_timeout: T, ..Default::default() };
    let e = ZeneEngine::start(Session::supervise(spec, opts));
    let mut e = e;
    let model = e.take_reload().expect("the first model");
    let mut app = App::with(model, Box::new(e));
    app.zoom_fit();
    let mut rt = Runtime::new(app, ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
    rt.on_key = Some(crate::on_key);
    rt.poll = Some(crate::poll);
    let sock = rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap().session.socket_path();
    let second = Connection::open(&*default_transport(), &sock, ConnOptions::default()).unwrap();
    let mut r = Rig { rt, second, };
    let ping = call(&r.second, "control.ping", json!({}));
    m["engine_version"] = ping["version"].clone();
    m["ping_editors"] = json!({"editors": ping["editors"], "editors_reason": ping["editors_reason"]});
    r.settle();
    let mut steps = Vec::new();

    // ---- fixture, as another client ----
    let data = bin.parent().unwrap().join("tests/data");
    let (clap_dir, vst3_dir) = (data.join("clap-test-plugin"), data.join("vst3-test-instrument"));
    let hosted = clap_dir.join("clap-test-gain.clap").exists() && vst3_dir.join("vst3-test-instrument.vst3").exists();
    let tri = call(&r.second, "track.add", json!({"type": "instrument", "name": "Tri", "instrument": "tripleoscillator"}))["id"].as_str().unwrap().to_string();
    let clip = call(&r.second, "clip.add", json!({"track": tri, "position": 0, "length": 384, "name": "Tri clip"}));
    let notes: Vec<Value> = (0..8).map(|i| json!({"key": 57, "position": i * 48, "length": 44, "velocity": 100})).collect();
    call(&r.second, "note.add_many", json!({"clip": clip["id"].as_str().or(clip["clip"].as_str()), "notes": notes}));
    let effects = call(&r.second, "plugin.list", json!({"kind": "effect"}));
    let amp_dev = effects["devices"].as_array().unwrap().iter().find(|d| d["display_name"] == "Amplifier").unwrap()["id"].as_str().unwrap().to_string();
    let amp = call(&r.second, "plugin.load", json!({"target": tri, "device": amp_dev}))["id"].as_str().unwrap().to_string();
    let (mut vst, mut fx_track, mut clap) = (None, None, None);
    if hosted {
        call(&r.second, "plugin.paths_set", json!({"format": "clap", "dirs": [clap_dir]}));
        call(&r.second, "plugin.paths_set", json!({"format": "vst3", "dirs": [vst3_dir]}));
        call(&r.second, "plugin.rescan", json!({}));
        let list = |fmt: &str| call(&r.second, "plugin.list", json!({"format": fmt}))["devices"].as_array().cloned().unwrap_or_default();
        let gain = list("clap").into_iter().find(|d| d["clap_id"] == "org.lmms.test.clap-gain").expect("the CLAP gain fixture")["id"].as_str().unwrap().to_string();
        let inst = list("vst3").into_iter().find(|d| d["display_name"] == "Zene VST3 Test Instrument").expect("the VST3 instrument fixture")["id"].as_str().unwrap().to_string();
        let v = call(&r.second, "track.add", json!({"type": "instrument", "name": "Vst"}))["id"].as_str().unwrap().to_string();
        call(&r.second, "plugin.load", json!({"target": v, "device": inst}));
        let f = call(&r.second, "track.add", json!({"type": "sample", "name": "Fx"}))["id"].as_str().unwrap().to_string();
        clap = Some(call(&r.second, "plugin.load", json!({"target": f, "device": gain}))["id"].as_str().unwrap().to_string());
        vst = Some(v);
        fx_track = Some(f);
    } else {
        eprintln!("real-plugins: the in-tree CLAP/VST3 fixtures are not under {}: hosted plug-ins not run", data.display());
        m["hosted_fixtures"] = json!("not found: not run");
    }
    call(&r.second, "transport.set_tempo", json!({"bpm": 120}));
    r.settle();
    let tri_id = r.id("Tri");
    r.run(Command::SelectTrack(tri_id));
    r.run(Command::OwnChannel(tri_id));
    r.until("Tri's channel", |r| r.rt.state.project.track(tri_id).is_some_and(|t| t.strip));
    r.until("Tri's instrument", |r| r.param(&tri, "inst", 0).is_some());
    r.check(&tri, "open", &mut steps);
    if let (Some(v), Some(f)) = (&vst, &fx_track) {
        r.until("the hosted devices", |r| r.param(v, "inst", 0).is_some());
        r.check(v, "open", &mut steps);
        r.check(f, "open", &mut steps);
    }

    // ---- parameters from the UI ----
    r.run(Command::ShowDevice(Some((tri.clone(), "inst".into()))));
    r.settle();
    let d0 = r.undo_depth();
    let t0 = Instant::now();
    let k = format!("param-slider-{tri}-inst-0");
    r.rt.update(move |_, tx| tx.focus(k, true));
    r.frame();
    r.rt.key(rune::KeyEvent { key: rune::Key::Right, mods: rune::Mods::default() });
    let step_ack = r.until("the key step", |r| call(&r.second, "plugin.param_get", json!({"target": tri, "plugin": "inst", "index": 0}))["parameter"]["value"] == 34.0);
    r.check(&tri, "key step on Osc 1 volume", &mut steps);
    r.rt.update(|s, _| s.run(Command::Plugin(PluginCmd::Typed { target: tri.clone(), plugin: "inst".into(), index: 2, text: "-12".into() })));
    r.check(&tri, "typed Osc 1 coarse detuning -12", &mut steps);
    r.rt.update(|s, _| s.run(Command::Plugin(PluginCmd::Typed { target: tri.clone(), plugin: "inst".into(), index: 2, text: "40".into() })));
    let refused = r.rt.state.status.clone();
    assert!(refused.contains("goes from -24 to 24"), "{refused}");
    // A 60-frame drag on Osc 1 volume: one engine undo step, one UI step.
    let before_drag = r.undo_depth();
    let ui_steps = r.rt.state.undo.len();
    let sent0 = r.link().editors.stream_sent;
    for i in 0..=60 {
        let begin = i == 0;
        let value = 34.0 + i as f64;
        r.rt.update(|s, _| s.run(Command::Plugin(PluginCmd::Drag { target: tri.clone(), plugin: "inst".into(), index: 0, value, begin })));
        r.frame();
    }
    r.rt.update(|s, _| s.run(Command::Plugin(PluginCmd::DragEnd { cancel: false })));
    r.settle();
    let streamed = r.link().editors.stream_sent - sent0;
    let mut acks: Vec<f64> = r.link().log.lock().unwrap().calls.iter().filter(|c| c.0 == "plugin.param_set").map(|c| c.1 as f64).collect();
    let drag = json!({"frames": 61, "param_set_sent": streamed, "engine_undo_steps": r.undo_depth() - before_drag, "ui_steps": r.rt.state.undo.len() - ui_steps,
        "final_engine": call(&r.second, "plugin.param_get", json!({"target": tri, "plugin": "inst", "index": 0}))["parameter"]["value"], "ack_ms_p50": pct(&mut acks, 0.5), "ack_ms_p95": pct(&mut acks, 0.95), "ack_ms_max": pct(&mut acks, 1.0)});
    eprintln!("real-plugins: drag {drag}");
    assert_eq!((drag["engine_undo_steps"].as_i64(), drag["ui_steps"].as_u64()), (Some(1), Some(1)), "{drag}");
    assert_eq!(drag["final_engine"], 94.0, "{drag}");
    r.check(&tri, "drag Osc 1 volume to 94", &mut steps);
    r.run(Command::Undo);
    r.until("the drag undone", |r| r.param(&tri, "inst", 0) == Some(34.0));
    r.check(&tri, "undo the drag", &mut steps);
    m["parameters"] = json!({"key_step_seen_by_engine_ms": step_ack.as_secs_f64() * 1000.0, "typed_refusal": refused, "drag": drag, "engine_steps_for_key_typed_drag_undo": r.undo_depth() - d0, "since_ms": t0.elapsed().as_millis() as u64});
    // Another client's edit shows.
    call(&r.second, "plugin.param_set", json!({"target": tri, "plugin": amp, "index": 2, "value": 150.0}));
    let other = r.until("another client's value", |r| r.param(&tri, &amp, 2) == Some(150.0));
    m["another_client_shown_ms"] = json!(other.as_secs_f64() * 1000.0);
    r.check(&tri, "another client's Amplifier volume", &mut steps);

    // ---- audio: the engine's meters while playing (its raw post-fader RMS, not the UI's ballistics) ----
    let ch = r.link().engine_channel(tri_id).expect("Tri's channel").to_string();
    let rms = |r: &mut Rig| r.link().telemetry().levels.iter().find(|l| l.0 == ch).map_or(0.0, |l| l.1);
    let vols: Vec<i64> = r.rt.state.param_of(&tri, "inst", 0).map(|_| ()).and_then(|_| r.rt.state.engine.plugins()?.instrument(&tri).cloned()).map(|d| d.params.iter().filter(|p| p.name.starts_with("Osc ") && p.name.ends_with(" volume")).map(|p| p.index).collect()).unwrap_or_default();
    assert_eq!(vols.len(), 3, "TripleOscillator's three volumes: {vols:?}");
    r.run(Command::Play);
    let mut peak = 0.0f32;
    let t1 = Instant::now();
    while t1.elapsed() < Duration::from_secs(2) {
        r.frame();
        peak = peak.max(rms(&mut r));
    }
    for &i in &vols {
        r.rt.update(|s, _| s.run(Command::Plugin(PluginCmd::Typed { target: tri.clone(), plugin: "inst".into(), index: i, text: "0".into() })));
    }
    r.settle();
    let t2 = Instant::now();
    while t2.elapsed() < Duration::from_millis(600) {
        r.frame();
    }
    let mut silent_max = 0.0f32;
    let t3 = Instant::now();
    while t3.elapsed() < Duration::from_millis(1500) {
        r.frame();
        silent_max = silent_max.max(rms(&mut r));
    }
    r.run(Command::Stop);
    m["meters"] = json!({"tri_channel_rms_peak_playing": peak, "tri_channel_rms_max_with_oscillators_at_0": silent_max, "oscillator_volume_indices": vols, "scale": "the engine's post-fader RMS (mixer.meters), linear"});
    eprintln!("real-plugins: meters {}", m["meters"]);
    assert!(peak > 0.01 && silent_max < 1e-4, "{}", m["meters"]);
    for _ in 0..vols.len() {
        r.run(Command::Undo);
        r.settle();
    }
    r.check(&tri, "oscillators back", &mut steps);

    // ---- editors ----
    let amp_open = r.rt.state.engine.plugin_ask(crate::plugins::Ask::OpenEditor { target: tri.clone(), plugin: amp.clone() });
    r.settle();
    let amp_note = r.rt.state.engine.plugins().and_then(|p| p.note(&tri, &amp).map(String::from));
    m["builtin_editor"] = json!({"asked": amp_open, "note": amp_note});
    if display.is_some() {
        assert!(amp_note.as_deref().is_some_and(|n| n.contains("no editor of its own")), "{amp_note:?}");
    } else {
        assert!(amp_open.as_ref().is_err_and(|e| e.contains("--engine-editors")) || amp_note.is_some(), "{amp_open:?} {amp_note:?}");
    }
    if let (Some(_), Some(v), Some(f), Some(cfx)) = (&display, &vst, &fx_track, &clap) {
        let t4 = Instant::now();
        r.run(Command::Plugin(PluginCmd::OpenEditor { target: v.clone(), plugin: "inst".into() }));
        let opened = r.until("the VST3 editor", |r| r.rt.state.engine.plugins().is_some_and(|p| p.editor(v, "inst").is_some()));
        let first = r.editors();
        assert_eq!(first.len(), 1, "{first:?}");
        assert_eq!(first[0]["on_top"], true, "no Rune window here: on top ({first:?})");
        r.run(Command::Plugin(PluginCmd::OpenEditor { target: v.clone(), plugin: "inst".into() }));
        r.settle();
        assert_eq!(r.editors(), first, "brought to the front: the same window");
        r.run(Command::Plugin(PluginCmd::CloseEditor { target: v.clone(), plugin: "inst".into() }));
        r.until("closed by the button", |r| r.rt.state.engine.plugins().is_some_and(|p| p.open.is_empty()));
        assert!(r.editors().is_empty());
        r.run(Command::Plugin(PluginCmd::OpenEditor { target: v.clone(), plugin: "inst".into() }));
        r.until("reopened", |r| r.rt.state.engine.plugins().is_some_and(|p| !p.open.is_empty()));
        call(&r.second, "plugin.editor_close", json!({"target": v, "plugin": "inst"}));
        let other_close = r.until("another client's close", |r| r.rt.state.engine.plugins().is_some_and(|p| p.open.is_empty()));
        // The CLAP effect's editor goes with its device.
        r.run(Command::Plugin(PluginCmd::OpenEditor { target: f.clone(), plugin: cfx.clone() }));
        r.until("the CLAP editor", |r| r.rt.state.engine.plugins().is_some_and(|p| p.editor(f, cfx).is_some()));
        let fid = r.id("Fx");
        r.run(Command::SelectTrack(fid));
        r.run(Command::RemoveEffect { target: f.clone(), plugin: cfx.clone() });
        r.until("closed with its device", |r| r.rt.state.engine.plugins().is_some_and(|p| p.open.is_empty() && p.note(f, cfx).is_some()));
        let host_note = r.rt.state.engine.plugins().unwrap().note(f, cfx).unwrap().to_string();
        r.run(Command::Undo);
        r.settle();
        r.run(Command::Plugin(PluginCmd::OpenEditor { target: v.clone(), plugin: "inst".into() }));
        r.until("open for the restart", |r| r.rt.state.engine.plugins().is_some_and(|p| !p.open.is_empty()));
        m["editors"] = json!({"vst3_open_ms": opened.as_secs_f64() * 1000.0, "placement": first[0], "other_client_close_seen_ms": other_close.as_secs_f64() * 1000.0, "clap_closed_with_device": host_note, "since_ms": t4.elapsed().as_millis() as u64});
        eprintln!("real-plugins: editors {}", m["editors"]);
    }

    // ---- automation, save and reopen ----
    r.rt.update(|s, _| s.run(Command::Plugin(PluginCmd::Typed { target: tri.clone(), plugin: "inst".into(), index: 1, text: "-40".into() })));
    r.settle();
    let touched = call(&r.second, "automation.last_touched", json!({}));
    m["automation_last_touched"] = touched.clone();
    let lane = r.second.call("automation.lane_add", json!({"track": touched["track"], "parameter": touched["parameter"]}), T);
    let drawn = lane.as_ref().ok().map(|_| r.second.call("automation.draw_shape", json!({"track": touched["track"], "parameter": touched["parameter"], "start": 0, "end": 384, "shape": "sine"}), T));
    m["automation_lane"] = json!({"lane_add": format!("{lane:?}"), "draw_shape": format!("{drawn:?}")});
    r.settle();
    let song = ev.join("plugins.mmpz");
    call(&r.second, "project.save", json!({"path": song}));
    let saved_tri = call(&r.second, "dsp.get_state", json!({"target": tri}));
    let saved_vst = vst.as_ref().map(|v| call(&r.second, "dsp.get_state", json!({"target": v})));
    let auto_before = call(&r.second, "automation.get_state", json!({}));

    // ---- lifecycle: the engine killed, restarted with the saved file ----
    r.until("the link knows the saved file", |r| r.link().session.project().file.is_some() && !r.link().session.project().modified());
    let pid = r.link().session.pid().expect("our engine's pid");
    let cmdline = std::fs::read_to_string(format!("/proc/{pid}/cmdline")).unwrap_or_default().replace('\0', " ");
    assert!(cmdline.contains("--engine") && cmdline.contains(&sock.display().to_string()), "pid {pid} is our engine: {cmdline}");
    Proc::new("kill").args(["-9", &pid.to_string()]).status().unwrap();
    r.until("the engine restarted", |r| r.link().session.status().is_ready() && r.link().session.pid().is_some_and(|p| p != pid));
    r.settle();
    let reconnected = Connection::open(&*default_transport(), &r.link().session.socket_path(), ConnOptions::default()).unwrap();
    r.second = reconnected;
    r.until("the instruments reread", |r| r.param(&tri, "inst", 1).is_some());
    let after = r.rt.state.engine.plugins().map(|p| p.open.len());
    assert_eq!(after, Some(0), "a restarted engine has no editor open and the UI says so");
    assert!(r.editors().is_empty());
    let reopened_tri = call(&r.second, "dsp.get_state", json!({"target": tri}));
    assert_eq!(reopened_tri["chains"][0]["instrument"]["parameters"], saved_tri["chains"][0]["instrument"]["parameters"], "the instrument's parameters survive save and reopen");
    assert_eq!(r.param(&tri, "inst", 1), Some(-40.0));
    r.check(&tri, "after restart with the saved file", &mut steps);
    if let (Some(v), Some(sv)) = (&vst, &saved_vst) {
        let rv = call(&r.second, "dsp.get_state", json!({"target": v}));
        m["vst3_after_reopen"] = json!({"saved": sv["chains"][0]["instrument"], "reopened": rv["chains"][0]["instrument"]});
        assert_eq!(rv["chains"][0]["instrument"]["parameters"], sv["chains"][0]["instrument"]["parameters"], "the VST3 instrument's parameters survive");
        r.check(v, "VST3 after restart", &mut steps);
    }
    let auto_after = call(&r.second, "automation.get_state", json!({}));
    m["automation_survives_reopen"] = json!(auto_after == auto_before);
    m["steps"] = json!(steps);
    m["poll_reads_while_editors_open"] = json!(r.link().editors.polls);
    std::fs::write(ev.join("metrics.json"), serde_json::to_string_pretty(&m).unwrap()).unwrap();
    assert!(lane.is_ok(), "automation.lane_add on the touched parameter: {lane:?}");
    assert_eq!(auto_after, auto_before, "the automation lane survives save and reopen");
    let _ = r.link().stop_if_clean();
    drop(display);
}
