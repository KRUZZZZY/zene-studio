//! W5 (files and projects, complete) on the real engine (gated on `ZENE_ENGINE_BIN`; prints `DID NOT
//! RUN` without it). One engine in a sandbox (own HOME, own `--config`, Dummy audio device): NO SOUND.
//!
//! Fixture (second connection, as another client): an instrument track with a clip and notes, a sample
//! clip of a WAV the test writes outside the project folder, two named sections; saved by the UI. Then,
//! through the Project panel's own commands (its actions, typed fields, chips and the questions they
//! ask), comparing what the panel shows with the same read made afresh on the second connection (0
//! differences) and counting the engine's undo steps (`control.undo_depth`):
//! - settings and metadata (a typed value, an out-of-range one refused before sending, Undo);
//! - Save as New Version, a revision compared and restored, alternatives kept, switched, removed;
//! - a moved sample listed missing, the relink previewed (dry run) and done, the project reopened,
//!   media usage, an unused file removed after the question, Collect Media;
//! - MIDI, DAWproject (read back, imported, undone), tempo map, MusicXML of a clip, tracks imported
//!   from another project, a MIDI import (no undo step);
//! - the reference project opened and a track copied;
//! - export options and presets (each one step), the sections render, the render queue, a script
//!   run, the stem separator's refusal without a model;
//! - File > Export MIDI through the system file dialog (answered by the test: never shown);
//! - the Start view: recent projects, a new document, Save as Default Template, a new project from it.
//!
//! - Export Tracks (stems), run since the engine's render children inherit `--config` (f8857491cb):
//!   the user's real working folder's modification time is checked unchanged across it. Range bounce
//!   is W8's one implementation and runs in `real_arrange_w8_tests.rs`.
//!
//! Evidence: `$ZENE_ENGINE_EVIDENCE/real-proj/` (`metrics.json`, the files written, protocol logs).

use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use rune::{Env, Runtime};
use serde_json::{Value, json};
use zene_link::runtime::Sandbox;
use zene_link::transport::default_transport;
use zene_link::{ConnOptions, Connection, EngineSpec, Session, SessionOptions};

use crate::command::Command;
use crate::engine::Engine;
use crate::proj::{ProjCmd, ProjView};
use crate::state::*;
use crate::surface::RunState;
use crate::ui;
use crate::zene::ZeneEngine;

const T: Duration = Duration::from_secs(60);

fn call(c: &Connection, cmd: &str, args: Value) -> Value {
    c.call(cmd, args.clone(), T).unwrap_or_else(|e| panic!("{cmd} {args}: {e}"))
}

struct Rig {
    rt: Runtime<App>,
    second: Connection,
    steps: Vec<Value>,
}

/// The engine never outlives the test, even one that failed: the session's edits are discarded.
impl Drop for Rig {
    fn drop(&mut self) {
        let _ = self.link().exit(zene_link::ExitChoice::Discard);
    }
}

