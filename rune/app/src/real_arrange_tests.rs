//! Q050-509 on the real engine (gated on `ZENE_ENGINE_BIN`; prints `DID NOT RUN` without it). One
//! engine at a time, in a sandbox (own HOME and TMPDIR, Dummy audio device): NO SOUND is played
//! anywhere; audition is asserted only through the engine's answer, and the composed arrangement is
//! proven by an OFFLINE render measured from its WAV file, never called audible.
//!
//! The headless UI drives a supervised engine from its default project, and a second connection
//! reads the engine's state independently after every step:
//! 1. the browser's rows equal `browser.query` answered on the second connection (first page, a
//!    search, the audio chip);
//! 2. a real instrument (`plugin.list`), real factory audio files and a MIDI clip are added through
//!    the UI (Enter and the drop path);
//! 3. every arrangement edit through the UI's own input - move, move to another sample track,
//!    resize, duplicate, split, mute, rename, delete - and moves over a neighbour under the trim,
//!    crossfade and free overlap modes (set as the user would, from another client); after each
//!    step the UI model equals `track.overview`, `clip.list`, `clip.get_state` and `note.list`
//!    with 0 differences, and no clip list was reread for any structural edit (counted);
//! 4. an undo walk and a redo walk, compared at every step; then undo past a `track.add` and redo,
//!    to see whether the engine's known redo defect shows (and that the UI says so if it does);
//! 5. the imported clip's waveform equals `sample.peaks` read independently, at two zoom levels;
//! 6. save, then a fresh engine opens the file and its state equals the UI model; an offline render
//!    of the arrangement is measured.
//!
//! Evidence under `$ZENE_ENGINE_EVIDENCE/real-arrange/` (default `~/.cache/zene-tmp/rune-509/evidence`):
//! `metrics.json` (drag-to-commit acks, frames to converge, requests per edit, peak requests and
//! bytes while zooming and scrolling, WAV statistics, the library's identity of what was added),
//! `steps.json` (each step's comparison), the protocol logs, `composed.mmpz` and `composed.wav`.

use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use rune::{Env, Key, KeyEvent, Mods, Runtime};
use serde_json::{Value, json};
use zene_link::render::render_check;
use zene_link::runtime::Sandbox;
use zene_link::store::model::EProject;
use zene_link::transport::default_transport;
use zene_link::{ConnOptions, Connection, EngineSpec, Session, SessionOptions};

use crate::command::Command;
use crate::engine::Engine;
use crate::library::LibKind;
use crate::model::*;
use crate::state::*;
use crate::ui;
use crate::zene::ZeneEngine;

const T: Duration = Duration::from_secs(60);
const FRAME: Duration = Duration::from_millis(16);

fn call(c: &Connection, cmd: &str, args: Value) -> Value {
    c.call(cmd, args.clone(), T).unwrap_or_else(|e| panic!("{cmd} {args}: {e}"))
}

fn num(id: &str) -> u32 {
    id.rsplit('-').next().and_then(|n| n.parse().ok()).unwrap_or(0)
}

/// Every difference between the UI model and the engine's state read on `c`.
fn compare(ui: &Project, c: &Connection) -> Vec<String> {
    let mut out = Vec::new();
    let ov = call(c, "track.overview", json!({}));
    let mut tracks: Vec<Value> = ov["tracks"].as_array().cloned().unwrap_or_default();
    tracks.sort_by_key(|t| t["index"].as_i64());
    let lanes: Vec<&Track> = ui.lanes().collect();
    if lanes.len() != tracks.len() {
        out.push(format!("lanes: ui {} engine {}", lanes.len(), tracks.len()));
    }
    for (u, e) in lanes.iter().zip(&tracks) {
        let want = (num(e["id"].as_str().unwrap_or("")), e["name"].as_str().unwrap_or(""), e["muted"].as_bool().unwrap_or(false));
        if (u.id, u.name.as_str(), u.mute) != want {
            out.push(format!("track: ui {:?} engine {want:?}", (u.id, &u.name, u.mute)));
        }
    }
    let mut n = 0;
    for t in &tracks {
        let tid = t["id"].as_str().unwrap_or("");
        let list = call(c, "clip.list", json!({"track": tid, "limit": 10000}));
        for cl in list["clips"].as_array().into_iter().flatten() {
            n += 1;
            let cid = cl["clip"].as_str().or(cl["id"].as_str()).unwrap_or("");
            let Some(u) = ui.clip(num(cid)) else {
                out.push(format!("clip {cid}: not in the UI"));
                continue;
            };
            let want = (num(tid), cl["start"].as_i64().unwrap_or(-1) * 10, cl["length"].as_i64().unwrap_or(-1) * 10, cl["name"].as_str().unwrap_or(""));
            if (u.track, u.start, u.len, u.name.as_str()) != want {
                out.push(format!("clip {cid}: ui {:?} engine {want:?}", (u.track, u.start, u.len, &u.name)));
            }
            let st = call(c, "clip.get_state", json!({"clip": cid}));
            if st["muted"].as_bool().unwrap_or(false) != u.muted {
                out.push(format!("clip {cid} muted: ui {} engine {}", u.muted, st["muted"]));
            }
            if cl["kind"] == "midi" {
                let nl = call(c, "note.list", json!({"clip": cid}));
                let en = nl["notes"].as_array().map_or(0, Vec::len);
                if en != u.notes().len() {
                    out.push(format!("clip {cid} notes: ui {} engine {en}", u.notes().len()));
                }
            }
        }
    }
    if n != ui.clips.len() {
        out.push(format!("clips: ui {} engine {n}", ui.clips.len()));
    }
    out
}

