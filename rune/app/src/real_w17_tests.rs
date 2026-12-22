//! W17 on the real engine (gated on `ZENE_ENGINE_BIN`; the shared W8 rig: a sandboxed engine, Dummy audio, NO SOUND).
//! A second connection makes each fixture and reads the engine afresh after each act; the engine undo steps of every
//! act are measured and kept in the evidence (`$ZENE_ENGINE_EVIDENCE/real-w17-*/evidence.json`).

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

fn keyon(r: &mut Rig, key: &str, k: Key) {
    shown(r, key);
    r.focus(key);
    r.key(k, Mods::default());
}

fn press(r: &mut Rig, key: &str) {
    shown(r, key);
    r.press(key);
}

fn typed(r: &mut Rig, key: &str, text: &str) {
    press(r, key);
    let t = text.to_string();
    r.rt.update(move |s, _| s.desk.edit = rune::TextEdit::new(&t));
    keyon(r, &format!("edit-{key}"), Key::Enter);
}

/// Act through `go`, assert the engine's undo steps, and keep them for the evidence.
fn step(r: &mut Rig, log: &mut Vec<Value>, what: &str, want: i64, go: impl FnOnce(&mut Rig)) {
    let d = r.depth();
    go(r);
    let made = r.depth() - d;
    log.push(json!({"act": what, "undo_steps": made, "status": r.rt.state.status}));
    assert_eq!(made, want, "undo steps of {what}; status {}", r.rt.state.status);
}

fn device(r: &Rig, name: &str) -> String {
    let l = r.call("plugin.list", json!({}));
    l["devices"].as_array().unwrap().iter().find(|d| d.to_string().to_lowercase().contains(name)).unwrap_or_else(|| panic!("no plugin {name}"))["id"].as_str().unwrap().into()
}

fn add(r: &Rig, kind: &str, name: &str) -> String {
    r.call("track.add", json!({"type": kind, "name": name}))["id"].as_str().unwrap().into()
}

/// A knob's value on the engine, read afresh.
fn val(r: &Rig, t: &str, p: &str) -> f64 {
    r.call("track.param_get", json!({"track": t, "param": p}))["value"].as_f64().unwrap()
}

/// What the control shows, against a value.
fn shows(r: &mut Rig, key: &str, text: &str) {
    let (k, t) = (key.to_string(), text.to_string());
    until(r, &format!("{key} to show {text}"), move |r| crate::a11y_tests::tree_nodes(&r.rt).iter().any(|n| n["key"] == k.as_str() && n["value"].as_str().is_some_and(|v| v == t)));
}

