//! Real waveforms on the fake engine (Q050-509): each visible audio clip draws the engine's own
//! peaks at the detail its width needs (equal to an independent `sample.peaks` read at two zoom
//! levels), a placeholder (never demo art) until they come, a `building` answer asked again, and
//! the requests bounded.

#[cfg(not(unix))]
#[test]
fn waveform_ui_tests_skipped_on_this_platform() {
    eprintln!("SKIPPED: the waveform UI tests need the unix-socket transport; Windows is Q050-524");
}

#[cfg(unix)]
mod unix {
    use std::time::Duration;

    use serde_json::json;
    use zene_link::transport::default_transport;
    use zene_link::{ConnOptions, Connection};

    use crate::arrange_tests::unix::{Rig, arrangement, collect};
    use crate::command::Command;
    use crate::model::*;

    /// The engine's peaks for a clip read on a second connection, as min/max pairs.
    fn independent(r: &Rig, clip: ClipId, buckets: u32) -> Vec<f32> {
        let c = Connection::open(&*default_transport(), &r.fe.socket, ConnOptions::default()).unwrap();
        let v = c.call("sample.peaks", json!({"clip": format!("clip-{clip}"), "buckets": buckets}), Duration::from_secs(5)).unwrap();
        c.close();
        zene_link::b64::decode_f32le(v["base64"].as_str().unwrap()).unwrap()
    }

    #[test]
    fn audio_clips_draw_the_engines_peaks_at_the_detail_their_width_needs() {
        let mut r = Rig::new(arrangement());
        r.settle();
        r.frames(10);
        let a = r.clip_at("A", 0);
        let px = (a.len as f64 * r.rt.state.px_per_tick()) as f32;
        let b = wave_buckets(px);
        let w = r.rt.state.engine.wave(a.id, b).expect("the engine's waveform");
        assert_eq!(w.vals.as_ref(), independent(&r, a.id, b).as_slice(), "equal to sample.peaks read independently");
        assert!(w.rel_start.abs() < 1e-6, "an untrimmed clip's audio starts at its start");
        // Zoomed in four times: finer peaks are asked for and drawn.
        r.rt.update(|s, _| s.zoom_about(4.0, 0.0));
        r.settle();
        r.frames(10);
        let px2 = (a.len as f64 * r.rt.state.px_per_tick()) as f32;
        let b2 = wave_buckets(px2);
        assert!(b2 > b, "{b2} > {b}");
        let w2 = r.rt.state.engine.wave(a.id, b2).unwrap();
        assert_eq!(w2.buckets() as u32, b2);
        assert_eq!(w2.vals.as_ref(), independent(&r, a.id, b2).as_slice());
        // A trimmed clip asks again (its geometry changed); the old answer is not drawn for it.
        r.run(Command::SelectClip(a.id, false));
        r.fe.apply("clip.trim", json!({"clip": format!("clip-{}", a.id), "start": 48})).unwrap();
        r.settle();
        r.frames(10);
        let a2 = r.rt.state.project.clip(a.id).unwrap().clone();
        let w3 = r.rt.state.engine.wave(a.id, wave_buckets((a2.len as f64 * r.rt.state.px_per_tick()) as f32)).unwrap();
        assert_eq!(w3.vals.as_ref(), independent(&r, a.id, w3.buckets() as u32).as_slice());
        let reqs = r.link().waves.requests;
        assert!(reqs <= 12, "bounded: {reqs} sample.peaks requests for 3 clips at 2 zooms and a trim");
        assert_eq!(r.fe.count("browser.peaks"), 0);
    }

    #[test]
    fn a_placeholder_shows_until_the_peaks_come_and_building_is_asked_again() {
        let mut r = Rig::new(arrangement());
        r.settle();
        // Clips that arrive while the engine's peaks answers are held back.
        r.fe.hold_replies(Some("sample.peaks"));
        let b = format!("trk-{}", r.track("B").id);
        r.fe.apply("clip.import_file", json!({"path": "/fake/user-samples/Long Take.wav", "track": b, "position": 0})).unwrap();
        r.fe.apply("clip.import_file", json!({"path": "/fake/factory-samples/Snare Hit.wav", "track": format!("trk-{}", r.track("A").id), "position": 4 * 192})).unwrap();
        r.settle();
        r.frames(4);
        let a = r.clip_at("A", 4 * BAR);
        assert!(r.rt.state.engine.wave(a.id, 8).is_none());
        let tree = r.rt.accessibility_json();
        let mut nodes = Vec::new();
        collect(&tree, &mut nodes);
        assert!(nodes.iter().any(|n| n["name"].as_str().is_some_and(|s| s.contains("Reading waveform"))), "an honest placeholder, not demo art");
        r.fe.release_replies();
        for _ in 0..40 {
            r.frames(2);
        }
        let long = r.clip_at("B", 0);
        assert!(r.rt.state.engine.wave(long.id, 8).is_some(), "the long take's peaks, after the engine finished building them");
        assert!(r.link().waves.building_answers >= 1);
        assert!(r.rt.state.engine.wave(a.id, 8).is_some());
    }
}
