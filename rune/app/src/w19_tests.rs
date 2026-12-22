//! W19 (wave 5): knobs heard while they turn, what a controller drives, a track's own knobs connected to one, an amp's
//! model file, MIDI learn and mappings, step input from a MIDI keyboard, encoder settings of an export, and a chain
//! preset's name; headless against the fake engine (which copies `build/zene-w8`'s answers). The real-engine versions
//! are in `real_w19_tests.rs`.

use std::time::Duration;

use rune::{Key, Mods};
use serde_json::{Value, json};
use zene_link::fake::mixer::instrument;
use zene_link::fake::project::FProject;

use crate::arrange_tests::on_engine::Rig;
use crate::command::Command;
use crate::desk::DeskCmd;

fn song(names: &[&str]) -> FProject {
    let mut p = FProject::with_tracks(&names.iter().map(|n| n.to_string()).collect::<Vec<_>>(), 120);
    for i in 0..p.tracks.len() {
        p.instruments.insert(p.tracks[i].id.clone(), instrument("tripleoscillator"));
    }
    p.modified = false;
    p
}

fn rig(p: FProject, track: &str, view: &'static str) -> Rig {
    let mut r = Rig::new(p);
    r.settle();
    r.run(Command::SelectTrack(r.track(track).id));
    r.run(Command::Desk(DeskCmd::View(view)));
    r.settle();
    r
}

fn press(r: &mut Rig, key: &str) {
    assert!(r.rt.find(key).is_some(), "no control {key}; status {}", r.rt.state.status);
    let f = key.to_string();
    r.rt.update(move |_, tx| tx.focus(f, true));
    r.frames(1);
    r.key(Key::Text(" ".into()), Mods::default());
    r.settle();
}

fn typed(r: &mut Rig, key: &str, text: &str) {
    press(r, key);
    let t = text.to_string();
    r.rt.update(move |s, _| s.desk.edit = rune::TextEdit::new(&t));
    let f = format!("edit-{key}");
    r.rt.update(move |_, tx| tx.focus(f, true));
    r.frames(1);
    r.key(Key::Enter, Mods::default());
    r.settle();
}

fn has(r: &Rig, key: &str) -> bool {
    r.rt.find(key).is_some()
}

fn get(r: &Rig, cmd: &str, args: Value) -> Value {
    r.rt.state.engine.desk().and_then(|d| d.get(cmd, &args).cloned()).unwrap_or_default()
}

/// Steps the act made, asserted; each act comes later than the engine's merge window after the one before.
fn steps(r: &mut Rig, want: usize, what: &str, go: impl FnOnce(&mut Rig)) {
    r.fe.advance_merge_clock(Duration::from_secs(1));
    let d = r.fe.undo_depth();
    go(r);
    assert_eq!(r.fe.undo_depth() - d, want, "undo steps of {what}; status {}", r.rt.state.status);
}

/// The value the fake engine has of a track's knob.
fn vol(r: &Rig, t: &str) -> f64 {
    r.fe.project().w17.knobs.get(&(t.to_string(), "vol".to_string())).copied().unwrap_or(100.0)
}

fn turn(r: &mut Rig, at: (f32, f32), from: i32, to: i32) {
    for i in from..=to {
        r.rt.pointer_move(at.0, at.1 - i as f32 * 3.0);
        r.frames(2);
    }
}

#[test]
fn a_knob_is_sent_while_it_turns_and_is_one_undo_even_when_it_stood_still() {
    let mut r = rig(song(&["Bass"]), "Bass", "track");
    let t = format!("trk-{}", r.track("Bass").id);
    r.fe.manual_merge_clock();
    let at = r.at(&format!("knob:{t}:vol"));
    r.rt.pointer_move(at.0, at.1);
    r.rt.pointer_down(at.0, at.1);
    turn(&mut r, at, 1, 5);
    assert!(vol(&r, &t) > 100.0, "heard before it is let go");
    assert_eq!(r.fe.undo_depth(), 1, "a run of values is one engine step");
    // Held still past the engine's merge window: a second engine step, still one Undo.
    r.fe.advance_merge_clock(Duration::from_secs(1));
    turn(&mut r, at, 6, 10);
    r.rt.pointer_up(at.0, at.1 - 30.0);
    r.settle();
    let after = vol(&r, &t);
    assert_eq!((r.fe.undo_depth(), after), (2, 140.0));
    r.ctrl('z', false);
    r.settle();
    assert_eq!((vol(&r, &t), r.fe.undo_depth()), (100.0, 0), "one Undo takes the whole turn back");
    r.ctrl('z', true);
    r.settle();
    assert_eq!(vol(&r, &t), after, "and one Redo puts it back");
}

