//! The mixer and effects on engine state (Q050-511), headless, against the in-process fake engine:
//! strips from the engine's channels, every gesture by pointer and keyboard, a streamed fader drag
//! with at most one request in flight and one undo step, mute/solo with the engine's solo semantics
//! (`muted_by_solo`), channel actions (own channel, add, remove, route), effects (insert, reorder,
//! bypass, remove, failures), external changes, undo, refusals and the accessibility tree. The
//! real-engine version is `real_mixer_tests.rs`.

#[cfg(not(unix))]
#[test]
fn mixer_ui_tests_skipped_on_this_platform() {
    eprintln!("SKIPPED: the mixer UI tests need the unix-socket transport; Windows is Q050-524");
}

#[cfg(unix)]
mod unix {
    use rune::{Key, Mods};
    use serde_json::json;
    use zene_link::fake::project::FProject;

    use crate::arrange_tests::unix::{Rig, collect};
    use crate::command::Command;
    use crate::model::*;

    /// Bass and Keys on channels of their own (ch-1, ch-2), Lead on the master.
    fn mix() -> FProject {
        let names: Vec<String> = ["Bass", "Keys", "Lead"].iter().map(|s| s.to_string()).collect();
        let mut p = FProject::with_tracks(&names, 120);
        p.tracks[2].channel = Some("ch-0".into());
        p.channels.retain(|c| c.id != "ch-3");
        p.modified = false;
        p
    }

    fn rig() -> Rig {
        let mut r = Rig::new(mix());
        r.settle();
        r
    }

    fn mv(r: &mut Rig) -> crate::mixer_model::MixerView {
        r.rt.state.engine.mixer_view().cloned().expect("the engine's mixer facts")
    }

    fn nodes(r: &Rig) -> Vec<serde_json::Value> {
        let tree = r.rt.accessibility_json();
        let mut out = Vec::new();
        collect(&tree, &mut out);
        out.into_iter().cloned().collect()
    }

    fn node(r: &Rig, key: &str) -> serde_json::Value {
        nodes(r).into_iter().find(|n| n["key"] == key).unwrap_or_else(|| panic!("no node {key}"))
    }

    /// Focus a text field, select all with the platform's primary modifier (Cmd on macOS, Ctrl
    /// elsewhere: `Rig::ctrl`), type `text` and press Enter. A Ctrl+Cmd chord is not the edit
    /// command on macOS (Rune passes it on as an app chord), so the field kept its old value and
    /// Enter re-applied -2.0 (hosted macOS run on fbd56c8e52; reproduced on Linux by adding the logo
    /// key, which is the same "primary plus another modifier" case there). The field is checked
    /// before Enter, so a select-all that does not happen fails here, by name.
    fn type_into(r: &mut Rig, key: &str, text: &str) {
        let k = key.to_string();
        r.rt.update(move |_, tx| tx.focus(k, true));
        r.frames(1);
        r.ctrl('a', false);
        for ch in text.chars() {
            r.rt.key(rune::KeyEvent { key: Key::Text(ch.to_string()), mods: Mods::default() });
        }
        r.frames(1);
        let typed = match key {
            "volume-entry" => r.rt.state.vol_edit.text.clone(),
            "pan-entry" => r.rt.state.pan_edit.text.clone(),
            _ => text.to_string(),
        };
        assert_eq!(typed, text, "{key} holds only the typed text (select-all replaced the old value)");
        r.key(Key::Enter, Mods::default());
    }

