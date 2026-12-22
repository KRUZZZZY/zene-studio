//! The Studio tab's later pieces (wave 3, W12), headless against the in-process fake engine: the
//! articulation map editor, Preferences > Colours (the user's own theme colours, drawn by Rune at
//! once), Auto-Warp Dropped Loops, the launcher and peak announcements as they happen, and that every
//! Studio view fits the minimum window with every control named and reached by Tab.

use serde_json::json;
use zene_link::fake::project::FProject;

use crate::arrange_tests::on_engine::{Rig, arrangement};
use crate::command::Command;
use crate::prefs::{Page, TEXT_SIZES, ThemeChoice};
use crate::prefs_cmd::PrefsCmd;
use crate::studio::{StudioCmd, VIEWS, View};
use crate::studio_tests::{answered, choose, lbl, names_ok, press, rig, set};

fn act(r: &mut Rig, a: &str, arg: &str) {
    r.run(Command::Studio(StudioCmd::Do(a.into(), arg.into())));
    r.settle();
}

fn said(r: &Rig, what: &str) -> bool {
    r.rt.state.prefs.log.iter().any(|(t, _)| t.contains(what))
}

#[test]
fn the_articulation_map_is_edited_whole_with_from_and_refused_as_the_qt_editor_refuses() {
    let mut r = rig(View::Artic);
    assert!(r.rt.find("ar-none").is_some(), "no instrument track selected: the view says so");
    let bass = r.track("Bass").id;
    r.run(Command::SelectTrack(bass));
    r.settle();
    let id = format!("trk-{bass}");
    let map = |r: &Rig| r.fe.project().arr.extra.articulations.get(&id).cloned().unwrap_or_default();
    let last = |r: &Rig| r.fe.requests().into_iter().rfind(|q| q["cmd"] == "track.articulations_set").map(|q| q["args"].clone()).unwrap();
    // New (named, then a free name), each one engine step.
    let d0 = r.fe.undo_depth();
    set(&mut r, "ar.name", "Legato");
    press(&mut r, "ar-new");
    answered(&mut r, "artic").unwrap();
    press(&mut r, "ar-new");
    answered(&mut r, "artic").unwrap();
    r.settle();
    assert_eq!(map(&r), vec![json!({"name": "Legato"}), json!({"name": "Articulation 2"})]);
    assert_eq!(last(&r)["from"], json!([1, 0]), "the new entry is 0, the kept one its old place");
    assert_eq!(r.fe.undo_depth() - d0, 2);
    // A name already taken, a number outside 0..127 and a value with no controller are refused unsent.
    let n = r.fe.count("track.articulations_set");
    set(&mut r, "ar.name", "legato");
    act(&mut r, "ar.new", "");
    assert!(r.rt.state.status.contains("already an articulation called"), "{}", r.rt.state.status);
    set(&mut r, "ar.name", "");
    for (key, text, why) in [("ar.0.program", "200", "0 to 127"), ("ar.0.value", "5", "Choose a controller first"), ("ar.1.name", " ", "needs a name"), ("ar.1.name", "Legato", "already an articulation")] {
        set(&mut r, key, text);
        act(&mut r, "ar.cell", key);
        assert!(r.rt.state.status.contains(why), "{key}: {}", r.rt.state.status);
    }
    assert_eq!(r.fe.count("track.articulations_set"), n, "nothing was sent for a refusal");
    // Cells: a keyswitch by key name, a controller and its value; a blank controller drops the value.
    for (key, text) in [("ar.0.keyswitch", "C1"), ("ar.1.controller", "32"), ("ar.1.value", "5"), ("ar.1.program", "3")] {
        set(&mut r, key, text);
        act(&mut r, "ar.cell", key);
        answered(&mut r, "artic").unwrap();
        r.settle();
    }
    assert_eq!(map(&r), vec![json!({"name": "Legato", "keyswitch": 24}), json!({"name": "Articulation 2", "controller": 32, "value": 5, "program": 3})]);
    assert!(lbl(&r, "ar-0-keyswitch").is_some_and(|l| l.contains("24 C1")), "{:?}", lbl(&r, "ar-0-keyswitch"));
    // Typing into a cell and Enter sends it (the field's own path).
    r.run(Command::Studio(StudioCmd::Edit(Some(("ar.1.name".into(), "Articulation 2".into())))));
    r.rt.update(|s, _| s.studio.edit = rune::TextEdit::new("Staccato"));
    r.run(Command::Studio(StudioCmd::Submit("ar.1.name".into())));
    answered(&mut r, "artic").unwrap();
    r.settle();
    assert_eq!(map(&r)[1]["name"], "Staccato");
    // Duplicate, move and remove carry `from`, so the engine moves the notes with their articulation.
    press(&mut r, "ar-dup-0");
    answered(&mut r, "artic").unwrap();
    r.settle();
    assert_eq!(last(&r)["from"], json!([1, 0, 2]));
    assert_eq!(map(&r)[1]["name"], "Legato copy");
    press(&mut r, "ar-down-0");
    answered(&mut r, "artic").unwrap();
    r.settle();
    assert_eq!(last(&r)["from"], json!([2, 1, 3]));
    press(&mut r, "ar-remove-0");
    answered(&mut r, "artic").unwrap();
    r.settle();
    assert_eq!(last(&r)["from"], json!([2, 3]));
    assert_eq!(map(&r).iter().map(|x| x["name"].as_str().unwrap().to_string()).collect::<Vec<_>>(), ["Legato", "Staccato"]);
    act(&mut r, "ar.up", "0");
    assert!(r.rt.state.status.contains("already the first"), "{}", r.rt.state.status);
    // Undo is the engine's: the removed entry is back.
    r.run(Command::Undo);
    r.settle();
    assert_eq!(map(&r).len(), 3);
    names_ok(&r, "articulations");
}

