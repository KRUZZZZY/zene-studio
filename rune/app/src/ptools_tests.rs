//! Project tools, mastering, metering and hardware (wave 3, W11), headless against the in-process fake
//! engine (whose W11 answers copy the real engine's, probed on `0.4.0-alpha.8831`:
//! `link/src/fake/w11.rs`): the Tools panel's lists run their row actions as the engine's commands
//! (forms filled in from the row, a question before what cannot be taken back), the options read and
//! set the engine's own values, the loudness meter and auto-mastering show the engine's answers, the
//! masking report reports and applies, the hardware view routes, pings, formats and pans, values
//! outside the engine's range are refused before anything is sent, nothing is read while the panel is
//! hidden, and every control is named. The real-engine version is `real_ptools_tests.rs`.

#[test]
fn the_tools_menu_entries_point_at_the_right_project_menu_items() {
    use crate::ptools::ENTRIES;
    assert_eq!(ENTRIES[11].cmd, "render.queue_bounce", "Tools > Bounce the Range (Queued) runs entry 11");
    assert_eq!(ENTRIES[12].cmd, "mixer.order_by_tracks", "Tools > Order the Mixer by Tracks runs entry 12");
    assert_eq!(crate::ptools_run2::number("x", "5", 0.0, 1.0).unwrap_err(), "x: 5 is outside 0 to 1 (the engine's range); nothing was sent");
    assert_eq!(crate::ptools_ui2::reading(&serde_json::Value::Null, "LUFS"), "no measurement", "a null reading is never a number");
}

#[cfg(not(unix))]
#[test]
fn ptools_ui_tests_skipped_on_this_platform() {
    eprintln!("SKIPPED: the Tools panel tests need the unix-socket transport; Windows is Q050-524");
}

#[cfg(unix)]
mod unix {
    use serde_json::{Value, json};
    use zene_link::fake::project::FProject;

    use crate::arrange_tests::unix::Rig;
    use crate::command::Command;
    use crate::ptools::{PtCmd, PtView};
    use crate::state::*;
    use crate::surface::RunState;

    fn song() -> FProject {
        let names: Vec<String> = ["Bass", "Keys"].iter().map(|s| s.to_string()).collect();
        let mut p = FProject::with_tracks(&names, 120);
        let t = p.tracks[0].id.clone();
        p.edit("clip.add", &json!({"track": t, "position": 0, "length": 192, "name": "riff"})).unwrap();
        p.edit("clip.add", &json!({"track": t, "position": 384, "length": 192, "name": "fill"})).unwrap();
        p.edit("section.add", &json!({"start": 0, "end": 96, "name": "Intro"})).unwrap();
        // Two sample tracks with audio on channels of their own (the masking report's input).
        for n in ["Tone", "Noise"] {
            let tr = p.edit("track.add", &json!({"type": "sample", "name": n})).unwrap().unwrap()["track"].as_str().unwrap().to_string();
            p.edit("clip.add", &json!({"track": tr, "position": 0, "length": 768, "name": n})).unwrap();
            let ch = p.edit("mixer.add_channel", &json!({})).unwrap().unwrap()["channel"].as_str().unwrap().to_string();
            p.edit("mixer.rename_channel", &json!({"channel": ch, "name": n})).unwrap();
            p.edit("track.set_mixer_channel", &json!({"track": tr, "channel": ch})).unwrap();
        }
        p.modified = false;
        p
    }

