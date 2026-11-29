//! Files and projects, complete (wave 2, W5), headless against the in-process fake engine (whose W5
//! answers copy the real engine's, measured on `0.4.0-alpha.8823+a400ea3`: `link/src/fake/projects*.rs`):
//! the Project panel's views each drive the engine's own commands and show its reads again after them,
//! session-replacing commands ask about unsaved changes first, irreversible acts ask first, typed
//! values outside the engine's range are refused before anything is sent, nothing is read while the
//! panel is hidden, the system file dialog fills the typed path (a headless runtime never opens a
//! real one: the test answers it), and every control is named. The real-engine version is
//! `real_proj_tests.rs`.

#[cfg(not(unix))]
#[test]
fn proj_ui_tests_skipped_on_this_platform() {
    eprintln!("SKIPPED: the Project panel tests need the unix-socket transport; Windows is Q050-524");
}

#[cfg(unix)]
mod unix {
    use std::path::{Path, PathBuf};
    use std::sync::atomic::{AtomicU32, Ordering};

    use serde_json::json;
    use zene_link::fake::project::FProject;

    use crate::arrange_tests::unix::Rig;
    use crate::command::Command;
    use crate::proj::{ProjCmd, ProjView};
    use crate::surface::RunState;

    static N: AtomicU32 = AtomicU32::new(0);

    fn dir() -> PathBuf {
        let d = std::env::temp_dir().join(format!("zr-w5-{}-{}", std::process::id(), N.fetch_add(1, Ordering::SeqCst)));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(d.join("work/templates")).unwrap();
        d
    }

    fn song() -> FProject {
        let names: Vec<String> = ["Bass", "Keys"].iter().map(|s| s.to_string()).collect();
        let mut p = FProject::with_tracks(&names, 120);
        let t = p.tracks[0].id.clone();
        p.edit("clip.add", &json!({"track": t, "position": 0, "length": 192, "name": "riff"})).unwrap();
        p.edit("section.add", &json!({"start": 0, "end": 96, "name": "Intro"})).unwrap();
        p.modified = false;
        p
    }

    /// A rig with the project saved as `song.mmpz` in a fresh folder, the Project panel shown.
    fn rig(view: ProjView) -> (Rig, PathBuf) {
        let d = dir();
        let mut r = Rig::new(song());
        r.fe.set_workdir(&d.join("work"));
        r.settle();
        r.run(Command::SaveAsPath(d.join("song.mmpz").display().to_string()));
        r.settle();
        show(&mut r, view);
        (r, d)
    }

    fn pc(r: &mut Rig, c: ProjCmd) {
        r.run(Command::Proj(c));
        r.settle();
    }
    fn show(r: &mut Rig, v: ProjView) {
        pc(r, ProjCmd::Show(Some(v)));
    }
    fn set(r: &mut Rig, k: &str, v: &str) {
        pc(r, ProjCmd::Set(k.into(), v.into()));
    }
    fn act(r: &mut Rig, a: &str, arg: &str) {
        pc(r, ProjCmd::Act(a.into(), arg.into()));
    }

    /// Scroll the control into its column's view, then press it with the pointer.
    fn press(r: &mut Rig, key: &str) {
        let k = key.to_string();
        r.rt.update(move |_, tx| tx.scroll_into_view(k));
        r.frames(3);
        let els = r.rt.elements();
        let e = els.iter().find(|e| e.key.as_deref() == Some(key) && !e.exiting).unwrap_or_else(|| panic!("no element {key}"));
        let v = e.visible;
        assert!(v[2] > 1.0 && v[3] > 1.0, "{key} is not on screen after scrolling: {v:?}");
        let (x, y) = (v[0] + v[2] / 2.0, v[1] + v[3] / 2.0);
        let _ = r.drag((x, y), (0.0, 0.0), false);
        r.settle();
    }