    #[test]
    fn strips_are_the_engines_channels_and_follow_another_client() {
        let mut r = rig();
        let p = &r.rt.state.project;
        let strips: Vec<&str> = p.tracks.iter().filter(|t| t.strip).map(|t| t.name.as_str()).collect();
        assert_eq!(strips, ["Bass", "Keys", "Master"], "Lead is on the master: no strip of its own");
        let keys = r.track("Keys").id;
        // Another client: a fader, a channel name and an effect on Keys' channel.
        r.fe.apply("mixer.set_volume", json!({"channel": "ch-2", "volume": 0.5})).unwrap();
        r.fe.apply("plugin.load", json!({"target": "ch-2", "device": "dev-10"})).unwrap();
        r.settle();
        assert!((r.track("Keys").volume_db + 6.02).abs() < 0.05);
        let m = mv(&mut r);
        let chain = &m.strip(keys).unwrap().chains.iter().find(|c| c.target == "ch-2").unwrap().devices;
        assert_eq!(chain.iter().map(|d| d.name.as_str()).collect::<Vec<_>>(), ["Amplifier"], "the chain follows plugin.load events");
        assert!(r.rt.find(&format!("strip-kind-{keys}")).is_some());
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
        // The effect catalogue is the engine's, with the unloadable entry and its reason.
        assert!(m.catalog.iter().any(|e| e.name == "Broken Reverb" && e.problem.is_some()));
    }

    #[test]
    fn a_fader_drag_streams_with_one_request_in_flight_and_is_one_undo_step() {
        let mut r = rig();
        let keys = r.track("Keys").id;
        let (x, y) = r.at(&format!("fader-{keys}"));
        // The engine stops answering faders: the drag goes on, and only one request is out.
        r.fe.hold_replies(Some("mixer.set_volume"));
        r.rt.pointer_move(x, y);
        r.rt.pointer_down(x, y);
        for i in 1..=20 {
            r.rt.pointer_move(x, y + i as f32 * 2.0);
            r.frames(1);
        }
        assert_eq!(r.fe.count("mixer.set_volume"), 1, "at most one request in flight per control");
        let shown = r.rt.state.project.track(keys).unwrap().volume_db;
        assert!(shown < -1.0, "the fader shows the drag at once: {shown}");
        r.rt.pointer_up(x, y + 40.0);
        r.frames(2);
        r.fe.release_replies();
        r.settle();
        let sent = r.fe.count("mixer.set_volume");
        assert!(sent <= 3, "the newest value replaced the waiting ones: {sent} requests for 20 frames");
        let engine = r.fe.project().channels.iter().find(|c| c.id == "ch-2").unwrap().volume;
        assert!((crate::zene_view::gain_to_db(engine) - shown).abs() < 0.06, "the engine has the final value: {engine} vs {shown} dB");
        assert_eq!(r.rt.state.undo.len(), 1, "one UI step");
        // Unheld, a drag of many frames: every frame's value streams, the engine merges them. (Past
        // the engine's 400 ms window first: a drag sooner after the last one is merged with it.)
        std::thread::sleep(std::time::Duration::from_millis(450));
        let (x, y) = r.at(&format!("fader-{keys}"));
        r.rt.pointer_move(x, y);
        r.rt.pointer_down(x, y);
        for i in 1..=30 {
            r.rt.pointer_move(x, y - i as f32);
            r.frames(1);
            if i == 15 {
                // Held still past the engine's 400 ms merge window: the value is sent again so the
                // drag stays one engine step.
                let t0 = std::time::Instant::now();
                while t0.elapsed() < std::time::Duration::from_millis(700) {
                    r.frames(1);
                    std::thread::sleep(std::time::Duration::from_millis(10));
                }
            }
        }
        r.rt.pointer_up(x, y - 30.0);
        r.settle();
        let after = r.track("Keys").volume_db;
        r.run(Command::Undo);
        r.settle();
        assert_eq!(r.fe.count("control.undo"), 1, "the engine merged the drag into one undo step");
        assert!((r.track("Keys").volume_db - shown).abs() < 0.06, "undo restores the value before the drag ({after} -> {shown})");
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
    }