/// Tracks and their clips by name, comparable across engines (ids are not compared).
fn shape(p: &Project) -> Vec<(String, Vec<(i64, i64, String, bool, usize)>)> {
    p.lanes().map(|t| {
        let mut cs: Vec<(i64, i64, String, bool, usize)> = p.clips.iter().filter(|c| c.track == t.id).map(|c| (c.start, c.len, c.name.clone(), c.is_midi(), c.notes().len())).collect();
        cs.sort();
        (t.name.clone(), cs)
    }).collect()
}

struct Rig {
    rt: Runtime<App>,
    frames: u64,
}

/// A failed test leaves no engine running: the sandboxed engine is told to quit without saving.
struct QuitOnDrop(PathBuf);

impl Drop for QuitOnDrop {
    fn drop(&mut self) {
        if std::thread::panicking() {
            if let Ok(c) = Connection::open(&*default_transport(), &self.0, ConnOptions::default()) {
                let _ = c.call("control.quit", json!({"save": false}), Duration::from_secs(5));
            }
        }
    }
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
    /// Frames until nothing is in flight (edits, reads, the library, waveforms); returns how many.
    fn settle(&mut self) -> u64 {
        let f0 = self.frames;
        let t0 = Instant::now();
        let mut quiet = 0;
        while quiet < 3 {
            self.frame();
            quiet = if self.rt.state.engine.idle() { quiet + 1 } else { 0 };
            assert!(t0.elapsed() < T, "not settled: {:#?}", self.link().store.stats);
        }
        self.frames - f0
    }
    fn run(&mut self, c: Command) {
        self.rt.update(|s, _| s.run(c));
    }
    fn key(&mut self, k: Key, mods: Mods) {
        self.rt.key(KeyEvent { key: k, mods });
        self.frame();
    }
    fn ctrl(&mut self, c: char, shift: bool) {
        let mac = cfg!(target_os = "macos");
        self.key(Key::Command(c), Mods { cmd: true, ctrl: !mac, logo: mac, shift, ..Mods::default() });
    }
    fn at(&self, key: &str) -> (f32, f32) {
        self.rt.find(key).unwrap_or_else(|| panic!("no element {key}"))
    }
    fn drag(&mut self, from: (f32, f32), by: (f32, f32)) {
        self.rt.pointer_move(from.0, from.1);
        self.rt.pointer_down(from.0, from.1);
        for i in 1..=6 {
            let k = i as f32 / 6.0;
            self.rt.pointer_move(from.0 + by.0 * k, from.1 + by.1 * k);
            self.frame();
        }
        self.rt.pointer_up(from.0 + by.0, from.1 + by.1);
        self.frame();
    }
    fn ppt(&self) -> f32 {
        self.rt.state.px_per_tick() as f32
    }
    /// A point on clip `id`'s body a quarter of the way in (clear of its resize grip).
    fn grab(&self, id: ClipId) -> (f32, f32) {
        let s = &self.rt.state;
        let c = s.project.clip(id).unwrap();
        let lane = s.project.lane_index(c.track).unwrap_or(0) as f32;
        (s.lanes_rect[0] + s.tick_to_x((c.start + c.len / 4) as f64), s.lanes_rect[1] + lane * s.track_height() - s.scroll_y + s.track_height() / 2.0)
    }
    fn items(&self) -> Vec<crate::library::LibItem> {
        self.rt.state.engine.library().map(|l| l.items.clone()).unwrap_or_default()
    }
    /// Make `id` visible: scroll the lanes so its track is near the top and its start on screen.
    fn reveal(&mut self, id: ClipId) {
        let Some(c) = self.rt.state.project.clip(id).cloned() else { return };
        let lane = self.rt.state.project.lane_index(c.track).unwrap_or(0) as f32;
        self.rt.update(move |s, _| {
            let th = s.track_height();
            s.set_scroll_y(lane * th - th);
            s.set_scroll(c.start as f64 - TPB as f64);
        });
        self.frame();
        self.frame();
    }
}

