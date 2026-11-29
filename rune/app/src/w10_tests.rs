//! The shell lane (wave 3, W10). Rune's own parts (the manual, context help, views, floating panels,
//! the clock, the tool menu) on the demo app, so they run on every platform; the engine's parts (time
//! format, `ui/*` keys, the task indicator, the track manager, the undo history's memory and saving,
//! the record time left) against the in-process fake engine, whose answers copy the real engine's
//! (measured: `~/.cache/zene-tmp/rune-w10/probe/`). The real-engine walk is `real_w10_tests.rs`.

use rune::{Key, KeyEvent, Mods, Runtime};

use crate::command::Command;
use crate::state::*;
use crate::w10::{Tab, View, W10Cmd};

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

fn run(rt: &mut Runtime<App>, c: W10Cmd) {
    rt.update(move |s, _| s.run(Command::W10(c)));
    frames(rt, 3);
}

fn key(rt: &mut Runtime<App>, k: Key, shift: bool) {
    rt.key(KeyEvent { key: k, mods: Mods { shift, ..Mods::default() } });
    frames(rt, 3);
}

fn primary(rt: &mut Runtime<App>, c: char) {
    let mac = cfg!(target_os = "macos");
    rt.key(KeyEvent { key: Key::Command(c), mods: Mods { cmd: true, ctrl: !mac, logo: mac, ..Mods::default() } });
    frames(rt, 3);
}

fn has(rt: &Runtime<App>, key: &str) -> bool {
    rt.elements().iter().any(|e| !e.exiting && e.key.as_deref() == Some(key))
}

fn click(rt: &mut Runtime<App>, key: &str) {
    let k = key.to_string();
    rt.update(move |_, tx| tx.scroll_into_view(k));
    frames(rt, 3);
    let (x, y) = rt.find(key).unwrap_or_else(|| panic!("no element {key}"));
    rt.pointer_move(x, y);
    rt.pointer_down(x, y);
    frames(rt, 1);
    rt.pointer_up(x, y);
    frames(rt, 3);
}

#[test]
fn the_manual_is_browsable_by_section_found_in_and_follows_its_links() {
    let mut rt = demo();
    let help = crate::command::action("help.manual").expect("Help > Manual");
    assert_eq!(help.menu, MenuId::Help);
    rt.update(|s, _| s.run(help.command.clone()));
    frames(&mut rt, 3);
    assert_eq!(rt.state.dock_tab, DockTab::W10(Tab::Manual));
    for id in ["quickstart", "window", "arrange", "mix", "access", "task-first-beat"] {
        assert!(has(&rt, &format!("manual-sec-{id}")), "section {id} listed");
    }
    // Quick start: its six guides open from the section and from Help > Quick Start Guides.
    let qs = crate::command::action("help.quickstart").unwrap().command.clone();
    rt.update(move |s, _| s.run(qs));
    frames(&mut rt, 3);
    assert_eq!(rt.state.w10.section, "quickstart");
    click(&mut rt, "manual-guide-task-edit-notes");
    assert_eq!(rt.state.w10.section, "task-edit-notes");
    assert!(rt.elements().iter().any(|e| e.label.as_deref().is_some_and(|l| l.starts_with("1. Open a MIDI clip"))), "the guide's numbered steps");
    // A link inside the manual goes to its section.
    click(&mut rt, "manual-link-3-0");
    assert_eq!(rt.state.w10.section, "notes", "Reference: Editing notes");
    // Find: Enter next, Shift+Enter previous, wrapping round; a miss is said.
    rt.update(|s, _| s.w10.find = rune::TextEdit::new("loop"));
    run(&mut rt, W10Cmd::Find(false));
    let first = (rt.state.w10.section.clone(), rt.state.w10.block);
    run(&mut rt, W10Cmd::Find(false));
    run(&mut rt, W10Cmd::Find(true));
    assert_eq!((rt.state.w10.section.clone(), rt.state.w10.block), first, "previous comes back");
    assert!(rt.state.status.starts_with("Match "), "{}", rt.state.status);
    rt.update(|s, _| s.w10.find = rune::TextEdit::new("zzzz-nowhere"));
    run(&mut rt, W10Cmd::Find(false));
    assert!(rt.state.status.contains("Not in the manual"));
    // Access: the accessibility blocker form is reached from Help > Report an Accessibility Blocker.
    let acc = crate::command::action("help.access_report").unwrap().command.clone();
    rt.update(move |s, _| s.run(acc));
    frames(&mut rt, 3);
    assert_eq!(rt.state.w10.section, "access");
    let link = rt.elements().iter().filter(|e| !e.exiting).filter_map(|e| e.key.clone()).find(|k| k.starts_with("manual-link-") && rt.elements().iter().any(|x| x.key.as_deref() == Some(k) && x.label.as_deref().is_some_and(|l| l.contains("blocker form"))))
        .expect("the blocker form's link");
    click(&mut rt, &link);
    assert!(rt.state.prefs.links_opened.iter().any(|u| u.contains("accessibility-report")), "{:?}", rt.state.prefs.links_opened);
    let v = crate::a11y_tests::violations(&rt, "the manual");
    assert!(v.is_empty(), "{v:#?}");
}