    /// The outcome of section `sec`'s newest run.
    fn outcome(r: &Rig, sec: &str) -> RunState {
        let seq = r.rt.state.proj.run_of(sec).unwrap_or_else(|| panic!("no run in {sec}"));
        r.rt.state.engine.surface().unwrap().runs.iter().find(|x| x.seq == seq).unwrap().state.clone()
    }

    fn done(r: &Rig, sec: &str) -> serde_json::Value {
        match outcome(r, sec) {
            RunState::Done(v) => v,
            s => panic!("{sec} did not succeed: {s:?}; status {}", r.rt.state.status),
        }
    }

    /// What the element `key` says (its accessible name, else its text).
    fn text(r: &Rig, key: &str) -> String {
        r.rt.elements().iter().find(|e| e.key.as_deref() == Some(key) && !e.exiting).and_then(|e| e.label.clone().or(e.text.clone())).unwrap_or_default()
    }

    /// Answer the unsaved-changes question with Don't Save when it is asked.
    fn discard_if_asked(r: &mut Rig) {
        if r.rt.state.file_dialog.is_some() {
            r.run(Command::DialogDiscard);
            r.settle();
        }
    }

    fn names_ok(r: &Rig, stage: &str) {
        let v = crate::a11y_tests::violations(&r.rt, stage);
        assert!(v.is_empty(), "{v:#?}");
    }

    fn file(r: &Rig) -> Option<PathBuf> {
        r.fe.project_file()
    }

    #[test]
    fn the_start_view_makes_new_documents_and_templates_and_reopens_recent_projects() {
        let (mut r, d) = rig(ProjView::Start);
        // Save as Default Template asks first, then writes the template the Start view lists.
        pc(&mut r, ProjCmd::Menu("menu.default_template"));
        assert!(r.rt.state.proj.confirm.is_some(), "it asks before replacing the default template");
        names_ok(&r, "default template question");
        pc(&mut r, ProjCmd::Confirm(true));
        assert!(d.join("work/templates/default.mpt").exists(), "{}", r.rt.state.status);
        r.frames(2);
        assert!(r.rt.find("start-tmpl-default").is_some(), "the template folder's .mpt files are offered");
        press(&mut r, "start-doc-mastering");
        discard_if_asked(&mut r);
        assert_eq!(r.fe.project().w5.doc_type, "mastering", "{}", r.rt.state.status);
        assert_eq!(file(&r), None, "a new document has no file until it is saved");
        press(&mut r, "start-tmpl-default");
        discard_if_asked(&mut r);
        assert_eq!(r.fe.project().track_names(), vec!["Bass", "Keys"], "a new project from the template");
        // A recent project: the engine lists song.mmpz once another project is open.
        r.run(Command::SaveAsPath(d.join("other.mmpz").display().to_string()));
        r.settle();
        r.frames(3);
        r.settle();
        press(&mut r, "start-recent-0");
        discard_if_asked(&mut r);
        assert_eq!(file(&r).as_deref(), Some(d.join("song.mmpz").as_path()), "{}", r.rt.state.status);
        names_ok(&r, "start view");
    }

