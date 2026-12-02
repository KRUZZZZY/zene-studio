//! The Library panel, the Tools button, the cross-hair and track roles (wave 3, W10). The Tools menu
//! and the cross-hair's drawing run on the demo app (every platform); the library, the plug-in
//! browser, roles and the engine's cross-hair switch against the in-process fake engine, whose
//! answers copy the real engine's (`~/.cache/zene-tmp/rune-w10/probe/probe4.out` .. `probe6.out`).
//! The real-engine walk is `real_w10_tests.rs`.

use rune::{Key, KeyEvent, Mods, Runtime};

use crate::command::Command;
use crate::state::*;
use crate::w10::{Tab, W10Cmd};
use crate::w10_more::MoreCmd;

fn frames(rt: &mut Runtime<App>, n: usize) {
    for _ in 0..n {
        rt.frame(1.0 / 60.0);
    }
}

fn has(rt: &Runtime<App>, key: &str) -> bool {
    rt.elements().iter().any(|e| !e.exiting && e.key.as_deref() == Some(key))
}

fn click(rt: &mut Runtime<App>, key: &str) {
    let (x, y) = rt.find(key).unwrap_or_else(|| panic!("no element {key}"));
    rt.pointer_move(x, y);
    rt.pointer_down(x, y);
    frames(rt, 1);
    rt.pointer_up(x, y);
    frames(rt, 3);
}

#[test]
fn the_tools_button_lists_the_qt_tools_and_opens_their_panels() {
    let mut rt = crate::a11y_tests::demo((1366.0, 768.0), 1.0);
    frames(&mut rt, 2);
    let a = crate::command::action("window.tools").expect("Window > Tools");
    assert_eq!(a.menu, MenuId::Window);
    click(&mut rt, "footer-tools");
    assert!(rt.state.w10.more.tools_menu && has(&rt, "tools-menu"));
    let names: Vec<String> = rt.elements().iter().filter(|e| !e.exiting && e.key.as_deref().is_some_and(|k| k.starts_with("tool-win-"))).filter_map(|e| e.label.clone()).collect();
    assert_eq!(names, ["Controller Rack", "Project Notes", "Scales and Keymaps", "Classic Piano Roll", "Undo History", "Tempo Map", "Live Code", "Modulators", "Progression", "Large Clock", "Tuner", "Video", "Collaboration"], "the Qt Tools menu's entries, in its order");
    let v = crate::a11y_tests::violations(&rt, "the Tools menu");
    assert!(v.is_empty(), "{v:#?}");
    click(&mut rt, "tool-win-9");
    assert_eq!((rt.state.dock_tab, rt.state.show_dock, rt.state.w10.more.tools_menu), (DockTab::W10(Tab::Clock), true, false), "Large Clock opens its panel and the menu closes");
    // Project Notes (wave 4, W16: the engine has project.notes_get and project.notes_set now): its panel,
    // which on the demo says that the notes are the engine's.
    rt.update(|s, _| s.run(Command::W10(W10Cmd::More(MoreCmd::Tool(1)))));
    frames(&mut rt, 2);
    assert_eq!((rt.state.dock_tab, rt.state.show_dock), (DockTab::W16(crate::w16::Tab::Notes), true));
    assert!(crate::notes::side_text(&rt.state).contains("need an engine"), "{}", crate::notes::side_text(&rt.state));
    rt.update(|s, _| s.run(Command::W10(W10Cmd::More(MoreCmd::Tool(3)))));
    frames(&mut rt, 2);
    assert_eq!(rt.state.dock_tab, DockTab::PianoRoll);
    // Live Code and Collaboration live in the Studio panel, which needs an engine: the demo says so.
    for (i, name) in [(6, "Live Code"), (12, "Collaboration")] {
        rt.update(move |s, _| s.run(Command::W10(W10Cmd::More(MoreCmd::Tool(i)))));
        frames(&mut rt, 2);
        assert_eq!((rt.state.dock_tab, rt.state.status.as_str()), (DockTab::PianoRoll, format!("{name} needs an engine (start with --engine-bin)").as_str()));
    }
    // Escape closes the menu.
    rt.update(|s, _| s.run(Command::W10(W10Cmd::More(MoreCmd::ToolsMenu))));
    frames(&mut rt, 2);
    rt.key(KeyEvent { key: Key::Escape, mods: Mods::default() });
    frames(&mut rt, 2);
    assert!(!rt.state.w10.more.tools_menu);
}

