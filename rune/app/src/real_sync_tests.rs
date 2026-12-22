//! Q050-507 on the real engine (gated on `ZENE_ENGINE_BIN`; prints `DID NOT RUN` without it, as the
//! other real-engine tests do). One engine at a time, in a sandbox (own HOME, Dummy audio device:
//! no sound, the user's settings untouched).
//!
//! A representative project is built through a second connection (19 tracks of four types, 64
//! clips, 2,048 notes, six extra mixer channels: four owned by one track each, one shared, one
//! unused), saved, and opened by a supervised engine under the headless UI. Then:
//! 1. the UI model equals the engine's state queries entity by entity (`track.overview`,
//!    `mixer.get_state`, `clip.list`, `note.list`, `transport.get_state`), read independently here;
//! 2. edits from the second connection reach the UI model within 2 frames of their event;
//! 3. a scripted session of 300+ mixed UI edits ends with `reconcile` = 0 mismatches;
//! 4. a dropped connection (reconnect) and a killed engine (restart) both end resynced.
//!
//! Measured and written to `<evidence>/real-sync/metrics.json`: time to first usable model, resync
//! times, requests per frame in steady state, peak queue depths, bytes per second idle and playing.
//! The protocol traces are the session's `protocol.log` files under the same directory.

use std::path::{Path, PathBuf};
use std::process::Command as Proc;
use std::time::{Duration, Instant};

use rune::{Env, Runtime};
use serde_json::{Value, json};
use zene_link::runtime::Sandbox;
use zene_link::transport::default_transport;
use zene_link::{ConnOptions, Connection, EngineSpec, Session, SessionOptions};

use crate::command::Command;
use crate::model::*;
use crate::state::*;
use crate::ui;
use crate::zene::ZeneEngine;
use crate::zene_view::{gain_to_db, vel_to_engine};

const T: Duration = Duration::from_secs(60);
const FRAME: Duration = Duration::from_millis(16);

fn call(c: &Connection, cmd: &str, args: Value) -> Value {
    c.call(cmd, args.clone(), T).unwrap_or_else(|e| panic!("{cmd} {args}: {e}"))
}

/// Build the representative project through `c` and save it to `path`.
fn build(c: &Connection, path: &Path) -> Value {
    let t0 = Instant::now();
    let mut tracks = Vec::new();
    for i in 0..16 {
        let r = call(c, "track.add", json!({"type": "instrument", "name": format!("Inst {i:02}"), "instrument": "tripleoscillator"}));
        tracks.push(r["id"].as_str().unwrap().to_string());
    }
    call(c, "track.add", json!({"type": "sample", "name": "Audio 1"}));
    call(c, "track.add", json!({"type": "pattern", "name": "Beat 1"}));
    call(c, "track.add", json!({"type": "automation", "name": "Auto 1"}));
    let mut chans = Vec::new();
    for i in 0..6 {
        let r = call(c, "mixer.add_channel", json!({}));
        let ch = r["channel"].as_str().or(r["id"].as_str()).unwrap().to_string();
        call(c, "mixer.rename_channel", json!({"channel": ch, "name": format!("Ch {i}")}));
        chans.push(ch);
    }
    for (i, t) in tracks.iter().take(4).enumerate() {
        call(c, "track.set_mixer_channel", json!({"track": t, "channel": chans[i]}));
        call(c, "mixer.set_volume", json!({"channel": chans[i], "volume": 0.5 + 0.1 * i as f64}));
    }
    call(c, "track.set_mixer_channel", json!({"track": tracks[4], "channel": chans[4]}));
    call(c, "track.set_mixer_channel", json!({"track": tracks[5], "channel": chans[4]}));
    let mut notes = 0;
    for (ti, t) in tracks.iter().enumerate() {
        for k in 0..4 {
            let r = call(c, "clip.add", json!({"track": t, "position": k * 384, "length": 192, "name": format!("{ti}.{k}")}));
            let clip = r["id"].as_str().or(r["clip"].as_str()).unwrap().to_string();
            let list: Vec<Value> = (0..32).map(|n| json!({"key": 36 + (n * 7 + ti) % 48, "position": (n * 6) % 192, "length": 6, "velocity": 60 + (n % 5) * 10})).collect();
            notes += call(c, "note.add_many", json!({"clip": clip, "notes": list}))["added"].as_i64().unwrap_or(0);
        }
    }
    call(c, "transport.set_tempo", json!({"bpm": 126}));
    call(c, "project.save", json!({"path": path}));
    json!({"build_s": t0.elapsed().as_secs_f64(), "notes_added": notes})
}

