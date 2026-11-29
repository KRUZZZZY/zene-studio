//! Render and export through the UI (Q050-513), headless, against the in-process fake engine: the
//! question (formats, ranges, the engine's presets, the destination checks, the replace question),
//! a render in the background while edits and frames go on, the engine's task seen running and a
//! cancel through it, refusals and false successes never shown as success, a silent render said,
//! the render preset as a named engine undo step, and the demo saying it cannot render. The
//! real-engine version is `real_export_tests.rs`.

#[cfg(not(unix))]
#[test]
fn export_ui_tests_skipped_on_this_platform() {
    eprintln!("SKIPPED: the render UI tests need the unix-socket transport; Windows is Q050-524");
}

#[test]
fn the_demo_says_it_cannot_render() {
    let mut app = crate::state::App::new();
    app.run(crate::command::Command::Export(crate::export::ExportCmd::Open));
    assert!(app.export.dialog.is_none(), "no question without an engine");
    assert!(app.status.contains("Rendering needs the engine"), "{}", app.status);
    assert!(crate::command::parse("render.range 2 5").is_ok() && crate::command::parse("render.range 2").is_err());
}

#[cfg(unix)]
mod unix {
    use std::path::PathBuf;
    use std::time::{Duration, Instant};

    use zene_link::fake::render::Lie;

    use crate::arrange_tests::unix::{Rig, arrangement};
    use crate::command::Command;
    use crate::export::{ExportCmd, RangeChoice};

    fn ex(r: &mut Rig, c: ExportCmd) {
        r.run(Command::Export(c));
    }

    fn rig() -> (Rig, PathBuf) {
        let mut r = Rig::new(arrangement());
        r.settle();
        let d = std::env::temp_dir().join(format!("zene-export-ui-{}-{}", std::process::id(), r.fe.socket.parent().unwrap().file_name().unwrap().to_string_lossy()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        (r, d)
    }

    /// Every name and value in the accessibility subtree keyed `key`, joined ("" when absent).
    fn text(r: &Rig, key: &str) -> String {
        fn find<'a>(v: &'a serde_json::Value, key: &str) -> Option<&'a serde_json::Value> {
            if v.get("key").and_then(|k| k.as_str()) == Some(key) {
                return Some(v);
            }
            match v {
                serde_json::Value::Object(m) => m.values().find_map(|c| find(c, key)),
                serde_json::Value::Array(a) => a.iter().find_map(|c| find(c, key)),
                _ => None,
            }
        }
        fn words(v: &serde_json::Value, out: &mut Vec<String>) {
            match v {
                serde_json::Value::Object(m) => {
                    for k in ["name", "value"] {
                        if let Some(s) = m.get(k).and_then(|x| x.as_str()) {
                            out.push(s.to_string());
                        }
                    }
                    for (k, c) in m {
                        if k != "name" && k != "value" {
                            words(c, out);
                        }
                    }
                }
                serde_json::Value::Array(a) => a.iter().for_each(|c| words(c, out)),
                _ => {}
            }
        }
        let tree = r.rt.accessibility_json();
        let mut out = Vec::new();
        if let Some(n) = find(&tree, key) {
            words(n, &mut out);
        }
        out.join(" ")
    }
    fn shown(r: &Rig, key: &str) -> bool {
        r.rt.find(key).is_some()
    }

    /// Frames until the render card shows an outcome; returns the outcome line.
    fn until_done(r: &mut Rig) -> String {
        let t0 = Instant::now();
        loop {
            r.frames(1);
            if r.link().render.job.is_none() && r.link().render.last.is_some() {
                r.frames(2);
                return text(r, "render-outcome");
            }
            assert!(t0.elapsed() < Duration::from_secs(15), "the render never ended; status {}", r.rt.state.status);
        }
    }

    /// Open the question and wait until its settings are read (the link is busy until they are:
    /// `Renderer::reading`), then type the file.
    fn open(r: &mut Rig, path: &std::path::Path) {
        ex(r, ExportCmd::Open);
        r.settle();
        ex(r, ExportCmd::Path(path.display().to_string()));
    }

