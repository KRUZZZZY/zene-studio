//! The Routing and Devices panels (W3), headless against the in-process fake engine (whose desk
//! answers copy the real engine's, measured on `0.4.0-alpha.8823`): every edit is one engine command
//! from a button or a typed field, the panels show the engine's reads again after it (and after
//! another connection's edits and undo), refusals carry the engine's reason, out-of-range typed
//! values are refused before anything is sent, nothing is read while the panels are hidden, and
//! every control is named. The real-engine version is `real_desk_tests.rs`.

mod on_engine {
    use serde_json::json;
    use zene_link::fake::project::FProject;

    use crate::arrange_tests::on_engine::Rig;
    use crate::command::Command;
    use crate::desk::DeskCmd;

    /// Bass and Keys on channels of their own (ch-1, ch-2), Lead on the master (ch-0).
    fn mix() -> FProject {
        let names: Vec<String> = ["Bass", "Keys", "Lead"].iter().map(|s| s.to_string()).collect();
        let mut p = FProject::with_tracks(&names, 120);
        p.tracks[2].channel = Some("ch-0".into());
        p.channels.retain(|c| c.id != "ch-3");
        p.modified = false;
        p
    }

    fn rig(devices: bool) -> Rig {
        let mut r = Rig::new(mix());
        r.settle();
        let bass = r.track("Bass").id;
        r.run(Command::SelectTrack(bass));
        r.run(Command::Desk(DeskCmd::Show(devices)));
        r.settle();
        r
    }

    /// Scroll the control into its column's view, then press it with the pointer.
    fn press(r: &mut Rig, key: &str) {
        let k = key.to_string();
        r.rt.update(move |_, tx| tx.scroll_into_view(k));
        r.frames(3);
        let els = r.rt.elements();
        let e = els.iter().find(|e| e.key.as_deref() == Some(key) && !e.exiting).unwrap_or_else(|| panic!("no element {key}"));
        let v = e.visible;
        assert!(v[2] > 1.0 && v[3] > 1.0, "{key} is not on screen after scrolling: {v:?}");
        let (x, y) = (v[0] + v[2] / 2.0, v[1] + v[3] / 2.0);
        let _ = r.drag((x, y), (0.0, 0.0), false);
        r.settle();
    }

    fn typed(r: &mut Rig, key: &str, text: &str) {
        r.run(Command::Desk(DeskCmd::Edit(Some((key.to_string(), text.to_string())))));
        r.frames(1);
        r.run(Command::Desk(DeskCmd::Submit(key.to_string())));
        r.settle();
    }

    fn send(r: &Rig, from: &str, to: &str) -> Option<zene_link::fake::desk::FSend> {
        zene_link::fake::desk::routes(&r.fe.project()).into_iter().find(|s| s.from == from && s.to == to)
    }

    fn names_ok(r: &Rig, stage: &str) {
        let v = crate::a11y_tests::violations(&r.rt, stage);
        assert!(v.is_empty(), "{v:#?}");
    }

    #[test]
    fn sends_are_added_levelled_switched_panned_and_removed_from_the_panel_and_undone_in_the_engine() {
        let mut r = rig(false);
        assert!(r.rt.find("send-ch-1-ch-0").is_some(), "the master route is a send of its own");
        press(&mut r, "send-add-ch-2");
        let s = send(&r, "ch-1", "ch-2").expect("Add Send made the send in the engine");
        assert!((s.amount - 1.0).abs() < 1e-9 && !s.pre_fader);
        assert!(r.rt.find("send-ch-1-ch-2").is_some(), "the panel shows it from routing.matrix");
        press(&mut r, "send-down-ch-1-ch-2");
        assert!((send(&r, "ch-1", "ch-2").unwrap().amount - 0.891).abs() < 0.001, "1 dB down");
        typed(&mut r, "send:ch-1:ch-2", "-6");
        assert!((send(&r, "ch-1", "ch-2").unwrap().amount - 0.501).abs() < 0.001, "typed in dB");
        press(&mut r, "send-pre-ch-1-ch-2");
        assert!(send(&r, "ch-1", "ch-2").unwrap().pre_fader);
        press(&mut r, "send-on-ch-1-ch-2");
        assert!(!send(&r, "ch-1", "ch-2").unwrap().enabled, "switched off, level kept");
        assert!((send(&r, "ch-1", "ch-2").unwrap().amount - 0.501).abs() < 0.001);
        typed(&mut r, "span:ch-1:ch-2", "-50");
        assert_eq!(send(&r, "ch-1", "ch-2").unwrap().pan, -0.5);
        // A refused value: nothing is sent, the reason is said and the text kept.
        let before = r.fe.count("mixer.send_pan");
        r.run(Command::Desk(DeskCmd::Edit(Some(("span:ch-1:ch-2".into(), "150".into())))));
        r.run(Command::Desk(DeskCmd::Submit("span:ch-1:ch-2".into())));
        r.settle();
        assert_eq!(r.fe.count("mixer.send_pan"), before);
        assert!(r.rt.state.status.contains("outside"), "{}", r.rt.state.status);
        assert_eq!(r.rt.state.desk.edit.text, "150");
        r.run(Command::Desk(DeskCmd::Edit(None)));
        // Undo is the engine's: the pan, then the switch.
        r.run(Command::Undo);
        r.settle();
        assert_eq!(send(&r, "ch-1", "ch-2").unwrap().pan, 0.0, "Undo took back the engine's pan step");
        press(&mut r, "send-remove-ch-1-ch-2");
        assert!(send(&r, "ch-1", "ch-2").is_none());
        assert!(r.rt.find("send-ch-1-ch-2").is_none());
        names_ok(&r, "routing");
    }

