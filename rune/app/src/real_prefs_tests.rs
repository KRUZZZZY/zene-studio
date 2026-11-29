//! W6 on the real engine (gated on `ZENE_ENGINE_BIN`; prints `DID NOT RUN` without it). One engine
//! in a sandbox (own HOME, its own `--config`, the Dummy audio device): NO SOUND, no audio or MIDI
//! device opened (the only device choice made is the Dummy itself; MIDI ports are listed, never
//! connected), nothing sent off the machine (update checks stay off: only the refusal of a check is
//! exercised; crash upload is never asked).
//!
//! The headless UI walks the Preferences window's engine pages through their own commands (the
//! buttons' commands and the typed fields) and, after each step, compares what the page shows with
//! the same read made afresh on a second connection (0 differences), counts the engine's undo steps
//! (`control.undo_depth`) and checks the project stays unmodified. Rune's own settings (a key
//! rebound, the high-contrast theme) are written to Rune's settings file inside the sandbox.
//!
//! Evidence: `$ZENE_ENGINE_EVIDENCE/real-prefs/` (`metrics.json`, protocol logs, the settings file).

use std::path::PathBuf;
use std::time::{Duration, Instant};

use rune::{Env, Runtime};
use serde_json::{Value, json};
use zene_link::runtime::Sandbox;
use zene_link::transport::default_transport;
use zene_link::{ConnOptions, Connection, EngineSpec, Session, SessionOptions};

use crate::command::Command;
use crate::engine::Engine;
use crate::prefs::*;
use crate::prefs_cmd::PrefsCmd;
use crate::state::*;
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
    stopped: bool,
}

