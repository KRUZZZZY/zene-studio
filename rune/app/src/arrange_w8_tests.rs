//! W8 in the arrangement, headless against the fake engine: bars from the engine's time signature
//! and tempo map, the drawn tempo lane (click, drag, keys, ramps, one UI step for a move of two engine
//! steps) and the map's MIDI file round trip, then the clip, track and navigation additions. The
//! real-engine version is `real_arrange_w8_tests.rs`.

use rune::{Key, Mods};

use crate::arrange_cmd::ArrCmd;
use crate::arrange_model::ArrOp;
use crate::arrange_tests::on_engine::{Rig, arrangement};
use crate::command::Command;
use crate::metre::Metre;
use crate::model::*;

pub fn ready() -> Rig {
    let mut r = Rig::new(arrangement());
    r.settle();
    r
}

pub fn press(r: &mut Rig, key: &str) {
    let k = key.to_string();
    r.rt.update(move |_, tx| tx.focus(k, true));
    r.frames(1);
    r.key(Key::Text(" ".into()), Mods::default());
    r.settle();
}

pub fn focus(r: &mut Rig, key: &str) {
    let k = key.to_string();
    r.rt.update(move |_, tx| tx.focus(k, true));
    r.frames(1);
}

fn tempo(r: &Rig) -> Vec<(i64, Option<i64>, bool)> {
    r.rt.state.engine.arrange().unwrap().tempo.events.iter().map(|e| (e.tick, e.bpm, e.ramp)).collect()
}

#[test]
fn bars_follow_the_engines_time_signature_and_tempo_map() {
    let mut r = ready();
    r.run(Command::Arr(ArrCmd::Op(ArrOp::TimeSig { num: 3, den: 4 })));
    r.settle();
    let m = Metre::of(r.rt.state.engine.arrange());
    assert_eq!(m.bars(0, 2 * 1440), [(0, 1), (1440, 2), (2880, 3)], "three-beat bars");
    // A 6/8 change at bar 3 in the map: the bars after it are six eighths long.
    r.run(Command::Arr(ArrCmd::Op(ArrOp::TempoAdd { tick: 2880, bpm: None, sig: Some((6, 8)) })));
    r.settle();
    let m = Metre::of(r.rt.state.engine.arrange());
    assert_eq!(m.at(3000).bar_len(), 1440);
    assert_eq!(m.bar_beat(2880 + 240), "3.2");
}

#[test]
fn the_tempo_lane_is_drawn_and_edited_and_the_map_goes_to_a_midi_file() {
    let mut r = ready();
    r.run(Command::Arr(ArrCmd::ShowPanel));
    r.rt.update(|s, _| { s.show_inspector = false; s.show_browser = false; });
    r.settle();
    r.rt.update(|_, tx| tx.scroll_into_view("tempo-lane"));
    r.frames(3);
    let g = r.rt.presented("tempo-lane").unwrap().0;
    // A click at the lane's top half-way: a tempo event there, whole bpm.
    r.drag((g[0] + g[2] / 2.0, g[1] + 10.0), (0.0, 0.0), false);
    r.settle();
    let ev = tempo(&r);
    assert_eq!(ev.len(), 1, "{}", r.rt.state.status);
    let (t0, b0, _) = ev[0];
    assert!(b0.unwrap() > 120, "above the project's tempo: {ev:?}");
    // Up raises it 1 bpm; R makes it ramp; a horizontal drag moves it (remove + add: ONE UI step).
    focus(&mut r, "tempo-pt-0");
    r.key(Key::Up, Mods::default());
    r.settle();
    assert_eq!(tempo(&r)[0].1, Some(b0.unwrap() + 1));
    focus(&mut r, "tempo-pt-0");
    r.key(Key::Text("r".into()), Mods::default());
    r.settle();
    assert!(tempo(&r)[0].2, "ramps");
    let steps = r.rt.state.undo.len();
    let from = r.at("tempo-pt-0");
    let ppt = g[2] as f64 / (r.rt.state.lanes_width() as f64 / r.rt.state.px_per_tick());
    r.drag(from, ((BAR as f64 * ppt) as f32, 0.0), false);
    r.settle();
    let moved = tempo(&r);
    assert_eq!(moved.len(), 1);
    assert!(moved[0].0 > t0 && moved[0].2, "moved later, ramp kept: {moved:?}");
    assert_eq!(r.rt.state.undo.len(), steps + 1, "one UI step");
    r.ctrl('z', false);
    r.settle();
    assert_eq!(tempo(&r)[0].0, t0, "one Undo puts it back where it was");
    // Export the map, clear it, import it again.
    r.rt.update(|s, _| s.arr.smf_edit.text = "/tmp/w8-map.mid".into());
    press(&mut r, "arr-smf-export");
    assert!(r.rt.state.status.contains("written") || r.fe.count("interchange.smf_export") == 1, "{}", r.rt.state.status);
    r.run(Command::Arr(ArrCmd::Op(ArrOp::TempoClear)));
    r.settle();
    assert!(tempo(&r).is_empty());
    press(&mut r, "arr-smf-import");
    assert_eq!(tempo(&r).len(), 1, "{}", r.rt.state.status);
    let v = crate::a11y_tests::violations(&r.rt, "tempo lane");
    assert!(v.is_empty(), "{v:?}");
}

