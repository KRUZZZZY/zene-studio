//! W16, the item lists on the real engine (gated on `ZENE_ENGINE_BIN`): each of the six lists shows
//! what the engine holds, and a cell typed in it is one engine undo step whose result is read afresh
//! on a second connection. Evidence: `$ZENE_ENGINE_EVIDENCE/real-w7/real_engine_item_lists_w16/`.

use rune::{Key, KeyEvent, Mods};
use serde_json::{Value, json};

use crate::command::Command;
use crate::ctl_lane::Ctl;
use crate::item_list::Surface;
use crate::model::*;
use crate::real_w7_tests::{Rig, audio_track, start, uid};
use crate::state::*;
use crate::tools_ui::TCmd;
use crate::w16::{Tab, W16Cmd};

const T: std::time::Duration = std::time::Duration::from_secs(60);

fn call(r: &Rig, cmd: &str, args: Value) -> Value {
    r.second.call(cmd, args.clone(), T).unwrap_or_else(|e| panic!("{cmd} {args}: {e}"))
}
fn depth(r: &Rig) -> i64 {
    call(r, "control.undo_depth", json!({}))["depth"].as_i64().unwrap_or(-1)
}
fn cells(r: &Rig) -> Vec<Vec<String>> {
    crate::w16::list_table(&r.rt.state).map(|t| t.rows.into_iter().map(|x| x.cells).collect()).unwrap_or_default()
}
/// Show the list of `x` with `n` rows read, and focus its grid.
fn show(r: &mut Rig, x: Surface, n: usize) {
    let s = &r.rt.state;
    if !(s.show_dock && s.dock_tab == DockTab::W16(Tab::Lists) && s.w16.list.surface == x) {
        r.run(Command::W16(W16Cmd::List(Some(x))));
    }
    r.until(&format!("the {} list with {n} rows", x.word()), |r| cells(r).len() == n);
    let grid = format!("tbl-{}", x.id());
    r.rt.update(move |_, tx| tx.focus(grid, true));
    r.frame();
}
fn key(r: &mut Rig, k: Key) {
    r.rt.key(KeyEvent { key: k, mods: Mods::default() });
    r.settle();
}
fn typed(r: &mut Rig, text: &str) {
    for ch in text.chars() {
        r.rt.key(KeyEvent { key: Key::Text(ch.to_string()), mods: Mods::default() });
        r.frame();
    }
    key(r, Key::Enter);
}
/// One list edit: the engine's undo depth moved by one and the UI's project equals the engine's.
fn step(r: &mut Rig, what: &str) {
    r.check(what, 1, None);
    assert!(r.rt.state.w16.list.status.is_empty(), "{what}: {}", r.rt.state.w16.list.status);
}