    fn rig() -> Rig {
        let mut r = Rig::new(song());
        r.settle();
        r
    }
    fn pt(r: &mut Rig, c: PtCmd) {
        r.run(Command::Pt(c));
        r.settle();
    }
    fn set(r: &mut Rig, k: &str, v: &str) {
        r.run(Command::Proj(crate::proj::ProjCmd::Set(k.into(), v.into())));
        r.settle();
    }
    fn depth(r: &Rig) -> i64 {
        r.fe.apply("control.undo_depth", json!({})).unwrap()["depth"].as_i64().unwrap_or(-1)
    }
    /// The newest run of this panel and its outcome.
    fn last(r: &Rig) -> (String, RunState) {
        let (seq, what, _) = r.rt.state.ptools.runs.last().cloned().expect("a run");
        (what, r.rt.state.engine.surface().unwrap().run(seq).unwrap().state.clone())
    }
    fn done(r: &Rig) -> Value {
        match last(r) {
            (_, RunState::Done(v)) => v,
            (w, s) => panic!("{w} did not succeed: {s:?}; status {}", r.rt.state.status),
        }
    }
    fn text(r: &Rig, key: &str) -> String {
        r.rt.elements().iter().find(|e| e.key.as_deref() == Some(key) && !e.exiting).and_then(|e| e.label.clone().or(e.text.clone())).unwrap_or_default()
    }
    fn names_ok(r: &Rig, stage: &str) {
        let v = crate::a11y_tests::violations(&r.rt, stage);
        assert!(v.is_empty(), "{v:#?}");
    }
    /// Wait for the catalogue (the switches, chips and forms come from it).
    fn catalogue(r: &mut Rig) {
        for _ in 0..200 {
            if r.rt.state.engine.surface().is_some_and(|v| v.catalog().is_some()) {
                return;
            }
            r.run(Command::Surface(crate::surface_ui::SurfaceCmd::Group(None)));
            r.frames(2);
        }
        panic!("no catalogue");
    }