#[test]
fn theme_colours_are_the_engines_and_rune_draws_the_overrides_at_once() {
    let mut r = rig(View::Live);
    r.run(Command::Prefs(PrefsCmd::Theme(ThemeChoice::Dark)));
    r.run(Command::Prefs(PrefsCmd::Open(Page::Colours)));
    r.settle();
    assert!(r.rt.find("th-row-accent").is_some() && r.rt.find("th-row-warning").is_some(), "every role of theme.get is listed");
    let own = *crate::theme::DARK;
    assert_eq!(r.rt.state.theme_now(true).accent, own.accent, "no override: Rune's own palette");
    // A colour that breaks contrast is refused in the engine's words; nothing changes.
    set(&mut r, "th.text", "#202020");
    act(&mut r, "th.set", "th.text");
    let why = answered(&mut r, "theme").unwrap_err();
    assert!(why.contains("below WCAG AA contrast") && why.contains("text on panel"), "{why}");
    assert!(r.fe.project().w12.theme.is_empty());
    // A colour of the user's: one engine step, listed as theirs, and drawn by Rune at once.
    let d0 = r.fe.undo_depth();
    set(&mut r, "th.accent", "#2fd0c0");
    act(&mut r, "th.set", "th.accent");
    answered(&mut r, "theme").unwrap();
    r.frames(5);
    r.settle();
    assert_eq!(r.fe.project().w12.theme.get("accent").map(String::as_str), Some("#2fd0c0"));
    assert_eq!(r.fe.undo_depth() - d0, 1);
    assert_eq!(r.rt.state.theme_now(true).accent, crate::theme::rgb(0x2fd0c0));
    assert!(lbl(&r, "th-row-accent").is_some_and(|l| l.contains("#2fd0c0, yours") && l.contains("drawn by Rune")));
    assert!(lbl(&r, "th-row-warning").is_some_and(|l| l.contains("the Qt window's only")));
    // High contrast keeps its own colours.
    r.run(Command::Prefs(PrefsCmd::Theme(ThemeChoice::HighContrast)));
    assert_eq!(r.rt.state.theme_now(true).accent, crate::appearance::HIGH_CONTRAST.accent);
    r.run(Command::Prefs(PrefsCmd::Theme(ThemeChoice::Dark)));
    // Allow Low Contrast sends the same refused colour with the engine's own switch.
    press(&mut r, "th-low");
    set(&mut r, "th.text", "#202020");
    act(&mut r, "th.set", "th.text");
    answered(&mut r, "theme").unwrap();
    let q = r.fe.requests().into_iter().rfind(|q| q["cmd"] == "theme.set_token").unwrap();
    assert_eq!(q["args"]["allow_low_contrast"], true);
    press(&mut r, "th-low");
    // The palette's own colour back for one role; export, reset, import, Undo.
    r.frames(5);
    r.settle();
    press(&mut r, "th-own-text");
    answered(&mut r, "theme").unwrap();
    assert!(!r.fe.project().w12.theme.contains_key("text"));
    set(&mut r, "th.file", "theme.json");
    act(&mut r, "th.export", "");
    assert!(r.rt.state.status.contains("not a full path"), "{}", r.rt.state.status);
    let f = std::env::temp_dir().join(format!("zr-w12-theme-{}.json", std::process::id()));
    set(&mut r, "th.file", &f.display().to_string());
    press(&mut r, "th-export");
    answered(&mut r, "theme").unwrap();
    assert!(std::fs::read_to_string(&f).unwrap().contains("#2fd0c0"));
    press(&mut r, "th-reset");
    answered(&mut r, "theme").unwrap();
    r.frames(5);
    r.settle();
    assert!(r.fe.project().w12.theme.is_empty());
    assert_eq!(r.rt.state.theme_now(true).accent, own.accent, "Reset All: Rune's own accent again");
    press(&mut r, "th-import-replace");
    answered(&mut r, "theme").unwrap();
    assert_eq!(r.fe.project().w12.theme.get("accent").map(String::as_str), Some("#2fd0c0"));
    r.run(Command::Undo);
    r.settle();
    assert!(r.fe.project().w12.theme.is_empty(), "Undo is the engine's");
    names_ok(&r, "colours");
    let _ = std::fs::remove_file(&f);
}