#[test]
fn f1_and_whats_this_describe_a_control_and_open_its_manual_section() {
    let mut rt = demo();
    rt.update(|_, tx| tx.focus("metronome", true));
    frames(&mut rt, 2);
    key(&mut rt, Key::Function(1), false);
    let h = rt.state.w10.context.clone().expect("Help for This");
    assert_eq!(h.name, "Metronome");
    assert!(h.runs.as_deref().is_some_and(|r| r.contains("transport.metronome")), "{h:?}");
    assert_eq!(h.shortcut.as_deref(), Some("K"));
    assert_eq!(rt.state.w10.section, "record", "the manual at the control's section");
    assert!(has(&rt, "manual-context"));
    // Shift+F1, then a click on a control: its description, nothing pressed.
    key(&mut rt, Key::Function(1), true);
    assert!(rt.state.w10.whats_this);
    let playing = rt.state.playing();
    click(&mut rt, "play");
    assert!(!rt.state.w10.whats_this, "one click ends the mode");
    assert_eq!(rt.state.w10.context.as_ref().map(|h| h.name.as_str()), Some("Play / Stop"));
    assert_eq!(rt.state.playing(), playing, "the click described Play; it did not press it");
    // A menu item names its action.
    let h = crate::w10::describe(&rt.state, "mi-file.save").unwrap();
    assert!(h.runs.unwrap().contains("file.save") && h.topic == "projects");
    key(&mut rt, Key::Function(1), true);
    key(&mut rt, Key::Escape, false);
    assert!(!rt.state.w10.whats_this, "Escape leaves What's This?");
}

#[test]
fn the_three_views_keep_their_panels_and_a_panel_floats_and_docks_again() {
    let mut rt = demo();
    rt.update(|s, _| {
        s.show_dock = true;
        s.dock_tab = DockTab::Record;
    });
    frames(&mut rt, 2);
    primary(&mut rt, '2');
    assert_eq!(rt.state.w10.view, View::Mix);
    assert_eq!((rt.state.dock_tab, rt.state.show_dock), (DockTab::Mixer, true));
    assert!(!has(&rt, "lanes") && !rt.state.show_browser, "the mixer is the main panel; unpinned side panels give way");
    primary(&mut rt, '3');
    assert_eq!((rt.state.w10.view, rt.state.dock_tab), (View::Edit, DockTab::PianoRoll));
    run(&mut rt, W10Cmd::Pin(true));
    assert!(rt.state.show_browser, "a pinned browser opens in this view");
    primary(&mut rt, '1');
    assert_eq!((rt.state.w10.view, rt.state.dock_tab, rt.state.show_browser), (View::Arrange, DockTab::Record, true), "Arrange keeps its own dock tab");
    let mix = crate::command::action("view.mix").unwrap();
    assert_eq!(mix.menu, MenuId::View);
    rt.update(|s, _| s.run(Command::W10(W10Cmd::SetView(View::Mix))));
    frames(&mut rt, 3);
    assert_eq!(rt.state.w10.view, View::Mix, "View > Mix View");
    primary(&mut rt, '1');
    // Float or Dock Panel: the open panel floats, is moved by its title bar, and docks again.
    rt.update(|s, _| s.dock_tab = DockTab::W10(Tab::Clock));
    frames(&mut rt, 2);
    run(&mut rt, W10Cmd::Float);
    assert_eq!(rt.state.w10.floating.map(|f| f.0), Some(DockTab::W10(Tab::Clock)));
    assert!(has(&rt, "float-panel") && has(&rt, "clock-position"), "the clock floats");
    let (x, y) = rt.find("float-bar").unwrap();
    rt.pointer_move(x - 100.0, y);
    rt.pointer_down(x - 100.0, y);
    for i in 1..=4 {
        rt.pointer_move(x - 100.0 + 10.0 * i as f32, y + 5.0 * i as f32);
        frames(&mut rt, 1);
    }
    rt.pointer_up(x - 60.0, y + 20.0);
    frames(&mut rt, 2);
    let f = rt.state.w10.floating.unwrap();
    assert!(f.1 > 160.0 && f.2 > 120.0, "dragged by its title bar: {f:?}");
    click(&mut rt, "float-dock");
    assert!(rt.state.w10.floating.is_none() && rt.state.dock_tab == DockTab::W10(Tab::Clock) && rt.state.show_dock);
    // Keep on Top is asked of the window (headless: there is none, and that is said).
    run(&mut rt, W10Cmd::OnTop);
    assert!(rt.state.w10.on_top && rt.state.status.contains("headless"), "{}", rt.state.status);
}

