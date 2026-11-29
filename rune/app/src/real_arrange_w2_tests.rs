//! W2 on the real engine (gated on `ZENE_ENGINE_BIN`; prints `DID NOT RUN` without it). One engine
//! in a sandbox (own HOME and TMPDIR, Dummy audio device: NO SOUND). The headless UI drives a
//! supervised engine; a second connection builds the fixture (as another client would) and reads
//! the engine afresh after each group of steps:
//! 1. clip edits through the Clip menu's keys and the panel's typed fields: trim both edges to the
//!    play head, repeat, transpose, time scale, join, fades with a shape, slip, polarity, lock (and
//!    the engine's refusal of a locked clip's move);
//! 2. track commands: a folder, a track put in it and folded away, colour, hide and show, move,
//!    remove and its undo;
//! 3. markers from keys and their jumps, a section from the range, a memory location recalled, a
//!    saved selection applied;
//! 4. range operations: Delete Time, Insert Time, Crop;
//! 5. the time signature, tempo-map events, their removal and the map's switch;
//! 6. an automation lane, points typed, the mode, a point removed;
//! 7. an undo walk; after every group the UI model equals the engine read afresh (`reconcile`) and
//!    each W2 view equals the engine's own list on the second connection.
//! Evidence under `$ZENE_ENGINE_EVIDENCE/real-arrange-w2/`: `steps.json`, `metrics.json` (acks,
//! requests, the engine facts found), the protocol logs and `w2.mmpz`.

use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use rune::{Env, Key, KeyEvent, Mods, Runtime};
use serde_json::{Value, json};
use zene_link::runtime::Sandbox;
use zene_link::transport::default_transport;
use zene_link::{ConnOptions, Connection, EngineSpec, Session, SessionOptions};

use crate::arrange_cmd::ArrCmd;
use crate::arrange_model::{ArrOp, Range};
use crate::command::Command;
use crate::engine::Engine;
use crate::model::*;
use crate::state::*;
use crate::ui;
use crate::zene::ZeneEngine;

const T: Duration = Duration::from_secs(60);

fn call(c: &Connection, cmd: &str, args: Value) -> Value {
    c.call(cmd, args.clone(), T).unwrap_or_else(|e| panic!("{cmd} {args}: {e}"))
}

struct Rig {
    rt: Runtime<App>,
}

struct QuitOnDrop(PathBuf);