#[test]
fn auto_warp_dropped_loops_is_the_engines_remembered_preference() {
    let mut r = rig(View::Live);
    r.run(Command::Prefs(PrefsCmd::Open(Page::Folders)));
    r.settle();
    assert!(lbl(&r, "loopwarp").is_some_and(|l| l.ends_with(": off")), "absent means keep_unstretched: {:?}", lbl(&r, "loopwarp"));
    let d0 = r.fe.undo_depth();
    press(&mut r, "loopwarp");
    answered(&mut r, "import").unwrap();
    r.frames(5);
    r.settle();
    assert_eq!(r.fe.project().prefs.settings.get("import/loopwarp").map(String::as_str), Some("follow_project"));
    assert_eq!(r.fe.undo_depth() - d0, 1);
    assert!(lbl(&r, "loopwarp").is_some_and(|l| l.ends_with(": on")));
    press(&mut r, "loopwarp");
    answered(&mut r, "import").unwrap();
    assert_eq!(r.fe.project().prefs.settings.get("import/loopwarp").map(String::as_str), Some("keep_unstretched"));
    assert!(lbl(&r, "path-paths-workingdir").is_some_and(|l| l.starts_with("Zene Studio working directory: ")), "the Qt Paths entries are shown");
    names_ok(&r, "folders and import");
}