    #[test]
    fn versions_save_a_new_version_compare_and_restore_revisions_and_switch_alternatives() {
        let (mut r, d) = rig(ProjView::Versions);
        pc(&mut r, ProjCmd::Menu("menu.save_version"));
        assert_eq!(file(&r).as_deref(), Some(d.join("song-01.mmpz").as_path()), "{}", r.rt.state.status);
        assert!(d.join("song.mmpz").exists(), "the previous version stays");
        r.run(Command::SetTempo(133.0));
        r.settle();
        r.run(Command::SaveProject);
        r.settle();
        assert!(d.join("song-01.mmpz.rev0").exists(), "the save kept the replaced file as a revision");
        r.frames(3);
        r.settle();
        press(&mut r, "rev-compare-rev0");
        let words = text(&r, "ver-compare-result");
        assert!(words.contains("rev0 against the file now"), "{words}");
        let rev = std::fs::read(d.join("song-01.mmpz.rev0")).unwrap();
        press(&mut r, "rev-restore-rev0");
        assert!(r.rt.state.proj.confirm.is_some(), "restore asks first");
        pc(&mut r, ProjCmd::Confirm(true));
        done(&r, "ver");
        assert_eq!(std::fs::read(d.join("song-01.mmpz")).unwrap(), rev, "the revision is back on disk");
        // Alternatives: keep one, switch to it (unsaved changes are asked about first), back, remove.
        set(&mut r, "ver.alt", "darker");
        press(&mut r, "alt-save");
        assert_eq!(r.fe.project().w5.alternatives, vec!["darker"], "{}", r.rt.state.status);
        press(&mut r, "alt-switch-darker");
        if r.rt.state.file_dialog.is_some() {
            r.run(Command::DialogDiscard);
            r.settle();
        }
        assert_eq!(r.fe.project().w5.active, "darker", "{}", r.rt.state.status);
        assert!(file(&r).is_some_and(|f| f.ends_with("song-01-alternatives/darker.mmp")));
        press(&mut r, "alt-main");
        if r.rt.state.file_dialog.is_some() {
            r.run(Command::DialogDiscard);
            r.settle();
        }
        assert_eq!(r.fe.project().w5.active, "main");
        press(&mut r, "alt-remove-darker");
        assert!(r.fe.project().w5.alternatives.is_empty());
        names_ok(&r, "versions view");
    }

    #[test]
    fn settings_and_metadata_apply_typed_values_refuse_out_of_range_ones_and_undo_in_the_engine() {
        let (mut r, _d) = rig(ProjView::Settings);
        let depth = r.fe.undo_depth();
        set(&mut r, "set.master_volume", "90");
        assert_eq!(r.fe.project().w5.master_volume, 90, "{}", r.rt.state.status);
        assert_eq!(r.fe.undo_depth(), depth + 1, "one engine undo step");
        let sent = r.fe.count("project.settings");
        set(&mut r, "set.master_volume", "250");
        assert_eq!(r.fe.count("project.settings"), sent, "a value outside 0..200 is not sent");
        assert!(r.rt.state.status.contains("outside"), "{}", r.rt.state.status);
        press(&mut r, "pc-pan_law-linear");
        assert_eq!(r.fe.project().w5.pan_law, "linear");
        set(&mut r, "meta.title", "Night Drive");
        assert_eq!(r.fe.project().w5.meta("title"), "Night Drive");
        r.frames(2);
        r.settle();
        assert!(r.rt.find("pf-meta.title").is_some());
        r.run(Command::Undo);
        r.settle();
        assert_eq!(r.fe.project().w5.meta("title"), "", "Undo took the metadata step back");
        // The tempo set here is the transport's: the arrangement shows it.
        set(&mut r, "set.tempo", "133");
        assert_eq!(r.rt.state.project.tempo, 133.0, "the store reread the transport after project.settings");
        // A Save right after a panel edit includes it (the save waits for the edit's run).
        r.rt.update(|s, _| {
            s.run(Command::Proj(ProjCmd::Set("set.master_volume".into(), "80".into())));
            s.run(Command::SaveProject);
        });
        r.settle();
        let saved = FProject::load(&r.fe.project_file().unwrap()).unwrap();
        assert_eq!(saved.w5.master_volume, 80, "the saved file has the edit made just before Save");
        names_ok(&r, "settings view");
    }

