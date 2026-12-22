//! W17 (wave 5): the track window, the controller rack, parallel-chain cards, a bus's freeze and the Pattern Editor's
//! tracks, headless against the fake engine (which copies the real engine's answers and refusals; `fake/w17.rs`).
//! Every edit is made from a control and the view shows the engine's read after it. The real-engine versions are in
//! `real_w17_tests.rs`.

use rune::{Key, Mods};
use serde_json::{Value, json};
use zene_link::fake::mixer::instrument;
use zene_link::fake::project::FProject;

use crate::arrange_tests::on_engine::Rig;
use crate::command::Command;
use crate::desk::DeskCmd;

/// Bass (an instrument on a channel of its own), Drums (audio) and one automation track.
fn song() -> FProject {
    let mut p = FProject::with_tracks(&["Bass".to_string()], 120);
    p.instruments.insert(p.tracks[0].id.clone(), instrument("tripleoscillator"));
    for (kind, name) in [("sample", "Drums"), ("automation", "Moves")] {
        p.edit("track.add", &json!({"type": kind, "name": name})).unwrap().unwrap();
    }
    p.modified = false;
    p
}

fn rig(p: FProject, track: &str, view: &str) -> Rig {
    let mut r = Rig::new(p);
    r.settle();
    r.run(Command::SelectTrack(r.track(track).id));
    r.run(Command::Desk(DeskCmd::View(crate::devices_w9::VIEWS.iter().find(|v| v.0 == view).unwrap().0)));
    r.settle();
    r
}

fn keyon(r: &mut Rig, key: &str, k: Key, mods: Mods) {
    assert!(r.rt.find(key).is_some(), "no control {key}; status {}", r.rt.state.status);
    let f = key.to_string();
    r.rt.update(move |_, tx| tx.focus(f, true));
    r.frames(1);
    r.key(k, mods);
    r.settle();
}

fn press(r: &mut Rig, key: &str) {
    keyon(r, key, Key::Text(" ".into()), Mods::default());
}

fn typed(r: &mut Rig, key: &str, text: &str) {
    press(r, key);
    let t = text.to_string();
    r.rt.update(move |s, _| s.desk.edit = rune::TextEdit::new(&t));
    keyon(r, &format!("edit-{key}"), Key::Enter, Mods::default());
}

fn get(r: &Rig, cmd: &str, args: Value) -> Value {
    r.rt.state.engine.desk().and_then(|d| d.get(cmd, &args).cloned()).unwrap_or_default()
}

fn has(r: &Rig, key: &str) -> bool {
    r.rt.find(key).is_some()
}

/// The value the engine has, and that the view reads, of a track's knob.
fn val(r: &Rig, t: &str, p: &str) -> f64 {
    let v = get(r, "track.param_list", json!({"track": t}));
    v["params"].as_array().into_iter().flatten().find(|x| x["param"] == p).and_then(|x| x["value"].as_f64()).unwrap_or(f64::NAN)
}

/// Steps the act made, asserted; each act comes later than the engine's merge window after the one before.
fn steps(r: &mut Rig, want: usize, what: &str, go: impl FnOnce(&mut Rig)) {
    r.fe.advance_merge_clock(std::time::Duration::from_secs(1));
    let d = r.fe.undo_depth();
    go(r);
    assert_eq!(r.fe.undo_depth() - d, want, "undo steps of {what}; status {}", r.rt.state.status);
}