#[test]
fn real_engine_a_tracks_window_sets_its_own_knobs() {
    let Some(mut r) = Rig::start("real-w17-track-window") else { return };
    let mut log = Vec::new();
    let (lead, take) = (add(&r, "instrument", "Lead"), add(&r, "sample", "Take"));
    r.call("plugin.load", json!({"target": lead, "device": device(&r, "tripleosc")}));
    view(&mut r, &lead, "track");
    let k = |p: &str| format!("knob:{lead}:{p}");
    // Every knob the engine lists is drawn, by key, on its page.
    let rows = r.call("track.param_list", json!({"track": lead}));
    for p in rows["params"].as_array().unwrap().iter().filter_map(|p| p["param"].as_str()).filter(|p| !p.contains('.')) {
        shown(&mut r, &k(p));
    }
    step(&mut r, &mut log, "pitch range by a key", 1, |r| keyon(r, &k("pitchrange"), Key::Up));
    assert_eq!(val(&r, &lead, "pitchrange"), 2.0);
    step(&mut r, &mut log, "volume by a drag", 1, |r| { shown(r, &k("vol")); let at = r.at(&k("vol")); r.drag(at, (0.0, 30.0)); });
    let vol = val(&r, &lead, "vol");
    assert!(vol < 90.0, "{vol}");
    step(&mut r, &mut log, "panning typed", 1, |r| typed(r, &format!("{}:float:-100:100", k("pan")), "-40"));
    assert_eq!(val(&r, &lead, "pan"), -40.0);
    step(&mut r, &mut log, "base note typed by name", 1, |r| typed(r, &format!("{}:key:0:127", k("basenote")), "C4"));
    assert_eq!(crate::rack_ui::note_name(val(&r, &lead, "basenote") as i64), "C4");
    step(&mut r, &mut log, "master pitch off", 1, |r| press(r, &k("usemasterpitch")));
    assert_eq!(val(&r, &lead, "usemasterpitch"), 0.0);
    step(&mut r, &mut log, "panning reset", 1, |r| keyon(r, &k("pan"), Key::Delete));
    assert_eq!(val(&r, &lead, "pan"), 0.0);
    step(&mut r, &mut log, "a value out of range", 0, |r| typed(r, &format!("{}:float:-100:100", k("pan")), "900"));
    // Undo from the UI goes back on the engine, and another client's edit shows.
    r.key(Key::Escape, Mods::default()); // the refused text stays in its field, which has its own undo
    step(&mut r, &mut log, "undo", -1, |r| r.ctrl('z', false));
    assert_eq!(val(&r, &lead, "pan"), -40.0);
    shows(&mut r, &k("pan"), "-40.0");
    r.call("track.param_set", json!({"track": lead, "param": "pitchrange", "value": 7}));
    shows(&mut r, &k("pitchrange"), "7");
    // The test keyboard is heard by the engine and is no edit.
    step(&mut r, &mut log, "a test note", 0, |r| press(r, "win-keys"));
    assert!(r.rt.state.status.starts_with("Asked the engine to sound"), "{}", r.rt.state.status);
    // The other pages: envelopes and LFOs, filter, chords, arpeggio, MIDI and tuning, each from its own controls.
    let mut pages: Vec<String> = Vec::new();
    for p in rows["params"].as_array().unwrap().iter().filter_map(|p| p["param"].as_str()).filter(|p| p.contains('.')) {
        let page = p.split('.').next().unwrap().to_string();
        if !pages.contains(&page) {
            press(&mut r, &format!("win-page-{page}"));
            pages.push(page);
        }
        shown(&mut r, &match p { p if p.ends_with(".lfo.wave") => format!("{}-0", k(p)), "arp.direction" | "arp.mode" => format!("{}-0", k(p)), p => k(p) });
    }
    if !pages.is_empty() {
        let go = |r: &mut Rig, page: &str| press(r, &format!("win-page-{page}"));
        go(&mut r, "env");
        step(&mut r, &mut log, "volume envelope amount to its end", 1, |r| keyon(r, &k("env.vol.amount"), Key::End));
        assert_eq!(val(&r, &lead, "env.vol.amount"), 1.0);
        step(&mut r, &mut log, "cutoff LFO wave", 1, |r| press(r, &format!("{}-3", k("env.cut.lfo.wave"))));
        assert_eq!(val(&r, &lead, "env.cut.lfo.wave"), 3.0);
        go(&mut r, "filter");
        step(&mut r, &mut log, "filter on", 1, |r| press(r, &k("filter.enabled")));
        step(&mut r, &mut log, "filter type from its list", 1, |r| { press(r, &k("filter.type")); press(r, &format!("{}-1", k("filter.type"))) });
        assert_eq!((val(&r, &lead, "filter.enabled"), val(&r, &lead, "filter.type")), (1.0, 1.0));
        step(&mut r, &mut log, "cutoff typed", 1, |r| typed(r, &format!("{}:float:1:14000", k("filter.cutoff")), "800"));
        assert_eq!(val(&r, &lead, "filter.cutoff"), 800.0);
        go(&mut r, "arp");
        step(&mut r, &mut log, "arpeggio direction", 1, |r| press(r, &format!("{}-1", k("arp.direction"))));
        assert_eq!(val(&r, &lead, "arp.direction"), 1.0);
        go(&mut r, "chord");
        step(&mut r, &mut log, "chord from its list of 95", 1, |r| { press(r, &k("chord.type")); press(r, &format!("{}-3", k("chord.type"))) });
        assert_eq!(val(&r, &lead, "chord.type"), 3.0);
        go(&mut r, "midi");
        step(&mut r, &mut log, "MIDI input on", 1, |r| press(r, &k("midi.in.enabled")));
        step(&mut r, &mut log, "MIDI output channel", 1, |r| keyon(r, &k("midi.out.channel"), Key::Up));
        assert_eq!((val(&r, &lead, "midi.in.enabled"), val(&r, &lead, "midi.out.channel")), (1.0, 2.0));
        go(&mut r, "tuning");
        step(&mut r, &mut log, "microtuner on", 1, |r| press(r, &k("tuning.enabled")));
        assert_eq!(val(&r, &lead, "tuning.enabled"), 1.0);
    }
    // The sample track window: two knobs.
    view(&mut r, &take, "track");
    step(&mut r, &mut log, "a sample track's volume", 1, |r| keyon(r, &format!("knob:{take}:vol"), Key::Home));
    assert_eq!(val(&r, &take, "vol"), 0.0);
    assert!(r.rt.find(&format!("knob:{take}:pitch")).is_none());
    let ev = json!({"pages": pages, "engine": r.call("control.version", json!({})), "lead": r.call("track.param_list", json!({"track": lead})), "take": r.call("track.param_list", json!({"track": take})), "acts": log});
    r.finish("track-window.zene", &ev);
}

