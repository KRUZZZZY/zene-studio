//! Phase 0 U8 (Q050-509): what a clip drag costs the UI per frame at representative project sizes,
//! headless (Rune's runtime without GPU work), on the demo model (the view's cost; the engine link
//! holds clip geometry during a drag and sends nothing, `arrange_tests.rs`). The target is a drag
//! frame p95 under 8 ms at 200 lanes / 2,000 clips. The numbers depend on the build profile and the
//! machine: run with `cargo test --profile perf perf_` for the release figure; `ZENE_PERF_OUT=FILE`
//! writes them as JSON. The assertion here is only a coarse guard against a gross regression.

use std::time::Instant;

use rune::{Env, Runtime};

use crate::demo::{self, Flavor};
use crate::engine::SimEngine;
use crate::model::*;
use crate::state::*;
use crate::ui;

/// `lanes` lanes (alternately audio and instrument), `clips` clips spread over them, one bar each.
pub fn big_project(lanes: usize, clips: usize) -> Project {
    let mut tracks = Vec::new();
    for i in 0..lanes {
        let audio = i % 2 == 0;
        tracks.push(Track { id: i as u32 + 1, name: format!("Lane {i:03}"), kind: if audio { TrackKind::Audio } else { TrackKind::Instrument }, color: i % 8, volume_db: 0.0, pan: 0.0, mute: false, solo: false, output: None, source: String::new(), strip: true });
    }
    tracks.push(Track { id: 100_000, name: "Master".into(), kind: TrackKind::Master, color: 7, volume_db: 0.0, pan: 0.0, mute: false, solo: false, output: None, source: String::new(), strip: true });
    let per = clips.div_ceil(lanes);
    let mut out = Vec::new();
    let mut next = 200_000u32;
    for c in 0..clips {
        let lane = c / per;
        let t = &tracks[lane.min(lanes - 1)];
        let start = (c % per) as i64 * BAR;
        let kind = if t.kind == TrackKind::Audio {
            ClipKind::Audio { peaks: demo::synth_peaks(Flavor::Kit, 4, c as u32), offset: 0 }
        } else {
            let notes = (0..8).map(|n| { next += 1; Note { id: next, start: n * TPB / 2, len: TPB / 4, pitch: 48 + (n as u8 * 3) % 24, vel: 100 } }).collect();
            ClipKind::Midi { notes }
        };
        out.push(Clip { id: c as u32 + 1000, track: t.id, start, len: BAR, name: format!("c{c}"), gain_db: 0.0, muted: false, kind });
    }
    let length = (per as i64 + 1) * BAR;
    Project { name: format!("{lanes} lanes"), tempo: 120.0, loop_region: Some(LoopRegion::DEFAULT), tracks, clips: out, length, next_id: next + 1 }
}

fn pct(v: &mut [f64], p: f64) -> f64 {
    v.sort_by(|a, b| a.partial_cmp(b).unwrap());
    v[((v.len() - 1) as f64 * p).round() as usize]
}

/// Frame times (ms) of a 120-frame drag of the first visible clip, and of idle frames. `dock`:
/// the mixer dock is shown (as by default); without it the figure is the arrangement's own.
pub fn drag_frames(lanes: usize, clips: usize, dock: bool) -> serde_json::Value {
    let p = big_project(lanes, clips);
    let mut app = App::with(p, Box::new(SimEngine::new(120.0)));
    app.show_dock = dock;
    let mut rt = Runtime::new(app, ui::view, (1366.0, 768.0), Env { system_dark: true, scale: 1.0 });
    rt.on_key = Some(crate::on_key);
    rt.poll = Some(crate::poll);
    for _ in 0..4 {
        rt.frame(1.0 / 60.0);
    }
    let id = rt.state.project.clips[0].id;
    let (x, y) = rt.find(&format!("clip-{id}")).expect("the first clip is on screen");
    let mut idle = Vec::new();
    for _ in 0..30 {
        let t0 = Instant::now();
        rt.frame(1.0 / 60.0);
        idle.push(t0.elapsed().as_secs_f64() * 1000.0);
    }
    rt.pointer_move(x, y);
    rt.pointer_down(x, y);
    let mut drag = Vec::new();
    for i in 1..=120 {
        rt.pointer_move(x + i as f32 * 1.7, y + if i > 60 { 30.0 } else { 0.0 });
        let t0 = Instant::now();
        rt.frame(1.0 / 60.0);
        drag.push(t0.elapsed().as_secs_f64() * 1000.0);
    }
    rt.pointer_up(x + 204.0, y + 30.0);
    rt.frame(1.0 / 60.0);
    assert_eq!(rt.state.undo.len(), 1, "the drag was one step");
    let (mut d1, mut d2, mut i1) = (drag.clone(), drag.clone(), idle.clone());
    serde_json::json!({"lanes": lanes, "clips": clips, "mixer_dock_shown": dock, "drag_frames": drag.len(), "drag_p50_ms": pct(&mut d1, 0.5), "drag_p95_ms": pct(&mut d2, 0.95),
        "drag_max_ms": drag.iter().cloned().fold(0.0, f64::max), "idle_p50_ms": pct(&mut i1, 0.5), "profile": if cfg!(debug_assertions) { "debug" } else { "release" }})
}

#[test]
fn perf_arrangement_drag_frames_at_representative_sizes() {
    let small = drag_frames(40, 320, true);
    let large = drag_frames(200, 2000, true);
    let large_no_dock = drag_frames(200, 2000, false);
    eprintln!("U8 drag frames: {small}\nU8 drag frames: {large}\nU8 drag frames: {large_no_dock}");
    if let Ok(out) = std::env::var("ZENE_PERF_OUT") {
        std::fs::write(out, serde_json::to_string_pretty(&serde_json::json!({"small": small, "large": large, "large_mixer_dock_hidden": large_no_dock})).unwrap()).unwrap();
    }
    // A coarse guard only (debug builds on a loaded machine); the measured figures are reported.
    assert!(large["drag_p95_ms"].as_f64().unwrap() < 500.0, "{large}");
}