/// The engine's state, read here on a second connection, against the UI model; every difference.
fn compare_with_engine(ui: &Project, c: &Connection) -> Vec<String> {
    let mut out = Vec::new();
    let ov = call(c, "track.overview", json!({}));
    let mut etracks: Vec<Value> = ov["tracks"].as_array().unwrap().clone();
    etracks.sort_by_key(|t| t["index"].as_i64());
    let num = |id: &str| id.rsplit('-').next().and_then(|n| n.parse::<u32>().ok()).unwrap();
    let lanes: Vec<&Track> = ui.lanes().collect();
    if lanes.len() != etracks.len() {
        out.push(format!("lanes: ui {} engine {}", lanes.len(), etracks.len()));
    }
    for (u, e) in lanes.iter().zip(&etracks) {
        let want = (num(e["id"].as_str().unwrap()), e["name"].as_str().unwrap(), e["muted"].as_bool().unwrap(), e["soloed"].as_bool().unwrap());
        if (u.id, u.name.as_str(), u.mute, u.solo) != want {
            out.push(format!("track: ui {:?} engine {want:?}", (u.id, &u.name, u.mute, u.solo)));
        }
        let kind = match e["type"].as_str().unwrap() { "instrument" => TrackKind::Instrument, "sample" => TrackKind::Audio, "pattern" => TrackKind::Pattern, "automation" => TrackKind::Automation, _ => TrackKind::Other };
        if u.kind != kind {
            out.push(format!("track {} kind: ui {:?} engine {kind:?}", u.id, u.kind));
        }
    }
    let mixer = call(c, "mixer.get_state", json!({}));
    for ch in mixer["channels"].as_array().unwrap() {
        let id = ch["id"].as_str().unwrap();
        let users: Vec<&Value> = etracks.iter().filter(|t| t["channel"] == id).collect();
        let strip = if ch["is_master"] != true && users.len() == 1 { ui.track(num(users[0]["id"].as_str().unwrap())) } else { ui.track(crate::zene_view::CH_BASE + num(id)) };
        match strip {
            Some(s) if s.strip => {
                let (db, pan) = (gain_to_db(ch["volume"].as_f64().unwrap()), ch["pan"].as_f64().unwrap() as f32);
                if (s.volume_db - db).abs() > 0.05 || (s.pan - pan).abs() > 0.005 {
                    out.push(format!("channel {id}: ui {:.2} dB {:.3} engine {db:.2} dB {pan:.3}", s.volume_db, s.pan));
                }
            }
            _ => out.push(format!("channel {id}: no strip in the UI")),
        }
    }
    let mut eclips = 0;
    for t in &etracks {
        let tid = t["id"].as_str().unwrap();
        let list = call(c, "clip.list", json!({"track": tid, "limit": 10000}));
        for cl in list["clips"].as_array().unwrap() {
            eclips += 1;
            let cid = cl["clip"].as_str().unwrap();
            let Some(u) = ui.clip(num(cid)) else {
                out.push(format!("clip {cid}: not in the UI"));
                continue;
            };
            let want = (num(tid), cl["start"].as_i64().unwrap() * 10, cl["length"].as_i64().unwrap() * 10, cl["name"].as_str().unwrap());
            if (u.track, u.start, u.len, u.name.as_str()) != want {
                out.push(format!("clip {cid}: ui {:?} engine {want:?}", (u.track, u.start, u.len, &u.name)));
            }
            if cl["kind"] == "midi" {
                let nl = call(c, "note.list", json!({"clip": cid}));
                let en = nl["notes"].as_array().unwrap();
                if en.len() != u.notes().len() {
                    out.push(format!("clip {cid} notes: ui {} engine {}", u.notes().len(), en.len()));
                }
                for n in en {
                    let nid = num(n["note"].as_str().unwrap());
                    match u.notes().iter().find(|x| x.id == nid) {
                        Some(x) if (x.start, x.len, x.pitch as i64) == (n["position"].as_i64().unwrap() * 10, n["length"].as_i64().unwrap() * 10, n["key"].as_i64().unwrap()) && (vel_to_engine(x.vel) - n["velocity"].as_i64().unwrap()).abs() <= 1 => {}
                        other => out.push(format!("note {nid}: ui {other:?} engine {n}")),
                    }
                }
            }
        }
    }
    if eclips != ui.clips.len() {
        out.push(format!("clips: ui {} engine {eclips}", ui.clips.len()));
    }
    let tr = call(c, "transport.get_state", json!({}));
    if tr["tempo"].as_f64().unwrap() as f32 != ui.tempo {
        out.push(format!("tempo: ui {} engine {}", ui.tempo, tr["tempo"]));
    }
    out
}

