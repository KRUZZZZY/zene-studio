//! Q050-514 on the real engine (gated on `ZENE_ENGINE_BIN`; prints `DID NOT RUN` without it). The
//! engine runs in a sandbox (own HOME, the Dummy audio device): NO SOUND is played and no audio or
//! MIDI hardware is touched. Capture comes from the engine's own deterministic fixture, the Dummy
//! device's LOOPBACK (`LMMS_DUMMY_LOOPBACK=1`, R2.2: every rendered period is fed back as the capture
//! input), so a take holds exactly what the engine played. That is regression evidence of the whole
//! record path (arm, monitor state, capture, landing, fit, undo/redo, save/reopen, interruption and
//! recovery); it is NOT proof that a microphone or line input works: no real input is used anywhere.
//!
//! Fixture (built through the link, saved): Tone, a TripleOscillator track with A4 on every beat of
//! bars 1-4, and Vox, an empty audio (sample) track, at 120 BPM. The headless UI then:
//! - reads the input (the verdict must name the loopback fixture, never a real input);
//! - arms Vox from its header (the engine's route is armed; its backup file grows on disk) and sets
//!   monitoring Auto then Off from the panel (Off stays: with the loopback, monitoring would feed the
//!   take back into itself);
//! - records about 2.5 s from bar 1 (R), stops (R), and waits for the take to be named: frames,
//!   rate, channels, peak, the clip fitted to the take; the UI model equals the engine;
//! - renders offline the take alone and Tone alone over the same range and compares them;
//! - undoes the pass (one UI step: the clip is gone) and redoes it (the take is back);
//! - refuses a disarm during a pass; saves; reopens the file in a FRESH engine with no fixture: the
//!   take's frames and level are the same and its offline render equals the one before the save;
//! - kills the engine during a pass: Rune restarts it with the last saved file, says the takes in
//!   the clips are gone, and the engine's offer of the interrupted capture is placed on a new track;
//! - fills the song past the 64th track: arming a track past the last route is refused with the
//!   engine's reason.
//! The second test runs WITHOUT the fixture: Record is refused (the Dummy device has no input) and
//! nothing is made.
//!
//! Evidence: `$ZENE_ENGINE_EVIDENCE/real-record/` (`metrics.json`, renders, protocol logs, fixture).

use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use rune::{Env, Key, KeyEvent, Mods, Runtime};
use serde_json::{Value, json};
use zene_link::render::render_check;
use zene_link::runtime::Sandbox;
use zene_link::store::model::EProject;
use zene_link::transport::default_transport;
use zene_link::{ConnOptions, Connection, EngineSpec, Session, SessionOptions};

use crate::command::Command;
use crate::engine::Engine;
use crate::model::*;
use crate::record_model::*;
use crate::state::*;
use crate::ui;
use crate::zene::ZeneEngine;

const T: Duration = Duration::from_secs(60);
const FRAME: Duration = Duration::from_millis(16);

fn call(c: &Connection, cmd: &str, args: Value) -> Value {
    c.call(cmd, args.clone(), T).unwrap_or_else(|e| panic!("{cmd} {args}: {e}"))
}

fn build(c: &Connection, path: &Path) {
    let t = call(c, "track.add", json!({"type": "instrument", "name": "Tone", "instrument": "tripleoscillator"}));
    let clip = call(c, "clip.add", json!({"track": t["id"], "position": 0, "length": 768, "name": "Tone clip"}));
    let notes: Vec<Value> = (0..16).map(|i| json!({"key": 69, "position": i * 48, "length": 44, "velocity": 100})).collect();
    call(c, "note.add_many", json!({"clip": clip["id"], "notes": notes}));
    call(c, "track.add", json!({"type": "sample", "name": "Vox"}));
    call(c, "transport.set_tempo", json!({"bpm": 120}));
    call(c, "project.save", json!({"path": path}));
}

struct Rig {
    rt: Runtime<App>,
    second: Connection,
    frame_ms: Vec<f64>,
}