#[test]
fn the_crosshair_follows_the_pointer_and_the_tool_menu_opens_at_it() {
    let mut rt = crate::a11y_tests::demo((1366.0, 768.0), 1.0);
    frames(&mut rt, 2);
    let a = crate::command::action("window.crosshair").expect("Window > Crosshair Cursor");
    assert_eq!(a.menu, MenuId::Window);
    assert!(!has(&rt, "crosshair-v"), "off until switched on");
    rt.update(|s, _| s.run(Command::W10(W10Cmd::More(MoreCmd::Crosshair))));
    frames(&mut rt, 3);
    assert!(has(&rt, "crosshair-v") && has(&rt, "crosshair-h"), "a vertical and a horizontal guide");
    let r = rt.state.lanes_rect;
    let (px, py) = (r[0] + 300.0, r[1] + 80.0);
    rt.pointer_move(px, py);
    frames(&mut rt, 2);
    let (v, h) = (rt.state.w10.more.cross_v.get(), rt.state.w10.more.cross_h.get());
    assert!((v[0] - 300.0).abs() < 1.5 && (h[1] - 80.0).abs() < 1.5, "the guides cross at the pointer: {v:?} {h:?}");
    rt.pointer_move(px + 40.0, py + 20.0);
    frames(&mut rt, 2);
    assert!((rt.state.w10.more.cross_v.get()[0] - 340.0).abs() < 1.5);
    // Navigate > Tool Menu at Pointer opens where the pointer is over the arranger.
    rt.update(|s, _| s.run(Command::W10(W10Cmd::ToolMenu)));
    frames(&mut rt, 3);
    let m = rt.presented("tool-menu").expect("the tool menu").0;
    assert!((m[0] - (px + 40.0)).abs() < 2.0 && (m[1] - (py + 20.0)).abs() < 2.0, "at the pointer: {m:?} vs {px} {py}");
    rt.update(|s, _| s.run(Command::W10(W10Cmd::ToolMenu)));
    rt.update(|s, _| s.run(Command::W10(W10Cmd::More(MoreCmd::Crosshair))));
    frames(&mut rt, 3);
    assert!(!has(&rt, "crosshair-v"));
}

#[cfg(unix)]
mod unix {
    use serde_json::json;
    use zene_link::fake::library::LibEntry;
    use zene_link::fake::project::FProject;

    use super::*;
    use crate::arrange_tests::unix::Rig;
    use crate::w10_lib::{LibCmd, Src, current, listing};

    fn at(root: &str, rel: &str, secs: f64) -> LibEntry {
        let name = rel.rsplit('/').next().unwrap().trim_end_matches(".wav").to_string();
        LibEntry { path: format!("/fake/{root}/{rel}"), ..LibEntry::audio(root, &name, secs) }
    }

    fn rig() -> Rig {
        let mut r = Rig::new(FProject::with_tracks(&["Bass".to_string(), "Keys".to_string()], 120));
        r.fe.set_library(vec![at("factory-samples", "Drums/Kick.wav", 0.5), at("factory-samples", "Drums/Deep/Sub.wav", 0.6), at("factory-samples", "Bass/Riff.wav", 4.0), at("factory-samples", "Tone.wav", 1.0),
            at("user-samples", "Take.wav", 9.0), LibEntry::preset("Warm Pad"), LibEntry::midi("factory-samples", "Chords", vec![(0, 24, 60)])]);
        r.settle();
        r.run(crate::command::action("window.library").unwrap().command.clone());
        r.settle();
        r
    }

    fn press(r: &mut Rig, key: &str) {
        let k = key.to_string();
        r.rt.update(move |_, tx| tx.scroll_into_view(k));
        r.frames(3);
        r.click(key, false);
        r.settle();
    }

    fn lib(r: &mut Rig, c: LibCmd) {
        r.run(Command::W10(W10Cmd::Lib(c)));
        r.settle();
    }

    fn rows(r: &Rig, prefix: &str) -> Vec<String> {
        r.rt.elements().iter().filter(|e| !e.exiting && e.key.as_deref().is_some_and(|k| k.starts_with(prefix))).filter_map(|e| e.label.clone()).collect()
    }

