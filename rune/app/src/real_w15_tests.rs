//! W15 (wave 4) on the real engine (gated on `ZENE_ENGINE_BIN`; the shared W8 rig: a sandboxed
//! engine, Dummy audio, NO SOUND). A second connection builds each fixture and reads the engine
//! afresh after each act; undo steps are measured with `control.undo_depth`. Evidence:
//! `$ZENE_ENGINE_EVIDENCE/real-w15-*/evidence.json`.

use rune::{Key, Mods};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::DeskCmd;
use crate::real_devices_w9_tests::typed;
use crate::real_w8_rig::Rig;

fn view(r: &mut Rig, v: &'static str) {
    r.run(Command::Desk(DeskCmd::View(v)));
}

fn desk(r: &Rig, cmd: &str, args: Value) -> Value {
    r.rt.state.engine.desk().and_then(|d| d.get(cmd, &args).cloned()).unwrap_or_default()
}

pub fn str_of(v: &Value) -> String {
    v.as_str().unwrap_or("").to_string()
}

/// The catalogue id of a built-in effect by its plug-in name.
pub fn device(r: &Rig, name: &str) -> String {
    let l = r.call("plugin.list", json!({"kind": "effect", "loadable_only": true}));
    str_of(&l["devices"].as_array().unwrap().iter().find(|d| d["name"] == name).unwrap_or_else(|| panic!("no effect {name}"))["id"])
}

/// An instrument track `name` on a channel of its own carrying `effects`: (track, channel).
pub fn track_with(r: &mut Rig, name: &str, effects: &[&str]) -> (String, String) {
    let t = str_of(&r.call("track.add", json!({"type": "instrument", "name": name, "instrument": "tripleoscillator"}))["id"]);
    let ch = str_of(&r.call("mixer.add_channel", json!({}))["channel"]);
    r.call("track.set_mixer_channel", json!({"track": t, "channel": ch}));
    for n in effects {
        let d = device(r, n);
        r.call("plugin.load", json!({"target": ch, "device": d}));
    }
    r.settle();
    (t, ch)
}

/// The devices of a target's own chain, read afresh on the second connection.
pub fn devices(r: &Rig, target: &str) -> Vec<Value> {
    r.call("dsp.get_state", json!({"target": target}))["chains"][0]["devices"].as_array().cloned().unwrap_or_default()
}

/// A device's parameter by name: (index, value, min, max).
pub fn param(dev: &Value, name: &str) -> (i64, f64, f64, f64) {
    let p = dev["parameters"].as_array().unwrap().iter().find(|p| p["name"] == name).unwrap_or_else(|| panic!("no parameter {name} in {dev}"));
    (p["index"].as_i64().unwrap(), p["value"].as_f64().unwrap(), p["min"].as_f64().unwrap(), p["max"].as_f64().unwrap())
}

/// Run `f`, and record how many engine undo steps it made under `what`.
pub fn measured(r: &mut Rig, steps: &mut Vec<Value>, what: &str, f: impl FnOnce(&mut Rig)) -> i64 {
    let d0 = r.depth();
    f(r);
    let made = r.depth() - d0;
    eprintln!("real-w15: {what}: {made} undo step(s); {}", r.rt.state.status);
    steps.push(json!({"act": what, "undo_steps": made, "status": r.rt.state.status}));
    made
}