    #[test]
    fn keyboard_typed_and_double_click_fader_paths_reach_the_engine() {
        let mut r = rig();
        let bass = r.track("Bass").id;
        r.rt.update(move |_, tx| tx.focus(format!("fader-{bass}"), true));
        r.key(Key::Down, Mods::default());
        r.key(Key::Down, Mods::default());
        r.settle();
        assert!((r.track("Bass").volume_db + 2.0).abs() < 0.01, "1 dB a step: {}", r.track("Bass").volume_db);
        assert_eq!(node(&r, &format!("fader-{bass}"))["value"], "-2.0 dB", "the fader says its value with its unit");
        // Typed entry in the inspector: validated, never clamped.
        r.run(Command::SelectTrack(bass));
        r.frames(2);
        type_into(&mut r, "volume-entry", "-12.5");
        r.settle();
        assert_eq!(r.track("Bass").volume_db, -12.5);
        type_into(&mut r, "volume-entry", "9");
        r.frames(2);
        assert!(r.rt.state.status.contains("was not applied"), "{}", r.rt.state.status);
        assert_eq!(r.rt.state.vol_edit.text, "9", "the entered value is kept");
        assert_eq!(r.track("Bass").volume_db, -12.5);
        r.key(Key::Escape, Mods::default());
        type_into(&mut r, "pan-entry", "30L");
        r.settle();
        assert!((r.track("Bass").pan + 0.3).abs() < 1e-4);
        // Double-click resets to 0 dB (one step).
        let (x, y) = r.at(&format!("fader-{bass}"));
        for _ in 0..2 {
            r.rt.pointer_move(x, y);
            r.rt.pointer_down(x, y);
            r.rt.pointer_up(x, y);
        }
        r.settle();
        assert_eq!(r.track("Bass").volume_db, 0.0);
        let ch = r.fe.project().channels.iter().find(|c| c.id == "ch-1").unwrap().clone();
        assert!((ch.volume - 1.0).abs() < 1e-6 && (ch.pan + 0.3).abs() < 1e-6, "{ch:?}");
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
    }

    #[test]
    fn solo_shows_the_engines_semantics_and_strip_and_header_are_one_command() {
        let mut r = rig();
        let (bass, keys) = (r.track("Bass").id, r.track("Keys").id);
        // The strip's S and the header's S: the same command.
        r.click(&format!("strip-solo-{bass}"), false);
        r.settle();
        assert!(r.track("Bass").solo);
        let m = mv(&mut r);
        assert!(m.strip(keys).unwrap().by_solo, "Keys is silenced by Bass's solo");
        assert!(!r.track("Keys").mute, "...which is not Keys' own mute");
        assert!(r.rt.find(&format!("strip-kind-{keys}")).is_some());
        let mute = node(&r, &format!("strip-mute-{keys}"));
        assert!(mute["name"].as_str().unwrap().contains("silenced by the solo of Bass"), "{mute}");
        // The engine's solo is exclusive: soloing Keys from its header unsolos Bass.
        r.click(&format!("solo-{keys}"), false);
        r.settle();
        assert!(r.track("Keys").solo && !r.track("Bass").solo, "exclusive, as the engine does it");
        assert!(mv(&mut r).strip(bass).unwrap().by_solo);
        r.click(&format!("solo-{keys}"), false);
        r.settle();
        assert!(!mv(&mut r).strip(bass).unwrap().by_solo);
        // Mute from the strip and from the header: one path, the engine's own mute.
        r.click(&format!("strip-mute-{bass}"), false);
        r.settle();
        assert!(r.track("Bass").mute && r.fe.project().tracks[0].muted_own);
        r.click(&format!("mute-{bass}"), false);
        r.settle();
        assert!(!r.track("Bass").mute);
        assert_eq!(r.fe.count("track.set_mute"), 2);
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
    }