    fn last(r: &Rig, cmd: &str) -> serde_json::Value {
        r.fe.requests().iter().rev().find(|q| q["cmd"] == cmd).map(|q| q["args"].clone()).unwrap_or_else(|| panic!("no {cmd} request"))
    }

    #[test]
    fn the_library_lists_places_folders_and_walks_the_engines_browser_history() {
        let mut r = rig();
        assert_eq!(r.rt.state.dock_tab, DockTab::W10(Tab::Library));
        press(&mut r, "lib-src-samples");
        assert_eq!(last(&r, "browser.remember_source"), json!({"context": "arrange", "source": "Samples"}), "picking a source is remembered for the view");
        assert!(r.rt.find("lib-place-factory-samples").is_some() && r.rt.find("lib-place-user-samples").is_some());
        // The content filters: Factory content off leaves the user's places.
        press(&mut r, "lib-factory");
        assert!(r.rt.find("lib-place-factory-samples").is_none() && r.rt.find("lib-place-user-samples").is_some());
        press(&mut r, "lib-factory");
        press(&mut r, "lib-place-factory-samples");
        assert_eq!(last(&r, "browser.browse")["args"], json!({"path": "/fake/factory-samples"}));
        assert_eq!(current(&r.rt.state).map(|c| c.1), Some(json!({"path": "/fake/factory-samples"})), "the list is the engine's history entry");
        assert_eq!(rows(&r, "lib-dir-"), ["Folder Drums", "Folder Bass"], "the folders directly inside");
        assert_eq!(rows(&r, "lf-").len(), 2, "Tone.wav and Chords.mid directly in the place: {:?}", rows(&r, "lf-"));
        press(&mut r, "lib-dir-Drums");
        assert_eq!(rows(&r, "lib-dir-"), ["Folder Deep"]);
        assert!(rows(&r, "lf-")[0].starts_with("Kick"), "{:?}", rows(&r, "lf-"));
        // Up, then Back and Forward through the engine's history; past its end the engine refuses.
        press(&mut r, "lib-up");
        assert_eq!(current(&r.rt.state).map(|c| c.1["path"].clone()), Some(json!("/fake/factory-samples")));
        press(&mut r, "lib-up");
        assert!(r.rt.state.status.contains("top folder"), "a place's folder is the top: {}", r.rt.state.status);
        press(&mut r, "lib-back");
        assert_eq!(current(&r.rt.state).map(|c| c.1["path"].clone()), Some(json!("/fake/factory-samples/Drums")), "Back");
        press(&mut r, "lib-forward");
        press(&mut r, "lib-forward");
        assert!(r.rt.state.status.contains("the browser history has no entry there"), "the engine's own sentence: {}", r.rt.state.status);
        assert_eq!(r.fe.undo_depth(), 0, "browsing makes no undo step");
        // A typed folder (My Computer): relative paths are refused by the engine in its words.
        press(&mut r, "lib-src-my-computer");
        r.rt.update(|s, _| s.w10.lib.folder = rune::TextEdit::new("/fake/user-samples"));
        lib(&mut r, LibCmd::Folder);
        assert!(rows(&r, "lf-").iter().any(|x| x.starts_with("Take")), "{:?}", rows(&r, "lf-"));
        r.rt.update(|s, _| s.w10.lib.folder = rune::TextEdit::new("Drums"));
        lib(&mut r, LibCmd::Folder);
        assert!(r.rt.state.status.contains("must be absolute"), "{}", r.rt.state.status);
        // The remembered source comes back with its view.
        r.run(Command::W10(W10Cmd::SetView(crate::w10::View::Mix)));
        r.run(Command::W10(W10Cmd::Show(Tab::Library)));
        r.settle();
        lib(&mut r, LibCmd::Source(Src::Devices));
        r.run(Command::W10(W10Cmd::SetView(crate::w10::View::Arrange)));
        r.settle();
        assert_eq!(r.rt.state.w10.lib.src, Src::Folder, "Arrange's source");
        r.run(Command::W10(W10Cmd::SetView(crate::w10::View::Mix)));
        r.settle();
        assert_eq!(r.rt.state.w10.lib.src, Src::Devices, "Mix's source, from browser.sources");
        let v = crate::a11y_tests::violations(&r.rt, "the Library panel");
        assert!(v.is_empty(), "{v:#?}");
    }