#[test]
fn real_engine_typed_amounts_find_parameter_editor_options_and_a_clip_effects_typed_value() {
    let Some(mut r) = Rig::start("real-w15-device-menu") else { return };
    let (t, ch) = track_with(&mut r, "Bass", &["amplifier"]);
    r.run(Command::SelectTrack(crate::zene_view::ui_id(&t)));
    view(&mut r, "chain");
    let mut steps = Vec::new();
    let id = str_of(&devices(&r, &ch)[0]["id"]);
    let dev = json!({"target": ch, "plugin": id});
    let (vix, ..) = param(&devices(&r, &ch)[0], "Volume");
    let volume = |r: &Rig| param(&devices(r, &ch)[0], "Volume").1;
    // Randomise (the engine's amount), Randomise by... (typed), an amount of 0 (no step), one out of range (not sent).
    assert_eq!(measured(&mut r, &mut steps, "Randomise", |r| r.press(&format!("card-rand-{id}"))), 1);
    assert_eq!(measured(&mut r, &mut steps, "Randomise by 40%", |r| typed(r, &format!("rand:{ch}:{id}"), "40%")), 1);
    assert_eq!(measured(&mut r, &mut steps, "Randomise by 0", |r| typed(r, &format!("rand:{ch}:{id}"), "0")), 0);
    let v0 = volume(&r);
    assert_eq!(measured(&mut r, &mut steps, "Randomise by 1.5 (refused before sending)", |r| typed(r, &format!("rand:{ch}:{id}"), "1.5")), 0);
    assert!(r.rt.state.status.contains("outside 0..1"), "{}", r.rt.state.status);
    assert_eq!(volume(&r), v0);
    r.run(Command::Desk(DeskCmd::Edit(None)));
    // Blend A and B...: the engine's refusal without stored settings, then a quarter of the way from A to B.
    assert_eq!(measured(&mut r, &mut steps, "Blend without A and B", |r| typed(r, &format!("blend:{ch}:{id}"), "0.5")), 0);
    assert!(r.rt.state.status.contains("store the two settings"), "{}", r.rt.state.status);
    for (v, slot) in [(20.0, "a"), (100.0, "b")] {
        r.call("plugin.param_set", json!({"target": ch, "plugin": id, "index": vix, "value": v}));
        let mut a = dev.clone();
        a["action"] = json!("store");
        a["slot"] = json!(slot);
        r.call("plugin.ab", a);
    }
    r.settle();
    assert_eq!(measured(&mut r, &mut steps, "Blend 25%", |r| typed(r, &format!("blend:{ch}:{id}"), "25%")), 1);
    let blended = volume(&r);
    assert!((blended - 40.0).abs() < 0.01, "a quarter of the way from 20 to 100: {blended}");
    assert_eq!(measured(&mut r, &mut steps, "Blend 25% again (nothing changes)", |r| typed(r, &format!("blend:{ch}:{id}"), "0.25")), 0);
    // Find Parameter: the panel's list is the engine's answer.
    r.rt.update(|s, _| s.desk.rack.pfind = rune::TextEdit::new("vol"));
    r.focus("cards-find");
    r.key(Key::Enter, Mods::default());
    let q = json!({"target": ch, "query": "vol"});
    let found = r.call("plugin.param_search", q.clone());
    assert_eq!(desk(&r, "plugin.param_search", q), found);
    assert_eq!(found["count"], 1, "{found}");
    assert!(r.rt.find(&format!("cards-found-{id}-{vix}")).is_some(), "the match is listed");
    // More: the generic editor and the editor zoom (typed; outside 0.5..3 refused before sending).
    r.press(&format!("card-more-{id}"));
    let options = |r: &Rig| r.call("plugin.options", dev.clone());
    assert_eq!(measured(&mut r, &mut steps, "Generic editor on", |r| r.press(&format!("more-generic-{id}"))), 1);
    assert_eq!(options(&r)["generic_editor"], true);
    assert_eq!(measured(&mut r, &mut steps, "Editor zoom 1.5", |r| typed(r, &format!("scale:{ch}:{id}"), "1.5")), 1);
    assert_eq!(options(&r)["editor_scale"], 1.5);
    assert_eq!(desk(&r, "plugin.options", dev.clone()), options(&r));
    assert_eq!(measured(&mut r, &mut steps, "Editor zoom 5 (refused before sending)", |r| typed(r, &format!("scale:{ch}:{id}"), "5")), 0);
    assert_eq!(options(&r)["editor_scale"], 1.5);
    r.run(Command::Desk(DeskCmd::Edit(None)));
    let d = r.reconcile();
    assert!(d.is_empty(), "{d:#?}");
    // A clip effect's parameter typed, as the Qt dialog's number box.
    let bin = std::path::PathBuf::from(std::env::var_os("ZENE_ENGINE_BIN").unwrap_or_default());
    let kick = bin.parent().and_then(|b| b.parent()).unwrap().join("data/samples/drums/kick01.ogg").display().to_string();
    let st = str_of(&r.call("track.add", json!({"type": "sample", "name": "Drums"}))["id"]);
    let made = r.call("clip.import_file", json!({"path": kick, "track": st, "position": 0}));
    r.settle();
    let clip = r.rt.state.project.clips.iter().find(|c| matches!(c.kind, crate::model::ClipKind::Audio { .. })).unwrap_or_else(|| panic!("no audio clip after {made}")).id;
    r.rt.update(move |s, _| s.sel = crate::state::Selection::Clips(vec![clip]));
    view(&mut r, "clipfx");
    let cid = format!("clip-{clip}");
    let amp = device(&r, "amplifier");
    r.press("clipfx-add");
    assert_eq!(measured(&mut r, &mut steps, "Add clip effect", |r| r.press(&format!("cards-pick-{amp}"))), 1);
    let cdev = devices(&r, &cid)[0].clone();
    let cfx = str_of(&cdev["id"]);
    let (ix, _, lo, hi) = param(&cdev, "Volume");
    r.press(&format!("clipfx-open-{cfx}"));
    let key = crate::w15_fields::param_key(&cid, &cfx, ix, lo, hi);
    assert_eq!(measured(&mut r, &mut steps, "Clip effect Volume typed 33.25", |r| typed(r, &key, "33.25")), 1);
    let typed_value = param(&devices(&r, &cid)[0], "Volume").1;
    assert!((typed_value - 33.25).abs() < 0.01, "{typed_value}");
    assert_eq!(measured(&mut r, &mut steps, "Clip effect Volume typed above its range (refused before sending)", |r| typed(r, &key, &format!("{}", hi + 1.0))), 0);
    assert!(r.rt.state.status.contains("outside"), "{}", r.rt.state.status);
    assert!((param(&devices(&r, &cid)[0], "Volume").1 - typed_value).abs() < 1e-9);
    r.run(Command::Desk(DeskCmd::Edit(None)));
    assert_eq!(measured(&mut r, &mut steps, "Undo the typed value", |r| r.ctrl('z', false)), -1);
    assert!((param(&devices(&r, &cid)[0], "Volume").1 - 100.0).abs() < 0.01, "Undo puts the value back");
    r.finish("device-menu.mmpz", &json!({"steps": steps, "blended_volume": blended, "found": found, "clip_effect_typed": typed_value, "volume_range": [lo, hi]}));
}