#[test]
fn the_tool_menu_the_clock_and_the_note_labels_toggle() {
    let mut rt = demo();
    let a = crate::command::action("nav.tool_menu").unwrap();
    assert_eq!(a.menu, MenuId::Navigate);
    rt.update(|s, _| s.run(Command::W10(W10Cmd::ToolMenu)));
    frames(&mut rt, 3);
    click(&mut rt, "tool-knife");
    assert_eq!(rt.state.arr.tool, crate::arrange_cmd::Tool::Knife);
    assert!(!rt.state.w10.tool_menu);
    run(&mut rt, W10Cmd::Show(Tab::Clock));
    assert!(has(&rt, "clock-position") && has(&rt, "clock-time"));
    // The demo has no engine settings: the label toggle is kept here and the roll follows it.
    rt.update(|s, _| {
        let id = s.project.clips.iter().find(|c| c.is_midi() && c.name == "Keys verse").map(|c| c.id).unwrap();
        s.run(Command::OpenPianoRoll(id));
    });
    frames(&mut rt, 3);
    let labels = |rt: &Runtime<App>| rt.elements().iter().filter(|e| !e.exiting && e.label.is_none() && e.text.as_deref().is_some_and(|t| t.len() <= 4 && t.chars().any(|c| c.is_ascii_digit()) && t.chars().next().is_some_and(|c| c.is_ascii_uppercase()))).count();
    let before = labels(&rt);
    assert!(crate::w10::note_labels(&rt.state));
    run(&mut rt, W10Cmd::UiKey(crate::w10::LABELS));
    assert!(!crate::w10::note_labels(&rt.state));
    assert!(labels(&rt) < before || before == 0, "note names gone: {before}");
}

#[cfg(unix)]
mod unix {
    use serde_json::json;
    use zene_link::fake::project::FProject;

    use super::*;
    use crate::arrange_tests::unix::Rig;

    fn rig() -> Rig {
        let mut r = Rig::new(FProject::with_tracks(&["Bass".to_string(), "Keys".to_string()], 120));
        r.settle();
        r
    }

    /// Press a control after scrolling it into view.
    fn press(r: &mut Rig, key: &str) {
        let k = key.to_string();
        r.rt.update(move |_, tx| tx.scroll_into_view(k));
        r.frames(3);
        r.click(key, false);
        r.settle();
    }

    fn w(r: &mut Rig, c: W10Cmd) {
        r.run(Command::W10(c));
        r.settle();
    }

