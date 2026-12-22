//! Pure store tests (no socket, so they run on every platform): event classification, edit
//! overlays, event ordering on the base, and defensive parsing.

use serde_json::json;

use super::change::{Change, NoteData, local_id};
use super::events::{Effect, SetField, classify};
use super::*;

fn project() -> EProject {
    let mut p = EProject::default();
    p.tracks = parse_tracks(&json!({"tracks": [
        {"id": "trk-2", "name": "Lead", "type": "instrument", "channel": "ch-1", "index": 0},
        {"id": "trk-4", "name": "Pattern 0", "type": "pattern", "channel": "", "index": 1}
    ]}))
    .unwrap();
    p.channels = parse_channels(&json!({"channels": [{"id": "ch-1", "name": "Master", "is_master": true, "volume": 1, "pan": 0, "sends": []}]})).unwrap();
    p.set_clips_of("trk-2", parse_clips("trk-2", &json!({"clips": [{"clip": "clip-14", "kind": "midi", "start": 0, "length": 192, "name": "c1"}]})).unwrap());
    p.notes.insert("clip-14".into(), parse_notes(&json!({"notes": [{"note": "note-16", "key": 60, "position": 0, "length": 12, "velocity": 100}]})).unwrap());
    p
}

fn ev(seq: i64, cmd: &str, args: serde_json::Value) -> serde_json::Value {
    json!({"event": "project_changed", "command": cmd, "args": args, "kind": "edit", "seq": seq, "session": "s1", "source": "command"})
}

#[test]
fn events_are_classified_by_what_their_arguments_can_say() {
    let p = project();
    assert_eq!(classify(&ev(1, "mixer.set_volume", json!({"channel": "ch-1", "volume": 5.0})), &p), Effect::Set(SetField::ChannelVolume("ch-1".into(), 2.0)), "clamped to the engine's range");
    assert_eq!(classify(&ev(1, "track.rename", json!({"track": "trk-2", "name": "X"})), &p), Effect::Set(SetField::TrackName("trk-2".into(), "X".into())));
    assert_eq!(classify(&ev(1, "track.rename", json!({"track": "trk-2"})), &p), Effect::Dirty(vec![Scope::Tracks]), "incomplete arguments: reread instead");
    assert_eq!(classify(&ev(1, "clip.move", json!({"clip": "clip-14", "position": 96})), &p), Effect::Dirty(vec![Scope::Clips("trk-2".into())]));
    assert_eq!(classify(&ev(1, "clip.split", json!({"clip": "clip-14"})), &p), Effect::Dirty(vec![Scope::Clips("trk-2".into()), Scope::Notes("clip-14".into())]));
    assert_eq!(classify(&ev(1, "clip.add", json!({"track": "trk-4"})), &p), Effect::Dirty(vec![Scope::Clips("trk-4".into())]));
    assert_eq!(classify(&ev(1, "note.edit", json!({"clip": "clip-14"})), &p), Effect::Dirty(vec![Scope::Notes("clip-14".into())]));
    assert_eq!(classify(&ev(1, "plugin.param_set", json!({})), &p), Effect::Ignore);
    assert!(matches!(classify(&ev(1, "control.undo", json!({})), &p), Effect::Full(_)));
    assert!(matches!(classify(&ev(1, "frobnicate.now", json!({})), &p), Effect::Full(_)), "unknown: reread everything");
    let mut undo = ev(1, "control.undo", json!({}));
    undo["kind"] = json!("undo");
    assert!(matches!(classify(&undo, &p), Effect::Full(_)));
    let mut journal = ev(1, "", json!({}));
    journal["source"] = json!("journal");
    assert!(matches!(classify(&journal, &p), Effect::Full(_)));
}

#[test]
fn edits_show_under_local_ids_until_the_reply_names_them() {
    let mut p = project();
    let add = Change::ClipAdd { local: 5, track: "trk-2".into(), start: 384, length: 96, name: "n".into(), notes: vec![(6, NoteData { position: 0, length: 12, key: 64, velocity: 80 })], muted: false };
    add.apply(&mut p, None);
    assert!(p.clip(&local_id(5)).is_some() && p.notes_of(&local_id(5)).len() == 1);
    let reply = json!({"id": "clip-99", "clip": "clip-99"});
    assert_eq!(add.created(&reply), vec![(5, "clip-99".to_string())]);
    let mut add2 = add.clone();
    let follow = add2.follow_ups(&reply);
    assert!(matches!(&follow[..], [Change::NoteAdd { clip, notes }] if clip == "clip-99" && notes.len() == 1));
    let note_reply = json!({"notes": ["note-200"]});
    assert_eq!(follow[0].created(&note_reply), vec![(6, "note-200".to_string())]);
    let mut q = project();
    add2.apply(&mut q, Some(&reply));
    follow[0].apply(&mut q, Some(&note_reply));
    assert_eq!(q.notes_of("clip-99")[0].id, "note-200");
    // A reply normalises the value it confirms.
    let mut r = project();
    Change::Tempo { bpm: 2000 }.apply(&mut r, Some(&json!({"tempo": 999})));
    assert_eq!(r.transport.tempo, 999.0);
}