#[test]
fn the_track_window_sets_every_knob_as_one_step_and_follows_undo_and_other_clients() {
    let mut r = rig(song(), "Bass", "chain");
    r.run(Command::Desk(DeskCmd::TrackWindow(None)));
    r.settle();
    let t = r.track("Bass").id;
    let id = format!("trk-{t}");
    let k = |p: &str| format!("knob:{id}:{p}");
    for p in ["vol", "pan", "pitch", "pitchrange", "basenote", "firstkey", "lastkey", "usemasterpitch"] {
        assert!(has(&r, &k(p)), "no knob {p}");
    }
    // Keys step by the engine's step; Home and End go to the ends; a second End sets nothing.
    steps(&mut r, 1, "a key step", |r| keyon(r, &k("pitchrange"), Key::Up, Mods::default()));
    assert_eq!(val(&r, &id, "pitchrange"), 2.0);
    steps(&mut r, 1, "End", |r| keyon(r, &k("pitchrange"), Key::End, Mods::default()));
    assert_eq!(val(&r, &id, "pitchrange"), 60.0);
    steps(&mut r, 0, "End again", |r| keyon(r, &k("pitchrange"), Key::End, Mods::default()));
    // Delete resets to the engine's default.
    steps(&mut r, 1, "a reset", |r| keyon(r, &k("pitchrange"), Key::Delete, Mods::default()));
    assert_eq!(val(&r, &id, "pitchrange"), 1.0);
    // Home is the knob's while it has the focus, not the transport's.
    steps(&mut r, 1, "Home", |r| keyon(r, &k("lastkey"), Key::Home, Mods::default()));
    assert_eq!(val(&r, &id, "lastkey"), 0.0);
    // A drag is one step, whatever it passes.
    steps(&mut r, 1, "a drag", |r| { let p = r.at(&k("vol")); r.drag(p, (0.0, -30.0), false); r.settle(); });
    assert!(val(&r, &id, "vol") > 120.0, "{}", val(&r, &id, "vol"));
    // A typed value; a note by its name; one out of range is refused before or by the engine, and changes nothing.
    let f = |p: &str, rest: &str| format!("knob:{id}:{p}:{rest}");
    steps(&mut r, 1, "a typed value", |r| typed(r, &f("pan", "float:-100:100"), "-25.5"));
    assert_eq!(val(&r, &id, "pan"), -25.5);
    steps(&mut r, 1, "a typed note", |r| typed(r, &f("basenote", "key:0:127"), "C4"));
    assert_eq!(crate::rack_ui::note_name(val(&r, &id, "basenote") as i64), "C4");
    steps(&mut r, 0, "a value out of range", |r| typed(r, &f("pan", "float:-100:100"), "900"));
    assert_eq!(val(&r, &id, "pan"), -25.5);
    steps(&mut r, 1, "the switch", |r| press(r, &k("usemasterpitch")));
    assert_eq!(val(&r, &id, "usemasterpitch"), 0.0);
    // Undo, and another client's edit, show.
    r.ctrl('z', false);
    r.settle();
    assert_eq!(val(&r, &id, "usemasterpitch"), 1.0);
    r.fe.apply("track.param_set", json!({"track": id, "param": "vol", "value": 42.0}));
    r.settle();
    assert_eq!(val(&r, &id, "vol"), 42.0);
}

#[test]
fn a_sample_track_has_its_two_knobs_and_an_automation_track_no_window() {
    let mut r = rig(song(), "Drums", "track");
    let id = format!("trk-{}", r.track("Drums").id);
    assert!(has(&r, &format!("knob:{id}:vol")) && has(&r, &format!("knob:{id}:pan")));
    assert!(!has(&r, &format!("knob:{id}:pitch")) && !has(&r, "win-keys"), "a sample track has no pitch and no keyboard");
    // The header's icon opens it from any other view.
    r.run(Command::Desk(DeskCmd::View("chain")));
    r.settle();
    r.click(&format!("track-win-{}", r.track("Bass").id), false);
    r.settle();
    assert_eq!(r.rt.state.desk.choice("devices-view"), Some("track"));
    assert!(has(&r, &format!("knob:trk-{}:pitch", r.track("Bass").id)));
    assert!(!has(&r, &format!("track-win-{}", r.track("Moves").id)), "an automation track has no window");
}

