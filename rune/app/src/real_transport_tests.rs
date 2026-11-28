//! Q050-508 on the real engine (gated on `ZENE_ENGINE_BIN`; prints `DID NOT RUN` without it). One
//! engine at a time, in a sandbox (own HOME, Dummy audio device): NO SOUND is played anywhere.
//! "Playback" here is proven by the engine's transport position advancing, its meters moving
//! (`mixer.meters`), and an OFFLINE render of the same project measured from the WAV file; none of
//! it is an audible session and nothing here says it is.
//!
//! A fixture is built through the link and saved: `Notes` (an instrument track with a note on every
//! beat of bars 1-4, its own mixer channel) and `Silent` (an instrument track with no notes, its own
//! channel). The headless UI then drives a supervised engine that opens it, and a second connection
//! reads the engine's state independently:
//! play/stop/seek/tempo from the UI; the loop set from the UI (`transport.loop_get` equals it,
//! playback stays inside it across at least 3 wraps, it survives save and reopen, its change is
//! undone through the engine's journal); the second connection's play/stop/seek/tempo/loop show in
//! the UI; meters move on the fed channel and stay at rest on the unfed one; an offline render of
//! the looped range is non-silent, the same with `Notes` muted is silent; and telemetry keeps
//! coming while a render and a save run on other connections.
//!
//! Evidence under `$ZENE_ENGINE_EVIDENCE/real-transport/`: `metrics.json` (playhead error,
//! requests and bytes per second idle and playing, telemetry gaps under load, WAV statistics),
//! the protocol logs, the fixture `notes.mmpz` and the rendered WAV files.

use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use rune::{Env, Key, KeyEvent, Mods, Runtime};
use serde_json::{Value, json};
use zene_link::render::render_check;
use zene_link::runtime::Sandbox;
use zene_link::transport::default_transport;
use zene_link::{ConnOptions, Connection, EngineSpec, Session, SessionOptions};

use crate::command::Command;
use crate::engine::Engine;
use crate::model::*;
use crate::state::*;
use crate::ui;
use crate::zene::{TICK_SCALE, ZeneEngine};

const T: Duration = Duration::from_secs(60);
const FRAME: Duration = Duration::from_millis(16);

fn call(c: &Connection, cmd: &str, args: Value) -> Value {
    c.call(cmd, args.clone(), T).unwrap_or_else(|e| panic!("{cmd} {args}: {e}"))
}

/// The fixture: `Notes` with a note on every beat of bars 1-4, `Silent` with none, each on a
/// mixer channel of its own; tempo 120; saved to `path`. Returns (Notes, Silent, their channels).
fn build(c: &Connection, path: &Path) -> (String, String, String, String) {
    let mut ids = Vec::new();
    for name in ["Notes", "Silent"] {
        let t = call(c, "track.add", json!({"type": "instrument", "name": name, "instrument": "tripleoscillator"}));
        let tid = t["id"].as_str().unwrap().to_string();
        let ch = call(c, "mixer.add_channel", json!({}));
        let ch = ch["channel"].as_str().or(ch["id"].as_str()).unwrap().to_string();
        call(c, "track.set_mixer_channel", json!({"track": tid, "channel": ch}));
        let clip = call(c, "clip.add", json!({"track": tid, "position": 0, "length": 768, "name": format!("{name} clip")}));
        let clip = clip["id"].as_str().or(clip["clip"].as_str()).unwrap().to_string();
        if name == "Notes" {
            let notes: Vec<Value> = (0..16).map(|i| json!({"key": 57, "position": i * 48, "length": 40, "velocity": 100})).collect();
            call(c, "note.add_many", json!({"clip": clip, "notes": notes}));
        }
        ids.push((tid, ch));
    }
    call(c, "transport.set_tempo", json!({"bpm": 120}));
    call(c, "project.save", json!({"path": path}));
    (ids[0].0.clone(), ids[1].0.clone(), ids[0].1.clone(), ids[1].1.clone())
}

