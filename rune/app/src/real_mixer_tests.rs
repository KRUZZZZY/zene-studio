//! Q050-511 on the real engine (gated on `ZENE_ENGINE_BIN`; prints `DID NOT RUN` without it). One
//! engine, in a sandbox (own HOME, Dummy audio device): NO SOUND is played anywhere. Audio effect is
//! proven by OFFLINE renders (`render.render`) measured from the WAV file, never called audible.
//!
//! Fixture (built through the link, saved): instrument tracks A, B and C (TripleOscillator), each a
//! MIDI clip over bars 1-2 with a note on every beat (keys 57, 64, 60), all on the master (as the
//! engine's `track.add` leaves them). The headless UI then:
//! - gives A and B channels of their own (`Command::OwnChannel`: two engine undo steps, one Undo);
//! - sets volume, pan, mute and solo through its own command layer and input, and after every step
//!   compares the UI's model with the engine read afresh on a SECOND connection (0 differences);
//! - drags A's fader for 600 frames (ack times, ONE engine undo step, final value = the engine's);
//! - plays: A's meter moves, muted B's stays at rest;
//! - renders offline before/after each mixer change and each effect step (Amplifier: Volume 50% is
//!   -6.02 dB; bypassed it equals the render without it) and after each undo;
//! - routes A and B into a new channel and mutes that channel: silence;
//! - saves and reopens: the model equals the engine and the render equals the one before the save.
//!
//! Evidence: `$ZENE_ENGINE_EVIDENCE/real-mixer/` (`metrics.json`, WAV files, protocol logs, fixture).

use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use rune::{Env, Runtime};
use serde_json::{Value, json};
use zene_link::render::render_check;
use zene_link::runtime::Sandbox;
use zene_link::store::model::EProject;
use zene_link::transport::default_transport;
use zene_link::{ConnOptions, Connection, EngineSpec, Session, SessionOptions};

use crate::command::Command;
use crate::engine::Engine;
use crate::model::*;
use crate::state::*;
use crate::ui;
use crate::zene::ZeneEngine;

const T: Duration = Duration::from_secs(60);
const FRAME: Duration = Duration::from_millis(16);
/// The render range: bars 1-2 (engine ticks).
const RANGE: (i64, i64) = (0, 384);

fn call(c: &Connection, cmd: &str, args: Value) -> Value {
    c.call(cmd, args.clone(), T).unwrap_or_else(|e| panic!("{cmd} {args}: {e}"))
}

fn build(c: &Connection, path: &Path) {
    for (name, key) in [("A", 57), ("B", 64), ("C", 60)] {
        let t = call(c, "track.add", json!({"type": "instrument", "name": name, "instrument": "tripleoscillator"}));
        let clip = call(c, "clip.add", json!({"track": t["id"], "position": 0, "length": 384, "name": format!("{name} clip")}));
        let notes: Vec<Value> = (0..8).map(|i| json!({"key": key, "position": i * 48, "length": 44, "velocity": 100})).collect();
        call(c, "note.add_many", json!({"clip": clip["id"].as_str().or(clip["clip"].as_str()), "notes": notes}));
    }
    call(c, "transport.set_tempo", json!({"bpm": 120}));
    call(c, "project.save", json!({"path": path}));
}