#[test]
fn real_engine_a_pattern_track_is_named_muted_soloed_and_set() {
    let Some(mut r) = Rig::start("real-w17-pattern-tracks") else { return };
    let mut log = Vec::new();
    let beat = add(&r, "pattern", "Beat");
    let (kick, hat) = (r.call("pattern.track_add", json!({"type": "instrument", "name": "Kick"})), r.call("pattern.track_add", json!({"type": "instrument", "name": "Hat"})));
    let (kick, hat) = (kick["track"].as_str().unwrap().to_string(), hat["track"].as_str().unwrap().to_string());
    view(&mut r, &beat, "track");
    r.run(Command::Arr(crate::arrange_cmd::ArrCmd::W13(crate::arr13::Cmd::View("pattern"))));
    let row = |r: &Rig, id: &str| r.call("pattern.get_state", json!({}))["tracks"].as_array().unwrap().iter().find(|x| x["track"] == id).cloned().unwrap();
    step(&mut r, &mut log, "mute", 1, |r| press(r, &format!("p13-mute-{kick}")));
    assert_eq!(row(&r, &kick)["muted"], true);
    step(&mut r, &mut log, "solo", 1, |r| press(r, &format!("p13-solo-{kick}")));
    assert_eq!((&row(&r, &kick)["soloed"], &row(&r, &kick)["muted"], &row(&r, &hat)["muted"]), (&json!(true), &json!(false), &json!(true)));
    step(&mut r, &mut log, "solo off", 1, |r| press(r, &format!("p13-solo-{kick}")));
    assert_eq!((&row(&r, &kick)["muted"], &row(&r, &hat)["muted"]), (&json!(true), &json!(false)));
    step(&mut r, &mut log, "rename", 1, |r| typed(r, &format!("trk-name:{hat}"), "Open Hat"));
    assert_eq!(row(&r, &hat)["name"], "Open Hat");
    // Steps: the notes of the clip the pattern plays on the track.
    for k in [0, 4, 8] {
        step(&mut r, &mut log, "set a step", 1, |r| press(r, &format!("p13-step-{kick}-{k}")));
    }
    step(&mut r, &mut log, "clear a step", 1, |r| press(r, &format!("p13-step-{kick}-4")));
    let cur = r.call("pattern.get_state", json!({}))["current"].clone();
    let clip = row(&r, &kick)["clips"].as_array().unwrap().iter().find(|c| c["pattern"] == cur).unwrap()["clip"].clone();
    let notes: Vec<(i64, i64)> = r.call("note.list", json!({"clip": clip}))["notes"].as_array().unwrap().iter().map(|n| (n["position"].as_i64().unwrap(), n["key"].as_i64().unwrap())).collect();
    assert_eq!(notes, [(0, 69), (96, 69)]);
    // Its window: instrument, effects, own knobs.
    press(&mut r, &format!("p13-open-{hat}"));
    let chain = |r: &Rig, t: &str| r.call("dsp.get_state", json!({"target": t}))["chains"][0].clone();
    let (kicker, amp) = (device(&r, "kicker"), device(&r, "amplifier"));
    press(&mut r, "pt-change");
    press(&mut r, &format!("pt-inst-{kicker}"));
    until(&mut r, "the new instrument", |r| r.rt.state.engine.desk().and_then(|d| d.get("dsp.get_state", &json!({"target": hat}))).is_some_and(|v| v["chains"][0]["instrument"]["plugin"] == "kicker"));
    press(&mut r, "pt-params");
    step(&mut r, &mut log, "a parameter of a pattern track's instrument", 1, |r| keyon(r, &format!("knob:{hat}/inst:0"), Key::End));
    assert_eq!(chain(&r, &hat)["instrument"]["parameters"][0]["value"], 1000);
    press(&mut r, &format!("cards-add-{hat}"));
    step(&mut r, &mut log, "an effect on a pattern track", 1, |r| press(r, &format!("cards-pick-{amp}")));
    let fx = chain(&r, &hat)["devices"][0]["id"].as_str().unwrap().to_string();
    step(&mut r, &mut log, "bypass it", 1, |r| press(r, &format!("card-on-{fx}")));
    assert_eq!(chain(&r, &hat)["devices"][0]["enabled"], false);
    step(&mut r, &mut log, "remove it", 1, |r| press(r, &format!("card-rm-{fx}")));
    step(&mut r, &mut log, "a pattern track's pitch range", 1, |r| keyon(r, &format!("knob:{hat}:pitchrange"), Key::Up));
    assert_eq!(val(&r, &hat, "pitchrange"), 2.0);
    let ev = json!({"pattern": r.call("pattern.get_state", json!({})), "acts": log});
    r.finish("pattern-tracks.zene", &ev);
}

