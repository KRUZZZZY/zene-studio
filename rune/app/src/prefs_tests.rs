//! The Preferences window (wave 2, W6). Rune's own pages (keys, appearance, layouts, accessibility)
//! are tested on the demo app, so they run on every platform; the engine pages (settings, devices,
//! privacy, updates, help) against the in-process fake engine, whose answers copy the real
//! engine's (`link/src/fake/prefs.rs`). The real-engine walk is `real_prefs_tests.rs`.

use rune::{Env, Key, KeyEvent, Mods, Runtime};

use crate::command::{Chord, ChordKey, Command};
use crate::prefs::*;
use crate::prefs_cmd::{HELP_URL, PrefsCmd};
use crate::state::App;
use crate::ui;

fn frames(rt: &mut Runtime<App>, n: usize) {
    for _ in 0..n {
        rt.frame(1.0 / 60.0);
    }
}

fn demo() -> Runtime<App> {
    let mut rt = crate::a11y_tests::demo((1366.0, 768.0), 1.0);
    frames(&mut rt, 2);
    rt
}

fn run(rt: &mut Runtime<App>, c: PrefsCmd) {
    rt.update(move |s, _| s.run(Command::Prefs(c)));
    frames(rt, 3);
}

fn primary(rt: &mut Runtime<App>, c: char, shift: bool) {
    let mac = cfg!(target_os = "macos");
    rt.key(KeyEvent { key: Key::Command(c), mods: Mods { cmd: true, ctrl: !mac, logo: mac, shift, ..Mods::default() } });
    frames(rt, 3);
}

fn temp(name: &str) -> std::path::PathBuf {
    let d = std::env::temp_dir().join(format!("zene-rune-w6-{}-{name}", std::process::id()));
    let _ = std::fs::remove_dir_all(&d);
    std::fs::create_dir_all(&d).unwrap();
    d
}

fn no_violations(rt: &Runtime<App>, stage: &str) {
    let v = crate::a11y_tests::violations(rt, stage);
    assert!(v.is_empty(), "{v:#?}");
}

#[test]
fn rune_settings_round_trip_and_unknown_entries_are_said_not_taken() {
    let mut r = RuneSettings { theme: ThemeChoice::HighContrast, text_size: 1.25, announce: Announce::Errors, ..Default::default() };
    r.keys.set("clip.split", None);
    r.layouts.push(("Mix".into(), Layout { browser: false, inspector: true, dock: true, tab: "Mixer".into(), density: "tall".into() }));
    let (back, notes) = RuneSettings::from_json(&r.to_json());
    assert_eq!(back, r);
    assert!(notes.is_empty());
    let (d, notes) = RuneSettings::from_json(&serde_json::json!({"theme": "neon", "text_size": 3.0, "keys": {"clip.split": "Primary+D"}}));
    assert_eq!(d, RuneSettings::default(), "nothing unknown is taken");
    assert_eq!(notes.len(), 3, "{notes:?}");
}

#[test]
fn preferences_open_from_their_key_keep_focus_inside_and_close_with_escape() {
    let mut rt = demo();
    primary(&mut rt, ',', false);
    assert_eq!(rt.state.prefs.open, Some(Page::Settings), "Ctrl+, (Cmd+, on macOS) opens Preferences");
    assert!(rt.find("prefs-dialog").is_some());
    for _ in 0..40 {
        rt.key(KeyEvent { key: Key::Tab, mods: Mods::default() });
        frames(&mut rt, 1);
        let f = crate::a11y_tests::focused(&rt).unwrap_or_default();
        assert!(f.starts_with("prefs-") || f.starts_with("chip-prefs-"), "Tab left the modal window: {f}");
    }
    no_violations(&rt, "preferences (demo, settings page)");
    rt.key(KeyEvent { key: Key::Escape, mods: Mods::default() });
    frames(&mut rt, 3);
    assert_eq!(rt.state.prefs.open, None, "Escape closes it");
    // Behind the window no project shortcut ran while it was open (Space never played).
    assert!(!rt.state.playing());
}

