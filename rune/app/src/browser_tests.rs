//! The browser on an engine's library (Q050-509), headless, against the in-process fake engine:
//! search, kind chips, tags, places and paging; stale answers dropped; rows with the engine's
//! facts, its peaks as art, and unusable items saying why; adding every kind of content by drag and
//! by Enter, with lane refusals and the engine's own refusals visible; audition as engine state.

#[cfg(not(unix))]
#[test]
fn browser_ui_tests_skipped_on_this_platform() {
    eprintln!("SKIPPED: the browser UI tests need the unix-socket transport; Windows is Q050-524");
}

#[cfg(unix)]
mod unix {
    use rune::{Key, Mods};
    use serde_json::json;
    use zene_link::fake::library::{LibEntry, default_library};

    use crate::arrange_tests::unix::{Rig, arrangement, collect};
    use crate::command::Command;
    use crate::library::LibKind;
    use crate::model::*;
    use crate::state::*;

    fn items(r: &Rig) -> Vec<String> {
        r.rt.state.engine.library().unwrap().items.iter().map(|i| i.name.clone()).collect()
    }

    fn search(r: &mut Rig, text: &str) {
        r.rt.update(|s, _| s.search = rune::TextEdit::new(text));
        r.settle();
    }

    fn pick(r: &mut Rig, name: &str) -> (usize, String) {
        let lib = r.rt.state.engine.library().unwrap();
        let (i, it) = lib.items.iter().enumerate().find(|(_, i)| i.name == name).unwrap_or_else(|| panic!("no {name} in {:?}", lib.items.iter().map(|i| &i.name).collect::<Vec<_>>()));
        let key = it.key.clone();
        r.rt.state.lib_sel = Some(key.clone());
        (i, key)
    }

    #[test]
    fn the_browser_shows_the_engines_library_and_its_filters_narrow_it() {
        let mut r = Rig::new(arrangement());
        r.settle();
        assert!(r.rt.state.lib_on(), "an engine's library, not the demo's");
        let all = items(&r);
        let fake: Vec<String> = default_library().iter().map(|e| e.name.clone()).collect();
        assert_eq!(all, fake, "the rows are the engine's answer, in its order");
        search(&mut r, "kick");
        assert_eq!(items(&r), ["Kick Loop"]);
        search(&mut r, "");
        r.run(Command::LibKind(Some(LibKind::Audio)));
        r.settle();
        assert!(items(&r).iter().all(|n| ["Kick Loop", "Snare Hit", "Bass Riff", "Long Take", "Broken"].contains(&n.as_str())), "{:?}", items(&r));
        r.run(Command::LibTag(Some("drums".into())));
        r.settle();
        assert_eq!(items(&r), ["Kick Loop", "Snare Hit"]);
        r.run(Command::LibRoot(Some("user-samples".into())));
        r.settle();
        assert!(items(&r).is_empty());
        assert!(r.rt.find("lib-reset").is_some(), "an empty state offers a reset");
        r.run(Command::LibReset);
        r.settle();
        assert_eq!(items(&r), fake);
        // Instruments come from plugin.list; a plug-in that does not load says so.
        r.run(Command::LibKind(Some(LibKind::Instrument)));
        r.settle();
        let lib = r.rt.state.engine.library().unwrap();
        assert_eq!(lib.items.iter().map(|i| i.name.as_str()).collect::<Vec<_>>(), ["TripleOscillator", "Kicker", "Missing Synth"]);
        assert!(lib.items[2].problem.as_deref().is_some_and(|p| p.contains("not loadable")));
    }

