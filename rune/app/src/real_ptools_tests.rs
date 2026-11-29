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

pub fn pt(r: &mut Rig, c: PtCmd) {
    r.run(Command::Pt(c));
}
pub fn set(r: &mut Rig, k: &str, v: &str) {
    r.run(Command::Proj(ProjCmd::Set(k.into(), v.into())));
}
/// The newest run of the Tools panel, once answered (bounded).
pub fn last(r: &mut Rig) -> (String, RunState) {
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
pub fn done(r: &mut Rig) -> Value {
    match last(r) {
        (_, RunState::Done(v)) => v,
        (w, s) => panic!("{w}: {s:?}; status {}", r.rt.state.status),
    }
}
pub fn text(r: &Rig, key: &str) -> String {
    r.rt.elements().iter().find(|e| e.key.as_deref() == Some(key) && !e.exiting).and_then(|e| e.label.clone().or(e.text.clone())).unwrap_or_default()
}
/// Wait (bounded) until `f` holds, frames running.
pub fn until(r: &mut Rig, what: &str, f: impl Fn(&Rig) -> bool) {
    let t0 = Instant::now();
    while !f(r) {
        assert!(t0.elapsed() < Duration::from_secs(60), "never: {what}");
        r.frame();
    }
}
/// The Tools panel's read of `cmd` equals the same read made afresh on the second connection.
pub fn same(r: &mut Rig, cmd: &str, args: Value, drop: &[&str]) -> Value {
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