#[test]
fn a_turned_knob_keeps_one_request_in_flight_and_escape_puts_its_value_back() {
    let mut r = rig(song(&["Bass"]), "Bass", "track");
    let t = format!("trk-{}", r.track("Bass").id);
    let at = r.at(&format!("knob:{t}:vol"));
    r.fe.hold_replies(Some("track.param_set"));
    r.rt.pointer_move(at.0, at.1);
    r.rt.pointer_down(at.0, at.1);
    turn(&mut r, at, 1, 8);
    assert_eq!(r.fe.count("track.param_set"), 1, "the others wait for its answer, the newest value only");
    r.fe.release_replies();
    turn(&mut r, at, 9, 10);
    r.rt.pointer_up(at.0, at.1 - 30.0);
    r.settle();
    assert_eq!(vol(&r, &t), 140.0);
    assert!(r.fe.count("track.param_set") < 6, "{}", r.fe.count("track.param_set"));
    // A turn that is cancelled leaves the value it began with.
    r.rt.pointer_move(at.0, at.1);
    r.rt.pointer_down(at.0, at.1);
    turn(&mut r, at, 1, 4);
    assert!(vol(&r, &t) > 140.0);
    r.rt.physical_input(rune::PhysicalInput::Key { key: rune::PhysicalKeyCode::Escape, mods: Mods::default(), pressed: true, repeat: false });
    r.settle();
    assert_eq!(vol(&r, &t), 140.0, "{}", r.rt.state.status);
}

#[test]
fn a_controllers_knob_is_heard_while_it_turns_and_its_shapes_are_the_engines() {
    let mut r = rig(song(&["Bass"]), "Bass", "control");
    // The engine merges a run of changes inside 400 ms; a slow machine's turn would take longer.
    r.fe.manual_merge_clock();
    press(&mut r, "ctl-add");
    let speed = |r: &Rig| r.fe.project().w17.controllers[0].values[1];
    let at = r.at("knob:ctl-0:speed");
    let d = r.fe.undo_depth();
    r.rt.pointer_move(at.0, at.1);
    r.rt.pointer_down(at.0, at.1);
    turn(&mut r, at, 1, 4);
    assert!(speed(&r) > 2.0);
    r.rt.pointer_up(at.0, at.1 - 12.0);
    r.settle();
    assert_eq!(r.fe.undo_depth() - d, 1);
    // Eight shapes and no ninth: the row's own choices.
    assert!(has(&r, "knob:ctl-0:wave-7") && !has(&r, "knob:ctl-0:wave-8"));
    steps(&mut r, 1, "a multiplier by its name", |r| press(r, "knob:ctl-0:multiplier-2"));
    assert_eq!(r.fe.project().w17.controllers[0].values[5], 2.0);
}

#[test]
fn a_controller_lists_what_it_drives_and_takes_a_tracks_own_knob() {
    let mut r = rig(song(&["Bass", "Bass"]), "Bass", "control");
    let t = format!("trk-{}", r.track("Bass").id);
    press(&mut r, "ctl-add");
    press(&mut r, "ctl-add");
    let drives = |r: &Rig, i: usize| get(r, "songcontroller.list", json!({}))["controllers"][i]["drives"].clone();
    press(&mut r, "ctl-param-own-vol");
    steps(&mut r, 1, "a volume connected", |r| press(r, "ctl-connect-0"));
    assert_eq!(r.fe.requests().into_iter().rfind(|q| q["cmd"] == "songcontroller.connect").unwrap()["args"], json!({"index": 0, "track": t, "param": "vol"}));
    assert_eq!(drives(&r, 0), json!(["Bass>Volume"]));
    press(&mut r, "ctl-dev-inst");
    press(&mut r, "ctl-param-inst-0");
    steps(&mut r, 1, "a device's parameter", |r| press(r, "ctl-connect-0"));
    assert!(has(&r, "ctl-drive-0-1") && !has(&r, "ctl-drives-1"));
    // Taken off from the list, whatever is picked or selected; the picked one by its own button.
    let i = drives(&r, 0).as_array().unwrap().iter().position(|n| n == "Bass>Volume").unwrap();
    steps(&mut r, 1, "disconnect in the list", |r| press(r, &format!("ctl-drive-off-0-{i}")));
    assert_eq!(drives(&r, 0).as_array().unwrap().len(), 1);
    steps(&mut r, 1, "disconnect the picked one", |r| press(r, "ctl-disconnect"));
    assert!(!has(&r, "ctl-drives-0"));
    // Two knobs of one full name: the list cannot tell them apart, so it takes neither off.
    let ids: Vec<String> = r.fe.project().tracks.iter().map(|t| t.id.clone()).collect();
    for (i, id) in ids.iter().enumerate() {
        r.fe.apply("songcontroller.connect", json!({"index": i, "track": id, "param": "vol"})).unwrap();
    }
    r.settle();
    assert!(has(&r, "ctl-drive-0-0") && !has(&r, "ctl-drive-off-0-0") && !has(&r, "ctl-drive-off-1-0"));
}