    #[test]
    fn the_lists_run_row_actions_as_the_engines_commands_and_ask_before_what_cannot_be_undone() {
        let mut r = rig();
        r.ctrl('j', true);
        r.settle();
        assert_eq!((r.rt.state.show_dock, r.rt.state.dock_tab), (true, DockTab::Tools), "Ctrl+Shift+J shows the Tools panel");
        pt(&mut r, PtCmd::List("clips"));
        assert!(text(&r, "pt-count").starts_with("4 row"), "{}", text(&r, "pt-count"));
        names_ok(&r, "the clip list");
        // The clip list's find is the engine's own search (clip.list name).
        pt(&mut r, PtCmd::Find("riff".into()));
        assert!(text(&r, "pt-count").starts_with("1 row"), "{}", text(&r, "pt-count"));
        assert!(r.fe.requests().iter().any(|q| q["cmd"] == "clip.list" && q["args"]["name"] == "riff"), "the find went to the engine");
        // Delete asks first, naming the row; No changes nothing, Yes deletes it as one engine step.
        let d0 = depth(&r);
        pt(&mut r, PtCmd::Row(0));
        pt(&mut r, PtCmd::Act(1));
        assert!(r.rt.state.ptools.confirm.as_ref().is_some_and(|q| q.text.contains("riff")), "it asks first, naming the row");
        names_ok(&r, "the delete question");
        pt(&mut r, PtCmd::Confirm(false));
        assert_eq!(r.fe.project().clips.iter().filter(|c| c.name == "riff").count(), 1, "No changes nothing");
        pt(&mut r, PtCmd::Act(1));
        pt(&mut r, PtCmd::Confirm(true));
        assert!(!r.fe.project().clips.iter().any(|c| c.name == "riff"), "{}", r.rt.state.status);
        assert_eq!(depth(&r), d0 + 1, "one engine undo step");
        // An action that asks opens the command's form, the row's field filled in.
        pt(&mut r, PtCmd::List("sections"));
        pt(&mut r, PtCmd::Row(0));
        pt(&mut r, PtCmd::Act(1));
        assert_eq!(r.rt.state.dock_tab, DockTab::Commands, "Edit... opens section.set's form");
        assert_eq!(r.rt.state.surface_ui.cmd.as_deref(), Some("section.set"));
        let i = r.rt.state.surface_ui.fields.iter().position(|f| f.name == "section").unwrap();
        assert!(r.rt.state.surface_ui.texts[i].text.starts_with("sec-"), "the row's section is filled in");
        // The plug-in manager organises through the engine; the organisation read shows it.
        pt(&mut r, PtCmd::List("manager"));
        pt(&mut r, PtCmd::Row(0));
        pt(&mut r, PtCmd::Act(0));
        let org = r.fe.apply("plugin.organisation", json!({})).unwrap();
        assert_eq!(org["entries"][0]["favourite"], true, "{org}");
        // Sending a crash report is refused by the engine (no upload), in its own words.
        pt(&mut r, PtCmd::List("crash"));
        let send = crate::ptools_lists::find("crash").unwrap().extras.iter().position(|e| e.cmd == "crash.upload_report").unwrap();
        pt(&mut r, PtCmd::Extra(send));
        match last(&r).1 {
            RunState::Failed { message, .. } => assert!(message.contains("NO upload"), "{message}"),
            s => panic!("{s:?}"),
        }
        names_ok(&r, "the crash reports");
        // A report: listed; Keep is refused when it is already offered (the engine's words); Discard asks, then deletes it.
        let extra = |cmd: &str| crate::ptools_lists::find("crash").unwrap().extras.iter().position(|e| e.cmd == cmd).unwrap();
        assert!(text(&r, "pt-count").starts_with("0 row"), "{}", text(&r, "pt-count"));
        r.fe.prefs_rt(|x| x.report = true);
        pt(&mut r, PtCmd::Extra(extra("crash.enable")));
        r.frames(4);
        r.settle();
        assert!(text(&r, "pt-count").starts_with("1 row") && text(&r, "pt-summary").contains("armed: yes"), "{} / {}", text(&r, "pt-count"), text(&r, "pt-summary"));
        pt(&mut r, PtCmd::Extra(extra("crash.acknowledge_report")));
        assert!(matches!(last(&r).1, RunState::Failed { ref message, .. } if message.contains("ALREADY acknowledged")), "{:?}", last(&r));
        pt(&mut r, PtCmd::Extra(extra("crash.discard_report")));
        assert!(r.rt.state.ptools.confirm.is_some(), "Discard asks first");
        pt(&mut r, PtCmd::Confirm(false));
        assert_eq!(r.fe.apply("crash.list_reports", json!({})).unwrap()["report_count"], 1, "No keeps the report");
        pt(&mut r, PtCmd::Extra(extra("crash.discard_report")));
        pt(&mut r, PtCmd::Confirm(true));
        assert_eq!(done(&r)["discarded"], true);
        r.frames(4);
        r.settle();
        assert!(text(&r, "pt-count").starts_with("0 row"), "the list was read again: {}", text(&r, "pt-count"));
        assert!(!r.fe.requests().iter().any(|q| q["cmd"] == "crash.upload_report" && q["args"].as_object().is_some_and(|o| !o.is_empty())), "Send carries nothing");
        // The release: a song added from outside appears; Move to Bottom is one step.
        let f = std::env::temp_dir().join(format!("zr-w11-{}.wav", std::process::id()));
        std::fs::write(&f, b"RIFF").unwrap();
        r.fe.apply("mastering.song_add", json!({"source": f.display().to_string(), "title": "One"})).unwrap();
        r.fe.apply("mastering.song_add", json!({"source": f.display().to_string(), "title": "Two"})).unwrap();
        pt(&mut r, PtCmd::List("release"));
        assert!(text(&r, "pt-row-0").contains("One"), "{}", text(&r, "pt-row-0"));
        pt(&mut r, PtCmd::Row(0));
        pt(&mut r, PtCmd::Act(2));
        r.frames(4);
        r.settle();
        assert_eq!(r.fe.project().w11.songs[1].2, "One", "One moved to the bottom");
        assert!(text(&r, "pt-row-0").contains("Two"), "the list was read again: {}", text(&r, "pt-row-0"));
        // Nothing is read while the panel is hidden.
        r.run(Command::ShowMixer);
        r.settle();
        let n = r.fe.count("mastering.sequence_list");
        r.frames(30);
        assert_eq!(r.fe.count("mastering.sequence_list"), n, "a hidden list is not read");
        let _ = std::fs::remove_file(f);
    }