    #[test]
    fn missing_media_is_previewed_and_relinked_unused_media_removed_after_a_question_and_collected() {
        let (mut r, d) = rig(ProjView::Start);
        let old = d.join("gone.wav").display().to_string();
        let new = d.join("found.wav");
        std::fs::write(&new, b"RIFF").unwrap();
        r.fe.set_missing(vec![old.clone()]);
        show(&mut r, ProjView::Media);
        assert!(r.rt.find(&format!("media-relink-{old}")).is_some(), "the missing file is listed");
        set(&mut r, &format!("media.to:{old}"), &new.display().to_string());
        press(&mut r, &format!("media-preview-{old}"));
        let words = text(&r, "media-preview");
        assert!(words.contains("Would point 1 reference"), "{words}");
        assert_eq!(r.fe.count("project.relink"), 1, "the preview is the engine's dry run");
        press(&mut r, &format!("media-relink-{old}"));
        done(&r, "media");
        r.settle();
        assert!(r.rt.state.status.contains("Reopen") || r.fe.count("project.open") > 0, "{}", r.rt.state.status);
        // An unused file in the media folder: ticked, previewed, removed only after the question.
        std::fs::create_dir_all(d.join("media")).unwrap();
        let unused = d.join("media/unused.wav");
        std::fs::write(&unused, b"RIFF").unwrap();
        press(&mut r, "proj-refresh");
        press(&mut r, &format!("pk-media.clean-{}", unused.display()));
        assert!(text(&r, "media-clean-preview").contains("Would remove 1"));
        press(&mut r, "media-cleanup");
        assert!(unused.exists() && r.rt.state.proj.confirm.is_some(), "nothing is removed before the answer");
        pc(&mut r, ProjCmd::Confirm(true));
        assert!(!unused.exists(), "{}", r.rt.state.status);
        press(&mut r, "media-collect");
        done(&r, "media");
        names_ok(&r, "media view");
    }

    #[test]
    fn interchange_exports_and_imports_midi_dawproject_tempo_and_musicxml_with_previews() {
        let (mut r, d) = rig(ProjView::Exchange);
        let mid = d.join("out.mid");
        set(&mut r, "ex.midi", &mid.display().to_string());
        press(&mut r, "ex-midi");
        assert!(mid.exists(), "{}", r.rt.state.status);
        press(&mut r, "ex-midi");
        assert!(r.rt.state.proj.confirm.is_some(), "replacing a file asks first");
        pc(&mut r, ProjCmd::Confirm(true));
        done(&r, "ex");
        // Import: asked first (the engine cannot undo it), tracks added, no undo step.
        let depth = r.fe.undo_depth();
        set(&mut r, "ex.import", &mid.display().to_string());
        press(&mut r, "ex-import");
        pc(&mut r, ProjCmd::Confirm(true));
        assert_eq!(r.fe.project().tracks.len(), 4, "{}", r.rt.state.status);
        assert_eq!(r.fe.undo_depth(), depth, "the engine records no step for an import");
        // Tracks from another project: listed, ticked, imported (one step).
        let other = d.join("other.mmpz");
        let mut p = FProject::with_tracks(&["Pad".to_string(), "Choir".to_string()], 100);
        p.save(&other).unwrap();
        set(&mut r, "ex.tracks_from", &other.display().to_string());
        press(&mut r, "pk-ex.tracks-1");
        press(&mut r, "ex-tracks-copy");
        assert!(r.fe.project().track_names().contains(&"Choir".to_string()) && !r.fe.project().track_names().contains(&"Pad".to_string()));
        // DAWproject: export, read back (preview), import (replaces the tracks; one undo step).
        let dp = d.join("x.dawproject");
        set(&mut r, "ex.daw_out", &dp.display().to_string());
        press(&mut r, "ex-daw-export");
        assert!(done(&r, "ex")["loss"].is_object());
        set(&mut r, "ex.daw_in", &dp.display().to_string());
        assert!(text(&r, "ex-preview-ex.daw_in").contains("DAWproject 1.0"));
        let n = r.fe.project().tracks.len();
        press(&mut r, "ex-daw-import");
        assert_eq!(r.fe.project().tracks.len(), n, "the file's tracks replace the session's");
        // MusicXML needs one MIDI clip selected.
        set(&mut r, "ex.xml", &d.join("riff.musicxml").display().to_string());
        press(&mut r, "ex-xml");
        assert!(r.rt.state.status.contains("Select one MIDI clip"), "{}", r.rt.state.status);
        names_ok(&r, "interchange view");
    }

