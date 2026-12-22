//! W15 (wave 4) on the real engine: the Console view's "Mixer tools" column (`w15_more.rs`). Gated
//! on `ZENE_ENGINE_BIN`; the shared W8 rig (a sandboxed engine, Dummy audio, NO SOUND). The engine
//! is read on the second connection after each act. Evidence:
//! `$ZENE_ENGINE_EVIDENCE/real-w15-mixer-tools/evidence.json`.

use rune::{Key, Mods};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::DeskCmd;
use crate::real_w8_rig::Rig;
use crate::real_w15_tests::{measured, str_of, track_with};

/// Open the field `key` with its button, type `text`, submit.
fn typed(r: &mut Rig, open: &str, key: &str, text: &str) {
    r.press(open);
    let t = text.to_string();
    r.rt.update(move |s, _| s.desk.edit = rune::TextEdit::new(&t));
    r.focus(&format!("edit-{key}"));
    r.key(Key::Enter, Mods::default());
}

fn volume(r: &Rig, ch: &str) -> (f64, f64) {
    let m = r.call("mixer.get_state", json!({}));
    let c = m["channels"].as_array().unwrap().iter().find(|c| c["id"] == ch).unwrap_or_else(|| panic!("no {ch} in {m}")).clone();
    (c["volume"].as_f64().unwrap(), c["pan"].as_f64().unwrap_or(0.0))
}

#[test]
fn real_engine_mixer_tools_buses_ganged_faders_crossfader_eq_compare_usage_and_crash_counts() {
    let Some(mut r) = Rig::start("real-w15-mixer-tools") else { return };
    let (t, bass) = track_with(&mut r, "Bass", &[]);
    let (_, keys) = track_with(&mut r, "Keys", &[]);
    r.settle();
    r.run(Command::SelectTrack(crate::zene_view::ui_id(&t)));
    r.run(Command::Desk(DeskCmd::Show(false)));
    r.run(Command::Desk(DeskCmd::Choose { slot: "routing-view".into(), value: "console".into() }));
    r.settle();
    let mut steps: Vec<Value> = Vec::new();
    // A bus the engine makes and names; the selected channel routed into it.
    assert_eq!(r.call("bus.list", json!({}))["count"], 0);
    assert_eq!(measured(&mut r, &mut steps, "New bus (bus.create)", |r| r.press("mt-bus-new")), 1);
    let list = r.call("bus.list", json!({}));
    let bus = str_of(&list["buses"][0]["id"]);
    assert!(list["count"] == 1 && r.rt.find(&format!("mt-bus-route-{bus}")).is_some(), "{list}; status {}", r.rt.state.status);
    assert_eq!(measured(&mut r, &mut steps, "Route here (mixer.route_to)", |r| r.press(&format!("mt-bus-route-{bus}"))), 1);
    let usage = r.call("routing.usage", json!({"channel": bass}));
    assert!(usage["sends_to"].as_array().unwrap().iter().any(|x| *x == bus.as_str()), "{usage}");
    let shown = r.rt.state.engine.desk().and_then(|d| d.get("routing.usage", &json!({"channel": bass})).cloned()).unwrap_or_default();
    assert_eq!(shown, usage, "the column shows the engine's answer");
    // Adjust Channels Together: the ticked channel and the selected one, a typed amount, one step.
    r.press(&format!("mx-many-{keys}"));
    let ids = format!("{keys},{bass}");
    let (v0, _) = volume(&r, &bass);
    assert_eq!(measured(&mut r, &mut steps, "Level by -6 dB (mixer.adjust)", |r| typed(r, "mt-gang-db", &format!("gangdb:{ids}"), "-6")), 1);
    for c in [&keys, &bass] {
        assert!((volume(&r, c).0 - v0 * 0.5012).abs() < 0.001, "{c}: {:?}", volume(&r, c));
    }
    assert_eq!(measured(&mut r, &mut steps, "Pan by 25 (mixer.adjust)", |r| typed(r, "mt-gang-pan", &format!("gangpan:{ids}"), "25")), 1);
    assert!((volume(&r, &keys).1 - 0.25).abs() < 0.001 && (volume(&r, &bass).1 - 0.25).abs() < 0.001);
    assert_eq!(measured(&mut r, &mut steps, "Level by 90 dB: refused by Rune, nothing sent", |r| typed(r, "mt-gang-db", &format!("gangdb:{ids}"), "90")), 0);
    assert!(r.rt.state.status.contains("outside"), "{}", r.rt.state.status);
    r.run(Command::Desk(DeskCmd::Edit(None)));
    r.settle();
    // The crossfader.
    assert_eq!(measured(&mut r, &mut steps, "Crossfader side A (mixer.crossfader)", |r| r.press("mt-xf-side-A")), 1);
    assert_eq!(r.call("mixer.crossfader", json!({"channel": bass}))["side"], "A");
    assert_eq!(measured(&mut r, &mut steps, "Crossfader position -50 (mixer.crossfader)", |r| typed(r, "mt-xf-pos", "xfade", "-50")), 1);
    assert_eq!(r.call("mixer.crossfader", json!({}))["position"], -0.5);
    // Compare Channel EQ: another client changes the selected channel's EQ; the column reads it.
    r.call("mixer.channel_eq", json!({"channel": bass, "low": 6.0}));
    r.settle();
    let args = json!({"a": bass, "b": keys, "points": 8});
    let cmp = r.call("mixer.eq_compare", args.clone());
    assert_eq!(cmp["difference"]["low"], -6.0, "{cmp}");
    assert!(r.rt.find("mt-eq").is_some());
    assert_eq!(r.rt.state.engine.desk().and_then(|d| d.get("mixer.eq_compare", &args).cloned()).unwrap_or_default(), cmp);
    // Crash counts (no step) and Delete Return (not reversible in the engine: no step).
    assert_eq!(measured(&mut r, &mut steps, "Reset crash counts (oop.reset_crashes)", |r| r.press("mt-oop-reset")), 0);
    assert!(!r.rt.state.status.contains("refused"), "{}", r.rt.state.status);
    assert_eq!(measured(&mut r, &mut steps, "Delete Return (bus.remove)", |r| r.press(&format!("mt-bus-remove-{bus}"))), 0);
    r.settle();
    assert_eq!(r.call("bus.list", json!({}))["count"], 0);
    assert!(r.rt.find(&format!("mt-bus-remove-{bus}")).is_none());
    let diff = r.reconcile();
    assert!(diff.is_empty(), "{diff:?}");
    let families = r.call("oop.list_families", json!({}))["families"].as_array().map_or(0, |f| f.len());
    r.finish("mixer-tools.mmpz", &json!({"steps": steps, "bus": bus, "usage": usage, "eq_compare_difference": cmp["difference"], "families": families}));
}