struct Rig {
    rt: Runtime<App>,
    frames: u64,
}

impl Rig {
    fn frame(&mut self) {
        self.rt.frame(1.0 / 60.0);
        self.frames += 1;
        std::thread::sleep(FRAME);
    }
    fn link(&mut self) -> &mut ZeneEngine {
        self.rt.state.engine.as_any().downcast_mut::<ZeneEngine>().unwrap()
    }
    fn settle(&mut self) {
        let t0 = Instant::now();
        let mut quiet = 0;
        while quiet < 3 {
            self.frame();
            quiet = if self.link().busy() { 0 } else { quiet + 1 };
            assert!(t0.elapsed() < T, "not settled: {:#?}", self.link().store.stats);
        }
    }
    fn run(&mut self, c: Command) {
        self.rt.update(|s, _| s.run(c));
    }
    fn until(&mut self, what: &str, f: impl Fn(&mut Rig) -> bool) -> u64 {
        let f0 = self.frames;
        let t0 = Instant::now();
        while !f(self) {
            assert!(t0.elapsed() < T, "timed out waiting for {what}");
            self.frame();
        }
        self.frames - f0
    }
}

fn pct(v: &mut [f64], p: f64) -> f64 {
    if v.is_empty() {
        return 0.0;
    }
    v.sort_by(|a, b| a.partial_cmp(b).unwrap());
    v[((v.len() - 1) as f64 * p).round() as usize]
}

