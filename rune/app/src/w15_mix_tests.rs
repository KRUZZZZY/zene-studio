//! W15 (wave 4) against the fake engine: the Console view's "Mixer tools" column (`w15_more.rs`).
//! The same steps run against a real engine in `real_w15_tests.rs`.

use rune::{Key, Mods};
use serde_json::json;

use crate::arrange_tests::on_engine::Rig;
use crate::command::Command;
use crate::desk::DeskCmd;
use crate::w15_tests::{ch, clean, get, keyon, press, sent, song};

fn console() -> Rig {
    let mut r = Rig::new(song());
    r.settle();
    r.run(Command::SelectTrack(r.track("Bass").id));
    r.run(Command::Desk(DeskCmd::Show(false)));
    r.run(Command::Desk(DeskCmd::Choose { slot: "routing-view".into(), value: "console".into() }));
    r.settle();
    r
}

/// Open the field `key` with its button, type `text`, submit.
fn typed(r: &mut Rig, open: &str, key: &str, text: &str) {
    press(r, open);
    let t = text.to_string();
    r.rt.update(move |s, _| s.desk.edit = rune::TextEdit::new(&t));
    keyon(r, &format!("edit-{key}"), Key::Enter, Mods::default());
}

#[test]
fn mixer_tools_buses_ganged_faders_crossfader_eq_compare_usage_and_crash_counts() {
    let mut r = console();
    let bass = ch(&r);
    let keys = r.rt.state.engine.mixer_view().unwrap().strip(r.track("Keys").id).unwrap().channel.clone().unwrap();
    let chan = |r: &Rig, id: &str| r.fe.project().channels.iter().find(|c| c.id == id).cloned();
    let d0 = r.fe.undo_depth();
    // A bus: made by the engine (which names it), the selected channel routed into it.
    assert!(r.rt.find("mt-bus-new").is_some() && get(&r, "bus.list", json!({}))["count"] == 0);
    press(&mut r, "mt-bus-new");
    let bus = get(&r, "bus.list", json!({}))["buses"][0]["id"].as_str().expect("the new bus is listed").to_string();
    assert!(chan(&r, &bus).unwrap().name.starts_with("Bus "));
    press(&mut r, &format!("mt-bus-route-{bus}"));
    let send = r.fe.project().desk.sends.iter().find(|x| x.from == bass && x.to == bus).cloned().expect("routed");
    assert!(send.pre_fader && send.amount == 1.0, "into a bus: pre-fader, at unity");
    assert_eq!(get(&r, "routing.usage", json!({"channel": bass}))["sends_to"], json!(["ch-0", bus]));
    assert!(r.rt.find("mt-usage").is_some());
    assert_eq!(r.fe.undo_depth(), d0 + 2);
    // Adjust Channels Together: the ticked channel and the selected one, by a typed amount, one step.
    press(&mut r, &format!("mx-many-{keys}"));
    let ids = format!("{keys},{bass}");
    typed(&mut r, "mt-gang-db", &format!("gangdb:{ids}"), "-6");
    for c in [&keys, &bass] {
        assert!((chan(&r, c).unwrap().volume - 0.5012).abs() < 0.001, "{c}");
    }
    assert_eq!(r.fe.undo_depth(), d0 + 3, "ganged: one step");
    typed(&mut r, "mt-gang-pan", &format!("gangpan:{ids}"), "25");
    assert_eq!((chan(&r, &keys).unwrap().pan, chan(&r, &bass).unwrap().pan), (0.25, 0.25));
    let n = sent(&r, "mixer.adjust");
    typed(&mut r, "mt-gang-db", &format!("gangdb:{ids}"), "90");
    assert!(r.rt.state.status.contains("outside") && sent(&r, "mixer.adjust") == n, "refused, not clamped: {}", r.rt.state.status);
    r.run(Command::Desk(DeskCmd::Edit(None)));
    r.settle();
    // The crossfader: the selected channel's side from the engine's list, the position typed.
    press(&mut r, "mt-xf-side-A");
    assert_eq!(get(&r, "mixer.crossfader", json!({"channel": bass}))["side"], "A");
    typed(&mut r, "mt-xf-pos", "xfade", "-50");
    assert_eq!(get(&r, "mixer.crossfader", json!({}))["position"], -0.5);
    assert_eq!(r.fe.project().desk.w15.sides, vec![(bass.clone(), "A".to_string())]);
    let n = sent(&r, "mixer.crossfader");
    typed(&mut r, "mt-xf-pos", "xfade", "150");
    assert!(r.rt.state.status.contains("outside") && r.fe.project().desk.w15.position == -0.5, "{}", r.rt.state.status);
    r.run(Command::Desk(DeskCmd::Edit(None)));
    r.settle();
    assert_eq!(sent(&r, "mixer.crossfader"), n, "a read is not a send the journal sees");
    // Compare Channel EQ: the selected channel against the ticked one.
    r.fe.apply("mixer.channel_eq", json!({"channel": bass, "low": 6.0})).unwrap();
    r.settle();
    assert!(r.rt.find("mt-eq").is_some());
    assert_eq!(get(&r, "mixer.eq_compare", json!({"a": bass, "b": keys, "points": 8}))["difference"]["low"], -6.0);
    clean(&r, "mixer tools");
    // Crash counts: no undo step. Delete Return: the engine cannot undo it.
    let d1 = r.fe.undo_depth();
    press(&mut r, "mt-oop-reset");
    assert_eq!((r.fe.count("oop.reset_crashes"), r.fe.undo_depth()), (1, d1));
    press(&mut r, &format!("mt-bus-remove-{bus}"));
    assert!(chan(&r, &bus).is_none() && r.fe.undo_depth() == d1);
    assert!(r.rt.find(&format!("mt-bus-remove-{bus}")).is_none(), "the list is read again");
    assert!(r.reconcile().is_empty());
}