impl Rig {
    fn link(&mut self) -> &mut ZeneEngine {
        self.rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap()
    }
    fn settle(&mut self) {
        let (mut quiet, t0) = (0, Instant::now());
        while quiet < 4 {
            self.rt.frame(1.0 / 60.0);
            std::thread::sleep(Duration::from_millis(16));
            quiet = if self.link().busy() { 0 } else { quiet + 1 };
            assert!(t0.elapsed() < T, "not settled; status {}", self.rt.state.status);
        }
    }
    fn run(&mut self, c: Command) {
        self.rt.update(|s, _| s.run(c));
        self.settle();
    }
    fn pc(&mut self, c: ProjCmd) {
        self.run(Command::Proj(c));
    }
    fn show(&mut self, v: ProjView) {
        self.pc(ProjCmd::Show(Some(v)));
    }
    fn set(&mut self, k: &str, v: &str) {
        self.pc(ProjCmd::Set(k.into(), v.into()));
    }
    fn act(&mut self, a: &str, arg: &str) {
        self.pc(ProjCmd::Act(a.into(), arg.into()));
    }
    fn yes(&mut self) {
        assert!(self.rt.state.proj.confirm.is_some(), "a question was expected; status {}", self.rt.state.status);
        self.pc(ProjCmd::Confirm(true));
    }
    fn discard_if_asked(&mut self) {
        if self.rt.state.file_dialog.is_some() {
            self.run(Command::DialogDiscard);
        }
    }
    /// The file acts need no unsaved changes (the UI's dirty rule, events included): save, then wait
    /// (bounded) for the session's next `project.get_state` to say so; save again if an event came late.
    fn ensure_saved(&mut self) {
        let modified = |r: &Rig| r.rt.state.engine.file_info().is_some_and(|i| i.modified);
        for _ in 0..3 {
            if !modified(self) {
                return;
            }
            self.run(Command::SaveProject);
            let t0 = Instant::now();
            while modified(self) && t0.elapsed() < Duration::from_secs(3) {
                self.settle();
                std::thread::sleep(Duration::from_millis(20));
            }
        }
        assert!(!modified(self), "still unsaved after three saves: {}", self.rt.state.status);
    }
    fn depth(&self) -> i64 {
        call(&self.second, "control.undo_depth", json!({}))["depth"].as_i64().unwrap_or(-1)
    }
    fn file(&self) -> String {
        call(&self.second, "project.get_state", json!({}))["file"].as_str().unwrap_or("").to_string()
    }
    /// The newest run of `sec` succeeded: its reply.
    fn done(&mut self, sec: &str) -> Value {
        self.settle();
        let seq = self.rt.state.proj.run_of(sec).unwrap_or_else(|| panic!("no run in {sec}; status {}", self.rt.state.status));
        let st = self.rt.state.engine.surface().unwrap().runs.iter().find(|x| x.seq == seq).unwrap().state.clone();
        match st {
            RunState::Done(v) => v,
            s => panic!("{sec}: {s:?}"),
        }
    }
    /// The UI knows the engine's current file (its `project.get_state` poll can lag a replace): bounded.
    fn sync_file(&mut self) {
        let (want, t0) = (self.file(), Instant::now());
        while self.rt.state.engine.file_info().and_then(|i| i.file).map(|f| f.display().to_string()).unwrap_or_default() != want {
            self.settle();
            assert!(t0.elapsed() < T, "the UI never learned the engine's file {want}");
            std::thread::sleep(Duration::from_millis(20));
        }
        self.settle();
    }
    /// The panel's answer to `cmd` equals the engine's read afresh.
    fn same(&mut self, step: &str, cmd: &str, args: Value) -> Value {
        self.sync_file();
        let truth = call(&self.second, cmd, args.clone());
        let shown = self.rt.state.engine.proj().and_then(|d| d.get(cmd, &args).cloned()).unwrap_or(Value::Null);
        self.steps.push(json!({"step": step, "read": cmd, "differences": if shown == truth { 0 } else { 1 }}));
        let why = self.rt.state.engine.proj().and_then(|d| d.failure(cmd, &args).map(String::from));
        let wants = crate::proj_ui::wants(&self.rt.state);
        assert_eq!(shown, truth, "after {step}: the panel's {cmd} differs from the engine's (its refusal: {why:?}; wanted: {wants:?})");
        truth
    }
    fn status(&self) -> String {
        self.rt.state.status.clone()
    }
}

fn tone(path: &Path) {
    let data: Vec<u8> = (0..22050).flat_map(|i| (((i as f64 * 440.0 * std::f64::consts::TAU / 44100.0).sin() * 8000.0) as i16).to_le_bytes()).collect();
    std::fs::write(path, zene_link::wav::pcm_bytes(&data, 1, 44100, 16)).unwrap();
}