/// A failed assertion must not leave the engine running: it is discarded (a sandbox project).
impl Drop for Rig {
    fn drop(&mut self) {
        if !self.stopped {
            let _ = self.link().exit(zene_link::ExitChoice::Discard);
        }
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
    fn p(&mut self, c: PrefsCmd) {
        self.rt.update(|s, _| s.run(Command::Prefs(c)));
        self.settle();
    }
    fn act(&mut self, cmd: &str, args: Value) {
        self.p(PrefsCmd::Act { cmd: cmd.into(), args, label: crate::desk::title(cmd) });
    }
    fn depth(&self) -> i64 {
        call(&self.second, "control.undo_depth", json!({}))["depth"].as_i64().unwrap_or(-1)
    }
    fn modified(&self) -> bool {
        call(&self.second, "project.get_state", json!({}))["modified"].as_bool().unwrap_or(true)
    }
    /// The page's answer to `cmd` equals the engine's read afresh.
    fn same(&mut self, step: &str, cmd: &str, args: Value) -> Value {
        self.settle();
        let truth = call(&self.second, cmd, args.clone());
        let shown = self.rt.state.engine.desk().and_then(|d| d.get(cmd, &args).cloned()).unwrap_or(Value::Null);
        self.steps.push(json!({"step": step, "read": cmd, "differences": if shown == truth { 0 } else { 1 }}));
        assert_eq!(shown, truth, "after {step}: the page's {cmd} differs from the engine's");
        truth
    }
    /// One step: `f` runs, the engine's undo depth moves by `want`, and the project's `modified`
    /// flag is what it was (a preference is not a project change).
    fn step(&mut self, what: &str, want: i64, f: impl FnOnce(&mut Rig)) {
        let (d, was) = (self.depth(), self.modified());
        f(self);
        self.settle();
        let got = self.depth() - d;
        self.steps.push(json!({"step": what, "undo_steps": got, "modified": self.modified()}));
        assert_eq!(got, want, "{what}: {got} engine undo steps; status {}", self.rt.state.status);
        assert_eq!(self.modified(), was, "{what} changed the project's modified flag");
    }
}

#[test]
fn real_engine_preferences_devices_privacy_updates_and_help() {
    let Some(bin) = std::env::var_os("ZENE_ENGINE_BIN").map(PathBuf::from) else {
        eprintln!("DID NOT RUN real_engine_preferences_devices_privacy_updates_and_help: set ZENE_ENGINE_BIN (see rune/README.md)");
        return;
    };
    let base = std::env::var_os("ZENE_ENGINE_EVIDENCE").map(PathBuf::from).unwrap_or_else(|| std::env::temp_dir().join(format!("zene-rune-real-{}", std::process::id())));
    let ev = base.join("real-prefs");
    let _ = std::fs::remove_dir_all(&ev);
    std::fs::create_dir_all(&ev).unwrap();
    let sb = Sandbox::create(&ev.join("sandbox")).unwrap();
    // A crash report left by an "earlier run" (a fixture file: nothing crashes); the engine offers
    // it at start (writing its `offered` sentinel), so the page shows it already acknowledged.
    std::fs::create_dir_all(sb.workspace.join("crash-reports")).unwrap();
    std::fs::write(sb.workspace.join("crash-reports/zene-crash-report.txt"), "Zene Studio crash report\nsignal: SIGSEGV (a W6 test fixture: nothing crashed)\n").unwrap();
    let spec = EngineSpec { config: Some(sb.config.clone()), env: sb.env.clone(), cwd: Some(sb.root.clone()), ..EngineSpec::new(&bin) };
    let o = SessionOptions { runtime_dir: Some(PathBuf::from(format!("/tmp/zrp-{}", std::process::id()))), log_dir: Some(ev.join("ui")), ready_timeout: T, spawn_timeout: T, ..Default::default() };
    let mut e = ZeneEngine::start(Session::supervise(spec, o));
    let model = e.take_reload().expect("the first model");
    let mut rt = Runtime::new(App::with(model, Box::new(e)), ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
    rt.on_key = Some(crate::on_key);
    rt.poll = Some(crate::poll);
    let rune_file = sb.root.join("home/config/zene-rune/settings.json");
    rt.state.prefs.file = Some(rune_file.clone());
    let sock = rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap().session.socket_path();
    let second = Connection::open(&*default_transport(), &sock, ConnOptions::default()).unwrap();
    let mut r = Rig { rt, second, steps: Vec::new(), stopped: false };
    let mut m = json!({"audio_device": "Dummy (no sound output): nothing was played", "engine_version": call(&r.second, "control.ping", json!({}))["version"]});
    r.settle();

    // ---- Settings: the catalogue, searched, set, undone, presets, backup, a refusal ----
    r.p(PrefsCmd::Open(Page::Settings));
    let all = r.same("settings page", "settings.search", json!({"text": ""}));
    m["settings_catalogue"] = json!(all["count"]);
    r.p(PrefsCmd::Type(Field::Search, "scroll".into()));
    let found = r.same("search 'scroll'", "settings.search", json!({"text": "scroll"}));
    assert_eq!(found["count"], 2);
    r.step("settings.set by typing", 1, |r| {
        r.p(PrefsCmd::Edit(Some(("ui/smoothscroll".into(), String::new()))));
        r.rt.state.prefs.edit = rune::TextEdit::new("1");
        r.p(PrefsCmd::Submit);
    });
    assert_eq!(call(&r.second, "settings.get", json!({"key": "ui/smoothscroll"}))["value"], "1");
    r.same("after set", "settings.search", json!({"text": "scroll"}));
    assert_eq!(r.rt.state.engine.file_info().map(|f| f.modified), Some(false), "Rune does not count a setting as an unsaved change");
    r.step("the Off chip", 1, |r| r.act("settings.set", json!({"key": "ui/smoothscroll", "value": "0"})));
    r.p(PrefsCmd::Type(Field::Search, String::new()));
    r.p(PrefsCmd::Type(Field::Name, "W6".into()));
    r.step("preset save", 1, |r| r.p(PrefsCmd::PresetSave));
    let pl = r.same("preset listed", "settings.preset_list", json!({}));
    assert!(pl["presets"].to_string().contains("W6"));
    r.step("preset apply", 1, |r| r.act("settings.preset_apply", json!({"name": "W6"})));
    r.step("preset remove", 1, |r| r.act("settings.preset_remove", json!({"name": "W6"})));
    let backup = sb.root.join("w6-settings.json");
    r.p(PrefsCmd::Type(Field::Path, backup.display().to_string()));
    r.step("settings export", 0, |r| r.p(PrefsCmd::SettingsExport));
    assert!(backup.exists(), "settings.export wrote the backup in the sandbox");
    r.step("settings import", 1, |r| r.p(PrefsCmd::SettingsImport));
    r.step("a refused key", 0, |r| r.act("settings.set", json!({"key": "nokey", "value": "1"})));
    assert!(r.rt.state.status.contains("not a config key"), "{}", r.rt.state.status);
    m["refusal"] = json!(r.rt.state.status);

    // ---- Audio and MIDI: lists read only; the Dummy chosen for the next start ----
    r.p(PrefsCmd::Open(Page::Audio));
    let dl = r.same("audio page", "audio.device_list", json!({}));
    assert_eq!(dl["current"], "Dummy (no sound output)");
    r.same("audio io", "audio.io_list", json!({}));
    let midi = r.same("midi ports (listed only)", "midi.device_list", json!({}));
    m["midi_ports_listed"] = midi;
    r.same("reconnect", "midi.reconnect_status", json!({}));
    r.step("audio device: the Dummy for the next start", 1, |r| r.act("audio.device_set", json!({"device": "Dummy (no sound output)"})));
    r.same("device after", "audio.device_list", json!({}));
    r.step("reconnect off", 0, |r| r.act("midi.reconnect_arm", json!({"enabled": false})));
    assert_eq!(r.same("reconnect after", "midi.reconnect_status", json!({}))["enabled"], false);
    r.step("reconnect on", 0, |r| r.act("midi.reconnect_arm", json!({"enabled": true})));
    r.step("feedback routing on", 1, |r| r.act("feedback.enable", json!({})));
    assert_eq!(r.same("feedback", "feedback.get_state", json!({}))["enabled"], true);
    r.step("feedback routing off", 1, |r| r.act("feedback.disable", json!({})));

    // ---- Privacy and diagnostics ----
    r.p(PrefsCmd::Open(Page::Privacy));
    let cr = r.same("privacy page", "crash.list_reports", json!({}));
    assert_eq!(cr["report_count"], 1, "the fixture report is listed");
    r.step("keep the report (refused: already acknowledged)", 0, |r| r.act("crash.acknowledge_report", json!({})));
    assert!(r.rt.state.status.contains("ALREADY acknowledged"), "{}", r.rt.state.status);
    r.step("discard the report", 0, |r| r.act("crash.discard_report", json!({})));
    assert_eq!(r.same("report discarded", "crash.list_reports", json!({}))["report_count"], 0);
    let tel = r.same("telemetry", "telemetry.status", json!({}));
    assert_eq!(tel["may_send"], false);
    r.same("safe start", "safestart.get_state", json!({}));
    r.step("crash reporter off", 0, |r| r.act("crash.disable", json!({})));
    assert_eq!(r.same("crash off", "crash.list_reports", json!({}))["armed"], false);
    r.step("crash reporter on", 0, |r| r.act("crash.enable", json!({})));
    r.step("safe start skip off", 0, |r| r.act("safestart.set_skip", json!({"enabled": false})));
    r.step("safe start skip on", 0, |r| r.act("safestart.set_skip", json!({"enabled": true})));
    assert_eq!(r.same("skip", "safestart.get_state", json!({}))["skip_enabled"], true);
    r.step("safe start: start normally (refused: not a safe start)", 0, |r| r.act("safestart.acknowledge", json!({})));
    assert!(r.rt.state.status.contains("did not start safe"), "{}", r.rt.state.status);
    r.step("safe start: clear the marker", 0, |r| r.act("safestart.clear", json!({})));
    assert_eq!(r.same("cleared", "safestart.get_state", json!({}))["marker_present"], false);

    // ---- Updates: checks stay off; a check is refused, never made ----
    r.p(PrefsCmd::Open(Page::Updates));
    let up = r.same("updates page", "app.update_check_get", json!({}));
    assert_eq!(up["enabled"], false);
    r.step("check now (refused)", 0, |r| r.act("app.update_check_run", json!({})));
    assert!(r.rt.state.status.contains("update checks are off"), "{}", r.rt.state.status);
    r.step("pre-releases", 1, |r| r.act("app.update_check_set", json!({"prereleases": true})));
    let up = r.same("updates after", "app.update_check_get", json!({}));
    assert_eq!((up["enabled"].clone(), up["prereleases"].clone()), (json!(false), json!(true)), "checks still off");
    // Undo is the engine's journal: one Undo, one engine step (the pre-releases preference) back.
    // Last, because the engine marks the project modified after undoing a preference (an engine gap).
    let d = r.depth();
    r.rt.update(|s, _| s.run(Command::Undo));
    r.settle();
    assert_eq!(r.depth(), d - 1, "one Undo takes back one engine step");
    assert_eq!(r.same("undo", "app.update_check_get", json!({}))["prereleases"], false);
    m["modified_after_undo_of_a_preference"] = json!(r.modified());

    // ---- Help ----
    r.p(PrefsCmd::Open(Page::Help));
    let v = r.same("help page", "app.version", json!({}));
    m["about"] = json!(format!("{} {}", v["product"].as_str().unwrap_or(""), v["version"].as_str().unwrap_or("")));
    r.same("what's new", "app.whats_new", json!({}));
    r.same("tours", "app.tours", json!({}));
    r.p(PrefsCmd::Type(Field::Ask, "how do I record".into()));
    r.p(PrefsCmd::Ask);
    let ans = r.same("ask", "app.ask", json!({"question": "how do I record"}));
    assert!(!ans["answers"].as_array().unwrap().is_empty());
    let v = crate::a11y_tests::violations(&r.rt, "help page (real engine)");
    assert!(v.is_empty(), "{v:#?}");

    // ---- Rune's own: a key and the theme, kept in Rune's file in the sandbox ----
    r.p(PrefsCmd::Bind("transport.metronome", Some(crate::keymap::parse_chord("Primary+Shift+9").unwrap())));
    r.p(PrefsCmd::Theme(ThemeChoice::HighContrast));
    let (kept, _) = RuneSettings::load(&rune_file).unwrap();
    assert_eq!(kept.theme, ThemeChoice::HighContrast);
    assert!(kept.keys.chord_of("transport.metronome").is_some());
    std::fs::copy(&rune_file, ev.join("rune-settings.json")).unwrap();
    m["steps"] = json!(r.steps);
    m["requests_sent_by_the_pages"] = json!(r.link().desk.sent);
    std::fs::write(ev.join("metrics.json"), serde_json::to_string_pretty(&m).unwrap()).unwrap();
    eprintln!("real-prefs: {}", serde_json::to_string(&m).unwrap());
    r.stopped = true;
    let out = r.link().exit(zene_link::ExitChoice::Discard);
    assert!(out.is_ok(), "the engine stopped: {out:?}");
}