#[test]
fn real_engine_the_controller_rack() {
    let Some(mut r) = Rig::start("real-w17-controller-rack") else { return };
    let mut log = Vec::new();
    let lead = add(&r, "instrument", "Lead");
    r.call("plugin.load", json!({"target": lead, "device": device(&r, "tripleosc")}));
    let fx = r.call("plugin.load", json!({"target": lead, "device": device(&r, "amplifier")}))["id"].as_str().unwrap().to_string();
    view(&mut r, &lead, "control");
    let list = |r: &Rig| r.call("songcontroller.list", json!({}))["controllers"].as_array().cloned().unwrap();
    let names = |r: &Rig| list(r).iter().map(|c| c["name"].as_str().unwrap().to_string()).collect::<Vec<_>>();
    step(&mut r, &mut log, "add an LFO", 1, |r| press(r, "ctl-add"));
    step(&mut r, &mut log, "add another", 1, |r| press(r, "ctl-add"));
    step(&mut r, &mut log, "its wave", 1, |r| press(r, "knob:ctl-0:wave-3"));
    step(&mut r, &mut log, "its amount typed", 1, |r| typed(r, "knob:ctl-0:amount:float:-1:1", "-0.5"));
    step(&mut r, &mut log, "its phase by a drag", 1, |r| { shown(r, "knob:ctl-0:phase"); let at = r.at("knob:ctl-0:phase"); r.drag(at, (0.0, -30.0)); });
    let p = |r: &Rig, i: usize| list(r)[0]["params"][i]["value"].as_f64().unwrap();
    assert_eq!((p(&r, 4), p(&r, 2)), (3.0, -0.5));
    assert!(p(&r, 3) > 30.0, "{}", p(&r, 3));
    step(&mut r, &mut log, "rename", 1, |r| typed(r, "ctl-name:1", "Wobble"));
    step(&mut r, &mut log, "move up", 1, |r| press(r, "ctl-up-1"));
    assert_eq!(names(&r), ["Wobble", "Controller 1"]);
    step(&mut r, &mut log, "undo the move", -1, |r| r.ctrl('z', false));
    assert_eq!(names(&r), ["Controller 1", "Wobble"]);
    // Connect a parameter of the instrument and one of an effect.
    press(&mut r, "ctl-dev-inst");
    press(&mut r, "ctl-param-inst-0");
    step(&mut r, &mut log, "connect an instrument's parameter", 1, |r| press(r, "ctl-connect-0"));
    press(&mut r, &format!("ctl-dev-{fx}"));
    press(&mut r, &format!("ctl-param-{fx}-5"));
    step(&mut r, &mut log, "connect an effect's parameter", 1, |r| press(r, "ctl-connect-0"));
    assert_eq!(list(&r)[0]["connections"], 2);
    step(&mut r, &mut log, "connect it again", 0, |r| press(r, "ctl-connect-1"));
    assert!(r.rt.state.status.contains("already connected"), "{}", r.rt.state.status);
    step(&mut r, &mut log, "remove a connected one", 0, |r| press(r, "ctl-remove-0"));
    assert!(r.rt.state.status.contains("Disconnect each first"), "{}", r.rt.state.status);
    step(&mut r, &mut log, "disconnect", 1, |r| press(r, "ctl-disconnect"));
    press(&mut r, "ctl-dev-inst");
    press(&mut r, "ctl-param-inst-0");
    step(&mut r, &mut log, "disconnect the other", 1, |r| press(r, "ctl-disconnect"));
    step(&mut r, &mut log, "remove", 1, |r| press(r, "ctl-remove-0"));
    assert_eq!(names(&r), ["Wobble"]);
    // A peak controller comes with its effect: listed, without knobs, and not removed here.
    r.call("plugin.load", json!({"target": lead, "device": device(&r, "peakcontroller")}));
    shown(&mut r, "ctl-remove-1");
    step(&mut r, &mut log, "remove a peak controller", 0, |r| press(r, "ctl-remove-1"));
    assert!(r.rt.state.status.contains("is a peak controller"), "{}", r.rt.state.status);
    let ev = json!({"controllers": list(&r), "acts": log});
    r.finish("controller-rack.zene", &ev);
}