    #[test]
    fn showing_the_tools_panel_reads_the_catalogue_its_switches_come_from() {
        // Nothing else has asked for the catalogue (the Commands panel was never shown).
        let mut r = rig();
        assert!(r.rt.state.engine.surface().is_some_and(|v| v.catalog().is_none()));
        pt(&mut r, PtCmd::Show(Some(PtView::Options)));
        for _ in 0..200 {
            if r.rt.state.engine.surface().is_some_and(|v| v.catalog().is_some()) {
                break;
            }
            r.frames(2);
        }
        r.settle();
        r.frames(3);
        assert!(r.rt.find("pt-choice-1-linear").is_some(), "Pan Law offers the engine's values without a visit to the Commands panel");
    }

    #[test]
    fn the_options_read_and_set_the_engines_values_and_forms_open_filled_in() {
        let mut r = rig();
        catalogue(&mut r);
        pt(&mut r, PtCmd::Show(Some(PtView::Options)));
        names_ok(&r, "the options");
        assert!(r.rt.find("pt-choice-1-linear").is_some(), "the pan laws are the engine's schema");
        let d0 = depth(&r);
        pt(&mut r, PtCmd::Choice(1, "linear".into()));
        assert_eq!(r.fe.apply("mixer.options", json!({})).unwrap()["pan_law"], "linear");
        assert_eq!(depth(&r), d0 + 1, "a pan law is one undo step");
        assert!(text(&r, "pt-choice-1").contains("linear"), "the switch shows the engine's value: {}", text(&r, "pt-choice-1"));
        // Low-latency monitoring is not journalled by the engine.
        pt(&mut r, PtCmd::Choice(0, "on".into()));
        assert_eq!(r.fe.apply("transport.low_latency", json!({})).unwrap()["enabled"], true);
        assert_eq!(depth(&r), d0 + 1, "low-latency monitoring makes no undo step");
        // A value that is not the engine's is refused before anything is sent.
        let n = r.fe.count("mixer.options");
        pt(&mut r, PtCmd::Choice(1, "loud".into()));
        assert!(r.rt.state.status.contains("not one of the engine's values"), "{}", r.rt.state.status);
        assert_eq!(r.fe.count("mixer.options"), n + 0, "nothing was sent");
        // Global Swing opens transport.groove's form filled with the engine's current swing.
        r.fe.apply("transport.groove", json!({"swing": 0.25, "grid": "8th"})).unwrap();
        r.frames(6);
        r.settle();
        pt(&mut r, PtCmd::Entry(0));
        let ui = &r.rt.state.surface_ui;
        assert_eq!(ui.cmd.as_deref(), Some("transport.groove"));
        let get = |n: &str| ui.texts[ui.fields.iter().position(|f| f.name == n).unwrap()].text.clone();
        assert_eq!((get("swing"), get("grid")), ("0.25".to_string(), "8th".to_string()));
        // An act at once: Order the Mixer by Tracks.
        r.run(Command::Pt(PtCmd::Show(Some(PtView::Options))));
        pt(&mut r, PtCmd::Entry(12));
        assert!(r.fe.requests().iter().any(|q| q["cmd"] == "mixer.order_by_tracks"));
    }