    #[test]
    fn reference_render_options_presets_stems_sections_queue_and_scripts() {
        let (mut r, d) = rig(ProjView::Reference);
        let other = d.join("ref.mmpz");
        let mut p = FProject::with_tracks(&["Strings".to_string()], 90);
        p.save(&other).unwrap();
        set(&mut r, "ref.path", &other.display().to_string());
        press(&mut r, "ref-open");
        r.settle();
        press(&mut r, "ref-copy-0");
        assert!(r.fe.project().track_names().contains(&"Strings".to_string()), "{}", r.rt.state.status);
        show(&mut r, ProjView::Render);
        press(&mut r, "pc-re.dither-tpdf");
        assert!(r.rt.find("pc-re.dither-tpdf").is_some());
        set(&mut r, "rp.name", "Hi");
        set(&mut r, "rp.rate", "22050");
        act(&mut r, "rp.add", "");
        assert!(r.rt.state.status.contains("outside"), "below 44100 Hz is refused before sending: {}", r.rt.state.status);
        set(&mut r, "rp.rate", "48000");
        press(&mut r, "pc-rp.bit_depth-24");
        press(&mut r, "pc-rp.stereo_mode-stereo");
        press(&mut r, "rp-add");
        done(&r, "rp");
        assert!(r.rt.find("preset-Hi").is_some(), "the new preset is listed from export.preset_list");
        set(&mut r, "re.stems_dir", &d.join("stems").display().to_string());
        press(&mut r, "re-stems");
        assert_eq!(done(&r, "re")["count"], 3, "one stem per unmuted track");
        set(&mut r, "re.sections_dir", &d.join("secs").display().to_string());
        press(&mut r, "re-sections");
        assert!(d.join("secs/Intro.wav").exists());
        set(&mut r, "re.queue_out", &d.join("q.wav").display().to_string());
        press(&mut r, "re-queue");
        r.frames(20);
        r.settle();
        assert!(r.rt.find("job-1").is_some(), "the queue lists the job");
        show(&mut r, ProjView::Script);
        set(&mut r, "sc.source", "print('hello')");
        press(&mut r, "sc-run-source");
        assert_eq!(done(&r, "sc")["log"], json!(["hello"]));
        set(&mut r, "sc.memory", "1");
        act(&mut r, "sc.memory", "");
        assert!(r.rt.state.status.contains("outside"), "{}", r.rt.state.status);
        names_ok(&r, "scripts view");
    }

    #[test]
    fn the_system_file_dialog_fills_the_typed_path_and_a_dialog_that_cannot_open_leaves_typing() {
        let (mut r, d) = rig(ProjView::Exchange);
        // File > Export MIDI asks the system dialog; its answer is the path, and the export runs.
        pc(&mut r, ProjCmd::Menu("menu.export_midi"));
        let (kind, opts) = r.rt.file_dialog().map(|(k, o)| (k, o.clone())).expect("a Save dialog is asked for (headless: never shown)");
        assert_eq!(kind, rune::FileDialogKind::Save);
        assert_eq!(opts.filters[0].1, vec!["mid".to_string()]);
        let out = d.join("menu.mid");
        r.rt.resolve_file_dialog(Some(out.clone())).unwrap();
        r.frames(2);
        r.settle();
        assert!(out.exists(), "{}", r.rt.state.status);
        // Cancelled: nothing changes.
        pc(&mut r, ProjCmd::Browse("ex.daw_in".into()));
        r.rt.resolve_file_dialog(None).unwrap();
        r.frames(2);
        assert!(r.rt.state.status.contains("No file was chosen"));
        // A second dialog while one is open cannot open: the field is left to be typed.
        pc(&mut r, ProjCmd::Browse("ex.daw_in".into()));
        pc(&mut r, ProjCmd::Browse("ex.aaf_in".into()));
        r.frames(2);
        assert!(r.rt.state.status.contains("type the full path"), "{}", r.rt.state.status);
        assert_eq!(r.rt.state.proj.editing.as_deref(), Some("ex.aaf_in"), "the field is open for typing");
        r.rt.resolve_file_dialog(None).unwrap();
        r.frames(2);
        // The Open question: Browse fills the path and opens the project.
        r.run(Command::OpenProject);
        r.frames(2);
        pc(&mut r, ProjCmd::Browse("@file".into()));
        assert_eq!(r.rt.file_dialog().map(|x| x.0), Some(rune::FileDialogKind::Open));
        r.rt.resolve_file_dialog(Some(d.join("song.mmpz"))).unwrap();
        r.frames(2);
        r.settle();
        assert!(r.rt.state.file_dialog.is_none(), "the question was answered with the picked file");
        assert_eq!(file(&r).as_deref(), Some(d.join("song.mmpz").as_path()));
        // Save As's version buttons count like the Qt versioned save dialog.
        r.run(Command::SaveAs);
        r.frames(1);
        pc(&mut r, ProjCmd::Version(true));
        assert!(r.rt.state.file_dialog.as_ref().unwrap().path.text.ends_with("song-01.mmpz"));
        r.run(Command::DialogCancel);
        r.settle();
    }

