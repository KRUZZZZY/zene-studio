//! Q050-513 on the real engine (gated on `ZENE_ENGINE_BIN`; prints `DID NOT RUN` without it). The
//! engine runs in a sandbox (own HOME, Dummy audio device): NO SOUND is played anywhere; every render
//! is offline and measured from its file.
//!
//! `real_engine_render_export_workflow`, all through the UI's commands: renders of the whole song
//! and of the loop as WAV, bars as FLAC, Ogg and MP3, each file read back (container, header length
//! against the expected one, SHA-256 against the engine's, WAV sound windows) and checked again here
//! independently; a heavy render during which the UI renames a track (answered while the render
//! runs), frames keep their pace and the card shows the engine's running task; a cancel through the
//! task list that leaves the old file; a destination Rune refuses before sending and one the engine
//! refuses (a symlink loop); a render of muted tracks said to be silent; a render preset chosen in
//! the UI (48 kHz in the file) and undone through Undo. Evidence: `$ZENE_ENGINE_EVIDENCE/real-export/`
//! (the files, `metrics.json` with every report and the engine's replies, protocol logs).

use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use rune::{Env, Runtime};
use serde_json::{Value, json};
use zene_link::export::Outcome;
use zene_link::runtime::Sandbox;
use zene_link::transport::default_transport;
use zene_link::{ConnOptions, Connection, EngineSpec, Session, SessionOptions};

use crate::command::Command;
use crate::export::{ExportCmd, RangeChoice};
use crate::state::*;
use crate::ui;
use crate::zene::ZeneEngine;

const T: Duration = Duration::from_secs(120);
const FRAME: Duration = Duration::from_millis(16);

fn call(c: &Connection, cmd: &str, args: Value) -> Value {
    c.call(cmd, args.clone(), T).unwrap_or_else(|e| panic!("{cmd} {args}: {e}"))
}

struct Rig {
    rt: Runtime<App>,
    second: Connection,
    ev: PathBuf,
}

