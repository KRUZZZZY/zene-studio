//! W7 on the real engine (gated on `ZENE_ENGINE_BIN`; prints `DID NOT RUN` without it). One engine
//! at a time, sandboxed (own HOME and TMPDIR, the Dummy audio device): NO SOUND is played anywhere.
//! Where an input is needed (retrospective and sampler capture, a route's input channel) the engine
//! runs with its loopback TEST FIXTURE (`LMMS_DUMMY_LOOPBACK=1`: each rendered period fed back as
//! the capture input): regression evidence, never proof that a real input records.
//!
//! Every step goes through the UI's own controls; after it the engine is read afresh on a second
//! connection and compared with what the UI shows, and its undo depth is checked (one step for an
//! edit, none for monitoring state, a refusal or a read). Evidence under
//! `$ZENE_ENGINE_EVIDENCE/real-w7/<test>/` (`metrics.json`, the protocol logs, files written).

use std::path::PathBuf;
use std::time::{Duration, Instant};

use rune::{Env, Key, KeyEvent, Mods, Runtime};
use serde_json::{Value, json};
use zene_link::runtime::Sandbox;
use zene_link::transport::default_transport;
use zene_link::{ConnOptions, Connection, EngineSpec, Session, SessionOptions};

use crate::command::Command;
use crate::engine::Engine;
use crate::model::*;
use crate::state::*;
use crate::tools::ToolKey;
use crate::tools_ui::{Panel, TCmd};
use crate::ui;
use crate::w7::WKey;
use crate::w7_ui::WCmd;
use crate::zene::ZeneEngine;

pub(crate) const T: Duration = Duration::from_secs(60);

pub(crate) fn call(c: &Connection, cmd: &str, args: Value) -> Value {
    c.call(cmd, args.clone(), T).unwrap_or_else(|e| panic!("{cmd} {args}: {e}"))
}
pub(crate) fn depth(c: &Connection) -> i64 {
    let v = call(c, "control.undo_depth", json!({}));
    v["depth"].as_i64().unwrap_or(-1) + v["evicted"].as_i64().unwrap_or(0)
}

pub(crate) struct QuitOnDrop(PathBuf);
impl Drop for QuitOnDrop {
    fn drop(&mut self) {
        if let Ok(c) = Connection::open(&*default_transport(), &self.0, ConnOptions::default()) {
            let _ = c.call("control.quit", json!({"save": false}), Duration::from_secs(5));
        }
    }
}

pub(crate) struct Rig {
    pub rt: Runtime<App>,
    pub second: Connection,
    pub ev: PathBuf,
    pub steps: Vec<Value>,
    pub d: i64,
    /// The last control pressed and when: a second press of it waits out the double-click time.
    last: Option<(String, Instant)>,
    _guard: QuitOnDrop,
}