fn pct(v: &[f64], p: f64) -> f64 {
    if v.is_empty() {
        return 0.0;
    }
    let mut v = v.to_vec();
    v.sort_by(|a, b| a.partial_cmp(b).unwrap());
    v[((v.len() - 1) as f64 * p).round() as usize]
}

#[test]
fn real_engine_browser_and_arrangement_composition_flow() {
    let Some(bin) = std::env::var_os("ZENE_ENGINE_BIN").map(PathBuf::from) else {
        eprintln!("DID NOT RUN real_engine_browser_and_arrangement_composition_flow: set ZENE_ENGINE_BIN (see rune/README.md)");
        return;
    };
    let base = std::env::var_os("ZENE_ENGINE_EVIDENCE").map(PathBuf::from).unwrap_or_else(|| std::env::temp_dir().join(format!("zene-rune-real-{}", std::process::id())));
    let ev = base.join("real-arrange");
    let _ = std::fs::remove_dir_all(&ev);
    std::fs::create_dir_all(&ev).unwrap();
    eprintln!("real-arrange: evidence in {}", ev.display());
    let sb = Sandbox::create(&ev.join("sandbox")).unwrap();
    let spec = |project: Option<&Path>| EngineSpec { config: Some(sb.config.clone()), env: sb.env.clone(), cwd: Some(sb.root.clone()), project: project.map(Path::to_path_buf), ..EngineSpec::new(&bin) };
    let rt_dir = |n: &str| PathBuf::from(format!("/tmp/zra-{}-{n}", std::process::id()));
    let o = |sub: &str| SessionOptions { runtime_dir: Some(rt_dir(sub)), log_dir: Some(ev.join(sub)), ready_timeout: T, spawn_timeout: T, ..Default::default() };
    let mut metrics = json!({});
    let mut steps: Vec<Value> = Vec::new();

    let e = ZeneEngine::start(Session::supervise(spec(None), o("ui")));
    let (model, engine) = e_model(e);
    let mut app = App::with(model, engine);
    app.zoom_fit();
    let mut rt = Runtime::new(app, ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
    rt.on_key = Some(crate::on_key);
    rt.poll = Some(crate::poll);
    let mut r = Rig { rt, frames: 0 };
    r.settle();
    let sock = r.link().session.socket_path();
    let _guard = QuitOnDrop(sock.clone());
    let second = Connection::open(&*default_transport(), &sock, ConnOptions::default()).unwrap();
    let check = |r: &mut Rig, what: &str, steps: &mut Vec<Value>| {
        let diff = compare(&r.rt.state.project, &second);
        steps.push(json!({"step": what, "differences": diff}));
        assert!(diff.is_empty(), "{what}: {diff:#?}");
    };
    metrics["roots"] = call(&second, "browser.roots", json!({}));
    metrics["sources"] = call(&second, "browser.sources", json!({}));

    // 1. The browser's rows are the engine's.
    let page = call(&second, "browser.query", json!({"limit": 50, "offset": 0}));
    let want: Vec<String> = page["items"].as_array().into_iter().flatten().filter_map(|i| i["path"].as_str().map(String::from)).collect();
    let got: Vec<String> = r.items().iter().filter_map(|i| i.path.clone()).collect();
    assert_eq!(got, want, "the first page");
    assert!(!got.is_empty(), "the sandboxed engine's library is empty: {}", page);
    let audio = r.items().into_iter().find(|i| i.kind == LibKind::Audio && i.problem.is_none()).or_else(|| {
        r.run(Command::LibKind(Some(LibKind::Audio)));
        r.settle();
        r.items().into_iter().find(|i| i.kind == LibKind::Audio && i.problem.is_none())
    }).expect("a readable audio file in the factory library");
    let term: String = audio.name.chars().take(4).collect::<String>().to_lowercase();
    r.run(Command::LibKind(None));
    r.run(Command::LibSearch(term.clone()));
    r.settle();
    let q = call(&second, "browser.query", json!({"text": term, "limit": 50, "offset": 0}));
    let want: Vec<String> = q["items"].as_array().into_iter().flatten().filter_map(|i| i["path"].as_str().map(String::from)).collect();
    assert_eq!(r.items().iter().filter_map(|i| i.path.clone()).collect::<Vec<_>>(), want, "the search {term:?}");
    r.run(Command::LibSearch(String::new()));
    r.run(Command::LibKind(Some(LibKind::Audio)));
    r.settle();
    let q = call(&second, "browser.query", json!({"kind": "audio", "limit": 50, "offset": 0}));
    let want: Vec<String> = q["items"].as_array().into_iter().flatten().filter_map(|i| i["path"].as_str().map(String::from)).collect();
    assert_eq!(r.items().iter().filter_map(|i| i.path.clone()).collect::<Vec<_>>(), want, "the audio chip");
    let audios: Vec<crate::library::LibItem> = r.items().into_iter().filter(|i| i.problem.is_none()).take(2).collect();
    assert!(audios.len() == 2, "two readable audio files");
    metrics["library_page"] = json!({"first_page": got.len(), "search": term, "audio_items": want.len()});

    // Audition: asserted only through the engine's answer (Dummy device: nothing is heard).
    r.rt.state.lib_sel = Some(audios[0].key.clone());
    r.run(Command::LibPreview);
    r.settle();
    let previewing = r.rt.state.engine.library().unwrap().previewing.clone();
    r.run(Command::LibStopPreview);
    r.settle();
    metrics["preview"] = json!({"path": audios[0].path, "engine_said_previewing": previewing, "after_stop": r.rt.state.engine.library().unwrap().previewing});
    assert_eq!(previewing.as_deref(), audios[0].path.as_deref(), "browser.preview answered for the file");

    // 2. Content: an instrument, two audio files on new tracks, one more onto the first, a MIDI clip.
    let resyncs0 = r.link().store.stats.full_resyncs;
    r.run(Command::LibKind(Some(LibKind::Instrument)));
    r.settle();
    let inst = r.items().into_iter().find(|i| i.problem.is_none() && i.name.to_lowercase().contains("tripleosc")).or_else(|| r.items().into_iter().find(|i| i.problem.is_none())).expect("a loadable instrument");
    r.rt.state.lib_sel = Some(inst.key.clone());
    r.run(Command::Deselect);
    r.run(Command::LibAddSelected);
    r.settle();
    check(&mut r, "add instrument", &mut steps);
    let inst_track = r.rt.state.project.lanes().filter(|t| t.kind == TrackKind::Instrument).last().unwrap().clone();
    r.run(Command::LibKind(Some(LibKind::Audio)));
    r.settle();
    let mut added = Vec::new();
    for it in &audios {
        r.rt.state.lib_sel = Some(it.key.clone());
        r.run(Command::Deselect);
        r.run(Command::LibAddSelected);
        r.settle();
        check(&mut r, &format!("add {}", it.name), &mut steps);
        added.push(json!({"name": it.name, "path": it.path, "duration_s": it.duration_s}));
    }
    let audio_lanes: Vec<Track> = r.rt.state.project.lanes().filter(|t| t.kind == TrackKind::Audio).cloned().collect();
    assert!(audio_lanes.len() >= 2, "two sample tracks");
    let (ta, tb) = (audio_lanes[audio_lanes.len() - 2].clone(), audio_lanes[audio_lanes.len() - 1].clone());
    // The same file again onto track A at bar 3 (the drop path's command).
    r.run(Command::LibAdd { key: audios[0].key.clone(), track: Some(ta.id), tick: 2 * BAR });
    r.settle();
    check(&mut r, "add onto a track", &mut steps);
    // MIDI: a MIDI file from the library if it has one, else a clip and notes made in the UI.
    r.run(Command::LibKind(Some(LibKind::Midi)));
    r.settle();
    let midi_file = r.items().into_iter().find(|i| i.problem.is_none());
    match &midi_file {
        Some(m) => {
            r.run(Command::SelectTrack(inst_track.id));
            r.rt.state.lib_sel = Some(m.key.clone());
            r.run(Command::LibAddSelected);
        }
        None => {
            r.run(Command::NewMidiClip { track: inst_track.id, tick: 0 });
            r.settle();
            let clip = r.rt.state.sel.clips().first().copied().unwrap();
            for (i, p) in [57u8, 60, 64, 67].iter().enumerate() {
                r.run(Command::AddNote { clip, start: i as i64 * TPB, len: TPB / 2, pitch: *p, vel: 100 });
            }
        }
    }
    r.settle();
    check(&mut r, "MIDI clip", &mut steps);
    metrics["added"] = json!({"instrument": inst.plugin, "instrument_name": inst.name, "audio": added, "midi_file": midi_file.as_ref().map(|m| m.path.clone())});

    // 3. Arrangement edits through the UI's input (counted from here: no clip list may be reread).
    let lists0 = r.link().store.stats.clip_list_reads;
    r.rt.update(|s, _| s.ppb = 96.0);
    r.frame();
    let mut ack_ms: Vec<f64> = Vec::new();
    let mut converge: Vec<u64> = Vec::new();
    let mut edit = |r: &mut Rig, what: &str, f: &dyn Fn(&mut Rig), steps: &mut Vec<Value>| {
        let sent0 = r.link().store.stats.edits_sent + r.link().store.stats.reads_sent;
        let calls_before = r.link().log.lock().unwrap().calls.len();
        f(r);
        // Replies that came while the gesture's own frames ran belong to it too.
        let early: Vec<f64> = r.link().log.lock().unwrap().calls.get(calls_before..).unwrap_or(&[]).iter().filter(|c| c.0.starts_with("clip.")).map(|c| c.1 as f64).collect();
        ack_ms.extend(early);
        let calls0 = r.link().log.lock().unwrap().calls.len();
        // settle() ends after 3 idle frames: those are not counted as converging.
        let frames = r.settle().saturating_sub(3);
        converge.push(frames);
        for (cmd, ms) in r.link().log.lock().unwrap().calls.get(calls0..).unwrap_or(&[]).iter() {
            if cmd.starts_with("clip.") {
                ack_ms.push(*ms as f64);
            }
        }
        let sent = r.link().store.stats.edits_sent + r.link().store.stats.reads_sent - sent0;
        steps.push(json!({"edit": what, "frames_to_converge": frames, "requests": sent}));
        let diff = compare(&r.rt.state.project, &second);
        steps.push(json!({"step": what, "differences": diff}));
        assert!(diff.is_empty(), "{what}: {diff:#?}");
    };
    let clip_a = r.rt.state.project.clips.iter().filter(|c| c.track == ta.id).min_by_key(|c| c.start).unwrap().id;
    r.reveal(clip_a);
    edit(&mut r, "resize (the right edge, longer)", &|r| {
        let (x, y) = r.at(&format!("clip-end-{clip_a}"));
        let to = 2 * TPB - r.rt.state.project.clip(clip_a).unwrap().len;
        r.drag((x - 2.0, y), (to as f32 * r.ppt() + 1.0, 0.0));
    }, &mut steps);
    r.reveal(clip_a);
    edit(&mut r, "move", &|r| {
        let from = r.grab(clip_a);
        r.drag(from, (TPB as f32 * r.ppt() + 2.0, 0.0));
    }, &mut steps);
    edit(&mut r, "move to the other sample track", &|r| {
        r.run(Command::SelectClip(clip_a, false));
        let dir = if r.rt.state.project.lane_index(tb.id) > r.rt.state.project.lane_index(ta.id) { 1 } else { -1 };
        r.run(Command::MoveClipLane(dir));
    }, &mut steps);
    assert_eq!(r.rt.state.project.clip(clip_a).map(|c| c.track), Some(tb.id), "the same clip id on track B");
    r.reveal(clip_a);
    edit(&mut r, "resize (the right edge, shorter)", &|r| {
        let (x, y) = r.at(&format!("clip-end-{clip_a}"));
        r.drag((x - 2.0, y), (-(TPB as f32) / 2.0 * r.ppt(), 0.0));
    }, &mut steps);
    edit(&mut r, "duplicate", &|r| {
        r.run(Command::SelectClip(clip_a, false));
        r.ctrl('d', false);
    }, &mut steps);
    let copy = r.rt.state.sel.clips().first().copied().unwrap();
    edit(&mut r, "split", &|r| {
        let c = r.rt.state.project.clip(copy).unwrap().clone();
        r.run(Command::SelectClip(copy, false));
        r.run(Command::Seek(c.start + c.len / 2 / TPB * TPB));
        r.settle();
        r.ctrl('e', false);
    }, &mut steps);
    edit(&mut r, "mute", &|r| {
        r.run(Command::SelectClip(copy, false));
        r.key(Key::Text("0".into()), Mods::default());
    }, &mut steps);
    edit(&mut r, "rename", &|r| {
        r.run(Command::SelectClip(copy, false));
        r.run(Command::Rename("composed half".into()));
    }, &mut steps);
    let right = r.rt.state.project.clips.iter().filter(|c| c.track == tb.id && c.id != clip_a && c.id != copy).max_by_key(|c| c.start).map(|c| c.id);
    if let Some(right) = right {
        edit(&mut r, "delete", &|r| {
            r.run(Command::SelectClip(right, false));
            r.key(Key::Delete, Mods::default());
        }, &mut steps);
    }
    // Over a neighbour under each overlap mode, set as the user would from another client.
    let mut overlap = Vec::new();
    for mode in ["trim", "crossfade", "free"] {
        call(&second, "arrangement.modes", json!({"overlap": mode}));
        let on_b: Vec<Clip> = r.rt.state.project.clips.iter().filter(|c| c.track == tb.id).cloned().collect();
        let (Some(mover), Some(target)) = (on_b.first(), on_b.get(1)) else { break };
        let mid = mover.id;
        let geo = |p: &Project| -> Vec<(ClipId, i64, i64)> { let mut v: Vec<_> = p.clips.iter().filter(|c| c.track == tb.id).map(|c| (c.id, c.start / 10, c.len / 10)).collect(); v.sort(); v };
        let before = geo(&r.rt.state.project);
        let to = target.start + target.len / 4 / TPB * TPB;
        edit(&mut r, &format!("move over a neighbour ({mode})"), &|r| r.run(Command::MoveClip { id: mid, start: to, track: tb.id }), &mut steps);
        overlap.push(json!({"mode": mode, "moved": mid, "to_engine_ticks": to / 10, "track_b_before_engine_ticks": before, "after": geo(&r.rt.state.project)}));
    }
    call(&second, "arrangement.modes", json!({"overlap": "trim"}));
    let st = r.link().store.stats.clone();
    metrics["structural"] = json!({"clip_list_reads": st.clip_list_reads - lists0, "full_resyncs": st.full_resyncs - resyncs0, "from_changes": st.structural_from_changes, "rereads": st.structural_rereads, "clip_state_reads": st.clip_state_reads, "echoes_skipped": st.echoes_skipped});
    assert_eq!(st.full_resyncs, resyncs0, "no resync during the session");
    assert_eq!(st.clip_list_reads, lists0, "no clip list was reread for a structural edit: {st:#?}");
    metrics["overlap"] = json!(overlap);
    metrics["drag_to_commit_ack_ms"] = json!({"n": ack_ms.len(), "p50": pct(&ack_ms, 0.5), "p95": pct(&ack_ms, 0.95), "max": pct(&ack_ms, 1.0)});
    metrics["frames_to_converge"] = json!({"what": "60 Hz frames from the end of the gesture until nothing was in flight", "p50": pct(&converge.iter().map(|v| *v as f64).collect::<Vec<_>>(), 0.5), "max": converge.iter().max()});
    let reqs: Vec<f64> = steps.iter().filter_map(|s| s["requests"].as_f64()).collect();
    metrics["requests_per_edit"] = json!({"what": "store edits and reads sent per edit step (the edit, its follow-ups, targeted clip-state and note reads)", "p50": pct(&reqs, 0.5), "max": pct(&reqs, 1.0)});

    // 4. Undo and redo walks over the edit steps (not the adds), compared at every step.
    let edits_steps = r.rt.state.undo.len().saturating_sub(5);
    for i in 0..edits_steps {
        r.ctrl('z', false);
        r.settle();
        check(&mut r, &format!("undo {i}"), &mut steps);
    }
    for i in 0..edits_steps {
        r.ctrl('z', true);
        r.settle();
        check(&mut r, &format!("redo {i}"), &mut steps);
    }
    metrics["undo_walk"] = json!({"steps": edits_steps, "undo_requests": r.link().history.journal_requests});

    // 5. The imported clip's waveform equals the engine's peaks read independently, at two zooms.
    let wave_clip = r.rt.state.project.clips.iter().find(|c| c.track == ta.id && !c.is_midi()).map(|c| c.id).or(Some(clip_a)).unwrap();
    let mut waves = Vec::new();
    let w0 = r.link().waves.requests;
    let b0 = r.link().waves.bytes;
    for zoom in [1.0f32, 4.0] {
        r.rt.update(move |s, _| s.zoom_about(zoom, 0.0));
        r.reveal(wave_clip);
        r.settle();
        let c = r.rt.state.project.clip(wave_clip).unwrap().clone();
        let b = wave_buckets((c.len as f64 * r.rt.state.px_per_tick()) as f32);
        let w = r.rt.state.engine.wave(c.id, b).expect("a waveform");
        // The same request read independently: the clip, its own source frames, the same buckets.
        let v = call(&second, "sample.peaks", json!({"clip": format!("clip-{}", c.id), "buckets": w.buckets(), "start_frame": w.frames.0, "end_frame": w.frames.1}));
        let vals = zene_link::b64::decode_f32le(v["base64"].as_str().unwrap_or("")).unwrap_or_default();
        assert_eq!(w.vals.as_ref(), vals.as_slice(), "zoom x{zoom}: the drawn peaks are the engine's");
        waves.push(json!({"zoom": zoom, "buckets": w.buckets(), "source_frames": [w.frames.0, w.frames.1], "rel_start_ui_ticks": w.rel_start, "ui_ticks_per_bucket": w.ticks_per_bucket, "clip_len_ui_ticks": c.len}));
    }
    // Scroll through the arrangement: requests stay bounded.
    for k in 0..20 {
        r.rt.update(move |s, _| s.set_scroll((k * BAR / 2) as f64));
        r.frame();
    }
    r.settle();
    metrics["waveform"] = json!({"zooms": waves, "requests_zoom_and_scroll": r.link().waves.requests - w0, "bytes": r.link().waves.bytes - b0, "building_answers": r.link().waves.building_answers, "cached": r.link().waves.len()});

    // 6. Save, render offline, reopen in a fresh engine.
    let song = ev.join("composed.mmpz");
    call(&second, "project.save", json!({"path": song}));
    let end = r.rt.state.project.clips.iter().map(|c| c.end()).max().unwrap_or(BAR) / 10;
    let wav = ev.join("composed.wav");
    let rc = render_check(&sock, &wav, Some((0, end)), Duration::from_secs(600)).expect("an offline render");
    metrics["render"] = rc.to_json();
    assert!(rc.stats.non_silent_windows > 0, "the composed arrangement renders non-silent (offline; not an audible check): {:?}", rc.stats);
    let ui_shape = shape(&r.rt.state.project);
    {
        let mut s2 = Session::supervise(spec(Some(&song)), o("reopen"));
        s2.wait_ready(T).unwrap();
        let p = EProject::read_blocking(s2.connection().unwrap(), T).unwrap();
        let (reopened, _) = crate::zene_view::project(&p, LOCAL_BASE_FOR_TEST);
        assert_eq!(shape(&reopened), ui_shape, "the reopened project equals the UI model");
        let _ = s2.stop_if_clean();
    }

    metrics["store_stats"] = json!(format!("{:#?}", r.link().store.stats));
    metrics["library_requests"] = json!({"requests": r.link().library.requests, "stale_dropped": r.link().library.stale_dropped, "art_bytes": r.link().library.art_bytes});
    std::fs::write(ev.join("steps.json"), serde_json::to_string_pretty(&steps).unwrap()).unwrap();
    std::fs::write(ev.join("metrics.json"), serde_json::to_string_pretty(&metrics).unwrap()).unwrap();
    eprintln!("real-arrange metrics: {}", serde_json::to_string_pretty(&metrics).unwrap());
    second.close();
    r.run(Command::Quit);
    if r.rt.state.exit_prompt.is_some() {
        r.run(Command::ExitDiscard);
    }
    assert!(r.rt.state.quit_requested, "{}", r.rt.state.status);
}

const LOCAL_BASE_FOR_TEST: u32 = crate::zene::LOCAL_BASE;

/// The first model a started engine handed over, and the engine (boxed for the app).
fn e_model(mut e: ZeneEngine) -> (Project, Box<dyn Engine>) {
    let model = e.take_reload().expect("the first model within the start-up wait");
    (model, Box::new(e))
}

/// The engine's known redo defect (recorded before this unit): a redo of `track.add` re-creates the
/// track under a new id, and the redo of a clip edit on it then answers `redone: true` and changes
/// nothing. Through the UI: add an instrument track, a clip on it, move the clip; undo all three,
/// redo all three; the UI must say so if a redo changed nothing, and show the engine's state.
#[test]
fn real_engine_an_empty_redo_after_a_track_add_is_said() {
    let Some(bin) = std::env::var_os("ZENE_ENGINE_BIN").map(PathBuf::from) else {
        eprintln!("DID NOT RUN real_engine_an_empty_redo_after_a_track_add_is_said: set ZENE_ENGINE_BIN (see rune/README.md)");
        return;
    };
    let base = std::env::var_os("ZENE_ENGINE_EVIDENCE").map(PathBuf::from).unwrap_or_else(|| std::env::temp_dir().join(format!("zene-rune-real-{}", std::process::id())));
    let ev = base.join("real-redo");
    let _ = std::fs::remove_dir_all(&ev);
    std::fs::create_dir_all(&ev).unwrap();
    let sb = Sandbox::create(&ev.join("sandbox")).unwrap();
    let spec = EngineSpec { config: Some(sb.config.clone()), env: sb.env.clone(), cwd: Some(sb.root.clone()), ..EngineSpec::new(&bin) };
    let o = SessionOptions { runtime_dir: Some(PathBuf::from(format!("/tmp/zrr-{}", std::process::id()))), log_dir: Some(ev.join("ui")), ready_timeout: T, spawn_timeout: T, ..Default::default() };
    let (model, engine) = e_model(ZeneEngine::start(Session::supervise(spec, o)));
    let mut app = App::with(model, engine);
    app.zoom_fit();
    let mut rt = Runtime::new(app, ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
    rt.on_key = Some(crate::on_key);
    rt.poll = Some(crate::poll);
    let mut r = Rig { rt, frames: 0 };
    r.settle();
    let sock = r.link().session.socket_path();
    let _guard = QuitOnDrop(sock.clone());
    let second = Connection::open(&*default_transport(), &sock, ConnOptions::default()).unwrap();
    // An instrument track (the engine's track.add), a MIDI clip on it, a move of that clip.
    r.run(Command::LibKind(Some(LibKind::Instrument)));
    r.settle();
    let inst = r.items().into_iter().find(|i| i.problem.is_none() && i.name.to_lowercase().contains("tripleosc")).expect("TripleOscillator");
    r.rt.state.lib_sel = Some(inst.key.clone());
    r.run(Command::LibAddSelected);
    r.settle();
    let track = r.rt.state.project.lanes().filter(|t| t.kind == TrackKind::Instrument).last().unwrap().id;
    r.run(Command::NewMidiClip { track, tick: 0 });
    r.settle();
    let clip = r.rt.state.project.clips.iter().find(|c| c.track == track).unwrap().id;
    r.run(Command::MoveClip { id: clip, start: BAR, track });
    r.settle();
    let mut log = Vec::new();
    for _ in 0..3 {
        r.ctrl('z', false);
        r.settle();
        log.push(format!("undo: {}", r.rt.state.status));
    }
    for _ in 0..3 {
        r.ctrl('z', true);
        r.settle();
        log.push(format!("redo: {}", r.rt.state.status));
    }
    let empty = r.link().store.stats.empty_redos;
    let diff = compare(&r.rt.state.project, &second);
    let tracks = call(&second, "track.overview", json!({}));
    let out = json!({"journal": log, "empty_redos_detected": empty, "differences_after": diff, "engine_tracks": tracks["tracks"], "status": r.rt.state.status});
    std::fs::write(ev.join("metrics.json"), serde_json::to_string_pretty(&out).unwrap()).unwrap();
    eprintln!("real-redo: {}", serde_json::to_string_pretty(&out).unwrap());
    assert!(diff.is_empty(), "the UI shows the engine's state whatever the redo did: {diff:#?}");
    if empty > 0 {
        assert!(log.iter().any(|l| l.contains("no clip changed")), "an empty redo is said: {log:#?}");
    }
    second.close();
    r.run(Command::Quit);
    if r.rt.state.exit_prompt.is_some() {
        r.run(Command::ExitDiscard);
    }
}
