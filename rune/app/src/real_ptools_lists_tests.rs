//! W11's second real-engine test (gated on `ZENE_ENGINE_BIN`; W8's rig: a sandboxed engine on the
//! Dummy device, NO SOUND, quit on drop): every list of the Tools panel against the engine, the row
//! actions that have a row to act on, the forms filled from the selected track, and the inherited and
//! AI devices. The helpers are `real_ptools_tests.rs`'. Crash reports: a file placed in the SANDBOX is
//! listed, kept and deleted; Send (`crash.upload_report`) is never pressed here (fake engine only).

use std::time::{Duration, Instant};

use serde_json::{Value, json};

use crate::command::Command;
use crate::ptools::{PtCmd, PtView};
use crate::real_ptools_tests::{done, last, pt, same, text, until};
use crate::real_w8_rig::Rig;
use crate::surface::RunState;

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