    /// W6's high-contrast theme and the 150% interface size in the default window (911 x 512 points:
    /// at the minimum window the 256-point dock itself does not fit 150%, whichever tab is open; see
    /// the W5 report): every view of the Project tab keeps its controls inside the window, apart (no
    /// two overlap) and named.
    #[test]
    fn the_project_tab_holds_in_high_contrast_at_150_percent() {
        use crate::prefs::ThemeChoice;
        use crate::prefs_cmd::PrefsCmd;
        let (mut r, _d) = rig(ProjView::Start);
        r.rt = {
            let app = std::mem::replace(&mut r.rt.state, crate::state::App::new());
            let mut rt = rune::Runtime::new(app, crate::ui::view, (1366.0, 768.0), rune::Env { system_dark: true, scale: 1.0 });
            rt.on_key = Some(crate::on_key);
            rt.poll = Some(crate::poll);
            rt
        };
        r.run(Command::Prefs(PrefsCmd::Theme(ThemeChoice::HighContrast)));
        r.run(Command::Prefs(PrefsCmd::TextSize(1.5)));
        r.run(Command::Prefs(PrefsCmd::Close));
        r.settle();
        assert!((r.rt.zoom() - 1.5).abs() < 1e-4);
        let t = r.rt.state.theme_now(true);
        assert_eq!(t.bg, crate::appearance::HIGH_CONTRAST.bg, "the high-contrast tokens are in use");
        for v in ProjView::ALL {
            show(&mut r, v);
            r.frames(3);
            let els = r.rt.elements();
            let ancestor = |a: usize, mut b: usize| {
                while let Some(p) = els[b].parent {
                    if p == a {
                        return true;
                    }
                    b = p;
                }
                false
            };
            // The Project tab's own controls (the window's chrome at 150% is W6's scaling test's).
            let panel = els.iter().position(|e| e.key.as_deref() == Some("project-panel")).expect("the Project tab is shown");
            let f: Vec<(usize, &rune::ElementInfo)> = els.iter().enumerate().filter(|(i, e)| e.focusable && !e.exiting && e.visible[2] > 0.5 && e.visible[3] > 0.5 && ancestor(panel, *i)).collect();
            assert!(f.len() > 5, "{v:?}: the panel's controls are on screen");
            for (n, (i, a)) in f.iter().enumerate() {
                let x = a.visible;
                // At 150% the view lays out in a window 1/1.5 as many points across (Rune's page zoom).
                let (ww, wh) = (1366.0 / 1.5 + 0.5, 768.0 / 1.5 + 0.5);
                assert!(x[0] >= -0.5 && x[1] >= -0.5 && x[0] + x[2] <= ww && x[1] + x[3] <= wh, "{v:?}: {:?} leaves the window: {x:?}", a.key);
                for (j, b) in &f[n + 1..] {
                    let y = b.visible;
                    let w = (x[0] + x[2]).min(y[0] + y[2]) - x[0].max(y[0]);
                    let h = (x[1] + x[3]).min(y[1] + y[3]) - x[1].max(y[1]);
                    assert!(w <= 0.5 || h <= 0.5 || ancestor(*i, *j) || ancestor(*j, *i), "{v:?} at 150%: {:?} overlaps {:?} ({w}x{h})", a.key, b.key);
                }
            }
            names_ok(&r, &format!("{} in high contrast at 150%", v.title()));
        }
    }

