//! Q050-512 on the real engine (gated on `ZENE_ENGINE_BIN`; prints `DID NOT RUN` without it). One
//! engine at a time, each in a sandbox (own HOME, Dummy audio device): NO SOUND is played.
//!
//! `real_engine_project_save_reopen_and_history`: New through the UI, compose (tracks and a clip
//! from a second connection, then notes, a clip move, mute, volume, pan, an own channel, an effect
//! and its parameter, the loop, the tempo, renames through the UI), the one dirty rule after every
//! edit kind (and not after a seek), Save As (the first save: Undo stops there), more edits, Save,
//! an undo/redo walk whose names match the engine's own `undone_command`, close, reopen in a FRESH
//! engine: the UI's model equals the engine entity by entity and equals the model before closing.
//! A renamed sample clip's name after save and reopen is reported (an engine fix may or may not be
//! in the binary).
//!
//! `real_engine_shipped_projects_errors_crash_and_recovery`: the engine's shipped projects opened
//! through the UI (0 differences each); content the UI cannot edit preserved by a save from Rune
//! (`project.diff` against the engine's own save of the same file); errors against real files; a
//! killed engine restarted with the last saved file, what was lost said, and the recovery copy
//! offered and opened; save and open times, frame cost during a save, the longest telemetry gap.
//!
//! Evidence: `$ZENE_ENGINE_EVIDENCE/real-files/` (`metrics.json`, project files, protocol logs).

use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use rune::{Env, Runtime};
use serde_json::{Value, json};
use zene_link::runtime::Sandbox;
use zene_link::store::model::EProject;
use zene_link::transport::default_transport;
use zene_link::{ConnOptions, Connection, EngineSpec, Session, SessionOptions};

use crate::command::Command;
use crate::engine::Engine;
use crate::model::*;
use crate::project_file::DialogKind;
use crate::state::*;
use crate::ui;
use crate::zene::ZeneEngine;

const T: Duration = Duration::from_secs(60);
const FRAME: Duration = Duration::from_millis(16);

fn call(c: &Connection, cmd: &str, args: Value) -> Value {
    c.call(cmd, args.clone(), T).unwrap_or_else(|e| panic!("{cmd} {args}: {e}"))
}

struct World {
    bin: PathBuf,
    sb: Sandbox,
    ev: PathBuf,
}

