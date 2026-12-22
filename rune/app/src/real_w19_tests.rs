//! W19 on the real engine (gated on `ZENE_ENGINE_BIN`, `build/zene-w8`; the shared W8 rig: a sandboxed engine, Dummy
//! audio, NO SOUND). MIDI comes from the engine's own in-process test client (`Rig::start_midi`, `midi.test_inject`):
//! no port of the machine is opened. A second connection makes each fixture and reads the engine afresh after each
//! act; the undo steps of every act are measured and kept in `$ZENE_ENGINE_EVIDENCE/real-w19-*/evidence.json`.

use rune::{Key, Mods};
use serde_json::{Value, json};

use crate::auto_lanes::ui_id;
use crate::command::Command;
use crate::desk::DeskCmd;
use crate::real_w8_rig::Rig;

/// Frames until `ok` (events and the desk's reads arrive in their own time), bounded.
fn until(r: &mut Rig, what: &str, ok: impl Fn(&Rig) -> bool) {
    let t0 = std::time::Instant::now();
    while !ok(r) {
        assert!(t0.elapsed() < std::time::Duration::from_secs(30), "waited 30 s for {what}; status {}", r.rt.state.status);
        r.frame();
    }
    r.settle();
}

fn shown(r: &mut Rig, key: &str) {
    until(r, &format!("the control {key}"), |r| r.rt.find(key).is_some());
}

fn view(r: &mut Rig, track: &str, view: &'static str) {
    let t = ui_id(track);
    until(r, &format!("{track} in the UI"), |r| r.rt.state.project.tracks.iter().any(|x| x.id == t));
    r.run(Command::SelectTrack(t));
    r.run(Command::Desk(DeskCmd::View(view)));
}

fn press(r: &mut Rig, key: &str) {
    shown(r, key);
    r.press(key);
}

fn typed(r: &mut Rig, key: &str, text: &str) {
    press(r, key);
    let t = text.to_string();
    r.rt.update(move |s, _| s.desk.edit = rune::TextEdit::new(&t));
    let f = format!("edit-{key}");
    shown(r, &f);
    r.focus(&f);
    r.key(Key::Enter, Mods::default());
}

/// Act through `go`, assert the engine's undo steps, and keep them for the evidence.
fn step(r: &mut Rig, log: &mut Vec<Value>, what: &str, want: i64, go: impl FnOnce(&mut Rig)) {
    let d = r.depth();
    go(r);
    let made = r.depth() - d;
    log.push(json!({"act": what, "undo_steps": made, "status": r.rt.state.status}));
    assert_eq!(made, want, "undo steps of {what}; status {}", r.rt.state.status);
}

fn instrument(r: &Rig, name: &str) -> String {
    r.call("track.add", json!({"type": "instrument", "name": name, "instrument": "tripleoscillator"}))["id"].as_str().unwrap().into()
}

fn val(r: &Rig, t: &str, p: &str) -> f64 {
    r.call("track.param_get", json!({"track": t, "param": p}))["value"].as_f64().unwrap()
}

/// The pointer goes up `from`..=`to` steps of 3 px above `at`, a few frames each.
fn turn(r: &mut Rig, at: (f32, f32), from: i32, to: i32) {
    for i in from..=to {
        r.rt.pointer_move(at.0, at.1 - i as f32 * 3.0);
        for _ in 0..3 { r.frame(); }
    }
}