#[test]
fn real_engine_an_lfos_user_wave_is_a_file() {
    let Some(mut r) = Rig::start("real-w17-user-wave") else { return };
    let mut log = Vec::new();
    let lead = add(&r, "instrument", "Lead");
    r.call("plugin.load", json!({"target": lead, "device": device(&r, "tripleosc")}));
    let file = std::env::temp_dir().join(format!("zene-user-wave-{}.wav", std::process::id()));
    crate::real_arr13_tests::wav(&file, 1);
    let path = file.to_str().unwrap().to_string();
    let f = path.clone();
    r.rt.update(move |s, _| s.proj.set_text(crate::drum_ui::FILE, &f));
    view(&mut r, &lead, "control");
    press(&mut r, "ctl-add");
    let ctl = |r: &Rig| { let p = r.call("songcontroller.list", json!({}))["controllers"][0]["params"][4].clone(); (p["value"].as_f64().unwrap(), p["file"].as_str().unwrap().to_string()) };
    step(&mut r, &mut log, "the user wave", 1, |r| press(r, "knob:ctl-0:wave-7"));
    step(&mut r, &mut log, "its file", 1, |r| press(r, "knob:ctl-0:wave-load"));
    assert_eq!(ctl(&r), (7.0, path.clone()));
    step(&mut r, &mut log, "taken off", 1, |r| press(r, "knob:ctl-0:wave-none"));
    assert_eq!(ctl(&r), (7.0, String::new()));
    step(&mut r, &mut log, "undo", -1, |r| r.ctrl('z', false));
    assert_eq!(ctl(&r), (7.0, path.clone()));
    view(&mut r, &lead, "track");
    press(&mut r, "win-page-env");
    let k = format!("knob:{lead}:env.cut.lfo.wave");
    let env = |r: &Rig| { let p = r.call("track.param_get", json!({"track": lead, "param": "env.cut.lfo.wave"})); (p["value"].as_f64().unwrap(), p["file"].as_str().unwrap().to_string()) };
    step(&mut r, &mut log, "the envelope's user wave", 1, |r| press(r, &format!("{k}-4")));
    step(&mut r, &mut log, "its file", 1, |r| press(r, &format!("{k}-load")));
    assert_eq!(env(&r), (4.0, path));
    std::fs::remove_file(&file).unwrap();
    let ev = json!({"controller": ctl(&r), "envelope": env(&r), "acts": log});
    r.finish("user-wave.zene", &ev);
}