    #[test]
    fn the_loudness_meter_and_auto_master_show_the_engines_answers() {
        let mut p = song();
        p.w11.session.live = Some(json!({"enabled": true, "blocks_fed": 120, "momentary_lufs": -15.5, "short_term_lufs": -16.0, "integrated_lufs": -17.25, "short_term_max_lufs": -15.0, "true_peak_dbtp": -3.0}));
        let mut r = Rig::new(p);
        r.settle();
        catalogue(&mut r);
        pt(&mut r, PtCmd::Show(Some(PtView::Loudness)));
        assert!(text(&r, "pt-bar-i").contains("no measurement"), "disarmed: no reading shown as a number: {}", text(&r, "pt-bar-i"));
        let d0 = depth(&r);
        pt(&mut r, PtCmd::Arm(true));
        r.frames(20);
        r.settle();
        assert_eq!(depth(&r), d0 + 1, "arming is one undo step (as the engine)");
        assert!(text(&r, "pt-bar-i").contains("-17.2"), "the integrated reading is drawn: {}", text(&r, "pt-bar-i"));
        assert!(text(&r, "pt-bar-tp").contains("-3.0 dBTP"), "{}", text(&r, "pt-bar-tp"));
        names_ok(&r, "the loudness view");
        // The reference: outside -30..0 refused before sending, inside sent.
        set(&mut r, "pt.reference", "-31");
        pt(&mut r, PtCmd::Reference);
        assert!(r.rt.state.status.contains("outside"), "{}", r.rt.state.status);
        assert_eq!(r.fe.count("meter.set_reference") , r.fe.requests().iter().filter(|q| q["cmd"] == "meter.set_reference" && q["args"].get("dbfs").is_none()).count(), "nothing was set");
        set(&mut r, "pt.reference", "-20");
        pt(&mut r, PtCmd::Reference);
        assert_eq!(r.fe.apply("meter.set_reference", json!({})).unwrap()["reference_dbfs"], -20.0);
        // Auto-master: the folder is required; the genres are the engine's; the run is followed.
        pt(&mut r, PtCmd::Master);
        assert!(r.rt.state.status.contains("folder"), "{}", r.rt.state.status);
        assert!(r.rt.find("pt-genre-pop").is_some(), "the genres come from mastering.run's schema");
        pt(&mut r, PtCmd::Genre("pop".into()));
        let dir = std::env::temp_dir().join(format!("zr-w11-master-{}", std::process::id()));
        set(&mut r, "pt.master_dir", &dir.display().to_string());
        pt(&mut r, PtCmd::Master);
        let q = r.fe.requests().into_iter().rev().find(|q| q["cmd"] == "mastering.run").unwrap();
        assert_eq!((q["args"]["genre"].as_str(), q["args"]["out_dir"].as_str()), (Some("pop"), Some(dir.to_str().unwrap())));
        for _ in 0..100 {
            if text(&r, "pt-master-state").contains("completed") {
                break;
            }
            r.frames(10);
        }
        assert!(text(&r, "pt-master-state").contains("completed"), "{}", text(&r, "pt-master-state"));
        assert!(text(&r, "pt-cand-0").contains("-14.0 LUFS-I"), "{}", text(&r, "pt-cand-0"));
        names_ok(&r, "auto-master");
    }

    #[test]
    fn the_masking_report_reports_and_applies_one_cut_as_one_step() {
        let mut r = rig();
        pt(&mut r, PtCmd::Show(Some(PtView::Masking)));
        // The channels the two sample tracks play into.
        let ids: Vec<String> = r.fe.project().tracks.iter().filter(|t| t.kind == "sample").filter_map(|t| t.channel.clone()).collect();
        pt(&mut r, PtCmd::Report);
        assert!(r.rt.state.status.contains("two or more"), "{}", r.rt.state.status);
        pt(&mut r, PtCmd::Tick(ids[0].clone()));
        pt(&mut r, PtCmd::Tick(ids[1].clone()));
        pt(&mut r, PtCmd::Priority(ids[1].clone(), "front".into()));
        set(&mut r, "pt.threshold", "50");
        pt(&mut r, PtCmd::Report);
        assert!(r.rt.state.status.contains("outside 3 to 40"), "{}", r.rt.state.status);
        set(&mut r, "pt.threshold", "12");
        let d0 = depth(&r);
        pt(&mut r, PtCmd::Report);
        r.frames(4);
        r.settle();
        let clashes = r.rt.state.clashes().expect("the report");
        assert_eq!(clashes.len(), 1);
        assert_eq!(clashes[0]["target"], ids[0].as_str(), "the lower priority is cut");
        assert_eq!(depth(&r), d0, "a report changes nothing");
        names_ok(&r, "the masking report");
        pt(&mut r, PtCmd::Clash(0));
        pt(&mut r, PtCmd::Apply);
        r.frames(4);
        r.settle();
        assert_eq!(depth(&r), d0 + 1, "the cut is one undo step");
        assert_eq!(r.fe.apply("mixer.channel_eq", json!({"channel": ids[0]})).unwrap()["mid"], -6.0);
        // A changed tick makes the report stale.
        pt(&mut r, PtCmd::Tick(ids[1].clone()));
        assert!(r.rt.state.clashes().is_none(), "the old clashes are gone until Report runs again");
    }