#[test]
fn a_key_is_changed_by_pressing_it_a_clash_asks_first_and_the_map_is_kept_exported_and_reset() {
    let d = temp("keys");
    let mut rt = demo();
    rt.state.prefs.file = Some(d.join("settings.json"));
    run(&mut rt, PrefsCmd::Open(Page::Shortcuts));
    no_violations(&rt, "keyboard shortcuts page");
    run(&mut rt, PrefsCmd::Capture("transport.metronome"));
    primary(&mut rt, 'd', false);
    let clash = rt.state.prefs.clash.expect("Ctrl+D is Duplicate's: the window asks first");
    assert_eq!(clash.other, "clip.duplicate");
    assert!(rt.find("prefs-clash-replace").is_some());
    let ctrl_d = Chord { primary: true, shift: false, key: ChordKey::Char('d') };
    assert_eq!(rt.state.prefs.rune.keys.chord_of("clip.duplicate"), Some(ctrl_d), "nothing changed before the answer");
    run(&mut rt, PrefsCmd::ClashReplace);
    assert_eq!(rt.state.prefs.rune.keys.chord_of("transport.metronome"), Some(ctrl_d));
    assert_eq!(rt.state.prefs.rune.keys.chord_of("clip.duplicate"), None, "Duplicate is left without a key");
    // An unbindable key says why and changes nothing.
    run(&mut rt, PrefsCmd::Capture("transport.metronome"));
    rt.key(KeyEvent { key: Key::Text("k".into()), mods: Mods { alt: true, ..Mods::default() } });
    frames(&mut rt, 2);
    assert!(rt.state.prefs.said.contains("Alt"), "{}", rt.state.prefs.said);
    rt.key(KeyEvent { key: Key::Escape, mods: Mods::default() });
    frames(&mut rt, 2);
    assert_eq!(rt.state.prefs.capture, None, "Escape cancels the capture, not the window");
    assert_eq!(rt.state.prefs.open, Some(Page::Shortcuts));
    // The new key works at once, behind the closed window, and the menu shows it.
    run(&mut rt, PrefsCmd::Close);
    let before = rt.state.engine.snapshot().metronome;
    primary(&mut rt, 'd', false);
    assert_ne!(rt.state.engine.snapshot().metronome, before, "Ctrl+D now switches the metronome");
    rt.update(|s, _| s.run(Command::OpenMenu(crate::state::MenuId::Transport)));
    frames(&mut rt, 3);
    let item = crate::a11y_tests::tree_nodes(&rt).into_iter().find(|n| n["key"] == "mi-transport.metronome").expect("the menu item");
    assert!(item.to_string().contains(&ctrl_d.label()), "the menu shows the new key: {item}");
    rt.update(|s, _| s.run(Command::CloseOverlays));
    // Kept in Rune's settings file.
    let (kept, _) = RuneSettings::load(&d.join("settings.json")).unwrap();
    assert_eq!(kept.keys, rt.state.prefs.rune.keys);
    // Export, reset, import back; a bad file is refused whole.
    let file = d.join("keys.json");
    run(&mut rt, PrefsCmd::Open(Page::Shortcuts));
    run(&mut rt, PrefsCmd::Type(Field::Path, file.display().to_string()));
    run(&mut rt, PrefsCmd::KeysExport);
    let map = rt.state.prefs.rune.keys.clone();
    run(&mut rt, PrefsCmd::ResetKeys);
    assert_eq!(rt.state.prefs.rune.keys.chord_of("clip.duplicate"), Some(ctrl_d));
    run(&mut rt, PrefsCmd::KeysImport);
    assert_eq!(rt.state.prefs.rune.keys, map, "the exported map came back");
    std::fs::write(&file, r#"{"format":"zene-rune-keys","keys":{"clip.split":"Primary+Z"}}"#).unwrap();
    run(&mut rt, PrefsCmd::KeysImport);
    assert!(rt.state.prefs.said.contains("not imported") && rt.state.prefs.said.contains("bound to both"), "{}", rt.state.prefs.said);
    assert_eq!(rt.state.prefs.rune.keys, map, "nothing changed");
    run(&mut rt, PrefsCmd::ResetKey("clip.duplicate"));
    assert_eq!(rt.state.prefs.rune.keys.chord_of("clip.duplicate"), Some(ctrl_d));
    assert_eq!(rt.state.prefs.rune.keys.chord_of("transport.metronome"), None, "the action that had the default lost it");
    assert!(rt.state.prefs.rune.keys.clashes().is_empty());
    let _ = std::fs::remove_dir_all(&d);
}

#[test]
fn high_contrast_and_the_interface_size_apply_at_once_and_are_kept() {
    let d = temp("look");
    let mut rt = demo();
    rt.state.prefs.file = Some(d.join("settings.json"));
    run(&mut rt, PrefsCmd::Open(Page::Appearance));
    no_violations(&rt, "appearance page");
    run(&mut rt, PrefsCmd::Theme(ThemeChoice::HighContrast));
    let t = rt.state.theme_now(true);
    assert_eq!((t.bg, t.text), (crate::appearance::HIGH_CONTRAST.bg, crate::appearance::HIGH_CONTRAST.text));
    run(&mut rt, PrefsCmd::TextSize(1.25));
    assert!((rt.zoom() - 1.25).abs() < 1e-4, "the window is zoomed: {}", rt.zoom());
    run(&mut rt, PrefsCmd::TextSize(3.0));
    assert!(rt.state.prefs.said.contains("not a size"), "{}", rt.state.prefs.said);
    assert!((rt.zoom() - 1.25).abs() < 1e-4, "a refused size changes nothing");
    let (kept, _) = RuneSettings::load(&d.join("settings.json")).unwrap();
    assert_eq!((kept.theme, kept.text_size), (ThemeChoice::HighContrast, 1.25));
    no_violations(&rt, "appearance page, high contrast at 125%");
    // View > Switch Theme leaves high contrast for the system/light/dark cycle.
    run(&mut rt, PrefsCmd::Close);
    rt.update(|s, _| s.run(Command::CycleTheme));
    frames(&mut rt, 2);
    assert_ne!(rt.state.prefs.rune.theme, ThemeChoice::HighContrast);
    let _ = std::fs::remove_dir_all(&d);
}

#[test]
fn layouts_full_screen_announcements_and_links() {
    let mut rt = demo();
    run(&mut rt, PrefsCmd::Open(Page::Layouts));
    no_violations(&rt, "layouts page");
    rt.update(|s, _| {
        s.show_browser = false;
        s.density = crate::state::Density::Tall;
    });
    run(&mut rt, PrefsCmd::Type(Field::Name, "Mixing".into()));
    run(&mut rt, PrefsCmd::LayoutSave);
    assert!(rt.find("prefs-layout-apply-Mixing").is_some(), "listed");
    rt.update(|s, _| {
        s.show_browser = true;
        s.density = crate::state::Density::Standard;
    });
    run(&mut rt, PrefsCmd::LayoutApply("Mixing".into()));
    assert!(!rt.state.show_browser && rt.state.density == crate::state::Density::Tall, "the layout came back");
    run(&mut rt, PrefsCmd::LayoutRemove("Mixing".into()));
    assert!(rt.state.prefs.rune.layouts.is_empty());
    run(&mut rt, PrefsCmd::ProjectLayoutSave);
    assert!(rt.state.prefs.said.contains("no file"), "the demo project has no file: {}", rt.state.prefs.said);
    run(&mut rt, PrefsCmd::FullScreen);
    assert!(rt.state.prefs.fullscreen, "the window was asked to go full screen");
    run(&mut rt, PrefsCmd::FullScreen);
    assert!(!rt.state.prefs.fullscreen);
    // Announcements: spoken and logged at All; logged, not spoken, at Off; errors only at Errors only.
    run(&mut rt, PrefsCmd::Open(Page::Access));
    run(&mut rt, PrefsCmd::SayPosition);
    let last = rt.state.prefs.log.last().cloned().unwrap();
    assert!(last.0.starts_with("Position 1.1") && last.1, "{last:?}");
    run(&mut rt, PrefsCmd::Announce(Announce::Off));
    run(&mut rt, PrefsCmd::SayPosition);
    assert!(!rt.state.prefs.log.last().unwrap().1, "Off: logged, not spoken");
    run(&mut rt, PrefsCmd::Announce(Announce::Errors));
    run(&mut rt, PrefsCmd::TextSize(7.0));
    assert!(rt.state.prefs.log.last().unwrap().1, "Errors only: a refusal is spoken");
    run(&mut rt, PrefsCmd::SayPosition);
    assert!(!rt.state.prefs.log.last().unwrap().1, "Errors only: the position is not");
    assert!(rt.find("prefs-announce-log").is_some());
    no_violations(&rt, "accessibility page");
    // The say-position key works from the window behind, the help link is recorded, never opened.
    run(&mut rt, PrefsCmd::Close);
    let n = rt.state.prefs.log.len();
    primary(&mut rt, 'y', true);
    assert_eq!(rt.state.prefs.log.len(), n + 1, "Ctrl+Shift+Y says the position");
    rt.update(|s, _| s.run(crate::command::action("help.online").unwrap().command.clone()));
    frames(&mut rt, 2);
    assert_eq!(rt.state.prefs.links_opened, vec![HELP_URL.to_string()]);
    assert!(!rt.state.prefs.open_links, "outside the binary nothing is opened in a browser");
}

#[test]
fn every_page_is_named_and_the_engine_pages_say_why_they_are_empty_in_the_demo() {
    let mut rt = demo();
    for (p, id, _) in PAGES {
        run(&mut rt, PrefsCmd::Open(*p));
        assert!(rt.find(&format!("prefs-page-{id}")).is_some());
        no_violations(&rt, id);
    }
    run(&mut rt, PrefsCmd::Open(Page::Audio));
    assert!(crate::a11y_tests::tree_nodes(&rt).iter().any(|n| n.to_string().contains("demo's simulation has none")));
    let _ = Runtime::new(App::new(), ui::view, (1100.0, 640.0), Env { system_dark: false, scale: 1.0 });
}

#[cfg(unix)]
mod unix {
    use serde_json::json;
    use zene_link::fake::project::FProject;

    use super::*;
    use crate::arrange_tests::unix::Rig;

    fn rig(page: Page) -> Rig {
        let mut r = Rig::new(FProject::with_tracks(&["Bass".to_string()], 120));
        r.settle();
        r.run(Command::Prefs(PrefsCmd::Open(page)));
        r.settle();
        r
    }

    fn p(r: &mut Rig, c: PrefsCmd) {
        r.run(Command::Prefs(c));
        r.settle();
    }

    /// Press a control of the window with the pointer, after scrolling it into view.
    fn press(r: &mut Rig, key: &str) {
        let k = key.to_string();
        r.rt.update(move |_, tx| tx.scroll_into_view(k));
        r.frames(3);
        let els = r.rt.elements();
        let e = els.iter().find(|e| e.key.as_deref() == Some(key) && !e.exiting).unwrap_or_else(|| panic!("no element {key}"));
        let v = e.visible;
        assert!(v[2] > 1.0 && v[3] > 1.0, "{key} is not on screen: {v:?}");
        let _ = r.drag((v[0] + v[2] / 2.0, v[1] + v[3] / 2.0), (0.0, 0.0), false);
        r.settle();
    }

    fn setting(r: &Rig, key: &str) -> Option<String> {
        r.fe.project().prefs.settings.get(key).cloned()
    }

    #[test]
    fn engine_settings_are_searched_by_page_set_undone_kept_as_presets_and_never_unsaved_changes() {
        let mut r = rig(Page::Settings);
        let rows = |r: &Rig| r.rt.elements().iter().filter(|e| !e.exiting && e.key.as_deref().is_some_and(|k| k.starts_with("prefs-setting-"))).count();
        assert_eq!(rows(&r), 40, "the engine's whole catalogue");
        p(&mut r, PrefsCmd::Type(Field::Search, "scroll".into()));
        assert_eq!(rows(&r), 2, "searched by the engine (settings.search)");
        p(&mut r, PrefsCmd::Type(Field::Search, String::new()));
        press(&mut r, "chip-prefs-spage-Saving");
        assert_eq!(rows(&r), 3, "the engine's Saving page");
        press(&mut r, "chip-prefs-spage-all");
        let d0 = r.fe.undo_depth();
        press(&mut r, "prefs-set-ui/smoothscroll");
        assert_eq!(r.rt.state.prefs.editing.as_deref(), Some("ui/smoothscroll"));
        r.rt.update(|s, _| s.prefs.edit = rune::TextEdit::new("1"));
        p(&mut r, PrefsCmd::Submit);
        assert_eq!(setting(&r, "ui/smoothscroll").as_deref(), Some("1"));
        assert_eq!(r.fe.undo_depth(), d0 + 1, "one engine undo step");
        press(&mut r, "chip-prefs-set-ui/smoothscroll-0");
        assert_eq!(setting(&r, "ui/smoothscroll").as_deref(), Some("0"), "the Off chip, from the engine's own 0/1 value");
        assert!(r.rt.elements().iter().any(|e| e.key.as_deref() == Some("chip-prefs-set-ui/smoothscroll-0")));
        assert!(!r.fe.modified(), "a setting is not a project change");
        let file_dirty = r.rt.state.engine.file_info().map(|f| f.modified);
        assert_eq!(file_dirty, Some(false), "closing would not ask about unsaved changes after settings");
        r.run(Command::Undo);
        r.settle();
        assert_eq!(setting(&r, "ui/smoothscroll").as_deref(), Some("1"), "Undo is the engine's journal");
        // Presets: saved from the typed name, listed from the engine, applied and removed.
        p(&mut r, PrefsCmd::Type(Field::Name, "Mine".into()));
        press(&mut r, "prefs-preset-save");
        assert!(r.rt.find("prefs-preset-apply-Mine").is_some(), "listed by settings.preset_list");
        r.run(Command::Prefs(PrefsCmd::Act { cmd: "settings.set".into(), args: json!({"key": "ui/smoothscroll", "value": "0"}), label: "Setting".into() }));
        r.settle();
        press(&mut r, "prefs-preset-apply-Mine");
        assert_eq!(setting(&r, "ui/smoothscroll").as_deref(), Some("1"), "the preset put its value back");
        press(&mut r, "prefs-preset-remove-Mine");
        assert!(r.rt.find("prefs-preset-apply-Mine").is_none());
        // Backup and refusals in the engine's words.
        let f = std::env::temp_dir().join(format!("zene-rune-w6-backup-{}.json", std::process::id()));
        p(&mut r, PrefsCmd::Type(Field::Path, f.display().to_string()));
        p(&mut r, PrefsCmd::SettingsExport);
        assert!(f.exists(), "settings.export wrote the backup");
        p(&mut r, PrefsCmd::SettingsImport);
        assert!(r.fe.requests().iter().any(|q| q["cmd"] == "settings.import"));
        r.run(Command::Prefs(PrefsCmd::Act { cmd: "settings.set".into(), args: json!({"key": "nokey", "value": "1"}), label: "Setting nokey".into() }));
        r.settle();
        assert!(r.rt.state.status.contains("not a config key"), "{}", r.rt.state.status);
        let _ = std::fs::remove_file(&f);
        names_ok(&r, "settings page (engine)");
    }

    /// The status bar's indicators: a take being recorded (REC) and a workflow being recorded,
    /// which goes out when another client stops the recording, with the Workflows panel hidden.
    #[test]
    fn the_status_bar_shows_a_take_and_a_workflow_being_recorded() {
        use std::time::{Duration, Instant};
        use zene_link::fake::record::InputSim;
        let mut p = FProject::with_tracks(&["Keys".to_string()], 120);
        p.add_track("sample", "Vox");
        p.modified = false;
        let mut r = Rig::new(p);
        r.run(Command::ShowRecord);
        r.settle();
        let wait = |r: &mut Rig, what: &str, f: &dyn Fn(&Rig) -> bool| {
            let t0 = Instant::now();
            while !f(r) {
                assert!(t0.elapsed() < Duration::from_secs(10), "timed out waiting for {what}; status {}", r.rt.state.status);
                r.frames(1);
            }
        };
        r.fe.recorder(|x| x.input = InputSim { capable: false, open: false, reason: String::new(), delivering: true });
        r.run(Command::Record(crate::record_model::RecordOp::Pair(0, 1)));
        r.settle();
        let vox = r.track("Vox").id;
        r.click(&format!("arm-{vox}"), false);
        wait(&mut r, "Vox armed", &|r| r.rt.state.engine.recording().is_some_and(|v| v.armed_track(vox).is_some()));
        assert!(r.rt.find("status-rec").is_none());
        r.run(Command::Record(crate::record_model::RecordOp::Record { at: 0 }));
        wait(&mut r, "REC", &|r| r.rt.find("status-rec").is_some());
        r.run(Command::Record(crate::record_model::RecordOp::Record { at: 0 }));
        wait(&mut r, "REC out", &|r| r.rt.find("status-rec").is_none());
        // A workflow recorded from the Workflows panel; the panel hidden; another client stops it.
        r.run(Command::Surface(crate::surface_ui::SurfaceCmd::Show(crate::state::DockTab::Workflows)));
        r.settle();
        r.run(Command::Surface(crate::surface_ui::SurfaceCmd::Action("workflow.record_start".into(), json!({"name": "Rough mix"}), "Record".into())));
        wait(&mut r, "the workflow indicator", &|r| r.rt.find("status-workflow-rec").is_some());
        r.run(Command::ShowMixer);
        r.settle();
        assert!(r.rt.find("status-workflow-rec").is_some(), "it stays with the panel hidden");
        r.fe.apply("workflow.record_stop", json!({})).unwrap();
        wait(&mut r, "the workflow indicator out", &|r| r.rt.find("status-workflow-rec").is_none());
        names_ok(&r, "status indicators");
    }

    fn names_ok(r: &Rig, stage: &str) {
        let v = crate::a11y_tests::violations(&r.rt, stage);
        assert!(v.is_empty(), "{v:#?}");
    }

    #[test]
    fn devices_are_kept_for_the_next_start_lists_are_read_only_and_nothing_is_read_when_closed() {
        let mut r = rig(Page::Audio);
        names_ok(&r, "audio page");
        let tree = crate::a11y_tests::tree_nodes(&r.rt).iter().map(|n| n.to_string()).collect::<String>();
        assert!(tree.contains("Running on: Dummy"), "the running device");
        assert!(tree.contains("Midi Through"), "the MIDI ports, listed");
        press(&mut r, "chip-prefs-audio-PulseAudio");
        assert_eq!(r.fe.recorder(|x| (x.configured.clone(), x.device.clone())), ("PulseAudio".to_string(), "Dummy (no sound output)".to_string()), "kept for the next start, the running device unchanged");
        let d0 = r.fe.undo_depth();
        let tree = crate::a11y_tests::tree_nodes(&r.rt).iter().map(|n| n.to_string()).collect::<String>();
        assert!(tree.contains("Running on: Dummy (no sound output). Configured for the engine's next start: PulseAudio"), "the engine's answer after the choice");
        press(&mut r, "chip-prefs-reconnect");
        assert!(r.fe.requests().iter().any(|q| q["cmd"] == "midi.reconnect_arm" && q["args"]["enabled"] == false));
        assert_eq!(r.fe.undo_depth(), d0, "reconnect is no undo step");
        press(&mut r, "chip-prefs-feedback");
        assert!(r.fe.project().prefs.feedback);
        assert!(!r.fe.requests().iter().any(|q| q["cmd"].as_str().is_some_and(|c| c == "midi.reconnect_set" || c == "audio.test_tone")), "no port is connected, no tone played");
        p(&mut r, PrefsCmd::Close);
        let n = r.fe.count("audio.device_list");
        r.frames(30);
        assert_eq!(r.fe.count("audio.device_list"), n, "nothing is read while the window is closed");
    }

    #[test]
    fn privacy_updates_and_help_show_the_engine_and_never_reach_the_network() {
        let mut r = Rig::new(FProject::with_tracks(&["Bass".to_string()], 120));
        r.fe.prefs_rt(|x| x.report = true);
        r.settle();
        p(&mut r, PrefsCmd::Open(Page::Privacy));
        names_ok(&r, "privacy page");
        press(&mut r, "prefs-crash-ack");
        assert!(r.rt.state.status.contains("ALREADY acknowledged"), "the engine offered it at start: {}", r.rt.state.status);
        press(&mut r, "prefs-crash-discard");
        assert!(!r.fe.prefs_rt(|x| x.report), "discarded");
        assert!(r.rt.find("prefs-crash-discard").is_none(), "the page shows no report now");
        let d0 = r.fe.undo_depth();
        press(&mut r, "chip-prefs-crash");
        assert!(r.fe.requests().iter().any(|q| q["cmd"] == "crash.disable"));
        press(&mut r, "chip-prefs-safeskip");
        press(&mut r, "prefs-safestart-ack");
        assert!(r.rt.state.status.contains("did not start safe"), "refused in the engine's words: {}", r.rt.state.status);
        press(&mut r, "prefs-safestart-clear");
        assert!(r.fe.requests().iter().any(|q| q["cmd"] == "safestart.clear"));
        assert_eq!(r.fe.undo_depth(), d0, "the crash reporter and safe start make no undo step");
        assert!(r.rt.state.engine.history().is_none_or(|h| h.undo_label.as_deref().is_none_or(|l| !l.contains("Crash"))), "and Undo is not named after them");
        p(&mut r, PrefsCmd::Open(Page::Updates));
        names_ok(&r, "updates page");
        press(&mut r, "prefs-update-run");
        assert!(r.rt.state.status.contains("update checks are off"), "refused in the engine's words: {}", r.rt.state.status);
        press(&mut r, "chip-prefs-update-pre");
        assert!(r.fe.project().prefs.prereleases);
        assert_ne!(r.fe.project().prefs.updates, Some(true), "checks stay off: no request is ever allowed by the tests");
        p(&mut r, PrefsCmd::Open(Page::Help));
        names_ok(&r, "help page");
        let tree = crate::a11y_tests::tree_nodes(&r.rt).iter().map(|n| n.to_string()).collect::<String>();
        assert!(tree.contains("Zene Studio fake-1"), "the engine's version");
        assert!(tree.contains("Your first beat"), "the tours listed");
        p(&mut r, PrefsCmd::Type(Field::Ask, "how do I record".into()));
        press(&mut r, "prefs-ask-go");
        assert!(r.rt.find("prefs-answer-0").is_some(), "app.ask's answers");
        press(&mut r, "prefs-online-help");
        assert_eq!(r.rt.state.prefs.links_opened, vec![HELP_URL.to_string()], "recorded; the tests open nothing");
        press(&mut r, "prefs-answer-open-1");
        assert_eq!(r.rt.state.prefs.open, None, "the window closes to show the command's form");
        assert!(r.fe.requests().iter().any(|q| q["cmd"] == "control.commands_list"), "a command answer opens its form (the catalogue)");
    }
}

/// Q050-516's open keyboard items: Enter presses a focused button; Shift+arrows step a focused
/// fader by 0.1 dB and a pan by 1 (plain arrows stay 1 dB and 5).
#[test]
fn enter_presses_a_focused_button_and_shift_arrows_are_fine_steps_on_faders_and_pans() {
    let mut rt = demo();
    let tempo = rt.state.project.tempo;
    rt.update(|_, tx| tx.focus("tempo-up", true));
    frames(&mut rt, 2);
    rt.key(KeyEvent { key: Key::Enter, mods: Mods::default() });
    frames(&mut rt, 3);
    assert!(rt.state.project.tempo > tempo, "Enter pressed the focused Tempo up button");
    rt.update(|s, _| {
        s.show_dock = true;
        s.dock_tab = crate::state::DockTab::Mixer;
    });
    frames(&mut rt, 3);
    let id = rt.state.project.tracks.iter().find(|t| t.kind == crate::model::TrackKind::Instrument).map(|t| t.id).unwrap();
    let db = rt.state.project.track(id).unwrap().volume_db;
    rt.update(move |_, tx| tx.focus(format!("fader-{id}"), true));
    frames(&mut rt, 2);
    rt.key(KeyEvent { key: Key::Up, mods: Mods { shift: true, ..Mods::default() } });
    frames(&mut rt, 2);
    let fine = rt.state.project.track(id).unwrap().volume_db;
    assert!((fine - db - 0.1).abs() < 1e-3, "Shift+Up: 0.1 dB ({db} -> {fine})");
    rt.key(KeyEvent { key: Key::Up, mods: Mods::default() });
    frames(&mut rt, 2);
    assert!((rt.state.project.track(id).unwrap().volume_db - fine - 1.0).abs() < 1e-3, "Up: still 1 dB");
    let pan = rt.state.project.track(id).unwrap().pan;
    rt.update(move |_, tx| tx.focus(format!("pan-{id}"), true));
    frames(&mut rt, 2);
    rt.key(KeyEvent { key: Key::Left, mods: Mods { shift: true, ..Mods::default() } });
    frames(&mut rt, 2);
    assert!((rt.state.project.track(id).unwrap().pan - (pan - 0.01)).abs() < 1e-4, "Shift+Left: one step of 100 on the pan");
    assert!(rt.state.sel_notes.is_empty(), "the selection was not nudged instead");
}