impl Rig {
    pub fn frame(&mut self) {
        self.rt.frame(1.0 / 60.0);
        std::thread::sleep(Duration::from_millis(16));
    }
    pub fn settle(&mut self) {
        let t0 = Instant::now();
        let mut quiet = 0;
        while quiet < 3 {
            self.frame();
            quiet = if self.rt.state.engine.idle() { quiet + 1 } else { 0 };
            assert!(t0.elapsed() < T, "not settled");
        }
    }
    pub fn run(&mut self, c: Command) {
        self.rt.update(|s, _| s.run(c));
        self.settle();
    }
    pub fn w7(&mut self, c: WCmd) {
        self.run(Command::W7(c));
    }
    pub fn set(&mut self, tool: &'static str, field: &'static str, v: &str) {
        self.rt.update(|s, _| s.run(Command::Tools(TCmd::Set { tool, field, value: v.into() })));
    }
    pub fn form(&mut self, tool: &'static str) {
        self.run(Command::Tools(TCmd::Run(tool)));
    }
    /// Press a control (focused first, which scrolls a panel to it).
    pub fn click(&mut self, key: &str) {
        while self.last.as_ref().is_some_and(|(k, t)| k == key && t.elapsed() < Duration::from_millis(700)) {
            self.frame();
        }
        self.last = Some((key.to_string(), Instant::now()));
        // A control below its scrolling column's edge: the wheel over the column brings it into view.
        for _ in 0..40 {
            let (x, y) = self.rt.find(key).unwrap_or_else(|| panic!("no element {key}"));
            let hit = self.rt.element_at(x, y).is_some_and(|p| format!("{p:?}").contains(key));
            if hit {
                break;
            }
            let dy = if y > 600.0 { -60.0 } else { 60.0 };
            self.rt.wheel_event(rune::WheelEvent::new(0.0, dy).at(x, y.clamp(530.0, 740.0)));
            self.frame();
        }
        let (x, y) = self.rt.find(key).unwrap_or_else(|| panic!("no element {key}"));
        self.rt.pointer_move(x, y);
        self.rt.pointer_down(x, y);
        self.frame();
        self.rt.pointer_up(x, y);
        self.settle();
    }
    pub fn drag(&mut self, from: (f32, f32), by: (f32, f32)) {
        self.rt.pointer_move(from.0, from.1);
        self.rt.pointer_down(from.0, from.1);
        for i in 1..=6 {
            let k = i as f32 / 6.0;
            self.rt.pointer_move(from.0 + by.0 * k, from.1 + by.1 * k);
            self.frame();
        }
        self.rt.pointer_up(from.0 + by.0, from.1 + by.1);
        self.settle();
    }
    pub fn undo(&mut self) {
        let mac = cfg!(target_os = "macos");
        self.rt.key(KeyEvent { key: Key::Command('z'), mods: Mods { cmd: true, ctrl: !mac, logo: mac, ..Mods::default() } });
        self.settle();
    }
    pub fn until(&mut self, what: &str, f: impl Fn(&Rig) -> bool) {
        let t0 = Instant::now();
        while !f(self) {
            self.frame();
            assert!(t0.elapsed() < Duration::from_secs(30), "{what} never happened; status {:?}", self.rt.state.status);
        }
    }
    pub fn view(&self, k: WKey) -> Option<Value> {
        self.rt.state.engine.tools().and_then(|v| v.got.get(&ToolKey::W7(k)).filter(|g| !g.stale).map(|g| g.value.clone()))
    }
    /// After a step: the engine's undo depth moved by `want`, the UI's project equals the engine's,
    /// and (when given) the UI's view of `cmd` equals the engine's answer read now.
    pub fn check(&mut self, what: &str, want: i64, read: Option<(WKey, &str, Value)>) {
        self.settle();
        let now = depth(&self.second);
        let ui = self.rt.state.project.clone();
        let diff = self.rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap().reconcile(&ui);
        let mut same = Value::Null;
        if let Some((k, cmd, args)) = read {
            self.until(&format!("{what}: the view reread"), |r| r.view(k.clone()).is_some());
            let fresh = call(&self.second, cmd, args);
            let shown = self.view(k).unwrap();
            same = json!(steady(&shown) == steady(&fresh));
            assert_eq!(steady(&shown), steady(&fresh), "{what}: the UI shows the engine's {cmd}");
        }
        self.steps.push(json!({"step": what, "engine_undo_steps": now - self.d, "differences": diff, "view_equals_engine": same, "status": self.rt.state.status}));
        assert_eq!(now - self.d, want, "{what}: engine undo steps (status {:?})", self.rt.state.status);
        assert!(diff.is_empty(), "{what}: {diff:#?}");
        self.d = now;
    }
    pub fn write(&self, metrics: Value) {
        let m = json!({"steps": self.steps, "metrics": metrics});
        std::fs::write(self.ev.join("metrics.json"), serde_json::to_string_pretty(&m).unwrap()).unwrap();
    }
}

/// Fields that move by themselves (timings, the play head) are not compared.
fn steady(v: &Value) -> Value {
    let mut v = v.clone();
    if let Some(o) = v.as_object_mut() {
        for k in ["elapsed_ms", "position_ticks", "punch_active", "interval_ms"] {
            o.remove(k);
        }
    }
    v
}