#[test]
fn real_engine_a_parallel_chains_devices_are_cards() {
    let Some(mut r) = Rig::start("real-w17-parallel-chains") else { return };
    let mut log = Vec::new();
    let lead = add(&r, "instrument", "Lead");
    r.call("plugin.load", json!({"target": lead, "device": device(&r, "tripleosc")}));
    let ch = r.call("mixer.add_channel", json!({}))["channel"].as_str().unwrap().to_string();
    r.call("track.set_mixer_channel", json!({"track": lead, "channel": ch}));
    let (amp, bass) = (device(&r, "amplifier"), device(&r, "bassbooster"));
    r.call("plugin.load", json!({"target": ch, "device": amp}));
    r.call("rack.add_chain", json!({"channel": ch}));
    for dev in [&amp, &bass] {
        r.call("plugin.load", json!({"target": ch, "device": dev, "chain": 1}));
    }
    view(&mut r, &lead, "chain");
    let c2 = ch.clone();
    let chain = move |r: &Rig, i: usize| r.call("rack.get_state", json!({"channel": c2}))["chains"][i]["device_list"].as_array().cloned().unwrap();
    let ids = |v: Vec<Value>| v.iter().map(|d| d["id"].as_str().unwrap().to_string()).collect::<Vec<_>>();
    let (own, par) = (ids(chain(&r, 0)), ids(chain(&r, 1)));
    step(&mut r, &mut log, "bypass", 1, |r| press(r, &format!("card-on-{}", par[0])));
    assert_eq!((&chain(&r, 1)[0]["enabled"], &chain(&r, 0)[0]["enabled"]), (&json!(false), &json!(true)));
    step(&mut r, &mut log, "on again", 1, |r| press(r, &format!("card-on-{}", par[0])));
    step(&mut r, &mut log, "move later", 1, |r| press(r, &format!("card-right-{}", par[0])));
    assert_eq!(chain(&r, 1).iter().map(|d| d["plugin"].clone()).collect::<Vec<_>>(), ["bassbooster", "amplifier"]);
    let me = ids(chain(&r, 1))[1].clone();
    press(&mut r, &format!("card-params-{me}"));
    step(&mut r, &mut log, "its volume typed", 1, |r| typed(r, &format!("knob:{ch}/{me}:5:float:0:200"), "50"));
    assert_eq!((&chain(&r, 1)[1]["parameters"][5]["value"], &chain(&r, 0)[0]["parameters"][5]["value"]), (&json!(50), &json!(100)));
    // Another client's edit of it shows.
    r.call("plugin.param_set", json!({"target": ch, "plugin": me, "index": 5, "value": 80}));
    shows(&mut r, &format!("knob:{ch}/{me}:5"), "80.0");
    step(&mut r, &mut log, "randomise", 1, |r| press(r, &format!("card-rand-{me}")));
    press(&mut r, &format!("card-before-{me}"));
    step(&mut r, &mut log, "insert before", 1, |r| press(r, &format!("cards-pick-{amp}")));
    assert_eq!(chain(&r, 1).iter().map(|d| d["plugin"].clone()).collect::<Vec<_>>(), ["bassbooster", "amplifier", "amplifier"]);
    step(&mut r, &mut log, "remove", 1, |r| press(r, &format!("card-rm-{me}")));
    assert_eq!((chain(&r, 1).len(), ids(chain(&r, 0))), (2, own));
    step(&mut r, &mut log, "undo", -1, |r| r.ctrl('z', false));
    assert_eq!(chain(&r, 1).len(), 3);
    let ev = json!({"rack": r.call("rack.get_state", json!({"channel": ch})), "acts": log});
    r.finish("parallel-chains.zene", &ev);
}