fn extra(r: &Rig, k: &str) -> serde_json::Value {
    r.rt.state.engine.arrange().and_then(|v| v.extra.get(k).cloned()).unwrap_or_default()
}

#[test]
fn the_more_column_edits_tracks_sets_vca_groups_and_arranger_modes() {
    let mut p = arrangement();
    p.edit("vca.create", &serde_json::json!({"name": "G"})).unwrap();
    let mut r = Rig::new(p);
    r.settle();
    let keys = r.track("Keys").id;
    r.run(Command::SelectTrack(keys));
    r.run(Command::Arr(ArrCmd::ShowPanel));
    r.settle();
    // MIDI input transform and an articulation of the instrument track.
    press(&mut r, "arr-it-tr-up");
    assert_eq!(extra(&r, "input_transform")["transform"]["transpose"], 1, "{}", r.rt.state.status);
    r.rt.update(|s, _| s.arr.extra.artic_edit.text = "Legato C1".into());
    press(&mut r, "arr-artic-add");
    assert_eq!(extra(&r, "articulations")["articulations"][0]["name"], "Legato");
    // A spacer, a preset saved and loaded.
    r.rt.update(|s, _| s.arr.extra.spacer_edit.text = "Verse".into());
    press(&mut r, "arr-spacer-add");
    assert_eq!(extra(&r, "spacers")["spacers"][0]["label"], "Verse");
    r.rt.update(|s, _| s.arr.extra.preset_edit.text = zene_link::fake::tmp().join("keys.xpf").display().to_string());
    press(&mut r, "arr-preset-save");
    let steps = r.rt.state.undo.len();
    press(&mut r, "arr-preset-load");
    assert_eq!(r.rt.state.undo.len(), steps + 1, "{}", r.rt.state.status);
    // A visibility set of the tracks shown, applied after hiding one.
    r.rt.update(|s, _| s.arr.extra.set_edit.text = "All".into());
    press(&mut r, "arr-set-save");
    assert_eq!(extra(&r, "vis_sets")["sets"][0]["name"], "All", "{}", r.rt.state.status);
    r.run(Command::SelectTrack(r.track("B").id));
    r.run(Command::Arr(ArrCmd::HideTrack));
    r.settle();
    assert!(!r.rt.state.project.lanes().any(|t| t.name == "B"));
    press(&mut r, "arr-set-apply-All");
    assert!(r.rt.state.project.lanes().any(|t| t.name == "B"), "the set shows it again");
    // The role: Keys to a neutral row and back.
    r.run(Command::SelectTrack(keys));
    press(&mut r, "arr-role");
    assert_ne!(r.track("Keys").kind, TrackKind::Instrument);
    press(&mut r, "arr-role");
    assert_eq!(r.track("Keys").kind, TrackKind::Instrument);
    // Automatic fades and a zoom preset.
    press(&mut r, "arr-autofade-5");
    assert_eq!(r.rt.state.engine.arrange().unwrap().modes["auto_fade_ms"], 5);
    press(&mut r, "arr-zoom-1");
    assert_eq!(r.rt.state.ppb, 8.0, "32 points a 4/4 bar");
    // A VCA group edit: move the selected clip and its group's clips to the play head.
    let a = r.clip_at("A", 0);
    r.run(Command::SelectClip(a.id, false));
    r.run(Command::Seek(4 * BAR));
    r.settle();
    press(&mut r, "arr-vca-move");
    assert_eq!(r.fe.count("vca.edit_move"), 1, "{}", r.rt.state.status);
    let q = r.fe.requests().into_iter().rfind(|q| q["cmd"] == "vca.edit_move").unwrap();
    assert_eq!((q["args"]["position"].as_i64(), q["args"]["group"].as_str()), (Some(4 * 192), Some("vca-0")));
    // A free time scale.
    r.run(Command::SelectClip(r.clip_at("Keys", 0).id, false));
    r.rt.update(|s, _| s.arr.extra.scale_edit.text = "1.5".into());
    r.run(Command::Arr(ArrCmd::Extra(crate::arrange_extra::XCmd::TimeScale)));
    r.settle();
    assert_eq!(r.rt.state.project.clip(r.clip_at("Keys", 0).id).map(|c| c.len), Some(BAR * 3 / 2));
    assert!(r.reconcile().is_empty(), "{:?}", r.reconcile());
    let v = crate::a11y_tests::violations(&r.rt, "arrangement more column");
    assert!(v.is_empty(), "{v:?}");
}