#[test]
fn real_engine_ui_follows_live_state_on_a_representative_project() {
    let Some(bin) = std::env::var_os("ZENE_ENGINE_BIN").map(PathBuf::from) else {
        eprintln!("DID NOT RUN real_engine_ui_follows_live_state_on_a_representative_project: set ZENE_ENGINE_BIN (see rune/README.md)");
        return;
    };
    let base = std::env::var_os("ZENE_ENGINE_EVIDENCE").map(PathBuf::from).unwrap_or_else(|| std::env::temp_dir().join(format!("zene-rune-real-{}", std::process::id())));
    let ev = base.join("real-sync");
    let _ = std::fs::remove_dir_all(&ev);
    std::fs::create_dir_all(&ev).unwrap();
    eprintln!("real-sync: evidence in {}", ev.display());
    let sb = Sandbox::create(&ev.join("sandbox")).unwrap();
    let spec = |project: Option<&Path>| EngineSpec { config: Some(sb.config.clone()), env: sb.env.clone(), cwd: Some(sb.root.clone()), project: project.map(Path::to_path_buf), ..EngineSpec::new(&bin) };
    let rt_dir = |n: &str| PathBuf::from(format!("/tmp/zrs-{}-{n}", std::process::id()));
    let o = |sub: &str| SessionOptions { runtime_dir: Some(rt_dir(sub)), log_dir: Some(ev.join(sub)), ready_timeout: T, spawn_timeout: T, ..Default::default() };
    let mut metrics = json!({});

    // The representative project, built and saved through an engine of its own.
    let song = ev.join("representative.mmpz");
    {
        let mut s = Session::supervise(spec(None), o("fixture"));
        s.wait_ready(T).unwrap();
        metrics["fixture"] = build(s.connection().unwrap(), &song);
        s.stop_if_clean().unwrap();
    }

    // The UI on a supervised engine that opens it.
    let t0 = Instant::now();
    let mut e = ZeneEngine::start(Session::supervise(spec(Some(&song)), o("ui")));
    let startup = t0.elapsed();
    let model = crate::engine::Engine::take_reload(&mut e).expect("the first model within the start-up wait");
    let first_model = e.store.time_to_first_model().unwrap();
    let mut app = App::with(model, Box::new(e));
    app.zoom_fit();
    let mut rt = Runtime::new(app, ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
    rt.on_key = Some(crate::on_key);
    rt.poll = Some(crate::poll);
    let mut r = Rig { rt, frames: 0 };
    r.settle();
    let sock = r.link().session.socket_path();
    let pid = r.link().session.pid().unwrap();
    let second = Connection::open(&*default_transport(), &sock, ConnOptions::default()).unwrap();
    let p = r.rt.state.project.clone();
    let notes: usize = p.clips.iter().map(|c| c.notes().len()).sum();
    assert!(p.lanes().count() >= 16 && p.clips.len() >= 64 && notes >= 2000, "lanes {} clips {} notes {notes}", p.lanes().count(), p.clips.len());
    let strips = p.tracks.iter().filter(|t| t.strip).count();
    metrics["project"] = json!({"lanes": p.lanes().count(), "clips": p.clips.len(), "notes": notes, "strips": strips, "kinds": p.lanes().map(|t| format!("{:?}", t.kind)).collect::<std::collections::BTreeSet<_>>()});
    metrics["time_to_first_model_ms"] = json!(first_model.as_secs_f64() * 1000.0);
    metrics["startup_to_model_ms"] = json!(startup.as_secs_f64() * 1000.0);
    metrics["snapshot_reads"] = json!(r.link().store.stats.reads_sent);

    // 1. Entity by entity against the engine's own answers.
    let diff = compare_with_engine(&r.rt.state.project, &second);
    assert!(diff.is_empty(), "after load: {diff:#?}");

    // Steady state, idle: requests per frame and bytes per second.
    let measure = |r: &mut Rig, frames: usize| -> Value {
        let c = r.link().session.connection().unwrap().clone();
        let log = r.link().log.clone();
        let f0 = log.lock().unwrap().frame_requests.len();
        let (c0, t0, tel0) = (c.counters(), Instant::now(), r.link().telemetry_requests());
        for _ in 0..frames {
            r.frame();
        }
        let secs = t0.elapsed().as_secs_f64();
        let c1 = c.counters();
        let fr: Vec<f64> = log.lock().unwrap().frame_requests[f0..].iter().map(|v| *v as f64).collect();
        let tel = r.link().telemetry_requests() - tel0;
        json!({"seconds": secs, "ui_requests_per_frame_mean": fr.iter().sum::<f64>() / fr.len().max(1) as f64, "ui_requests_per_frame_max": fr.iter().cloned().fold(0.0, f64::max),
               "telemetry_requests_per_second": tel as f64 / secs, "bytes_out_per_second": (c1.bytes_out - c0.bytes_out) as f64 / secs, "bytes_in_per_second": (c1.bytes_in - c0.bytes_in) as f64 / secs,
               "lines_out_per_second": (c1.lines_out - c0.lines_out) as f64 / secs, "lines_in_per_second": (c1.lines_in - c0.lines_in) as f64 / secs})
    };
    metrics["idle"] = measure(&mut r, 180);

    // 2. Edits from another client reach the UI model within 2 frames of their event.
    let lead = p.lanes().find(|t| t.name == "Inst 07").unwrap().id;
    let lead_e = format!("trk-{lead}");
    let some_clip = p.clips.iter().find(|c| c.track == lead).unwrap().clone();
    let note_id = some_clip.notes()[0].id;
    let sc = some_clip.id;
    let edits: Vec<(&str, Value, Box<dyn Fn(&Project) -> bool>)> = vec![
        ("track.rename", json!({"track": lead_e, "name": "Renamed by client 2"}), Box::new(move |p: &Project| p.track(lead).is_some_and(|t| t.name == "Renamed by client 2"))),
        ("track.set_mute", json!({"track": lead_e, "muted": true}), Box::new(move |p: &Project| p.track(lead).is_some_and(|t| t.mute))),
        ("transport.set_tempo", json!({"bpm": 131}), Box::new(|p: &Project| p.tempo == 131.0)),
        ("clip.move", json!({"clip": format!("clip-{}", some_clip.id), "position": 1600}), Box::new(move |p: &Project| p.clip(sc).is_some_and(|c| c.start == 16000))),
        ("clip.add", json!({"track": lead_e, "position": 2400, "length": 96, "name": "from client 2"}), Box::new(|p: &Project| p.clips.iter().any(|c| c.name == "from client 2"))),
        ("note.edit", json!({"clip": format!("clip-{}", some_clip.id), "edits": [{"note": format!("note-{note_id}"), "key": 99}]}), Box::new(move |p: &Project| p.clip(sc).is_some_and(|c| c.notes().iter().any(|n| n.id == note_id && n.pitch == 99)))),
    ];
    let mut lags = Vec::new();
    for (cmd, args, shown) in edits {
        let seen0 = r.link().store.stats.events_seen;
        call(&second, cmd, args);
        r.until("the event", |r| r.link().store.stats.events_seen > seen0);
        let mut frames_after = 0;
        while !shown(&r.rt.state.project) {
            r.frame();
            frames_after += 1;
            assert!(frames_after <= 10, "{cmd}: not in the UI 10 frames after its event");
        }
        lags.push(json!({"command": cmd, "frames_after_event": frames_after}));
        assert!(frames_after <= 2, "{cmd}: {frames_after} frames after its event");
    }
    metrics["second_client_lag"] = json!(lags);
    r.settle();
    let diff = compare_with_engine(&r.rt.state.project, &second);
    assert!(diff.is_empty(), "after the second client's edits: {diff:#?}");

    // 3. A scripted session of mixed UI edits, one or two per 60 Hz frame.
    let lanes: Vec<Track> = r.rt.state.project.lanes().filter(|t| t.kind == TrackKind::Instrument).cloned().collect();
    let strip_ids: Vec<TrackId> = r.rt.state.project.tracks.iter().filter(|t| t.strip).map(|t| t.id).collect();
    let mut n_edits = 0;
    let s0 = r.link().store.stats.clone();
    for i in 0..320usize {
        let t = &lanes[i % lanes.len()];
        let clips: Vec<Clip> = r.rt.state.project.clips.iter().filter(|c| c.track == t.id && c.is_midi()).cloned().collect();
        let cmd = match i % 10 {
            0 => Command::SetVolume(strip_ids[i % strip_ids.len()], -((i % 30) as f32)),
            1 => Command::SetPan(strip_ids[(i / 3) % strip_ids.len()], ((i % 9) as f32 - 4.0) / 5.0),
            2 => Command::SetMute(t.id, i % 4 == 2),
            3 => { r.run(Command::SelectTrack(t.id)); Command::Rename(format!("{} r{i}", t.name.split(' ').take(2).collect::<Vec<_>>().join(" "))) }
            4 => Command::NudgeTempo(if i % 20 == 4 { 1.0 } else { -1.0 }),
            5 => match clips.first() { Some(c) => Command::MoveClip { id: c.id, start: c.start + BAR, track: t.id }, None => Command::NewMidiClip { track: t.id, tick: 20 * BAR } },
            6 => match clips.get(1) { Some(c) => Command::ResizeClip { id: c.id, len: c.len + TPB }, None => Command::NewMidiClip { track: t.id, tick: 24 * BAR } },
            7 => match clips.first() { Some(c) => Command::AddNote { clip: c.id, start: (i as i64 % 8) * TPB / 2, len: TPB / 4, pitch: 40 + (i % 40) as u8, vel: 90 }, None => Command::Stop },
            8 => match clips.first().and_then(|c| c.notes().first().map(|n| (c.id, n.id))) { Some((c, n)) => Command::SetVelocity { clip: c, note: n, vel: 40 + (i % 80) as u8 }, None => Command::Stop },
            _ => match clips.last().and_then(|c| c.notes().last().map(|n| (c.id, n.id))) { Some((c, n)) => Command::RemoveNote { clip: c, note: n }, None => Command::NewMidiClip { track: t.id, tick: 28 * BAR } },
        };
        r.run(cmd);
        n_edits += 1;
        if i % 50 == 0 {
            r.run(Command::NewMidiClip { track: t.id, tick: (32 + i as i64 / 10) * BAR });
            n_edits += 1;
        }
        r.frame();
    }
    let t_settle = Instant::now();
    r.settle();
    let s1 = r.link().store.stats.clone();
    let mismatches = { let pr = r.rt.state.project.clone(); r.link().reconcile(&pr) };
    let diff = compare_with_engine(&r.rt.state.project, &second);
    let calls = r.link().log.lock().unwrap().calls.clone();
    let acks: Vec<f64> = calls.iter().map(|c| c.1 as f64).collect();
    let mut by_cmd: std::collections::BTreeMap<String, Vec<f64>> = Default::default();
    for (c, ms) in &calls {
        by_cmd.entry(c.clone()).or_default().push(*ms as f64);
    }
    metrics["edit_ack_ms_by_command"] = json!(by_cmd.iter_mut().map(|(k, v)| (k.clone(), json!({"n": v.len(), "p50": pct(&mut v.clone(), 0.5), "p95": pct(&mut v.clone(), 0.95), "max": pct(v, 1.0)}))).collect::<serde_json::Map<_, _>>());
    let (mut a50, mut a95, mut a99) = (acks.clone(), acks.clone(), acks.clone());
    metrics["session"] = json!({"ui_edits": n_edits, "edits_sent": s1.edits_sent - s0.edits_sent, "edit_errors": s1.edit_errors - s0.edit_errors, "settle_ms": t_settle.elapsed().as_secs_f64() * 1000.0,
        "reconcile_mismatches": mismatches, "independent_diff": diff, "edit_ack_ms_p50": pct(&mut a50, 0.5), "edit_ack_ms_p95": pct(&mut a95, 0.95), "edit_ack_ms_p99": pct(&mut a99, 0.99),
        "gaps": r.link().log.lock().unwrap().gaps.clone()});
    assert!(n_edits >= 300);
    assert!(mismatches.is_empty(), "reconcile after the session: {mismatches:#?}");
    assert!(diff.is_empty(), "after the session: {diff:#?}");

    // Playing: bytes per second with the transport running (Dummy device: no sound).
    r.run(Command::Play);
    metrics["playing"] = measure(&mut r, 180);
    r.run(Command::Stop);
    r.settle();

    // 4a. A dropped connection: same engine, reconnect, resync.
    let resyncs0 = r.link().store.resync_times().len();
    let gen0 = r.link().session.generation();
    r.link().session.connection().unwrap().close();
    r.until("reconnected", |r| r.link().session.generation() > gen0 && r.link().session.status().is_ready());
    r.until("resynced", |r| r.link().store.resync_times().len() > resyncs0);
    r.settle();
    let diff = compare_with_engine(&r.rt.state.project, &second);
    assert!(diff.is_empty(), "after a reconnect: {diff:#?}");
    assert_eq!(r.link().session.pid(), Some(pid), "a reconnect never touches the process");

    // 4b. The engine killed: restarted with the last saved file, the UI model reloaded from it.
    call(&second, "project.save", json!({}));
    second.close();
    Proc::new("kill").args(["-9", &pid.to_string()]).status().unwrap();
    r.until("restarted", |r| r.link().session.pid().is_some_and(|p| p != pid) && r.link().session.status().is_ready());
    r.until("reloaded", |r| r.link().loaded());
    r.settle();
    let second = Connection::open(&*default_transport(), &r.link().session.socket_path(), ConnOptions::default()).unwrap();
    let diff = compare_with_engine(&r.rt.state.project, &second);
    assert!(diff.is_empty(), "after a restart: {diff:#?}");
    let mismatches = { let pr = r.rt.state.project.clone(); r.link().reconcile(&pr) };
    assert!(mismatches.is_empty(), "{mismatches:#?}");

    let st = r.link().store.stats.clone();
    metrics["resync_ms"] = json!(r.link().store.resync_times().iter().map(|d| d.as_secs_f64() * 1000.0).collect::<Vec<_>>());
    metrics["restart_first_model_ms"] = json!(r.link().store.time_to_first_model().map(|d| d.as_secs_f64() * 1000.0));
    metrics["peaks"] = json!({"reads_in_flight": st.peak_reads_in_flight, "dirty": st.peak_dirty, "overlays": st.peak_overlays, "backpressure": st.backpressure});
    metrics["store_stats"] = json!(format!("{st:#?}"));
    metrics["wire"] = json!(format!("{:?}", second.counters()));
    second.close();
    std::fs::write(ev.join("metrics.json"), serde_json::to_string_pretty(&metrics).unwrap()).unwrap();
    eprintln!("real-sync metrics: {}", serde_json::to_string_pretty(&metrics).unwrap());
    // Close: the engine has unsaved changes after the restart? Discard (a sandbox).
    r.run(Command::Quit);
    if r.rt.state.exit_prompt.is_some() {
        r.run(Command::ExitDiscard);
    }
    assert!(r.rt.state.quit_requested, "{}", r.rt.state.status);
}