#[test]
fn real_engine_a_bus_is_frozen_and_unfrozen_from_its_strip() {
    let Some(mut r) = Rig::start("real-w17-bus-freeze") else { return };
    let mut log = Vec::new();
    let lead = add(&r, "instrument", "Lead");
    r.call("plugin.load", json!({"target": lead, "device": device(&r, "tripleosc")}));
    let ch = r.call("mixer.add_channel", json!({}))["channel"].as_str().unwrap().to_string();
    let bus = r.call("bus.create", json!({}))["channel"].as_str().unwrap().to_string();
    view(&mut r, &lead, "chain");
    r.run(Command::ShowMixer);
    let strip = |r: &Rig, ch: &str| r.rt.state.engine.mixer_view().and_then(|m| r.rt.state.project.tracks.iter().find(|t| m.strip(t.id).and_then(|i| i.channel.as_deref()) == Some(ch)).map(|t| t.id));
    let b2 = bus.clone();
    until(&mut r, "the bus's strip", move |r| strip(r, &b2).is_some_and(|id| r.rt.find(&format!("bus-menu-{id}")).is_some()));
    let id = strip(&r, &bus).unwrap();
    if let Some(plain) = strip(&r, &ch) {
        assert!(r.rt.find(&format!("bus-menu-{plain}")).is_none(), "a plain channel has no bus menu");
    }
    press(&mut r, &format!("bus-menu-{id}"));
    step(&mut r, &mut log, "freeze with nothing routed in", 0, |r| press(r, "bus-menu-freeze"));
    assert!(r.rt.state.status.contains("nothing is routed to the bus"), "{}", r.rt.state.status);
    // Content: the track feeds a channel, the channel feeds the bus, and a note plays.
    r.call("track.set_mixer_channel", json!({"track": lead, "channel": ch}));
    r.call("mixer.route_to", json!({"channel": ch, "to": bus}));
    let clip = r.call("clip.add", json!({"track": lead, "position": 0, "length": 192}))["clip"].as_str().unwrap().to_string();
    r.call("note.add", json!({"clip": clip, "key": 60, "position": 0, "length": 96}));
    let row = |r: &Rig| r.call("bus.list", json!({}))["buses"].as_array().unwrap().iter().find(|b| b["id"] == bus.as_str()).cloned().unwrap();
    press(&mut r, &format!("bus-menu-{id}"));
    step(&mut r, &mut log, "freeze", 1, |r| press(r, "bus-menu-freeze"));
    let frozen = row(&r);
    assert_eq!((&frozen["frozen"], &frozen["frozen_audio_ready"]), (&json!(true), &json!(true)));
    let kind = format!("strip-kind-{id}");
    until(&mut r, "the strip to say FROZEN", move |r| r.rt.elements().iter().any(|e| e.key.as_deref() == Some(kind.as_str())) && r.rt.accessibility_json().to_string().contains(", frozen"));
    step(&mut r, &mut log, "undo", -1, |r| r.ctrl('z', false));
    assert_eq!(row(&r)["frozen"], false);
    step(&mut r, &mut log, "redo", 1, |r| r.ctrl('z', true));
    assert_eq!(row(&r)["frozen"], true);
    press(&mut r, &format!("bus-menu-{id}"));
    step(&mut r, &mut log, "unfreeze", 1, |r| press(r, "bus-menu-freeze"));
    assert_eq!(row(&r)["frozen"], false);
    let ev = json!({"frozen": frozen, "after": row(&r), "acts": log});
    r.finish("bus-freeze.zene", &ev);
}