    #[test]
    fn pages_are_read_as_the_list_end_comes_into_view_and_stale_answers_never_show() {
        let mut p = arrangement();
        p.library = (0..120).map(|i| LibEntry::audio("factory-samples", &format!("Hit {i:03}"), 0.5)).collect();
        let mut r = Rig::new(p);
        r.settle();
        let n = items(&r).len();
        assert!((50..=120).contains(&n), "a page, then the next as its end is laid out in view: {n}");
        // Down past the last item reads the rest.
        for _ in 0..4 {
            let last = r.rt.state.engine.library().unwrap().items.last().unwrap().key.clone();
            r.rt.state.lib_sel = Some(last);
            r.key(Key::Down, Mods::default());
            r.settle();
        }
        assert_eq!(items(&r).len(), 120);
        assert!(!r.rt.state.engine.library().unwrap().more);
        // Two searches in flight, answered in order: only the newer is ever shown.
        r.fe.hold_replies(Some("browser.query"));
        search(&mut r, "Hit 00");
        r.frames(2);
        search(&mut r, "Hit 11");
        r.frames(2);
        r.fe.release_replies();
        r.frames(1);
        let shown = items(&r);
        r.settle();
        assert!(shown.iter().all(|n| n.starts_with("Hit 11")) || shown.len() == 120, "never the older search's rows: {shown:?}");
        assert!(items(&r).iter().all(|n| n.starts_with("Hit 11")), "{:?}", items(&r));
        assert!(r.link().library.stale_dropped >= 1);
    }

    #[test]
    fn rows_carry_the_engines_facts_its_peaks_and_why_an_item_cannot_be_used() {
        let mut r = Rig::new(arrangement());
        r.settle();
        for _ in 0..30 {
            r.frames(2);
        }
        let lib = r.rt.state.engine.library().unwrap();
        let kick = lib.items.iter().find(|i| i.name == "Kick Loop").unwrap();
        assert_eq!(kick.meta(), "Audio · 2.0 s · 120 bpm");
        let art = lib.art(kick.path.as_deref().unwrap()).expect("its overview, from sample.peaks by path");
        assert_eq!(art.len(), 96, "48 min/max pairs");
        let long = lib.items.iter().find(|i| i.name == "Long Take").unwrap();
        assert!(lib.art(long.path.as_deref().unwrap()).is_some(), "a source whose peaks were building is asked again and drawn");
        let broken = lib.items.iter().find(|i| i.name == "Broken").unwrap();
        assert!(broken.problem.as_deref().is_some_and(|p| p.contains("bad header")));
        assert_eq!(r.fe.count("browser.peaks"), 0, "browser.peaks blocks the engine on an unread file: never used");
        let tree = r.rt.accessibility_json();
        let mut nodes = Vec::new();
        collect(&tree, &mut nodes);
        let row = nodes.iter().find(|n| n["key"] == "lib-6").expect("the Broken row");
        assert_eq!(row["role"], "list-box-option", "{row}");
        assert!(row["name"].as_str().unwrap_or("").contains("cannot be used: not a WAV file"), "{row}");
    }

