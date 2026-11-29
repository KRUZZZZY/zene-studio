//! W11's real-engine tests (gated on `ZENE_ENGINE_BIN`; W8's rig: a sandboxed engine on the Dummy
//! device, NO SOUND, quit on drop). Every step goes through the Tools panel's own actions and is then
//! compared with the engine read afresh on a second connection, with the undo depth measured.
//! Crash reports are listed here but never sent: `crash.upload_report` runs against the fake engine
//! only (`ptools_tests.rs`); nothing leaves the machine. Renders and mastering candidates are written
//! only into the evidence folder (`$ZENE_ENGINE_EVIDENCE/real-ptools/...`).

use std::time::{Duration, Instant};

use serde_json::{Value, json};

use crate::command::Command;
use crate::proj::{ProjCmd, ProjView};
use crate::ptools::{PtCmd, PtView};
use crate::real_w8_rig::Rig;
use crate::surface::RunState;

fn pt(r: &mut Rig, c: PtCmd) {
    r.run(Command::Pt(c));
}
fn set(r: &mut Rig, k: &str, v: &str) {
    r.run(Command::Proj(ProjCmd::Set(k.into(), v.into())));
}
/// The newest run of the Tools panel, once answered (bounded).
fn last(r: &mut Rig) -> (String, RunState) {
    let t0 = Instant::now();
    loop {
        let (seq, what, _) = r.rt.state.ptools.runs.last().cloned().expect("a run");
        let st = r.rt.state.engine.surface().unwrap().run(seq).unwrap().state.clone();
        if matches!(st, RunState::Done(_) | RunState::Failed { .. }) {
            return (what, st);
        }
        assert!(t0.elapsed() < Duration::from_secs(60), "{what} was never answered");
        r.settle();
    }
}
fn done(r: &mut Rig) -> Value {
    match last(r) {
        (_, RunState::Done(v)) => v,
        (w, s) => panic!("{w}: {s:?}; status {}", r.rt.state.status),
    }
}
fn text(r: &Rig, key: &str) -> String {
    r.rt.elements().iter().find(|e| e.key.as_deref() == Some(key) && !e.exiting).and_then(|e| e.label.clone().or(e.text.clone())).unwrap_or_default()
}
/// Wait (bounded) until `f` holds, frames running.
fn until(r: &mut Rig, what: &str, f: impl Fn(&Rig) -> bool) {
    let t0 = Instant::now();
    while !f(r) {
        assert!(t0.elapsed() < Duration::from_secs(60), "never: {what}");
        r.frame();
    }
}
/// The Tools panel's read of `cmd` equals the same read made afresh on the second connection.
fn same(r: &mut Rig, cmd: &str, args: Value, drop: &[&str]) -> Value {
    r.settle();
    let ui = r.rt.state.engine.proj().and_then(|p| p.get(cmd, &args)).cloned().unwrap_or_else(|| panic!("the panel has no read of {cmd} {args}"));
    let fresh = r.call(cmd, args.clone());
    let strip = |mut v: Value| {
        if let Some(o) = v.as_object_mut() {
            for k in drop {
                o.remove(*k);
            }
        }
        v
    };
    assert_eq!(strip(ui), strip(fresh.clone()), "{cmd}: the panel shows what the engine says");
    fresh
}