    #[test]
    fn the_hardware_view_routes_pings_formats_and_pans_with_the_drawn_pad() {
        let mut r = rig();
        catalogue(&mut r);
        pt(&mut r, PtCmd::Show(Some(PtView::Hardware)));
        let ch = r.fe.project().channels.iter().find(|c| !c.master).unwrap().id.clone();
        pt(&mut r, PtCmd::Channel(ch.clone()));
        names_ok(&r, "the hardware view");
        let d0 = depth(&r);
        pt(&mut r, PtCmd::Output("3/4".into()));
        assert_eq!(r.fe.project().w11.hw[&ch].output, "3/4");
        assert_eq!(depth(&r), d0 + 1);
        // The ping is refused while the insert is off, in the engine's words; on, it measures.
        pt(&mut r, PtCmd::Ping);
        assert!(matches!(last(&r).1, RunState::Failed { .. }), "{:?}", last(&r));
        set(&mut r, "pt.send", "3/4");
        pt(&mut r, PtCmd::Insert(Some(true)));
        pt(&mut r, PtCmd::Ping);
        assert_eq!(done(&r)["ping"], "measuring");
        // Format from the engine's schema; the pad sends one position at the release.
        pt(&mut r, PtCmd::Format("5.1".into()));
        assert_eq!(r.fe.project().w11.format[&ch], "5.1");
        let n = r.fe.count("mixer.surround_pan");
        let (x, y) = r.rt.find("pt-pad").expect("the pad");
        r.rt.pointer_move(x, y);
        r.rt.pointer_down(x, y);
        for i in 1..=6 {
            r.rt.pointer_move(x + 6.0 * i as f32, y - 6.0 * i as f32);
            r.frames(1);
        }
        r.rt.pointer_up(x + 36.0, y - 36.0);
        r.settle();
        assert_eq!(r.fe.count("mixer.surround_pan"), n + 1, "one call at the release");
        let pan = &r.fe.project().w11.pan[&ch];
        assert!(pan.on && pan.x > 0.3 && pan.y > 0.3, "{pan:?}");
        // Arrow keys move the focused pad a step.
        r.rt.update(|_, tx| tx.focus("pt-pad".to_string(), true));
        r.frames(2);
        r.key(rune::Key::Left, rune::Mods::default());
        r.settle();
        assert!(r.fe.project().w11.pan[&ch].x < pan.x, "Left moved it left");
        // Downmix: out of range refused before sending; reset to the defaults.
        set(&mut r, "pt.center", "9");
        pt(&mut r, PtCmd::Downmix(false));
        assert!(r.rt.state.status.contains("outside"), "{}", r.rt.state.status);
        set(&mut r, "pt.center", "-6");
        pt(&mut r, PtCmd::Downmix(false));
        assert_eq!(r.fe.apply("mixer.downmix_options", json!({})).unwrap()["center_db"], -6.0);
        pt(&mut r, PtCmd::Downmix(true));
        assert!(r.fe.apply("mixer.downmix_options", json!({})).unwrap()["center_db"].as_f64().unwrap() > -3.1);
        names_ok(&r, "the surround view");
    }