    #[test]
    fn time_format_ui_keys_and_record_time_left_are_the_engines() {
        let mut r = rig();
        assert_eq!(crate::w10::format(&r.rt.state), "bars_beats");
        let d0 = r.fe.undo_depth();
        let ticks = crate::command::action("view.time_ticks").unwrap().command.clone();
        r.run(ticks);
        r.settle();
        assert_eq!(crate::w10::format(&r.rt.state), "ticks", "read back from the engine");
        assert_eq!(r.fe.undo_depth(), d0 + 1, "one engine undo step");
        r.run(Command::Seek(crate::model::BAR));
        r.settle();
        r.frames(3);
        assert_eq!(&*r.rt.state.live.position.get(), "192", "the readout in ticks");
        r.run(Command::Undo);
        r.settle();
        assert_eq!(crate::w10::format(&r.rt.state), "bars_beats", "Undo is the engine's");
        let m0 = r.fe.modified();
        // The engine's ui keys: the toggles write them, and the views follow what the engine reads back.
        assert!(!crate::w10::note_labels(&r.rt.state), "off until the engine says on, as in Qt");
        w(&mut r, W10Cmd::UiKey(crate::w10::LABELS));
        assert_eq!(r.fe.project().prefs.settings.get("ui/printnotelabels").map(String::as_str), Some("1"));
        assert!(crate::w10::note_labels(&r.rt.state));
        w(&mut r, W10Cmd::UiKey(crate::w10::SMOOTH));
        assert!(crate::w10::smooth_follow(&r.rt.state));
        assert_eq!(r.fe.modified(), m0, "preferences are not project changes");
        // Smooth scroll: playing, the arranger keeps the play head a third of the way in.
        r.run(Command::Seek(48 * 4 * 20));
        r.run(Command::Play);
        r.settle();
        r.frames(4);
        let x = r.rt.state.tick_to_x(r.rt.state.engine.snapshot().position);
        let third = r.rt.state.lanes_width() / 3.0;
        // Paging (smooth scroll off) puts the play head 24 points in at each page; smooth keeps it near a third.
        assert!(x > 100.0 && x < third + 40.0, "play head at {x}, a third is {third}");
        r.run(Command::Stop);
        r.settle();
        assert!(r.rt.find("rec-left").is_some(), "the record readout");
        assert!(crate::w10::remaining_text(r.rt.state.engine.desk().unwrap().get("record.remaining", &json!({}))).ends_with('m'));
        assert_eq!(crate::w10::remaining_text(Some(&json!({"seconds": 3900.0}))), "1h 5m");
        assert_eq!(crate::w10::remaining_text(None), "-");
    }

    #[test]
    fn the_task_indicator_counts_running_jobs_and_says_how_they_ended() {
        let mut r = rig();
        assert!(r.rt.find("task-indicator").is_some());
        let label = |r: &Rig| r.rt.elements().iter().find(|e| e.key.as_deref() == Some("task-indicator")).and_then(|e| e.label.clone()).unwrap_or_default();
        assert!(label(&r).contains("0 running"), "{}", label(&r));
        r.run(Command::Surface(crate::surface_ui::SurfaceCmd::Action("plugin.scan_start".into(), json!({}), "Rescan".into())));
        r.settle();
        r.frames(3);
        assert!(label(&r).contains("1 running"), "a job started here is counted: {}", label(&r));
        let id = r.rt.state.engine.desk().unwrap().get("task.list", &json!({})).and_then(|v| v["tasks"][0]["id"].as_i64()).unwrap();
        r.run(Command::Desk(crate::desk::DeskCmd::Act { cmd: "task.cancel".into(), args: json!({"id": id}), label: "Cancel".into() }));
        r.settle();
        r.frames(3);
        assert!(label(&r).contains("0 running"), "{}", label(&r));
        assert!(r.rt.state.prefs.log.iter().any(|x| x.0.contains("cancelled")), "said: {:?}", r.rt.state.prefs.log);
        r.rt.update(|_, tx| tx.focus("task-indicator", true));
        r.key(Key::Text(" ".into()), Mods::default());
        r.settle();
        assert_eq!(r.rt.state.dock_tab, DockTab::Tasks, "a press opens the list");
    }