impl Rig {
    fn frame(&mut self) -> Duration {
        let t0 = Instant::now();
        self.rt.frame(1.0 / 60.0);
        let took = t0.elapsed();
        std::thread::sleep(FRAME);
        took
    }
    fn link(&mut self) -> &mut ZeneEngine {
        self.rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap()
    }
    fn ex(&mut self, c: ExportCmd) {
        self.rt.update(|s, _| s.run(Command::Export(c)));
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
    fn until(&mut self, what: &str, f: impl Fn(&mut Rig) -> bool) {
        let t0 = Instant::now();
        while !f(self) {
            assert!(t0.elapsed() < T, "timed out waiting for {what}; status {:?}", self.rt.state.status);
            self.frame();
        }
    }
    /// Open the question with this file (and range), render, confirm a replace if asked.
    fn render(&mut self, name: &str, format: &str, range: RangeChoice, bars: Option<(&str, &str)>) {
        self.ex(ExportCmd::Open);
        self.until("the engine's render settings", |r| r.link().render.info.settings.is_some());
        self.ex(ExportCmd::Format(format.into()));
        self.ex(ExportCmd::Path(self.ev.join(name).display().to_string()));
        self.ex(ExportCmd::Range(range));
        if let Some((a, b)) = bars {
            self.ex(ExportCmd::Bars(a.into(), b.into()));
        }
        self.ex(ExportCmd::Start);
        if self.rt.state.export.dialog.as_ref().is_some_and(|d| d.overwrite.is_some()) {
            self.ex(ExportCmd::ConfirmOverwrite);
        }
        assert!(self.rt.state.export.dialog.is_none(), "the question closed: {:?}", self.rt.state.export.dialog.as_ref().and_then(|d| d.problem.clone()));
    }
    /// Frames until the render ends; its outcome and the frame times meanwhile.
    fn finish(&mut self) -> (crate::export::Finished, Vec<f64>) {
        let (t0, mut frames) = (Instant::now(), Vec::new());
        while self.link().render.running() {
            frames.push(self.frame().as_secs_f64() * 1000.0);
            assert!(t0.elapsed() < T, "the render never ended");
        }
        self.frame();
        (self.link().render.last.clone().unwrap(), frames)
    }
}

fn done(f: &crate::export::Finished) -> zene_link::export::FileReport {
    match &f.outcome {
        Outcome::Done(r) => r.clone(),
        o => panic!("{}: {o:?}", f.req.out.display()),
    }
}

/// The file checked again here, independently of the UI's check: container, header, hash.
fn independent(path: &Path, reply_sha: &str) -> Value {
    let bytes = std::fs::read(path).unwrap();
    let kind = zene_link::media::sniff(&bytes).unwrap_or("unknown");
    let sha = zene_link::media::sha256_file(path).unwrap();
    let header = match kind {
        "wav" => zene_link::wav::analyze(path).ok().map(|w| w.to_json()),
        "flac" => zene_link::media::flac_info(&bytes).map(|i| json!({"sample_rate": i.sample_rate, "channels": i.channels, "frames": i.frames, "duration_s": i.duration_s()})),
        "ogg" => zene_link::media::ogg_vorbis_info(&bytes).map(|i| json!({"sample_rate": i.sample_rate, "channels": i.channels, "frames": i.frames, "duration_s": i.duration_s()})),
        _ => None,
    };
    assert_eq!(sha, reply_sha, "{}: the hash equals the engine's", path.display());
    json!({"path": path.display().to_string(), "bytes": bytes.len(), "container": kind, "first_bytes": format!("{:02x?}", &bytes[..bytes.len().min(8)]), "sha256": sha, "header": header})
}

fn pct(v: &[f64], p: f64) -> f64 {
    let mut v = v.to_vec();
    if v.is_empty() {
        return 0.0;
    }
    v.sort_by(|a, b| a.partial_cmp(b).unwrap());
    v[((v.len() - 1) as f64 * p).round() as usize]
}

#[test]
fn real_engine_render_export_workflow() {
    let Some(bin) = std::env::var_os("ZENE_ENGINE_BIN").map(PathBuf::from) else {
        eprintln!("DID NOT RUN real_engine_render_export_workflow: set ZENE_ENGINE_BIN (see rune/README.md)");
        return;
    };
    let base = std::env::var_os("ZENE_ENGINE_EVIDENCE").map(PathBuf::from).unwrap_or_else(|| std::env::temp_dir().join(format!("zene-rune-real-{}", std::process::id())));
    let ev = base.join("real-export");
    let _ = std::fs::remove_dir_all(&ev);
    std::fs::create_dir_all(&ev).unwrap();
    eprintln!("real-export: evidence in {}", ev.display());
    let sb = Sandbox::create(&ev.join("sandbox")).unwrap();
    let spec = EngineSpec { config: Some(sb.config.clone()), env: sb.env.clone(), cwd: Some(sb.root.clone()), ..EngineSpec::new(&bin) };
    let opts = SessionOptions { runtime_dir: Some(PathBuf::from(format!("/tmp/zrx-{}", std::process::id()))), log_dir: Some(ev.join("ui")), ready_timeout: T, spawn_timeout: T, state_poll: Duration::from_millis(200), ..Default::default() };
    let mut e = ZeneEngine::start(Session::supervise(spec, opts));
    let model = crate::engine::Engine::take_reload(&mut e).expect("the first model");
    let mut app = App::with(model, Box::new(e));
    app.zoom_fit();
    let mut rt = Runtime::new(app, ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
    rt.on_key = Some(crate::on_key);
    rt.poll = Some(crate::poll);
    let sock = rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap().session.socket_path();
    let second = Connection::open(&*default_transport(), &sock, ConnOptions::default()).unwrap();
    let mut r = Rig { rt, second, ev: ev.clone() };
    let mut m = json!({"audio_device": "Dummy (no sound output): nothing was played; every render is offline", "engine_version": call(&r.second, "control.ping", json!({}))["version"]});
    let mut reports = serde_json::Map::new();

    // The fixture, from another connection: Notes (a note on every beat of bars 1-4) and Silent (an
    // empty clip), each on a channel of its own; tempo 120; the loop on bars 2-3.
    call(&r.second, "project.new", json!({}));
    let mut tracks = Vec::new();
    for name in ["Notes", "Silent"] {
        let t = call(&r.second, "track.add", json!({"type": "instrument", "name": name, "instrument": "tripleoscillator"}))["id"].as_str().unwrap().to_string();
        let ch = call(&r.second, "mixer.add_channel", json!({}));
        let ch = ch["channel"].as_str().or(ch["id"].as_str()).unwrap().to_string();
        call(&r.second, "track.set_mixer_channel", json!({"track": t, "channel": ch}));
        let clip = call(&r.second, "clip.add", json!({"track": t, "position": 0, "length": 768}));
        let clip = clip["id"].as_str().or(clip["clip"].as_str()).unwrap().to_string();
        if name == "Notes" {
            let notes: Vec<Value> = (0..16).map(|i| json!({"key": 57, "position": i * 48, "length": 40, "velocity": 100})).collect();
            call(&r.second, "note.add_many", json!({"clip": clip, "notes": notes}));
        }
        tracks.push(t);
    }
    call(&r.second, "transport.set_tempo", json!({"bpm": 120}));
    call(&r.second, "transport.loop_set", json!({"enabled": true, "start_ticks": 192, "end_ticks": 576}));
    call(&r.second, "project.save", json!({"path": ev.join("export.mmpz")}));
    r.settle();
    r.until("the fixture in the UI", |r| r.rt.state.project.tracks.iter().any(|t| t.name == "Silent") && r.rt.state.project.loop_region.is_some_and(|l| l.enabled));

    // 1. The whole song as WAV: 4 bars end exactly on bar 4, so the engine renders 5 bars (10 s).
    let t_open = Instant::now();
    r.render("song.wav", "wav", RangeChoice::Song, None);
    let (f, frames) = r.finish();
    let rep = done(&f);
    assert!((rep.duration_s.unwrap() - 10.0).abs() < 0.05, "{:?}", rep.duration_s);
    let a = rep.audio.clone().unwrap();
    assert!(a.non_silent_windows >= 70 && a.peak > 0.01, "{}", a.to_json());
    assert!(r.link().render.info.formats_from_engine, "the formats came from the engine's schema");
    m["formats"] = json!(r.link().render.info.formats);
    m["schema_bytes"] = json!(r.link().render.schema_bytes);
    m["song_render"] = json!({"reply_ms": f.reply_ms, "open_to_done_ms": t_open.elapsed().as_secs_f64() * 1000.0, "frame_p95_ms": pct(&frames, 0.95), "frames": frames.len()});
    reports.insert("song.wav".into(), json!({"report": rep.to_json(), "independent": independent(&rep.path, &rep.sha256)}));

    // 2. The loop region (bars 2-3): exactly 4 s.
    r.render("loop.wav", "wav", RangeChoice::Loop, None);
    let rep = done(&r.finish().0);
    assert!((rep.duration_s.unwrap() - 4.0).abs() < 0.05 && rep.silent() == Some(false), "{:?}", rep.to_json());
    reports.insert("loop.wav".into(), json!({"report": rep.to_json(), "independent": independent(&rep.path, &rep.sha256)}));

    // 3. Bars 1-2 as FLAC, Ogg and MP3: the container asked for; FLAC and Ogg lengths from their headers.
    for fmt in ["flac", "ogg", "mp3"] {
        if !r.link().render.info.formats.iter().any(|f| f == fmt) {
            m[format!("{fmt}_skipped")] = json!("this engine build has no encoder for it");
            continue;
        }
        r.render(&format!("bars.{fmt}"), fmt, RangeChoice::Bars, Some(("1", "2")));
        let rep = done(&r.finish().0);
        assert_eq!(rep.format, fmt);
        if fmt != "mp3" {
            assert!((rep.duration_s.unwrap() - 4.0).abs() < 0.05, "{fmt}: {:?}", rep.duration_s);
        }
        reports.insert(format!("bars.{fmt}"), json!({"report": rep.to_json(), "independent": independent(&rep.path, &rep.sha256)}));
    }

    // 3b. The notes muted (before the heavy tracks, which sound everywhere): the loop renders silent, and the card says so.
    call(&r.second, "track.set_mute", json!({"track": tracks[0], "muted": true}));
    r.settle();
    r.render("muted.wav", "wav", RangeChoice::Loop, None);
    let rep = done(&r.finish().0);
    assert_eq!(rep.silent(), Some(true), "{:?}", rep.to_json());
    assert!(r.rt.state.status.contains("SILENT"), "{}", r.rt.state.status);
    reports.insert("muted.wav".into(), json!({"report": rep.to_json()}));
    call(&r.second, "track.set_mute", json!({"track": tracks[0], "muted": false}));
    r.settle();

    // 4. A heavy render: the UI renames a track while it runs; the rename is answered first.
    for k in 0..24 {
        let t = call(&r.second, "track.add", json!({"type": "instrument", "name": format!("Heavy {k}"), "instrument": "tripleoscillator"}))["id"].as_str().unwrap().to_string();
        for b in (0..32).step_by(4) {
            let c = call(&r.second, "clip.add", json!({"track": t, "position": b * 192, "length": 768}));
            let notes: Vec<Value> = (0..64).map(|i| json!({"key": 40 + k, "position": i * 12, "length": 10, "velocity": 100})).collect();
            call(&r.second, "note.add_many", json!({"clip": c["id"].as_str().or(c["clip"].as_str()), "notes": notes}));
        }
    }
    r.settle();
    r.render("heavy.wav", "wav", RangeChoice::Song, None);
    let started = Instant::now();
    r.until("the engine's task running", |r| r.link().render.job.as_ref().is_some_and(|j| j.task.as_ref().is_some_and(|t| t.state == "running")));
    let task_seen_ms = started.elapsed().as_secs_f64() * 1000.0;
    let silent_id = r.rt.state.project.tracks.iter().find(|t| t.name == "Silent").unwrap().id;
    r.run(Command::SelectTrack(silent_id));
    r.run(Command::Rename("Renamed during render".into()));
    let t_rename = Instant::now();
    let mut renamed_during = None;
    let mut frames = Vec::new();
    while r.link().render.running() {
        frames.push(r.frame().as_secs_f64() * 1000.0);
        if renamed_during.is_none() && call(&r.second, "track.overview", json!({}))["tracks"].as_array().unwrap().iter().any(|t| t["name"] == "Renamed during render") {
            renamed_during = Some((t_rename.elapsed().as_secs_f64() * 1000.0, r.link().render.running()));
        }
        assert!(started.elapsed() < T);
    }
    let f = r.link().render.last.clone().unwrap();
    let rep = done(&f);
    let (rename_ms, still_rendering) = renamed_during.expect("the rename reached the engine");
    assert!(still_rendering, "the rename was answered while the render ran ({rename_ms:.0} ms; render {:?} ms)", f.reply_ms);
    assert!(pct(&frames, 0.95) < 50.0, "frames kept their pace: p95 {}", pct(&frames, 0.95));
    m["heavy_render"] = json!({"reply_ms": f.reply_ms, "task_seen_ms": task_seen_ms, "rename_reached_engine_ms": rename_ms, "frames": frames.len(), "frame_p50_ms": pct(&frames, 0.5), "frame_p95_ms": pct(&frames, 0.95), "frame_max_ms": pct(&frames, 1.0),
        "task_polls": "every 250 ms on the commands connection", "duration_s": rep.duration_s});
    reports.insert("heavy.wav".into(), json!({"report": rep.to_json()}));

    // 5. Cancel the heavy render through the engine's task list: the older file stays.
    let keep = ev.join("cancel.wav");
    std::fs::write(&keep, b"the previous file").unwrap();
    r.render("cancel.wav", "wav", RangeChoice::Song, None);
    r.until("the engine's task running", |r| r.link().render.job.as_ref().is_some_and(|j| j.task.as_ref().is_some_and(|t| t.state == "running")));
    r.ex(ExportCmd::Cancel);
    let f = r.finish().0;
    match &f.outcome {
        Outcome::Cancelled(why) => m["cancel"] = json!({"engine_said": why, "reply_ms": f.reply_ms}),
        Outcome::Done(_) => {
            // The render ended before the cancel arrived: said, not hidden (a fast machine).
            m["cancel"] = json!("the render finished before the cancel reached the engine");
            panic!("the cancel came too late on this machine: {:?}", f.reply_ms);
        }
        o => panic!("{o:?}"),
    }
    assert_eq!(std::fs::read(&keep).unwrap(), b"the previous file");
    let tasks = call(&r.second, "task.list", json!({}));
    assert!(tasks["tasks"].as_array().unwrap().iter().any(|t| t["title"] == "Render cancel.wav" && t["state"] == "cancelled"), "{tasks}");
    assert!(r.rt.state.status.contains("cancelled"), "{}", r.rt.state.status);

    // 6. Destinations: one Rune refuses before sending; one the engine refuses (a symlink loop).
    let renders_before = call(&r.second, "task.list", json!({}))["tasks"].as_array().unwrap().len();
    r.ex(ExportCmd::Open);
    r.ex(ExportCmd::Path(ev.join("no-such-folder/x.wav").display().to_string()));
    r.ex(ExportCmd::Start);
    let problem = r.rt.state.export.dialog.as_ref().and_then(|d| d.problem.clone()).unwrap_or_default();
    assert!(problem.contains("does not exist"), "{problem}");
    r.ex(ExportCmd::CloseDialog);
    assert_eq!(call(&r.second, "task.list", json!({}))["tasks"].as_array().unwrap().len(), renders_before, "nothing reached the engine");
    #[cfg(unix)]
    {
        let _ = std::os::unix::fs::symlink(ev.join("loop-b.wav"), ev.join("loop-a.wav"));
        let _ = std::os::unix::fs::symlink(ev.join("loop-a.wav"), ev.join("loop-b.wav"));
    }
    r.render("loop-a.wav", "wav", RangeChoice::Bars, Some(("1", "1")));
    let f = r.finish().0;
    match &f.outcome {
        Outcome::Failed(why) => {
            assert!(why.contains("symbolic links"), "{why}");
            m["engine_refusal"] = json!(why);
        }
        o => panic!("{o:?}"),
    }
    m["preflight_refusal"] = json!(problem);

    // 8. A render preset chosen in the UI: the file has its rate; Undo takes the choice back.
    call(&r.second, "export.preset_add", json!({"name": "Hi 48k", "sample_rate": 48000, "bit_depth": "24", "stereo_mode": "stereo"}));
    r.ex(ExportCmd::Open);
    r.until("the preset list", |r| r.link().render.info.presets.iter().any(|p| p == "Hi 48k"));
    r.ex(ExportCmd::Preset(Some("Hi 48k".into())));
    r.until("the preset applied", |r| r.link().render.info.settings.as_ref().is_some_and(|s| s.sample_rate == 48_000));
    r.ex(ExportCmd::CloseDialog);
    r.render("hi.wav", "wav", RangeChoice::Bars, Some(("1", "1")));
    let rep = done(&r.finish().0);
    assert_eq!((rep.sample_rate, rep.preset.as_str()), (Some(48_000), "Hi 48k"));
    assert!((rep.duration_s.unwrap() - 2.0).abs() < 0.05);
    reports.insert("hi.wav".into(), json!({"report": rep.to_json(), "independent": independent(&rep.path, &rep.sha256)}));
    r.settle();
    let target = r.rt.state.engine.undo_target(false, None);
    assert_eq!(target, crate::project_file::UndoTarget::Engine("Render Preset".into()), "{}", r.link().journal.describe());
    r.run(Command::Undo);
    r.settle();
    let s = call(&r.second, "export.preset_list", json!({}))["settings"].clone();
    assert_eq!(s["sample_rate"], 44100, "Undo took the preset back: {s}");
    m["preset_undo"] = json!({"undo_named": "Render Preset", "settings_after_undo": s});

    m["reports"] = Value::Object(reports);
    std::fs::write(ev.join("metrics.json"), serde_json::to_string_pretty(&m).unwrap()).unwrap();
    eprintln!("real-export: {}", serde_json::to_string(&m["heavy_render"]).unwrap());
    let _ = r.link().session.exit(zene_link::ExitChoice::Discard);
}