impl World {
    fn spec(&self, project: Option<&Path>) -> EngineSpec {
        EngineSpec { config: Some(self.sb.config.clone()), env: self.sb.env.clone(), cwd: Some(self.sb.root.clone()), project: project.map(Path::to_path_buf), ..EngineSpec::new(&self.bin) }
    }
    fn opts(&self, sub: &str) -> SessionOptions {
        SessionOptions { runtime_dir: Some(PathBuf::from(format!("/tmp/zrf-{}-{sub}", std::process::id()))), log_dir: Some(self.ev.join(sub)), ready_timeout: T, spawn_timeout: T, state_poll: Duration::from_millis(200), ..Default::default() }
    }
    fn rig(&self, project: Option<&Path>, sub: &str, recovery: Option<PathBuf>) -> Rig {
        let mut e = ZeneEngine::start(Session::supervise(self.spec(project), self.opts(sub)));
        e.files.recovery.configure(recovery);
        e.files.recovery.interval = Duration::from_millis(400);
        let model = e.take_reload().expect("the first model");
        let mut app = App::with(model, Box::new(e));
        app.zoom_fit();
        let mut rt = Runtime::new(app, ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
        rt.on_key = Some(crate::on_key);
        rt.poll = Some(crate::poll);
        let sock = rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap().session.socket_path();
        let second = Connection::open(&*default_transport(), &sock, ConnOptions::default()).unwrap();
        let mut r = Rig { rt, second };
        r.settle();
        r
    }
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
    fn until(&mut self, what: &str, f: impl Fn(&mut Rig) -> bool) {
        let t0 = Instant::now();
        while !f(self) {
            if t0.elapsed() > T {
                let j = self.link().journal.describe();
                panic!("timed out waiting for {what}; status {:?}; {j}", self.rt.state.status);
            }
            self.frame();
        }
    }
    fn id(&self, name: &str) -> TrackId {
        self.rt.state.project.tracks.iter().find(|t| t.name == name).unwrap_or_else(|| panic!("no track {name}")).id
    }
    fn dirty(&self) -> bool {
        self.rt.state.engine.file_info().is_some_and(|i| i.modified)
    }
    fn file(&self) -> Option<PathBuf> {
        self.rt.state.engine.file_info().and_then(|i| i.file)
    }
    fn history(&self) -> crate::project_file::HistoryInfo {
        self.rt.state.engine.history().unwrap()
    }
    /// The UI's model against the engine read afresh on the second connection.
    fn diffs(&mut self) -> Vec<String> {
        self.settle();
        let truth = EProject::read_blocking(&self.second, T).expect("read the engine");
        let ui = self.rt.state.project.clone();
        let mut out = crate::zene::compare(&ui, &crate::zene_view::project(&truth, ui.next_id).0);
        let mv = self.rt.state.engine.mixer_view().cloned().unwrap_or_default();
        for (target, devices) in &truth.chains {
            let shown: Vec<String> = mv.strips.values().flat_map(|s| s.chains.iter()).filter(|c| &c.target == target).flat_map(|c| c.devices.iter()).map(|d| format!("{}:{}", d.name, d.enabled)).collect();
            if shown.is_empty() && !mv.strips.values().any(|s| s.chains.iter().any(|c| &c.target == target)) {
                continue;
            }
            let eng: Vec<String> = devices.iter().map(|d| format!("{}:{}", d.name, d.enabled)).collect();
            if shown != eng {
                out.push(format!("chain {target}: ui {shown:?} engine {eng:?}"));
            }
        }
        out
    }
    fn check(&mut self, step: &str) {
        let d = self.diffs();
        assert!(d.is_empty(), "after {step}: {d:?}");
    }
    /// The model as a list of facts that do not depend on ids (to compare across engines).
    fn facts(&mut self) -> Vec<String> {
        self.settle();
        let p = self.rt.state.project.clone();
        let mv = self.rt.state.engine.mixer_view().cloned().unwrap_or_default();
        let mut f = vec![format!("tempo {}", p.tempo), format!("loop {:?}", p.loop_region.map(|l| (l.enabled, l.start, l.end)))];
        for t in &p.tracks {
            let fx: Vec<String> = mv.strip(t.id).map(|s| s.chains.iter().flat_map(|c| c.devices.iter()).map(|d| format!("{}:{}:{:?}", d.name, d.enabled, d.params.iter().map(|x| (x.name.clone(), (x.value * 100.0).round())).collect::<Vec<_>>())).collect()).unwrap_or_default();
            f.push(format!("track {} {:?} mute {} solo {} strip {} vol {:.2} pan {:.2} fx {fx:?}", t.name, t.kind, t.mute, t.solo, t.strip, t.volume_db, t.pan));
        }
        for c in &p.clips {
            let tn = p.track(c.track).map_or("?", |t| t.name.as_str());
            let mut notes: Vec<(i64, i64, u8, u8)> = c.notes().iter().map(|n| (n.start, n.len, n.pitch, n.vel)).collect();
            notes.sort();
            f.push(format!("clip {tn} @{} len {} name {:?} notes {notes:?}", c.start, c.len, c.name));
        }
        f
    }
    fn save_as(&mut self, p: &Path) {
        self.run(Command::SaveAsPath(p.display().to_string()));
        if matches!(self.rt.state.file_dialog.as_ref().map(|d| &d.kind), Some(DialogKind::Overwrite { .. })) {
            self.run(Command::DialogOk);
        }
        self.settle();
        let p = p.to_path_buf();
        self.until("saved", |r| r.file().as_ref() == Some(&p) && !r.dirty());
    }
}

fn base() -> Option<(PathBuf, PathBuf)> {
    let bin = std::env::var_os("ZENE_ENGINE_BIN").map(PathBuf::from)?;
    let base = std::env::var_os("ZENE_ENGINE_EVIDENCE").map(PathBuf::from).unwrap_or_else(|| std::env::temp_dir().join(format!("zene-rune-real-{}", std::process::id())));
    Some((bin, base))
}

fn world(bin: PathBuf, base: &Path, name: &str) -> World {
    let ev = base.join(name);
    let _ = std::fs::remove_dir_all(&ev);
    std::fs::create_dir_all(&ev).unwrap();
    eprintln!("{name}: evidence in {}", ev.display());
    let sb = Sandbox::create(&ev.join("sandbox")).unwrap();
    World { bin, sb, ev }
}

fn pct(v: &mut [f64], p: f64) -> f64 {
    if v.is_empty() {
        return 0.0;
    }
    v.sort_by(|a, b| a.partial_cmp(b).unwrap());
    v[((v.len() - 1) as f64 * p).round() as usize]
}

#[test]
fn real_engine_project_save_reopen_and_history() {
    let Some((bin, base)) = base() else {
        eprintln!("DID NOT RUN real_engine_project_save_reopen_and_history: set ZENE_ENGINE_BIN (see rune/README.md)");
        return;
    };
    let w = world(bin, &base, "real-files");
    let mut m = json!({"audio_device": "Dummy (no sound output): nothing was played"});
    let mut r = w.rig(None, "ui", None);
    m["engine_version"] = call(&r.second, "control.ping", json!({}))["version"].clone();

    // New, through the UI: no file, nothing unsaved, an empty journal.
    r.run(Command::NewProject);
    r.settle();
    r.until("a new project", |r| r.file().is_none() && !r.dirty());
    assert!(!r.history().can_undo, "{:?}", r.history());

    // Compose. Tracks and a clip from a second connection (another client's edits)...
    for (name, key) in [("Lead", 60), ("Bass", 36)] {
        let t = call(&r.second, "track.add", json!({"type": "instrument", "name": name, "instrument": "tripleoscillator"}));
        let c = call(&r.second, "clip.add", json!({"track": t["id"], "position": 0, "length": 192, "name": format!("{name} riff")}));
        call(&r.second, "note.add", json!({"clip": c["id"].as_str().or(c["clip"].as_str()), "key": key, "position": 0, "length": 24, "velocity": 100}));
    }
    r.until("their tracks", |r| r.rt.state.project.tracks.iter().any(|t| t.name == "Bass"));
    r.until("another connection's edits make it dirty", |r| r.dirty());
    assert_eq!(r.history().undo_label.as_deref(), Some("Add Notes (another connection)"), "{:?}", r.history());
    r.check("composed by another connection");
    // ... then every edit kind through the UI, each checked against the dirty rule after a save.
    let first = w.ev.join("first.mmpz");
    r.save_as(&first);
    m["first_save"] = json!({"undo_blocked": r.history().undo_blocked, "status": r.rt.state.status});
    assert!(r.history().undo_blocked.is_some(), "the first save: Undo stops there");
    let lead = r.id("Lead");
    let clip = r.rt.state.project.clips.iter().find(|c| c.track == lead).unwrap().id;
    r.until("the effect catalogue", |r| r.rt.state.engine.mixer_view().is_some_and(|m| !m.catalog.is_empty()));
    let amp = r.rt.state.engine.mixer_view().unwrap().catalog.iter().find(|e| e.name == "Amplifier").expect("the built-in Amplifier").device.clone();
    let mut dirty_rule = Vec::new();
    let kinds: Vec<(&str, Command)> = vec![
        ("notes", Command::AddNote { clip, start: TPB, len: TPB / 2, pitch: 64, vel: 90 }),
        ("clip move", Command::MoveClip { id: clip, start: BAR, track: lead }),
        ("tempo", Command::SetTempo(128.0)),
        ("mute", Command::SetMute(lead, true)),
        ("own channel", Command::OwnChannel(lead)),
        ("loop", Command::SetLoop { start: 0, end: 2 * BAR }),
    ];
    for (what, c) in kinds {
        r.run(c);
        r.settle();
        r.until(&format!("{what}: dirty"), |r| r.dirty());
        r.check(what);
        r.run(Command::SaveProject);
        r.settle();
        r.until(&format!("{what}: clean after Save"), |r| !r.dirty());
        dirty_rule.push(what);
    }
    let lead = r.id("Lead");
    for (what, c) in [("volume", Command::SetVolume(lead, -7.5)), ("pan", Command::SetPan(lead, -0.25))] {
        r.run(c);
        r.settle();
        r.until(&format!("{what}: dirty"), |r| r.dirty());
        r.run(Command::SaveProject);
        r.settle();
        r.until(&format!("{what}: clean"), |r| !r.dirty());
        dirty_rule.push(what);
    }
    let ch = r.rt.state.engine.mixer_view().unwrap().strip(lead).and_then(|s| s.channel.clone()).expect("Lead's channel");
    r.run(Command::InsertEffect { target: ch.clone(), device: amp });
    r.until("the amplifier", |r| r.rt.state.engine.mixer_view().unwrap().strip(r.id("Lead")).is_some_and(|s| s.chains.iter().any(|c| c.devices.iter().any(|d| d.name == "Amplifier" && !d.params.is_empty()))));
    r.until("effect: dirty", |r| r.dirty());
    let fx = r.rt.state.engine.mixer_view().unwrap().strip(lead).unwrap().chains.iter().flat_map(|c| c.devices.iter()).find(|d| d.name == "Amplifier").unwrap().clone();
    let vol = fx.params.iter().find(|p| p.name == "Volume").unwrap().index;
    r.run(Command::SaveProject);
    r.settle();
    r.until("effect: clean", |r| !r.dirty());
    r.run(Command::SetParam { target: ch.clone(), plugin: fx.id.clone(), index: vol, value: 60.0 });
    r.settle();
    r.until("effect parameter: dirty", |r| r.dirty());
    dirty_rule.extend(["effect", "effect parameter"]);
    r.run(Command::SaveProject);
    r.settle();
    r.until("clean", |r| !r.dirty());
    r.run(Command::Seek(3 * BAR));
    r.settle();
    for _ in 0..20 {
        r.frame();
    }
    let seek_dirty = r.dirty();
    assert!(!seek_dirty, "a seek is journalled but changes nothing a save keeps");
    m["dirty_rule"] = json!({"edit_kinds_dirty_then_clean_after_save": dirty_rule, "seek_made_dirty": seek_dirty, "rule": "engine modified OR a project_changed event since the last save/open/new, except transport.seek"});
    r.check("all edit kinds saved");

    // Save As a second file, more edits, Save.
    let song = w.ev.join("song.mmpz");
    let t0 = Instant::now();
    r.save_as(&song);
    m["save_as_ms_ui_observed"] = json!(t0.elapsed().as_secs_f64() * 1000.0);
    let bass = r.id("Bass");
    r.run(Command::SelectTrack(bass));
    r.run(Command::Rename("Sub".into()));
    r.settle();
    r.run(Command::SetVolume(r.id("Lead"), -3.0));
    r.settle();
    let bclip = r.rt.state.project.clips.iter().find(|c| c.track == bass).unwrap().id;
    r.run(Command::AddNote { clip: bclip, start: TPB, len: TPB, pitch: 43, vel: 110 });
    r.settle();
    let sub_engine = r.link().engine_track(bass).unwrap().to_string();
    call(&r.second, "track.rename", json!({"track": sub_engine, "name": "Sub (theirs)"}));
    r.until("their rename shown", |r| r.rt.state.project.tracks.iter().any(|t| t.name == "Sub (theirs)"));
    r.check("edits after Save As");

    // The undo/redo walk: each name, and the engine's own `undone_command` for it.
    let expect = [("Rename Track (another connection)", "track.rename"), ("Add note", "note.add"), ("Change volume", "mixer.set_volume"), ("Rename track", "track.rename")];
    let mut walk = Vec::new();
    for (label, cmd) in expect {
        r.until(&format!("Undo named {label}"), |r| r.history().undo_label.is_some());
        let shown = r.history().undo_label.clone().unwrap_or_default();
        r.run(Command::Undo);
        r.settle();
        let status = r.rt.state.status.clone();
        walk.push(json!({"undo_label": shown, "status": status, "expected_label": label, "expected_engine_command": cmd}));
        assert!(shown.starts_with(label.split(' ').next().unwrap()), "Undo named {shown:?}, expected {label:?}");
        assert!(status.contains(cmd), "the engine undid {status:?}, expected {cmd}");
        r.check(&format!("undo {label}"));
    }
    r.until("the save blocks Undo", |r| r.history().undo_blocked.is_some());
    let undos = r.link().history.journal_requests;
    r.run(Command::Undo);
    r.settle();
    assert_eq!(r.link().history.journal_requests, undos, "nothing is sent across a save");
    for _ in 0..4 {
        let shown = r.history().redo_label.clone().unwrap_or_default();
        r.run(Command::Redo);
        r.settle();
        walk.push(json!({"redo_label": shown, "status": r.rt.state.status}));
    }
    r.check("after the redo walk");
    m["undo_redo_walk"] = json!(walk);
    let tx: Vec<Value> = call(&r.second, "control.transactions", json!({}))["transactions"].as_array().cloned().unwrap_or_default().iter().rev().take(12).map(|t| json!([t["step"], t["command"]])).collect();
    m["engine_transactions_newest_first"] = json!(tx);
    r.run(Command::SaveProject);
    r.settle();
    r.until("clean before closing", |r| !r.dirty());
    let before_close = r.facts();
    m["save_ms"] = json!(r.link().files.save_ms);
    m["open_ms"] = json!(r.link().files.open_ms);

    // Sample clip name: import a file on a sample track, rename the clip through the UI, save, reopen.
    let ogg = w.ev.join("dong.ogg");
    std::fs::copy(w.bin.parent().unwrap().parent().unwrap().join("data/samples/misc/dong01.ogg"), &ogg).unwrap();
    let imp = call(&r.second, "clip.import_file", json!({"path": ogg, "position": 768, "loop_mode": "keep_unstretched"}));
    let audio_eid = imp["clip"].as_str().unwrap().to_string();
    r.until("the audio clip", |r| r.rt.state.project.clips.iter().any(|c| !c.is_midi()));
    r.until("the track the import made", |r| r.rt.state.project.tracks.iter().any(|t| t.kind == TrackKind::Audio));
    r.check("another connection's import");
    let audio = crate::zene_view::ui_id(&audio_eid);
    r.run(Command::SelectClip(audio, false));
    r.run(Command::Rename("Bell".into()));
    r.settle();
    r.run(Command::SaveProject);
    r.settle();
    r.until("clean", |r| !r.dirty());
    let before_close_audio = r.facts();

    // Close: nothing unsaved, so the engine is stopped without a question.
    r.run(Command::Quit);
    assert!(r.rt.state.quit_requested && r.rt.state.exit_prompt.is_none(), "{:?}", r.rt.state.exit_prompt);
    drop(r);

    // Reopen in a FRESH engine.
    let mut r2 = w.rig(Some(&song), "reopen", None);
    r2.until("the effect catalogue", |r| r.rt.state.engine.mixer_view().is_some_and(|m| !m.catalog.is_empty()));
    r2.until("the effect's parameters", |r| r.rt.state.engine.mixer_view().unwrap().strips.values().any(|s| s.chains.iter().any(|c| c.devices.iter().any(|d| !d.params.is_empty()))));
    let d = r2.diffs();
    let after = r2.facts();
    let missing: Vec<&String> = before_close_audio.iter().filter(|f| !after.contains(f)).collect();
    let extra: Vec<&String> = after.iter().filter(|f| !before_close_audio.contains(f)).collect();
    let audio_name = r2.rt.state.project.clips.iter().find(|c| !c.is_midi()).map(|c| c.name.clone());
    m["reopen_fresh_engine"] = json!({"ui_vs_engine_differences": d, "facts_before_close": before_close_audio, "missing_after_reopen": missing, "new_after_reopen": extra,
        "sample_clip_name_after_reopen": audio_name, "facts_without_the_audio_clip": before_close});
    std::fs::write(w.ev.join("metrics.json"), serde_json::to_string_pretty(&m).unwrap()).unwrap();
    eprintln!("real-files metrics: {}", serde_json::to_string_pretty(&m).unwrap());
    assert!(d.is_empty(), "the reopened UI vs the engine: {d:?}");
    // The sample clip's name is the only fact allowed to differ (an engine fix that may not be in this binary).
    let differing: Vec<&&String> = missing.iter().filter(|f| !f.contains("Bell")).collect();
    assert!(differing.is_empty(), "the reopened model differs from the one before closing: missing {missing:?}, new {extra:?}");
    let _ = r2.link().session.exit(zene_link::ExitChoice::Discard);
}

#[test]
fn real_engine_shipped_projects_errors_crash_and_recovery() {
    let Some((bin, base)) = base() else {
        eprintln!("DID NOT RUN real_engine_shipped_projects_errors_crash_and_recovery: set ZENE_ENGINE_BIN (see rune/README.md)");
        return;
    };
    let w = world(bin.clone(), &base, "real-files-shipped");
    let data = bin.parent().unwrap().parent().unwrap().join("data/projects");
    let mut m = json!({"audio_device": "Dummy (no sound output): nothing was played"});
    let shipped = ["demos/Ashore.mmpz", "demos/DnB.mmpz", "shorties/Surrender-Main.mmpz", "demos/CapDan/CapDan-ReggaeTry.mmpz", "tutorials/editing_note_volumes.mmp", "demos/Thomasso-AxeFromThe80s.mmpz", "demos/unfa-Spoken.mmpz"];
    let copies: Vec<PathBuf> = shipped.iter().map(|s| {
        let to = w.ev.join(Path::new(s).file_name().unwrap());
        std::fs::copy(data.join(s), &to).unwrap();
        to
    }).collect();
    let rec = w.ev.join("recovery");
    let mut r = w.rig(None, "ui", Some(rec.clone()));
    m["engine_version"] = call(&r.second, "control.ping", json!({}))["version"].clone();

    // Shipped projects, made by the Qt application: the UI's model equals the engine's, each.
    let mut opened = Vec::new();
    for p in &copies {
        let t0 = Instant::now();
        r.run(Command::OpenPath(p.display().to_string()));
        if matches!(r.rt.state.file_dialog.as_ref().map(|d| &d.kind), Some(DialogKind::Unsaved { .. })) {
            r.run(Command::DialogDiscard);
        }
        r.settle();
        let pp = p.clone();
        r.until("opened", |r| r.file().as_ref() == Some(&pp));
        let ms = t0.elapsed().as_secs_f64() * 1000.0;
        let d = r.diffs();
        let p_ = &r.rt.state.project;
        opened.push(json!({"file": p.file_name().unwrap().to_string_lossy(), "tracks": p_.tracks.len(), "clips": p_.clips.len(), "notes": p_.clips.iter().map(|c| c.notes().len()).sum::<usize>(),
            "read_only_tracks": p_.tracks.iter().filter(|t| matches!(t.kind, TrackKind::Pattern | TrackKind::Automation | TrackKind::Other)).count(), "differences": d, "open_ms_ui_observed": ms}));
        assert!(d.is_empty(), "{}: {d:?}", p.display());
    }
    m["shipped_projects"] = json!(opened);
    m["open_ms_engine"] = json!(r.link().files.open_ms);

    // Measurements on the largest (unfa-Spoken): save time, frame cost during the save, telemetry gap.
    let big = copies.last().unwrap().clone();
    r.run(Command::SetTempo(141.0));
    r.settle();
    let (gap0, mut frames) = (r.link().log.lock().unwrap().cycles.len(), Vec::new());
    r.run(Command::SaveProject);
    let t0 = Instant::now();
    while r.link().files.busy().is_some() || t0.elapsed() < Duration::from_millis(100) {
        let f0 = Instant::now();
        r.rt.frame(1.0 / 60.0);
        frames.push(f0.elapsed().as_secs_f64() * 1000.0);
        std::thread::sleep(FRAME.saturating_sub(f0.elapsed()));
        assert!(t0.elapsed() < T);
    }
    r.settle();
    let stale: Vec<f64> = r.link().log.lock().unwrap().staleness.iter().map(|s| *s as f64).collect();
    let cycles: Vec<f64> = r.link().log.lock().unwrap().cycles[gap0..].iter().map(|c| *c as f64).collect();
    m["big_save"] = json!({"file": big.file_name().unwrap().to_string_lossy(), "save_ms_engine": r.link().files.save_ms.last(), "ui_frame_ms_during_save_p50": pct(&mut frames.clone(), 0.5),
        "ui_frame_ms_during_save_max": pct(&mut frames, 1.0), "telemetry_cycle_ms_max_since_save": cycles.iter().cloned().fold(0.0, f64::max), "telemetry_sample_age_ms_max": stale.iter().cloned().fold(0.0, f64::max)});

    // Content the UI cannot edit, saved by Rune: against the engine's own save of the same file.
    let src = copies[0].clone();
    r.run(Command::OpenPath(src.display().to_string()));
    if r.rt.state.file_dialog.is_some() {
        r.run(Command::DialogDiscard);
    }
    r.settle();
    let s2 = src.clone();
    r.until("Ashore open", |r| r.file().as_ref() == Some(&s2));
    // The baseline: the same session written by the engine before Rune edits anything
    // (`project.handoff` from the second connection: a copy, the session untouched).
    let handoff = call(&r.second, "project.handoff", json!({"dir": w.ev.join("Ashore-baseline")}));
    let plain = PathBuf::from(handoff["file"].as_str().unwrap());
    let pad = r.id("Pad");
    r.run(Command::SelectTrack(pad));
    r.run(Command::Rename("Pad from Rune".into()));
    r.settle();
    let edited = w.ev.join("Ashore-rune-save.mmpz");
    r.save_as(&edited);
    let diff = call(&r.second, "project.diff", json!({"a": plain, "b": edited}));
    let ops: Vec<String> = diff["operations"].as_array().into_iter().flatten().filter_map(|o| o.as_str().map(String::from)).collect();
    // Allowed: the section index digests and the provenance journal (the save's own records, by
    // design), the renamed track, and the baseline copy's media paths (`project.handoff` points
    // the copy's samples at its own media folder: `local:media/...`).
    let unexpected: Vec<&String> = ops.iter().filter(|o| !(o.contains("z:index") || o.contains("z:provenance") || o.contains("name=\"Pad\"") || o.contains("name=\"Pad from Rune\"") || o.contains("@src: local:media/"))).collect();
    let renamed = ops.iter().any(|o| o.contains("Pad from Rune"));
    assert!(renamed, "the diff shows the rename: {ops:?}");
    m["unknown_content_preserved"] = json!({"baseline": "the same session copied by the engine (project.handoff) before Rune edited anything", "rune_save": "Ashore opened in Rune, one track renamed, saved",
        "diff_counts": {"added": diff["added"], "removed": diff["removed"], "changed": diff["changed"], "moved": diff["moved"]}, "operations": ops, "unexpected_operations": unexpected,
        "read_only_tracks_in_ui": r.rt.state.project.tracks.iter().filter(|t| matches!(t.kind, TrackKind::Pattern | TrackKind::Automation | TrackKind::Other)).count()});
    assert!(unexpected.is_empty(), "a Rune save changed what it did not edit: {unexpected:?}");

    // Errors against real files: each says the engine's reason and changes nothing.
    let mut errors = Vec::new();
    let before = r.facts();
    std::fs::write(w.ev.join("garbage.mmpz"), "not a project").unwrap();
    std::fs::write(w.ev.join("locked.mmpz"), std::fs::read(&src).unwrap()).unwrap();
    use std::os::unix::fs::PermissionsExt;
    std::fs::set_permissions(w.ev.join("locked.mmpz"), std::fs::Permissions::from_mode(0o000)).unwrap();
    let ro = w.ev.join("read-only");
    std::fs::create_dir_all(&ro).unwrap();
    std::fs::set_permissions(&ro, std::fs::Permissions::from_mode(0o555)).unwrap();
    let cases: Vec<(&str, Command, &str)> = vec![
        ("open a missing file", Command::OpenPath(w.ev.join("missing.mmpz").display().to_string()), "no such project file"),
        ("open a file that is not a project", Command::OpenPath(w.ev.join("garbage.mmpz").display().to_string()), "could not be read or parsed"),
        ("open an unreadable file", Command::OpenPath(w.ev.join("locked.mmpz").display().to_string()), "permission denied"),
        ("open a folder", Command::OpenPath(w.ev.display().to_string()), "folder"),
        ("save into a read-only folder", Command::SaveAsPath(ro.join("x.mmpz").display().to_string()), "read-only"),
        ("save into a missing folder", Command::SaveAsPath(w.ev.join("nowhere/x.mmpz").display().to_string()), "does not exist"),
    ];
    for (what, c, words) in cases {
        r.run(c);
        r.settle();
        let status = r.rt.state.status.clone();
        errors.push(json!({"case": what, "status": status}));
        assert!(status.contains(words), "{what}: {status}");
    }
    assert_eq!(r.facts(), before, "no failed operation changed the project");
    // A partial session (opened by another client without its mixer): Save is refused, said.
    call(&r.second, "project.open", json!({"path": edited, "sections": ["mixer"]}));
    let e2 = edited.clone();
    r.until("the partial session", |r| r.file().as_ref() == Some(&e2));
    r.settle();
    r.run(Command::SaveProject);
    r.settle();
    errors.push(json!({"case": "save a partial session", "status": r.rt.state.status}));
    assert!(r.rt.state.status.contains("PARTIALLY"), "{}", r.rt.state.status);
    std::fs::set_permissions(&ro, std::fs::Permissions::from_mode(0o755)).unwrap();
    std::fs::set_permissions(w.ev.join("locked.mmpz"), std::fs::Permissions::from_mode(0o644)).unwrap();
    m["errors"] = json!(errors);

    // Crash: edits after the save, a recovery copy, the engine killed; restarted with the saved file.
    let small = copies[2].clone();
    r.run(Command::OpenPath(small.display().to_string()));
    if r.rt.state.file_dialog.is_some() {
        r.run(Command::DialogDiscard);
    }
    r.settle();
    let s3 = small.clone();
    r.until("open", |r| r.file().as_ref() == Some(&s3));
    let saved_facts = r.facts();
    let first = r.rt.state.project.tracks.iter().find(|t| t.kind == TrackKind::Instrument).unwrap().id;
    r.run(Command::SelectTrack(first));
    r.run(Command::Rename("Edited after the save".into()));
    r.settle();
    r.until("a recovery copy", |r| r.link().files.recovery.copies > 0);
    let copy_ms = r.link().files.recovery.copy_ms.clone();
    let pid = r.link().session.pid().unwrap();
    std::process::Command::new("kill").args(["-9", &pid.to_string()]).status().unwrap();
    r.until("the engine restarted", |r| r.link().session.status().is_ready() && r.link().session.pid().is_some_and(|p| p != pid));
    let sock = r.link().session.socket_path();
    r.second = Connection::open(&*default_transport(), &sock, ConnOptions::default()).unwrap();
    r.settle();
    let notice = r.rt.state.status.clone();
    let after_crash = r.facts();
    r.until("the recovery offer", |r| matches!(r.rt.state.file_dialog.as_ref().map(|d| &d.kind), Some(DialogKind::Recovery(_))));
    let offer = format!("{:?}", r.rt.state.file_dialog.as_ref().map(|d| &d.kind));
    r.run(Command::DialogOk);
    r.settle();
    r.until("the copy open", |r| r.rt.state.project.tracks.iter().any(|t| t.name == "Edited after the save"));
    let recovered = r.diffs();
    m["crash"] = json!({"killed_pid": pid, "status_after_restart": notice, "reopened_saved_file_equals_saved": after_crash == saved_facts, "recovery_offer": offer,
        "recovery_copy_ms": copy_ms, "recovered_ui_vs_engine_differences": recovered, "title": r.rt.state.file_title()});
    std::fs::write(w.ev.join("metrics.json"), serde_json::to_string_pretty(&m).unwrap()).unwrap();
    eprintln!("real-files-shipped metrics: {}", serde_json::to_string_pretty(&m).unwrap());
    assert!(notice.contains("lost") || notice.contains("saved"), "the status says what a crash lost: {notice}");
    assert_eq!(after_crash, saved_facts, "restarted with the last saved file");
    assert!(recovered.is_empty(), "{recovered:?}");
    let _ = r.link().session.exit(zene_link::ExitChoice::Discard);
}