    #[test]
    fn a_file_is_tagged_categorised_collected_found_similar_and_sent_to_tracks() {
        let mut r = rig();
        let kick = "/fake/factory-samples/Drums/Kick.wav";
        lib(&mut r, LibCmd::Open { command: "browser.query".into(), args: json!({"path": "/fake/factory-samples/Drums"}), label: "Drums".into() });
        press(&mut r, "lf-0");
        assert_eq!(r.rt.state.w10.lib.picked.as_deref(), Some(kick));
        let entry = |r: &Rig| r.fe.project().library.iter().find(|e| e.path == kick).cloned().unwrap();
        // Tags: added, shown from the engine's list, a second add refused in the engine's words, removed.
        r.rt.update(|s, _| s.w10.lib.tag = rune::TextEdit::new("warm"));
        r.frames(2);
        press(&mut r, "lib-tag-add");
        assert_eq!(entry(&r).tags, ["warm"]);
        assert!(r.rt.find("lib-untag-warm").is_some(), "the tag comes back with the engine's list");
        r.rt.update(|s, _| s.w10.lib.tag = rune::TextEdit::new("warm"));
        lib(&mut r, LibCmd::AddTag);
        assert!(r.rt.state.status.contains("already carries the tag"), "{}", r.rt.state.status);
        r.run(Command::Undo);
        r.settle();
        assert!(entry(&r).tags.is_empty(), "Undo is the engine's: {} {:?}", r.rt.state.status, r.fe.requests().iter().rev().take(6).map(|q| q["cmd"].clone()).collect::<Vec<_>>());
        r.run(Command::Redo);
        r.settle();
        assert_eq!(entry(&r).tags, ["warm"]);
        // Category: set, shown, cleared.
        r.rt.update(|s, _| s.w10.lib.category = rune::TextEdit::new("kicks"));
        r.frames(2);
        press(&mut r, "lib-category-set");
        assert_eq!(entry(&r).category, "kicks");
        let text = |r: &Rig, key: &str| r.rt.elements().iter().find(|e| !e.exiting && e.key.as_deref() == Some(key)).and_then(|e| e.text.clone().or(e.label.clone())).unwrap_or_default();
        assert_eq!(text(&r, "lib-category-now"), "Category: kicks");
        // Search by text, tag and category; saved as a collection; run again later; removed.
        press(&mut r, "lib-src-search");
        r.rt.update(|s, _| s.w10.lib.text = rune::TextEdit::new("kick"));
        r.frames(2);
        press(&mut r, "lib-tag-warm");
        press(&mut r, "lib-cat-kicks");
        press(&mut r, "lib-search-go");
        assert_eq!(last(&r, "browser.browse"), json!({"command": "browser.query", "args": {"text": "kick", "tags": ["warm"], "category": "kicks"}, "label": "Search: kick"}));
        assert_eq!(listing(&r.rt.state).map(|l| l.items.len()), Some(1));
        r.rt.update(|s, _| s.w10.lib.collection = rune::TextEdit::new("Warm kicks"));
        r.frames(2);
        press(&mut r, "lib-collection-save");
        assert_eq!(r.fe.project().browse.collections, vec![("Warm kicks".to_string(), json!({"text": "kick", "tags": ["warm"], "category": "kicks"}))]);
        press(&mut r, "lib-col-Warm kicks");
        assert_eq!(current(&r.rt.state).map(|c| (c.0, c.1)), Some(("browser.collection_run".to_string(), json!({"name": "Warm kicks"}))));
        assert_eq!(listing(&r.rt.state).map(|l| l.items.len()), Some(1), "what the collection finds now");
        // Similar sounds need the index: empty until Reindex.
        press(&mut r, "lf-0");
        assert!(text(&r, "lib-index-status").contains("empty"), "{}", text(&r, "lib-index-status"));
        press(&mut r, "lib-reindex");
        assert!(text(&r, "lib-index-status").starts_with("Index: 7 file"), "{}", text(&r, "lib-index-status"));
        press(&mut r, "lib-similar");
        let l = listing(&r.rt.state).unwrap();
        assert!(l.items.len() >= 3 && l.items[0]["distance"].as_f64().is_some(), "closest first, with distances: {:?}", l.items);
        press(&mut r, "lib-back");
        press(&mut r, "lf-0");
        // Send to: a new instrument track, a new sample track (also Enter / Shift+Enter), the selected
        // track's instrument (refused here in the engine's words), the file manager.
        let n = r.fe.project().tracks.len();
        let d0 = r.fe.undo_depth();
        press(&mut r, "lib-send-instrument");
        assert_eq!((r.fe.project().tracks.len(), r.fe.undo_depth()), (n + 1, d0 + 1), "one track, one undo step");
        r.rt.update(|_, tx| tx.focus("lf-0", true));
        r.key(Key::Enter, Mods { shift: true, ..Mods::default() });
        r.settle();
        assert_eq!(last(&r, "browser.load"), json!({"path": kick, "as": "sample_track"}));
        assert_eq!(r.fe.project().tracks.last().map(|t| t.kind.clone()).as_deref(), Some("sample"));
        r.rt.update(|s, _| { let id = s.project.tracks[0].id; s.select_track(id); });
        r.frames(2);
        press(&mut r, "lib-send-active");
        assert!(r.rt.state.status.contains("does not open .wav files"), "{}", r.rt.state.status);
        press(&mut r, "lib-preview");
        assert_eq!(r.fe.previewing().as_deref(), Some(kick), "the engine's preview (the fake plays nothing)");
        press(&mut r, "lib-preview-stop");
        assert_eq!(r.fe.previewing(), None);
        press(&mut r, "lib-reveal");
        assert_eq!(r.rt.state.prefs.links_opened.last().map(String::as_str), Some("file:///fake/factory-samples/Drums"), "recorded; the tests open nothing");
        press(&mut r, "lib-category-clear");
        assert_eq!(entry(&r).category, "");
        // Removing the collection the list is of: the engine says there is none, and the panel says so.
        press(&mut r, "lib-col-remove-Warm kicks");
        assert!(r.fe.project().browse.collections.is_empty());
        assert!(text(&r, "lib-count").contains("no collection 'Warm kicks'"), "{}", text(&r, "lib-count"));
    }