    #[test]
    fn own_channel_add_route_and_remove_are_engine_steps_and_undo() {
        let mut r = rig();
        let lead = r.track("Lead").id;
        r.run(Command::SelectTrack(lead));
        r.frames(2);
        r.click("own-channel", false);
        r.settle();
        assert!(r.track("Lead").strip, "Lead has a strip of its own now");
        assert_eq!((r.fe.count("mixer.add_channel"), r.fe.count("track.set_mixer_channel")), (1, 1));
        assert_eq!(r.rt.state.undo.len(), 1, "one UI step");
        r.run(Command::Undo);
        r.settle();
        assert_eq!(r.fe.count("control.undo"), 2, "two engine steps, unwound by one Undo");
        assert!(!r.track("Lead").strip);
        assert_eq!(r.fe.project().channels.len(), 3);
        // A new bus; route Bass into it with the inspector's stepper; remove the bus.
        r.run(Command::AddChannel);
        r.settle();
        let bus = r.rt.state.project.tracks.iter().find(|t| t.kind == TrackKind::Bus).expect("a bus strip").clone();
        let bass = r.track("Bass").id;
        let ch = mv(&mut r).strip(bus.id).unwrap().channel.clone().unwrap();
        r.run(Command::RouteTrack { track: bass, channel: ch.clone() });
        r.settle();
        assert_eq!(r.fe.project().tracks[0].channel.as_deref(), Some(ch.as_str()));
        assert_eq!(mv(&mut r).strip(bass).and_then(|i| i.feeds.clone()).map(|f| f.0), Some(ch.clone()));
        // A channel fed by one track is that track's strip (Q050-507's rule); Bass's old channel,
        // fed by nothing now, is a bus strip of its own: rename it.
        assert!(r.track("Bass").strip);
        let m = mv(&mut r);
        let old = r.rt.state.project.tracks.iter().find(|t| t.kind == TrackKind::Bus && m.strip(t.id).and_then(|i| i.channel.clone()).as_deref() == Some("ch-1")).expect("ch-1 as a bus").id;
        r.run(Command::SelectTrack(old));
        r.run(Command::Rename("Drums".into()));
        r.settle();
        assert!(r.fe.project().channels.iter().any(|c| c.id == "ch-1" && c.name == "Drums"));
        // Remove the channel Bass feeds: Bass goes to the master.
        r.run(Command::RemoveChannel(bass));
        r.settle();
        assert!(!r.fe.project().channels.iter().any(|c| c.id == ch));
        assert_eq!(r.fe.project().tracks[0].channel.as_deref(), Some("ch-0"), "its track went to the master");
        assert!(!r.track("Bass").strip);
        assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
        // The master is refused before anything is sent.
        let master = r.rt.state.project.tracks.iter().find(|t| t.kind == TrackKind::Master).unwrap().id;
        let n = r.fe.count("mixer.remove_channel");
        r.run(Command::RemoveChannel(master));
        assert!(r.rt.state.status.contains("master"), "{}", r.rt.state.status);
        assert_eq!(r.fe.count("mixer.remove_channel"), n);
    }

    #[test]
    fn effects_insert_reorder_bypass_remove_fail_and_undo() {
        let mut r = rig();
        let keys = r.track("Keys").id;
        r.run(Command::SelectTrack(keys));
        r.frames(2);
        // Insert from the picker by pointer.
        r.click("fx-add-ch-2", false);
        r.click("fx-pick-dev-10", false);
        r.settle();
        r.click("fx-add-ch-2", false);
        r.click("fx-pick-dev-11", false);
        r.settle();
        let chain = |r: &mut Rig| r.fe.project().chains.get("ch-2").cloned().unwrap_or_default().iter().map(|d| (d.name.clone(), d.enabled)).collect::<Vec<_>>();
        assert_eq!(chain(&mut r), [("Amplifier".to_string(), true), ("BassBooster".to_string(), true)]);
        let ids: Vec<String> = mv(&mut r).strip(keys).unwrap().chains[1].devices.iter().map(|d| d.id.clone()).collect();
        assert!(ids.iter().all(|i| i.starts_with("fx-")), "named by the engine: {ids:?}");
        // Reorder, bypass by click; remove.
        r.click(&format!("fx-up-{}", ids[1]), false);
        r.settle();
        assert_eq!(chain(&mut r)[0].0, "BassBooster");
        r.click(&format!("fx-bypass-{}", ids[0]), false);
        r.settle();
        assert_eq!(chain(&mut r)[1], ("Amplifier".to_string(), false));
        // A parameter, stepped within the engine's range.
        r.click(&format!("fx-params-{}", ids[0]), false);
        // The inspector scrolls (Q050-515: a device's parameters are taller than the window); scroll to
        // the control as a person would.
        let k = format!("fx-dec-{}-2", ids[0]);
        r.rt.update(move |_, tx| tx.scroll_into_view(k));
        r.frames(2);
        r.click(&format!("fx-dec-{}-2", ids[0]), false);
        r.settle();
        let vol = r.fe.project().chains["ch-2"].iter().find(|d| d.id == ids[0]).unwrap().params[2].value;
        assert!((vol - 99.9).abs() < 1e-6, "{vol}");
        r.click(&format!("fx-remove-{}", ids[1]), false);
        r.settle();
        assert_eq!(chain(&mut r).len(), 1);
        // Undo walks back each step: the removal, the parameter, the bypass, the move.
        for _ in 0..4 {
            r.run(Command::Undo);
            r.settle();
        }
        assert_eq!(chain(&mut r), [("Amplifier".to_string(), true), ("BassBooster".to_string(), true)]);
        assert_eq!(mv(&mut r).strip(keys).unwrap().chains[1].devices.len(), 2, "the view follows the engine's journal");
        // Failures: an unloadable entry is refused before sending; the engine's refusal is said.
        let loads = r.fe.count("plugin.load");
        r.run(Command::InsertEffect { target: "ch-2".into(), device: "dev-12".into() });
        assert!(r.rt.state.status.contains("not inserted"), "{}", r.rt.state.status);
        assert_eq!(r.fe.count("plugin.load"), loads);
        r.fe.refuse(Some("plugin.load"));
        r.run(Command::InsertEffect { target: "ch-2".into(), device: "dev-10".into() });
        r.settle();
        r.fe.refuse(None);
        assert!(r.rt.state.status.contains("refused plugin.load"), "{}", r.rt.state.status);
        assert_eq!(mv(&mut r).strip(keys).unwrap().chains[1].devices.len(), 2, "the refused insert is gone from the view");
    }