#[test]
fn the_other_pages_have_their_knobs_switches_and_selectors() {
    let mut r = rig(song(), "Bass", "track");
    let id = format!("trk-{}", r.track("Bass").id);
    for page in ["main", "env", "filter", "chord", "arp", "midi", "tuning"] {
        assert!(has(&r, &format!("win-page-{page}")), "no page {page}");
    }
    press(&mut r, "win-page-env");
    assert!(has(&r, "win-group-env-vol") && has(&r, "win-group-env-vol.lfo") && has(&r, "win-group-env-cut"));
    // A short list is chips; one press, one step, the index sent.
    steps(&mut r, 1, "a chosen wave", |r| press(r, &format!("knob:{id}:env.vol.lfo.wave-2")));
    assert_eq!(val(&r, &id, "env.vol.lfo.wave"), 2.0);
    // A long one opens first.
    press(&mut r, "win-page-chord");
    let key = format!("knob:{id}:chord.type");
    assert!(!has(&r, &format!("{key}-40")));
    press(&mut r, &key);
    steps(&mut r, 1, "a chosen chord", |r| press(r, &format!("{key}-40")));
    assert_eq!(val(&r, &id, "chord.type"), 40.0);
    // A switch the engine gives no name.
    steps(&mut r, 1, "chord stacking on", |r| press(r, &format!("knob:{id}:chord.enabled")));
    assert_eq!(val(&r, &id, "chord.enabled"), 1.0);
    // An engine without them: the main page only, and the window says so.
    let mut p = song();
    p.w17.w4 = true;
    let r = rig(p, "Bass", "track");
    assert!(has(&r, "win-page-main") && !has(&r, "win-page-env"));
}

#[test]
fn a_pattern_track_is_named_muted_soloed_and_opened_from_the_pattern_view() {
    let mut p = song();
    p.edit("track.add", &json!({"type": "pattern", "name": "Beat"})).unwrap().unwrap();
    let mut r = Rig::new(p);
    r.settle();
    r.fe.apply("pattern.track_add", json!({"type": "instrument", "name": "Kick"}));
    r.fe.apply("pattern.track_add", json!({"type": "instrument", "name": "Hat"}));
    r.settle();
    r.run(Command::SelectTrack(r.track("Beat").id));
    r.run(Command::Arr(crate::arrange_cmd::ArrCmd::W13(crate::arr13::Cmd::View("pattern"))));
    r.settle();
    let rows = |r: &Rig| get(r, "pattern.get_state", json!({}))["tracks"].as_array().cloned().unwrap_or_default();
    let ids: Vec<String> = rows(&r).iter().map(|x| x["track"].as_str().unwrap().to_string()).collect();
    assert_eq!(ids.len(), 2);
    steps(&mut r, 1, "a mute", |r| press(r, &format!("p13-mute-{}", ids[0])));
    assert_eq!(rows(&r)[0]["muted"], true);
    steps(&mut r, 1, "a solo", |r| press(r, &format!("p13-solo-{}", ids[0])));
    assert_eq!((rows(&r)[0]["muted"].clone(), rows(&r)[1]["muted"].clone(), rows(&r)[0]["soloed"].clone()), (json!(false), json!(true), json!(true)));
    steps(&mut r, 1, "the solo off", |r| press(r, &format!("p13-solo-{}", ids[0])));
    assert_eq!((rows(&r)[0]["muted"].clone(), rows(&r)[1]["muted"].clone()), (json!(true), json!(false)), "the mutes from before the solo");
    steps(&mut r, 1, "a new name", |r| typed(r, &format!("trk-name:{}", ids[1]), "Open Hat"));
    assert_eq!(rows(&r)[1]["name"], "Open Hat");
    // Its window: its own knobs, its name and switches, no keyboard.
    press(&mut r, &format!("p13-open-{}", ids[1]));
    assert!(has(&r, &format!("knob:{}:vol", ids[1])) && has(&r, &format!("win-mute-{}", ids[1])) && !has(&r, "win-keys"));
    steps(&mut r, 1, "a knob of a pattern track", |r| keyon(r, &format!("knob:{}:pitchrange", ids[1]), Key::Up, Mods::default()));
    assert_eq!(val(&r, &ids[1], "pitchrange"), 2.0);
}