#[test]
fn real_engine_files_and_projects_complete() {
    let Some(bin) = std::env::var_os("ZENE_ENGINE_BIN").map(PathBuf::from) else {
        eprintln!("DID NOT RUN real_engine_files_and_projects_complete: set ZENE_ENGINE_BIN (see rune/README.md)");
        return;
    };
    let base = std::env::var_os("ZENE_ENGINE_EVIDENCE").map(PathBuf::from).unwrap_or_else(|| std::env::temp_dir().join(format!("zene-rune-real-{}", std::process::id())));
    let ev = base.join("real-proj");
    let _ = std::fs::remove_dir_all(&ev);
    let (w, ext) = (ev.join("work"), ev.join("outside"));
    std::fs::create_dir_all(&w).unwrap();
    std::fs::create_dir_all(&ext).unwrap();
    let sb = Sandbox::create(&ev.join("sandbox")).unwrap();
    let workspace = sb.workspace.clone();
    let spec = EngineSpec { config: Some(sb.config.clone()), env: sb.env.clone(), cwd: Some(sb.root.clone()), ..EngineSpec::new(&bin) };
    let o = SessionOptions { runtime_dir: Some(PathBuf::from(format!("/tmp/zrp-{}", std::process::id()))), log_dir: Some(ev.join("ui")), ready_timeout: T, spawn_timeout: T, ..Default::default() };
    let mut e = ZeneEngine::start(Session::supervise(spec, o));
    let model = e.take_reload().expect("the first model");
    let mut rt = Runtime::new(App::with(model, Box::new(e)), ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
    rt.on_key = Some(crate::on_key);
    rt.poll = Some(crate::poll);
    let sock = rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap().session.socket_path();
    let second = Connection::open(&*default_transport(), &sock, ConnOptions::default()).unwrap();
    let mut r = Rig { rt, second, steps: Vec::new() };
    let mut m = json!({"audio_device": "Dummy (no sound output): nothing was played", "engine_version": call(&r.second, "control.ping", json!({}))["version"]});
    let t0 = Instant::now();

    // Fixture, as another client; saved by the UI.
    let lead = call(&r.second, "track.add", json!({"type": "instrument", "name": "Lead"}))["id"].as_str().unwrap().to_string();
    let clip = call(&r.second, "clip.add", json!({"track": lead, "position": 0, "length": 384, "name": "riff"}))["id"].as_str().unwrap().to_string();
    call(&r.second, "note.add_many", json!({"clip": clip, "notes": (0..8).map(|i| json!({"key": 60 + i, "position": i * 48, "length": 48})).collect::<Vec<_>>()}));
    let wav = ext.join("tone.wav");
    tone(&wav);
    call(&r.second, "clip.import_file", json!({"path": wav, "position": 0}));
    call(&r.second, "section.add", json!({"start": 0, "end": 192, "name": "Intro"}));
    call(&r.second, "section.add", json!({"start": 192, "end": 384, "name": "Verse"}));
    let song = w.join("song.mmpz");
    r.settle();
    r.run(Command::SaveAsPath(song.display().to_string()));
    assert_eq!(r.file(), song.display().to_string(), "{}", r.status());

    // Settings and metadata.
    r.show(ProjView::Settings);
    r.same("settings shown", "project.settings", json!({}));
    let d0 = r.depth();
    r.set("set.master_volume", "90");
    assert_eq!(r.same("master volume", "project.settings", json!({}))["master_volume"], 90);
    assert_eq!(r.depth(), d0 + 1, "one engine step");
    r.set("set.master_volume", "250");
    assert!(r.status().contains("outside"), "refused before sending: {}", r.status());
    r.set("meta.title", "Night Drive");
    assert_eq!(r.same("metadata", "project.metadata", json!({}))["metadata"]["title"], "Night Drive");
    r.run(Command::Undo);
    assert_eq!(r.same("undo metadata", "project.metadata", json!({}))["metadata"]["title"], "");
    m["settings_steps"] = json!(r.depth() - d0);

    // Versions.
    r.run(Command::SaveProject);
    r.pc(ProjCmd::Menu("menu.save_version"));
    let v1 = w.join("song-01.mmpz");
    assert_eq!(r.file(), v1.display().to_string(), "{}", r.status());
    r.set("set.tempo", "133");
    assert_eq!(r.rt.state.project.tempo, 133.0, "the tempo set in Project Settings reached the arrangement");
    r.run(Command::SaveProject);
    r.show(ProjView::Versions);
    let fs = v1.display().to_string();
    let revs = r.same("revisions", "revisions.list", json!({"project": fs}));
    assert!(revs["revisions"].as_array().unwrap().iter().any(|x| x["id"] == "rev0"), "{revs}");
    r.act("ver.compare", "rev0");
    let cmp = r.same("compare", "revisions.compare", json!({"project": fs, "a": "rev0", "b": "live"}));
    m["compare"] = cmp["comparison"].clone();
    let rev0 = std::fs::read(format!("{fs}.rev0")).unwrap();
    let d1 = r.depth();
    r.act("ver.restore", "rev0");
    r.yes();
    r.done("ver");
    assert_eq!(std::fs::read(&v1).unwrap(), rev0, "the revision is back on disk");
    m["restore_steps"] = json!(r.depth() - d1);
    r.act("ver.reopen", "");
    r.discard_if_asked();
    r.set("ver.alt", "darker");
    let d2 = r.depth();
    r.act("ver.alt_save", "");
    r.done("ver");
    assert_eq!(r.depth(), d2 + 1);
    r.same("alternatives", "project.alternatives", json!({}));
    r.act("ver.alt_switch", "darker");
    r.discard_if_asked();
    assert_eq!(call(&r.second, "project.alternatives", json!({}))["active"], "darker", "{}", r.status());
    r.act("ver.alt_switch", "main");
    r.discard_if_asked();
    r.act("ver.alt_remove", "darker");
    r.done("ver");
    assert!(r.same("alternative removed", "project.alternatives", json!({}))["alternatives"].as_array().unwrap().is_empty());

    // Media: a moved sample, relinked; an unused file removed; collected.
    r.run(Command::SaveProject);
    let moved = ext.join("moved");
    std::fs::create_dir_all(&moved).unwrap();
    std::fs::rename(&wav, moved.join("tone.wav")).unwrap();
    r.show(ProjView::Media);
    r.pc(ProjCmd::Refresh);
    let miss = r.same("missing", "project.missing_assets", json!({"project": fs}));
    let raw = miss["missing"][0]["raw"].as_str().expect("the moved sample is missing").to_string();
    r.set(&format!("media.to:{raw}"), &moved.join("tone.wav").display().to_string());
    r.act("media.preview", &raw);
    r.same("relink preview", "project.relink", json!({"project": fs, "from": raw, "to": moved.join("tone.wav"), "dry_run": true}));
    r.ensure_saved();
    r.act("media.relink", &raw);
    r.done("media");
    r.settle();
    assert_eq!(r.file(), fs, "the project was reopened from the relinked file: {}", r.status());
    assert!(call(&r.second, "project.missing_assets", json!({"project": fs}))["missing"].as_array().unwrap().is_empty(), "relinked");
    std::fs::create_dir_all(w.join("media")).unwrap();
    let unused = w.join("media/unused.wav");
    tone(&unused);
    r.pc(ProjCmd::Refresh);
    r.same("media usage", "project.media_usage", json!({"project": fs}));
    r.act("media.check", &unused.display().to_string());
    r.act("media.cleanup", "");
    assert!(unused.exists(), "nothing removed before the answer");
    r.yes();
    r.done("media");
    assert!(!unused.exists());
    r.discard_if_asked();
    r.ensure_saved();
    r.act("media.collect", "");
    let col = r.done("media");
    assert!(col["copied"].as_array().is_some_and(|c| !c.is_empty()), "the outside sample was copied into media/: {col}; {}", r.status());
    m["collect"] = col;
    r.settle();
    assert!(w.join("media/tone.wav").exists());

    // Interchange.
    r.show(ProjView::Exchange);
    let mid = w.join("out.mid");
    r.set("ex.midi", &mid.display().to_string());
    r.act("ex.midi", "");
    r.done("ex");
    assert_eq!(&std::fs::read(&mid).unwrap()[..4], b"MThd");
    let dp = w.join("x.dawproject");
    r.set("ex.daw_out", &dp.display().to_string());
    r.act("ex.daw_export", "");
    m["dawproject_export"] = r.done("ex");
    assert_eq!(&std::fs::read(&dp).unwrap()[..2], b"PK");
    r.set("ex.daw_in", &dp.display().to_string());
    r.same("dawproject read", "dawproject.read", json!({"path": dp}));
    let d4 = r.depth();
    r.act("ex.daw_import", "");
    r.done("ex");
    assert_eq!(r.depth(), d4 + 1, "a DAWproject import is one step");
    r.run(Command::Undo);
    assert_eq!(r.depth(), d4);
    let tm = w.join("tempo.mid");
    r.set("ex.tempo_out", &tm.display().to_string());
    r.act("ex.tempo_export", "");
    r.done("ex");
    r.set("ex.tempo_in", &tm.display().to_string());
    r.same("tempo read", "interchange.smf_read", json!({"path": tm}));
    let ui_clip = r.rt.state.project.clips.iter().find(|c| c.is_midi() && c.name == "riff").map(|c| c.id).expect("the riff clip");
    r.run(Command::SelectClip(ui_clip, false));
    let xml = w.join("riff.musicxml");
    r.set("ex.xml", &xml.display().to_string());
    r.act("ex.xml", "");
    r.done("ex");
    assert!(std::fs::read_to_string(&xml).unwrap().contains("score-partwise"));
    r.set("ex.tracks_from", &song.display().to_string());
    let list = r.same("import tracks list", "project.import_tracks", json!({"path": song, "list": true}));
    let idx = list["tracks"].as_array().unwrap().iter().find(|t| t["name"] == "Lead").unwrap()["index"].to_string();
    r.act("ex.tracks_check", &idx);
    let d5 = r.depth();
    r.act("ex.tracks_copy", "");
    r.done("ex");
    assert_eq!(r.depth(), d5 + 1);
    let n0 = call(&r.second, "track.list", json!({}))["count"].as_i64().unwrap();
    r.set("ex.import", &mid.display().to_string());
    r.act("ex.import", "");
    r.yes();
    m["midi_import"] = r.done("ex");
    assert!(call(&r.second, "track.list", json!({}))["count"].as_i64().unwrap() > n0);
    assert_eq!(r.depth(), d5 + 1, "the engine records no step for an import");

    // Reference.
    r.show(ProjView::Reference);
    r.set("ref.path", &song.display().to_string());
    r.act("ref.open", "");
    r.done("ref");
    let refs = r.same("reference", "reference.get_state", json!({}));
    let i = refs["tracks"].as_array().unwrap().iter().find(|t| t["name"] == "Lead").unwrap()["index"].to_string();
    let d6 = r.depth();
    r.act("ref.copy_track", &i);
    r.done("ref");
    assert_eq!(r.depth(), d6 + 1);
    r.act("ref.close", "");

    // Render options, presets, sections, the queue; scripts; the separator.
    r.show(ProjView::Render);
    let d7 = r.depth();
    r.act("re.dither", "tpdf");
    r.act("re.src", "sinc_best");
    r.act("re.loudness", "on");
    let st = r.same("export options", "export.get_settings", json!({}));
    assert_eq!((st["dither_mode"].as_str(), st["src_quality"].as_str(), st["loudness_report"].as_bool()), (Some("tpdf"), Some("sinc_best"), Some(true)));
    m["export_option_steps"] = json!(r.depth() - d7);
    r.set("rp.name", "Hi");
    r.set("rp.rate", "48000");
    r.pc(ProjCmd::Choose("rp.bit_depth".into(), "24".into()));
    r.pc(ProjCmd::Choose("rp.stereo_mode".into(), "stereo".into()));
    r.act("rp.add", "");
    r.done("rp");
    assert!(r.same("presets", "export.preset_list", json!({}))["presets"].as_array().unwrap().iter().any(|p| p["name"] == "Hi"));
    r.act("rp.remove", "Hi");
    r.done("rp");
    r.set("re.sections_dir", &w.join("sections").display().to_string());
    r.act("re.sections", "");
    m["sections"] = r.done("re");
    assert!(w.join("sections/Intro.wav").exists() && w.join("sections/Verse.wav").exists());
    // Stems (one file per unmuted track): run since the engine's render children inherit --config
    // (f8857491cb); the user's real working folder must not change while it runs.
    let real = std::env::var_os("HOME").map(|h| PathBuf::from(h).join("Documents/Zene Studio"));
    let since = std::time::SystemTime::now();
    r.set("re.stems_dir", &w.join("stems").display().to_string());
    r.act("re.stems", "");
    let stems = r.done("re");
    let n = stems["count"].as_i64().unwrap_or(0);
    assert!(n >= 2, "one stem per unmuted track: {stems}");
    for f in stems["stems"].as_array().into_iter().flatten().filter_map(|x| x.as_str()) {
        let wav = zene_link::wav::analyze(&w.join("stems").join(f)).unwrap_or_else(|e| panic!("{f}: {e}"));
        assert!(wav.duration_s > 0.5, "{f} has sound length");
    }
    // No session or safe-start marker appeared in the user's real working folder while it ran (the
    // markers a child with the development config writes: d8c929cbe0, f8857491cb).
    let markers: Vec<String> = real.iter().flat_map(|d| std::fs::read_dir(d).into_iter().flatten().flatten())
        .filter(|e| e.file_name().to_string_lossy().starts_with("zene-") && e.file_name().to_string_lossy().ends_with(".marker"))
        .filter(|e| e.metadata().and_then(|m| m.modified()).is_ok_and(|t| t >= since)).map(|e| e.file_name().to_string_lossy().into_owned()).collect();
    assert!(markers.is_empty(), "a render child wrote markers into the user's real working folder: {markers:?}");
    m["stems"] = stems;
    r.set("re.queue_out", &w.join("queued.wav").display().to_string());
    r.act("re.queue", "");
    r.done("re");
    let tq = Instant::now();
    // Until the job has ended and its report is written (its phase goes running, reporting, done).
    while call(&r.second, "render.queue_list", json!({}))["jobs"].as_array().unwrap().iter().any(|j| j["state"] == "running" || j["state"] == "queued" || j["phase"] != "done") {
        r.settle();
        assert!(tq.elapsed() < T, "the queued render did not finish");
        std::thread::sleep(Duration::from_millis(50));
    }
    r.pc(ProjCmd::Refresh);
    let q = r.same("queue", "render.queue_list", json!({}));
    assert_eq!(q["jobs"][0]["state"], "done", "{q}");
    assert!(w.join("queued.wav").exists());
    m["queue_job"] = q["jobs"][0].clone();
    r.show(ProjView::Script);
    r.set("sc.source", "print('hello from rune')");
    r.act("sc.run_source", "");
    assert_eq!(r.done("sc")["log"], json!(["hello from rune"]));
    r.set("sc.memory", "1");
    r.act("sc.memory", "");
    assert!(r.status().contains("outside"), "{}", r.status());
    // Stem separation is the Audio tools' (W7): Split to Stems on the moved sample, refused without a model.
    r.run(Command::Tools(crate::tools_ui::TCmd::Show(crate::tools_ui::Panel::Audio)));
    r.run(Command::Tools(crate::tools_ui::TCmd::Set { tool: "stem.job_start", field: "source", value: moved.join("tone.wav").display().to_string() }));
    r.run(Command::Tools(crate::tools_ui::TCmd::Run("stem.job_start")));
    r.settle();
    assert!(r.status().contains("Model file not found"), "the engine's refusal is said: {}", r.status());
    m["separation_without_model"] = json!(r.status());

    // AAF (after the renders: its clips make the song longer): the engine's own fixture (embedded WAV essence), read first, then imported.
    let aaf_src = bin.parent().and_then(|b| b.parent()).map(|t| t.join("tests/data/aaf/PR_WAV_Internal.aaf")).filter(|p| p.exists());
    if let Some(src) = aaf_src {
        r.show(ProjView::Exchange);
        let aaf = w.join("session.aaf");
        std::fs::copy(&src, &aaf).unwrap();
        r.set("ex.aaf_in", &aaf.display().to_string());
        r.set("ex.aaf_media", &w.join("aaf-media").display().to_string());
        let read = r.same("aaf read", "interchange.aaf_read", json!({"path": aaf}));
        let n1 = call(&r.second, "track.list", json!({}))["count"].as_i64().unwrap();
        r.act("ex.aaf_import", "");
        m["aaf_import"] = r.done("ex");
        assert!(call(&r.second, "track.list", json!({}))["count"].as_i64().unwrap() > n1, "the AAF's tracks were added");
        m["aaf_read_tracks"] = read["track_count"].clone();
    } else {
        m["aaf_import"] = json!("NOT RUN: tests/data/aaf/PR_WAV_Internal.aaf not found beside the engine's build tree");
    }

    // File > Export MIDI through the system file dialog (answered by the test, never shown).
    r.pc(ProjCmd::Menu("menu.export_midi"));
    let picked = w.join("menu.mid");
    r.rt.resolve_file_dialog(Some(picked.clone())).expect("a dialog was asked for");
    r.settle();
    r.settle();
    assert!(picked.exists(), "{}", r.status());

    // Save as v2 Container: the opt-in container, to a name the engine accepts (.mmpz).
    r.run(Command::SaveAsV2);
    r.run(Command::SaveAsPath(w.join("container").display().to_string()));
    let v2 = w.join("container.mmpz");
    assert_eq!(r.file(), v2.display().to_string(), "{}", r.status());
    m["v2_container_head"] = json!(String::from_utf8_lossy(&std::fs::read(&v2).unwrap()[..4]).to_string());

    // Start: a new document, the default template, a project from it, a recent project.
    r.run(Command::SaveProject);
    r.show(ProjView::Start);
    r.same("recent", "project.recent", json!({}));
    let d8 = r.depth();
    r.pc(ProjCmd::Menu("menu.default_template"));
    r.yes();
    r.done("start");
    let tmpl = workspace.join("templates/default.mpt");
    assert!(tmpl.exists(), "{}", r.status());
    m["template_steps"] = json!(r.depth() - d8);
    r.act("start.doc", "live");
    r.discard_if_asked();
    assert_eq!(call(&r.second, "project.settings", json!({}))["document_type"], "live", "{}", r.status());
    r.act("start.template", &tmpl.display().to_string());
    r.discard_if_asked();
    assert_eq!(r.file(), "", "a new project has no file");
    r.act("start.recent", "0");
    r.discard_if_asked();
    assert!(!r.file().is_empty(), "a recent project opened: {}", r.status());

    m["steps"] = json!(r.steps);
    m["seconds"] = json!(t0.elapsed().as_secs_f64());
    m["requests_sent_by_project_panel"] = json!(r.link().proj.sent);
    std::fs::write(ev.join("metrics.json"), serde_json::to_string_pretty(&m).unwrap()).unwrap();
    eprintln!("real-proj: {}", serde_json::to_string(&m).unwrap());
    let out = r.link().exit(zene_link::ExitChoice::Discard);
    assert!(out.is_ok(), "the engine stopped: {out:?}");
}