/// The words on a card about its amp model.
fn amp_line(r: &Rig, id: &str) -> String {
    let k = format!("card-model-{id}");
    crate::a11y_tests::tree_nodes(&r.rt).iter().find(|n| n["key"] == k.as_str()).map(|n| n["name"].as_str().unwrap_or("").to_string()).unwrap_or_default()
}

fn wait(r: &mut Rig, what: &str, ok: impl Fn(&Rig) -> bool) {
    let t0 = std::time::Instant::now();
    while !ok(r) {
        assert!(t0.elapsed() < Duration::from_secs(20), "waited 20 s for {what}; status {}", r.rt.state.status);
        r.frames(1);
        r.settle();
    }
}

#[test]
fn an_amps_card_says_which_model_it_holds_and_opens_another() {
    let mut p = song(&["Gtr"]);
    let (t, ch) = (p.tracks[0].id.clone(), p.tracks[0].channel.clone().unwrap());
    p.edit("rack.add_chain", &json!({"channel": ch})).unwrap();
    let mut load = |a: Value| p.edit("plugin.load", &a).unwrap().unwrap()["id"].as_str().unwrap().to_string();
    let (own, par, amp, onto) = (load(json!({"target": ch, "device": "dev-14"})), load(json!({"target": ch, "device": "dev-14", "chain": 1})), load(json!({"target": ch, "device": "dev-10"})), load(json!({"target": t, "device": "dev-14"})));
    let mut r = rig(p, "Gtr", "chain");
    for id in [&own, &par, &onto] {
        assert_eq!(amp_line(&r, id), "Amp model of Neural Amp Modeler: no model loaded");
    }
    assert!(!has(&r, &format!("card-model-{amp}")));
    for (target, id) in [(&ch, &own), (&ch, &par), (&t, &onto)] {
        press(&mut r, &format!("card-more-{id}"));
        let open = format!("more-model-{id}");
        r.rt.update(|s, _| s.proj.set_text(crate::drum_ui::FILE, ""));
        steps(&mut r, 0, "no file chosen", |r| press(r, &open));
        assert!(r.rt.state.status.contains("Choose a .nam file"), "{}", r.rt.state.status);
        r.rt.update(|s, _| s.proj.set_text(crate::drum_ui::FILE, "/amps/clean.nam"));
        steps(&mut r, 1, "a model opened", |r| press(r, &open));
        assert_eq!(r.fe.requests().into_iter().rfind(|q| q["cmd"] == "plugin.open_file").unwrap()["args"], json!({"target": target, "plugin": id, "path": "/amps/clean.nam"}));
        // The engine loads it on its own thread and no event ends that: the card follows it.
        wait(&mut r, "the model there", |r| amp_line(r, id).contains("loaded clean.nam [WaveNet]"));
    }
    // One it cannot use keeps its name and says why, in the engine's words.
    let open = format!("more-model-{onto}");
    r.rt.update(|s, _| s.proj.set_text(crate::drum_ui::FILE, "/amps/hot-48k.nam"));
    steps(&mut r, 1, "a model of another rate", |r| press(r, &open));
    wait(&mut r, "the refusal", |r| amp_line(r, &onto) == "Amp model of Neural Amp Modeler: hot-48k.nam: load refused: model trained at 48000 Hz, engine runs at 44100 Hz; rate adaptation is not implemented");
    r.rt.update(|s, _| s.proj.set_text(crate::drum_ui::FILE, "/amps/readme.txt"));
    steps(&mut r, 0, "a file that is none", |r| press(r, &open));
    assert!(r.rt.state.status.contains(&format!("the device {onto} does not open .txt files")), "{}", r.rt.state.status);
    r.ctrl('z', false);
    wait(&mut r, "the model before it", |r| amp_line(r, &onto).contains("loaded clean.nam"));
    // Another device's More has no such thing.
    press(&mut r, &format!("card-more-{amp}"));
    assert!(!has(&r, &format!("more-model-{amp}")));
}