#[test]
fn the_controller_rack_adds_sets_connects_moves_renames_and_removes() {
    let mut r = rig(song(), "Bass", "control");
    let id = format!("trk-{}", r.track("Bass").id);
    let list = |r: &Rig| get(r, "songcontroller.list", json!({}))["controllers"].as_array().cloned().unwrap_or_default();
    let names = |r: &Rig| list(r).iter().map(|c| c["name"].as_str().unwrap().to_string()).collect::<Vec<_>>();
    steps(&mut r, 1, "add", |r| press(r, "ctl-add"));
    steps(&mut r, 1, "add", |r| press(r, "ctl-add"));
    assert_eq!(names(&r), ["Controller 1", "Controller 2"]);
    // Its knobs: a wave by name, an amount typed and by a key.
    steps(&mut r, 1, "a wave", |r| press(r, "knob:ctl-0:wave-3"));
    steps(&mut r, 1, "an amount typed", |r| typed(r, "knob:ctl-0:amount:float:-1:1", "-0.5"));
    steps(&mut r, 1, "an amount by a key", |r| keyon(r, "knob:ctl-0:amount", Key::Up, Mods::default()));
    assert_eq!((list(&r)[0]["params"][4]["value"].as_f64(), list(&r)[0]["params"][2]["value"].as_f64()), (Some(3.0), Some(-0.48)));
    // Named and moved.
    steps(&mut r, 1, "a new name", |r| typed(r, "ctl-name:1", "Wobble"));
    steps(&mut r, 1, "moved up", |r| press(r, "ctl-up-1"));
    assert_eq!(names(&r), ["Wobble", "Controller 1"]);
    r.ctrl('z', false);
    r.settle();
    assert_eq!(names(&r), ["Controller 1", "Wobble"]);
    // A parameter is picked once; Connect; the controller then cannot go, in the engine's words.
    assert!(!has(&r, "ctl-connect-0"), "nothing is picked yet");
    press(&mut r, "ctl-dev-inst");
    press(&mut r, "ctl-param-inst-0");
    steps(&mut r, 1, "connect", |r| press(r, "ctl-connect-0"));
    assert_eq!(list(&r)[0]["connections"], 1);
    steps(&mut r, 0, "a second connection", |r| press(r, "ctl-connect-1"));
    assert!(r.rt.state.status.contains("already connected to a controller"), "{}", r.rt.state.status);
    steps(&mut r, 0, "removing it", |r| press(r, "ctl-remove-0"));
    assert!(r.rt.state.status.contains("Disconnect each first"), "{}", r.rt.state.status);
    steps(&mut r, 1, "disconnect", |r| press(r, "ctl-disconnect"));
    assert_eq!(r.fe.requests().into_iter().rfind(|q| q["cmd"] == "songcontroller.disconnect").unwrap()["args"], json!({"track": id, "parameter": "inst/0"}));
    steps(&mut r, 1, "removing it", |r| press(r, "ctl-remove-0"));
    assert_eq!(names(&r), ["Wobble"]);
}