    #[test]
    fn a_loop_is_refused_with_the_engines_reason_and_another_clients_send_shows() {
        let mut r = rig(false);
        r.fe.apply("mixer.send_to", json!({"channel": "ch-2", "to": "ch-1", "amount": 0.5})).unwrap();
        r.settle();
        press(&mut r, "routing-view-matrix");
        assert!(r.rt.find("mx-ch-2-ch-1").is_some(), "another connection's send is in the matrix");
        press(&mut r, "routing-view-channel");
        assert!(r.rt.find("send-ch-1-ch-2").is_none());
        press(&mut r, "send-add-ch-2");
        assert!(r.rt.state.status.contains("feedback path"), "the engine's own words: {}", r.rt.state.status);
        assert!(send(&r, "ch-1", "ch-2").is_none());
        let side = crate::desk_ui::side_text(&r.rt.state);
        assert!(side.contains("refused"), "{side}");
        // The matrix: a cell removes the send, another adds one.
        press(&mut r, "routing-view-matrix");
        press(&mut r, "mx-ch-2-ch-1");
        assert!(send(&r, "ch-2", "ch-1").is_none());
        press(&mut r, "mx-ch-1-ch-2");
        assert!(send(&r, "ch-1", "ch-2").is_some());
    }

    #[test]
    fn returns_sidechains_solo_listen_pan_law_snapshots_eq_and_groups() {
        let mut r = rig(false);
        typed(&mut r, "return:ch-1", "Verb");
        let p = r.fe.project();
        let verb = p.channels.iter().find(|c| c.name == "Verb").expect("a return channel").id.clone();
        assert!(send(&r, "ch-1", &verb).is_some(), "fed by the selected channel");
        // Sidechain, tap chosen from the engine's schema.
        press(&mut r, "tap-pre_fader");
        press(&mut r, "sc-add-ch-2");
        assert_eq!(r.fe.project().desk.sidechains, vec![("ch-1".to_string(), "ch-2".to_string(), 1.0, "pre_fader".to_string())]);
        assert!(r.rt.find("sc-ch-1-ch-2").is_some(), "listed from pdc.report");
        press(&mut r, "sc-remove-ch-2");
        assert!(r.fe.project().desk.sidechains.is_empty());
        press(&mut r, "solo-mode-additive");
        assert_eq!(r.fe.project().desk.solo_mode.as_deref(), Some("additive"));
        press(&mut r, "pan-law-linear");
        assert_eq!(r.fe.project().desk.pan_law.as_deref(), Some("linear"));
        // Listen is interface state: no journal step.
        let steps = r.fe.project();
        press(&mut r, "listen-sel");
        assert!(r.rt.find("listen-mode-afl").is_some());
        assert_eq!(r.fe.project(), steps, "listening changed nothing in the project");
        assert!(crate::a11y_tests::tree_nodes(&r.rt).iter().any(|n| n["key"] == "listen-sel" && n["states"].as_array().is_some_and(|a| a.iter().any(|x| x == "checked"))));
        press(&mut r, "listen-clear");
        // Snapshots.
        typed(&mut r, "snap-store", "Verse");
        r.fe.apply("mixer.set_volume", json!({"channel": "ch-1", "volume": 0.25})).unwrap();
        r.settle();
        press(&mut r, "snap-recall-Verse");
        assert_eq!(r.fe.project().channels.iter().find(|c| c.id == "ch-1").unwrap().volume, 1.0, "recalled");
        press(&mut r, "snap-remove-Verse");
        assert!(r.fe.project().desk.snapshots.is_empty());
        // EQ: steps and typed values; out of range refused before sending (the engine would clamp).
        press(&mut r, "eq-up-low");
        typed(&mut r, "eq:ch-1:mid", "-3");
        let n = r.fe.count("mixer.channel_eq");
        r.run(Command::Desk(DeskCmd::Edit(Some(("eq:ch-1:high".into(), "30".into())))));
        r.run(Command::Desk(DeskCmd::Submit("eq:ch-1:high".into())));
        r.settle();
        assert_eq!(r.fe.count("mixer.channel_eq"), n, "nothing sent for 30 dB");
        r.run(Command::Desk(DeskCmd::Edit(None)));
        assert_eq!(r.fe.project().desk.eq, vec![("ch-1".to_string(), [1.0, -3.0, 1000.0, 0.0])]);
        // VCA groups.
        press(&mut r, "routing-view-groups");
        typed(&mut r, "vca-new", "Drums");
        press(&mut r, "vca-assign-vca-0");
        press(&mut r, "vca-down-vca-0");
        press(&mut r, "vca-mute-vca-0");
        press(&mut r, "vca-solo-vca-0");
        typed(&mut r, "vca-name:vca-0", "Kit");
        let v = r.fe.project().desk.vcas[0].clone();
        assert_eq!((v.name.as_str(), v.members.clone(), v.muted, v.soloed), ("Kit", vec!["ch-1".to_string()], true, true));
        assert!((v.volume - 0.891).abs() < 0.001);
        assert!(typed_refused(&mut r, "vca-gain:vca-0", "+9"));
        press(&mut r, "vca-unassign-vca-0");
        press(&mut r, "vca-remove-vca-0");
        assert!(r.fe.project().desk.vcas.is_empty());
        names_ok(&r, "routing after edits");
    }

