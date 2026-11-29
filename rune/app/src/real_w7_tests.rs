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

use std::path::{Path, PathBuf};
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
        let k = key.to_string();
        self.rt.update(move |_, tx| tx.focus(&k, true));
        self.frame();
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
    let mut r = Rig { rt, d: 0, second, ev, steps: Vec::new(), _guard: QuitOnDrop(sock) };
    r.settle();
    r.d = depth(&r.second);
    Some(r)
}

/// A sample track `name` with generated audio clips (engine ids): (track, clips).
pub(crate) fn audio_track(r: &mut Rig, name: &str, clips: &[(&str, i64, i64, f64)]) -> (String, Vec<String>) {
    let t = call(&r.second, "track.add", json!({"type": "sample", "name": name}))["track"].as_str().unwrap().to_string();
    let ids: Vec<String> = clips.iter().map(|(kind, pos, len, amp)| call(&r.second, "sample.generate", json!({"track": t, "position": pos, "length": len, "kind": kind, "frequency": 220, "amplitude": amp}))["clip"].as_str().unwrap().to_string()).collect();
    let last: ClipId = ids.last().unwrap().trim_start_matches("clip-").parse().unwrap();
    r.until("the clips reach the UI", |r| r.rt.state.project.clip(last).is_some());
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
    r.write(json!({"engine": call(&r.second, "control.ping", json!({}))["version"]}));
}