#[test]
fn an_lfos_user_wave_is_a_file_chosen_beside_its_shape() {
    let mut r = rig(song(), "Bass", "control");
    let id = format!("trk-{}", r.track("Bass").id);
    steps(&mut r, 1, "add", |r| press(r, "ctl-add"));
    let row = |r: &Rig| { let p = &get(r, "songcontroller.list", json!({}))["controllers"][0]["params"][4]; (p["value"].clone(), p["file"].clone()) };
    assert!(!has(&r, "knob:ctl-0:wave-load"), "a sine has no file");
    steps(&mut r, 1, "the shape", |r| press(r, "knob:ctl-0:wave-7"));
    steps(&mut r, 0, "no file chosen", |r| press(r, "knob:ctl-0:wave-load"));
    assert!(r.rt.state.status.contains("Choose an audio file first"), "{}", r.rt.state.status);
    let choose = |r: &mut Rig, f: &'static str| { r.rt.update(move |s, _| s.proj.set_text(crate::drum_ui::FILE, f)); r.settle(); };
    choose(&mut r, "/nope/a.wav");
    steps(&mut r, 0, "a missing file", |r| press(r, "knob:ctl-0:wave-load"));
    assert!(r.rt.state.status.contains("no such file"), "{}", r.rt.state.status);
    choose(&mut r, "/fake/saw.wav");
    steps(&mut r, 1, "a file", |r| press(r, "knob:ctl-0:wave-load"));
    assert_eq!(row(&r), (json!(7.0), json!("/fake/saw.wav")));
    steps(&mut r, 1, "taken off", |r| press(r, "knob:ctl-0:wave-none"));
    assert_eq!(row(&r), (json!(7.0), json!("")));
    r.ctrl('z', false);
    r.settle();
    assert_eq!(row(&r).1, "/fake/saw.wav");
    // An envelope's LFO, on the track's window: the same, by its own command.
    r.run(Command::Desk(DeskCmd::View("track")));
    r.settle();
    press(&mut r, "win-page-env");
    steps(&mut r, 1, "its shape", |r| press(r, &format!("knob:{id}:env.cut.lfo.wave-4")));
    steps(&mut r, 1, "its file", |r| press(r, &format!("knob:{id}:env.cut.lfo.wave-load")));
    assert_eq!(r.fe.requests().into_iter().rfind(|q| q["cmd"] == "track.lfo_wave_set").unwrap()["args"], json!({"track": id, "param": "env.cut.lfo.wave", "file": "/fake/saw.wav"}));
    assert!(r.reconcile().is_empty());
}

#[test]
fn a_parallel_chains_devices_are_cards_that_edit_them_and_leave_the_own_chain_alone() {
    let mut p = song();
    let ch = p.tracks[0].channel.clone().unwrap();
    p.edit("plugin.load", &json!({"target": ch, "device": "dev-10"})).unwrap();
    p.edit("rack.add_chain", &json!({"channel": ch})).unwrap();
    for dev in ["dev-10", "dev-11"] {
        p.edit("plugin.load", &json!({"target": ch, "device": dev, "chain": 1})).unwrap();
    }
    let mut r = rig(p, "Bass", "chain");
    let chain = |r: &Rig, i: usize| get(r, "rack.get_state", json!({"channel": ch}))["chains"][i]["device_list"].as_array().cloned().unwrap_or_default();
    let ids = |r: &Rig, i: usize| chain(r, i).iter().map(|d| d["id"].as_str().unwrap().to_string()).collect::<Vec<_>>();
    let (own, par) = (ids(&r, 0), ids(&r, 1));
    assert_eq!((own.len(), par.len()), (1, 2));
    steps(&mut r, 1, "bypass", |r| press(r, &format!("card-on-{}", par[0])));
    assert_eq!((chain(&r, 1)[0]["enabled"].clone(), chain(&r, 0)[0]["enabled"].clone()), (json!(false), json!(true)));
    steps(&mut r, 1, "move later", |r| press(r, &format!("card-right-{}", par[0])));
    assert_eq!(ids(&r, 1), [par[1].clone(), par[0].clone()]);
    // Its parameters beside the card: a knob, a typed value.
    press(&mut r, &format!("card-params-{}", par[0]));
    let vol = chain(&r, 1)[1]["parameters"].as_array().unwrap().iter().position(|p| p["name"] == "Volume").unwrap();
    let k = format!("knob:{ch}/{}:{vol}", par[0]);
    steps(&mut r, 1, "a parameter typed", |r| typed(r, &format!("{k}:float:0:200"), "50"));
    assert_eq!(chain(&r, 1)[1]["parameters"][vol]["value"], 50.0);
    assert_ne!(chain(&r, 0)[0]["parameters"][vol]["value"], 50.0);
    // (Another one, its first knob: the engine merges a parameter's quick edits into one step.)
    let mix = format!("knob:{ch}/{}:1", par[0]);
    // Scrolled into view by the wheel, over the cards.
    let y = r.at(&mix).1;
    r.rt.wheel(700.0, 620.0, 640.0 - y);
    r.frames(40);
    steps(&mut r, 1, "a parameter by a drag", |r| { let p = r.at(&mix); r.drag(p, (0.0, 30.0), false); r.settle(); });
    assert!(chain(&r, 1)[1]["parameters"][1]["value"].as_f64().unwrap() < 0.9);
    // Insert before the second, then remove one.
    press(&mut r, &format!("card-before-{}", par[0]));
    steps(&mut r, 1, "insert", |r| press(r, "cards-pick-dev-11"));
    assert_eq!((ids(&r, 1).len(), ids(&r, 1)[2].clone(), ids(&r, 0)), (3, par[0].clone(), own.clone()));
    steps(&mut r, 1, "remove", |r| press(r, &format!("card-rm-{}", par[0])));
    assert_eq!((ids(&r, 1).len(), ids(&r, 0)), (2, own));
    r.ctrl('z', false);
    r.settle();
    assert_eq!(ids(&r, 1).len(), 3);
}