    fn typed_refused(r: &mut Rig, key: &str, text: &str) -> bool {
        let n = r.fe.requests().len();
        r.run(Command::Desk(DeskCmd::Edit(Some((key.to_string(), text.to_string())))));
        r.run(Command::Desk(DeskCmd::Submit(key.to_string())));
        r.frames(2);
        let refused = r.fe.requests().len() == n || r.fe.requests()[n..].iter().all(|q| !q["cmd"].as_str().unwrap_or("").starts_with("vca.set"));
        r.run(Command::Desk(DeskCmd::Edit(None)));
        refused
    }

    #[test]
    fn nothing_is_read_while_the_panels_are_hidden_and_the_schemas_give_the_choices() {
        let mut r = Rig::new(mix());
        r.settle();
        r.frames(10);
        assert_eq!(r.fe.count("routing.matrix") + r.fe.count("modulator.get_state") + r.fe.count("control.commands_list"), 0, "no desk read with the Mixer tab");
        r.run(Command::Desk(DeskCmd::Show(false)));
        r.settle();
        assert_eq!(r.fe.count("control.commands_list"), 1);
        let d = r.rt.state.engine.desk().unwrap().clone();
        assert_eq!(d.choices("mixer.solo_mode", "mode"), ["exclusive", "additive"]);
        let reads = r.fe.count("routing.matrix");
        r.frames(20);
        assert_eq!(r.fe.count("routing.matrix"), reads, "idle: no rereads without an event");
        r.fe.apply("mixer.add_channel", json!({})).unwrap();
        r.settle();
        assert_eq!(r.fe.count("routing.matrix"), reads + 1, "an event rereads once");
    }