#[test]
fn real_engine_item_lists_w16() {
    let Some(mut r) = start("real_engine_item_lists_w16", false) else { return };
    let ping = call(&r, "control.ping", json!({}));
    // Fixtures, built on the second connection: Keys with a one-bar clip of two notes and a CC1 lane;
    // the default project's TripleOscillator with an automation lane; Vox with two takes on two lanes; two macros.
    let keys = call(&r, "track.add", json!({"type": "instrument", "name": "Keys"}))["id"].as_str().unwrap().to_string();
    let clip = call(&r, "clip.add", json!({"track": keys, "position": 0, "length": 192, "name": "riff"}))["id"].as_str().unwrap().to_string();
    call(&r, "note.add_many", json!({"clip": clip, "notes": [{"key": 60, "position": 0, "length": 24}, {"key": 64, "position": 48, "length": 24}]}));
    call(&r, "clip.controllers_set", json!({"clip": clip, "lane": "cc:1", "points": [{"tick": 0, "value": 10}, {"tick": 48, "value": 100}]}));
    let osc = call(&r, "track.list", json!({}))["tracks"].as_array().unwrap().iter().find(|t| t["name"] == "TripleOscillator").expect("the default project's TripleOscillator")["id"].as_str().unwrap().to_string();
    call(&r, "automation.lane_add", json!({"track": osc, "parameter": "inst/0"}));
    call(&r, "automation.add_point", json!({"track": osc, "parameter": "inst/0", "ticks": 192, "value": 50.0}));
    let (vox, takes) = audio_track(&mut r, "Vox", &[("tone", 0, 192, 0.4), ("pink", 0, 192, 0.3)]);
    for lane in 0..2 {
        call(&r, "comp.lane_add", json!({"track": vox}));
        call(&r, "comp.assign", json!({"clip": takes[lane], "lane": lane}));
    }
    call(&r, "comp.select", json!({"track": vox, "begin": 0, "end": 192, "lane": 0}));
    call(&r, "comp.select", json!({"track": vox, "begin": 96, "end": 192, "lane": 1}));
    let cid = uid(&clip);
    r.until("the fixtures reach the UI", |r| r.rt.state.project.clip(cid).is_some_and(|c| matches!(&c.kind, ClipKind::Midi { notes } if notes.len() == 2)));
    r.settle();
    r.d = depth(&r);

    // 1. Clips: the riff's start typed, its length stepped, a clip inserted after it and removed.
    r.run(Command::SelectClip(cid, false));
    let n = r.rt.state.project.clips.len();
    show(&mut r, Surface::Clips, n);
    key(&mut r, Key::End);
    key(&mut r, Key::Left);
    typed(&mut r, "2");
    step(&mut r, "clips: the start typed");
    let got = |r: &Rig| {
        let v = call(r, "clip.list", json!({"track": keys}));
        v["clips"].as_array().unwrap().iter().map(|c| (c["start"].as_i64().unwrap(), c["length"].as_i64().unwrap())).collect::<Vec<_>>()
    };
    assert_eq!(got(&r), [(192, 192)]);
    key(&mut r, Key::Right);
    key(&mut r, Key::Text("+".into()));
    step(&mut r, "clips: the length stepped a tick");
    assert_eq!(got(&r), [(192, 193)]);
    key(&mut r, Key::Insert);
    step(&mut r, "clips: Insert");
    assert_eq!(got(&r).len(), 2, "a clip after the riff");
    key(&mut r, Key::Delete);
    step(&mut r, "clips: Delete");
    assert_eq!(got(&r), [(192, 193)]);

    // 2. Notes: the first note's velocity and pitch.
    r.run(Command::OpenPianoRoll(cid));
    show(&mut r, Surface::Notes, 2);
    key(&mut r, Key::Right);
    typed(&mut r, "D4");
    step(&mut r, "notes: the pitch typed");
    key(&mut r, Key::End);
    key(&mut r, Key::Text("-".into()));
    step(&mut r, "notes: the velocity stepped");
    let notes = call(&r, "note.list", json!({"clip": clip}));
    assert!(notes["notes"].as_array().unwrap().iter().any(|n| n["key"] == 62 && n["position"] == 0), "{notes}");

    // 2b. The roll's lane on Pan: the list gains the column; a pan typed and stepped is one engine step each.
    r.run(Command::Tools(TCmd::Lane(crate::tools_ui::Lane::Pan)));
    r.until("the pan column, read from the engine", |r| cells(r).first().is_some_and(|c| c.len() == 5 && c[4] == "0"));
    key(&mut r, Key::End);
    typed(&mut r, "L40");
    step(&mut r, "notes: the pan typed");
    r.until("the typed pan read back", |r| cells(r)[0][4] == "-40");
    key(&mut r, Key::Text("+".into()));
    step(&mut r, "notes: the pan stepped");
    r.until("the stepped pan read back", |r| cells(r)[0][4] == "-39");
    let notes = call(&r, "note.list", json!({"clip": clip}));
    assert!(notes["notes"].as_array().unwrap().iter().any(|n| n["pan"] == -39), "{notes}");
    typed(&mut r, "150");
    assert!(r.rt.state.w16.list.status.contains("-100 to 100"), "{}", r.rt.state.w16.list.status);
    r.check("notes: a pan outside the range is refused here", 0, None);
    key(&mut r, Key::Escape);
    r.run(Command::Tools(TCmd::Lane(crate::tools_ui::Lane::Velocity)));
    r.frame();

    // 3. Controller points: the first point's value; the lane is rewritten in one command.
    r.run(Command::Tools(TCmd::CtlLane(Some(Ctl::Cc(1)))));
    show(&mut r, Surface::Controller, 2);
    key(&mut r, Key::Right);
    typed(&mut r, "64");
    step(&mut r, "controller: a value typed");
    // Insert at the default grid (a beat) would land on the point at beat 2: refused here, nothing sent.
    key(&mut r, Key::Insert);
    assert_eq!(r.rt.state.w16.list.status, "Not done: a controller point already exists at that position");
    r.check("controller: Insert onto a point is refused", 0, None);
    r.run(Command::SetSnap(Snap::Sixteenth));
    key(&mut r, Key::Insert);
    step(&mut r, "controller: Insert a sixteenth later");
    let cc = call(&r, "clip.controllers_get", json!({"clip": clip}))["lanes"][0]["points"].clone();
    assert_eq!(cc, json!([{"tick": 0, "value": 64}, {"tick": 12, "value": 73}, {"tick": 48, "value": 100}]), "the new point sits on the line between its neighbours");

    // 4. Automation points: the second point to bar 3 and to three quarters of the range.
    r.run(Command::SelectTrack(uid(&osc)));
    r.rt.update(|s, _| s.arr.param = Some("inst/0".into()));
    show(&mut r, Surface::Automation, 2);
    assert_eq!(cells(&r)[1], ["2.1.000", "25 %", "50"], "the engine's range is 0..200");
    key(&mut r, Key::Down);
    typed(&mut r, "3");
    step(&mut r, "automation: the position typed");
    key(&mut r, Key::Right);
    typed(&mut r, "75%");
    step(&mut r, "automation: the value typed");
    let lane = call(&r, "automation.get_state", json!({"automated_only": true}))["tracks"][0]["parameters"][0]["automation"]["points"].clone();
    assert_eq!((lane[1]["ticks"].as_i64(), lane[1]["value"].as_f64()), (Some(384), Some(150.0)), "{lane}");
    r.until("the list rereads the lane", |r| cells(r).get(1).is_some_and(|c| c[1] == "75 %"));

    // 5. Comp segments: the boundary to beat 2, then the first segment given to its neighbour.
    r.run(Command::SelectTrack(uid(&vox)));
    show(&mut r, Surface::Comp, 2);
    key(&mut r, Key::Right);
    typed(&mut r, "1.2");
    step(&mut r, "comp: the boundary typed");
    let segs = |r: &Rig| call(r, "comp.get_state", json!({"track": vox}))["composite"]["segments"].as_array().unwrap().iter().map(|g| (g["begin"].as_i64().unwrap(), g["end"].as_i64().unwrap(), g["lane"].as_i64().unwrap())).collect::<Vec<_>>();
    assert_eq!(segs(&r), [(0, 48, 0), (48, 192, 1)]);
    r.until("the list rereads the comp", |r| cells(r).first().is_some_and(|c| c[1] == "1.2.000"));
    key(&mut r, Key::Delete);
    step(&mut r, "comp: Delete");
    assert_eq!(segs(&r), [(0, 192, 1)]);

    // 6. The XY pad's axes: two macros on a channel of Keys' own, Y typed.
    let ch = call(&r, "mixer.add_channel", json!({}))["channel"].as_str().unwrap().to_string();
    call(&r, "track.set_mixer_channel", json!({"track": keys, "channel": ch}));
    r.run(Command::SelectTrack(uid(&keys)));
    r.until("Keys' own channel reaches the UI", |r| crate::desk_ui::selected_channel(&r.rt.state).is_some_and(|c| c.1 == ch));
    for n in ["Cutoff", "Drive"] {
        call(&r, "rack.macro_add", json!({"channel": ch, "name": n}));
    }
    r.settle();
    r.d = depth(&r);
    show(&mut r, Surface::Xy, 2);
    key(&mut r, Key::Down);
    key(&mut r, Key::End);
    typed(&mut r, "40 %");
    step(&mut r, "xy: Y typed");
    let m = call(&r, "rack.get_state", json!({"channel": ch}))["macros"][1].clone();
    assert!((m["value"].as_f64().unwrap() - 0.4).abs() < 1e-6, "{m}");
    r.until("the list rereads the rack", |r| cells(r).get(1).is_some_and(|c| c[2] == "40 %"));

    // The engine's own list is its Qt window's: in serve mode it names no canvas.
    let own = r.second.call("window.item_list", json!({"surface": "clips"}), T).unwrap_err().to_string();
    assert!(own.contains("no interface"), "{own}");
    r.write(json!({"engine_version": ping["version"], "window_item_list_in_serve_mode": own}));
}