#[test]
fn real_engine_project_tools_options_loudness_masking_hardware_w11() {
    let Some(mut r) = Rig::start("real-ptools") else { return };
    let ev = r.ev.clone();
    let mut m = json!({});
    // Fixture: two sample tracks with a generated tone and pink noise, each on a channel of its own.
    let mut chans = Vec::new();
    for (name, kind) in [("Tone", "tone"), ("Noise", "pink")] {
        let t = r.call("track.add", json!({"type": "sample", "name": name}))["track"].as_str().unwrap().to_string();
        r.call("sample.generate", json!({"track": t, "position": 0, "length": 768, "kind": kind, "frequency": 440, "amplitude": 0.5}));
        let ch = r.call("mixer.add_channel", json!({}))["channel"].as_str().unwrap().to_string();
        r.call("mixer.rename_channel", json!({"channel": ch, "name": name}));
        r.call("track.set_mixer_channel", json!({"track": t, "channel": ch}));
        chans.push(ch);
    }
    r.settle();
    r.run(Command::Surface(crate::surface_ui::SurfaceCmd::Group(None)));
    until(&mut r, "the catalogue", |r| r.rt.state.engine.surface().is_some_and(|v| v.catalog().is_some()));

    // Lists: the clip list and the plug-in manager, each equal to the engine's own read.
    pt(&mut r, PtCmd::List("clips"));
    let clips = same(&mut r, "clip.list", json!({}), &[]);
    assert!(text(&r, "pt-count").starts_with(&format!("{} row", clips["count"])), "{}", text(&r, "pt-count"));
    pt(&mut r, PtCmd::List("manager"));
    same(&mut r, "plugin.list", json!({}), &[]);
    let d0 = r.depth();
    pt(&mut r, PtCmd::Row(0));
    pt(&mut r, PtCmd::Act(0));
    done(&mut r);
    let org = r.call("plugin.organisation", json!({}));
    assert!(org["entries"].as_array().is_some_and(|e| e.iter().any(|x| x["favourite"] == true)), "{org}");
    assert_eq!(r.depth(), d0 + 1, "organising is one undo step");
    pt(&mut r, PtCmd::List("crash"));
    m["crash"] = same(&mut r, "crash.list_reports", json!({}), &[]);
    pt(&mut r, PtCmd::List("release"));
    same(&mut r, "mastering.sequence_list", json!({}), &[]);

    // Options: a pan law (one step), low-latency monitoring (none), chase notes; a form filled in.
    pt(&mut r, PtCmd::Show(Some(PtView::Options)));
    let d1 = r.depth();
    pt(&mut r, PtCmd::Choice(1, "linear".into()));
    done(&mut r);
    assert_eq!(r.call("mixer.options", json!({}))["pan_law"], "linear");
    assert_eq!(r.depth(), d1 + 1);
    pt(&mut r, PtCmd::Choice(0, "on".into()));
    done(&mut r);
    assert_eq!(r.call("transport.low_latency", json!({}))["enabled"], true);
    assert_eq!(r.depth(), d1 + 1, "low-latency monitoring is no undo step (measured)");
    pt(&mut r, PtCmd::Choice(6, "on".into()));
    done(&mut r);
    same(&mut r, "transport.midi_options", json!({}), &[]);
    r.call("transport.groove", json!({"swing": 0.2, "grid": "8th"}));
    r.settle();
    for _ in 0..10 {
        r.frame();
    }
    pt(&mut r, PtCmd::Entry(0));
    let ui = &r.rt.state.surface_ui;
    let swing = ui.texts[ui.fields.iter().position(|f| f.name == "swing").unwrap()].text.clone();
    assert!(swing.starts_with("0.2"), "Global Swing's form holds the engine's swing: {swing}");
    m["options_undo_steps"] = json!(r.depth() - d1);

    // Loudness: arm, play on the Dummy device (no sound), stop: the drawn readings are the engine's.
    pt(&mut r, PtCmd::Show(Some(PtView::Loudness)));
    let d2 = r.depth();
    pt(&mut r, PtCmd::Arm(true));
    done(&mut r);
    assert_eq!(r.depth(), d2 + 1, "arming is one undo step (measured)");
    r.run(Command::Play);
    let t0 = Instant::now();
    while t0.elapsed() < Duration::from_millis(1600) {
        r.frame();
    }
    r.run(Command::Stop);
    r.settle();
    let t0 = Instant::now();
    while t0.elapsed() < Duration::from_millis(600) {
        r.frame();
    }
    let meter = r.call("meter.get_state", json!({}));
    let i = meter["live"]["integrated_lufs"].as_f64().expect("an integrated reading after playing");
    until(&mut r, "the drawn integrated reading", |r| text(r, "pt-bar-i").contains(&format!("{i:.1}")));
    m["meter"] = meter["live"].clone();
    set(&mut r, "pt.reference", "-20");
    pt(&mut r, PtCmd::Reference);
    done(&mut r);
    assert_eq!(r.call("meter.set_reference", json!({}))["reference_dbfs"], -20.0);
    // Auto-master into the evidence folder; the candidates are the engine's; one is measured.
    let dir = ev.join("master");
    std::fs::create_dir_all(&dir).unwrap();
    pt(&mut r, PtCmd::Genre("pop".into()));
    set(&mut r, "pt.master_dir", &dir.display().to_string());
    pt(&mut r, PtCmd::Master);
    done(&mut r);
    until(&mut r, "the mastering run's end", |r| text(r, "pt-master-state").contains("completed") || text(r, "pt-master-state").contains("failed"));
    let ms = same(&mut r, "mastering.get_state", json!({}), &["files", "note"]);
    let cands = ms["candidates"].as_array().cloned().unwrap_or_default();
    assert!(!cands.is_empty() && text(&r, "pt-master-state").contains(&format!("{} candidate", cands.len())), "{}", text(&r, "pt-master-state"));
    let f0 = cands[0]["file"].as_str().unwrap().to_string();
    pt(&mut r, PtCmd::Measure(Some(f0.clone())));
    let mine = done(&mut r);
    assert_eq!(mine["integrated_lufs"], r.call("meter.measure_file", json!({"path": f0}))["integrated_lufs"]);
    m["mastering"] = json!({"candidates": cands.len(), "measured": mine["integrated_lufs"]});

    // Masking: the two channels reported (no step), the proposal applied (one step).
    pt(&mut r, PtCmd::Show(Some(PtView::Masking)));
    for c in &chans {
        pt(&mut r, PtCmd::Tick(c.clone()));
    }
    let d3 = r.depth();
    pt(&mut r, PtCmd::Report);
    let rep = done(&mut r);
    let pr: serde_json::Map<String, Value> = chans.iter().map(|c| (c.clone(), json!("middle"))).collect();
    assert_eq!(rep["clashes"], r.call("mixer.masking_report", json!({"channels": chans, "priorities": pr}))["clashes"], "the panel's report is the engine's");
    assert_eq!(r.depth(), d3);
    if let Some(c) = rep["clashes"].as_array().and_then(|a| a.first()).cloned() {
        pt(&mut r, PtCmd::Clash(0));
        pt(&mut r, PtCmd::Apply);
        r.settle();
        until(&mut r, "the masking cut", |r| r.depth() == d3 + 1);
        let eq = r.call("mixer.channel_eq", json!({"channel": c["strip_eq"]["channel"]}));
        assert_eq!(eq["mid"], c["strip_eq"]["mid"], "{eq}");
    }
    m["masking"] = rep;

    // Hardware and surround on the first channel; the master in 5.1, a surround render, an exact span.
    pt(&mut r, PtCmd::Show(Some(PtView::Hardware)));
    pt(&mut r, PtCmd::Channel(chans[0].clone()));
    let d4 = r.depth();
    pt(&mut r, PtCmd::Output("3/4".into()));
    done(&mut r);
    let hw = same(&mut r, "mixer.hardware_get", json!({"channel": chans[0]}), &[]);
    assert_eq!(hw["channels"][0]["output"]["channels"], "3/4");
    set(&mut r, "pt.send", "3/4");
    pt(&mut r, PtCmd::Insert(Some(true)));
    done(&mut r);
    pt(&mut r, PtCmd::Ping);
    assert_eq!(done(&mut r)["ping"], "measuring");
    pt(&mut r, PtCmd::Pan(0.5, -0.5));
    done(&mut r);
    let sg = same(&mut r, "mixer.surround_get", json!({"channel": chans[0]}), &[]);
    assert_eq!((sg["channels"][0]["pan"]["x"].as_f64(), sg["channels"][0]["pan"]["y"].as_f64()), (Some(0.5), Some(-0.5)));
    set(&mut r, "pt.center", "-6");
    pt(&mut r, PtCmd::Downmix(false));
    done(&mut r);
    assert!((r.call("mixer.downmix_options", json!({}))["center_db"].as_f64().unwrap() + 6.0).abs() < 0.01);
    let master = r.call("mixer.get_state", json!({}))["channels"].as_array().unwrap().iter().find(|c| c["is_master"] == true).unwrap()["id"].as_str().unwrap().to_string();
    pt(&mut r, PtCmd::Channel(master.clone()));
    pt(&mut r, PtCmd::Format("5.1".into()));
    done(&mut r);
    assert_eq!(same(&mut r, "mixer.surround_get", json!({"channel": master}), &[])["channels"][0]["format"], "5.1");
    m["hardware_undo_steps"] = json!(r.depth() - d4);
    let surround = render(&mut r, &ev.join("surround.wav"), |r| {
        r.run(Command::Export(crate::export::ExportCmd::Channels("surround".into())));
    });
    assert_eq!(surround.channels, 6, "a 5.1 master renders one WAV channel per speaker");
    r.rt.update(|s, _| s.arr.range = Some(crate::arrange_model::Range { start: 480, end: 4320, tracks: vec![] }));
    r.run(Command::Arr(crate::arrange_cmd::ArrCmd::RangeOut(true)));
    let span = render(&mut r, &ev.join("span.wav"), |_| {});
    let want = (4320 - 480) as f64 / 480.0 * 60.0 / r.call("transport.get_state", json!({}))["tempo"].as_f64().unwrap_or(120.0);
    assert!((span.duration_s - want).abs() < 0.05, "Render Range is the exact span: {} s, expected {want} s", span.duration_s);
    m["renders"] = json!({"surround": surround.to_json(), "span": span.to_json(), "span_expected_s": want});
    // Undo walks back the format, then the downmix, one engine step each.
    let d5 = r.depth();
    r.run(Command::Undo);
    until(&mut r, "one step back", |r| r.depth() == d5 - 1);
    assert_eq!(r.call("mixer.surround_get", json!({"channel": master}))["channels"][0]["format"], "stereo");
    r.finish("ptools.mmpz", &m);
}

