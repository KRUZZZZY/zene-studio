//! W4 on the real engine (gated on `ZENE_ENGINE_BIN`; prints `DID NOT RUN` without it). One engine
//! at a time, sandboxed (own HOME and TMPDIR, Dummy audio device): NO SOUND is played anywhere;
//! launches and the tuner are asserted through the engine's answers only.
//!
//! 1. Note tools, properties, the property lane, the scale context and snap, key names, the step
//!    grid, a pitch curve and quantise with strength, each through the UI's own controls; after each
//!    the engine is read on a second connection (`note.list` and the rest) and its undo depth grew
//!    by exactly one (a no-op edit by none, and it leaves no UI step); then one Undo per UI step
//!    walks back to the starting notes, properties, scale context and key names.
//! 2. The chord track, a generated progression, the tuning table and the tuner; the clip launcher:
//!    grid, a cell defined, launched (seen playing in the UI from the engine's columns; not an undo
//!    step), stopped, back to arrangement, another client's cell shown, Undo of our own cell.
//!
//! Evidence under `$ZENE_ENGINE_EVIDENCE/real-tools/` (`metrics.json`, the protocol logs).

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
use crate::tools_ui::{Lane, Panel, TCmd};
use crate::ui;
use crate::zene::ZeneEngine;

const T: Duration = Duration::from_secs(60);

fn call(c: &Connection, cmd: &str, args: Value) -> Value {
    c.call(cmd, args.clone(), T).unwrap_or_else(|e| panic!("{cmd} {args}: {e}"))
}
fn depth(c: &Connection) -> i64 {
    call(c, "control.undo_depth", json!({}))["depth"].as_i64().unwrap_or(-1)
}

struct Rig {
    rt: Runtime<App>,
}

struct QuitOnDrop(PathBuf);
impl Drop for QuitOnDrop {
    fn drop(&mut self) {
        if let Ok(c) = Connection::open(&*default_transport(), &self.0, ConnOptions::default()) {
            let _ = c.call("control.quit", json!({"save": false}), Duration::from_secs(5));
        }
    }
}

impl Rig {
    fn frame(&mut self) {
        self.rt.frame(1.0 / 60.0);
        std::thread::sleep(Duration::from_millis(16));
    }
    fn link(&mut self) -> &mut ZeneEngine {
        self.rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap()
    }
    fn settle(&mut self) {
        let t0 = Instant::now();
        let mut quiet = 0;
        while quiet < 3 {
            self.frame();
            quiet = if self.rt.state.engine.idle() { quiet + 1 } else { 0 };
            assert!(t0.elapsed() < T, "not settled");
        }
    }
    fn run(&mut self, c: Command) {
        self.rt.update(|s, _| s.run(c));
        self.settle();
    }
    fn tool(&mut self, c: TCmd) {
        self.run(Command::Tools(c));
    }
    fn set(&mut self, tool: &'static str, field: &'static str, v: &str) {
        self.rt.update(|s, _| s.run(Command::Tools(TCmd::Set { tool, field, value: v.into() })));
    }
    fn click(&mut self, key: &str) {
        // A control below the window's edge (the inspector scrolls): the wheel brings it into view.
        for _ in 0..30 {
            let (x, y) = self.rt.find(key).unwrap_or_else(|| panic!("no element {key}"));
            if (60.0..700.0).contains(&y) {
                break;
            }
            let dy = if y >= 700.0 { -120.0 } else { 120.0 };
            self.rt.wheel_event(rune::WheelEvent::new(0.0, dy).at(x, 400.0));
            self.frame();
        }
        let (x, y) = self.rt.find(key).unwrap_or_else(|| panic!("no element {key}"));
        self.rt.pointer_move(x, y);
        self.rt.pointer_down(x, y);
        self.frame();
        self.rt.pointer_up(x, y);
        self.settle();
    }
    fn undo(&mut self) {
        let mac = cfg!(target_os = "macos");
        self.rt.key(KeyEvent { key: Key::Command('z'), mods: Mods { cmd: true, ctrl: !mac, logo: mac, ..Mods::default() } });
        self.settle();
    }
    fn select(&mut self, pitches: &[u8]) {
        let ids: Vec<NoteId> = self.rt.state.pr_notes().iter().filter(|n| pitches.contains(&n.pitch)).map(|n| n.id).collect();
        self.rt.update(|s, _| {
            s.sel_notes = ids;
            s.pr_active = true;
        });
        self.settle();
    }
    fn name_of(&self, key: &str) -> String {
        crate::a11y_tests::tree_nodes(&self.rt).into_iter().find(|n| n["key"] == key).map(|n| n["name"].as_str().unwrap_or("").to_string()).unwrap_or_default()
    }
    /// Wait (bounded) until `f` holds, a frame at a time.
    fn until(&mut self, what: &str, f: impl Fn(&Rig) -> bool) -> u64 {
        let t0 = Instant::now();
        let mut n = 0;
        while !f(self) {
            self.frame();
            n += 1;
            assert!(t0.elapsed() < Duration::from_secs(20), "{what} never happened");
        }
        n
    }
}