    #[test]
    fn every_tools_view_fits_the_minimum_window_at_every_size_in_high_contrast() {
        use crate::prefs::{TEXT_SIZES, ThemeChoice};
        use crate::prefs_cmd::PrefsCmd;
        const MIN: (f32, f32) = (1100.0, 640.0);
        let mut r = rig();
        r.rt = {
            let app = std::mem::replace(&mut r.rt.state, App::new());
            let mut rt = rune::Runtime::new(app, crate::ui::view, MIN, rune::Env { system_dark: true, scale: 1.0 });
            rt.on_key = Some(crate::on_key);
            rt.poll = Some(crate::poll);
            rt
        };
        r.settle();
        catalogue(&mut r);
        let ch = r.fe.project().channels.iter().find(|c| !c.master).unwrap().id.clone();
        for z in TEXT_SIZES {
            r.run(Command::Prefs(PrefsCmd::Theme(ThemeChoice::HighContrast)));
            r.run(Command::Prefs(PrefsCmd::TextSize(*z)));
            r.run(Command::Prefs(PrefsCmd::Close));
            r.settle();
            for v in PtView::ALL {
                pt(&mut r, PtCmd::Show(Some(v)));
                match v {
                    PtView::Lists => pt(&mut r, PtCmd::List("release")),
                    PtView::Hardware => pt(&mut r, PtCmd::Channel(ch.clone())),
                    _ => {}
                }
                r.frames(3);
                let (w, h) = (MIN.0 / z + 1.0, MIN.1 / z + 1.0);
                let bad: Vec<String> = r.rt.elements().iter().filter(|e| !e.exiting && e.visible[2] > 0.5 && e.visible[3] > 0.5)
                    .filter(|e| { let q = e.visible; q[0] < -1.0 || q[1] < -1.0 || q[0] + q[2] > w || q[1] + q[3] > h })
                    .take(6).map(|e| format!("{:?} {:?}", e.key, e.visible)).collect();
                assert!(bad.is_empty(), "{v:?} at {z}: drawn outside the window: {bad:#?}");
            }
        }
    }

    #[test]
    fn the_render_question_offers_surround_the_song_without_its_extra_bar_and_an_exact_span() {
        use crate::export::{ExportCmd, RangeChoice};
        let mut r = rig();
        let dir = std::env::temp_dir().join(format!("zr-w11-render-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let ex = |r: &mut Rig, c: ExportCmd| {
            r.run(Command::Export(c));
            r.settle();
        };
        ex(&mut r, ExportCmd::Open);
        ex(&mut r, ExportCmd::Channels("surround".into()));
        ex(&mut r, ExportCmd::Path(dir.join("s.wav").display().to_string()));
        names_ok(&r, "the render question with its channels");
        ex(&mut r, ExportCmd::Start);
        for _ in 0..200 {
            if r.rt.state.engine.renderer_ref().is_some_and(|x| !x.running() && x.last.is_some()) { break; }
            r.frames(5);
        }
        let q = r.fe.requests().into_iter().rev().find(|q| q["cmd"] == "render.render").unwrap();
        assert_eq!(q["args"]["channels"], "surround");
        let last = r.rt.state.engine.renderer_ref().unwrap().last.clone().unwrap();
        assert!(crate::export::sentence(&last.req, &last.outcome).contains("surround master"), "the engine's refusal on a stereo master: {}", crate::export::sentence(&last.req, &last.outcome));
        // The song without its extra bar: exactly 0 .. the last clip's end.
        ex(&mut r, ExportCmd::Open);
        ex(&mut r, ExportCmd::Channels("stereo".into()));
        ex(&mut r, ExportCmd::Range(RangeChoice::SongExact));
        ex(&mut r, ExportCmd::Path(dir.join("exact.wav").display().to_string()));
        ex(&mut r, ExportCmd::Start);
        r.frames(20);
        r.settle();
        let q = r.fe.requests().into_iter().rev().find(|q| q["cmd"] == "render.render").unwrap();
        assert_eq!((q["args"]["start_ticks"].as_i64(), q["args"]["end_ticks"].as_i64(), q["args"].get("channels")), (Some(0), Some(768), None), "{q}");
        // Range > Render Range: the range's exact ticks.
        r.rt.update(|s, _| s.arr.range = Some(crate::arrange_model::Range { start: 240, end: 1680, tracks: vec![] }));
        r.run(Command::Arr(crate::arrange_cmd::ArrCmd::RangeOut(true)));
        r.settle();
        ex(&mut r, ExportCmd::Path(dir.join("span.wav").display().to_string()));
        ex(&mut r, ExportCmd::Start);
        r.frames(20);
        r.settle();
        let q = r.fe.requests().into_iter().rev().find(|q| q["cmd"] == "render.render").unwrap();
        assert_eq!((q["args"]["start_ticks"].as_i64(), q["args"]["end_ticks"].as_i64()), (Some(24), Some(168)), "{q}");
        let _ = std::fs::remove_dir_all(dir);
    }
}