    #[test]
    fn the_plugin_browser_keeps_favourites_folders_and_hidden_entries_in_the_engine() {
        let mut r = rig();
        press(&mut r, "lib-src-devices");
        assert!(r.rt.find("dv-all-dev-1").is_some() && r.rt.find("dv-all-dev-2").is_some(), "the engine's instruments");
        assert!(r.rt.find("dv-group-fav").is_none());
        let d0 = r.fe.undo_depth();
        press(&mut r, "dv-fav-all-dev-2");
        assert_eq!(r.fe.project().browse.organised, vec![("kicker".to_string(), true, false, String::new())]);
        assert!(r.rt.find("dv-fav-dev-2").is_some(), "listed under Favourites");
        assert_eq!(r.fe.undo_depth(), d0 + 1, "one undo step");
        // A folder of the user's own.
        press(&mut r, "dv-pick-all-dev-1");
        r.rt.update(|s, _| s.w10.lib.dev_folder = rune::TextEdit::new("Synths"));
        r.frames(2);
        press(&mut r, "lib-dev-folder-set");
        assert!(r.rt.find("dv-f-Synths-dev-1").is_some(), "its folder is a group: {:?}", r.fe.project().browse.organised);
        // Hidden: left out of the lists unless hidden entries are shown.
        press(&mut r, "dv-hide-all-dev-1");
        assert!(r.rt.find("dv-all-dev-1").is_none(), "hidden");
        press(&mut r, "lib-hidden");
        assert!(r.rt.find("dv-all-dev-1").is_some(), "Show hidden lists it again");
        press(&mut r, "dv-hide-all-dev-1");
        press(&mut r, "lib-hidden");
        assert!(r.rt.find("dv-all-dev-1").is_some());
        // The search field narrows the list.
        r.rt.update(|s, _| s.w10.lib.dev_filter = rune::TextEdit::new("kick"));
        r.frames(3);
        assert!(r.rt.find("dv-all-dev-1").is_none() && r.rt.find("dv-all-dev-2").is_some());
        // Send to new instrument track.
        let n = r.fe.project().tracks.len();
        press(&mut r, "dv-add-all-dev-2");
        assert_eq!(last(&r, "track.add"), json!({"type": "instrument", "instrument": "kicker", "name": "Kicker"}));
        assert_eq!(r.fe.project().tracks.len(), n + 1);
        r.run(Command::Undo);
        r.settle();
        assert_eq!(r.fe.project().tracks.len(), n);
        let v = crate::a11y_tests::violations(&r.rt, "the plug-in browser");
        assert!(v.is_empty(), "{v:#?}");
    }