struct Rig {
    rt: Runtime<App>,
    second: Connection,
    sock: PathBuf,
    ev: PathBuf,
    renders: Vec<Value>,
    steps: Vec<Value>,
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
    fn until(&mut self, what: &str, f: impl Fn(&mut Rig) -> bool) {
        let t0 = Instant::now();
        while !f(self) {
            assert!(t0.elapsed() < T, "timed out waiting for {what}; status {:?}", self.rt.state.status);
            self.frame();
        }
    }
    fn id(&self, name: &str) -> TrackId {
        self.rt.state.project.tracks.iter().find(|t| t.name == name).unwrap_or_else(|| panic!("no track {name}")).id
    }
    fn track(&self, name: &str) -> Track {
        self.rt.state.project.track(self.id(name)).unwrap().clone()
    }
    fn mixer(&self) -> crate::mixer_model::MixerView {
        self.rt.state.engine.mixer_view().cloned().unwrap()
    }
    /// Every difference between the UI and the engine read afresh on the second connection: the
    /// model (volume, pan, own mute, solo, strips, clips, notes) and the solo-muted state.
    fn diffs(&mut self, step: &str) -> Vec<String> {
        self.settle();
        let truth = EProject::read_blocking(&self.second, T).expect("read the engine");
        let ui = self.rt.state.project.clone();
        let mut out = crate::zene::compare(&ui, &crate::zene_view::project(&truth, ui.next_id).0);
        let mv = self.mixer();
        for t in truth.tracks.iter().filter(|t| matches!(t.kind.as_str(), "instrument" | "sample")) {
            let id = crate::zene_view::ui_id(&t.id);
            let shown = mv.strip(id).is_some_and(|s| s.by_solo);
            if shown != t.muted_by_solo {
                out.push(format!("{} muted_by_solo: ui {shown} engine {}", t.name, t.muted_by_solo));
            }
            if mv.strip(id).and_then(|s| s.feeds.as_ref()).map(|f| f.0.as_str()) != t.channel.as_deref() {
                out.push(format!("{} feeds: ui {:?} engine {:?}", t.name, mv.strip(id).and_then(|s| s.feeds.clone()), t.channel));
            }
        }
        for (target, devices) in &truth.chains {
            let ui_chain: Vec<(String, bool)> = mv.strips.values().flat_map(|s| s.chains.iter()).filter(|c| &c.target == target).flat_map(|c| c.devices.iter()).map(|d| (d.id.clone(), d.enabled)).collect();
            let eng: Vec<(String, bool)> = devices.iter().map(|d| (d.id.clone(), d.enabled)).collect();
            if ui_chain != eng && !(ui_chain.is_empty() && !mv.strips.values().any(|s| s.chains.iter().any(|c| &c.target == target))) {
                out.push(format!("chain {target}: ui {ui_chain:?} engine {eng:?}"));
            }
        }
        self.steps.push(json!({"step": step, "differences": out}));
        out
    }
    fn check(&mut self, step: &str) {
        let d = self.diffs(step);
        assert!(d.is_empty(), "after {step}: {d:?}");
    }
    fn render(&mut self, name: &str) -> zene_link::wav::WavStats {
        self.settle();
        let wav = self.ev.join(format!("{name}.wav"));
        let rc = render_check(&self.sock, &wav, Some(RANGE), T).expect("render");
        self.renders.push(json!({"name": name, "render": rc.to_json()}));
        rc.stats
    }
    fn undo_depth(&self) -> i64 {
        call(&self.second, "control.undo_depth", json!({}))["depth"].as_i64().unwrap()
    }
    fn channel(&self, name: &str) -> String {
        self.mixer().strip(self.id(name)).and_then(|s| s.channel.clone()).unwrap_or_else(|| panic!("{name} has no channel"))
    }
}

fn db(a: f64, b: f64) -> f64 {
    20.0 * (a / b).log10()
}

fn pct(v: &mut [f64], p: f64) -> f64 {
    if v.is_empty() {
        return 0.0;
    }
    v.sort_by(|a, b| a.partial_cmp(b).unwrap());
    v[((v.len() - 1) as f64 * p).round() as usize]
}