    #[test]
    fn every_kind_of_content_is_added_by_drag_or_enter_and_refusals_are_visible() {
        let mut r = Rig::new(arrangement());
        r.settle();
        let tracks0 = r.fe.project().tracks.len();
        // Audio by drag onto track A at bar 4.
        let (i, _) = pick(&mut r, "Snare Hit");
        let from = r.at(&format!("lib-{i}"));
        let a = r.track("A");
        let lanes = r.rt.state.lanes_rect;
        let to = (lanes[0] + r.rt.state.tick_to_x((3 * BAR) as f64) + 4.0, lanes[1] + r.rt.state.track_height() * 0.5 - r.rt.state.scroll_y);
        r.drag(from, (to.0 - from.0, to.1 - from.1), false);
        r.settle();
        let req = r.fe.requests().into_iter().rfind(|q| q["cmd"] == "clip.import_file").expect("an import");
        assert_eq!(req["args"]["track"], format!("trk-{}", a.id));
        assert_eq!(req["args"]["position"], 3 * 192);
        assert!(r.rt.state.project.clips.iter().any(|c| c.track == a.id && c.start == 3 * BAR && c.name == "Snare Hit"), "on A at bar 4, from the engine's report");
        // One engine undo step removes it.
        r.ctrl('z', false);
        r.settle();
        assert!(!r.rt.state.project.clips.iter().any(|c| c.name == "Snare Hit"));
        // MIDI dragged onto an audio lane: refused before anything is sent, the reason said.
        let imports = r.fe.count("clip.import_file");
        let (i, _) = pick(&mut r, "Chord Prog");
        let from = r.at(&format!("lib-{i}"));
        r.drag(from, (to.0 - from.0, to.1 - from.1), false);
        r.settle();
        assert_eq!(r.fe.count("clip.import_file"), imports, "nothing sent");
        assert!(r.rt.state.status.contains("cannot go on audio track"), "{}", r.rt.state.status);
        // MIDI by Enter with Keys selected: onto Keys at the playhead.
        let keys = r.track("Keys").id;
        r.run(Command::SelectTrack(keys));
        r.run(Command::Seek(2 * BAR));
        r.settle();
        pick(&mut r, "Chord Prog");
        r.key(Key::Enter, Mods::default());
        r.settle();
        assert!(r.rt.state.project.clips.iter().any(|c| c.track == keys && c.start == 2 * BAR && c.notes().len() == 4), "the MIDI file's notes, on Keys");
        // Audio by Enter with nothing that takes it selected: a new sample track.
        r.run(Command::Deselect);
        pick(&mut r, "Bass Riff");
        r.run(Command::LibAddSelected);
        r.settle();
        assert_eq!(r.fe.project().tracks.len(), tracks0 + 1);
        assert!(r.rt.state.project.tracks.iter().any(|t| t.name == "Bass Riff" && t.kind == TrackKind::Audio), "a new audio track named after the file");
        // An instrument: a new instrument track with that plug-in; a preset: browser.load.
        r.run(Command::LibKind(Some(LibKind::Instrument)));
        r.settle();
        pick(&mut r, "Kicker");
        r.run(Command::LibAddSelected);
        r.settle();
        let add = r.fe.requests().into_iter().rfind(|q| q["cmd"] == "track.add").unwrap();
        assert_eq!(add["args"]["instrument"], "kicker");
        pick(&mut r, "Missing Synth");
        r.run(Command::LibAddSelected);
        r.settle();
        assert!(r.rt.state.status.contains("not loadable"), "{}", r.rt.state.status);
        r.run(Command::LibKind(Some(LibKind::Preset)));
        r.settle();
        pick(&mut r, "Warm Pad");
        r.run(Command::LibAddSelected);
        r.settle();
        assert_eq!(r.fe.count("browser.load"), 1);
        assert!(r.rt.state.project.tracks.iter().any(|t| t.name == "Warm Pad" && t.kind == TrackKind::Instrument));
        // A file the engine cannot read: its own answer marks the row; the project is unchanged.
        r.run(Command::LibKind(None));
        r.settle();
        let before = r.fe.project().clips.len();
        r.fe.set_library(default_library().into_iter().filter(|e| e.name != "Kick Loop").collect());
        let (_, key) = pick(&mut r, "Kick Loop");
        r.run(Command::LibAddSelected);
        r.settle();
        assert_eq!(r.fe.project().clips.len(), before);
        let lib = r.rt.state.engine.library().unwrap();
        assert!(lib.failure(&key).is_some_and(|f| f.contains("no such file")), "{:?}", lib.failures);
        assert!(r.rt.state.status.contains("refused") || r.rt.state.status.contains("no such file"), "{}", r.rt.state.status);
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
    }

    #[test]
    fn audition_state_is_the_engines() {
        let mut r = Rig::new(arrangement());
        r.settle();
        let (_, key) = pick(&mut r, "Kick Loop");
        r.run(Command::LibPreview);
        r.settle();
        assert_eq!(r.fe.previewing().as_deref(), Some(key.as_str()), "asked of the engine");
        assert_eq!(r.rt.state.engine.library().unwrap().previewing.as_deref(), Some(key.as_str()), "shown from its answer");
        assert!(r.rt.find("browser-preview-toggle").is_some());
        r.run(Command::LibStopPreview);
        r.settle();
        assert_eq!(r.fe.previewing(), None);
        assert_eq!(r.rt.state.engine.library().unwrap().previewing, None);
        pick(&mut r, "Chord Prog");
        r.run(Command::LibPreview);
        assert!(r.rt.state.status.contains("Preview is not available"), "{}", r.rt.state.status);
        let _ = json!({});
    }
}