#[test]
fn real_engine_knobs_are_heard_while_they_turn_and_controllers_take_a_tracks_own() {
    let Some(mut r) = Rig::start("real-w19-knobs") else { return };
    let mut log = Vec::new();
    let lead = instrument(&r, "Lead");
    view(&mut r, &lead, "track");
    let k = format!("knob:{lead}:vol");
    shown(&mut r, &k);
    let (d, at) = (r.depth(), r.at(&k));
    r.rt.pointer_move(at.0, at.1);
    r.rt.pointer_down(at.0, at.1);
    turn(&mut r, at, 1, 5);
    let during = val(&r, &lead, "vol");
    assert!(during > 100.0, "the engine has the value before the knob is let go: {during}");
    let one = r.depth() - d;
    // Held still for longer than the engine's 400 ms: a second engine step, and still one Undo here.
    std::thread::sleep(std::time::Duration::from_millis(600));
    turn(&mut r, at, 6, 10);
    r.rt.pointer_up(at.0, at.1 - 30.0);
    r.settle();
    let (after, held) = (val(&r, &lead, "vol"), r.depth() - d);
    assert_eq!((one, held, after), (1, 2, 140.0));
    r.ctrl('z', false);
    until(&mut r, "the whole turn undone", |r| r.depth() == d);
    assert_eq!(val(&r, &lead, "vol"), 100.0);
    r.ctrl('z', true);
    until(&mut r, "and done again", |r| r.depth() == d + 2);
    assert_eq!(val(&r, &lead, "vol"), after);
    log.push(json!({"act": "a turn of the volume, held still for 600 ms", "engine_steps": held, "during": during, "after": after}));
    // An undo leaves the default alone: Reset still goes to 100.
    step(&mut r, &mut log, "reset", 1, |r| press(r, &format!("{k}-reset")));
    assert_eq!(val(&r, &lead, "vol"), 100.0);
    // The shapes are the engine's own names.
    press(&mut r, "win-page-env");
    step(&mut r, &mut log, "an LFO's shape", 1, |r| press(r, &format!("knob:{lead}:env.vol.lfo.wave-5")));
    assert_eq!(val(&r, &lead, "env.vol.lfo.wave"), 5.0);

    // The controller rack: a knob of it while it turns, then a track's own knob connected.
    press(&mut r, "win-controllers");
    step(&mut r, &mut log, "add an LFO", 1, |r| press(r, "ctl-add"));
    let ctl = |r: &Rig| r.call("songcontroller.list", json!({}))["controllers"][0].clone();
    let speed = "knob:ctl-0:speed";
    shown(&mut r, speed);
    let (d, at) = (r.depth(), r.at(speed));
    r.rt.pointer_move(at.0, at.1);
    r.rt.pointer_down(at.0, at.1);
    turn(&mut r, at, 1, 4);
    let during = ctl(&r)["params"][1]["value"].as_f64().unwrap();
    r.rt.pointer_up(at.0, at.1 - 12.0);
    r.settle();
    assert!(during > 2.0, "{during}");
    assert_eq!(r.depth() - d, 1);
    press(&mut r, "ctl-param-own-pan");
    step(&mut r, &mut log, "connect the track's panning", 1, |r| press(r, "ctl-connect-0"));
    press(&mut r, "ctl-dev-inst");
    press(&mut r, "ctl-param-inst-0");
    step(&mut r, &mut log, "connect the instrument's", 1, |r| press(r, "ctl-connect-0"));
    assert_eq!(ctl(&r)["drives"], json!(["Lead>Panning", "Lead>>Osc 1 volume"]));
    shown(&mut r, "ctl-drive-0-1");
    step(&mut r, &mut log, "disconnect from the list", 1, |r| press(r, "ctl-drive-off-0-0"));
    assert_eq!(ctl(&r)["drives"], json!(["Lead>>Osc 1 volume"]));
    step(&mut r, &mut log, "undo it", -1, |r| r.ctrl('z', false));
    assert_eq!(ctl(&r)["connections"], 2);
    press(&mut r, "ctl-dev-own");
    press(&mut r, "ctl-param-own-pan");
    step(&mut r, &mut log, "disconnect the picked one", 1, |r| press(r, "ctl-disconnect"));
    assert_eq!(ctl(&r)["drives"], json!(["Lead>>Osc 1 volume"]));
    let ev = json!({"engine": r.call("control.version", json!({})), "controller": ctl(&r), "acts": log});
    r.finish("knobs.zene", &ev);
}

/// The smallest amp model the engine loads: one WaveNet layer, trained at `rate`.
fn amp_model(dir: &std::path::Path, name: &str, rate: i64) -> String {
    let m = json!({"architecture": "WaveNet", "sample_rate": rate, "config": {"layers": [{"input_size": 1, "condition_size": 1, "head_size": 1, "head_bias": false,
        "channels": 1, "bottleneck": 1, "kernel_size": 1, "dilations": [1], "layer1x1": {"active": false}}]}, "weights": [0, 0, 0, 0, 0, 1]});
    let f = dir.join(name);
    std::fs::write(&f, m.to_string()).unwrap();
    f.to_str().unwrap().into()
}