impl Drop for QuitOnDrop {
    fn drop(&mut self) {
        if std::thread::panicking() {
            if let Ok(c) = Connection::open(&*default_transport(), &self.0, ConnOptions::default()) {
                let _ = c.call("control.quit", json!({"save": false}), Duration::from_secs(5));
            }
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
    fn arr(&mut self, c: ArrCmd) {
        self.run(Command::Arr(c));
    }
    fn key(&mut self, k: Key, mods: Mods) {
        self.rt.key(KeyEvent { key: k, mods });
        self.settle();
    }
    fn text(&mut self, s: &str) {
        self.key(Key::Text(s.into()), Mods::default());
    }
    fn ctrl(&mut self, c: char, shift: bool) {
        let mac = cfg!(target_os = "macos");
        self.key(Key::Command(c), Mods { cmd: true, ctrl: !mac, logo: mac, shift, ..Mods::default() });
    }
    fn type_into(&mut self, key: &str, text: &str) {
        let k = key.to_string();
        self.rt.update(move |_, tx| tx.focus(k, true));
        self.frame();
        self.ctrl('a', false);
        for ch in text.chars() {
            self.rt.key(KeyEvent { key: Key::Text(ch.to_string()), mods: Mods::default() });
        }
        self.frame();
        self.key(Key::Enter, Mods::default());
    }
    fn lane(&self, name: &str) -> Option<Track> {
        self.rt.state.project.lanes().find(|t| t.name == name).cloned()
    }
    fn view(&self) -> crate::arrange_model::ArrangeView {
        self.rt.state.engine.arrange().cloned().unwrap()
    }
    fn reconcile(&mut self) -> Vec<String> {
        let p = self.rt.state.project.clone();
        self.link().reconcile(&p)
    }
}

fn eid(id: u32) -> String {
    format!("clip-{id}")
}

#[test]
fn real_engine_arrangement_complete_w2() {
    let Some(bin) = std::env::var_os("ZENE_ENGINE_BIN").map(PathBuf::from) else {
        eprintln!("DID NOT RUN real_engine_arrangement_complete_w2: set ZENE_ENGINE_BIN (see rune/README.md)");
        return;
    };
    let base = std::env::var_os("ZENE_ENGINE_EVIDENCE").map(PathBuf::from).unwrap_or_else(|| std::env::temp_dir().join(format!("zene-rune-real-{}", std::process::id())));
    let ev = base.join("real-arrange-w2");
    let _ = std::fs::remove_dir_all(&ev);
    std::fs::create_dir_all(&ev).unwrap();
    eprintln!("real-arrange-w2: evidence in {}", ev.display());
    let sb = Sandbox::create(&ev.join("sandbox")).unwrap();
    let spec = |project: Option<&Path>| EngineSpec { config: Some(sb.config.clone()), env: sb.env.clone(), cwd: Some(sb.root.clone()), project: project.map(Path::to_path_buf), ..EngineSpec::new(&bin) };
    let o = SessionOptions { runtime_dir: Some(PathBuf::from(format!("/tmp/zw2-{}", std::process::id()))), log_dir: Some(ev.join("ui")), ready_timeout: T, spawn_timeout: T, ..Default::default() };
    let mut e = ZeneEngine::start(Session::supervise(spec(None), o));
    let model = e.take_reload().expect("the first model");
    let mut app = App::with(model, Box::new(e));
    app.zoom_fit();
    let mut rt = Runtime::new(app, ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
    rt.on_key = Some(crate::on_key);
    rt.poll = Some(crate::poll);
    let mut r = Rig { rt };
    r.settle();
    let sock = r.link().session.socket_path();
    let _guard = QuitOnDrop(sock.clone());
    let c2 = Connection::open(&*default_transport(), &sock, ConnOptions::default()).unwrap();
    let mut steps: Vec<Value> = Vec::new();
    let mut facts = json!({});
    let mut check = |r: &mut Rig, what: &str| {
        let d = r.reconcile();
        eprintln!("real-arrange-w2: {what}: {} difference(s)", d.len());
        steps.push(json!({"step": what, "differences": d, "status": r.rt.state.status}));
        assert!(d.is_empty(), "{what}: {d:#?}");
    };

    // The fixture, made by another client: an audio track with a factory sample, an instrument track
    // with two one-bar MIDI clips and a note each, bars 1-2.
    let sample = call(&c2, "browser.query", json!({"text": "bass01", "limit": 5}))["items"].as_array().and_then(|a| a.iter().find_map(|i| i["path"].as_str().map(String::from))).expect("a factory sample named bass01");
    let imp = call(&c2, "clip.import_file", json!({"path": sample, "position": 0}));
    let atrack = imp["track"].as_str().unwrap().to_string();
    call(&c2, "clip.resize", json!({"clip": imp["clip"], "length": 96}));
    let keys = call(&c2, "track.add", json!({"type": "instrument", "name": "Keys", "instrument": "tripleoscillator"}))["id"].as_str().unwrap().to_string();
    let m1 = call(&c2, "clip.add", json!({"track": keys, "position": 0, "length": 192, "name": "m1"}))["clip"].as_str().unwrap().to_string();
    let m2 = call(&c2, "clip.add", json!({"track": keys, "position": 192, "length": 192, "name": "m2"}))["clip"].as_str().unwrap().to_string();
    for m in [&m1, &m2] {
        call(&c2, "note.add", json!({"clip": m, "key": 60, "position": 0, "length": 24, "velocity": 100}));
    }
    r.settle();
    check(&mut r, "fixture from another client");
    let ui = |id: &str| crate::zene_view::ui_id(id);

    // 1. Clip edits.
    r.run(Command::SelectClip(ui(&m1), false));
    r.run(Command::Seek(TPB));
    r.text("h");
    r.run(Command::Seek(3 * TPB));
    r.text("j");
    let st = call(&c2, "clip.get_state", json!({"clip": m1}));
    assert_eq!((st["position"].as_i64(), st["length"].as_i64()), (Some(48), Some(96)), "trimmed both edges: {st}");
    r.arr(ArrCmd::Transpose(2));
    assert_eq!(call(&c2, "clip.get_state", json!({"clip": m1}))["transpose"], 2);
    r.ctrl('r', false);
    check(&mut r, "trim, transpose, repeat");
    r.run(Command::SelectClip(ui(&m1), false));
    r.arr(ArrCmd::TimeScale(2.0));
    assert_eq!(call(&c2, "clip.get_state", json!({"clip": m1}))["length"], 192);
    check(&mut r, "time scale");
    // Join m1 and m2 (overlapping now: the engine decides).
    r.run(Command::SelectClip(ui(&m1), false));
    r.run(Command::SelectClip(ui(&m2), true));
    r.ctrl('j', false);
    facts["join"] = json!(r.rt.state.status);
    check(&mut r, "join");
    // Fades with a shape on the audio clip, typed in the panel; slip; polarity; lock.
    let aclip = ui(imp["clip"].as_str().unwrap());
    r.run(Command::SelectClip(aclip, false));
    r.arr(ArrCmd::ShowPanel);
    r.arr(ArrCmd::FadeShape(Some("s_curve".into())));
    r.type_into("arr-fade-in", "0.25");
    let st = call(&c2, "clip.get_state", json!({"clip": imp["clip"]}));
    assert_eq!((st["fade_in"].as_i64(), st["fade_in_shape"].as_str()), (Some(12), Some("s_curve")), "{st}");
    assert_eq!(r.view().clips.get(&eid(aclip)).map(|f| f.fade_in), Some(TPB / 4));
    r.type_into("arr-fade-out", "9");
    facts["fade_refusal"] = json!(r.rt.state.status);
    assert!(r.rt.state.status.contains("refused"), "the engine's refusal is said: {}", r.rt.state.status);
    r.type_into("arr-slip", "0.5");
    assert_eq!(call(&c2, "clip.get_state", json!({"clip": imp["clip"]}))["offset"], 24);
    r.arr(ArrCmd::Polarity);
    assert_eq!(call(&c2, "clip.get_state", json!({"clip": imp["clip"]}))["inverted"], true);
    r.ctrl('l', false);
    r.run(Command::NudgeSelection(1));
    facts["locked_move"] = json!(r.rt.state.status);
    assert!(r.rt.state.status.contains("locked"), "{}", r.rt.state.status);
    r.ctrl('l', false);
    check(&mut r, "fades, slip, polarity, lock");
    // Formants, record into clip (armed then disarmed), a range fade over the audio clip.
    r.arr(ArrCmd::Formants(true));
    facts["formants"] = json!(r.rt.state.status);
    r.arr(ArrCmd::RecordInto(true));
    facts["record_into"] = json!(r.rt.state.status);
    r.arr(ArrCmd::RecordInto(false));
    r.rt.update(|s, _| s.arr.range = Some(Range { start: 0, end: TPB, tracks: Vec::new() }));
    r.arr(ArrCmd::RangeOp("fade"));
    facts["range_fade"] = json!({"status": r.rt.state.status, "clip": call(&c2, "clip.get_state", json!({"clip": imp["clip"]}))});
    // Link the MIDI clip and its repeat, then unlink.
    let midi: Vec<ClipId> = r.rt.state.project.clips.iter().filter(|c| c.is_midi()).map(|c| c.id).collect();
    r.run(Command::Deselect);
    for c in &midi {
        r.run(Command::SelectClip(*c, true));
    }
    r.arr(ArrCmd::Link);
    let groups = call(&c2, "clip.link_get_state", json!({}));
    facts["link"] = json!({"status": r.rt.state.status, "groups": groups});
    assert!(groups["count"].as_i64().unwrap_or(0) >= 1, "a link group: {groups}");
    r.run(Command::SelectClip(midi[0], false));
    r.arr(ArrCmd::Unlink);
    check(&mut r, "formants, record into clip, range fade, link");

    // 2. Tracks.
    r.arr(ArrCmd::AddTrack("folder"));
    let folder = r.lane("Folder").expect("a folder lane").id;
    r.run(Command::SelectTrack(folder));
    for _ in 0..8 {
        let names: Vec<String> = r.rt.state.project.lanes().map(|t| t.name.clone()).collect();
        if names.iter().position(|n| n == "Folder") < names.iter().position(|n| n == "Keys") {
            break;
        }
        r.arr(ArrCmd::MoveTrack(-1));
    }
    r.run(Command::SelectTrack(ui(&keys)));
    r.arr(ArrCmd::IntoFolder);
    r.run(Command::SelectTrack(folder));
    r.arr(ArrCmd::Collapse);
    assert!(r.lane("Keys").is_none(), "Keys folded away");
    assert_eq!(call(&c2, "track.get_state", json!({"track": format!("trk-{folder}")}))["collapsed"], true);
    r.arr(ArrCmd::Collapse);
    assert!(r.lane("Keys").is_some());
    r.run(Command::SelectTrack(ui(&keys)));
    r.arr(ArrCmd::NextColor);
    let ov = call(&c2, "track.overview", json!({}));
    let kc = ov["tracks"].as_array().unwrap().iter().find(|t| t["id"] == keys).unwrap()["color"].clone();
    assert!(kc.as_str().is_some_and(|c| c.starts_with('#')), "{kc}");
    r.arr(ArrCmd::HideTrack);
    assert!(r.lane("Keys").is_none());
    r.arr(ArrCmd::ShowAll);
    assert!(r.lane("Keys").is_some());
    r.run(Command::SelectTrack(ui(&atrack)));
    r.arr(ArrCmd::RemoveTrack);
    assert!(r.rt.state.project.lanes().all(|t| t.id != ui(&atrack)));
    r.ctrl('z', false);
    facts["undo_remove_track"] = json!(r.rt.state.status);
    check(&mut r, "tracks: folder, colour, hide, remove and undo");

    // 3. Markers, sections, locations, selections.
    r.type_into("arr-name", "Verse");
    r.run(Command::Seek(BAR));
    let d0 = call(&c2, "control.undo_depth", json!({}));
    r.text("u");
    r.type_into("arr-name", "Chorus");
    r.run(Command::Seek(3 * BAR));
    r.text("u");
    let ml = call(&c2, "marker.list", json!({}));
    assert_eq!(ml["markers"].as_array().map(|a| a.len()), Some(2), "{ml}");
    assert_eq!(r.view().markers.iter().map(|m| m.tick).collect::<Vec<_>>(), [BAR, 3 * BAR]);
    let before_jump = call(&c2, "control.undo_depth", json!({}));
    r.text(";");
    let pos = call(&c2, "transport.get_state", json!({}))["position_ticks"].as_i64();
    let after_jump = call(&c2, "control.undo_depth", json!({}));
    facts["marker_jump"] = json!({"position_after_previous": pos, "undo_depth_before": before_jump["depth"], "undo_depth_after": after_jump["depth"], "depth_at_start": d0["depth"]});
    assert_eq!(pos, Some(192), "the previous marker is bar 2");
    r.arr(ArrCmd::RangeFromLoop);
    r.type_into("arr-name", "Intro");
    r.arr(ArrCmd::SectionFromRange);
    assert_eq!(call(&c2, "section.list", json!({}))["sections"].as_array().map(|a| a.len()), Some(1));
    r.run(Command::Seek(2 * BAR));
    r.arr(ArrCmd::SaveLocation);
    r.run(Command::Seek(0));
    r.arr(ArrCmd::Op(ArrOp::LocationRecall { name: "Intro".into() }));
    let pos = call(&c2, "transport.get_state", json!({}))["position_ticks"].as_i64();
    facts["location_recall_position"] = json!(pos);
    assert_eq!(pos, Some(384));
    let clips: Vec<ClipId> = r.rt.state.project.clips.iter().map(|c| c.id).take(2).collect();
    r.run(Command::Deselect);
    for c in &clips {
        r.run(Command::SelectClip(*c, true));
    }
    r.arr(ArrCmd::SaveSelection);
    r.run(Command::Deselect);
    r.arr(ArrCmd::Op(ArrOp::SelectionApply { name: "Intro".into() }));
    r.settle();
    assert_eq!(r.rt.state.sel.clips().len(), clips.len(), "{}", r.rt.state.status);
    check(&mut r, "markers, section, location, selection");

    // 4. Range operations over the instrument track, bar 2.
    r.rt.update(|s, _| s.arr.range = Some(Range { start: BAR, end: 2 * BAR, tracks: vec![ui(&keys)] }));
    r.ctrl('i', true);
    check(&mut r, "insert time");
    r.ctrl('x', true);
    check(&mut r, "delete time");
    r.ctrl('c', true);
    check(&mut r, "crop");

    // 5. Time signature and tempo map.
    r.type_into("arr-sig", "3/4");
    assert_eq!(call(&c2, "project.settings", json!({}))["numerator"], 3);
    r.run(Command::Seek(2 * BAR));
    r.type_into("arr-tempo-add", "150");
    let tm = call(&c2, "transport.tempo_map_get", json!({}));
    assert_eq!(r.view().tempo.events.len(), tm["events"].as_array().unwrap().len(), "{tm}");
    assert!(tm["events"].as_array().unwrap().iter().any(|e| e["bpm"] == 150));
    r.arr(ArrCmd::Op(ArrOp::TempoActive { on: false }));
    assert_eq!(call(&c2, "transport.tempo_map_get", json!({}))["active"], false);
    facts["tempo_map"] = call(&c2, "transport.tempo_map_get", json!({}));

    // 6. Automation of Keys' first instrument parameter.
    r.run(Command::SelectTrack(ui(&keys)));
    r.settle();
    let param = r.view().automation.as_ref().and_then(|a| a.1.first().map(|p| p.id.clone())).expect("Keys' parameters");
    r.arr(ArrCmd::Param(Some(param.clone())));
    r.arr(ArrCmd::Op(ArrOp::LaneAdd { track: ui(&keys), param: param.clone() }));
    r.type_into("arr-point", "2.1 100");
    let av = call(&c2, "automation.get_state", json!({"track": keys, "automated_only": true}));
    let pts = av["tracks"][0]["parameters"][0]["automation"]["points"].as_array().map(|a| a.len()).unwrap_or(0);
    assert!(pts >= 2, "{av}");
    let mine = r.view().automation.unwrap().1.into_iter().find(|p| p.id == param).unwrap();
    assert_eq!(mine.points.len(), pts);
    r.arr(ArrCmd::Op(ArrOp::AutoMode { track: ui(&keys), param: param.clone(), mode: "touch".into() }));
    let mode = call(&c2, "automation.get_state", json!({"track": keys}))["tracks"][0]["parameters"].as_array().unwrap().iter().find(|p| p["id"] == param.as_str()).unwrap()["mode"].clone();
    assert_eq!(mode, "touch");
    r.arr(ArrCmd::Op(ArrOp::PointRemove { track: ui(&keys), param: param.clone(), tick: BAR }));
    check(&mut r, "automation");

    // 7. An undo walk of five steps.
    let mut undo_log = Vec::new();
    for i in 0..5 {
        r.ctrl('z', false);
        undo_log.push(json!({"undo": i, "status": r.rt.state.status}));
        eprintln!("real-arrange-w2: undo {i}: {}", r.rt.state.status);
    }
    check(&mut r, "undo walk");
    // Each Undo names what the engine unwound (a mode change is one journal step since the engine's
    // mode-set-undo fix, measured on 0.4.0-alpha.8829; it was none on 0.4.0-alpha.8823).
    for (i, want) in ["automation.remove_point", "automation.mode_set", "automation.add_point", "automation.lane_add", "transport.tempo_map_set_active"].iter().enumerate() {
        assert!(undo_log[i]["status"].as_str().is_some_and(|x| x.contains(want)), "undo {i}: {}", undo_log[i]);
    }
    steps.push(json!({"undo_walk": undo_log}));
    let file = ev.join("w2.mmpz");
    call(&c2, "project.save", json!({"path": file.display().to_string()}));
    let mut metrics = json!({"facts": facts});
    if let Ok(l) = r.link().log.lock() {
        let acks: Vec<f32> = l.calls.iter().map(|c| c.1).collect();
        metrics["edit_acks_ms_max"] = json!(acks.iter().cloned().fold(0.0f32, f32::max));
        metrics["edits_answered"] = json!(acks.len());
    }
    metrics["arrange_reads"] = json!(r.link().arrange.requests);
    std::fs::write(ev.join("steps.json"), serde_json::to_string_pretty(&steps).unwrap()).unwrap();
    std::fs::write(ev.join("metrics.json"), serde_json::to_string_pretty(&metrics).unwrap()).unwrap();
    eprintln!("real-arrange-w2: {}", serde_json::to_string_pretty(&metrics).unwrap());
    c2.close();
    r.rt.update(|s, _| s.run(Command::Quit));
    if r.rt.state.exit_prompt.is_some() {
        r.rt.update(|s, _| s.run(Command::ExitDiscard));
    }
}