    #[test]
    fn the_track_manager_switches_roles_and_the_crosshair_is_the_engines() {
        let mut r = rig();
        r.run(Command::W10(W10Cmd::Show(Tab::Tracks)));
        r.settle();
        let kind = |r: &Rig, id: &str| r.fe.project().tracks.iter().find(|t| t.id == id).map(|t| t.kind.clone()).unwrap();
        let bass = r.fe.project().tracks.iter().find(|t| t.name == "Bass").unwrap().id.clone();
        press(&mut r, &format!("tm-pick-{bass}"));
        press(&mut r, "tm-role-neutral");
        assert_eq!(kind(&r, &bass), "neutral", "{} {:?}", r.rt.state.status, r.fe.requests().iter().rev().take(3).collect::<Vec<_>>());
        // A row that keeps its instrument is not given another: the engine's sentence.
        press(&mut r, "tm-assign-kicker");
        assert!(r.rt.state.status.contains("keeps its instrument role"), "{}", r.rt.state.status);
        press(&mut r, "tm-role-back");
        assert_eq!(kind(&r, &bass), "instrument");
        // A new neutral row is given an instrument of the build.
        let row = r.fe.apply("track.add", json!({"type": "neutral", "name": "Row"})).unwrap()["id"].as_str().unwrap().to_string();
        r.settle();
        press(&mut r, &format!("tm-pick-{row}"));
        press(&mut r, "tm-role-back");
        assert!(r.rt.state.status.contains("name the 'instrument' plug-in"), "{}", r.rt.state.status);
        r.rt.update(|s, _| s.w10.more.instrument = rune::TextEdit::new("kick"));
        r.frames(3);
        assert!(r.rt.find("tm-assign-tripleoscillator").is_none(), "the filter narrows the instruments");
        press(&mut r, "tm-assign-kicker");
        assert_eq!(last(&r, "track.set_role"), json!({"track": row, "role": "instrument", "instrument": "kicker"}));
        assert_eq!(kind(&r, &row), "instrument");
        // The cross-hair: written with its value, read back from the engine's ui/crosshair, one step.
        assert!(!crate::w10_more::crosshair_on(&r.rt.state));
        let d0 = r.fe.undo_depth();
        r.run(crate::command::action("window.crosshair").unwrap().command.clone());
        r.settle();
        assert_eq!(last(&r, "view.crosshair"), json!({"enabled": true}), "never the toggling form");
        assert!(crate::w10_more::crosshair_on(&r.rt.state) && r.rt.find("crosshair-v").is_some());
        assert_eq!(r.fe.undo_depth(), d0 + 1);
        r.run(Command::Undo);
        r.settle();
        assert!(!crate::w10_more::crosshair_on(&r.rt.state) && r.rt.find("crosshair-v").is_none(), "Undo is the engine's");
    }

    /// Wave-3 integration: one Live Code and one Collaboration panel (W12's Studio views); the Tools
    /// menu opens them, ticks the one on screen, and sends the engine nothing by opening.
    #[test]
    fn the_tools_menu_opens_live_code_and_collaboration_in_the_studio_panel() {
        let mut r = rig();
        for (i, view) in [(6, crate::studio::View::Live), (12, crate::studio::View::Collab)] {
            r.click("footer-tools", false);
            r.settle();
            press(&mut r, &format!("tool-win-{i}"));
            assert_eq!((r.rt.state.dock_tab, r.rt.state.show_dock, r.rt.state.studio.view, r.rt.state.w10.more.tools_menu), (DockTab::Studio, true, view, false));
            assert!(r.rt.find("tab-studio").is_some(), "the Studio panel, not a command form");
            assert_eq!((r.fe.count("collab.host"), r.fe.count("livecode.schedule")), (0, 0), "opening a view starts nothing");
            r.click("footer-tools", false);
            r.settle();
            let ticked: Vec<String> = crate::a11y_tests::tree_nodes(&r.rt).iter()
                .filter(|n| n["key"].as_str().is_some_and(|k| k.starts_with("tool-win-")) && n["states"].as_array().is_some_and(|a| a.iter().any(|x| x == "checked")))
                .filter_map(|n| n["key"].as_str().map(String::from)).collect();
            assert_eq!(ticked, [format!("tool-win-{i}")]);
            r.click("footer-tools", false);
            r.settle();
        }
    }
}