#[test]
fn the_base_takes_events_in_order_once_and_resyncs_on_any_gap() {
    let mut s = ProjectStore::default();
    s.base = project();
    s.phase = Phase::Ready;
    s.observe_session(Some(&Subscription { number: 1, seq: Some(10), session: "s1".into() }), 0);
    s.on_events(&[ev(11, "track.rename", json!({"track": "trk-2", "name": "A"}))]);
    assert_eq!(s.view().track("trk-2").unwrap().name, "A");
    s.on_events(&[ev(11, "track.rename", json!({"track": "trk-2", "name": "dup"})), ev(9, "track.rename", json!({"track": "trk-2", "name": "old"}))]);
    assert_eq!(s.view().track("trk-2").unwrap().name, "A");
    assert_eq!(s.stats.events_duplicate, 2);
    assert_eq!(s.stats.full_resyncs, 0);
    s.on_events(&[ev(13, "track.rename", json!({"track": "trk-2", "name": "B"}))]);
    assert_eq!((s.stats.gaps, s.stats.full_resyncs), (1, 1), "seq 12 is missing");
    assert!(!s.settled());
    let mut other = ev(14, "track.rename", json!({}));
    other["session"] = json!("s2");
    s.on_events(&[other]);
    assert_eq!(s.stats.full_resyncs, 2, "another engine session");
    s.on_events(&[json!({"event": "events_overflow", "first_missed_seq": 15})]);
    assert_eq!(s.stats.full_resyncs, 3);
    s.on_events(&[json!({"event": "project_changed", "command": "track.rename"})]);
    assert_eq!(s.stats.malformed_events, 1);
    s.observe_session(None, 5);
    assert_eq!(s.stats.full_resyncs, 5, "events dropped before the store took them");
}

#[test]
fn replies_of_the_wrong_shape_are_errors_not_panics() {
    assert!(parse_tracks(&json!({"tracks": "nope"})).is_err());
    assert!(parse_tracks(&json!({"tracks": [{"name": "no id"}]})).is_err());
    assert!(parse_channels(&json!([])).is_err());
    assert!(parse_clips("t", &json!({})).is_err());
    assert!(parse_notes(&json!({"notes": [{"key": 1}]})).is_err());
    assert!(parse_transport(&json!("x")).is_err());
    let t = parse_tracks(&json!({"tracks": [{"id": "trk-1"}]})).unwrap();
    assert_eq!((t[0].name.as_str(), t[0].channel.clone(), t[0].muted), ("", None, false), "missing fields read as defaults");
    assert_eq!(id_number("clip-42"), Some(42));
    assert_eq!(id_number("~7"), None);
}

#[test]
fn loop_events_and_edits_state_the_whole_loop_or_reread_it() {
    let p = project();
    let full = classify(&ev(1, "transport.loop_set", json!({"enabled": true, "start_ticks": 96, "end_ticks": 384})), &p);
    assert_eq!(full, Effect::Set(SetField::Loop(ELoop { enabled: true, start: 96, end: 384, known: true })));
    assert_eq!(classify(&ev(1, "transport.loop_set", json!({"start_ticks": 96})), &p), Effect::Dirty(vec![Scope::Loop]));
    assert_eq!(classify(&ev(1, "transport.seek", json!({"ticks": 9})), &p), Effect::Dirty(vec![Scope::Transport]));
    let c = Change::Loop { enabled: true, start: 0, end: 192 };
    assert_eq!(c.command(), ("transport.loop_set", json!({"enabled": true, "start_ticks": 0, "end_ticks": 192})));
    let mut r = p.clone();
    c.apply(&mut r, None);
    assert_eq!(r.loop_region, ELoop { enabled: true, start: 0, end: 192, known: true });
    // The reply is the engine's loop as it now is.
    c.apply(&mut r, Some(&json!({"enabled": true, "start_ticks": 48, "end_ticks": 192})));
    assert_eq!(r.loop_region.start, 48);
    assert!(parse_loop(&json!({"enabled": true})).is_err(), "a loop without its range is malformed, not a made-up loop");
}