/// Render through the render question (`prep` sets its options), WAV, and read the file back.
fn render(r: &mut Rig, path: &std::path::Path, prep: impl Fn(&mut Rig)) -> zene_link::wav::WavStats {
    use crate::export::ExportCmd;
    r.run(Command::Export(ExportCmd::Open));
    r.run(Command::Export(ExportCmd::Format("wav".into())));
    prep(r);
    r.run(Command::Export(ExportCmd::Path(path.display().to_string())));
    let before = r.rt.state.engine.renderer_ref().map_or(0, |x| x.finished);
    r.run(Command::Export(ExportCmd::Start));
    until(r, "the render's end", |r| r.rt.state.engine.renderer_ref().is_some_and(|x| x.finished > before));
    let last = r.rt.state.engine.renderer_ref().unwrap().last.clone().unwrap();
    assert!(path.exists(), "{}", crate::export::sentence(&last.req, &last.outcome));
    zene_link::wav::analyze(path).unwrap()
}

#[test]
fn real_engine_midi_round_trip_through_the_project_panel_w11() {
    let Some(mut r) = Rig::start("real-midi-roundtrip") else { return };
    let ev = r.ev.clone();
    let lead = r.call("track.add", json!({"type": "instrument", "name": "Lead"}))["id"].as_str().unwrap().to_string();
    let clip = r.call("clip.add", json!({"track": lead, "position": 0, "length": 384, "name": "riff"}))["id"].as_str().unwrap().to_string();
    let notes: Vec<Value> = (0..8).map(|i| json!({"key": 60 + (i * 5) % 12, "position": i * 48, "length": 24 + i * 3, "velocity": 40 + i * 10})).collect();
    r.call("note.add_many", json!({"clip": clip, "notes": notes}));
    r.settle();
    let shape = |v: &Value| -> Vec<(i64, i64, i64, i64)> {
        let mut n: Vec<(i64, i64, i64, i64)> = v["notes"].as_array().unwrap().iter().map(|x| (x["position"].as_i64().unwrap(), x["key"].as_i64().unwrap(), x["length"].as_i64().unwrap(), x["velocity"].as_i64().unwrap())).collect();
        n.sort();
        n
    };
    let before = shape(&r.call("note.list", json!({"clip": clip})));
    // Export MIDI and import it again, through the Project panel's own actions (W5's Import / Export view).
    r.run(Command::Proj(ProjCmd::Show(Some(ProjView::Exchange))));
    let mid = ev.join("round.mid");
    r.run(Command::Proj(ProjCmd::Set("ex.midi".into(), mid.display().to_string())));
    r.run(Command::Proj(ProjCmd::Act("ex.midi".into(), String::new())));
    until(&mut r, "the MIDI file", |_| mid.exists());
    assert_eq!(&std::fs::read(&mid).unwrap()[..4], b"MThd");
    let tracks0: Vec<String> = r.call("track.list", json!({}))["tracks"].as_array().unwrap().iter().map(|t| t["id"].as_str().unwrap().to_string()).collect();
    r.run(Command::Proj(ProjCmd::Set("ex.import".into(), mid.display().to_string())));
    r.run(Command::Proj(ProjCmd::Act("ex.import".into(), String::new())));
    assert!(r.rt.state.proj.confirm.is_some(), "the import asks first (the engine cannot undo it)");
    r.run(Command::Proj(ProjCmd::Confirm(true)));
    until(&mut r, "the imported track", |r| r.call("track.list", json!({}))["count"].as_u64().unwrap_or(0) as usize > tracks0.len());
    let all = r.call("track.list", json!({}));
    // The import's instrument tracks (it may add a tempo automation track beside them).
    let new: Vec<String> = all["tracks"].as_array().unwrap().iter().filter(|t| t["type"] == "instrument").map(|t| t["id"].as_str().unwrap().to_string()).filter(|t| !tracks0.contains(t)).collect();
    let mut after = Vec::new();
    for t in &new {
        for c in r.call("clip.list", json!({"track": t}))["clips"].as_array().cloned().unwrap_or_default() {
            let id = if c["id"].is_string() { c["id"].clone() } else { c["clip"].clone() };
            after.extend(shape(&r.call("note.list", json!({"clip": id}))));
        }
    }
    after.sort();
    let pkl = |v: &[(i64, i64, i64, i64)]| v.iter().map(|n| (n.0, n.1, n.2)).collect::<Vec<_>>();
    assert_eq!(pkl(&after), pkl(&before), "every note came back at its position, key and length");
    // Engine gap (W11 report, ~/.cache/zene-tmp/rune-w11/repro/repro_midi_velocity.py): the engine's MIDI filters
    // lose one velocity step on some notes (measured 40 -> 39, 60 -> 59, 70 -> 69, 90 -> 89); never more than one.
    let off: Vec<(i64, i64)> = before.iter().zip(&after).filter(|(b, a)| b.3 != a.3).map(|(b, a)| (b.3, a.3)).collect();
    assert!(before.iter().zip(&after).all(|(b, a)| (b.3 - a.3).abs() <= 1), "velocities within one step: {off:?}");
    r.finish("midi.mmpz", &json!({"notes": before.len(), "imported_tracks": new, "file": mid, "velocity_changed": off}));
}