#[test]
fn real_engine_rack_wrap_remove_chain_macro_targets_macro_set_and_receive() {
    let Some(mut r) = Rig::start("real-w15-rack") else { return };
    let (t, ch) = track_with(&mut r, "Bass", &["amplifier"]);
    let (_, keys_ch) = track_with(&mut r, "Keys", &[]);
    r.run(Command::SelectTrack(crate::zene_view::ui_id(&t)));
    view(&mut r, "rack");
    let mut steps = Vec::new();
    let rack = |r: &Rig| r.call("rack.get_state", json!({"channel": ch}));
    // Wrap the channel's chain into a parallel chain, then remove that chain.
    let wrap = measured(&mut r, &mut steps, "rack.wrap", |r| r.press("rk-wrap"));
    let wrapped = rack(&r);
    assert_eq!(wrapped["chain_count"], 2, "{wrapped}");
    assert_eq!(wrapped["chains"][1]["devices"], 1, "the Amplifier moved into the new chain: {wrapped}");
    assert!(devices(&r, &ch).is_empty(), "the channel's own chain is empty after the wrap");
    assert_eq!(desk(&r, "rack.get_state", json!({"channel": ch})), wrapped);
    assert_eq!(wrap, 1);
    assert_eq!(measured(&mut r, &mut steps, "rack.remove_chain", |r| r.press("rk-rm-chain-1")), 1);
    assert_eq!(rack(&r)["chain_count"], 1);
    // A macro bound to an Amplifier's Volume: the macro's value moves the parameter; then unbound.
    let amp = device(&r, "amplifier");
    r.call("plugin.load", json!({"target": ch, "device": amp}));
    let m = str_of(&r.call("rack.macro_add", json!({"channel": ch, "name": "Drive"}))["macro"]);
    r.settle();
    let (vix, _, lo, hi) = param(&devices(&r, &ch)[0], "Volume");
    r.press(&format!("rk-bind-{m}"));
    assert_eq!(measured(&mut r, &mut steps, "rack.macro_target_add", |r| r.press(&format!("rk-bindp-{m}-0-{vix}"))), 1);
    let bound = rack(&r)["macros"][0].clone();
    assert_eq!(bound["target_count"], 1, "{bound}; {}", r.rt.state.status);
    assert_eq!(measured(&mut r, &mut steps, "rack.macro_set 0.25", |r| typed(r, &format!("macro:{ch}:{m}"), "0.25")), 1);
    assert_eq!(rack(&r)["macros"][0]["value"], 0.25);
    let driven = param(&devices(&r, &ch)[0], "Volume").1;
    assert!((driven - (lo + (hi - lo) * 0.25)).abs() < 0.01, "the macro drives Volume over its whole range ({lo}..{hi}): {driven}");
    assert_eq!(desk(&r, "rack.get_state", json!({"channel": ch})), rack(&r));
    assert_eq!(measured(&mut r, &mut steps, "rack.macro_target_remove", |r| r.press(&format!("rk-unbind-{m}-0"))), 1);
    assert_eq!(rack(&r)["macros"][0]["target_count"], 0);
    // Receive Keys's channel here: a Receiver device on this chain and a send from Keys.
    let receive = measured(&mut r, &mut steps, "chain.receive", |r| r.press(&format!("rk-recv-{keys_ch}")));
    let names: Vec<String> = devices(&r, &ch).iter().map(|d| str_of(&d["display_name"])).collect();
    assert!(names.iter().any(|n| n.contains("Receiver")), "{names:?}; {}", r.rt.state.status);
    let matrix = r.call("routing.matrix", json!({}));
    let sends = matrix.to_string();
    assert!(receive >= 1, "receive is undoable");
    let d = r.reconcile();
    assert!(d.is_empty(), "{d:#?}");
    r.finish("rack.mmpz", &json!({"steps": steps, "wrapped": wrapped, "bound": bound, "driven_volume": driven, "devices_after_receive": names, "matrix_bytes": sends.len()}));
}