    #[test]
    fn device_presets_ab_delta_replace_copy_and_chain_presets() {
        let mut r = rig(true);
        r.fe.apply("plugin.load", json!({"target": "ch-1", "device": "dev-10"})).unwrap();
        r.settle();
        let fx = r.fe.project().chains["ch-1"][0].id.clone();
        r.run(Command::ShowDevice(Some(("ch-1".into(), fx.clone()))));
        r.settle();
        typed(&mut r, &format!("preset:ch-1:{fx}"), "Half");
        assert!(r.rt.find("preset-Half").is_some(), "listed from plugin.preset_list");
        r.fe.apply("plugin.param_set", json!({"target": "ch-1", "plugin": fx, "index": 2, "value": 50})).unwrap();
        r.settle();
        press(&mut r, "preset-load-Half");
        assert_eq!(r.fe.project().chains["ch-1"][0].params[2].value, 100.0, "the preset's values are back");
        press(&mut r, "preset-remove-Half");
        assert!(r.rt.find("preset-Half").is_none());
        press(&mut r, "ab-store-a");
        r.fe.apply("plugin.param_set", json!({"target": "ch-1", "plugin": fx, "index": 2, "value": 40})).unwrap();
        r.settle();
        press(&mut r, "ab-toggle");
        assert!(crate::a11y_tests::tree_nodes(&r.rt).iter().any(|n| n["key"] == "dev-ab" && n["name"].as_str().unwrap_or("").contains("hearing B")));
        press(&mut r, "dev-delta");
        assert_eq!(r.fe.count("plugin.delta"), 1);
        press(&mut r, "copy-ch-2");
        assert_eq!(r.fe.project().chains["ch-2"].len(), 1, "copied to Keys' channel");
        typed(&mut r, "chain:ch-1", "Mine");
        press(&mut r, "chainp-apply-Mine");
        press(&mut r, "chain-bypass");
        assert!(r.fe.project().chains["ch-1"].iter().all(|d| !d.enabled));
        press(&mut r, "chain-clean");
        assert!(r.fe.project().chains["ch-1"].is_empty());
        press(&mut r, "chainp-remove-Mine");
        assert!(r.fe.project().desk.devices.chains.is_empty());
        names_ok(&r, "devices");
    }

    #[test]
    fn modulators_controllers_latency_scan_cache_and_racks() {
        let mut r = rig(true);
        r.fe.apply("plugin.load", json!({"target": "ch-1", "device": "dev-10"})).unwrap();
        r.settle();
        let fx = r.fe.project().chains["ch-1"][0].id.clone();
        r.run(Command::ShowDevice(Some(("ch-1".into(), fx))));
        typed(&mut r, "mod-new", "Wobble");
        press(&mut r, "mod-faster-modulator-0");
        press(&mut r, "mod-shape-modulator-0-triangle");
        press(&mut r, "mod-bind-modulator-0-1");
        press(&mut r, "mod-depth-up-modulator-0-0");
        let m = r.fe.project().desk.devices.mods[0].clone();
        assert_eq!((m.rate, m.shape.as_str(), m.targets.len()), (2.0, "triangle", 1));
        assert!((m.targets[0].3 - 0.6).abs() < 1e-9);
        assert!(r.fe.apply("modulator.rate_set", json!({"modulator": "modulator-0", "rate": 50})).is_err(), "the fake refuses as the engine");
        typed(&mut r, "mod-rate:modulator-0:0.01:20", "3");
        assert_eq!(r.fe.project().desk.devices.mods[0].rate, 3.0);
        press(&mut r, "mod-unbind-modulator-0-0");
        press(&mut r, "mod-remove-modulator-0");
        assert!(r.fe.project().desk.devices.mods.is_empty());
        press(&mut r, "devices-view-control");
        // W19: the chip is Rune's own learn (`w19_tests.rs`); Qt's switch stays a refusal of an engine without its GUI.
        assert!(r.fe.apply("midi.learn_toggle", json!({})).unwrap_err().contains("GUI mode"));
        press(&mut r, "midi-learn");
        assert!(crate::learn::on(&r.rt.state) && r.fe.count("midi.learn_toggle") == 0);
        press(&mut r, "midi-learn");
        assert!(!crate::learn::on(&r.rt.state));
        typed(&mut r, "tmpl", "Pads");
        press(&mut r, "tmpl-apply-Pads");
        press(&mut r, "tmpl-delete-Pads");
        assert!(r.fe.project().desk.devices.templates.is_empty());
        typed(&mut r, "pdc:ch-1", "64");
        assert_eq!(r.fe.project().desk.devices.offsets, vec![("ch-1".to_string(), 64)]);
        typed(&mut r, "quar", "/x/bad.so");
        assert!(r.rt.find("quar-/x/bad.so").is_some());
        press(&mut r, "quar-remove-/x/bad.so");
        assert!(r.fe.project().desk.devices.quarantine.is_empty());
        press(&mut r, "rack-add");
        press(&mut r, "rack-sel-1");
        typed(&mut r, "macro-new:ch-1", "Drive");
        typed(&mut r, "macro:ch-1:macro-0", "0.5");
        let rk = r.fe.project().desk.devices.racks[0].clone();
        assert_eq!((rk.1.len(), rk.2, rk.3[0].2), (1, 1, 0.5));
        press(&mut r, "macro-remove-macro-0");
        names_ok(&r, "devices after edits");
    }
}