/// Send the open form (the Commands panel) and wait for its run (bounded); the engine's reply or refusal.
fn send_form(r: &mut Rig) -> RunState {
    r.run(Command::Surface(crate::surface_ui::SurfaceCmd::Send));
    let seq = r.rt.state.surface_ui.run.unwrap_or_else(|| panic!("the form was not sent: {:?}", r.rt.state.surface_ui.problem));
    until(r, "the form's answer", |r| r.rt.state.engine.surface().and_then(|v| v.run(seq)).is_some_and(|x| x.finished()));
    r.settle();
    r.rt.state.engine.surface().unwrap().run(seq).unwrap().state.clone()
}
fn form_field(r: &Rig, name: &str) -> String {
    let ui = &r.rt.state.surface_ui;
    ui.fields.iter().position(|f| f.name == name).map(|i| ui.texts[i].text.clone()).unwrap_or_else(|| panic!("the form of {:?} has no field {name}", ui.cmd))
}
fn num(id: &str) -> u32 {
    id.rsplit('-').next().and_then(|n| n.parse().ok()).unwrap_or_else(|| panic!("no number in {id}"))
}

/// Every list of the Tools panel against the engine's own read, the row actions that have a row to
/// act on (revisions, sections, locks, groups, snapshots, the live-code schedule), the two entries
/// that fill a form from the selected track (a test signal, a GUS patch into PatMan) and the
/// inherited and AI devices loaded through the mixer's own effect path (LADSPA, LV2, RNNoise, NAM).
#[test]
fn real_engine_every_tools_list_row_actions_and_inherited_devices_w11() {
    let Some(mut r) = Rig::start("real-ptools-lists") else { return };
    let ev = r.ev.clone();
    let mut m = json!({});
    let tone = r.call("track.add", json!({"type": "sample", "name": "Tone"}))["track"].as_str().unwrap().to_string();
    r.call("sample.generate", json!({"track": tone, "position": 0, "length": 768, "kind": "tone", "frequency": 440, "amplitude": 0.5}));
    r.settle();
    r.run(Command::Surface(crate::surface_ui::SurfaceCmd::Group(None)));
    until(&mut r, "the catalogue", |r| r.rt.state.engine.surface().is_some_and(|v| v.catalog().is_some()));
    // A saved file with two older saves behind it: the revisions.
    let song = ev.join("lists.mmpz");
    r.run(Command::SaveAsPath(song.display().to_string()));
    let file = song.display().to_string();
    until(&mut r, "the saved file", |r| r.rt.state.engine.file_info().and_then(|i| i.file).is_some_and(|f| f == song));
    for bpm in [97, 131] {
        r.call("transport.set_tempo", json!({"bpm": bpm}));
        r.call("project.save", json!({}));
    }
    r.call("section.add", json!({"start": 0, "end": 384, "name": "Intro"}));
    r.call("track.set_locked", json!({"track": tone, "locked": true}));
    let group = r.call("vca.create", json!({"name": "Drums"}));
    r.call("mixer.snapshot_store", json!({"name": "Rough"}));
    r.call("livecode.schedule", json!({"id": "w11", "source": "-- W11: nothing", "hook": "bar"}));
    r.settle();

    // Every list: what the panel read is what the engine answers afresh (counters that move are dropped).
    let mut read = Vec::new();
    for l in crate::ptools_lists::LISTS {
        pt(&mut r, PtCmd::List(l.id));
        let args = crate::ptools_lists::list_args(l, Some(&file), "");
        let v = same(&mut r, l.list, args, &["counters", "next_bar_ticks", "next_beat_ticks", "position_ticks", "tasks", "count", "live", "elapsed_ms"]);
        // A row of the real engine carries every field the list's actions take from it.
        if let Some(row) = crate::ptools_lists::rows(l, &v).first() {
            for (a, (_, field)) in l.actions.iter().flat_map(|a| a.from_row.iter().map(move |f| (a, f))) {
                assert!(!row[*field].is_null(), "{} > {}: the engine's row has no '{field}': {row}", l.title, a.label);
            }
        }
        let rows = crate::ptools_lists::rows(l, &v).len();
        if l.id != "tasks" {
            assert!(text(&r, "pt-count").starts_with(&format!("{rows} row")), "{}: {}", l.id, text(&r, "pt-count"));
        }
        read.push(json!({"list": l.id, "command": l.list, "rows": rows}));
    }
    m["lists"] = json!(read);

    // Revisions: compare one with the session's file, then restore it (asked first; one engine step).
    pt(&mut r, PtCmd::List("revisions"));
    let revs = r.call("revisions.list", json!({"project": file, "include_git": true}));
    assert!(revs["count"].as_u64().unwrap_or(0) >= 2, "{revs}");
    pt(&mut r, PtCmd::Row(0));
    pt(&mut r, PtCmd::Act(1));
    let cmp = done(&mut r);
    assert_eq!(cmp["a"]["id"], revs["revisions"][0]["id"], "{cmp}");
    assert_eq!(cmp["comparison"]["identical"], false, "the older save differs from the file now: {cmp}");
    let d0 = r.depth();
    pt(&mut r, PtCmd::Act(0));
    assert!(r.rt.state.ptools.confirm.is_some(), "Restore asks first");
    pt(&mut r, PtCmd::Confirm(true));
    let res = done(&mut r);
    assert_eq!((res["restored"].clone(), res["id"].clone()), (json!(true), revs["revisions"][0]["id"].clone()), "{res}");
    assert_eq!(std::fs::read(&song).unwrap().len() as u64, revs["revisions"][0]["bytes"].as_u64().unwrap(), "the file is the revision's bytes");
    m["revisions"] = json!({"listed": revs["count"], "compared": cmp["comparison"], "restore_undo_steps": r.depth() - d0, "session_tempo_after_restore": r.call("transport.get_state", json!({}))["tempo"]});

    // Sections: select, then remove (asked first; one step).
    pt(&mut r, PtCmd::List("sections"));
    pt(&mut r, PtCmd::Row(0));
    pt(&mut r, PtCmd::Act(0));
    done(&mut r);
    let d1 = r.depth();
    pt(&mut r, PtCmd::Act(2));
    pt(&mut r, PtCmd::Confirm(true));
    done(&mut r);
    assert_eq!(r.call("section.list", json!({}))["sections"], json!([]));
    assert_eq!(r.depth(), d1 + 1);
    // Locked tracks: unlock.
    pt(&mut r, PtCmd::List("locked_tracks"));
    pt(&mut r, PtCmd::Row(0));
    pt(&mut r, PtCmd::Act(0));
    done(&mut r);
    assert_eq!(r.call("project.locks", json!({}))["tracks"], json!([]));
    // Groups: phase lock off (a new group's is on). Snapshots: recall, then remove. Live code: unschedule.
    assert_eq!(group["phase_locked"], true, "{group}");
    pt(&mut r, PtCmd::List("groups"));
    pt(&mut r, PtCmd::Row(0));
    pt(&mut r, PtCmd::Act(5));
    done(&mut r);
    assert_eq!(r.call("vca.list", json!({}))["groups"][0]["phase_locked"], false);
    pt(&mut r, PtCmd::List("snapshots"));
    pt(&mut r, PtCmd::Row(0));
    pt(&mut r, PtCmd::Act(0));
    done(&mut r);
    pt(&mut r, PtCmd::Act(3));
    pt(&mut r, PtCmd::Confirm(true));
    done(&mut r);
    assert_eq!(r.call("mixer.snapshot_list", json!({}))["count"], 0);
    pt(&mut r, PtCmd::List("livecode"));
    pt(&mut r, PtCmd::Row(0));
    pt(&mut r, PtCmd::Act(0));
    pt(&mut r, PtCmd::Confirm(true));
    done(&mut r);
    assert_eq!(r.call("livecode.get_state", json!({}))["schedules"], json!([]));
    // Safe start: this session did not start safe, so Acknowledge is refused, in the engine's words.
    pt(&mut r, PtCmd::List("safestart"));
    pt(&mut r, PtCmd::Extra(0));
    m["safestart_acknowledge"] = match last(&mut r).1 {
        RunState::Done(v) => v,
        RunState::Failed { kind, message } => json!({"refused": kind, "message": message}),
        s => panic!("{s:?}"),
    };
    // Crash reports: a text file put where the sandboxed engine keeps its report (nothing crashed, and
    // Send is never pressed on a real engine) is listed, kept (Acknowledge), then deleted after the question.
    pt(&mut r, PtCmd::List("crash"));
    let report = std::path::PathBuf::from(r.call("crash.list_reports", json!({}))["report_path"].as_str().expect("a report path"));
    assert!(report.starts_with(&ev), "the report folder is the sandbox's: {}", report.display());
    std::fs::create_dir_all(report.parent().unwrap()).unwrap();
    std::fs::write(&report, "W11 real-engine test: not a real crash report\n").unwrap();
    let extra = |cmd: &str| crate::ptools_lists::find("crash").unwrap().extras.iter().position(|e| e.cmd == cmd).unwrap();
    // The reporter is armed in a sandboxed engine: Off, then On again (each answered; the list is read again).
    pt(&mut r, PtCmd::Extra(extra("crash.disable")));
    done(&mut r);
    assert_eq!(r.call("crash.list_reports", json!({}))["armed"], false);
    pt(&mut r, PtCmd::Extra(extra("crash.enable")));
    done(&mut r);
    until(&mut r, "the report listed", |r| text(r, "pt-count").starts_with("1 row"));
    let listed = same(&mut r, "crash.list_reports", json!({}), &[]);
    pt(&mut r, PtCmd::Extra(extra("crash.acknowledge_report")));
    let ack = match last(&mut r).1 {
        RunState::Done(v) => v,
        RunState::Failed { kind, message } => json!({"refused": kind, "message": message}),
        s => panic!("{s:?}"),
    };
    pt(&mut r, PtCmd::Extra(extra("crash.discard_report")));
    assert!(r.rt.state.ptools.confirm.is_some(), "Discard asks first");
    pt(&mut r, PtCmd::Confirm(true));
    let gone = done(&mut r);
    assert!(!report.exists(), "the report file is deleted: {gone}");
    until(&mut r, "no report listed", |r| text(r, "pt-count").starts_with("0 row"));
    m["crash"] = json!({"listed": listed, "acknowledge": ack, "discard": gone, "sent": "never: crash.upload_report is exercised against the fake engine only"});

    // Grooves: one written from outside is listed and removed (asked first). The preferred plug-in format.
    r.call("groove.set", json!({"name": "Shuffle", "length_ticks": 192, "step_ticks": 48}));
    pt(&mut r, PtCmd::List("grooves"));
    until(&mut r, "the groove listed", |r| text(r, "pt-count").starts_with("1 row"));
    pt(&mut r, PtCmd::Row(0));
    pt(&mut r, PtCmd::Act(1));
    pt(&mut r, PtCmd::Confirm(true));
    done(&mut r);
    assert_eq!(r.call("groove.list", json!({}))["count"], 0);
    pt(&mut r, PtCmd::Show(Some(PtView::Options)));
    let prefer = crate::ptools::CHOICES.iter().position(|c| c.cmd == "plugin.prefer_format").unwrap();
    pt(&mut r, PtCmd::Choice(prefer, "lv2".into()));
    done(&mut r);
    assert_eq!(same(&mut r, "plugin.prefer_format", json!({}), &[])["format"], "lv2");
    // Plug-in modules: the first module quarantined through the form (its path filled in), then released.
    pt(&mut r, PtCmd::List("modules"));
    let module = r.call("plugin.scan_cache_list", json!({}))["entries"][0]["path"].as_str().map(String::from);
    if let Some(module) = module {
        pt(&mut r, PtCmd::Row(0));
        pt(&mut r, PtCmd::Act(0));
        assert_eq!((r.rt.state.surface_ui.cmd.as_deref(), form_field(&r, "path")), (Some("plugin.scan_cache_quarantine_add"), module.clone()));
        r.run(Command::Surface(crate::surface_ui::SurfaceCmd::Set("reason".into(), "W11 test".into())));
        let q = send_form(&mut r);
        assert!(matches!(q, RunState::Done(_)), "{q:?}");
        let listed = r.call("plugin.scan_cache_list", json!({}));
        let entry = listed["entries"].as_array().unwrap().iter().find(|e| e["path"] == module.as_str()).cloned().unwrap_or(Value::Null);
        pt(&mut r, PtCmd::List("modules"));
        r.settle();
        pt(&mut r, PtCmd::Row(0));
        pt(&mut r, PtCmd::Act(1));
        let rel = done(&mut r);
        m["quarantine"] = json!({"module": module, "quarantined_entry": entry, "released": rel});
    }
    // Subprojects: a copy of the saved file placed through the form, listed, rendered again.
    let sub = ev.join("sub.mmpz");
    std::fs::copy(&song, &sub).unwrap();
    pt(&mut r, PtCmd::List("subprojects"));
    pt(&mut r, PtCmd::Extra(0));
    assert_eq!(r.rt.state.surface_ui.cmd.as_deref(), Some("project.subproject_add"));
    r.run(Command::Surface(crate::surface_ui::SurfaceCmd::Set("path".into(), sub.display().to_string())));
    m["subproject"] = match send_form(&mut r) {
        RunState::Done(v) => {
            pt(&mut r, PtCmd::List("subprojects"));
            until(&mut r, "the subproject listed", |r| text(r, "pt-count").starts_with("1 row"));
            same(&mut r, "project.subprojects", json!({}), &[]);
            pt(&mut r, PtCmd::Row(0));
            pt(&mut r, PtCmd::Act(0));
            json!({"added": v, "rendered_again": done(&mut r)})
        }
        RunState::Failed { kind, message } => panic!("the subproject was refused: {kind}: {message}"),
        s => panic!("{s:?}"),
    };

    // Insert Test Signal... on the selected sample track: the form holds the track; sent, a clip more.
    let entry = |label: &str| crate::ptools::ENTRIES.iter().position(|e| e.label == label).unwrap();
    r.call("track.set_locked", json!({"track": tone, "locked": false}));
    r.run(Command::SelectTrack(num(&tone)));
    let clips0 = r.call("clip.list", json!({"track": tone}))["count"].as_u64().unwrap();
    pt(&mut r, PtCmd::Entry(entry("Insert Test Signal...")));
    assert_eq!((r.rt.state.surface_ui.cmd.as_deref(), form_field(&r, "track")), (Some("sample.generate"), tone.clone()));
    r.run(Command::Surface(crate::surface_ui::SurfaceCmd::Set("position".into(), "768".into())));
    r.run(Command::Surface(crate::surface_ui::SurfaceCmd::Set("kind".into(), "pink".into())));
    let sig = send_form(&mut r);
    assert!(matches!(sig, RunState::Done(_)), "{sig:?}");
    assert_eq!(r.call("clip.list", json!({"track": tone}))["count"].as_u64().unwrap(), clips0 + 1);
    // A GUS patch into PatMan through Open a File in the Selected Track's Instrument...
    let pat_track = r.call("track.add", json!({"type": "instrument", "name": "Pat", "instrument": "patman"}))["track"].as_str().unwrap().to_string();
    r.settle();
    r.run(Command::SelectTrack(num(&pat_track)));
    let pat = ev.join("w11.pat");
    let mut bytes = b"GF1PATCH110\0ID#000002\0".to_vec();
    bytes.extend(std::iter::repeat_n(0u8, 200));
    std::fs::write(&pat, bytes).unwrap();
    pt(&mut r, PtCmd::Entry(entry("Open a File in the Selected Track's Instrument...")));
    assert_eq!((r.rt.state.surface_ui.cmd.as_deref(), form_field(&r, "target")), (Some("plugin.open_file"), pat_track.clone()));
    r.run(Command::Surface(crate::surface_ui::SurfaceCmd::Set("path".into(), pat.display().to_string())));
    match send_form(&mut r) {
        RunState::Done(v) => assert_eq!(v["device_plugin"], "patman", "{v}"),
        s => panic!("PatMan did not open the patch: {s:?}"),
    }
    // A file the instrument cannot read is refused in the engine's words (an .sf2 that is no SoundFont).
    let sf_track = r.call("track.add", json!({"type": "instrument", "name": "SF", "instrument": "sf2player"}))["track"].as_str().unwrap().to_string();
    r.settle();
    r.run(Command::SelectTrack(num(&sf_track)));
    let sf2 = ev.join("not-a-font.sf2");
    std::fs::write(&sf2, b"RIFF\x04\0\0\0sfbk").unwrap();
    pt(&mut r, PtCmd::Entry(entry("Open a File in the Selected Track's Instrument...")));
    r.run(Command::Surface(crate::surface_ui::SurfaceCmd::Set("path".into(), sf2.display().to_string())));
    m["sf2_refusal"] = match send_form(&mut r) {
        RunState::Failed { kind, message } => json!({"kind": kind, "message": message}),
        s => panic!("a file that is no SoundFont was not refused: {s:?}"),
    };

    // Inherited and AI devices through the mixer's own effect path (plugin.load): one LADSPA, one LV2,
    // the RNNoise denoiser and the Neural Amp Modeler, each then listed on the channel by the engine.
    let ch = r.call("mixer.add_channel", json!({}))["channel"].as_str().unwrap().to_string();
    r.settle();
    let devs = r.call("plugin.list", json!({"kind": "effect"}))["devices"].as_array().cloned().unwrap_or_default();
    let pick = |f: &dyn Fn(&Value) -> bool| devs.iter().find(|d| d["loadable"] == true && f(d)).map(|d| (d["id"].as_str().unwrap().to_string(), d["name"].as_str().unwrap_or("").to_string()));
    let wanted = [("ladspa", pick(&|d| d["format"] == "ladspa")), ("lv2", pick(&|d| d["format"] == "lv2")), ("rnnoise", pick(&|d| d["name"] == "rnnoisedenoiser")), ("nam", pick(&|d| d["name"] == "neuralamp"))];
    let mut loaded = Vec::new();
    // The devices the engine lists on the channel (`oop.get_state`, the Plug-ins in Project list's read).
    let on_chain = |r: &Rig| r.call("oop.get_state", json!({}))["chains"].as_array().and_then(|c| c.iter().find(|x| x["id"] == ch.as_str()).map(|x| x["devices"].as_array().map_or(0, Vec::len))).unwrap_or(0);
    for (what, dev) in wanted {
        let Some((dev, name)) = dev else {
            loaded.push(json!({"what": what, "loaded": false, "why": "this machine's engine lists no such device"}));
            continue;
        };
        let n0 = on_chain(&r);
        r.run(Command::InsertEffect { target: ch.clone(), device: dev.clone() });
        let t0 = Instant::now();
        let mut n1 = n0;
        while n1 == n0 && t0.elapsed() < Duration::from_secs(20) {
            r.frame();
            n1 = on_chain(&r);
        }
        loaded.push(json!({"what": what, "device": dev, "name": name, "loaded": n1 == n0 + 1, "status": r.rt.state.status}));
    }
    for l in &loaded {
        if matches!(l["what"].as_str(), Some("rnnoise" | "nam" | "ladspa")) {
            assert_eq!(l["loaded"], true, "{l}");
        }
    }
    m["devices"] = json!(loaded);
    r.finish("lists-after.mmpz", &m);
}