/// Wait until the screen reads `text` for `key`.
fn says(r: &mut Rig, key: &str, text: &str) {
    until(r, &format!("{key} to say {text}"), |r| crate::a11y_tests::tree_nodes(&r.rt).iter().any(|n| n["key"] == key && n["name"].as_str().is_some_and(|v| v.contains(text))));
}

#[test]
fn real_engine_an_amps_card_opens_a_model_and_says_what_became_of_it() {
    let Some(mut r) = Rig::start("real-w19-amp") else { return };
    let mut log = Vec::new();
    let gtr = instrument(&r, "Gtr");
    let ch = r.call("mixer.add_channel", json!({}))["channel"].as_str().unwrap().to_string();
    r.call("track.set_mixer_channel", json!({"track": gtr, "channel": ch}));
    let nam = r.call("plugin.list", json!({"kind": "effect"}))["devices"].as_array().unwrap().iter().find(|d| d["name"] == "neuralamp").unwrap()["id"].clone();
    r.call("rack.add_chain", json!({"channel": ch}));
    let load = |a: Value| r.call("plugin.load", a)["id"].as_str().unwrap().to_string();
    let (own, par, onto) = (load(json!({"target": ch, "device": nam})), load(json!({"target": ch, "device": nam, "chain": 1})), load(json!({"target": gtr, "device": nam})));
    let (good, bad) = (amp_model(&r.ev, "clean.nam", 44100), amp_model(&r.ev, "hot.nam", 48000));
    view(&mut r, &gtr, "chain");
    let mut lines = Vec::new();
    for id in [&own, &par, &onto] {
        let (line, open) = (format!("card-model-{id}"), format!("more-model-{id}"));
        shown(&mut r, &line);
        says(&mut r, &line, "no model loaded");
        press(&mut r, &format!("card-more-{id}"));
        let f = good.clone();
        r.rt.update(move |s, _| s.proj.set_text(crate::drum_ui::FILE, &f));
        step(&mut r, &mut log, "open a model", 1, |r| press(r, &open));
        // Nothing but the card's own reads tells it that the load ended.
        says(&mut r, &line, "loaded clean.nam [WaveNet]");
        let f = bad.clone();
        r.rt.update(move |s, _| s.proj.set_text(crate::drum_ui::FILE, &f));
        step(&mut r, &mut log, "one of another rate", 1, |r| press(r, &open));
        says(&mut r, &line, "hot.nam: load refused: model trained at 48000 Hz");
        step(&mut r, &mut log, "undo", -1, |r| r.ctrl('z', false));
        says(&mut r, &line, "loaded clean.nam");
        lines.push(line);
    }
    r.rt.update(|s, _| s.proj.set_text(crate::drum_ui::FILE, "/etc/hostname.txt"));
    let d = r.depth();
    press(&mut r, &format!("more-model-{onto}"));
    until(&mut r, "the refusal", |r| r.rt.state.status.contains("must be an absolute path to an existing file"));
    assert_eq!(r.depth(), d);
    let ev = json!({"rack": r.call("rack.get_state", json!({"channel": ch}))["chains"], "track": r.call("dsp.get_state", json!({"target": gtr})), "acts": log});
    r.finish("amp.zene", &ev);
}

fn play(r: &Rig, bytes: [i64; 3]) {
    r.call("midi.test_inject", json!({"bytes": bytes}));
}