    #[test]
    fn a_render_runs_in_the_background_and_its_file_is_checked() {
        let (mut r, d) = rig();
        r.fe.renders().set_delay(Duration::from_millis(700));
        open(&mut r, &d.join("song.wav"));
        assert!(shown(&r, "render-dialog"));
        // The engine's settings and presets; the fake has no command registry, so the usual formats are offered and said to be.
        assert!(text(&r, "render-settings").contains("44.1 kHz, 16-bit, joint stereo (the engine's defaults)"), "{}", text(&r, "render-settings"));
        assert!(shown(&r, "render-preset-0") && shown(&r, "render-format-flac"));
        assert!(text(&r, "render-expected").contains("8.00 s: the song to the bar after its last clip: 4 bars at 120 bpm"), "{}", text(&r, "render-expected"));
        ex(&mut r, ExportCmd::Start);
        r.frames(1);
        assert!(r.rt.state.export.dialog.is_none() && shown(&r, "render-card"), "the question closes; the card shows the render");
        // While the engine renders: an edit goes out and is answered, and frames keep coming.
        let keys = r.track("Keys").id;
        r.run(Command::SelectTrack(keys));
        r.run(Command::Rename("Keys renamed".into()));
        let t0 = Instant::now();
        let (mut frames, mut slowest, mut saw_task) = (0, Duration::ZERO, false);
        while r.link().render.job.as_ref().is_some_and(|j| !j.finished()) {
            let f0 = Instant::now();
            r.frames(1);
            slowest = slowest.max(f0.elapsed());
            frames += 1;
            saw_task |= text(&r, "render-phase").contains("the engine's task") && text(&r, "render-phase").contains("is running");
            assert!(t0.elapsed() < Duration::from_secs(10));
        }
        assert!(saw_task, "the card showed the engine's task running");
        assert!(text(&r, "render-phase").is_empty() || text(&r, "render-phase").contains("no percentage") || r.link().render.job.is_none());
        assert!(frames >= 20 && slowest < Duration::from_millis(100), "{frames} frames, slowest {slowest:?}");
        assert!(r.fe.project().tracks.iter().any(|t| t.name == "Keys renamed"), "the rename reached the engine during the render");
        let outcome = until_done(&mut r);
        assert!(outcome.contains("Rendered and checked: Render song.wav"), "{outcome}");
        assert!(text(&r, "render-facts").contains("WAV, 44100 Hz, 2 channels") && text(&r, "render-facts").contains("Length 8.000 s"), "{}", text(&r, "render-facts"));
        assert!(text(&r, "render-sound").contains("peak"), "{}", text(&r, "render-sound"));
        assert!(r.rt.state.status.starts_with("Rendered song.wav: WAV, 8.00 s"), "{}", r.rt.state.status);
        assert_eq!(r.fe.count("render.render"), 1);
        // A second render of the same file asks first, by name; Cancel writes nothing.
        open(&mut r, &d.join("song.wav"));
        ex(&mut r, ExportCmd::Start);
        r.frames(2);
        assert!(text(&r, "render-overwrite").contains("song.wav already exists"), "{}", text(&r, "render-overwrite"));
        ex(&mut r, ExportCmd::CloseDialog);
        r.frames(2);
        assert_eq!(r.fe.count("render.render"), 1, "nothing was rendered");
        // Replace, a bars range (bar 3 only: no notes there) that renders silence, said as such.
        open(&mut r, &d.join("song.wav"));
        ex(&mut r, ExportCmd::Bars("3".into(), "3".into()));
        ex(&mut r, ExportCmd::Start);
        ex(&mut r, ExportCmd::ConfirmOverwrite);
        let outcome = until_done(&mut r);
        assert!(outcome.contains("Rendered, but silent"), "{outcome}");
        assert!(text(&r, "render-facts").contains("Length 2.000 s (expected 2.000 s: 1 bars at 120 bpm)"), "{}", text(&r, "render-facts"));
        assert!(r.rt.state.status.contains("SILENT"));
        ex(&mut r, ExportCmd::HideCard);
        r.frames(2);
        assert!(!shown(&r, "render-card"));
    }

    /// The question's settings come from reads it starts (`control.commands_list` once per connection,
    /// `export.preset_list`): until they are answered the link is busy, so a settle waits for them.
    /// Hosted runners (2-4 cores) answered later than the three frames `open` used to wait, and the
    /// first test saw "Reading the engine's render settings..." (runs on f349fe4d4e, ubuntu and macOS).
    #[test]
    fn the_questions_settings_reads_keep_the_link_busy_until_answered() {
        let (mut r, d) = rig();
        r.fe.hold_replies(Some("export.preset_list"));
        ex(&mut r, ExportCmd::Open);
        r.frames(5);
        assert!(text(&r, "render-settings").contains("Reading the engine's render settings"), "{}", text(&r, "render-settings"));
        assert!(r.link().busy(), "an unanswered settings read is work in flight");
        r.fe.release_replies();
        r.settle();
        assert!(text(&r, "render-settings").contains("44.1 kHz, 16-bit, joint stereo (the engine's defaults)"), "{}", text(&r, "render-settings"));
        ex(&mut r, ExportCmd::Path(d.join("held.wav").display().to_string()));
    }

