//! W15 (wave 4) against the fake engine: the typed values of the device dialogs (a clip effect's
//! parameter, the Randomise and Blend amounts) and the fake's wave-4 corrections, each measured on
//! the real engine first (`real_w15_tests.rs`).

use rune::{Key, Mods};
use serde_json::{Value, json};
use zene_link::fake::mixer::instrument;
use zene_link::fake::project::FProject;

use crate::arrange_tests::on_engine::Rig;
use crate::command::Command;
use crate::desk::DeskCmd;

/// Bass (TripleOscillator) on a channel of its own with an Amplifier and a BassBooster; Keys (Audio
/// File Processor); an audio track with one clip.
pub fn song() -> FProject {
    let names: Vec<String> = ["Bass", "Keys"].iter().map(|s| s.to_string()).collect();
    let mut p = FProject::with_tracks(&names, 120);
    p.instruments.insert(p.tracks[0].id.clone(), instrument("tripleoscillator"));
    p.instruments.insert(p.tracks[1].id.clone(), instrument("audiofileprocessor"));
    let ch = p.tracks[0].channel.clone().unwrap();
    p.edit("plugin.load", &json!({"target": ch, "device": "dev-10"})).unwrap();
    p.edit("plugin.load", &json!({"target": ch, "device": "dev-11"})).unwrap();
    let a = p.edit("track.add", &json!({"type": "sample", "name": "Drums"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
    p.edit("clip.import_file", &json!({"path": "/fake/factory-samples/Kick Loop.wav", "track": a, "position": 0})).unwrap();
    // Bass plays through its first bar (its meter moves while playing).
    let c = p.edit("clip.add", &json!({"track": p.tracks[0].id, "position": 0, "length": 768, "name": "bass"})).unwrap().unwrap();
    let notes: Vec<_> = (0..16).map(|i| json!({"key": 40, "position": i * 48, "length": 48})).collect();
    p.edit("note.add_many", &json!({"clip": c["id"], "notes": notes})).unwrap();
    p.modified = false;
    p
}

pub fn rig(view: &str) -> Rig {
    let mut r = Rig::new(song());
    r.settle();
    r.run(Command::SelectTrack(r.track("Bass").id));
    r.run(Command::Desk(DeskCmd::View(crate::devices_w9::VIEWS.iter().find(|v| v.0 == view).unwrap().0)));
    r.settle();
    r
}

pub fn press(r: &mut Rig, key: &str) {
    assert!(r.rt.find(key).is_some(), "no control {key}; status {}", r.rt.state.status);
    keyon(r, key, Key::Text(" ".into()), Mods::default());
}

pub fn keyon(r: &mut Rig, key: &str, k: Key, mods: Mods) {
    let f = key.to_string();
    r.rt.update(move |_, tx| tx.focus(f, true));
    r.frames(1);
    r.key(k, mods);
    r.settle();
}

/// Type `text` into the desk field `key` and submit it.
pub fn typed(r: &mut Rig, key: &str, text: &str) {
    press(r, key);
    let t = text.to_string();
    r.rt.update(move |s, _| s.desk.edit = rune::TextEdit::new(&t));
    keyon(r, &format!("edit-{key}"), Key::Enter, Mods::default());
}

pub fn get(r: &Rig, cmd: &str, args: Value) -> Value {
    r.rt.state.engine.desk().and_then(|d| d.get(cmd, &args).cloned()).unwrap_or_default()
}

pub fn last(r: &Rig, cmd: &str) -> Value {
    r.fe.requests().into_iter().rfind(|q| q["cmd"] == cmd).map(|q| q["args"].clone()).unwrap_or_default()
}

pub fn sent(r: &Rig, cmd: &str) -> usize {
    r.fe.requests().into_iter().filter(|q| q["cmd"] == cmd).count()
}

pub fn ch(r: &Rig) -> String {
    crate::desk_ui::selected_channel(&r.rt.state).unwrap().1
}

pub fn clean(r: &Rig, what: &str) {
    let v = crate::a11y_tests::violations(&r.rt, what);
    assert!(v.is_empty(), "{what}: {v:?}");
}

#[test]
fn a_clip_effects_parameter_is_typed_and_refused_outside_the_engines_range() {
    let mut r = rig("clipfx");
    let clip = r.rt.state.project.clips.iter().find(|c| matches!(c.kind, crate::model::ClipKind::Audio { .. })).unwrap().id;
    r.rt.update(move |s, _| s.sel = crate::state::Selection::Clips(vec![clip]));
    r.settle();
    let cid = format!("clip-{clip}");
    press(&mut r, "clipfx-add");
    press(&mut r, "cards-pick-dev-10");
    let dev = r.fe.project().chains.get(&cid).unwrap()[0].clone();
    press(&mut r, &format!("clipfx-open-{}", dev.id));
    let vol = &dev.params[2];
    let key = crate::w15_fields::param_key(&cid, &dev.id, 2, vol.min, vol.max);
    let d0 = r.fe.undo_depth();
    typed(&mut r, &key, "33.25");
    assert_eq!(last(&r, "plugin.param_set"), json!({"target": cid, "plugin": dev.id, "index": 2, "value": 33.25}));
    assert!((r.fe.project().chains.get(&cid).unwrap()[0].params[2].value - 33.25).abs() < 1e-9);
    assert_eq!(r.fe.undo_depth() - d0, 1, "one undo step");
    assert!(r.rt.state.desk.editing.is_none(), "the field closes when its value is sent");
    // Outside the engine's range: said, the text kept, nothing sent (never clamped).
    let n = sent(&r, "plugin.param_set");
    typed(&mut r, &key, &format!("{}", vol.max + 1.0));
    assert!(r.rt.state.status.contains("outside"), "{}", r.rt.state.status);
    assert_eq!(sent(&r, "plugin.param_set"), n);
    assert_eq!(r.rt.state.desk.editing.as_deref(), Some(key.as_str()), "still being typed");
    typed_again(&mut r, &key, "not a number");
    assert!(r.rt.state.status.contains("not a number"), "{}", r.rt.state.status);
    assert_eq!(sent(&r, "plugin.param_set"), n);
    // A switch has no number box.
    assert!(r.rt.find(&crate::w15_fields::param_key(&cid, &dev.id, 0, 0.0, 1.0)).is_none());
    assert!(r.reconcile().is_empty());
    clean(&r, "clip effects typed value");
}

/// Replace the text of the field already being typed into and submit it.
fn typed_again(r: &mut Rig, key: &str, text: &str) {
    let t = text.to_string();
    r.rt.update(move |s, _| s.desk.edit = rune::TextEdit::new(&t));
    keyon(r, &format!("edit-{key}"), Key::Enter, Mods::default());
}

#[test]
fn randomise_and_blend_ask_their_amounts_and_an_edit_that_changes_nothing_is_no_step() {
    let mut r = rig("chain");
    let c = ch(&r);
    let id = r.fe.project().chains.get(&c).unwrap()[0].id.clone();
    let dev = json!({"target": c, "plugin": id});
    let vol = |r: &Rig| r.fe.project().chains.get(&c).unwrap()[0].params[2].value;
    // Randomise: the engine's own amount; Randomise by...: the typed one.
    press(&mut r, &format!("card-rand-{id}"));
    assert_eq!(last(&r, "plugin.randomise"), dev);
    typed(&mut r, &format!("rand:{c}:{id}"), "40%");
    assert_eq!(last(&r, "plugin.randomise")["amount"], 0.4);
    let n = sent(&r, "plugin.randomise");
    typed(&mut r, &format!("rand:{c}:{id}"), "1.5");
    assert!(r.rt.state.status.contains("outside 0..1"), "{}", r.rt.state.status);
    assert_eq!(sent(&r, "plugin.randomise"), n, "refused before sending: the engine would clamp it without a word");
    r.run(Command::Desk(DeskCmd::Edit(None)));
    r.settle();
    // An amount of 0 changes nothing: no undo step (as the engine).
    let d0 = r.fe.undo_depth();
    typed(&mut r, &format!("rand:{c}:{id}"), "0");
    assert_eq!(last(&r, "plugin.randomise")["amount"], 0.0);
    assert_eq!(r.fe.undo_depth(), d0);
    // Blend: refused by the engine until A and B are stored; then the typed amount between them.
    typed(&mut r, &format!("blend:{c}:{id}"), "0.5");
    assert!(r.rt.state.status.contains("store the two settings"), "{}", r.rt.state.status);
    let set = |r: &mut Rig, v: f64, slot: &str| {
        let mut a = dev.clone();
        a["index"] = json!(2);
        a["value"] = json!(v);
        r.run(Command::Desk(DeskCmd::Act { cmd: "plugin.param_set".into(), args: a, label: "Set".into() }));
        let mut b = dev.clone();
        b["action"] = json!("store");
        b["slot"] = json!(slot);
        r.run(Command::Desk(DeskCmd::Act { cmd: "plugin.ab".into(), args: b, label: "Store".into() }));
        r.settle();
    };
    set(&mut r, 20.0, "a");
    set(&mut r, 100.0, "b");
    let d0 = r.fe.undo_depth();
    typed(&mut r, &format!("blend:{c}:{id}"), "25%");
    assert_eq!(last(&r, "plugin.blend"), json!({"target": c, "plugin": id, "amount": 0.25}));
    assert!((vol(&r) - 40.0).abs() < 1e-6, "a quarter of the way from A (20) to B (100): {}", vol(&r));
    assert_eq!(r.fe.undo_depth() - d0, 1);
    typed(&mut r, &format!("blend:{c}:{id}"), "0.25");
    assert_eq!(r.fe.undo_depth() - d0, 1, "the same blend again changes nothing: no step");
    assert!(r.reconcile().is_empty());
    clean(&r, "device card amounts");
}

#[test]
fn the_fake_follows_the_measured_engine_for_open_file_parameter_search_and_chain_loads() {
    let mut p = song();
    let (bass, keys) = (p.tracks[0].id.clone(), p.tracks[1].id.clone());
    let ch = p.tracks[0].channel.clone().unwrap();
    let drums = p.tracks.iter().find(|t| t.name == "Drums").unwrap().id.clone();
    let err = |r: Result<Option<Value>, (&'static str, String)>| r.unwrap_err();
    let wav = "/fake/factory-samples/Kick Loop.wav";
    // `plugin.open_file`: target, then path, then whether the instrument opens the file.
    assert_eq!(err(p.edit("plugin.open_file", &json!({"target": "trk-999", "path": wav}))), ("not_found", format!("no track trk-999 (the song has {})", p.tracks.len())));
    assert_eq!(err(p.edit("plugin.open_file", &json!({"target": bass, "path": "rel.wav"}))).0, "invalid_args");
    for t in [&bass, &drums, &ch] {
        assert_eq!(err(p.edit("plugin.open_file", &json!({"target": t, "path": wav}))), ("refused", format!("the instrument on {t} does not open .wav files")));
    }
    assert_eq!(p.edit("plugin.open_file", &json!({"target": keys, "path": wav})).unwrap().unwrap()["device_plugin"], "audiofileprocessor");
    assert_eq!(p.tracks[1].name, "Kick Loop", "the track takes the file's name");
    // `plugin.param_search`: an empty query is refused; without a target every device is searched.
    assert_eq!(p.read("plugin.param_search", &json!({"target": ch, "query": ""})).unwrap().unwrap_err().1, "'query' is the text to look for");
    let all = p.read("plugin.param_search", &json!({"query": "vol"})).unwrap().unwrap();
    assert!(all["parameters"].as_array().unwrap().iter().any(|x| x["plugin"] == "inst") && all["parameters"].as_array().unwrap().iter().any(|x| x["target"] == ch.as_str()), "{all}");
    // One `plugin.load`: chain 0 is the channel's own, a parallel chain is the rack's count.
    p.edit("rack.add_chain", &json!({"channel": ch})).unwrap();
    let n = p.chains.get(&ch).unwrap().len();
    assert_eq!(p.edit("plugin.load", &json!({"target": ch, "device": "dev-10", "chain": 1})).unwrap().unwrap()["chain"], 1);
    assert_eq!(p.chains.get(&ch).unwrap().len(), n, "not added to the channel's own chain");
    assert_eq!(p.read("rack.get_state", &json!({"channel": ch})).unwrap().unwrap()["chains"][1]["devices"], 1);
    assert_eq!(err(p.edit("plugin.load", &json!({"target": ch, "device": "dev-10", "chain": 7}))).0, "invalid_args");
    // Amounts outside 0..1 are clamped by the engine (the UI refuses them first).
    let id = p.chains.get(&ch).unwrap()[0].id.clone();
    assert_eq!(p.edit("plugin.randomise", &json!({"target": ch, "plugin": id, "amount": 1.5})).unwrap().unwrap()["amount"], 1.0);
}

/// The Mixer tab with the engine's view options read.
fn mixer_rig() -> Rig {
    let mut r = Rig::new(song());
    r.settle();
    r.run(Command::SelectTrack(r.track("Bass").id));
    r.rt.update(|s, _| {
        s.show_dock = true;
        s.dock_tab = crate::state::DockTab::Mixer;
    });
    r.settle();
    r
}

fn view_opt(r: &mut Rig, args: Value) {
    r.run(Command::Desk(DeskCmd::Act { cmd: "window.mixer_view".into(), args, label: "Mixer View".into() }));
    r.settle();
}

#[test]
fn the_mixer_strips_are_drawn_with_the_engines_view_options() {
    let mut r = mixer_rig();
    let (bass, keys) = (r.track("Bass").id, r.track("Keys").id);
    let master = r.rt.state.project.tracks.iter().find(|t| t.kind == crate::model::TrackKind::Master).unwrap().id;
    let has = |r: &Rig, k: String| r.rt.find(&k).is_some();
    let width = |r: &Rig, id| r.rt.presented(&format!("strip-{id}")).unwrap().0[2];
    let d0 = r.fe.undo_depth();
    // The engine's defaults: number, meter line, sends and pan shown, normal width.
    assert!(has(&r, format!("strip-number-{bass}")) && has(&r, format!("strip-meterline-{bass}")) && has(&r, format!("strip-sends-{bass}")) && has(&r, format!("pan-{bass}")));
    assert!((width(&r, bass) - crate::mixer::STRIP_W).abs() < 0.5);
    let kind = |r: &Rig| r.rt.elements().iter().find(|e| e.key.as_deref() == Some(&format!("strip-kind-{bass}"))).and_then(|e| e.label.clone().or(e.text.clone())).unwrap_or_default();
    assert!(kind(&r).contains("2 FX"), "inserts shown: {}", kind(&r));
    // Width, then each section off.
    view_opt(&mut r, json!({"strip_width": "wide"}));
    assert!((width(&r, bass) - crate::mixer::STRIP_W * 88.0 / 56.0).abs() < 0.5);
    view_opt(&mut r, json!({"strip_width": "narrow"}));
    assert!((width(&r, bass) - crate::mixer_opts::NARROW).abs() < 0.5);
    // Nothing of a narrow strip reaches into its neighbour (mute, solo and the clip light wrap).
    let strip = r.rt.presented(&format!("strip-{bass}")).unwrap().0;
    for k in [format!("strip-mute-{bass}"), format!("strip-solo-{bass}"), format!("cliplight-{bass}")] {
        let c = r.rt.presented(&k).unwrap_or_else(|| panic!("no {k}")).0;
        assert!(c[0] >= strip[0] - 0.5 && c[0] + c[2] <= strip[0] + strip[2] + 0.5, "{k} {c:?} is outside its strip {strip:?}");
    }
    view_opt(&mut r, json!({"show_pan": false, "show_number": false, "show_meter_info": false, "show_sends": false, "show_inserts": false}));
    assert!(!has(&r, format!("strip-number-{bass}")) && !has(&r, format!("strip-meterline-{bass}")) && !has(&r, format!("strip-sends-{bass}")) && !has(&r, format!("pan-{bass}")));
    assert!(!kind(&r).contains("FX"), "{}", kind(&r));
    // Density and view (the Qt rule): compact hides inserts and sends, the routing view keeps the sends.
    view_opt(&mut r, json!({"show_pan": true, "show_number": true, "show_meter_info": true, "show_sends": true, "show_inserts": true, "strip_width": "normal", "density": "compact"}));
    assert!(!has(&r, format!("strip-sends-{bass}")) && !kind(&r).contains("FX"));
    view_opt(&mut r, json!({"density": "expanded", "view": "routing"}));
    assert!(has(&r, format!("strip-sends-{bass}")) && !kind(&r).contains("FX"));
    view_opt(&mut r, json!({"view": "mix"}));
    assert!(kind(&r).contains("2 FX"));
    // Show Channels: the engine's filter decides which strips are there (the master always).
    view_opt(&mut r, json!({"filter": "audio"}));
    assert!(!has(&r, format!("strip-{bass}")) && !has(&r, format!("strip-{keys}")) && has(&r, format!("strip-{master}")), "{:?}", get(&r, "window.mixer_view", json!({}))["visible_channels"]);
    view_opt(&mut r, json!({"filter": "instruments"}));
    assert!(has(&r, format!("strip-{bass}")) && has(&r, format!("strip-{keys}")));
    // The "selected" filter: the engine's manual set, toggled from the Console view (below); here set directly.
    let (bass_ch, keys_ch) = (ch(&r), r.rt.state.engine.mixer_view().unwrap().strip(keys).unwrap().channel.clone().unwrap());
    view_opt(&mut r, json!({"filter": "selected", "selected_channels": [keys_ch]}));
    assert!(has(&r, format!("strip-{keys}")) && !has(&r, format!("strip-{bass}")) && has(&r, format!("strip-{master}")));
    // Follow Arranger Selection: the selected track's strip instead (the engine alone answers the master only);
    // the manual set is kept, and nothing is sent when the selection moves.
    view_opt(&mut r, json!({"follow_selection": true}));
    assert_eq!(get(&r, "window.mixer_view", json!({}))["visible_channels"], json!(["ch-0"]), "a serve-mode engine follows no arranger");
    assert!(has(&r, format!("strip-{bass}")) && !has(&r, format!("strip-{keys}")) && has(&r, format!("strip-{master}")));
    let n = sent(&r, "window.mixer_view");
    r.run(Command::SelectTrack(keys));
    r.settle();
    assert!(has(&r, format!("strip-{keys}")) && !has(&r, format!("strip-{bass}")));
    assert_eq!(sent(&r, "window.mixer_view"), n, "following sends nothing");
    assert_eq!(get(&r, "window.mixer_view", json!({}))["selected_channels"], json!([keys_ch]), "the manual set is kept");
    let _ = bass_ch;
    assert_eq!(r.fe.undo_depth(), d0, "view options are interface state: no undo step");
    assert!(r.reconcile().is_empty());
    clean(&r, "mixer with view options");
}

#[test]
fn the_meters_follow_the_meter_mode_and_scale_and_the_console_lists_every_view_choice() {
    let mut r = mixer_rig();
    let bass = r.track("Bass").id;
    let level = |r: &Rig| r.rt.state.engine.snapshot().meter(bass).0;
    let reaches = |r: &mut Rig, what: &str, want: f32| {
        for _ in 0..600 {
            if (level(r) - want).abs() < 0.01 {
                return;
            }
            r.frames(1);
        }
        panic!("{what}: the bar is at {}, not {want}", level(r));
    };
    view_opt(&mut r, json!({"meter_mode": "rms", "meter_scale": "db42"}));
    r.run(Command::Play);
    // The fake's sounding channel reads RMS 0.25 and a pre-fader peak of 0.35.
    let h = |floor: f32, amp: f32| (20.0 * amp.log10() - floor) / (6.0 - floor);
    reaches(&mut r, "RMS on the -42 dB scale", h(-42.0, 0.25));
    view_opt(&mut r, json!({"meter_mode": "pre_fader"}));
    reaches(&mut r, "the pre-fader peak", h(-42.0, 0.35));
    view_opt(&mut r, json!({"meter_scale": "db60"}));
    reaches(&mut r, "the -60 dB scale", h(-60.0, 0.35));
    view_opt(&mut r, json!({"meter_mode": "rms", "meter_scale": "linear", "meter_falloff": "medium"}));
    reaches(&mut r, "the linear scale", 0.125);
    view_opt(&mut r, json!({"peak_hold": "off"}));
    r.frames(3);
    assert_eq!(r.rt.state.engine.snapshot().meter(bass).1, 0.0, "peak hold off: no peak line");
    r.run(Command::Stop);
    r.settle();
    // The Console view lists every choice of the Qt Mixer View menu, from the engine's schema.
    r.run(Command::Desk(DeskCmd::Show(false)));
    r.run(Command::Desk(DeskCmd::Choose { slot: "routing-view".into(), value: "console".into() }));
    r.settle();
    assert!(r.rt.find("mx-view-peak-note").is_none(), "RMS mode: no note");
    press(&mut r, "mx-view-meter_mode-peak");
    assert!(r.rt.find("mx-view-peak-note").is_some(), "the peak mode says what the bars show");
    for k in ["mx-view-view-routing", "mx-view-density-compact", "mx-view-strip_width-narrow", "mx-view-filter-selected", "mx-view-filter-returns", "mx-view-meter_mode-pre_fader", "mx-view-meter_scale-linear", "mx-view-meter_falloff-slow", "mx-view-peak_hold-6s", "mx-view-show_macros", "mx-view-follow_selection", "mx-view-show_sends", "mx-view-show_number"] {
        assert!(r.rt.find(k).is_some(), "no {k}");
    }
    press(&mut r, "mx-view-filter-used");
    assert_eq!(get(&r, "window.mixer_view", json!({}))["filter"], "used");
    press(&mut r, "mx-view-follow_selection");
    assert_eq!(get(&r, "window.mixer_view", json!({}))["follow_selection"], true);
    // The manual "selected" set: the selected channel added, then removed.
    let c = ch(&r);
    press(&mut r, "mx-view-selected");
    assert_eq!(get(&r, "window.mixer_view", json!({}))["selected_channels"], json!([c]));
    press(&mut r, "mx-view-selected");
    assert_eq!(get(&r, "window.mixer_view", json!({}))["selected_channels"], json!([]));
    clean(&r, "console view options");
}