/// A controller moved on the fake engine's test MIDI port.
fn cc(r: &mut Rig, n: i64, v: i64) {
    r.fe.apply("midi.test_inject", json!({"bytes": [0xB0, n, v]})).unwrap();
    r.settle();
}

/// What a reader hears of a control's value.
fn said(r: &Rig, key: &str) -> String {
    crate::a11y_tests::tree_nodes(&r.rt).iter().find(|n| n["key"] == key).and_then(|n| n["value"].as_str()).unwrap_or("").to_string()
}

fn mapped(r: &Rig) -> Value {
    r.fe.apply("controller.surface_state", json!({})).unwrap()["controls"].clone()
}

#[test]
fn a_knob_learns_the_next_controller_moved_and_the_mappings_are_listed_with_unmap() {
    let mut p = song(&["Keys", "Twin", "Twin"]);
    let keys = p.tracks[0].id.clone();
    let ch = p.tracks[0].channel.clone().unwrap();
    let amp = p.edit("plugin.load", &json!({"target": ch, "device": "dev-10"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
    let mut r = rig(p, "Keys", "track");
    let vol = format!("knob:{keys}:vol");
    assert!(!has(&r, &format!("learn-{vol}")), "no Learn button until the mode is on");
    press(&mut r, "win-learn");
    // Waiting is no edit; the mapping the controller makes is one, the engine's.
    steps(&mut r, 0, "a learn started", |r| press(r, &format!("learn-{vol}")));
    assert_eq!(r.fe.requests().into_iter().rfind(|q| q["cmd"] == "midi.learn_start").unwrap()["args"], json!({"track": keys, "param": "vol"}));
    wait(&mut r, "what it waits for", |r| has(r, "learn-cancel"));
    steps(&mut r, 1, "the controller moved", |r| cc(r, 7, 90));
    wait(&mut r, "the mapping at the knob", |r| has(r, &format!("unlearn-{vol}")) && !has(r, "learn-cancel"));
    assert_eq!(mapped(&r)[0]["control"], "Keys>Volume");
    // Cancelled: the next controller maps nothing.
    let pan = format!("learn-knob:{keys}:pan");
    press(&mut r, &pan);
    wait(&mut r, "the wait", |r| has(r, "learn-cancel"));
    press(&mut r, "learn-cancel");
    steps(&mut r, 0, "a controller after Cancel", |r| cc(r, 8, 1));
    // The controller moves the knob: no step, and the knob shown follows without being asked for again and again.
    steps(&mut r, 0, "the controller's move", |r| cc(r, 7, 0));
    wait(&mut r, "the knob at its bottom", |r| said(r, &vol).starts_with("0"));
    // A knob of a deeper page, and one of a track that shares its name.
    press(&mut r, "win-page-env");
    press(&mut r, &format!("learn-knob:{keys}:env.vol.attack"));
    steps(&mut r, 1, "the attack", |r| cc(r, 20, 1));
    let twin = r.track("Twin").id;
    r.run(Command::SelectTrack(twin));
    r.settle();
    press(&mut r, "win-page-main");
    press(&mut r, &format!("learn-knob:trk-{twin}:vol"));
    steps(&mut r, 1, "one of two of a name", |r| cc(r, 21, 1));
    assert_eq!(mapped(&r)[2]["track"], json!(format!("trk-{twin}")));
    for _ in 0..2 {
        r.ctrl('z', false);
        r.settle();
    }
    // A device's parameter in the inspector, by its place.
    r.run(Command::SelectTrack(keys[4..].parse().unwrap()));
    r.run(Command::ShowDevice(Some((ch.clone(), amp.clone()))));
    r.settle();
    press(&mut r, &format!("learn-{ch}-{amp}-1"));
    steps(&mut r, 1, "mapped", |r| cc(r, 9, 1));
    assert_eq!((&mapped(&r)[1]["track"], &mapped(&r)[1]["parameter"]), (&json!(ch), &json!(format!("{amp}/1"))));
    // The list has both, each with Unmap; soft takeover is the engine's flag.
    r.run(Command::Desk(DeskCmd::View("control")));
    r.settle();
    press(&mut r, "ctl-soft-1");
    assert_eq!(mapped(&r)[1]["soft_takeover"], true);
    steps(&mut r, 1, "the own knob unmapped", |r| press(r, "ctl-unmap-0"));
    assert_eq!(mapped(&r).as_array().unwrap().len(), 1);
    steps(&mut r, 1, "the device's", |r| press(r, "ctl-unmap-0"));
    assert!(mapped(&r).as_array().unwrap().is_empty() && !has(&r, "ctl-unmap-0"));
    r.ctrl('z', false);
    r.settle();
    assert!(has(&r, "ctl-unmap-0"), "an undo brings the mapping back");
    // Leaving the mode ends a learn under way.
    r.fe.apply("midi.learn_start", json!({"target": "Keys>Volume"})).unwrap();
    wait(&mut r, "the learn", |r| has(r, "learn-cancel"));
    press(&mut r, "midi-learn");
    assert_eq!(r.fe.apply("midi.learn_get_state", json!({})).unwrap()["learning"], false);
    for (view, tab) in [("track", "Devices > Track"), ("control", "Devices > Control")] {
        r.rt.update(|s, _| s.desk.choose(crate::learn::MODE, "on"));
        r.run(Command::Desk(DeskCmd::View(view)));
        r.settle();
        let v = crate::a11y_tests::violations(&r.rt, tab);
        assert!(v.is_empty(), "{v:#?}");
    }
}

#[test]
fn a_song_controllers_knob_and_the_songs_tempo_learn_a_controller_and_follow_it() {
    let mut r = rig(song(&["Bass"]), "Bass", "control");
    // The engine calls the knobs of both controllers the same: it is told which by its place.
    for (i, n) in ["Slow", "Wobble"].into_iter().enumerate() {
        press(&mut r, "ctl-add");
        r.fe.apply("songcontroller.rename", json!({"index": i, "name": n})).unwrap();
    }
    r.settle();
    let speed = "knob:ctl-1:speed";
    assert!(!has(&r, &format!("learn-{speed}")) && !has(&r, "learn-song-tempo"), "no Learn button until the mode is on");
    press(&mut r, "midi-learn");
    steps(&mut r, 0, "a learn started", |r| press(r, &format!("learn-{speed}")));
    assert_eq!(r.fe.requests().into_iter().rfind(|q| q["cmd"] == "midi.learn_start").unwrap()["args"], json!({"index": 1, "param": "speed"}));
    wait(&mut r, "what it waits for", |r| has(r, "learn-cancel"));
    steps(&mut r, 1, "the controller moved", |r| cc(r, 30, 1));
    wait(&mut r, "the mapping at the knob", |r| has(r, &format!("unlearn-{speed}")));
    assert!(!has(&r, "unlearn-knob:ctl-0:speed"), "the other LFO's knob is not mapped");
    steps(&mut r, 0, "the controller's move", |r| cc(r, 30, 127));
    wait(&mut r, "the knob at its top", |r| said(r, speed).starts_with("20"));
    // The tempo: named, and the transport follows it.
    press(&mut r, "learn-song-tempo");
    wait(&mut r, "the tempo's wait", |r| has(r, "learn-cancel"));
    steps(&mut r, 1, "the tempo's controller", |r| cc(r, 31, 1));
    wait(&mut r, "the tempo's mapping", |r| has(r, "unlearn-song-tempo"));
    assert!(!has(&r, "unlearn-song-pitch") && !has(&r, "unlearn-song-volume"));
    steps(&mut r, 0, "the tempo moved", |r| cc(r, 31, 0));
    wait(&mut r, "the tempo at its least", |r| r.rt.state.project.tempo as i64 == 10);
    assert_eq!(mapped(&r).as_array().unwrap().iter().map(|m| json!([m["index"], m["param"], m["track"], m["control"]])).collect::<Vec<_>>(),
        [json!([1, "speed", null, "LFO Controller>Oscillator speed"]), json!([null, null, null, "Tempo"])]);
    let named = |r: &Rig, n: &str| crate::a11y_tests::tree_nodes(&r.rt).iter().any(|x| x["name"].as_str().is_some_and(|x| x.starts_with(&format!("Mapped: {n} (CC "))));
    wait(&mut r, "the list to name the controller", |r| named(r, "Wobble>Oscillator speed") && named(r, "Tempo"));
    let v = crate::a11y_tests::violations(&r.rt, "Devices > Control in MIDI learn");
    assert!(v.is_empty(), "{v:#?}");
    steps(&mut r, 1, "the knob off its controller", |r| press(r, &format!("unlearn-{speed}")));
    steps(&mut r, 1, "the tempo off its controller", |r| press(r, "unlearn-song-tempo"));
    assert_eq!(mapped(&r), json!([]));
}

#[test]
fn a_mixer_strips_fader_and_pan_learn_a_controller_and_follow_it() {
    let p = song(&["Keys"]);
    let ch = p.tracks[0].channel.clone().unwrap();
    let mut r = rig(p, "Keys", "track");
    let t = r.track("Keys").id;
    r.run(Command::ShowMixer);
    r.settle();
    let (fader, pan) = (format!("fader-{t}"), format!("pan-{t}"));
    assert!(!has(&r, &format!("learn-{fader}")), "no Learn button until the mode is on");
    press(&mut r, "mixer-learn");
    steps(&mut r, 0, "a learn started", |r| press(r, &format!("learn-{fader}")));
    wait(&mut r, "what it waits for", |r| has(r, "learn-cancel"));
    steps(&mut r, 1, "the fader's mapping", |r| cc(r, 30, 64));
    wait(&mut r, "the mapping at the fader", |r| has(r, &format!("unlearn-{fader}")));
    press(&mut r, &format!("learn-{pan}"));
    wait(&mut r, "the pan's wait", |r| has(r, "learn-cancel"));
    steps(&mut r, 1, "the pan's mapping", |r| cc(r, 31, 64));
    assert_eq!((&mapped(&r)[0]["track"], &mapped(&r)[0]["param"], &mapped(&r)[1]["param"]), (&json!(ch), &json!("volume"), &json!("pan")));
    // The strip follows the controller by the engine's event alone: no step, and the mixer is not read again.
    let reads = r.fe.count("mixer.get_state");
    steps(&mut r, 0, "the controllers' moves", |r| {
        cc(r, 30, 127);
        cc(r, 31, 0);
    });
    wait(&mut r, "the strip", |r| said(r, &fader).starts_with("6.0 dB") && said(r, &pan) == "pan 100% left");
    assert_eq!(r.fe.count("mixer.get_state"), reads);
    let v = crate::a11y_tests::violations(&r.rt, "Mixer in MIDI learn");
    assert!(v.is_empty(), "{v:#?}");
    steps(&mut r, 1, "Unmap", |r| press(r, &format!("unlearn-{fader}")));
    assert_eq!(mapped(&r).as_array().unwrap().len(), 1);
    press(&mut r, "mixer-learn");
    assert!(!has(&r, &format!("learn-{pan}")));
}

#[test]
fn step_input_takes_the_notes_of_a_midi_keyboard_at_the_same_cursor() {
    use crate::tools_ui::TCmd;
    let mut p = song(&["Keys"]);
    let t = p.tracks[0].id.clone();
    let clip = p.edit("clip.add", &json!({"track": t, "position": 0, "length": 384})).unwrap().unwrap()["clip"].as_str().unwrap().to_string();
    let mut r = rig(p, "Keys", "instrument");
    let port = zene_link::fake::prefs::INPUTS[0];
    // The keyboard is chosen per track, one undo step.
    steps(&mut r, 1, "a MIDI input", |r| press(r, &format!("ins-in-{port}")));
    assert_eq!(r.fe.requests().into_iter().rfind(|q| q["cmd"] == "midi.reconnect_set").unwrap()["args"], json!({"port": t, "name": port}));
    r.run(Command::Desk(DeskCmd::Show(false)));
    r.run(Command::OpenPianoRoll(clip[5..].parse().unwrap()));
    r.run(Command::Seek(0));
    r.settle();
    let engine = |r: &Rig| r.fe.apply("note.step_input_get", json!({"clip": clip})).unwrap();
    let send = |r: &mut Rig, bytes: [i64; 3]| { r.fe.apply("midi.test_inject", json!({"bytes": bytes})).unwrap(); };
    let play = |r: &mut Rig, k: i64| { send(r, [0x90, k, 100]); send(r, [0x80, k, 0]); };
    let notes = |r: &Rig| r.fe.project().notes.iter().filter(|n| n.clip == clip).map(|n| (n.position, n.key)).collect::<Vec<_>>();
    play(&mut r, 50);
    assert!(notes(&r).is_empty(), "no step input, no notes");
    let d = r.fe.undo_depth();
    r.run(Command::Tools(TCmd::StepInput));
    wait(&mut r, "the engine's step input on", |r| engine(r)["enabled"] == true);
    assert_eq!(r.fe.undo_depth(), d, "the mode is no undo step");
    assert!(r.rt.state.status.starts_with("Step input on"), "{}", r.rt.state.status);
    let g = r.rt.state.grid(false) / 10;
    let at = |r: &Rig| r.rt.state.tools.ctl.cursor / 10;
    // Two keys of the MIDI keyboard, a rest, a computer key, and a MIDI key after it.
    for (i, k) in [60, 64].into_iter().enumerate() {
        play(&mut r, k);
        wait(&mut r, "the cursor to follow the key", |r| at(r) == (i as i64 + 1) * g);
    }
    r.key(Key::Right, Mods::default());
    wait(&mut r, "the rest at the engine", |r| engine(r)["cursor"] == 3 * g);
    r.key(Key::Text("q".into()), Mods::default());
    wait(&mut r, "the computer key at the engine", |r| engine(r)["cursor"] == 4 * g);
    r.settle();
    play(&mut r, 67);
    wait(&mut r, "the last key", |r| at(r) == 5 * g);
    assert_eq!(notes(&r), [(0, 60), (g, 64), (3 * g, 60), (4 * g, 67)]);
    assert_eq!(r.fe.undo_depth() - d, 4, "a step a key");
    // Two keys held together: one step, one undo, at one place.
    send(&mut r, [0x90, 72, 100]);
    send(&mut r, [0x90, 76, 60]);
    r.settle();
    assert_eq!(notes(&r).len(), 4, "still held");
    send(&mut r, [0x80, 72, 0]);
    send(&mut r, [0x80, 76, 0]);
    wait(&mut r, "the chord", |r| at(r) == 6 * g);
    r.settle();
    assert_eq!(notes(&r)[4..], [(5 * g, 72), (5 * g, 76)]);
    assert_eq!(r.fe.undo_depth() - d, 5, "a chord is one step");
    // Leaving the mode ends it there too.
    r.key(Key::Escape, Mods::default());
    wait(&mut r, "the engine's step input off", |r| engine(r)["enabled"] == false);
    play(&mut r, 70);
    assert_eq!(notes(&r).len(), 6);
    assert!(r.reconcile().is_empty());
}

fn name_of(r: &Rig, key: &str) -> String {
    crate::a11y_tests::tree_nodes(&r.rt).iter().find(|n| n["key"] == key).map(|n| n["name"].as_str().unwrap_or("").to_string()).unwrap_or_default()
}

#[test]
fn an_exports_bit_rate_compression_and_repeats_reach_the_engine_from_the_dialog_the_queue_and_the_presets() {
    use crate::export::ExportCmd;
    use crate::proj::{ProjCmd, ProjView};
    let dir = std::env::temp_dir().join(format!("zene-w19-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let mut p = song(&["Keys"]);
    let t = p.tracks[0].id.clone();
    p.edit("clip.add", &json!({"track": t, "position": 0, "length": 384})).unwrap().unwrap();
    let mut r = rig(p, "Keys", "track");
    let ex = |r: &mut Rig, c: ExportCmd| { r.run(Command::Export(c)); r.settle(); };
    let sent = |r: &Rig, cmd: &str| r.fe.requests().into_iter().rfind(|q| q["cmd"] == cmd).unwrap()["args"].clone();
    // The question: a WAV has neither; an MP3 the engine's bit rates; a FLAC its levels.
    ex(&mut r, ExportCmd::Open);
    assert!(!has(&r, "render-bit-rate-set") && !has(&r, "render-level-set"));
    ex(&mut r, ExportCmd::Format("flac".into()));
    assert!(has(&r, "render-level-0") && has(&r, "render-level-8") && !has(&r, "render-level-9"));
    ex(&mut r, ExportCmd::Format("mp3".into()));
    assert!(name_of(&r, "render-bit-rate-set").ends_with("160") && has(&r, "render-bit-rate-320") && !has(&r, "render-level-0"));
    press(&mut r, "render-bit-rate-192");
    ex(&mut r, ExportCmd::Bars("1".into(), "2".into()));
    ex(&mut r, ExportCmd::Repeats("3".into()));
    ex(&mut r, ExportCmd::Path(dir.join("a.mp3").display().to_string()));
    let v = crate::a11y_tests::violations(&r.rt, "Render / Export");
    assert!(v.is_empty(), "{v:#?}");
    ex(&mut r, ExportCmd::Start);
    wait(&mut r, "the render sent", |r| r.fe.count("render.render") == 1);
    let a = sent(&r, "render.render");
    assert_eq!((&a["bit_rate"], &a["loop_repeats"], a.get("compression_level")), (&json!(192), &json!(3), None));
    wait(&mut r, "its end", |r| r.rt.state.engine.renderer_ref().is_some_and(|x| x.job.is_none()));
    // A preset with an encoder of its own, applied: the question's "as set" is the preset's.
    ex(&mut r, ExportCmd::CloseDialog);
    let pc = |r: &mut Rig, c: ProjCmd| { r.run(Command::Proj(c)); r.settle(); };
    pc(&mut r, ProjCmd::Show(Some(ProjView::Render)));
    for (k, v) in [("rp.name", "Small"), ("rp.rate", "48000")] {
        pc(&mut r, ProjCmd::Set(k.into(), v.into()));
    }
    for k in ["pc-rp.bit_depth-24", "pc-rp.stereo_mode-stereo", "pc-rp.bit_rate-64", "pc-rp.level-8", "rp-add"] {
        press(&mut r, k);
    }
    assert_eq!(sent(&r, "export.preset_add"), json!({"name": "Small", "sample_rate": 48000, "bit_depth": "24", "stereo_mode": "stereo", "bit_rate": 64, "compression_level": 8}));
    assert!(name_of(&r, "preset-Small").ends_with(", 64 kbit/s, FLAC level 8"), "{}", name_of(&r, "preset-Small"));
    ex(&mut r, ExportCmd::Open);
    ex(&mut r, ExportCmd::Preset(Some("Small".into())));
    ex(&mut r, ExportCmd::Format("ogg".into()));
    wait(&mut r, "the preset's bit rate", |r| name_of(r, "render-bit-rate-set").ends_with("64"));
    ex(&mut r, ExportCmd::CloseDialog);
    // The queue and the stems: the setting of the format chosen, and no other.
    pc(&mut r, ProjCmd::Set("re.queue_out".into(), dir.join("q.flac").display().to_string()));
    press(&mut r, "pc-re.format-mp3");
    press(&mut r, "pc-re.bit_rate-256");
    press(&mut r, "pc-re.format-flac");
    press(&mut r, "pc-re.level-2");
    press(&mut r, "re-queue");
    let a = sent(&r, "render.queue_add");
    assert_eq!((&a["compression_level"], a.get("bit_rate")), (&json!(2), None));
    assert!(name_of(&r, "job-1").contains("q.flac, FLAC level 2"), "{}", name_of(&r, "job-1"));
    pc(&mut r, ProjCmd::Set("re.stems_dir".into(), dir.join("stems").display().to_string()));
    press(&mut r, "pc-re.level-as set");
    press(&mut r, "re-stems");
    assert!(sent(&r, "render.stems").get("compression_level").is_none());
    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn a_chain_preset_is_renamed_in_its_row_and_a_taken_name_is_refused_in_the_engines_words() {
    let mut p = song(&["Keys"]);
    let ch = p.tracks[0].channel.clone().unwrap();
    let amp = p.edit("plugin.load", &json!({"target": ch, "device": "dev-10"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
    for n in ["Warm: bright", "Dark"] {
        p.edit("chain.save", &json!({"target": ch, "name": n})).unwrap();
    }
    let mut r = rig(p, "Keys", "device");
    r.run(Command::ShowDevice(Some((ch, amp))));
    r.settle();
    let names = |r: &Rig| get(r, "chain.list", json!({}))["presets"].as_array().unwrap().iter().map(|x| x["name"].as_str().unwrap().to_string()).collect::<Vec<_>>();
    steps(&mut r, 1, "a rename", |r| typed(r, "chain-name:Warm: bright", "Air"));
    assert_eq!(r.fe.requests().into_iter().rfind(|q| q["cmd"] == "chain.rename").unwrap()["args"], json!({"name": "Warm: bright", "to": "Air"}));
    assert_eq!(names(&r), ["Air", "Dark"]);
    steps(&mut r, 0, "a taken name", |r| typed(r, "chain-name:Air", "Dark"));
    assert!(r.rt.state.status.contains("already holds a chain preset called 'Dark'"), "{}", r.rt.state.status);
    let n = r.fe.count("chain.rename");
    steps(&mut r, 0, "its own name", |r| typed(r, "chain-name:Air", "Air"));
    assert_eq!(r.fe.count("chain.rename"), n);
    r.key(Key::Escape, Mods::default());
    r.ctrl('z', false);
    r.settle();
    assert_eq!(names(&r), ["Warm: bright", "Dark"]);
}