#[test]
fn real_engine_knobs_learn_a_midi_controller_and_the_mappings_are_unmapped() {
    let Some(mut r) = Rig::start_midi("real-w19-learn") else { return };
    let mut log = Vec::new();
    let keys = instrument(&r, "Keys");
    let ch = r.call("mixer.add_channel", json!({}))["channel"].as_str().unwrap().to_string();
    r.call("track.set_mixer_channel", json!({"track": keys, "channel": ch}));
    let amp = r.call("plugin.list", json!({"kind": "effect"}))["devices"].as_array().unwrap().iter().find(|d| d["name"] == "amplifier").unwrap()["id"].clone();
    let own = r.call("plugin.load", json!({"target": ch, "device": amp}))["id"].as_str().unwrap().to_string();
    r.call("rack.add_chain", json!({"channel": ch}));
    let par = r.call("plugin.load", json!({"target": ch, "device": amp, "chain": 1}))["id"].as_str().unwrap().to_string();
    let maps = |r: &Rig| r.call("controller.surface_state", json!({}))["controls"].clone();
    view(&mut r, &keys, "track");
    press(&mut r, "win-learn");
    // A track's own knob: waiting is no step, the controller's mapping is one.
    let k = format!("knob:{keys}:vol");
    step(&mut r, &mut log, "learn the volume", 0, |r| press(r, &format!("learn-{k}")));
    shown(&mut r, "learn-cancel");
    let d = r.depth();
    play(&r, [0xB0, 7, 100]);
    shown(&mut r, &format!("unlearn-{k}"));
    assert_eq!((r.depth() - d, &maps(&r)[0]["control"], &maps(&r)[0]["controller"]), (1, &json!("Keys>Volume"), &json!(7)));
    // The controller moves the knob; no event says so, the shown knob follows all the same.
    play(&r, [0xB0, 7, 20]);
    until(&mut r, "the controller at the engine", |r| val(r, &keys, "vol") < 60.0);
    let v = val(&r, &keys, "vol");
    until(&mut r, "the knob to follow the controller", |r| crate::a11y_tests::tree_nodes(&r.rt).iter().any(|n| n["key"] == k.as_str() && n["value"].as_str().is_some_and(|x| x.starts_with(&format!("{v:.1}")))));
    assert_eq!(r.depth() - d, 1, "a controller's moves are no steps");
    // Cancelled, the next controller maps nothing.
    press(&mut r, &format!("learn-knob:{keys}:pan"));
    shown(&mut r, "learn-cancel");
    press(&mut r, "learn-cancel");
    until(&mut r, "the learn over", |r| r.rt.find("learn-cancel").is_none());
    play(&r, [0xB0, 8, 1]);
    assert_eq!(maps(&r).as_array().unwrap().len(), 1);
    // A device's parameter, in the inspector.
    let (ch2, own2) = (ch.clone(), own.clone());
    r.run(Command::ShowDevice(Some((ch2, own2))));
    press(&mut r, &format!("learn-{ch}-{own}-5"));
    shown(&mut r, "learn-cancel");
    play(&r, [0xB0, 9, 1]);
    shown(&mut r, &format!("unlearn-{ch}-{own}-5"));
    assert_eq!((&maps(&r)[1]["track"], &maps(&r)[1]["parameter"], &maps(&r)[1]["controller"]), (&json!(ch), &json!(format!("{own}/5")), &json!(9)));
    // A device on a parallel chain, in its card.
    r.run(Command::Desk(DeskCmd::View("chain")));
    press(&mut r, &format!("card-params-{par}"));
    let deep = format!("knob:{ch}/{par}:5");
    press(&mut r, &format!("learn-{deep}"));
    shown(&mut r, "learn-cancel");
    play(&r, [0xB0, 10, 1]);
    shown(&mut r, &format!("unlearn-{deep}"));
    // A strip's fader in the mixer: the engine says each move, and the strip follows it.
    r.run(Command::ShowMixer);
    let strip = r.rt.state.project.tracks.iter().find(|t| t.name == "Keys").unwrap().id;
    let fader = format!("fader-{strip}");
    press(&mut r, &format!("learn-{fader}"));
    shown(&mut r, "learn-cancel");
    play(&r, [0xB0, 11, 64]);
    shown(&mut r, &format!("unlearn-{fader}"));
    let d1 = r.depth();
    play(&r, [0xB0, 11, 127]);
    until(&mut r, "the fader to follow", |r| crate::a11y_tests::tree_nodes(&r.rt).iter().any(|n| n["key"] == fader.as_str() && n["value"].as_str().is_some_and(|x| x.starts_with("6.0 dB"))));
    assert_eq!(r.depth(), d1, "a controller's moves are no steps");
    let four: Vec<Value> = maps(&r).as_array().unwrap().iter().map(|m| json!([m["track"], m["param"], m["parameter"]])).collect();
    assert_eq!(four, [json!([keys, "vol", null]), json!([ch, null, format!("{own}/5")]), json!([ch, null, format!("{par}/5")]), json!([ch, "volume", null])]);
    for _ in 0..2 {
        r.run(Command::Undo);
    }
    assert_eq!(maps(&r).as_array().unwrap().len(), 2);
    // The list: soft takeover, LED feedback, Unmap; an undo brings a mapping back.
    r.run(Command::Desk(DeskCmd::View("control")));
    let i = maps(&r).as_array().unwrap().iter().position(|m| m["controller"] == 9).unwrap();
    press(&mut r, &format!("ctl-soft-{i}"));
    until(&mut r, "soft takeover", |r| maps(r)[i]["soft_takeover"] == true);
    press(&mut r, &format!("ctl-led-{i}"));
    until(&mut r, "LED feedback", |r| maps(r)[i]["feedback"] == true);
    let had = maps(&r);
    step(&mut r, &mut log, "unmap the device's", 1, |r| press(r, &format!("ctl-unmap-{i}")));
    step(&mut r, &mut log, "unmap the volume", 1, |r| press(r, "ctl-unmap-0"));
    assert_eq!(maps(&r), json!([]));
    step(&mut r, &mut log, "undo", -1, |r| r.ctrl('z', false));
    assert_eq!(maps(&r).as_array().unwrap().len(), 1);
    // The project keeps it.
    let file = r.ev.join("learned.mmp").display().to_string();
    r.call("project.save", json!({"path": file}));
    r.call("project.new", json!({}));
    assert_eq!(maps(&r), json!([]));
    r.call("project.open", json!({"path": file}));
    assert_eq!((&maps(&r)[0]["control"], &maps(&r)[0]["controller"]), (&json!("Keys>Volume"), &json!(7)));
    let ev = json!({"mappings": had, "all_four": four, "acts": log});
    r.finish("learn.zene", &ev);
}