struct Rig {
    rt: Runtime<App>,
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
    fn key(&mut self, k: Key) {
        self.rt.key(KeyEvent { key: k, mods: Mods::default() });
        self.frame();
    }
    fn until(&mut self, what: &str, f: impl Fn(&mut Rig) -> bool) {
        let t0 = Instant::now();
        while !f(self) {
            assert!(t0.elapsed() < T, "timed out waiting for {what}; status {:?}", self.rt.state.status);
            self.frame();
        }
    }
    fn settle(&mut self) {
        let mut quiet = 0;
        let t0 = Instant::now();
        while quiet < 3 {
            self.frame();
            quiet = if self.link().busy() { 0 } else { quiet + 1 };
            assert!(t0.elapsed() < T, "not settled");
        }
    }
    fn ui_ticks(&self) -> f64 {
        self.rt.state.engine.snapshot().position / TICK_SCALE as f64
    }
    /// Block (no frames) until telemetry has a sample read after `t`; then the UI gets two frames.
    fn read_after(&mut self, t: Instant) {
        let t0 = Instant::now();
        while self.link().telemetry().sent_at.is_none_or(|s| s <= t) {
            assert!(t0.elapsed() < T, "no telemetry read after the change");
            std::thread::sleep(Duration::from_millis(2));
        }
    }
}

fn state(c: &Connection) -> Value {
    call(c, "transport.get_state", json!({}))
}
fn engine_loop(c: &Connection) -> (bool, i64, i64) {
    let l = call(c, "transport.loop_get", json!({}));
    (l["enabled"].as_bool().unwrap(), l["start_ticks"].as_i64().unwrap(), l["end_ticks"].as_i64().unwrap())
}

fn pct(v: &mut [f64], p: f64) -> f64 {
    if v.is_empty() {
        return 0.0;
    }
    v.sort_by(|a, b| a.partial_cmp(b).unwrap());
    v[((v.len() - 1) as f64 * p).round() as usize]
}

/// Telemetry requests and connection bytes per second over `secs` of frames.
fn rates(r: &mut Rig, secs: f64) -> Value {
    let c = r.link().session.connection().unwrap().clone();
    let (q0, b0, t0) = (r.link().telemetry_requests(), c.counters(), Instant::now());
    while t0.elapsed().as_secs_f64() < secs {
        r.frame();
    }
    let (q1, b1, dt) = (r.link().telemetry_requests(), c.counters(), t0.elapsed().as_secs_f64());
    json!({"seconds": dt, "telemetry_requests_per_s": (q1 - q0) as f64 / dt, "connection_requests_per_s": (b1.lines_out - b0.lines_out) as f64 / dt,
           "bytes_in_per_s": (b1.bytes_in - b0.bytes_in) as f64 / dt, "bytes_out_per_s": (b1.bytes_out - b0.bytes_out) as f64 / dt})
}

/// The UI's play head against the engine's, at 60 fps for `secs`: each frame the drawn position is
/// compared with a `mixer.meters` read on `second`, moved to the frame's instant at the tempo.
/// With `looped = Some((start, end))` the difference is taken round the loop (a wrap between the
/// frame and the read is not an error).
fn playhead_error(r: &mut Rig, second: &Connection, secs: f64, looped: Option<(f64, f64)>) -> Value {
    let mut errs = Vec::new();
    let t0 = Instant::now();
    while t0.elapsed().as_secs_f64() < secs {
        r.rt.frame(1.0 / 60.0);
        let drawn_at = Instant::now();
        let drawn = r.ui_ticks();
        let a = Instant::now();
        let m = call(second, "mixer.meters", json!({}));
        let b = Instant::now();
        let tr = &m["transport"];
        let rate = tr["tempo"].as_f64().unwrap() / 60.0 * 48.0;
        let mid = a + (b - a) / 2;
        let truth = tr["position"].as_f64().unwrap() - rate * (mid - drawn_at).as_secs_f64();
        let mut d = drawn - truth;
        if let Some((s, e)) = looped {
            let len = e - s;
            d = d.rem_euclid(len);
            if d > len / 2.0 {
                d -= len;
            }
        }
        errs.push(d);
        std::thread::sleep(FRAME.saturating_sub(drawn_at.elapsed()));
    }
    let mut abs: Vec<f64> = errs.iter().map(|e| e.abs()).collect();
    let n = abs.len();
    json!({"frames": n, "max_abs_ticks": pct(&mut abs, 1.0), "p95_abs_ticks": pct(&mut abs, 0.95), "p50_abs_ticks": pct(&mut abs, 0.5),
           "mean_signed_ticks": errs.iter().sum::<f64>() / n.max(1) as f64, "note": "engine ticks (48 a beat); truth = a mixer.meters read on a second connection moved to the frame's instant at the tempo"})
}