#[test]
fn a_bus_strips_menu_freezes_and_unfreezes_it_and_a_plain_channel_has_none() {
    let mut p = song();
    let bus = p.edit("bus.create", &json!({})).unwrap().unwrap()["channel"].as_str().unwrap().to_string();
    let own = p.tracks[0].channel.clone().unwrap();
    p.edit("clip.import_file", &json!({"path": "/fake/factory-samples/Kick Loop.wav", "track": p.tracks[1].id, "position": 0})).unwrap();
    let mut r = Rig::new(p);
    r.settle();
    let id = r.rt.state.project.tracks.iter().find(|t| r.rt.state.engine.mixer_view().unwrap().strip(t.id).and_then(|i| i.channel.as_deref()) == Some(bus.as_str())).unwrap().id;
    assert!(!has(&r, &format!("bus-menu-{}", r.track("Bass").id)), "Bass's strip is no bus");
    // Nothing is routed in: the engine says so.
    press(&mut r, &format!("bus-menu-{id}"));
    steps(&mut r, 0, "freezing an empty bus", |r| press(r, "bus-menu-freeze"));
    assert!(r.rt.state.status.contains("nothing is routed to the bus"), "{}", r.rt.state.status);
    assert!(!has(&r, "bus-menu"), "the menu closed");
    r.fe.apply("mixer.route_to", json!({"channel": own, "to": bus}));
    r.settle();
    press(&mut r, &format!("bus-menu-{id}"));
    steps(&mut r, 1, "freeze", |r| press(r, "bus-menu-freeze"));
    let frozen = |r: &Rig| get(r, "bus.list", json!({}))["buses"][0]["frozen"].clone();
    assert_eq!(frozen(&r), true);
    // A right-click opens it too; now it says Unfreeze. Escape closes it.
    let at = r.at(&format!("strip-name-{id}"));
    r.rt.secondary_down(at.0, at.1);
    r.rt.secondary_up(at.0, at.1);
    r.settle();
    assert!(has(&r, "bus-menu"));
    r.key(Key::Escape, Mods::default());
    r.settle();
    assert!(!has(&r, "bus-menu"));
    press(&mut r, &format!("bus-menu-{id}"));
    steps(&mut r, 1, "unfreeze", |r| press(r, "bus-menu-freeze"));
    assert_eq!(frozen(&r), false);
    r.ctrl('z', false);
    r.settle();
    assert_eq!(frozen(&r), true, "undo freezes it again");
}