    #[test]
    fn the_track_manager_lists_every_track_and_its_row_actions_are_the_engines() {
        let mut r = rig();
        let open = crate::command::action("window.track_manager").unwrap().command.clone();
        r.run(open);
        r.settle();
        assert_eq!(r.rt.state.dock_tab, DockTab::W10(Tab::Tracks));
        let bass = r.fe.project().tracks.iter().find(|t| t.name == "Bass").unwrap().id.clone();
        assert!(r.rt.find(&format!("tm-row-{bass}")).is_some());
        let d0 = r.fe.undo_depth();
        press(&mut r, &format!("tm-mute-{bass}"));
        assert!(r.fe.project().tracks.iter().find(|t| t.id == bass).unwrap().muted, "muted in the engine");
        assert_eq!(r.fe.undo_depth(), d0 + 1);
        press(&mut r, &format!("tm-pick-{bass}"));
        r.rt.update(|s, _| s.w10.rename = rune::TextEdit::new("Sub"));
        r.frames(2);
        press(&mut r, "tm-rename-go");
        assert!(r.fe.project().tracks.iter().any(|t| t.name == "Sub"), "renamed: {} {:?}", r.rt.state.status, r.fe.requests().iter().rev().take(3).collect::<Vec<_>>());
        press(&mut r, &format!("tm-vis-{bass}"));
        press(&mut r, "tm-show-all");
        let n = r.fe.project().tracks.len();
        press(&mut r, &format!("tm-remove-{bass}"));
        assert_eq!(r.fe.project().tracks.len(), n - 1);
        r.run(Command::Undo);
        r.settle();
        assert_eq!(r.fe.project().tracks.len(), n, "Undo brings it back");
        let v = crate::a11y_tests::violations(&r.rt, "track manager");
        assert!(v.is_empty(), "{v:#?}");
    }

    #[test]
    fn the_undo_history_sets_its_memory_limit_and_saving_with_the_project() {
        let mut r = rig();
        r.run(Command::Surface(crate::surface_ui::SurfaceCmd::Show(DockTab::History)));
        r.settle();
        r.rt.update(|s, _| {
            s.w10.undo_mb = rune::TextEdit::new("32");
            s.w10.save_steps = rune::TextEdit::new("50");
        });
        w(&mut r, W10Cmd::UndoKeep);
        assert!(r.fe.requests().iter().any(|q| q["cmd"] == "control.set_undo_depth" && q["args"]["bytes"] == 32 * 1_048_576));
        assert_eq!(r.fe.project().prefs.settings.get("undohistory/steps").map(String::as_str), Some("50"));
        r.rt.update(|s, _| s.w10.undo_mb = rune::TextEdit::new("0"));
        w(&mut r, W10Cmd::UndoKeep);
        assert!(r.rt.state.status.contains("refused, not clamped"));
        r.rt.update(|_, tx| tx.scroll_into_view("chip-undo-save-on"));
        r.frames(3);
        press(&mut r, "chip-undo-save-on");
        let uh = r.rt.state.engine.desk().unwrap().get("project.undo_history", &json!({})).cloned().unwrap();
        assert_eq!(uh["setting"], "on", "read back: {uh}");
    }

    #[test]
    fn the_start_hubs_learn_column_opens_the_shortcuts_page_and_the_quick_start() {
        let mut r = rig();
        r.run(Command::Proj(crate::proj::ProjCmd::Show(Some(crate::proj::ProjView::Start))));
        r.settle();
        press(&mut r, "start-manual");
        assert_eq!((r.rt.state.dock_tab, r.rt.state.w10.section.as_str()), (DockTab::W10(Tab::Manual), "quickstart"));
        r.run(Command::Proj(crate::proj::ProjCmd::Show(Some(crate::proj::ProjView::Start))));
        r.settle();
        press(&mut r, "start-shortcuts");
        assert_eq!(r.rt.state.prefs.open, Some(crate::prefs::Page::Shortcuts));
    }

    #[test]
    fn the_header_buttons_open_the_files_questions_and_the_render() {
        let mut r = rig();
        r.click("hdr-open", false);
        assert!(r.rt.state.file_dialog.is_some(), "Open asks for a file (recent ones beside it)");
        r.run(Command::DialogCancel);
        r.settle();
        r.click("hdr-export", false);
        assert!(r.rt.state.export.dialog.is_some(), "Export opens the render question");
        r.run(Command::Export(crate::export::ExportCmd::CloseDialog));
        r.settle();
        press(&mut r, "hdr-new");
        assert!(r.fe.count("project.new") == 1 || r.rt.state.file_dialog.is_some());
    }
}