    #[test]
    fn destinations_and_ranges_are_refused_before_anything_is_sent() {
        let (mut r, d) = rig();
        for (path, words) in [("song.wav".to_string(), "not a full path"), (d.join("missing/x.wav").display().to_string(), "does not exist"), (d.join("x.wav").display().to_string(), "the format is FLAC")] {
            open(&mut r, std::path::Path::new(&path));
            if words.contains("FLAC") {
                // The path ends in .wav and stays so: the format changes only a matching extension.
                ex(&mut r, ExportCmd::Format("flac".into()));
                ex(&mut r, ExportCmd::Path(path.clone()));
            }
            ex(&mut r, ExportCmd::Start);
            r.frames(2);
            assert!(text(&r, "render-problem").contains(words), "{path}: {}", text(&r, "render-problem"));
            ex(&mut r, ExportCmd::CloseDialog);
        }
        open(&mut r, &d.join("x"));
        ex(&mut r, ExportCmd::Bars("4".into(), "2".into()));
        ex(&mut r, ExportCmd::Start);
        r.frames(2);
        assert!(text(&r, "render-problem").contains("is before From"), "{}", text(&r, "render-problem"));
        // Changing the format moves a matching extension with it.
        ex(&mut r, ExportCmd::Path(d.join("y.wav").display().to_string()));
        ex(&mut r, ExportCmd::Format("ogg".into()));
        assert!(r.rt.state.export.dialog.as_ref().unwrap().path.text.ends_with("y.ogg"));
        assert_eq!(r.rt.state.export.dialog.as_ref().unwrap().range, RangeChoice::Bars);
        assert_eq!(r.fe.count("render.render"), 0, "nothing reached the engine");
    }

    #[test]
    fn cancel_refusal_and_false_success_are_shown_as_what_they_are() {
        let (mut r, d) = rig();
        // Cancel through the engine's task; the old file stays.
        let keep = d.join("keep.wav");
        std::fs::write(&keep, b"previous").unwrap();
        r.fe.renders().set_delay(Duration::from_secs(10));
        open(&mut r, &keep);
        ex(&mut r, ExportCmd::Start);
        ex(&mut r, ExportCmd::ConfirmOverwrite);
        let t0 = Instant::now();
        while r.link().render.job.as_ref().is_none_or(|j| j.task.is_none()) {
            r.frames(1);
            assert!(t0.elapsed() < Duration::from_secs(5));
        }
        ex(&mut r, ExportCmd::Cancel);
        r.frames(1);
        assert!(text(&r, "render-card").contains("Cancelling") || r.link().render.job.is_none(), "{}", text(&r, "render-card"));
        let outcome = until_done(&mut r);
        assert!(outcome.contains("Render cancelled"), "{outcome}");
        assert!(text(&r, "render-why").contains("cancelled from the task list"));
        assert_eq!(std::fs::read(&keep).unwrap(), b"previous");
        assert_eq!(r.fe.count("task.cancel"), 1);
        // The engine refuses.
        r.fe.renders().set_delay(Duration::ZERO);
        r.fe.refuse(Some("render.render"));
        open(&mut r, &d.join("a.wav"));
        ex(&mut r, ExportCmd::Start);
        assert!(until_done(&mut r).contains("Render failed"));
        assert!(text(&r, "render-why").contains("refused by the test"));
        r.fe.refuse(None);
        // Success without a usable file: never shown as success.
        r.fe.renders().set_lie(Lie::Empty);
        open(&mut r, &d.join("b.wav"));
        ex(&mut r, ExportCmd::Start);
        assert!(until_done(&mut r).contains("Render not usable"));
        assert!(text(&r, "render-why").contains("The engine reported success, but") && text(&r, "render-why").contains("is empty"));
        assert!(r.rt.state.status.contains("is not usable"));
        // A second render while one runs is refused.
        r.fe.renders().set_lie(Lie::None);
        r.fe.renders().set_delay(Duration::from_secs(2));
        open(&mut r, &d.join("c.wav"));
        ex(&mut r, ExportCmd::Start);
        r.frames(1);
        open(&mut r, &d.join("e.wav"));
        ex(&mut r, ExportCmd::Start);
        r.frames(1);
        assert!(text(&r, "render-problem").contains("already running"), "{}", text(&r, "render-problem"));
        ex(&mut r, ExportCmd::CloseDialog);
        ex(&mut r, ExportCmd::Cancel);
        until_done(&mut r);
    }

    #[test]
    fn a_render_preset_is_the_engines_and_a_named_undo_step() {
        let (mut r, d) = rig();
        open(&mut r, &d.join("p.wav"));
        ex(&mut r, ExportCmd::Preset(Some("Master 48k".into())));
        r.settle();
        r.frames(3);
        assert!(text(&r, "render-settings").contains("48.0 kHz, 24-bit, stereo (preset \"Master 48k\")"), "{}", text(&r, "render-settings"));
        assert!(r.fe.renders().applied.load(std::sync::atomic::Ordering::SeqCst));
        // The engine journals it (the fake only announces it; the real-engine test undoes it): the
        // mirror names it as this UI's render preset, not as another connection's step.
        let j = r.link().journal.describe();
        assert!(j.contains("Other:Render Preset") && !j.contains("another connection"), "{j}");
        ex(&mut r, ExportCmd::Range(RangeChoice::Bars));
        ex(&mut r, ExportCmd::Bars("1".into(), "1".into()));
        ex(&mut r, ExportCmd::Start);
        assert!(until_done(&mut r).contains("Rendered and checked"));
        assert!(text(&r, "render-facts").contains("48000 Hz"), "{}", text(&r, "render-facts"));
    }
}