/// The longest gap between telemetry samples while `job` runs on its own connection.
fn gaps_during(r: &mut Rig, sock: &Path, name: &str, job: impl FnOnce(Connection) -> Value + Send + 'static) -> Value {
    let c = Connection::open(&*default_transport(), sock, ConnOptions::default()).unwrap();
    let done = std::sync::Arc::new(std::sync::atomic::AtomicBool::new(false));
    let d2 = done.clone();
    let h = std::thread::spawn(move || {
        let t0 = Instant::now();
        let v = job(c);
        d2.store(true, std::sync::atomic::Ordering::SeqCst);
        (v, t0.elapsed())
    });
    let (mut last, mut worst, mut samples, mut frames, mut worst_frame) = (r.link().telemetry().at, Duration::ZERO, 0u64, 0u64, Duration::ZERO);
    let t0 = Instant::now();
    while !done.load(std::sync::atomic::Ordering::SeqCst) {
        let f0 = Instant::now();
        r.rt.frame(1.0 / 60.0);
        worst_frame = worst_frame.max(f0.elapsed());
        frames += 1;
        let at = r.link().telemetry().at;
        if at != last {
            if let (Some(a), Some(b)) = (last, at) {
                worst = worst.max(b - a);
            }
            last = at;
            samples += 1;
        }
        assert!(t0.elapsed() < T, "{name} did not finish");
        std::thread::sleep(FRAME);
    }
    // The gap still open when the job ended counts too.
    if let Some(a) = last {
        worst = worst.max(Instant::now().saturating_duration_since(a).min(t0.elapsed()));
    }
    let (reply, took) = h.join().unwrap();
    json!({"job": name, "job_ms": took.as_secs_f64() * 1000.0, "longest_telemetry_gap_ms": worst.as_secs_f64() * 1000.0, "samples": samples, "frames": frames,
           "longest_ui_frame_ms": worst_frame.as_secs_f64() * 1000.0, "reply": reply})
}