    #[test]
    fn a_refused_fader_reverts_with_the_engines_reason() {
        let mut r = rig();
        let keys = r.track("Keys").id;
        r.fe.refuse(Some("mixer.set_volume"));
        r.run(Command::SetVolume(keys, -20.0));
        r.settle();
        r.fe.refuse(None);
        assert!(r.rt.state.status.contains("refused mixer.set_volume"), "{}", r.rt.state.status);
        assert_eq!(r.track("Keys").volume_db, 0.0, "the engine's value is shown again");
    }

    #[test]
    fn the_mixer_is_a_named_region_with_named_strips_and_controls() {
        let mut r = rig();
        let bass = r.track("Bass").id;
        let n = nodes(&r);
        let region = n.iter().find(|x| x["key"] == "mixer").expect("the mixer");
        assert_eq!(region["role"], "region");
        assert_eq!(region["name"], "Mixer");
        let strip = n.iter().find(|x| x["key"] == format!("strip-{bass}")).unwrap();
        assert_eq!(strip["name"], "Bass channel strip");
        assert_eq!(node(&r, &format!("fader-{bass}"))["value"], "0.0 dB");
        assert_eq!(node(&r, &format!("pan-{bass}"))["value"], "pan centre");
        let mute = node(&r, &format!("strip-mute-{bass}"));
        assert_eq!(mute["name"], "Mute Bass");
        let unnamed: Vec<&serde_json::Value> = n.iter().filter(|x| x["actions"].as_array().is_some_and(|s| s.iter().any(|a| a == "focus")) && x["name"].as_str().unwrap_or("").is_empty()).collect();
        assert!(unnamed.is_empty(), "every focusable node has a name: {unnamed:?}");
        // F6 reaches the mixer without tabbing through everything before it: the window's landmarks
        // are the browser, the arrangement, the inspector and the dock's panel (Q050-516), so it
        // takes at most one press per landmark.
        let mut presses = Vec::new();
        for _ in 0..5 {
            r.key(Key::Function(6), Mods::default());
            let focused = r.rt.elements().into_iter().find(|e| e.focused).and_then(|e| e.key);
            presses.push(focused.clone());
            if focused.as_deref().is_some_and(|k| k.starts_with("fader-") || k.starts_with("pan-") || k.starts_with("strip-") || k.starts_with("cliplight-") || k.starts_with("mixer")) {
                break;
            }
        }
        let last = presses.last().cloned().flatten();
        assert!(last.as_deref().is_some_and(|k| k.starts_with("fader-") || k.starts_with("pan-") || k.starts_with("strip-") || k.starts_with("cliplight-") || k.starts_with("mixer")), "F6 never reached the mixer: {presses:?}");
    }
}