#[test]
fn real_engine_a_song_controllers_knob_and_the_songs_own_learn_a_controller() {
    let Some(mut r) = Rig::start_midi("real-w19-learn-song") else { return };
    let mut log = Vec::new();
    let keys = instrument(&r, "Keys");
    for n in ["Slow", "Wobble"] {
        r.call("songcontroller.add", json!({"name": n}));
    }
    let maps = |r: &Rig| r.call("controller.surface_state", json!({}))["controls"].clone();
    view(&mut r, &keys, "control");
    press(&mut r, "midi-learn");
    // Each: waiting is no step, the first controller is one, and its moves are none.
    for (i, k) in ["knob:ctl-1:speed", "song-tempo", "song-pitch", "song-volume"].into_iter().enumerate() {
        step(&mut r, &mut log, &format!("learn {k}"), 0, |r| press(r, &format!("learn-{k}")));
        shown(&mut r, "learn-cancel");
        let d = r.depth();
        play(&r, [0xB0, 30 + i as i64, 64]);
        shown(&mut r, &format!("unlearn-{k}"));
        assert_eq!(r.depth() - d, 1, "{k}");
    }
    let had = maps(&r);
    assert_eq!(had.as_array().unwrap().iter().map(|m| json!([m["index"], m["param"], m["track"], m["control"]])).collect::<Vec<_>>(),
        [json!([1, "speed", null, "LFO Controller>Oscillator speed"]), json!([null, null, null, "Tempo"]), json!([null, null, null, "Master pitch"]), json!([null, null, null, "Master volume"])]);
    assert!(r.rt.find("unlearn-knob:ctl-0:speed").is_none(), "the other LFO's is not mapped");
    until(&mut r, "the list to name the controller", |r| crate::a11y_tests::tree_nodes(&r.rt).iter().any(|n| n["name"] == "Mapped: Wobble>Oscillator speed (CC 30 ch 1)"));
    let d = r.depth();
    play(&r, [0xB0, 30, 127]);
    until(&mut r, "the knob to follow", |r| crate::a11y_tests::tree_nodes(&r.rt).iter().any(|n| n["key"] == "knob:ctl-1:speed" && n["value"].as_str().is_some_and(|x| x.starts_with("20"))));
    play(&r, [0xB0, 31, 0]);
    until(&mut r, "the tempo to follow", |r| r.rt.state.project.tempo as i64 == 10);
    let settings = |r: &Rig| r.call("project.settings", json!({}));
    play(&r, [0xB0, 32, 127]);
    play(&r, [0xB0, 33, 0]);
    until(&mut r, "the song's pitch and volume at the engine", |r| settings(r)["master_pitch"] == 12 && settings(r)["master_volume"] == 0);
    assert_eq!(settings(&r)["tempo"], 10);
    assert_eq!(r.depth(), d, "a controller's moves are no steps");
    // Taken off where each stands, and an undo puts one back.
    for k in ["knob:ctl-1:speed", "song-tempo", "song-pitch", "song-volume"] {
        step(&mut r, &mut log, &format!("unmap {k}"), 1, |r| press(r, &format!("unlearn-{k}")));
    }
    assert_eq!(maps(&r), json!([]));
    step(&mut r, &mut log, "undo", -1, |r| r.ctrl('z', false));
    assert_eq!(maps(&r)[0]["control"], "Master volume");
    let ev = json!({"mappings": had, "acts": log});
    r.finish("learn-song.zene", &ev);
}