fn view_opt(r: &mut Rig, args: Value) {
    r.run(Command::Desk(DeskCmd::Act { cmd: "window.mixer_view".into(), args, label: "Mixer View".into() }));
}

#[test]
fn real_engine_mixer_strips_and_meters_follow_the_view_options() {
    let Some(mut r) = Rig::start("real-w15-mixer-view") else { return };
    let (t, ch) = track_with(&mut r, "Bass", &["amplifier"]);
    let (t2, ch2) = track_with(&mut r, "Keys", &[]);
    let clip = str_of(&r.call("clip.add", json!({"track": t, "position": 0, "length": 768}))["id"]);
    let notes: Vec<Value> = (0..16).map(|i| json!({"key": 45, "position": i * 48, "length": 48})).collect();
    r.call("note.add_many", json!({"clip": clip, "notes": notes}));
    r.settle();
    let (bass, keys) = (crate::zene_view::ui_id(&t), crate::zene_view::ui_id(&t2));
    r.run(Command::SelectTrack(bass));
    r.rt.update(|s, _| {
        s.show_dock = true;
        s.dock_tab = crate::state::DockTab::Mixer;
    });
    r.settle();
    let d0 = r.depth();
    let has = |r: &Rig, k: String| r.rt.find(&k).is_some();
    let width = |r: &Rig| r.rect(&format!("strip-{bass}"))[2];
    let engine = |r: &Rig| r.call("window.mixer_view", json!({}));
    let defaults = engine(&r);
    // The engine's defaults, then each option, read back on the second connection.
    assert!(has(&r, format!("strip-number-{bass}")) && has(&r, format!("strip-meterline-{bass}")) && has(&r, format!("strip-sends-{bass}")) && has(&r, format!("pan-{bass}")), "{defaults}");
    let normal = width(&r);
    view_opt(&mut r, json!({"strip_width": "wide"}));
    let wide = width(&r);
    view_opt(&mut r, json!({"strip_width": "narrow"}));
    let narrow = width(&r);
    assert!(narrow < normal && normal < wide, "{narrow} {normal} {wide}");
    assert_eq!(engine(&r)["strip_width"], "narrow");
    view_opt(&mut r, json!({"strip_width": "normal", "show_pan": false, "show_number": false, "show_meter_info": false, "show_sends": false}));
    assert!(!has(&r, format!("strip-number-{bass}")) && !has(&r, format!("strip-meterline-{bass}")) && !has(&r, format!("strip-sends-{bass}")) && !has(&r, format!("pan-{bass}")));
    view_opt(&mut r, json!({"show_pan": true, "show_number": true, "show_meter_info": true, "show_sends": true, "density": "compact"}));
    assert!(!has(&r, format!("strip-sends-{bass}")), "compact hides the sends");
    view_opt(&mut r, json!({"density": "expanded", "view": "routing"}));
    assert!(has(&r, format!("strip-sends-{bass}")));
    view_opt(&mut r, json!({"view": "mix"}));
    // Show Channels: the strips are the engine's visible channels.
    let mut filters = Vec::new();
    for f in ["audio", "instruments", "returns", "used", "all"] {
        view_opt(&mut r, json!({"filter": f}));
        let vis: Vec<String> = engine(&r)["visible_channels"].as_array().unwrap().iter().map(str_of).collect();
        assert_eq!((has(&r, format!("strip-{bass}")), has(&r, format!("strip-{keys}"))), (vis.contains(&ch), vis.contains(&ch2)), "filter {f}: {vis:?}");
        filters.push(json!({"filter": f, "visible": vis}));
    }
    // The "selected" filter: the engine's manual set; with Follow Arranger Selection the engine (which has no
    // arranger in serve mode) answers the master alone and Rune shows its own selected track's strip.
    view_opt(&mut r, json!({"filter": "selected", "selected_channels": [ch2]}));
    assert_eq!(engine(&r)["visible_channels"].as_array().unwrap().len(), 2);
    assert!(has(&r, format!("strip-{keys}")) && !has(&r, format!("strip-{bass}")));
    view_opt(&mut r, json!({"follow_selection": true}));
    let followed = engine(&r);
    assert_eq!(followed["visible_channels"].as_array().unwrap().len(), 1, "the engine follows no arranger: {followed}");
    assert!(has(&r, format!("strip-{bass}")) && !has(&r, format!("strip-{keys}")), "Rune follows its own selection");
    r.run(Command::SelectTrack(keys));
    assert!(has(&r, format!("strip-{keys}")) && !has(&r, format!("strip-{bass}")));
    assert_eq!(engine(&r)["selected_channels"], json!([ch2]), "the manual set is kept");
    r.run(Command::SelectTrack(bass));
    view_opt(&mut r, json!({"filter": "all", "follow_selection": false}));
    assert_eq!(desk(&r, "window.mixer_view", json!({})), engine(&r));
    // Meters: the held pre-fader peak on the -60 dB scale is the engine's own reading of the channel.
    view_opt(&mut r, json!({"meter_mode": "pre_fader", "meter_scale": "db60", "peak_hold": "off"}));
    r.run(Command::Play);
    let t0 = std::time::Instant::now();
    while r.rt.state.engine.snapshot().meter(bass).0 <= 0.0 {
        assert!(t0.elapsed() < std::time::Duration::from_secs(20), "the Bass meter never moved");
        r.frame();
    }
    r.run(Command::Stop);
    r.settle();
    let m = r.call("mixer.meters", json!({}));
    let row = m["channels"].as_array().unwrap().iter().find(|c| c["channel"] == ch.as_str()).unwrap().clone();
    let pre = row["pre_peak_left"].as_f64().unwrap().max(row["pre_peak_right"].as_f64().unwrap()) as f32;
    let want = crate::mixer_opts::Scale(Some(-60.0)).height(pre);
    let (bar, line) = r.rt.state.engine.snapshot().meter(bass);
    assert!(pre > 0.0 && (bar - want).abs() < 0.01, "bar {bar}, the engine's held pre-fader peak {pre} draws at {want}");
    assert_eq!(line, 0.0, "peak hold off: no peak line");
    view_opt(&mut r, json!({"meter_scale": "linear"}));
    r.settle();
    let linear = r.rt.state.engine.snapshot().meter(bass).0;
    assert!((linear - (pre / 2.0).min(1.0)).abs() < 0.01, "linear: {linear} for {pre}");
    assert_eq!(r.depth() - d0, 0, "view options make no undo step");
    view_opt(&mut r, json!({"meter_mode": "peak", "meter_scale": "db42", "peak_hold": "1.5s"}));
    r.finish("mixer-view.mmpz", &json!({"widths": {"narrow": narrow, "normal": normal, "wide": wide}, "filters": filters, "followed_engine_visible": followed["visible_channels"], "pre_fader_peak": pre, "bar_db60": bar, "bar_linear": linear, "defaults": defaults}));
}