    /// Every W5 action is in W6's key map: rebound there, its new chord reaches it (menus, palette and
    /// keys all read the map), and the File question's own controls keep their chords while it asks.
    #[test]
    fn w5_actions_are_rebindable_in_the_key_map_and_the_file_questions_controls_answer_their_chords() {
        use crate::command::{Chord, ChordKey};
        let (mut r, _d) = rig(ProjView::Start);
        let ids = ["file.start_hub", "file.new_from_template", "file.save_version", "file.save_v2", "file.save_template", "file.import", "file.interchange", "file.export_midi", "file.export_stems", "file.render_options", "file.run_script", "file.settings", "file.dialog_browse", "file.version_up", "file.version_down", "window.project", "window.versions", "window.media", "window.reference"];
        for id in ids {
            assert!(crate::command::action(id).is_some(), "{id} is an action (so the key map and its editor list it)");
        }
        let up = Chord { primary: true, shift: true, key: ChordKey::Char('9') };
        assert!(r.rt.state.prefs.rune.keys.conflict("file.version_up", up).is_none(), "Ctrl+Shift+9 is free");
        r.rt.update(move |s, _| s.prefs.rune.keys.set("file.version_up", Some(up)));
        r.run(Command::SaveAs);
        r.frames(1);
        r.ctrl('9', true);
        assert!(r.rt.state.file_dialog.as_ref().unwrap().path.text.ends_with("song-01.mmpz"), "the rebound chord reached Version Up inside the question");
        r.run(Command::DialogCancel);
        r.settle();
    }

    /// The same Rec Options button pressed twice in a row sends both presses (W7's rig waited out the
    /// double-click time between them; this proves the app does not need it).
    #[test]
    fn a_rec_options_toggle_pressed_twice_in_a_row_sends_both_presses() {
        use crate::tools_ui::{Panel, TCmd};
        let (mut r, _d) = rig(ProjView::Start);
        let keys = r.track("Keys").id;
        r.run(Command::Tools(TCmd::Show(Panel::Capture)));
        r.settle();
        let k = format!("rec-midi-arm-{keys}");
        let t0 = std::time::Instant::now();
        while r.rt.find(&k).is_none() {
            assert!(t0.elapsed() < std::time::Duration::from_secs(10), "the Rec Options panel never showed {k}");
            r.frames(1);
        }
        let n = |r: &Rig| r.fe.requests().iter().filter(|q| q["cmd"] == "track.set_midi_arm").count();
        let n0 = n(&r);
        // Two presses as fast as a person double-clicks: the second before the engine's state is reread.
        let (x, y) = r.at(&k);
        for _ in 0..2 {
            r.rt.pointer_move(x, y);
            r.rt.pointer_down(x, y);
            r.rt.frame(1.0 / 60.0);
            r.rt.pointer_up(x, y);
            r.rt.frame(1.0 / 60.0);
        }
        r.settle();
        let sent: Vec<serde_json::Value> = r.fe.requests().into_iter().filter(|q| q["cmd"] == "track.set_midi_arm").map(|q| q["args"]["armed"].clone()).collect();
        assert_eq!(n(&r), n0 + 2, "both presses were sent: {sent:?}");
        assert_eq!(sent[sent.len() - 2..], [json!(true), json!(false)], "armed, then disarmed");
    }