/// The Pattern view with two instrument tracks and a pattern; their ids.
fn beat() -> (Rig, Vec<String>) {
    let mut p = song();
    p.edit("track.add", &json!({"type": "pattern", "name": "Beat"})).unwrap().unwrap();
    let mut r = Rig::new(p);
    r.settle();
    for n in ["Kick", "Hat"] {
        r.fe.apply("pattern.track_add", json!({"type": "instrument", "name": n, "instrument": "kicker"}));
    }
    r.settle();
    r.run(Command::SelectTrack(r.track("Beat").id));
    r.run(Command::Arr(crate::arrange_cmd::ArrCmd::W13(crate::arr13::Cmd::View("pattern"))));
    r.settle();
    let ids = get(&r, "pattern.get_state", json!({}))["tracks"].as_array().unwrap().iter().map(|x| x["track"].as_str().unwrap().to_string()).collect();
    (r, ids)
}

#[test]
fn pattern_tracks_are_programmed_by_steps() {
    let (mut r, ids) = beat();
    let notes = |r: &Rig, i: usize| get(r, "pattern.get_state", json!({}))["tracks"][i]["clips"][0]["notes"].clone();
    for k in [0, 4] {
        steps(&mut r, 1, "a step set", |r| press(r, &format!("p13-step-{}-{k}", ids[0])));
    }
    steps(&mut r, 1, "a step of the other track", |r| press(r, &format!("p13-step-{}-2", ids[1])));
    assert_eq!((notes(&r, 0), notes(&r, 1)), (json!(2), json!(1)));
    let clip = get(&r, "pattern.get_state", json!({}))["tracks"][0]["clips"][0]["clip"].clone();
    let read = get(&r, "note.step_get_state", json!({"clip": clip}));
    assert_eq!((read["notes"][1]["step"].clone(), read["notes"][1]["key"].clone()), (json!(4), json!(69)));
    steps(&mut r, 1, "a step cleared", |r| press(r, &format!("p13-step-{}-0", ids[0])));
    assert_eq!(notes(&r, 0), 1);
    r.ctrl('z', false);
    r.settle();
    assert_eq!(notes(&r, 0), 2);
    assert!(r.rt.state.project.tracks.iter().all(|t| t.name != "Kick"), "the pattern's own tracks stay out of the song");
}

#[test]
fn a_pattern_tracks_instrument_and_effects_are_edited_in_its_window() {
    let (mut r, ids) = beat();
    let t = ids[0].clone();
    press(&mut r, &format!("p13-open-{t}"));
    let chain = |r: &Rig| get(r, "dsp.get_state", json!({"target": t}))["chains"][0].clone();
    press(&mut r, "pt-params");
    steps(&mut r, 1, "an instrument's parameter", |r| keyon(r, &format!("knob:{t}/inst:0"), Key::End, Mods::default()));
    assert_eq!(chain(&r)["instrument"]["parameters"][0]["value"], 1000.0);
    // Another instrument.
    press(&mut r, "pt-change");
    press(&mut r, "pt-inst-dev-1");
    assert_eq!(chain(&r)["instrument"]["display_name"], "TripleOscillator");
    assert!(!has(&r, "pt-inst-dev-1"), "the list closed");
    // An effect: added, its parameter set beside its card, bypassed, removed.
    press(&mut r, &format!("cards-add-{t}"));
    steps(&mut r, 1, "an effect added", |r| press(r, "cards-pick-dev-10"));
    let fx = chain(&r)["devices"][0]["id"].as_str().unwrap().to_string();
    press(&mut r, &format!("card-params-{fx}"));
    steps(&mut r, 1, "its parameter", |r| typed(r, &format!("knob:{t}/{fx}:1:float:-1:1"), "0.5"));
    assert_eq!(chain(&r)["devices"][0]["parameters"][1]["value"], 0.5);
    steps(&mut r, 1, "bypass", |r| press(r, &format!("card-on-{fx}")));
    assert_eq!(chain(&r)["devices"][0]["enabled"], false);
    steps(&mut r, 1, "remove", |r| press(r, &format!("card-rm-{fx}")));
    assert_eq!(chain(&r)["count"], 0);
}