#[test]
fn the_crossfade_editor_draws_the_curves_and_applies_one_crossfade() {
    let mut p = arrangement();
    p.edit("arrangement.modes", &serde_json::json!({"overlap": "free"})).unwrap();
    let t = p.edit("track.add", &serde_json::json!({"type": "sample", "name": "X"})).unwrap().unwrap()["id"].as_str().unwrap().to_string();
    for pos in [0, 144] {
        p.edit("clip.import_file", &serde_json::json!({"path": "/fake/factory-samples/Kick Loop.wav", "track": t, "position": pos})).unwrap();
    }
    let mut r = Rig::new(p);
    r.settle();
    let cs: Vec<Clip> = r.rt.state.project.clips.iter().filter(|c| c.track == r.track("X").id).cloned().collect();
    assert_eq!(cs.len(), 2, "{cs:?}");
    assert!(cs[0].end() > cs[1].start, "overlapping: {:?}", cs.iter().map(|c| (c.start, c.len)).collect::<Vec<_>>());
    r.run(Command::SelectClip(cs[0].id, false));
    r.run(Command::SelectClip(cs[1].id, true));
    r.run(Command::Arr(ArrCmd::ShowPanel));
    r.settle();
    r.run(Command::Arr(ArrCmd::CrossfadeEditor));
    r.settle();
    assert!(r.rt.find("xf-curves").is_some(), "{}", r.rt.state.status);
    press(&mut r, "xf-out-shorter");
    press(&mut r, "xf-in-shape-s_curve");
    press(&mut r, "xf-mode-container");
    press(&mut r, "xf-apply");
    let q = r.fe.requests().into_iter().rfind(|q| q["cmd"] == "clip.crossfade").unwrap();
    assert_eq!((q["args"]["in_shape"].as_str(), q["args"]["mode"].as_str()), (Some("s_curve"), Some("container")));
    assert!(q["args"]["out_length"].as_i64().unwrap() < q["args"]["in_length"].as_i64().unwrap());
    assert!(r.rt.state.arr.xfade.is_none(), "closed once applied");
    let v = crate::a11y_tests::violations(&r.rt, "crossfade editor");
    assert!(v.is_empty(), "{v:?}");
}