#[test]
fn real_engine_transport_loop_meters_and_offline_render() {
    let Some(bin) = std::env::var_os("ZENE_ENGINE_BIN").map(PathBuf::from) else {
        eprintln!("DID NOT RUN real_engine_transport_loop_meters_and_offline_render: set ZENE_ENGINE_BIN (see rune/README.md)");
        return;
    };
    let base = std::env::var_os("ZENE_ENGINE_EVIDENCE").map(PathBuf::from).unwrap_or_else(|| std::env::temp_dir().join(format!("zene-rune-real-{}", std::process::id())));
    let ev = base.join("real-transport");
    let _ = std::fs::remove_dir_all(&ev);
    std::fs::create_dir_all(&ev).unwrap();
    eprintln!("real-transport: evidence in {}", ev.display());
    let sb = Sandbox::create(&ev.join("sandbox")).unwrap();
    let spec = |project: Option<&Path>| EngineSpec { config: Some(sb.config.clone()), env: sb.env.clone(), cwd: Some(sb.root.clone()), project: project.map(Path::to_path_buf), ..EngineSpec::new(&bin) };
    let rt_dir = |n: &str| PathBuf::from(format!("/tmp/zrt-{}-{n}", std::process::id()));
    let o = |sub: &str| SessionOptions { runtime_dir: Some(rt_dir(sub)), log_dir: Some(ev.join(sub)), ready_timeout: T, spawn_timeout: T, ..Default::default() };
    let mut m = json!({"audio_device": "Dummy (no sound output): nothing was played; playback evidence is engine position, engine meters and an offline render"});

    let song = ev.join("notes.mmpz");
    let (notes_t, silent_t, notes_ch, silent_ch) = {
        let mut s = Session::supervise(spec(None), o("fixture"));
        s.wait_ready(T).unwrap();
        let ids = build(s.connection().unwrap(), &song);
        s.stop_if_clean().unwrap();
        ids
    };
    m["fixture"] = json!({"file": song.display().to_string(), "notes_track": notes_t, "silent_track": silent_t, "notes_channel": notes_ch, "silent_channel": silent_ch});

    let mut e = ZeneEngine::start(Session::supervise(spec(Some(&song)), o("ui")));
    let model = e.take_reload().expect("the first model");
    let mut app = App::with(model, Box::new(e));
    app.zoom_fit();
    let mut rt = Runtime::new(app, ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
    rt.on_key = Some(crate::on_key);
    rt.poll = Some(crate::poll);
    let mut r = Rig { rt };
    r.settle();
    let sock = r.link().session.socket_path();
    let second = Connection::open(&*default_transport(), &sock, ConnOptions::default()).unwrap();
    r.until("a telemetry sample", |r| r.link().telemetry().samples > 2);
    assert_eq!(r.link().telemetry_source(), "mixer.meters");
    m["telemetry_source"] = json!(r.link().telemetry_source());
    m["idle"] = rates(&mut r, 3.0);

    // Play from the UI (Space): the engine plays and the UI's play head tracks its sub-tick position.
    r.key(Key::Text(" ".into()));
    r.until("the engine playing", |_| state(&second)["playing"] == true);
    r.until("the play head moving", |r| r.ui_ticks() > 24.0);
    m["playing"] = rates(&mut r, 2.0);
    m["playhead_error_playing"] = playhead_error(&mut r, &second, 4.0, None);
    let p95 = m["playhead_error_playing"]["p95_abs_ticks"].as_f64().unwrap();
    assert!(p95 < 6.0, "play head p95 error {p95} ticks: {}", m["playhead_error_playing"]);
    // Stop: the engine goes back to where play started; the UI shows exactly that.
    r.key(Key::Text(" ".into()));
    r.until("stopped", |r| state(&second)["playing"] == false && !r.rt.state.playing());
    r.until("the stop position", |r| (r.ui_ticks() - state(&second)["position"].as_f64().unwrap()).abs() < 1e-6);
    // Seek from the UI, then one bar on from the keyboard.
    r.run(Command::Seek(2 * BAR));
    r.until("seeked", |_| state(&second)["position_ticks"] == 384);
    r.key(Key::Text(".".into()));
    r.until("a bar on", |r| state(&second)["position_ticks"] == 576 && (r.ui_ticks() - 576.0).abs() < 1e-6);
    // Tempo: +1 reaches the engine; a fractional typed tempo is refused before anything is sent.
    r.run(Command::NudgeTempo(1.0));
    r.until("tempo 121", |_| state(&second)["tempo"] == 121);
    let sets = r.link().store.stats.edits_sent;
    r.run(Command::SetTempo(120.5));
    assert!(r.rt.state.status.contains("whole BPM"), "{}", r.rt.state.status);
    r.frame();
    assert_eq!((r.link().store.stats.edits_sent, state(&second)["tempo"].as_i64()), (sets, Some(121)));

    // The loop from the UI: bar 2 to bar 3, then on (L).
    r.run(Command::SetLoop { start: BAR, end: 2 * BAR });
    r.key(Key::Text("l".into()));
    r.until("the engine's loop", |_| engine_loop(&second) == (true, 192, 384));
    r.run(Command::Seek(BAR + TPB));
    r.until("inside the loop", |_| state(&second)["position_ticks"] == 240);
    r.run(Command::Play);
    let (t0, mut wraps, mut last, mut outside, mut ui_outside) = (Instant::now(), 0, 0.0, Vec::new(), Vec::new());
    while wraps < 3 && t0.elapsed() < Duration::from_secs(20) {
        r.frame();
        let pos = state(&second)["position"].as_f64().unwrap();
        if !(192.0..384.0).contains(&pos) {
            outside.push(pos);
        }
        let ui = r.ui_ticks();
        if !(191.0..385.0).contains(&ui) {
            ui_outside.push(ui);
        }
        if pos < last - 96.0 {
            wraps += 1;
        }
        last = pos;
    }
    m["loop_playback"] = json!({"wraps": wraps, "seconds": t0.elapsed().as_secs_f64(), "engine_positions_outside": outside, "ui_positions_outside": ui_outside});
    assert!(wraps >= 3 && outside.is_empty() && ui_outside.is_empty(), "{}", m["loop_playback"]);
    // Meters while playing over notes: the fed channel moves, the unfed one stays at rest.
    let (t1, mut fed, mut unfed) = (Instant::now(), 0f32, 0f32);
    while t1.elapsed() < Duration::from_millis(1500) {
        r.frame();
        let tl = r.link().telemetry();
        let lv = |ch: &str| tl.levels.iter().find(|l| l.0 == ch).map_or(0.0, |l| l.1);
        fed = fed.max(lv(&notes_ch));
        unfed = unfed.max(lv(&silent_ch));
    }
    let id = |r: &Rig, name: &str| r.rt.state.project.tracks.iter().find(|t| t.name == name).unwrap().id;
    let (ui_fed, ui_unfed) = (r.rt.state.engine.snapshot().meter(id(&r, "Notes")).1, r.rt.state.engine.snapshot().meter(id(&r, "Silent")).1);
    m["meters"] = json!({"fed_channel_peak_rms": fed, "unfed_channel_peak_rms": unfed, "ui_fed_hold": ui_fed, "ui_unfed_hold": ui_unfed});
    assert!(fed > 0.0 && unfed == 0.0 && ui_fed > 0.0 && ui_unfed == 0.0, "{}", m["meters"]);
    m["playhead_error_looping"] = playhead_error(&mut r, &second, 3.0, Some((192.0, 384.0)));
    let p95 = m["playhead_error_looping"]["p95_abs_ticks"].as_f64().unwrap();
    assert!(p95 < 6.0, "play head p95 error while looping {p95} ticks: {}", m["playhead_error_looping"]);

    // Responsiveness: telemetry keeps coming while a render runs on another connection; a save
    // holds the engine's control thread for its length (expected; measured, not hidden).
    let out = ev.join("load-render.wav");
    m["under_render"] = gaps_during(&mut r, &sock, "render.render 4 bars", move |c| c.call("render.render", json!({"out": out, "start_ticks": 0, "end_ticks": 768}), T).map(|v| json!({"frames": v["frames"]})).unwrap_or_else(|e| json!({"error": e.to_string()})));
    let saved = ev.join("load-save.mmpz");
    m["under_save"] = gaps_during(&mut r, &sock, "project.save", move |c| c.call("project.save", json!({"path": saved}), T).map(|v| json!({"bytes": v["bytes"]})).unwrap_or_else(|e| json!({"error": e.to_string()})));
    r.run(Command::Stop);
    r.until("stopped", |_| state(&second)["playing"] == false);

    // Undo of a loop change, through the engine's journal (no seek in between: a seek is an undo step there).
    r.run(Command::SetLoop { start: 0, end: 2 * BAR });
    r.until("set", |_| engine_loop(&second) == (true, 0, 384));
    r.settle();
    r.run(Command::Undo);
    r.until("undone", |r| engine_loop(&second) == (true, 192, 384) && r.rt.state.project.loop_region == Some(LoopRegion { enabled: true, start: BAR, end: 2 * BAR }));
    // Saved and reopened (by the second connection): the loop comes back with the project.
    let again = ev.join("notes-loop.mmpz");
    call(&second, "project.save", json!({"path": again}));
    call(&second, "project.open", json!({"path": again}));
    r.until("reopened", |r| r.link().store.stats.full_resyncs >= 1);
    r.settle();
    assert_eq!(engine_loop(&second), (true, 192, 384));
    assert_eq!(r.rt.state.project.loop_region, Some(LoopRegion { enabled: true, start: BAR, end: 2 * BAR }));

    // The second connection's transport, tempo and loop show in the UI.
    let t = Instant::now();
    call(&second, "transport.play", json!({}));
    r.read_after(t);
    r.frame();
    r.frame();
    assert!(r.rt.state.playing(), "another client's play");
    let t = Instant::now();
    call(&second, "transport.stop", json!({}));
    r.read_after(t);
    r.frame();
    r.frame();
    assert!(!r.rt.state.playing(), "another client's stop");
    let t = Instant::now();
    call(&second, "transport.seek", json!({"ticks": 100}));
    r.read_after(t);
    r.frame();
    r.frame();
    assert!((r.ui_ticks() - 100.0).abs() < 1e-6, "another client's seek: {}", r.ui_ticks());
    call(&second, "transport.set_tempo", json!({"bpm": 97}));
    r.until("their tempo", |r| r.rt.state.project.tempo == 97.0);
    call(&second, "transport.loop_set", json!({"enabled": false, "start_ticks": 96, "end_ticks": 480}));
    r.until("their loop", |r| r.rt.state.project.loop_region == Some(LoopRegion { enabled: false, start: 960, end: 4800 }));

    // Offline render of the looped range: non-silent for the notes; silent with Notes muted.
    let wav = ev.join("loop-range.wav");
    let rc = render_check(&sock, &wav, Some((192, 384)), T).expect("render");
    m["render_loop_range"] = rc.to_json();
    assert!(!rc.stats.is_silent() && rc.stats.peak > 0.01, "{}", m["render_loop_range"]);
    call(&second, "track.set_mute", json!({"track": notes_t, "muted": true}));
    let wav = ev.join("loop-range-muted.wav");
    let rc = render_check(&sock, &wav, Some((192, 384)), T).expect("render muted");
    m["render_loop_range_muted"] = rc.to_json();
    assert!(rc.stats.is_silent(), "{}", m["render_loop_range_muted"]);
    call(&second, "track.set_mute", json!({"track": notes_t, "muted": false}));
    // A save of a heavier project (16 more tracks, 2,048 more notes) while playing: the engine's
    // control thread is held for the save's length, so telemetry pauses that long.
    for i in 0..16 {
        let t = call(&second, "track.add", json!({"type": "instrument", "name": format!("Heavy {i}"), "instrument": "tripleoscillator"}));
        for k in 0..4 {
            let c = call(&second, "clip.add", json!({"track": t["id"], "position": k * 192, "length": 192}));
            let notes: Vec<Value> = (0..32).map(|n| json!({"key": 40 + n % 24, "position": (n * 6) % 192, "length": 6})).collect();
            call(&second, "note.add_many", json!({"clip": c["id"].as_str().or(c["clip"].as_str()), "notes": notes}));
        }
    }
    r.settle();
    r.run(Command::Play);
    r.until("playing", |_| state(&second)["playing"] == true);
    let heavy = ev.join("heavy-save.mmpz");
    m["under_save_heavy"] = gaps_during(&mut r, &sock, "project.save (19 tracks, 2,064 notes)", move |c| c.call("project.save", json!({"path": heavy}), T).map(|v| json!({"bytes": v["bytes"]})).unwrap_or_else(|e| json!({"error": e.to_string()})));
    r.run(Command::Stop);
    m["transport_refusals"] = json!(r.link().transport.refused);
    m["store_stats"] = json!(format!("{:?}", r.link().store.stats));
    std::fs::write(ev.join("metrics.json"), serde_json::to_string_pretty(&m).unwrap()).unwrap();
    eprintln!("real-transport metrics: {}", serde_json::to_string_pretty(&m).unwrap());
    // Leave the engine: the session stops it only if nothing is unsaved; discard explicitly here.
    let _ = r.link().session.exit(zene_link::ExitChoice::Discard);
}