#[test]
fn real_engine_a_midi_keyboard_enters_notes_step_by_step() {
    use crate::tools_ui::TCmd;
    let Some(mut r) = Rig::start_midi("real-w19-steps") else { return };
    let mut log = Vec::new();
    let keys = instrument(&r, "Keys");
    let clip = r.call("clip.add", json!({"track": keys, "position": 0, "length": 384}))["clip"].as_str().unwrap().to_string();
    view(&mut r, &keys, "instrument");
    step(&mut r, &mut log, "the track hears the keyboard", 1, |r| press(r, "ins-in-Test keyboard"));
    r.run(Command::OpenPianoRoll(ui_id(&clip)));
    r.run(Command::Seek(0));
    r.settle();
    let engine = |r: &Rig| r.call("note.step_input_get", json!({"clip": clip}));
    let notes = |r: &Rig| {
        let v = r.call("note.list", json!({"clip": clip}));
        let mut n: Vec<(i64, i64)> = v["notes"].as_array().unwrap().iter().map(|n| (n["position"].as_i64().unwrap(), n["key"].as_i64().unwrap())).collect();
        n.sort();
        n
    };
    let d = r.depth();
    r.run(Command::Tools(TCmd::StepInput));
    until(&mut r, "the engine's step input", |r| engine(r)["enabled"] == true);
    assert_eq!(r.depth(), d);
    let g = r.rt.state.grid(false) / 10;
    let at = |r: &Rig| r.rt.state.tools.ctl.cursor / 10;
    for (i, k) in [60, 64].into_iter().enumerate() {
        play(&r, [0x90, k, 100]);
        play(&r, [0x80, k, 0]);
        until(&mut r, "the cursor to follow the key", |r| at(r) == (i as i64 + 1) * g);
    }
    r.key(Key::Right, Mods::default());
    until(&mut r, "the rest at the engine", |r| engine(r)["cursor"] == 3 * g);
    r.key(Key::Text("q".into()), Mods::default());
    until(&mut r, "the computer key at the engine", |r| engine(r)["cursor"] == 4 * g && notes(r).len() == 3);
    r.settle();
    play(&r, [0x90, 67, 100]);
    play(&r, [0x80, 67, 0]);
    until(&mut r, "the last key", |r| at(r) == 5 * g);
    let want = [(0, 60), (g, 64), (3 * g, 60), (4 * g, 67)];
    assert_eq!(notes(&r), want);
    assert_eq!(r.depth() - d, 4, "a step a key");
    // Two keys held together are one step.
    play(&r, [0x90, 72, 100]);
    play(&r, [0x90, 76, 60]);
    play(&r, [0x80, 72, 0]);
    play(&r, [0x80, 76, 0]);
    until(&mut r, "the chord", |r| at(r) == 6 * g);
    let chord = [want.as_slice(), &[(5 * g, 72), (5 * g, 76)]].concat();
    assert_eq!(notes(&r), chord);
    step(&mut r, &mut log, "undo the chord", -1, |r| r.ctrl('z', false));
    assert_eq!(notes(&r), want);
    r.key(Key::Escape, Mods::default());
    until(&mut r, "the engine's step input off", |r| engine(r)["enabled"] == false);
    play(&r, [0x90, 70, 100]);
    play(&r, [0x80, 70, 0]);
    r.settle();
    assert_eq!(notes(&r), want);
    let diff = r.reconcile();
    assert!(diff.is_empty(), "{diff:#?}");
    step(&mut r, &mut log, "undo the last key", -1, |r| r.ctrl('z', false));
    assert_eq!(notes(&r), want[..3]);
    let ev = json!({"step_input": engine(&r), "notes": notes(&r), "acts": log});
    r.finish("steps.zene", &ev);
}