    /// A refusal of the toggle's command clears what the toggle stood in for: pressed again inside the
    /// two seconds, it sends the right value (the engine's state is still off: arm again).
    #[test]
    fn a_refused_toggle_press_leaves_the_next_press_sending_the_right_value() {
        use crate::tools_ui::{Panel, TCmd};
        let (mut r, _d) = rig(ProjView::Start);
        let keys = r.track("Keys").id;
        r.run(Command::Tools(TCmd::Show(Panel::Capture)));
        let k = format!("rec-midi-arm-{keys}");
        let t0 = std::time::Instant::now();
        while r.rt.find(&k).is_none() {
            assert!(t0.elapsed() < std::time::Duration::from_secs(10), "no {k}");
            r.frames(1);
        }
        r.fe.refuse(Some("track.set_midi_arm"));
        press(&mut r, &k);
        assert!(r.rt.state.status.contains("refused"), "{}", r.rt.state.status);
        r.fe.refuse(None);
        press(&mut r, &k);
        let sent: Vec<serde_json::Value> = r.fe.requests().into_iter().filter(|q| q["cmd"] == "track.set_midi_arm").map(|q| q["args"]["armed"].clone()).collect();
        assert_eq!(sent[sent.len() - 2..], [json!(true), json!(true)], "refused arm, then arm again (not disarm)");
        assert!(r.fe.project().w7.rec.midi_armed.iter().any(|t| *t == format!("trk-{keys}")), "armed in the engine now");
    }

    /// Stem separation has one UI, the Audio tools' (W7): W5's system file dialog for the file to
    /// separate and for the stems' folder, and Write files on a completed job, are in it; the Project
    /// tab keeps one line that opens it.
    #[test]
    fn stem_separation_is_one_ui_with_browse_and_write_files() {
        use crate::tools_ui::{Panel, TCmd};
        let (mut r, d) = rig(ProjView::Render);
        press(&mut r, "re-separation");
        assert_eq!(r.rt.state.dock_tab, crate::state::DockTab::W4(Panel::Audio), "the pointer opened the Audio tools");
        r.fe.w7(|w| w.rec.stem_jobs = vec![json!({"job_id": 3, "state": "completed", "progress": 1.0})]);
        let t0 = std::time::Instant::now();
        while r.rt.find("stem-write-3").is_none() {
            assert!(t0.elapsed() < std::time::Duration::from_secs(10), "job 3 never showed");
            r.frames(1);
        }
        press(&mut r, "stem-browse-source");
        assert_eq!(r.rt.file_dialog().map(|x| x.0), Some(rune::FileDialogKind::Open));
        r.rt.resolve_file_dialog(Some(d.join("mix.wav"))).unwrap();
        r.frames(2);
        assert_eq!(r.rt.state.tools.values.get(&("stem.job_start", "source")).map(String::as_str), Some(d.join("mix.wav").to_str().unwrap()), "the picked file is Split to Stems' source");
        // Write files with no folder chosen asks for one, then writes the four stems there.
        press(&mut r, "stem-write-3");
        assert_eq!(r.rt.file_dialog().map(|x| x.0), Some(rune::FileDialogKind::Folder));
        r.rt.resolve_file_dialog(Some(d.join("stems"))).unwrap();
        r.frames(2);
        r.settle();
        for n in ["drums", "bass", "other", "vocals"] {
            assert!(d.join(format!("stems/{n}.wav")).exists(), "{n}.wav written; status {}", r.rt.state.status);
        }
        assert!(!ProjView::ALL.iter().any(|v| v.id() == "stems"), "no Project > Stems view");
        assert!(crate::command::action("window.separation").is_none());
    }

    #[test]
    fn nothing_is_read_while_the_project_panel_is_hidden_and_every_view_is_named() {
        let (mut r, _d) = rig(ProjView::Versions);
        let n = r.fe.count("revisions.list");
        assert!(n >= 1, "the shown view reads the revisions");
        r.run(Command::ShowMixer);
        r.settle();
        r.frames(30);
        r.settle();
        assert_eq!(r.fe.count("revisions.list"), n, "a hidden panel reads nothing");
        for v in ProjView::ALL {
            show(&mut r, v);
            names_ok(&r, v.title());
        }
        let _ = Path::new("/");
    }
}