#[test]
fn real_engine_mixer_effects_routing_and_offline_renders() {
    let Some(bin) = std::env::var_os("ZENE_ENGINE_BIN").map(PathBuf::from) else {
        eprintln!("DID NOT RUN real_engine_mixer_effects_routing_and_offline_renders: set ZENE_ENGINE_BIN (see rune/README.md)");
        return;
    };
    let base = std::env::var_os("ZENE_ENGINE_EVIDENCE").map(PathBuf::from).unwrap_or_else(|| std::env::temp_dir().join(format!("zene-rune-real-{}", std::process::id())));
    let ev = base.join("real-mixer");
    let _ = std::fs::remove_dir_all(&ev);
    std::fs::create_dir_all(&ev).unwrap();
    eprintln!("real-mixer: evidence in {}", ev.display());
    let sb = Sandbox::create(&ev.join("sandbox")).unwrap();
    let spec = |project: Option<&Path>| EngineSpec { config: Some(sb.config.clone()), env: sb.env.clone(), cwd: Some(sb.root.clone()), project: project.map(Path::to_path_buf), ..EngineSpec::new(&bin) };
    let rt_dir = |n: &str| PathBuf::from(format!("/tmp/zrm-{}-{n}", std::process::id()));
    let o = |sub: &str| SessionOptions { runtime_dir: Some(rt_dir(sub)), log_dir: Some(ev.join(sub)), ready_timeout: T, spawn_timeout: T, ..Default::default() };
    let mut m = json!({"audio_device": "Dummy (no sound output): nothing was played; audio evidence is offline renders measured from WAV files"});

    let song = ev.join("mix.mmpz");
    {
        let mut s = Session::supervise(spec(None), o("fixture"));
        s.wait_ready(T).unwrap();
        build(s.connection().unwrap(), &song);
        s.stop_if_clean().unwrap();
    }
    let mut e = ZeneEngine::start(Session::supervise(spec(Some(&song)), o("ui")));
    let model = e.take_reload().expect("the first model");
    let mut app = App::with(model, Box::new(e));
    app.zoom_fit();
    let mut rt = Runtime::new(app, ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
    rt.on_key = Some(crate::on_key);
    rt.poll = Some(crate::poll);
    let sock = rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap().session.socket_path();
    let second = Connection::open(&*default_transport(), &sock, ConnOptions::default()).unwrap();
    let mut r = Rig { rt, second, sock, ev: ev.clone(), renders: Vec::new(), steps: Vec::new() };
    m["engine_version"] = call(&r.second, "control.ping", json!({}))["version"].clone();
    r.settle();
    r.until("the effect catalogue", |r| !r.mixer().catalog.is_empty());
    r.check("open");
    assert!(!r.track("A").strip && !r.track("B").strip, "the fixture's tracks feed the master");

    // Own channels through the UI: two engine steps, one Undo.
    let d0 = r.undo_depth();
    let a = r.id("A");
    r.run(Command::SelectTrack(a));
    r.run(Command::OwnChannel(a));
    r.until("A's channel", |r| r.track("A").strip);
    r.check("own channel A");
    let own_steps = r.undo_depth() - d0;
    r.run(Command::Undo);
    r.until("A back on the master", |r| !r.track("A").strip);
    r.check("undo own channel A");
    m["own_channel"] = json!({"engine_undo_steps": own_steps, "after_one_ui_undo": r.undo_depth() - d0});
    assert_eq!((own_steps, r.undo_depth() - d0), (2, 0), "{}", m["own_channel"]);
    for n in ["A", "B"] {
        let id = r.id(n);
        r.run(Command::OwnChannel(id));
        r.until("a channel", |r| r.track(n).strip);
    }
    r.check("own channels A and B");
    let (a, b, c) = (r.id("A"), r.id("B"), r.id("C"));

    // Only A sounds for the measurements: B and C muted from the UI (B's strip, C's header path).
    r.run(Command::SetMute(b, true));
    r.run(Command::SetMute(c, true));
    r.check("mute B and C");
    let base_r = r.render("a-alone");
    assert!(!base_r.is_silent() && base_r.rms > 1e-4, "A alone is not silent: {:?}", base_r);

    // Volume -6 dB: the render's RMS drops by 6 dB (the fader is linear gain after the instrument).
    r.run(Command::SetVolume(a, -6.0));
    r.check("volume A -6 dB");
    let vol = r.render("a-minus-6db");
    let vol_db = db(vol.rms, base_r.rms);
    m["render_volume"] = json!({"expected_db": -6.0, "measured_db": vol_db, "tolerance_db": 0.2});
    assert!((vol_db + 6.0).abs() < 0.2, "{}", m["render_volume"]);
    r.run(Command::Undo);
    r.until("volume undone", |r| r.track("A").volume_db.abs() < 0.05);
    r.check("undo volume");
    let undone = r.render("a-volume-undone");
    assert!(db(undone.rms, base_r.rms).abs() < 0.1, "undo restores the level: {}", db(undone.rms, base_r.rms));

    // Pan hard left: the right channel goes to (near) silence.
    r.run(Command::SetPan(a, -1.0));
    r.check("pan A hard left");
    let pan = r.render("a-pan-left");
    let (l, rr) = (pan.channel_rms[0], pan.channel_rms[1]);
    m["render_pan_left"] = json!({"left_rms_dbfs": zene_link::wav::dbfs(l), "right_rms_dbfs": zene_link::wav::dbfs(rr), "left_minus_right_db": db(l, rr.max(1e-12))});
    assert!(rr < l * 0.01, "right at least 40 dB under left: {}", m["render_pan_left"]);
    r.run(Command::Undo);
    r.until("pan undone", |r| r.track("A").pan.abs() < 0.01);
    r.check("undo pan");

    // Mute: silence; undo: sound again.
    r.run(Command::SetMute(a, true));
    r.check("mute A");
    let muted = r.render("a-muted");
    assert!(muted.is_silent(), "a muted A renders silence: {muted:?}");
    r.run(Command::Undo);
    r.until("mute undone", |r| !r.track("A").mute);
    r.check("undo mute");

    // Solo: the engine's exclusive solo; B silenced by it (not by its own mute) shows that apart.
    r.run(Command::SetMute(b, false));
    r.run(Command::SetSolo(a, true));
    r.check("solo A");
    assert!(r.mixer().strip(b).unwrap().by_solo, "B is silenced by A's solo");
    let solo_r = r.render("a-soloed");
    assert!(db(solo_r.rms, base_r.rms).abs() < 0.1, "with A soloed only A sounds: {}", db(solo_r.rms, base_r.rms));
    r.run(Command::SetSolo(a, false));
    r.run(Command::SetMute(b, true));
    r.check("unsolo A, mute B");

    // Effects: Amplifier inserted on A's channel (unity: no change), Volume 50% (-6.02 dB), bypassed
    // (equals no effect), then each step undone.
    let ach = r.channel("A");
    let amp = r.mixer().catalog.iter().find(|e| e.name == "Amplifier").expect("the built-in Amplifier").device.clone();
    let d1 = r.undo_depth();
    r.run(Command::InsertEffect { target: ach.clone(), device: amp.clone() });
    r.until("the amplifier", |r| r.mixer().strip(r.id("A")).is_some_and(|s| s.chains.iter().any(|c| c.devices.iter().any(|d| d.name == "Amplifier" && !d.pending && !d.params.is_empty()))));
    r.check("insert amplifier");
    let fx = r.mixer().strip(a).unwrap().chains.iter().flat_map(|c| c.devices.iter()).find(|d| d.name == "Amplifier").unwrap().clone();
    let vol_param = fx.params.iter().find(|p| p.name == "Volume").expect("its Volume").index;
    let ins = r.render("a-amp-unity");
    r.run(Command::SetParam { target: ach.clone(), plugin: fx.id.clone(), index: vol_param, value: 50.0 });
    r.check("amplifier volume 50");
    let half = r.render("a-amp-50");
    r.run(Command::BypassEffect { target: ach.clone(), plugin: fx.id.clone(), bypass: true });
    r.check("bypass amplifier");
    let byp = r.render("a-amp-bypassed");
    m["render_effect"] = json!({"effect": "built-in Amplifier on A's channel, Volume parameter 100% -> 50% (a gain of 0.5 = -6.02 dB)",
        "insert_at_unity_db": db(ins.rms, base_r.rms), "volume_50_db": db(half.rms, base_r.rms), "bypassed_db": db(byp.rms, base_r.rms), "tolerance_db": 0.2,
        "engine_undo_steps_insert_param_bypass": r.undo_depth() - d1});
    assert!(db(ins.rms, base_r.rms).abs() < 0.2 && (db(half.rms, base_r.rms) + 6.02).abs() < 0.2 && db(byp.rms, base_r.rms).abs() < 0.2, "{}", m["render_effect"]);
    r.run(Command::Undo);
    r.check("undo bypass");
    let u1 = r.render("a-amp-bypass-undone");
    r.run(Command::Undo);
    r.check("undo param");
    let u2 = r.render("a-amp-param-undone");
    r.run(Command::Undo);
    r.until("the amplifier gone", |r| r.mixer().strip(r.id("A")).is_some_and(|s| s.chains.iter().all(|c| c.devices.is_empty())));
    r.check("undo insert");
    let u3 = r.render("a-amp-insert-undone");
    m["render_effect_undo"] = json!({"bypass_undone_db": db(u1.rms, base_r.rms), "param_undone_db": db(u2.rms, base_r.rms), "insert_undone_db": db(u3.rms, base_r.rms)});
    assert!((db(u1.rms, base_r.rms) + 6.02).abs() < 0.2 && db(u2.rms, base_r.rms).abs() < 0.2 && db(u3.rms, base_r.rms).abs() < 0.2, "{}", m["render_effect_undo"]);
    // A refused insert (an unloadable device) is said; nothing is sent.
    if let Some(bad) = r.mixer().catalog.iter().find(|e| e.problem.is_some()).cloned() {
        r.run(Command::InsertEffect { target: ach.clone(), device: bad.device.clone() });
        m["unloadable_effect"] = json!({"name": bad.name, "status": r.rt.state.status});
    }

    // A 600-frame fader drag on A: streamed, one engine undo step, the final value the engine's.
    std::thread::sleep(Duration::from_millis(450));
    let d2 = r.undo_depth();
    let calls0 = r.link().log.lock().unwrap().calls.len();
    let key = format!("fader-{a}");
    let (x, y) = r.rt.find(&key).expect("A's fader");
    r.rt.pointer_move(x, y);
    r.rt.pointer_down(x, y);
    let mut frames = Vec::new();
    for i in 1..=600 {
        let dy = 40.0 * ((i as f32) / 600.0 * std::f32::consts::TAU * 2.0).sin();
        r.rt.pointer_move(x, y + dy);
        let f0 = Instant::now();
        r.rt.frame(1.0 / 60.0);
        frames.push(f0.elapsed().as_secs_f64() * 1000.0);
        std::thread::sleep(FRAME.saturating_sub(f0.elapsed()));
    }
    r.rt.pointer_up(x, y + 30.0);
    r.settle();
    let mut acks: Vec<f64> = r.link().log.lock().unwrap().calls[calls0..].iter().filter(|c| c.0 == "mixer.set_volume").map(|c| c.1 as f64).collect();
    let n_acks = acks.len();
    let shown = r.track("A").volume_db;
    let engine = call(&r.second, "mixer.get_state", json!({}))["channels"].as_array().unwrap().iter().find(|c| c["id"] == ach.as_str()).unwrap()["volume"].as_f64().unwrap();
    let drag_steps = r.undo_depth() - d2;
    m["fader_drag"] = json!({"frames": 600, "set_volume_requests": n_acks, "ack_ms_p50": pct(&mut acks, 0.5), "ack_ms_p95": pct(&mut acks, 0.95), "ack_ms_max": pct(&mut acks, 1.0),
        "engine_undo_steps": drag_steps, "ui_db": shown, "engine_gain": engine, "engine_db": crate::zene_view::gain_to_db(engine),
        "frame_ms_p50": pct(&mut frames.clone(), 0.5), "frame_ms_p95": pct(&mut frames, 0.95)});
    assert!(m["fader_drag"]["ack_ms_p95"].as_f64().unwrap() < 16.7, "{}", m["fader_drag"]);
    assert_eq!(drag_steps, 1, "one engine undo step for the whole drag: {}", m["fader_drag"]);
    assert!((crate::zene_view::gain_to_db(engine) - shown).abs() < 0.06, "{}", m["fader_drag"]);
    r.check("fader drag");
    r.run(Command::Undo);
    r.until("the drag undone", |r| r.track("A").volume_db.abs() < 0.05);
    r.check("undo fader drag");

    // Playing: A's meter moves, muted B's stays at rest; frame cost while meters move.
    let cn = r.link().session.connection().unwrap().clone();
    let b0 = cn.counters();
    r.run(Command::Play);
    let (t0, mut fed, mut rest, mut play_frames) = (Instant::now(), 0f32, 0f32, Vec::new());
    let bch = r.channel("B");
    while t0.elapsed() < Duration::from_millis(2500) {
        let f0 = Instant::now();
        r.rt.frame(1.0 / 60.0);
        play_frames.push(f0.elapsed().as_secs_f64() * 1000.0);
        std::thread::sleep(FRAME.saturating_sub(f0.elapsed()));
        let tl = r.link().telemetry();
        let lv = |ch: &str| tl.levels.iter().find(|l| l.0 == ch).map_or(0.0, |l| l.1);
        fed = fed.max(lv(&ach));
        rest = rest.max(lv(&bch));
    }
    let secs = t0.elapsed().as_secs_f64();
    let b1 = cn.counters();
    let ui_a = r.rt.state.engine.snapshot().meter(a).1;
    r.run(Command::Stop);
    m["meters_playing"] = json!({"a_peak_rms": fed, "muted_b_peak_rms": rest, "ui_a_hold": ui_a, "frame_ms_p50": pct(&mut play_frames.clone(), 0.5), "frame_ms_p95": pct(&mut play_frames, 0.95),
        "bytes_in_per_s": (b1.bytes_in - b0.bytes_in) as f64 / secs, "bytes_out_per_s": (b1.bytes_out - b0.bytes_out) as f64 / secs, "requests_per_s": (b1.lines_out - b0.lines_out) as f64 / secs});
    assert!(fed > 0.0 && rest == 0.0 && ui_a > 0.0, "{}", m["meters_playing"]);
    r.check("after playing");

    // Routing: A and B into a new channel (a shared channel is a bus strip); muting it silences A.
    r.run(Command::SetMute(b, false));
    r.run(Command::AddChannel);
    r.settle();
    let fresh = r.mixer().channels.iter().map(|c| c.0.clone()).find(|id| id != &ach && id != &bch && r.mixer().channels.first().map(|m| &m.0) != Some(id)).expect("the new channel");
    r.run(Command::RouteTrack { track: a, channel: fresh.clone() });
    r.run(Command::RouteTrack { track: b, channel: fresh.clone() });
    r.check("route A and B to a new channel");
    let bus = r.rt.state.project.tracks.iter().find(|t| t.kind == TrackKind::Bus && r.mixer().strip(t.id).and_then(|s| s.channel.clone()).as_deref() == Some(fresh.as_str())).expect("the shared channel's strip").id;
    r.run(Command::SetMute(bus, true));
    r.check("mute the shared channel");
    let routed = r.render("a-b-routed-channel-muted");
    assert!(routed.is_silent(), "the muted channel silences the tracks routed into it: {routed:?}");
    r.run(Command::SetMute(bus, false));
    r.check("unmute the shared channel");
    let before_save = r.render("before-save");

    // Save and reopen (the second connection): the UI equals the engine; the render is the same.
    let again = ev.join("mix-saved.mmpz");
    call(&r.second, "project.save", json!({"path": again}));
    call(&r.second, "project.open", json!({"path": again}));
    r.until("reopened", |r| r.link().store.stats.full_resyncs >= 1);
    r.check("save and reopen");
    let after = r.render("after-reopen");
    m["save_reopen"] = json!({"render_db_difference": db(after.rms, before_save.rms), "peak_before": before_save.peak, "peak_after": after.peak});
    assert!(db(after.rms, before_save.rms).abs() < 0.1, "{}", m["save_reopen"]);

    m["steps"] = json!(r.steps);
    m["renders"] = json!(r.renders);
    m["store_stats"] = json!(format!("{:?}", r.link().store.stats));
    std::fs::write(ev.join("metrics.json"), serde_json::to_string_pretty(&m).unwrap()).unwrap();
    eprintln!("real-mixer metrics: {}", serde_json::to_string_pretty(&m).unwrap());
    let _ = r.link().session.exit(zene_link::ExitChoice::Discard);
}