#[test]
fn real_engine_an_exports_encoder_settings_shape_the_file() {
    use crate::export::{ExportCmd, RangeChoice};
    use crate::proj::{ProjCmd, ProjView};
    use zene_link::export::Outcome;
    let Some(mut r) = Rig::start("real-w19-export") else { return };
    let keys = instrument(&r, "Keys");
    let clip = r.call("clip.add", json!({"track": keys, "position": 0, "length": 384}))["clip"].clone();
    for i in 0..8 {
        r.call("note.add", json!({"clip": clip, "key": 48 + 3 * i, "position": 48 * i, "length": 48, "velocity": 100}));
    }
    r.settle();
    let ex = |r: &mut Rig, c: ExportCmd| { r.run(Command::Export(c)); r.settle(); };
    let mut files = Vec::new();
    // Each render through the question; the engine's reply and the file agree or the outcome is not Done.
    let mut render = |r: &mut Rig, name: &str, pick: &str, repeats: &str| -> (u64, Option<f64>) {
        let out = r.ev.join(name);
        ex(r, ExportCmd::Open);
        until(r, "the engine's encoder settings", |r| r.rt.state.engine.renderer_ref().is_some_and(|x| x.info.encoders.is_some() && x.info.repeats));
        ex(r, ExportCmd::Format(name.rsplit('.').next().unwrap().into()));
        ex(r, ExportCmd::Bars("1".into(), "2".into()));
        ex(r, ExportCmd::Repeats(repeats.into()));
        ex(r, ExportCmd::Path(out.display().to_string()));
        if !pick.is_empty() {
            press(r, pick);
        }
        ex(r, ExportCmd::Start);
        until(r, "the render's end", |r| r.rt.state.export.dialog.is_none() && r.rt.state.engine.renderer_ref().is_some_and(|x| x.job.is_none() && x.last.as_ref().is_some_and(|l| l.req.out == out)));
        let f = r.rt.state.engine.renderer_ref().unwrap().last.clone().unwrap();
        let Outcome::Done(rep) = &f.outcome else { panic!("{name}: {:?}", f.outcome) };
        files.push(json!({"file": name, "args": f.req.args(), "bytes": rep.bytes, "seconds": rep.duration_s}));
        (std::fs::metadata(&out).unwrap().len(), rep.duration_s)
    };
    let (small, _) = render(&mut r, "low.mp3", "render-bit-rate-64", "1");
    let (big, _) = render(&mut r, "high.mp3", "render-bit-rate-320", "1");
    assert!(big as f64 > small as f64 * 4.0, "320 against 64 kbit/s: {big} and {small} bytes");
    let (ogg_low, _) = render(&mut r, "low.ogg", "render-bit-rate-64", "1");
    let (ogg_high, _) = render(&mut r, "high.ogg", "render-bit-rate-320", "1");
    assert!(ogg_high > ogg_low, "{ogg_high} and {ogg_low}");
    let (fast, one) = render(&mut r, "fast.flac", "render-level-0", "1");
    let (best, _) = render(&mut r, "best.flac", "render-level-8", "1");
    assert!(best < fast, "level 8 against 0: {best} and {fast} bytes");
    // The two bars three times over: three times as long (checked against the expected length too).
    let (_, three) = render(&mut r, "thrice.wav", "", "3");
    assert!((three.unwrap() - 3.0 * one.unwrap()).abs() < 0.05, "{three:?} against {one:?}");
    // The whole song with its loop section played again: longer by the loop.
    ex(&mut r, ExportCmd::Open);
    ex(&mut r, ExportCmd::Format("wav".into()));
    ex(&mut r, ExportCmd::Range(RangeChoice::Song));
    let songs = r.ev.join("song.wav");
    ex(&mut r, ExportCmd::Path(songs.display().to_string()));
    ex(&mut r, ExportCmd::Repeats("2".into()));
    ex(&mut r, ExportCmd::Start);
    until(&mut r, "the song", |r| r.rt.state.engine.renderer_ref().is_some_and(|x| x.job.is_none() && x.last.as_ref().is_some_and(|l| l.req.out == songs)));
    let song = r.rt.state.engine.renderer_ref().unwrap().last.clone().unwrap();
    assert!(matches!(song.outcome, Outcome::Done(_)), "{:?}", song.outcome);
    // A preset that sets both, applied: the settings are its own.
    let pc = |r: &mut Rig, c: ProjCmd| { r.run(Command::Proj(c)); r.settle(); };
    pc(&mut r, ProjCmd::Show(Some(ProjView::Render)));
    pc(&mut r, ProjCmd::Set("rp.name".into(), "Small".into()));
    pc(&mut r, ProjCmd::Set("rp.rate".into(), "48000".into()));
    for k in ["pc-rp.bit_depth-24", "pc-rp.stereo_mode-stereo", "pc-rp.bit_rate-64", "pc-rp.level-8"] {
        press(&mut r, k);
    }
    let mut log = Vec::new();
    step(&mut r, &mut log, "save the preset", 1, |r| press(r, "rp-add"));
    let row = r.call("export.preset_list", json!({}))["presets"][0].clone();
    assert_eq!((&row["bit_rate"], &row["compression_level"]), (&json!(64), &json!(8)));
    says(&mut r, "preset-Small", "64 kbit/s, FLAC level 8");
    // The queue's row says what the job is encoded with.
    let q = r.ev.join("queued.mp3");
    pc(&mut r, ProjCmd::Set("re.queue_out".into(), q.display().to_string()));
    press(&mut r, "pc-re.format-mp3");
    press(&mut r, "pc-re.bit_rate-256");
    press(&mut r, "re-queue");
    until(&mut r, "the queued job", |r| r.call("render.queue_list", json!({}))["jobs"][0]["state"] == "done");
    let job = r.call("render.queue_list", json!({}))["jobs"][0].clone();
    assert_eq!((&job["bit_rate"], &job["compression_level"]), (&json!(256), &Value::Null));
    says(&mut r, "job-1", "queued.mp3, 256 kbit/s");
    let ev = json!({"files": files, "song": song.req.args(), "preset": row, "job": job, "acts": log});
    r.finish("export.zene", &ev);
}