#[test]
fn audition_zoom_and_smart_tools_the_navigator_transients_fit_and_range_bounce() {
    let mut r = ready();
    let lanes = r.rt.presented("lanes").unwrap().0;
    let a_row = r.rt.presented(&format!("track-{}", r.track("A").id)).unwrap().0;
    let y = a_row[1] + a_row[3] / 2.0;
    // Zoom: a click doubles the zoom at the pointer.
    let z0 = r.rt.state.ppb;
    r.key(Key::Text("6".into()), Mods::default());
    let x_empty = lanes[0] + r.rt.state.tick_to_x(6.0 * BAR as f64);
    r.drag((x_empty, y), (0.0, 0.0), false);
    assert_eq!(r.rt.state.ppb, (z0 * 2.0).min(160.0));
    r.run(Command::Arr(ArrCmd::ZoomToggle));
    r.rt.update(|s, _| s.zoom_fit());
    r.frames(2);
    // Audition: a press on A's lane starts the engine's audition, the release stops it.
    r.key(Key::Text("5".into()), Mods::default());
    let x = lanes[0] + r.rt.state.tick_to_x(4.0 * BAR as f64);
    r.drag((x, y), (0.0, 0.0), false);
    r.settle();
    assert_eq!((r.fe.count("transport.audition_start"), r.fe.count("transport.audition_stop")), (1, 1), "{}", r.rt.state.status);
    // Smart: a drag on empty lanes draws a range.
    r.key(Key::Text("7".into()), Mods::default());
    r.drag((lanes[0] + r.rt.state.tick_to_x(4.0 * BAR as f64), y), (r.rt.state.tick_to_x(5.0 * BAR as f64) - r.rt.state.tick_to_x(4.0 * BAR as f64), 0.0), false);
    let range = r.rt.state.arr.range.clone().expect("a range");
    assert_eq!((range.start, range.end), (4 * BAR, 5 * BAR));
    r.key(Key::Text("1".into()), Mods::default());
    // Bounce the range of A: a new track with the bounce, A muted (one undo step).
    r.rt.update(|s, _| s.arr.range = Some(crate::arrange_model::Range { start: 0, end: BAR, tracks: vec![] }));
    let a = r.track("A").id;
    r.rt.update(move |s, _| if let Some(rg) = s.arr.range.as_mut() { rg.tracks = vec![a]; });
    r.run(Command::Arr(ArrCmd::RangeOut(false)));
    r.settle();
    assert!(r.rt.state.project.tracks.iter().any(|t| t.name == "Bounce"), "{}", r.rt.state.status);
    assert!(r.track("A").mute);
    // Render Range opens the render question on the range's exact span (W11: no rounding to bars).
    r.run(Command::Arr(ArrCmd::RangeOut(true)));
    let d = r.rt.state.export.dialog.as_ref().expect("the render question");
    assert_eq!((d.range, d.span), (crate::export::RangeChoice::Span, Some((0, crate::export::engine_ticks(BAR)))));
    r.run(Command::Export(crate::export::ExportCmd::CloseDialog));
    // Transients: the engine's marks are read for the audio clips on screen once the mode is on.
    r.run(Command::Arr(ArrCmd::ToggleMode("show_transients")));
    r.settle();
    assert!(r.fe.count("clip.transients") >= 3, "{}", r.fe.count("clip.transients"));
    assert!(r.rt.state.engine.arrange().unwrap().transients.values().any(|v| !v.is_empty()));
    // The navigator: shown, a click on it scrolls there.
    r.rt.update(|s, _| s.ppb = 80.0);
    r.run(Command::Arr(ArrCmd::Navigator));
    r.frames(2);
    let n = r.rt.presented("navigator").unwrap().0;
    let before = r.rt.state.scroll;
    r.drag((n[0] + n[2] * 0.6, n[1] + n[3] / 2.0), (0.0, 0.0), false);
    assert!(r.rt.state.scroll > before, "{} -> {}", before, r.rt.state.scroll);
    // Fit Tracks: an exact height that shows every lane.
    r.run(Command::Arr(ArrCmd::FitTracks));
    assert!(matches!(r.rt.state.density, crate::state::Density::Fit(_)));
    let v = crate::a11y_tests::violations(&r.rt, "arranger tools and navigator");
    assert!(v.is_empty(), "{v:?}");
}