/// A sandboxed engine (with the loopback fixture when `loopback`) and the headless UI on it.
pub(crate) fn start(test: &str, loopback: bool) -> Option<Rig> {
    let Some(bin) = std::env::var_os("ZENE_ENGINE_BIN").map(PathBuf::from) else {
        eprintln!("DID NOT RUN {test}: set ZENE_ENGINE_BIN (see rune/README.md)");
        return None;
    };
    let base = std::env::var_os("ZENE_ENGINE_EVIDENCE").map(PathBuf::from).unwrap_or_else(|| std::env::temp_dir().join(format!("zene-rune-real-{}", std::process::id())));
    let ev = base.join("real-w7").join(test);
    let _ = std::fs::remove_dir_all(&ev);
    std::fs::create_dir_all(&ev).unwrap();
    let sb = Sandbox::create(&ev.join("sandbox")).unwrap();
    let mut env = sb.env.clone();
    if loopback {
        env.push(("LMMS_DUMMY_LOOPBACK".into(), "1".into()));
    }
    let spec = EngineSpec { config: Some(sb.config.clone()), env, cwd: Some(sb.root.clone()), ..EngineSpec::new(&bin) };
    let o = SessionOptions { runtime_dir: Some(PathBuf::from(format!("/tmp/zrw7-{}-{}", std::process::id(), &test[12..16]))), log_dir: Some(ev.join("ui")), ready_timeout: T, spawn_timeout: T, ..Default::default() };
    let mut e = ZeneEngine::start(Session::supervise(spec, o));
    let model = e.take_reload().expect("the first model within the start-up wait");
    let mut app = App::with(model, Box::new(e));
    app.zoom_fit();
    let mut rt = Runtime::new(app, ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
    rt.on_key = Some(crate::on_key);
    rt.poll = Some(crate::poll);
    let sock = rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap().session.socket_path();
    let second = Connection::open(&*default_transport(), &sock, ConnOptions::default()).unwrap();
    let mut r = Rig { rt, d: 0, second, ev, steps: Vec::new(), last: None, _guard: QuitOnDrop(sock) };
    r.settle();
    r.d = depth(&r.second);
    Some(r)
}

/// A sample track `name` with generated audio clips (engine ids): (track, clips).
pub(crate) fn audio_track(r: &mut Rig, name: &str, clips: &[(&str, i64, i64, f64)]) -> (String, Vec<String>) {
    let t = call(&r.second, "track.add", json!({"type": "sample", "name": name}))["track"].as_str().unwrap().to_string();
    let ids: Vec<String> = clips.iter().map(|(kind, pos, len, amp)| call(&r.second, "sample.generate", json!({"track": t, "position": pos, "length": len, "kind": kind, "frequency": 220, "amplitude": amp}))["clip"].as_str().unwrap().to_string()).collect();
    let last: Option<ClipId> = ids.last().map(|l| l.trim_start_matches("clip-").parse().unwrap());
    let tid = uid(&t);
    r.until("the track and its clips reach the UI", |r| r.rt.state.project.track(tid).is_some() && last.is_none_or(|l| r.rt.state.project.clip(l).is_some()));
    r.settle();
    r.d = depth(&r.second);
    (t, ids)
}

pub(crate) fn uid(e: &str) -> u32 {
    e.rsplit('-').next().unwrap().parse().unwrap()
}

#[test]
fn real_engine_take_lanes_and_comping_w7() {
    let Some(mut r) = start("real_engine_take_lanes_and_comping_w7", false) else { return };
    let (t, c) = audio_track(&mut r, "Vox", &[("tone", 0, 384, 0.5), ("pink", 0, 384, 0.3)]);
    let comp = |t: &str| (WKey::Comp(uid(t)), "comp.get_state", json!({"track": t}));
    r.run(Command::SelectTrack(uid(&t)));
    r.run(Command::Tools(TCmd::Show(Panel::Takes)));
    r.until("the take lanes", |r| r.view(WKey::Comp(uid(&t))).is_some());
    r.click("takes-add");
    r.check("add lane 1", 1, Some(comp(&t)));
    r.click("takes-add");
    r.check("add lane 2", 1, Some(comp(&t)));
    for (clip, lane) in [(&c[0], 0), (&c[1], 1)] {
        r.run(Command::SelectClip(uid(clip), false));
        r.click(&format!("take-assign-{lane}"));
        r.check(&format!("put {clip} on lane {lane}"), 1, Some(comp(&t)));
    }
    r.run(Command::SelectTrack(uid(&t)));
    // A swipe along lane 1 (the pink take) over bar 1's second half.
    let strip = r.rt.presented("take-lane-1").unwrap().0;
    let (x0, x1) = (strip[0] + strip[2] * 0.25, strip[0] + strip[2] * 0.5);
    r.drag((x0, strip[1] + strip[3] / 2.0), (x1 - x0, 0.0));
    r.check("swipe-comp lane 1", 1, Some(comp(&t)));
    let segs = r.view(WKey::Comp(uid(&t))).unwrap()["composite"]["segments"].clone();
    assert_eq!(segs.as_array().map(|a| a.len()), Some(1), "{segs}");
    assert_eq!((segs[0]["begin"].as_i64(), segs[0]["end"].as_i64(), segs[0]["lane"].as_i64()), (Some(96), Some(192), Some(1)), "the swipe snapped to the beat grid: {segs}");
    // The keyboard: lane 0, mark at 0, move to 96, Enter.
    r.rt.update(|_, tx| tx.focus("takes-strip", true));
    r.frame();
    r.rt.key(KeyEvent { key: Key::Up, mods: Mods::default() });
    r.rt.update(|s, _| s.w7.cursor = 0);
    r.rt.key(KeyEvent { key: Key::Text("m".into()), mods: Mods::default() });
    r.rt.key(KeyEvent { key: Key::Right, mods: Mods::default() });
    r.rt.key(KeyEvent { key: Key::Right, mods: Mods::default() });
    r.rt.key(KeyEvent { key: Key::Enter, mods: Mods::default() });
    r.check("keyboard comp lane 0 from 0 to 96", 1, Some(comp(&t)));
    // Drag the boundary at 96 one beat later.
    let h = r.rt.presented("comp-edge-96").expect("a boundary at 96").0;
    let ppt = strip[2] / (r.view(WKey::Comp(uid(&t))).map_or(384.0, |_| 384.0));
    r.drag((h[0] + h[2] / 2.0, h[1] + h[3] / 2.0), (48.0 * ppt, 0.0));
    r.check("move the comp edge to 144", 1, Some(comp(&t)));
    let segs = r.view(WKey::Comp(uid(&t))).unwrap()["composite"]["segments"].clone();
    assert_eq!(segs[0]["end"], 144, "{segs}");
    // Double-click on lane 0 inside the second segment: cycle the take there.
    let at = strip[0] + strip[2] * (160.0 / 384.0);
    let l0 = r.rt.presented("take-lane-0").unwrap().0;
    for _ in 0..2 {
        r.rt.pointer_move(at, l0[1] + l0[3] / 2.0);
        r.rt.pointer_down(at, l0[1] + l0[3] / 2.0);
        r.rt.pointer_up(at, l0[1] + l0[3] / 2.0);
        r.frame();
    }
    r.check("double-click cycles the take", 1, Some(comp(&t)));
    // Audition and play-all: the first is monitoring state (no step), the second project state.
    r.click("take-audition-1");
    r.check("audition lane 1", 0, None);
    assert_eq!(r.rt.state.engine.tools().and_then(|v| v.last.get("comp.audition")).map(|a| a["auditioning"].clone()), Some(json!(1)));
    r.click("take-audition-1");
    r.check("stop the audition", 0, None);
    r.click("takes-play-all");
    r.check("play all takes on", 1, Some(comp(&t)));
    r.click("takes-play-all");
    r.check("play all takes off", 1, Some(comp(&t)));
    // A refusal: a lane that does not exist; no step, the engine's words.
    r.w7(WCmd::Comp { lane: 9, begin: 0, end: 48 });
    r.check("comp from a missing lane: refused", 0, None);
    assert!(r.rt.state.status.contains("no take lane 9"), "{}", r.rt.state.status);
    // Undo walks back: each Undo one step, the comp as the engine has it.
    let before_undo = call(&r.second, "comp.get_state", json!({"track": t}));
    r.undo();
    r.undo();
    r.check("undo play-all twice", -2, Some(comp(&t)));
    assert_eq!(steady(&call(&r.second, "comp.get_state", json!({"track": t}))), steady(&before_undo), "play-all on then off undone leaves the comp as it was");
    r.undo();
    r.check("undo the cycle", -1, Some(comp(&t)));
    // Consolidate: refused while the takes cross the comp's span (the engine's words; the Qt panel
    // sends the same span); comp the rest of the takes' length, then it renders one clip.
    r.click("takes-consolidate");
    r.check("consolidate across the takes' edges: refused", 0, None);
    assert!(r.rt.state.status.contains("crosses the region's edge"), "{}", r.rt.state.status);
    r.w7(WCmd::Comp { lane: 1, begin: 192, end: 384 });
    r.check("comp lane 1 over bar 2", 1, Some(comp(&t)));
    r.click("takes-consolidate");
    r.check("consolidate the comp", 1, Some(comp(&t)));
    let after = call(&r.second, "comp.get_state", json!({"track": t}));
    assert_eq!(after["take_count"], 1, "one clip plays the comp: {after}");
    // Remove lane 1 (now empty).
    r.click("take-remove-1");
    r.check("remove lane 1", 1, Some(comp(&t)));
    // Split passes: a clip recorded across three loop passes becomes three lanes.
    call(&r.second, "transport.loop_set", json!({"enabled": true, "start_ticks": 0, "end_ticks": 192}));
    let (t2, c2) = audio_track(&mut r, "Loop take", &[("tone", 0, 576, 0.5)]);
    r.run(Command::SelectClip(uid(&c2[0]), false));
    r.click("takes-split");
    r.run(Command::SelectTrack(uid(&t2)));
    r.check("split a three-pass take", 1, Some(comp(&t2)));
    let s2 = call(&r.second, "comp.get_state", json!({"track": t2}));
    assert_eq!(s2["lane_count"], 3, "{s2}");
    // MIDI comping: two MIDI takes on an instrument track's lanes, a range comped from lane 1.
    call(&r.second, "arrangement.modes", json!({"overlap": "free"}));
    let k = call(&r.second, "track.add", json!({"type": "instrument", "name": "Keys", "instrument": "tripleoscillator"}))["track"].as_str().unwrap().to_string();
    let m: Vec<String> = (0..2).map(|i| {
        let c = call(&r.second, "clip.add", json!({"track": k, "position": 0, "length": 192}))["clip"].as_str().unwrap().to_string();
        call(&r.second, "note.add_many", json!({"clip": c, "notes": [{"key": 60 + i * 7, "position": 0, "length": 96, "velocity": 100}]}));
        c
    }).collect();
    r.until("the MIDI takes", |r| r.rt.state.project.clip(uid(&m[1])).is_some());
    r.settle();
    r.d = depth(&r.second);
    r.run(Command::SelectTrack(uid(&k)));
    r.click("takes-add");
    r.click("takes-add");
    r.check("two lanes on Keys", 2, Some(comp(&k)));
    r.run(Command::SelectClip(uid(&m[1]), false));
    r.click("take-assign-1");
    r.run(Command::SelectTrack(uid(&k)));
    r.w7(WCmd::Comp { lane: 1, begin: 0, end: 96 });
    r.check("MIDI: put a take on lane 1 and comp it", 2, Some(comp(&k)));
    let km = call(&r.second, "comp.get_state", json!({"track": k}));
    assert_eq!(km["composite"]["resolved"][0]["clip"], m[1].as_str(), "the MIDI comp plays lane 1's take: {km}");
    // The fixture for the reference snapshots (README): this session saved.
    r.run(Command::SaveAsPath(r.ev.join("takes.mmpz").display().to_string()));
    r.until("saved", |r| r.rt.state.engine.file_info().is_some_and(|f| f.file.is_some() && f.busy.is_none()));
    r.write(json!({"engine": call(&r.second, "control.ping", json!({}))["version"]}));
}

/// The largest absolute sample over source frames `[from, to)` of a clip, read on `c`.
fn peak(c: &Connection, clip: &str, from: i64, to: i64) -> f64 {
    let v = call(c, "sample.peaks", json!({"clip": clip, "buckets": 64, "encoding": "json", "channels": "mix", "start_frame": from, "end_frame": to}));
    v["values"].as_array().unwrap().iter().filter_map(|x| x.as_f64()).fold(0.0, |m, x| m.max(x.abs()))
}

#[test]
fn real_engine_sample_editor_and_warp_w7() {
    let Some(mut r) = start("real_engine_sample_editor_and_warp_w7", false) else { return };
    let (_t, c) = audio_track(&mut r, "Vox", &[("tone", 0, 384, 0.5), ("pink", 384, 384, 0.3)]);
    let a = uid(&c[0]);
    let state = |c: &str| (WKey::ClipState(uid(c)), "clip.get_state", json!({"clip": c}));
    let warp = |c: &str| (WKey::Warp(uid(c)), "warp.list", json!({"clip": c}));
    r.run(Command::SelectClip(a, false));
    r.w7(WCmd::OpenSample);
    r.until("the source's peaks", |r| r.rt.state.engine.tools().is_some_and(|v| v.got.keys().any(|k| matches!(k, ToolKey::W7(WKey::Peaks(x, _, _, _)) if *x == a))));
    r.check("open the sample editor", 0, Some(state(&c[0])));
    let frames = r.view(WKey::ClipState(a)).unwrap()["frames"].as_i64().unwrap();
    let shown = r.rt.state.engine.tools().unwrap().got.iter().find(|(k, _)| matches!(k, ToolKey::W7(WKey::Peaks(x, _, _, _)) if *x == a)).map(|(_, g)| g.value.clone()).unwrap();
    let shown_max = shown["values"].as_array().unwrap().iter().filter_map(|x| x.as_f64()).fold(0.0, |m: f64, x| m.max(x.abs()));
    assert!((shown_max - 0.5).abs() < 0.01, "the drawn peaks are the engine's: {shown_max}");
    // Select the second quarter by dragging on the waveform.
    let w = r.rt.presented("wave").unwrap().0;
    r.drag((w[0] + w[2] * 0.25, w[1] + 60.0), (w[2] * 0.25, 0.0));
    let (s0, s1) = r.rt.state.w7.sel.expect("a selection");
    r.check("select a range (nothing sent)", 0, None);
    // Gain -6 dB on it: half the level inside, the rest untouched.
    r.w7(WCmd::Gain(-6.0));
    r.click("wave-op-gain");
    r.check("range gain -6 dB", 1, Some(state(&c[0])));
    let (inside, outside) = (peak(&r.second, &c[0], s0 + 100, s1 - 100), peak(&r.second, &c[0], 0, s0 - 100));
    assert!((inside - 0.5 * 10f64.powf(-6.0 / 20.0)).abs() < 0.01 && (outside - 0.5).abs() < 0.01, "inside {inside}, outside {outside}");
    r.click("wave-op-silence");
    r.check("silence the range", 1, Some(state(&c[0])));
    assert!(peak(&r.second, &c[0], s0 + 100, s1 - 100) < 1e-6, "silent inside");
    r.undo();
    r.undo();
    r.check("undo silence and gain", -2, Some(state(&c[0])));
    assert!((peak(&r.second, &c[0], s0 + 100, s1 - 100) - 0.5).abs() < 0.01, "the level is back");
    r.click("wave-op-delete");
    r.check("delete the range", 1, Some(state(&c[0])));
    assert_eq!(call(&r.second, "clip.get_state", json!({"clip": c[0]}))["frames"].as_i64(), Some(frames - (s1 - s0)));
    r.undo();
    r.check("undo the delete", -1, Some(state(&c[0])));
    r.click("wave-whole-sample-normalize");
    r.check("normalize", 1, Some(state(&c[0])));
    let norm = peak(&r.second, &c[0], 0, frames);
    assert!((norm - 1.0).abs() < 0.01, "normalized to 0 dBFS: {norm}");
    r.undo();
    r.check("undo normalize", -1, Some(state(&c[0])));
    r.click("wave-whole-sample-fade-in");
    r.check("fade in the whole source", 1, Some(state(&c[0])));
    assert!(peak(&r.second, &c[0], 0, frames / 100) < 0.05, "the start is near silence after the fade");
    // Split stereo: two WAV files beside the project (a saved project: the takes folder).
    let proj = r.ev.join("project");
    std::fs::create_dir_all(&proj).unwrap();
    r.run(Command::SaveAsPath(proj.join("w7.mmpz").display().to_string()));
    r.until("saved", |r| r.rt.state.engine.file_info().is_some_and(|f| f.file.is_some() && f.busy.is_none()));
    r.d = depth(&r.second);
    r.click("wave-split-stereo");
    r.check("split stereo (writes files, no step)", 0, None);
    let q = r.rt.state.status.clone();
    let files: Vec<PathBuf> = std::fs::read_dir(proj.join("w7 takes")).unwrap().filter_map(|e| e.ok().map(|e| e.path())).collect();
    assert_eq!(files.len(), 2, "{q}: {files:?}");
    for f in &files {
        let b = std::fs::read(f).unwrap();
        assert!(b.len() > 44 && &b[..4] == b"RIFF", "{f:?} is a WAV file");
    }
    r.click("wave-whole-mono");
    r.check("to mono", 1, Some(state(&c[0])));
    r.click("wave-split-stereo");
    r.check("split a mono source: refused", 0, None);
    assert!(r.rt.state.status.contains("mono already"), "{}", r.rt.state.status);
    r.click("wave-whole-sample-crop");
    r.check("crop to the window: refused (the clip plays its whole source)", 0, None);
    assert!(r.rt.state.status.contains("nothing to crop"), "{}", r.rt.state.status);
    // Warp: a double-click pins a frame where it plays; its flag dragged later; Delete removes it.
    let x = w[0] + w[2] * 0.4;
    for _ in 0..2 {
        r.rt.pointer_move(x, w[1] + 60.0);
        r.rt.pointer_down(x, w[1] + 60.0);
        r.rt.pointer_up(x, w[1] + 60.0);
        r.frame();
    }
    r.check("add a warp marker by double-click", 1, Some(warp(&c[0])));
    let m = call(&r.second, "warp.list", json!({"clip": c[0]}))["markers"][0].clone();
    let frame = m["source_frame"].as_i64().unwrap();
    let flag = r.rt.presented(&format!("warp-{frame}")).expect("the marker's flag").0;
    r.drag((flag[0] + 5.0, flag[1] + 6.0), (40.0, 0.0));
    r.check("drag the marker later", 1, Some(warp(&c[0])));
    let m2 = call(&r.second, "warp.list", json!({"clip": c[0]}))["markers"][0].clone();
    assert!(m2["source_frame"] == frame && m2["offset_ticks"].as_i64() > m["offset_ticks"].as_i64(), "{m} -> {m2}");
    let k = format!("warp-{frame}");
    r.rt.update(move |_, tx| tx.focus(&k, true));
    r.frame();
    r.rt.key(KeyEvent { key: Key::Delete, mods: Mods::default() });
    r.check("delete the marker", 1, Some(warp(&c[0])));
    r.click("wave-warp-stretch");
    r.check("a stretch mode with nothing to stretch: refused", 0, None);
    assert!(r.rt.state.status.contains("renders linearly"), "{}", r.rt.state.status);
    r.click("wave-warp-tempo");
    r.check("tempo mode: the clip's source tempo", 1, Some(warp(&c[0])));
    assert_eq!(call(&r.second, "warp.list", json!({"clip": c[0]}))["tempo_mode"], "source");
    r.click("wave-warp-stretch");
    r.check("next stretch mode", 1, Some(warp(&c[0])));
    // The pink take: its transients drawn, quantised onto the grid as markers; the spectrogram.
    r.run(Command::SelectClip(uid(&c[1]), false));
    r.until("the pink take's transients", |r| r.view(WKey::Transients(uid(&c[1]))).is_some());
    r.check("open the pink take", 0, Some((WKey::Transients(uid(&c[1])), "clip.transients", json!({"clip": c[1]}))));
    r.click("wave-warp-quantize");
    r.check("quantise its transients to the grid", 1, Some(warp(&c[1])));
    assert!(call(&r.second, "warp.list", json!({"clip": c[1]}))["marker_count"].as_i64() > Some(0));
    r.click("wave-spectro");
    r.check("the spectrogram", 0, Some((WKey::Spectro(uid(&c[1])), "sample.spectrogram", json!({"clip": c[1], "rows": crate::w7::SPECTRO_ROWS, "bands": crate::w7::SPECTRO_BANDS}))));
    r.run(Command::SaveProject);
    r.until("saved", |r| r.rt.state.engine.file_info().is_some_and(|f| !f.modified && f.busy.is_none()));
    r.write(json!({"frames": frames, "selection": [s0, s1], "normalized_peak": norm, "split_files": files}));
}