impl Rig {
    fn frame(&mut self) {
        let t0 = Instant::now();
        self.rt.frame(1.0 / 60.0);
        self.frame_ms.push(t0.elapsed().as_secs_f64() * 1000.0);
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
    fn until(&mut self, what: &str, f: impl Fn(&mut Rig) -> bool) {
        let t0 = Instant::now();
        while !f(self) {
            assert!(t0.elapsed() < T, "timed out waiting for {what}; status {:?}; recording {:#?}", self.rt.state.status, self.view());
            self.frame();
        }
    }
    fn view(&self) -> RecordView {
        self.rt.state.engine.recording().cloned().unwrap()
    }
    fn id(&self, name: &str) -> TrackId {
        self.rt.state.project.tracks.iter().find(|t| t.name == name).unwrap_or_else(|| panic!("no track {name}")).id
    }
    fn click(&mut self, key: &str) {
        let (x, y) = self.rt.find(key).unwrap_or_else(|| panic!("no element {key}"));
        self.rt.pointer_move(x, y);
        self.rt.pointer_down(x, y);
        self.frame();
        self.rt.pointer_up(x, y);
        self.frame();
    }
    fn key_r(&mut self) {
        self.rt.key(KeyEvent { key: Key::Text("r".into()), mods: Mods::default() });
        self.frame();
    }
    /// The UI's model against the engine read afresh on the second connection.
    fn diffs(&mut self) -> Vec<String> {
        self.settle();
        let truth = EProject::read_blocking(&self.second, T).expect("read the engine");
        let ui = self.rt.state.project.clone();
        crate::zene::compare(&ui, &crate::zene_view::project(&truth, ui.next_id).0)
    }
    fn sock(&mut self) -> PathBuf {
        self.link().session.socket_path()
    }
}

fn start(spec: EngineSpec, opts: SessionOptions) -> Rig {
    let mut e = ZeneEngine::start(Session::supervise(spec, opts));
    let model = e.take_reload().expect("the first model");
    let mut app = App::with(model, Box::new(e));
    app.zoom_fit();
    let mut rt = Runtime::new(app, ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
    rt.on_key = Some(crate::on_key);
    rt.poll = Some(crate::poll);
    let sock = rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap().session.socket_path();
    let second = Connection::open(&*default_transport(), &sock, ConnOptions::default()).unwrap();
    Rig { rt, second, frame_ms: Vec::new() }
}

fn pct(v: &[f64], p: f64) -> f64 {
    if v.is_empty() {
        return 0.0;
    }
    let mut v = v.to_vec();
    v.sort_by(|a, b| a.partial_cmp(b).unwrap());
    v[((v.len() - 1) as f64 * p).round() as usize]
}

fn db(a: f64, b: f64) -> f64 {
    20.0 * (a.max(1e-12) / b.max(1e-12)).log10()
}

struct Env2 {
    bin: PathBuf,
    ev: PathBuf,
}

fn env(name: &str) -> Option<Env2> {
    let Some(bin) = std::env::var_os("ZENE_ENGINE_BIN").map(PathBuf::from) else {
        eprintln!("DID NOT RUN {name}: set ZENE_ENGINE_BIN (see rune/README.md)");
        return None;
    };
    let base = std::env::var_os("ZENE_ENGINE_EVIDENCE").map(PathBuf::from).unwrap_or_else(|| std::env::temp_dir().join(format!("zene-rune-real-{}", std::process::id())));
    let ev = base.join(name);
    let _ = std::fs::remove_dir_all(&ev);
    std::fs::create_dir_all(&ev).unwrap();
    eprintln!("{name}: evidence in {}", ev.display());
    Some(Env2 { bin, ev })
}

/// Mute every track but `keep` (engine ids) on the second connection; returns what to restore.
fn solo_by_mute(c: &Connection, keep: &str) -> Vec<String> {
    let tracks = call(c, "track.list", json!({}));
    let mut muted = Vec::new();
    for t in tracks["tracks"].as_array().unwrap() {
        let id = t["id"].as_str().unwrap();
        if id != keep && t["muted"] == false && matches!(t["type"].as_str(), Some("instrument" | "sample")) {
            call(c, "track.set_mute", json!({"track": id, "muted": true}));
            muted.push(id.to_string());
        }
    }
    muted
}

fn unmute(c: &Connection, ids: &[String]) {
    for id in ids {
        call(c, "track.set_mute", json!({"track": id, "muted": false}));
    }
}

#[test]
fn real_engine_records_through_the_loopback_fixture_and_keeps_the_take() {
    let Some(Env2 { bin, ev }) = env("real-record") else { return };
    let sb = Sandbox::create(&ev.join("sandbox")).unwrap();
    let mut loop_env = sb.env.clone();
    loop_env.push(("LMMS_DUMMY_LOOPBACK".into(), "1".into()));
    let spec = |project: Option<&Path>, env: Vec<(String, String)>| EngineSpec { config: Some(sb.config.clone()), env, cwd: Some(sb.root.clone()), project: project.map(Path::to_path_buf), ..EngineSpec::new(&bin) };
    let rt_dir = |n: &str| PathBuf::from(format!("/tmp/zrr-{}-{n}", std::process::id()));
    let o = |sub: &str| SessionOptions { runtime_dir: Some(rt_dir(sub)), log_dir: Some(ev.join(sub)), ready_timeout: T, spawn_timeout: T, ..Default::default() };
    let mut m = json!({"audio_device": "Dummy (no sound output) with LMMS_DUMMY_LOOPBACK=1: the engine's own output fed back as its capture input. Nothing was played; no real input was used; this is regression evidence, not recording proof."});

    let song = ev.join("song.mmpz");
    {
        let mut s = Session::supervise(spec(None, sb.env.clone()), o("fixture"));
        s.wait_ready(T).unwrap();
        build(s.connection().unwrap(), &song);
        s.stop_if_clean().unwrap();
    }
    let mut r = start(spec(Some(&song), loop_env.clone()), o("ui"));
    m["engine_version"] = call(&r.second, "control.ping", json!({}))["version"].clone();
    r.run(Command::ShowRecord);
    r.settle();
    r.until("the input's state", |r| r.view().input.as_ref().is_some_and(|i| i.delivering()));
    let input = r.view().input.unwrap();
    let verdict = input.verdict();
    assert!(matches!(verdict, Verdict::Fixture(_)), "the loopback is named a test fixture, never a real input: {verdict:?}");
    m["input"] = json!({"device": input.device, "capture_capable": input.capture_capable, "capture_open": input.capture_open, "staged": input.staged, "pair": [input.pair.0, input.pair.1], "verdict": verdict.sentence()});

    // Arm Vox from its header; set monitoring from the panel (Auto, then Off again).
    let vox = r.id("Vox");
    let vox_e = format!("trk-{vox}");
    r.click(&format!("arm-{vox}"));
    r.until("Vox armed", |r| r.view().armed_track(vox).is_some_and(|a| !a.file.is_empty()));
    let armed = call(&r.second, "meter.inputs", json!({}));
    assert!(armed["armed"].as_array().unwrap().iter().any(|a| a["track"] == vox_e.as_str()), "the engine's route is armed: {armed}");
    r.click(&format!("record-mon-auto-{vox}"));
    r.until("monitor auto", |r| r.view().monitor(&format!("trk-{vox}")) == Some(Monitor::Auto));
    let mon = call(&r.second, "track.get_state", json!({"track": vox_e}))["monitor"].clone();
    assert_eq!(mon, "auto", "the engine's monitoring");
    r.click(&format!("record-mon-off-{vox}"));
    r.until("monitor off", |r| r.view().monitor(&format!("trk-{vox}")) == Some(Monitor::Off));
    // Idle and armed: what the link reads.
    let req0 = r.link().record.requests;
    let t0 = Instant::now();
    let f0 = r.frame_ms.len();
    while t0.elapsed() < Duration::from_secs(2) {
        r.frame();
    }
    let armed_rate = (r.link().record.requests - req0) as f64 / t0.elapsed().as_secs_f64();
    let armed_frames = r.frame_ms[f0..].to_vec();

    // Record ~2.5 s from bar 1, stop with R, and wait for the take to be named.
    r.run(Command::Rewind);
    r.settle();
    let depth0 = call(&r.second, "control.undo_depth", json!({}))["depth"].as_i64().unwrap();
    r.click("record");
    r.until("recording", |r| r.view().recording());
    let rec_t0 = Instant::now();
    let f1 = r.frame_ms.len();
    let req1 = r.link().record.requests;
    while rec_t0.elapsed() < Duration::from_millis(2500) {
        r.frame();
    }
    let rec_rate = (r.link().record.requests - req1) as f64 / rec_t0.elapsed().as_secs_f64();
    let rec_frames = r.frame_ms[f1..].to_vec();
    let backup_now = r.view().armed_track(vox).unwrap().file.clone();
    r.key_r();
    let stop_t = Instant::now();
    r.until("the take named", |r| r.view().takes.len() == 1 && r.view().phase == Phase::Idle);
    let land_ms = stop_t.elapsed().as_secs_f64() * 1000.0;
    let tk = r.view().takes[0].clone();
    eprintln!("take: {}", tk.summary());
    assert_eq!(tk.state, TakeState::Landed, "{tk:?}");
    assert_eq!(tk.start, 0);
    assert!(tk.channels == 2 && tk.rate > 0, "{tk:?}");
    let secs = tk.seconds();
    assert!((1.5..5.0).contains(&secs), "about 2.5 s recorded: {secs}");
    assert!(tk.peak_db.is_some_and(|p| p > -30.0), "the take holds the fixture's signal: {tk:?}");
    let cs = call(&r.second, "clip.get_state", json!({"clip": tk.clip}));
    let (_, fit) = tk.fitted.expect("the one-bar clip is fitted to the take");
    assert_eq!(cs["length"].as_i64(), Some(fit));
    // Kept as a file (clip.consolidate over the take's region): frames are the region's, at least the take's.
    let kept = tk.file.clone().expect("the take is kept as a file");
    assert_eq!(cs["path"].as_str(), Some(kept.as_str()));
    assert!(Path::new(&kept).metadata().is_ok_and(|md| md.len() > 44), "the take's file is on disk: {kept}");
    let kept_frames = cs["frames"].as_i64().unwrap();
    assert!((tk.frames..tk.frames + 1000).contains(&kept_frames), "the file holds the take ({} frames) to the next tick: {kept_frames}", tk.frames);
    let diffs = r.diffs();
    assert!(diffs.is_empty(), "UI and engine after the take: {diffs:?}");
    let depth1 = call(&r.second, "control.undo_depth", json!({}))["depth"].as_i64().unwrap();
    assert!(Path::new(&backup_now).metadata().is_ok_and(|md| md.len() > 44), "the route's backup file is on disk: {backup_now}");

    // One Undo takes the pass back; Redo puts the take back.
    assert_eq!(r.rt.state.undo.last().map(|s| s.1), Some("Record Take"));
    r.run(Command::Undo);
    r.settle();
    let after_undo = call(&r.second, "clip.list", json!({"track": vox_e}));
    assert_eq!(after_undo["count"], 0, "the pass is undone whole: {after_undo}");
    assert_eq!(call(&r.second, "control.undo_depth", json!({}))["depth"].as_i64().unwrap(), depth0);
    r.run(Command::Redo);
    r.settle();
    let vclips = call(&r.second, "clip.list", json!({"track": vox_e}));
    let back = vclips["clips"].as_array().unwrap().iter().find(|c| c["start"] == 0).cloned().expect("the take's clip is back");
    let back_state = call(&r.second, "clip.get_state", json!({"clip": back["clip"]}));
    assert!(back_state["frames"].as_i64().unwrap_or(0) >= tk.frames, "redo puts the take back: {back_state}");
    assert!(r.diffs().is_empty());
    // Engine gaps (measured): its redo of the recording redoes neither the file nor the fit (the
    // last step answers redone:false), and a take restored that way is held in memory only and
    // left out of a save. The panel says so and Keep as file makes the take a file again.
    let redo_state = call(&r.second, "clip.get_state", json!({"clip": back["clip"]}));
    let redo_len = redo_state["length"].as_i64().unwrap();
    let redo_path = redo_state["path"].as_str().unwrap_or("").to_string();
    let refit = if redo_path.is_empty() {
        r.until("the memory-only take named", |r| r.rt.find("record-memory-0").is_some());
        r.click("record-keep-0");
        r.settle();
        r.until("kept as a file again", |r| r.view().takes[0].file.is_some() && !r.view().takes[0].memory_only);
        let k = r.view().takes[0].clone();
        let st = call(&r.second, "clip.get_state", json!({"clip": k.clip}));
        assert_eq!(st["length"].as_i64(), Some(fit), "fitted again");
        assert_eq!(st["path"].as_str(), k.file.as_deref(), "kept as a file again");
        assert!(r.rt.find("record-memory-0").is_none() && r.rt.find("record-hidden-0").is_none());
        json!({"after_redo": {"length": redo_len, "path": redo_path}, "fit": fit, "kept_again": {"length": st["length"], "path": st["path"]}})
    } else {
        json!({"after_redo": {"length": redo_len, "path": redo_path}, "note": "this engine redid the file"})
    };
    assert!(r.diffs().is_empty());

    // Offline renders over the take's range: the take alone (kept as a file, so the render child,
    // which leaves out a take held only in the session's memory, plays it) and Tone alone.
    let sock = r.sock();
    let range = (0, fit);
    let muted = solo_by_mute(&r.second, &vox_e);
    let live_take_r = render_check(&sock, &ev.join("take-alone-live-session.wav"), Some(range), T).unwrap();
    unmute(&r.second, &muted);
    let tone_e = format!("trk-{}", r.id("Tone"));
    let muted = solo_by_mute(&r.second, &tone_e);
    let tone_r = render_check(&sock, &ev.join("tone-alone.wav"), Some(range), T).unwrap();
    unmute(&r.second, &muted);
    r.settle();
    eprintln!("live-session take render rms {:.4} (non-silent {}/{}); tone rms {:.4}", live_take_r.stats.rms, live_take_r.stats.non_silent_windows, live_take_r.stats.windows, tone_r.stats.rms);
    assert!(live_take_r.stats.non_silent_windows * 2 >= live_take_r.stats.windows, "the kept take renders: {:?}", live_take_r.stats.to_json());

    // A disarm during a pass is refused; the pass is stopped by the Record button.
    r.run(Command::Seek(8 * BAR));
    r.settle();
    r.run(Command::Record(RecordOp::Record { at: 0 }));
    r.until("recording", |r| r.view().recording());
    r.run(Command::Record(RecordOp::Arm { track: vox, on: false }));
    assert!(r.rt.state.status.starts_with("Stop recording first"), "{}", r.rt.state.status);
    for _ in 0..30 {
        r.frame();
    }
    r.click("record");
    r.until("the second take named", |r| r.view().takes.len() == 2 && r.view().phase == Phase::Idle);
    assert!(r.view().armed_track(vox).is_some(), "still armed after the refused disarm");
    let tk2 = r.view().takes[1].clone();
    assert_eq!(tk2.start, 8 * 192, "{tk2:?}");

    // Save, then reopen the file in a fresh engine with no fixture.
    let saved = ev.join("recorded.mmpz");
    r.run(Command::SaveAsPath(saved.display().to_string()));
    r.settle();
    r.until("saved", |r| r.rt.state.engine.file_info().is_some_and(|i| i.file.as_deref() == Some(saved.as_path()) && !i.modified));
    let size = std::fs::metadata(&saved).unwrap().len();
    let reopened = {
        let mut s = Session::supervise(spec(Some(&saved), sb.env.clone()), o("reopen"));
        s.wait_ready(T).unwrap();
        let c = s.connection().unwrap().clone();
        let tracks = call(&c, "track.list", json!({}));
        let vid = tracks["tracks"].as_array().unwrap().iter().find(|t| t["name"] == "Vox").unwrap()["id"].as_str().unwrap().to_string();
        let clips = call(&c, "clip.list", json!({"track": vid}));
        let mut out = Vec::new();
        for cl in clips["clips"].as_array().unwrap() {
            let st = call(&c, "clip.get_state", json!({"clip": cl["clip"]}));
            let pk = call(&c, "sample.peaks", json!({"clip": cl["clip"], "buckets": 256}));
            let peak = pk["base64"].as_str().and_then(|b| zene_link::b64::decode_f32le(b).ok()).and_then(|v| peak_dbfs(&v));
            out.push((cl["start"].as_i64().unwrap_or(-1), st["frames"].as_i64().unwrap_or(0), st["length"].as_i64().unwrap_or(0), peak));
        }
        out.sort_by_key(|x| x.0);
        let muted = solo_by_mute(&c, &vid);
        let rr = render_check(&s.socket_path(), &ev.join("take-alone-reopened.wav"), Some(range), T).unwrap();
        unmute(&c, &muted);
        let _ = s.exit(zene_link::ExitChoice::Discard);
        (out, rr)
    };
    eprintln!("reopened takes: {:?}", reopened.0);
    assert_eq!(reopened.0.len(), 2, "both takes are in the saved file");
    assert_eq!((reopened.0[0].1, reopened.0[0].2), (kept_frames, fit), "the first take's frames and clip after reopen");
    assert!(reopened.0[1].1 >= tk2.frames, "the second take after reopen: {:?} vs {tk2:?}", reopened.0[1]);
    assert!(reopened.0[0].3.zip(tk.peak_db).is_some_and(|(a, b)| (a - b).abs() < 0.1), "the take's level after reopen: {:?} vs {:?}", reopened.0[0].3, tk.peak_db);
    let take_r = &reopened.1;
    let take_vs_tone = db(take_r.stats.rms, tone_r.stats.rms);
    eprintln!("reopened take rms {:.4} tone rms {:.4} ({take_vs_tone:.2} dB), take non-silent {}/{}", take_r.stats.rms, tone_r.stats.rms, take_r.stats.non_silent_windows, take_r.stats.windows);
    assert!(take_r.stats.non_silent_windows * 2 >= take_r.stats.windows, "the saved take sounds where it was recorded: {:?}", take_r.stats.to_json());
    assert!(take_vs_tone.abs() < 3.0, "the take is the fixture's signal at its level (loopback gain 1): {take_vs_tone:.2} dB");

    // The engine dies during a pass: Rune restarts it with the saved file; the take in the clip is
    // gone and said to be; the engine offers the interrupted capture, which is placed on a new track.
    r.run(Command::Seek(16 * BAR));
    r.settle();
    r.run(Command::Record(RecordOp::Record { at: 0 }));
    r.until("recording", |r| r.view().recording());
    for _ in 0..60 {
        r.frame();
    }
    let pid = r.link().session.pid().unwrap();
    std::process::Command::new("kill").args(["-9", &pid.to_string()]).status().unwrap();
    r.until("the engine restarted", |r| r.link().session.status().is_ready() && r.link().session.pid().is_some_and(|p| p != pid));
    r.second = Connection::open(&*default_transport(), &r.sock(), ConnOptions::default()).unwrap();
    r.until("the interrupted capture offered", |r| !r.view().offers.is_empty());
    r.settle();
    // The two saved takes are in the reopened file (kept as files); the pass that was running is gone.
    r.until("the saved takes found again", |r| r.view().takes.iter().all(|t| !matches!(t.state, TakeState::Gone(_))));
    let after_crash = r.view();
    assert_eq!(after_crash.phase, Phase::Idle);
    assert_eq!(after_crash.takes.len(), 2, "the killed pass made no take entry: {:?}", after_crash.takes);
    assert!(after_crash.takes[0].file.is_some() && !after_crash.takes[0].memory_only, "{:?}", after_crash.takes[0]);
    let offer = after_crash.offers[0].clone();
    eprintln!("offer: {}", offer.summary());
    assert!(offer.frames > 0, "{offer:?}");
    r.click("record-place-0");
    r.until("the recovered recording on a new track", |r| r.rt.state.project.tracks.iter().any(|t| t.name.starts_with("Recovered: ")));
    assert!(Path::new(&offer.take).exists(), "the recovered file is never deleted");
    assert!(r.diffs().is_empty());

    // The route bound: a track past the 64th cannot be armed, and the reason is the engine's.
    let have = call(&r.second, "track.list", json!({}))["count"].as_i64().unwrap();
    for i in have..66 {
        call(&r.second, "track.add", json!({"type": "sample", "name": format!("Fill {i}")}));
    }
    r.settle();
    let last = r.id("Fill 65");
    r.run(Command::Record(RecordOp::Arm { track: last, on: true }));
    r.until("the refusal", |r| r.rt.state.status.contains("record route"));
    let bound = r.rt.state.status.clone();
    assert!(bound.contains("64 record route(s)"), "{bound}");

    m["take"] = json!({"summary": tk.summary(), "frames": tk.frames, "rate": tk.rate, "channels": tk.channels, "seconds": secs, "peak_dbfs": tk.peak_db, "fitted_ticks": [192, fit], "file": kept, "file_frames": kept_frames, "backup_file": backup_now, "stop_to_named_ms": land_ms,
        "engine_undo_steps": depth1 - depth0, "ui_undo_steps": 1});
    m["renders"] = json!({"take_alone_live_session": live_take_r.to_json(), "tone_alone": tone_r.to_json(), "take_alone_after_reopen": reopened.1.to_json(), "take_vs_tone_rms_db": take_vs_tone});
    m["redo_fit"] = refit;
    m["reopen"] = json!({"file": saved, "bytes": size, "takes": reopened.0.iter().map(|x| json!({"start": x.0, "frames": x.1, "length": x.2, "peak_dbfs": x.3})).collect::<Vec<_>>()});
    m["link"] = json!({"requests_per_s_armed_idle": armed_rate, "requests_per_s_recording": rec_rate, "frame_ms_armed": {"p50": pct(&armed_frames, 0.5), "p95": pct(&armed_frames, 0.95)}, "frame_ms_recording": {"p50": pct(&rec_frames, 0.5), "p95": pct(&rec_frames, 0.95), "max": pct(&rec_frames, 1.0)}});
    m["second_take"] = json!(tk2.summary());
    m["crash"] = json!({"killed_pid": pid, "takes_after_restart": after_crash.takes.iter().map(|t| t.summary()).collect::<Vec<_>>(), "offer": offer.summary(), "placed": true});
    m["route_bound"] = json!(bound);
    std::fs::write(ev.join("metrics.json"), serde_json::to_string_pretty(&m).unwrap()).unwrap();
    let _ = r.link().exit(zene_link::ExitChoice::Discard);
}

#[test]
fn real_engine_with_no_input_refuses_to_record() {
    let Some(Env2 { bin, ev }) = env("real-record-no-input") else { return };
    let sb = Sandbox::create(&ev.join("sandbox")).unwrap();
    let spec = |project: Option<&Path>| EngineSpec { config: Some(sb.config.clone()), env: sb.env.clone(), cwd: Some(sb.root.clone()), project: project.map(Path::to_path_buf), ..EngineSpec::new(&bin) };
    let rt_dir = |n: &str| PathBuf::from(format!("/tmp/zrn-{}-{n}", std::process::id()));
    let o = |sub: &str| SessionOptions { runtime_dir: Some(rt_dir(sub)), log_dir: Some(ev.join(sub)), ready_timeout: T, spawn_timeout: T, ..Default::default() };
    let song = ev.join("song.mmpz");
    {
        let mut s = Session::supervise(spec(None), o("fixture"));
        s.wait_ready(T).unwrap();
        build(s.connection().unwrap(), &song);
        s.stop_if_clean().unwrap();
    }
    let mut r = start(spec(Some(&song)), o("ui"));
    r.run(Command::ShowRecord);
    r.settle();
    r.until("the input's state", |r| r.view().input.is_some());
    let v = r.view().input.unwrap().verdict();
    assert!(matches!(v, Verdict::Nothing(_)), "{v:?}");
    let vox = r.id("Vox");
    r.click(&format!("arm-{vox}"));
    r.until("Vox armed", |r| r.view().armed_track(vox).is_some());
    for _ in 0..30 {
        r.frame();
    }
    r.key_r();
    r.settle();
    let status = r.rt.state.status.clone();
    assert!(status.starts_with("Not recording: The Dummy device has no input"), "{status}");
    let clips = call(&r.second, "clip.list", json!({"track": format!("trk-{vox}")}));
    assert_eq!(clips["count"], 0, "nothing is made for a pass that would capture nothing");
    let st = call(&r.second, "record.get_state", json!({}));
    let route = st["routes"].as_array().unwrap().iter().find(|x| x["armed"] == true).cloned().unwrap();
    assert_eq!(route["frames_recorded"], 0, "the Dummy device delivers no frames: {route}");
    std::fs::write(ev.join("metrics.json"), serde_json::to_string_pretty(&json!({"verdict": v.sentence(), "status": status, "route": route})).unwrap()).unwrap();
    let _ = r.link().exit(zene_link::ExitChoice::Discard);
}