#[test]
fn real_engine_a_chain_preset_is_renamed_in_its_row() {
    let Some(mut r) = Rig::start("real-w19-chain-name") else { return };
    let mut log = Vec::new();
    let keys = instrument(&r, "Keys");
    let ch = r.call("mixer.add_channel", json!({}))["channel"].as_str().unwrap().to_string();
    r.call("track.set_mixer_channel", json!({"track": keys, "channel": ch}));
    let amp = r.call("plugin.list", json!({"kind": "effect"}))["devices"].as_array().unwrap().iter().find(|d| d["name"] == "amplifier").unwrap()["id"].clone();
    let fx = r.call("plugin.load", json!({"target": ch, "device": amp}))["id"].as_str().unwrap().to_string();
    for n in ["Warm", "Dark"] {
        r.call("chain.save", json!({"target": ch, "name": n}));
    }
    let names = |r: &Rig| r.call("chain.list", json!({}))["presets"].as_array().unwrap().iter().map(|x| x["name"].as_str().unwrap().to_string()).collect::<Vec<_>>();
    view(&mut r, &keys, "device");
    r.run(Command::ShowDevice(Some((ch.clone(), fx))));
    step(&mut r, &mut log, "rename", 1, |r| typed(r, "chain-name:Warm", "Air"));
    assert_eq!(names(&r), ["Air", "Dark"]);
    shown(&mut r, "chain-name:Air");
    step(&mut r, &mut log, "a taken name", 0, |r| typed(r, "chain-name:Air", "Dark"));
    until(&mut r, "the refusal", |r| r.rt.state.status.contains("already holds a chain preset called 'Dark'"));
    r.key(Key::Escape, Mods::default());
    // The renamed one still applies.
    step(&mut r, &mut log, "apply it", 1, |r| press(r, "chainp-apply-Air"));
    step(&mut r, &mut log, "undo the apply", -1, |r| r.ctrl('z', false));
    step(&mut r, &mut log, "undo the rename", -1, |r| r.ctrl('z', false));
    assert_eq!(names(&r), ["Dark", "Warm"]);
    let ev = json!({"presets": r.call("chain.list", json!({})), "acts": log});
    r.finish("chain-name.zene", &ev);
}