#[test]
fn launcher_changes_and_a_peak_crossing_are_said_as_they_happen() {
    let mut p = arrangement();
    let keys = p.tracks.iter().find(|t| t.name == "Keys").unwrap().id.clone();
    let c = p.edit("clip.add", &json!({"track": keys, "position": 192, "length": 1920, "name": "long"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
    p.edit("note.add_many", &json!({"clip": c, "notes": [{"key": 60, "position": 0, "length": 1900}]})).unwrap();
    p.edit("session.set_grid", &json!({"scenes": 2, "tracks": 2})).unwrap();
    for t in 0..2 {
        p.edit("session.set_slot", &json!({"track": t, "scene": 0, "type": "midi", "pattern": 0})).unwrap();
    }
    p.edit("session.set_slot", &json!({"track": 0, "scene": 1, "type": "midi", "pattern": 0})).unwrap();
    let mut r = Rig::new(p);
    r.settle();
    r.run(Command::Tools(crate::tools_ui::TCmd::Show(crate::tools_ui::Panel::Launcher)));
    r.settle();
    r.frames(3);
    assert!(r.rt.state.prefs.log.is_empty(), "the first read only seeds: {:?}", r.rt.state.prefs.log);
    let ask = |r: &mut Rig, cmd: &'static str, args: serde_json::Value| {
        r.run(Command::Tools(crate::tools_ui::TCmd::Ask(crate::tools::ToolAsk::Do { cmd, args, refresh: vec![crate::tools::ToolKey::Session] }, None)));
        r.settle();
        r.frames(3);
    };
    ask(&mut r, "session.launch_scene", json!({"scene": 0}));
    assert!(said(&r, "Scene 1 playing"), "two cells of one scene are the scene: {:?}", r.rt.state.prefs.log);
    ask(&mut r, "session.launch_slot", json!({"track": 0, "scene": 1}));
    assert!(said(&r, ", scene 2: ") && said(&r, " playing"), "{:?}", r.rt.state.prefs.log);
    ask(&mut r, "session.stop_all", json!({}));
    assert!(said(&r, " stopped"), "{:?}", r.rt.state.prefs.log);
    // The peak watch, at a threshold the fake's sounding master (0.25) is over: said once per rise.
    r.run(Command::Studio(StudioCmd::Show(Some(View::Live))));
    r.settle();
    r.run(Command::Studio(StudioCmd::Run { sec: "watch".into(), cmd: "meter.set_peak_watch".into(), args: json!({"enabled": true, "threshold_dbfs": -30.0}), label: "Peak Watch".into() }));
    answered(&mut r, "watch").unwrap();
    r.settle();
    r.run(Command::Seek(192));
    r.run(Command::Play);
    let mut n = 0;
    for _ in 0..400 {
        r.frames(1);
        n = r.rt.state.prefs.log.iter().filter(|(t, _)| t.starts_with("Master peak ") && t.ends_with("crossed the -30.0 dBFS threshold.")).count();
        if n > 0 {
            break;
        }
    }
    r.frames(20);
    let again = r.rt.state.prefs.log.iter().filter(|(t, _)| t.starts_with("Master peak ")).count();
    r.run(Command::Stop);
    r.settle();
    assert_eq!((n, again), (1, 1), "said once while the level stays over: {:?}", r.rt.state.prefs.log);
}

#[test]
fn every_studio_view_fits_the_minimum_window_names_its_controls_and_tab_reaches_them() {
    const MIN: (f32, f32) = (1100.0, 640.0);
    let names: Vec<String> = ["Bass", "Keys"].iter().map(|s| s.to_string()).collect();
    let mut r = Rig::new(FProject::with_tracks(&names, 120));
    r.settle();
    r.rt = {
        let app = std::mem::replace(&mut r.rt.state, crate::state::App::new());
        let mut rt = rune::Runtime::new(app, crate::ui::view, MIN, rune::Env { system_dark: true, scale: 1.0 });
        rt.on_key = Some(crate::on_key);
        rt.poll = Some(crate::poll);
        rt
    };
    r.settle();
    let bass = r.track("Bass").id;
    r.run(Command::SelectTrack(bass));
    for z in TEXT_SIZES {
        r.run(Command::Prefs(PrefsCmd::Theme(ThemeChoice::HighContrast)));
        r.run(Command::Prefs(PrefsCmd::TextSize(*z)));
        r.run(Command::Prefs(PrefsCmd::Close));
        for (v, id, _) in VIEWS {
            r.run(Command::Studio(StudioCmd::Show(Some(*v))));
            r.settle();
            r.frames(3);
            let (w, h) = (MIN.0 / z + 1.0, MIN.1 / z + 1.0);
            let bad: Vec<String> = r.rt.elements().iter().filter(|e| !e.exiting && e.visible[2] > 0.5 && e.visible[3] > 0.5)
                .filter(|e| { let v = e.visible; v[0] < -1.0 || v[1] < -1.0 || v[0] + v[2] > w || v[1] + v[3] > h })
                .take(6).map(|e| format!("{:?} {:?} {:?}", e.key, e.label, e.visible)).collect();
            assert!(bad.is_empty(), "Studio {id} at {}%: drawn outside the window: {bad:#?}", (z * 100.0).round());
            names_ok(&r, id);
            let rep = crate::audit::check(&r.rt.accessibility_json());
            assert_eq!((rep.nameless, rep.roleless, rep.stateless, rep.unreachable), (0, 0, 0, 0), "Studio {id}: {:#?}", rep.findings);
        }
    }
    choose(&mut r, "lc.hook", "bar");
}

#[test]
fn a_newer_release_is_shown_with_its_notes_and_download_page_and_nothing_is_opened() {
    let names: Vec<String> = ["Bass"].iter().map(|s| s.to_string()).collect();
    let mut p = FProject::with_tracks(&names, 120);
    p.w12.update_result = Some(json!({"state": "newer", "version": "0.5.0", "title": "Zene Studio 0.5.0", "notes": "Rune is the interface.", "url": "https://zenestudio.org/download", "reason": ""}));
    let mut r = Rig::new(p);
    r.settle();
    r.run(Command::Prefs(PrefsCmd::Open(Page::Updates)));
    r.settle();
    assert!(r.rt.find("prefs-update-notes").is_none() && r.rt.find("prefs-update-page").is_none(), "checks are off: no result, no request");
    assert_eq!(r.fe.count("app.update_check_run"), 0);
    r.fe.apply("app.update_check_set", json!({"enabled": true})).unwrap();
    r.frames(10);
    r.settle();
    assert_eq!(lbl(&r, "prefs-update-notes").as_deref(), Some("Zene Studio 0.5.0: Rune is the interface."));
    assert!(lbl(&r, "prefs-update-page").is_some_and(|l| l.contains("https://zenestudio.org/download")));
    press(&mut r, "prefs-update-page");
    assert_eq!(r.rt.state.status, "Opening https://zenestudio.org/download in the system browser", "the page is asked for");
    assert!(!r.rt.state.prefs.open_links, "and outside the binary nothing opens a browser");
    names_ok(&r, "updates");
}

/// `a11y-canvas`: the drawn editors (the timeline, the piano roll, the arrangement panel's lanes, the
/// launcher grid, the step grid, take lanes, the sample editor) checked with the accessibility check
/// itself on a project with clips and notes: every drawn item that takes a click has a name, a role
/// that says what it is, and is reached by Tab.
#[test]
fn the_drawn_editors_pass_the_accessibility_check() {
    use crate::state::DockTab;
    use crate::tools_ui::Panel;
    let mut p = arrangement();
    p.edit("session.set_grid", &json!({"scenes": 2, "tracks": 2})).unwrap();
    p.edit("session.set_slot", &json!({"track": 0, "scene": 0, "type": "midi", "pattern": 0})).unwrap();
    p.edit("transport.tempo_map_add", &json!({"tick": 192, "bpm": 140})).unwrap();
    let mut r = Rig::new(p);
    r.settle();
    let riff = r.clip_at("Keys", 0).id;
    r.run(Command::SelectClip(riff, false));
    r.run(Command::OpenPianoRoll(riff));
    r.settle();
    let mut report = Vec::new();
    for tab in [DockTab::PianoRoll, DockTab::Arrange, DockTab::W4(Panel::Launcher), DockTab::W4(Panel::Steps), DockTab::W4(Panel::Takes), DockTab::W4(Panel::Sample), DockTab::Mixer] {
        r.rt.update(move |s, _| {
            s.show_dock = true;
            s.dock_tab = tab;
        });
        r.settle();
        r.frames(3);
        let rep = crate::audit::check(&r.rt.accessibility_json());
        assert!(rep.controls > 30, "{tab:?}: {}", rep.summary());
        // The drawn items themselves are nodes a screen reader lists and the keyboard focuses.
        let tree = r.rt.accessibility_json();
        let mut all = Vec::new();
        crate::arrange_tests::on_engine::collect(&tree, &mut all);
        let node = |key: &str| all.iter().find(|n| n["key"] == key && n["actions"].as_array().is_some_and(|a| a.iter().any(|x| x == "focus"))).and_then(|n| n["name"].as_str()).map(String::from);
        assert_eq!(node(&format!("clip-{riff}")).as_deref(), Some("MIDI clip riff, on Keys, bar 1 beat 1, 1 bar, selected"), "{tab:?}: a timeline clip");
        let own: &[(&str, &str)] = match tab {
            DockTab::PianoRoll => &[("note-8", "Note C4 at bar 1 beat 1"), ("note-9", "Note E4 at bar 1 beat 3")],
            DockTab::Arrange => &[("tempo-pt-0", "Tempo event at 2.1.000: 140 bpm")],
            DockTab::W4(Panel::Launcher) => &[("cell-0-0", "Cell column 1 scene 1: Pattern 0")],
            _ => &[],
        };
        for (key, name) in own {
            assert_eq!(node(key).as_deref(), Some(*name), "{tab:?}: {key}");
        }
        if rep.nameless + rep.roleless + rep.stateless + rep.unreachable > 0 {
            report.push(format!("{tab:?}: {} {:#?}", rep.summary(), rep.findings.iter().take(8).collect::<Vec<_>>()));
        }
    }
    assert!(report.is_empty(), "{report:#?}");
}