/// The engine's notes of a clip as (position, length, key, velocity, pan, probability).
fn notes(c: &Connection, clip: &str) -> Vec<(i64, i64, i64, i64, i64, f64)> {
    let mut v: Vec<_> = call(c, "note.list", json!({"clip": clip}))["notes"].as_array().unwrap().iter()
        .map(|n| (n["position"].as_i64().unwrap(), n["length"].as_i64().unwrap(), n["key"].as_i64().unwrap(), n["velocity"].as_i64().unwrap(), n["pan"].as_f64().unwrap_or(0.0) as i64, n["probability"].as_f64().unwrap_or(1.0))).collect();
    v.sort_by(|a, b| a.partial_cmp(b).unwrap());
    v
}

/// Start a sandboxed engine and the headless UI on it; a second connection reads the engine.
fn start(name: &str) -> Option<(Rig, Connection, QuitOnDrop, PathBuf, Value)> {
    let Some(bin) = std::env::var_os("ZENE_ENGINE_BIN").map(PathBuf::from) else {
        eprintln!("DID NOT RUN {name}: set ZENE_ENGINE_BIN (see rune/README.md)");
        return None;
    };
    let base = std::env::var_os("ZENE_ENGINE_EVIDENCE").map(PathBuf::from).unwrap_or_else(|| std::env::temp_dir().join(format!("zene-rune-real-{}", std::process::id())));
    let ev = base.join("real-tools").join(name);
    let _ = std::fs::remove_dir_all(&ev);
    std::fs::create_dir_all(&ev).unwrap();
    let sb = Sandbox::create(&ev.join("sandbox")).unwrap();
    let spec = |project: Option<&Path>| EngineSpec { config: Some(sb.config.clone()), env: sb.env.clone(), cwd: Some(sb.root.clone()), project: project.map(Path::to_path_buf), ..EngineSpec::new(&bin) };
    let o = SessionOptions { runtime_dir: Some(PathBuf::from(format!("/tmp/zrw4-{}-{}", std::process::id(), &name[..4]))), log_dir: Some(ev.join("ui")), ready_timeout: T, spawn_timeout: T, ..Default::default() };
    let mut e = ZeneEngine::start(Session::supervise(spec(None), o));
    let model = e.take_reload().expect("the first model within the start-up wait");
    let mut app = App::with(model, Box::new(e));
    app.zoom_fit();
    let mut rt = Runtime::new(app, ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
    rt.on_key = Some(crate::on_key);
    rt.poll = Some(crate::poll);
    let mut r = Rig { rt };
    r.settle();
    let sock = r.link().session.socket_path();
    let guard = QuitOnDrop(sock.clone());
    let second = Connection::open(&*default_transport(), &sock, ConnOptions::default()).unwrap();
    let ping = call(&second, "control.ping", json!({}));
    Some((r, second, guard, ev, json!({"engine_version": ping["version"]})))
}

/// An instrument track "Keys" with a two-bar clip of C4 E4 G4 C#4, made on the second connection.
fn keys_clip(r: &mut Rig, second: &Connection) -> (String, String, ClipId) {
    let t = call(second, "track.add", json!({"type": "instrument", "name": "Keys", "instrument": "tripleoscillator"}))["track"].as_str().unwrap().to_string();
    let c = call(second, "clip.add", json!({"track": t, "position": 0, "length": 384, "name": "riff"}))["clip"].as_str().unwrap().to_string();
    call(second, "note.add_many", json!({"clip": c, "notes": [{"key": 60, "position": 0, "length": 24, "velocity": 100}, {"key": 64, "position": 0, "length": 24, "velocity": 80}, {"key": 67, "position": 48, "length": 24, "velocity": 60}, {"key": 61, "position": 96, "length": 48, "velocity": 120}]}));
    let id: ClipId = c.trim_start_matches("clip-").parse().unwrap();
    r.until("the clip and its notes reach the UI", |r| r.rt.state.project.clip(id).is_some_and(|c| c.notes().len() == 4));
    r.settle();
    (t, c, id)
}

#[test]
fn real_engine_note_tools_properties_scale_and_steps() {
    let Some((mut r, second, _guard, ev, mut metrics)) = start("real_engine_note_tools_properties_scale_and_steps") else { return };
    let (track, clip, cid) = keys_clip(&mut r, &second);
    r.run(Command::OpenPianoRoll(cid));
    r.rt.update(|s, _| s.show_inspector = true);
    r.settle();
    let start_notes = notes(&second, &clip);
    let mut d = depth(&second);
    let mut steps: Vec<Value> = Vec::new();
    let mut ui_steps = 0;
    let mut step = |r: &mut Rig, what: &str, want: i64, d: &mut i64, steps: &mut Vec<Value>| {
        let now = depth(&second);
        let ui = r.rt.state.project.clone();
        let diff = r.link().reconcile(&ui);
        steps.push(json!({"step": what, "engine_undo_steps": now - *d, "differences": diff}));
        assert_eq!(now - *d, want, "{what}: engine undo steps");
        assert!(diff.is_empty(), "{what}: {diff:#?}");
        *d = now;
    };
    // Transpose the selection (C4, E4) by 2.
    r.select(&[60, 64]);
    r.set("note.transpose", "semitones", "2");
    r.tool(TCmd::Run("note.transpose"));
    let keys: Vec<i64> = notes(&second, &clip).iter().map(|n| n.2).collect();
    assert!(keys.contains(&62) && keys.contains(&66) && keys.contains(&67) && keys.contains(&61), "only the selection moved: {keys:?}");
    step(&mut r, "transpose selection", 1, &mut d, &mut steps);
    ui_steps += 1;
    // A no-op: no engine step, no UI step.
    let undo_len = r.rt.state.undo.len();
    r.set("note.velocity_scale", "factor", "1");
    r.tool(TCmd::Run("note.velocity_scale"));
    step(&mut r, "velocity x1 (no-op)", 0, &mut d, &mut steps);
    assert_eq!(r.rt.state.undo.len(), undo_len, "no UI undo step for an edit the engine did not journal");
    // Pan of the selection, from the inspector.
    r.select(&[62, 66]);
    let at = r.rt.find("np-pan-L");
    r.click("np-pan-L");
    assert_eq!(notes(&second, &clip).iter().filter(|n| n.4 == -100).count(), 2, "status {:?}, button at {at:?}, sel {:?}", r.rt.state.status, r.rt.state.sel_notes);
    step(&mut r, "pan left (inspector)", 1, &mut d, &mut steps);
    ui_steps += 1;
    // Probability through the lane: one note.edit at the drag's end.
    r.tool(TCmd::Lane(Lane::Probability));
    let n = r.rt.state.pr_notes().iter().find(|n| n.pitch == 62).copied().unwrap();
    let (x, y) = { let s = &r.rt.state; (s.pr_rect[0] + s.pr_tick_to_x(n.start as f64) + 2.0, s.pr_rect[1] + s.pr_rect[3] + 10.0) };
    r.rt.pointer_move(x, y);
    r.rt.pointer_down(x, y);
    for i in 1..=6 { r.rt.pointer_move(x, y + 3.0 * i as f32); r.frame(); }
    r.rt.pointer_up(x, y + 18.0);
    r.settle();
    let probs: Vec<f64> = notes(&second, &clip).iter().filter(|n| n.5 < 1.0).map(|n| n.5).collect();
    assert_eq!(probs.len(), 2, "both selected notes: {probs:?}");
    step(&mut r, "probability (lane drag)", 1, &mut d, &mut steps);
    ui_steps += 1;
    // The scale context: D major, then snap (C#4 stays: it is in D major; 66 F# in; 67 G in).
    r.tool(TCmd::Show(Panel::Harmony));
    r.set("scale.set", "scale", "Major");
    r.tool(TCmd::Run("scale.set"));
    step(&mut r, "scale Major", 1, &mut d, &mut steps);
    r.set("scale.root_set", "root", "D#");
    r.tool(TCmd::Run("scale.root_set"));
    step(&mut r, "root D#", 1, &mut d, &mut steps);
    ui_steps += 2;
    let (mask, root) = crate::roll_extras::scale_mask(&r.rt.state).expect("the roll shades the scale");
    assert_eq!(root, 3);
    r.rt.update(|s, _| s.sel_notes.clear());
    r.tool(TCmd::Run("scale.snap_notes"));
    let st = call(&second, "scale.get_state", json!({"clip": clip}));
    assert_eq!(st["notes_out_of_scale"], 0, "{st}");
    assert!(notes(&second, &clip).iter().all(|n| mask[(n.2 % 12) as usize]));
    step(&mut r, "snap to scale", 1, &mut d, &mut steps);
    ui_steps += 1;
    // Key names: the engine's General MIDI drum map.
    r.tool(TCmd::Run("key_names.preset"));
    let tid: TrackId = track.trim_start_matches("trk-").parse().unwrap();
    assert_eq!(crate::roll_extras::key_name(&r.rt.state, tid, 24).as_deref(), Some("Bass Drum 1"));
    step(&mut r, "key names preset", 1, &mut d, &mut steps);
    ui_steps += 1;
    // The step grid: a note at step 3 (position 24), then it is picked and its velocity raised.
    r.tool(TCmd::Show(Panel::Steps));
    let key = r.rt.state.engine.tools().and_then(|v| v.get(&ToolKey::Steps(cid, 12))).and_then(|v| v["notes"].as_array().map(|a| a[0]["key"].as_i64().unwrap())).unwrap();
    r.click(&format!("step-2-{key}"));
    assert!(notes(&second, &clip).iter().any(|n| n.0 == 24), "a note at step 3: {:?}", notes(&second, &clip));
    step(&mut r, "step add", 1, &mut d, &mut steps);
    ui_steps += 1;
    r.click(&format!("step-2-{key}"));
    r.click("step-velocity-inc");
    assert!(notes(&second, &clip).iter().any(|n| n.0 == 24 && n.3 == 110), "{:?}", notes(&second, &clip));
    step(&mut r, "step velocity +10", 1, &mut d, &mut steps);
    ui_steps += 1;
    // A pitch curve on one note; quantise with strength (the engine journals it even if nothing moves).
    r.select(&[n.pitch]);
    let one = r.rt.state.sel_notes.clone();
    r.select(&[]);
    r.rt.update(|s, _| s.sel_notes = one[..1].to_vec());
    r.tool(TCmd::Run("note.pitch_curve_set"));
    let pc = call(&second, "note.pitch_curve_get", json!({"clip": clip, "note": format!("note-{}", one[0])}));
    assert_eq!(pc["points"].as_array().map(|a| a.len()), Some(2), "{pc}");
    step(&mut r, "pitch curve", 1, &mut d, &mut steps);
    r.rt.update(|s, _| s.sel_notes.clear());
    r.set("groove.quantize", "strength", "0.5");
    r.tool(TCmd::Run("groove.quantize"));
    // The notes are on the grid already: since the engine's groove-noop fix (0.4.0-alpha.8829) a
    // quantise that moves nothing records no step, and the UI keeps none (it was journalled before).
    step(&mut r, "quantise strength 0.5", 0, &mut d, &mut steps);
    ui_steps += 1;
    // One Undo per UI step: back to the start.
    for _ in 0..ui_steps {
        r.undo();
    }
    let back = notes(&second, &clip);
    assert_eq!(back, start_notes, "the undo walk restores the notes and their properties");
    let st = call(&second, "scale.get_state", json!({}));
    assert_eq!(st["scale_set"], false, "the scale context is undone too: {st}");
    assert_eq!(call(&second, "key_names.get", json!({"track": track}))["names"].as_array().map(|a| a.len()), Some(0));
    metrics["steps"] = json!(steps);
    metrics["ui_steps_undone"] = json!(ui_steps);
    metrics["tools_requests"] = json!(r.link().tools.requests);
    std::fs::write(ev.join("metrics.json"), serde_json::to_string_pretty(&metrics).unwrap()).unwrap();
}

#[test]
fn real_engine_chords_tuning_and_the_clip_launcher() {
    let Some((mut r, second, _guard, ev, mut metrics)) = start("real_engine_chords_tuning_and_the_clip_launcher") else { return };
    let (track, clip, cid) = keys_clip(&mut r, &second);
    r.run(Command::OpenPianoRoll(cid));
    r.tool(TCmd::Show(Panel::Harmony));
    // The chord track: a chord at the play head, listed, removed by its button.
    r.set("chord.set", "chord", "minor");
    r.set("chord.set", "root", "A");
    r.tool(TCmd::Run("chord.set"));
    let cs = call(&second, "chord.get_state", json!({}));
    assert_eq!(cs["events"][0]["root"], 9, "{cs}");
    assert!(r.rt.find("chord-remove-0").is_some());
    r.click("chord-remove-0");
    assert_eq!(call(&second, "chord.get_state", json!({}))["chords"], 0);
    // A progression generated into the open clip.
    let before = notes(&second, &clip).len();
    r.tool(TCmd::Run("chord.progression_generate"));
    let after = notes(&second, &clip).len();
    assert!(after > 0 && after != before, "progression written: {before} -> {after}");
    let ui = r.rt.state.project.clone();
    assert!(r.link().reconcile(&ui).is_empty());
    // Tuning: one key retuned, the table active; the tuner's source (session state, no step).
    r.set("mts.set_note", "frequency", "432");
    r.tool(TCmd::Run("mts.set_note"));
    let m = call(&second, "mts.get_state", json!({}));
    assert_eq!((m["active"].as_bool(), m["frequencies"][69].as_f64()), (Some(true), Some(432.0)));
    assert!(r.name_of("harmony-mts").contains("ACTIVE"));
    r.tool(TCmd::Run("mts.reset"));
    assert_eq!(call(&second, "mts.get_state", json!({}))["active"], false);
    // A Scala scale file typed into the form: 12 equal steps of 100.5 cents (A4 stays 440 Hz).
    let scl = ev.join("stretched.scl");
    std::fs::write(&scl, "! stretched.scl\nStretched 12\n12\n!\n100.5\n201.0\n301.5\n402.0\n502.5\n603.0\n703.5\n804.0\n904.5\n1005.0\n1105.5\n1206.0\n").unwrap();
    r.set("mts.load_scale", "path", &scl.display().to_string());
    r.tool(TCmd::Run("mts.load_scale"));
    let m = call(&second, "mts.get_state", json!({}));
    assert_eq!(m["active"], true, "the Scala file activated the table: {}", r.rt.state.status);
    let (a4, a5) = (m["frequencies"][69].as_f64().unwrap(), m["frequencies"][81].as_f64().unwrap());
    metrics["scala"] = json!({"a4": a4, "a5": a5, "ratio": a5 / a4});
    assert!((a5 / a4 - 2f64.powf(1206.0 / 1200.0)).abs() < 1e-3, "an octave of the file is 1206 cents: {a4} {a5}");
    r.tool(TCmd::Run("mts.reset"));
    let d = depth(&second);
    r.tool(TCmd::Run("tuner.set"));
    assert_eq!(call(&second, "tuner.get_state", json!({}))["source"], "master");
    assert_eq!(depth(&second), d, "the tuner is not journalled");
    r.until("the tuner reading shows the master source", |r| r.name_of("harmony-tuner").contains("master"));
    metrics["tuner_line"] = json!(r.name_of("harmony-tuner"));
    // The launcher: the Keys column is the track's index among the song tracks.
    let col = call(&second, "track.overview", json!({}))["tracks"].as_array().unwrap().iter().find(|t| t["id"] == track.as_str()).unwrap()["index"].as_u64().unwrap() as usize;
    r.tool(TCmd::Show(Panel::Launcher));
    r.set("session.set_grid", "scenes", "2");
    r.set("session.set_grid", "tracks", &(col + 1).to_string());
    r.tool(TCmd::Run("session.set_grid"));
    r.tool(TCmd::Cell(Some((col, 0))));
    r.set("session.set_slot", "name", "Beat");
    r.tool(TCmd::Run("session.set_slot"));
    let sv = call(&second, "session.get_state", json!({}));
    assert!(sv["slots"].as_array().unwrap().iter().any(|s| s["track"] == col && s["name"] == "Beat"), "{sv}");
    assert!(r.name_of(&format!("cell-{col}-0")).contains("Beat"));
    let d = depth(&second);
    r.run(Command::Play);
    r.click(&format!("cell-launch-{col}-0"));
    let frames = r.until("the cell shown playing (the engine's columns)", |r| r.name_of(&format!("cell-{col}-0")).contains("playing"));
    assert_eq!(depth(&second), d, "a launch is not an undo step");
    metrics["launch_to_shown_frames"] = json!(frames);
    r.run(Command::Tools(TCmd::StopAll));
    r.until("the cell shown stopped", |r| !r.name_of(&format!("cell-{col}-0")).contains("playing"));
    r.run(Command::Tools(TCmd::BackToArrangement));
    r.run(Command::Stop);
    // Another client's cell.
    call(&second, "session.set_slot", json!({"track": 0, "scene": 1, "type": "midi", "pattern": 0, "name": "Theirs"}));
    r.until("another client's cell shown", |r| r.name_of("cell-0-1").contains("Theirs"));
    // Undo walks the engine's journal: their cell first (one engine step), then our own cell.
    r.undo();
    r.undo();
    r.until("both cells gone after the undos", |r| !r.name_of("cell-0-1").contains("Theirs") && !r.name_of(&format!("cell-{col}-0")).contains("Beat"));
    let sv = call(&second, "session.get_state", json!({}));
    assert!(sv["slots"].as_array().unwrap().is_empty(), "{sv}");
    assert!(crate::a11y_tests::violations(&r.rt, "real launcher").is_empty(), "{:?}", crate::a11y_tests::violations(&r.rt, "real launcher"));
    // The fixture the snapshots and a Terra session start from (the riff with its progression).
    call(&second, "project.save", json!({"path": ev.join("w4.mmpz").display().to_string()}));
    metrics["fixture"] = json!({"file": ev.join("w4.mmpz").display().to_string(), "clip": clip, "track": track, "keys_column": col});
    std::fs::write(ev.join("metrics.json"), serde_json::to_string_pretty(&metrics).unwrap()).unwrap();
}

/// Every form of the note tools and harmony and tuning panels, run once with its defaults on the
/// real engine: each reaches the engine (no refusal before sending) and its answer is recorded
/// (accepted, with the undo steps it made, or the engine's own refusal). Session cells, file paths
/// and the setlist (which opens projects) are covered by the launcher test or left out.
#[test]
fn real_engine_every_tool_form_reaches_the_engine() {
    let Some((mut r, second, _guard, ev, mut metrics)) = start("real_engine_every_tool_form_reaches_the_engine") else { return };
    let (_track, _clip, cid) = keys_clip(&mut r, &second);
    r.run(Command::OpenPianoRoll(cid));
    r.rt.update(|s, _| s.show_inspector = true);
    r.settle();
    // The play head inside the clip (beat 2), where a slice or a typed position defaults to it.
    r.run(Command::Seek(TPB));
    let skip = ["mts.load_scale", "mts.load_keymap", "session.setlist", "session.setlist_go", "note.split_by_pitch", "groove.apply", "session.capture_to_slot", "session.record_slot"];
    let mut out = Vec::new();
    for tl in crate::tool_table::TOOLS.iter().filter(|t| !skip.contains(&t.cmd) && !matches!(t.target, crate::tool_table::Target::Cell | crate::tool_table::Target::Scene)) {
        let one = r.rt.state.pr_notes().first().map(|n| n.id);
        let sel = if tl.target == crate::tool_table::Target::Note { one.into_iter().collect() } else { Vec::new() };
        r.rt.update(|s, _| s.sel_notes = sel);
        let (d0, calls0) = (depth(&second), r.link().log.lock().unwrap().calls.len());
        r.rt.update(|s, _| s.status.clear());
        r.tool(TCmd::Run(tl.cmd));
        let status = r.rt.state.status.clone();
        let reached = r.link().log.lock().unwrap().calls.get(calls0..).unwrap_or(&[]).iter().any(|c| c.0 == tl.cmd) || r.rt.state.engine.tools().is_some_and(|v| v.last.contains_key(tl.cmd)) || status.contains("The engine refused");
        out.push(json!({"tool": tl.cmd, "status": status, "engine_undo_steps": depth(&second) - d0, "reached_engine": reached}));
        assert!(!status.starts_with("Not sent") && reached, "{}: did not reach the engine: {status}", tl.cmd);
    }
    let refused: Vec<&Value> = out.iter().filter(|o| o["status"].as_str().is_some_and(|s| s.contains("refused"))).collect();
    metrics["forms"] = json!(out);
    metrics["refused_by_engine"] = json!(refused.len());
    std::fs::write(ev.join("metrics.json"), serde_json::to_string_pretty(&metrics).unwrap()).unwrap();
}
