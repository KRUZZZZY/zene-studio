//! The shell fits its own minimum window at every interface size it offers (integration, wave 2):
//! at 90, 100, 110, 125 and 150% (Rune's page zoom: the view lays out in a window 1/k as many points
//! across) and in every theme, with every dock tab open and with each modal open (Preferences, the
//! Open and Save As questions, the render question, W8's crossfade editor, the menus and the
//! palette), nothing visible is drawn outside the window.

#[cfg(not(unix))]
#[test]
fn fit_tests_skipped_on_this_platform() {
    eprintln!("SKIPPED: the shell-fit tests need the unix-socket transport (an engine shows every dock tab); Windows is Q050-524");
}

#[cfg(unix)]
mod unix {
    use zene_link::fake::project::FProject;

    use crate::arrange_tests::unix::Rig;
    use crate::command::Command;
    use crate::prefs::{THEMES, TEXT_SIZES, ThemeChoice};
    use crate::prefs_cmd::PrefsCmd;
    use crate::state::*;

    const MIN: (f32, f32) = (1100.0, 640.0);

    fn rig() -> Rig {
        let names: Vec<String> = ["Bass", "Keys"].iter().map(|s| s.to_string()).collect();
        rig_of(FProject::with_tracks(&names, 120))
    }

    fn rig_of(p: FProject) -> Rig {
        let mut r = Rig::new(p);
        r.settle();
        r.rt = {
            let app = std::mem::replace(&mut r.rt.state, App::new());
            let mut rt = rune::Runtime::new(app, crate::ui::view, MIN, rune::Env { system_dark: true, scale: 1.0 });
            rt.on_key = Some(crate::on_key);
            rt.poll = Some(crate::poll);
            rt
        };
        r.settle();
        r
    }

    fn look(r: &mut Rig, theme: ThemeChoice, z: f32) {
        r.run(Command::Prefs(PrefsCmd::Theme(theme)));
        r.run(Command::Prefs(PrefsCmd::TextSize(z)));
        r.run(Command::Prefs(PrefsCmd::Close));
        r.settle();
        assert!((r.rt.zoom() - z).abs() < 1e-4);
    }

    /// Every visible element inside the zoomed window (a pixel of rounding allowed).
    fn inside(r: &Rig, z: f32, stage: &str) {
        let (w, h) = (MIN.0 / z + 1.0, MIN.1 / z + 1.0);
        let bad: Vec<String> = r.rt.elements().iter().filter(|e| !e.exiting && e.visible[2] > 0.5 && e.visible[3] > 0.5)
            .filter(|e| { let v = e.visible; v[0] < -1.0 || v[1] < -1.0 || v[0] + v[2] > w || v[1] + v[3] > h })
            .take(6).map(|e| format!("{:?} {:?} {:?}", e.key, e.label, e.visible)).collect();
        assert!(bad.is_empty(), "{stage} at {}%: drawn outside the {:.0}x{:.0} window: {bad:#?}", (z * 100.0).round(), w - 1.0, h - 1.0);
    }

    #[test]
    fn the_shell_fits_the_minimum_window_at_every_size_and_theme() {
        let mut r = rig();
        r.rt.update(|s, _| s.show_dock = true);
        for (theme, _, name) in THEMES {
            for z in TEXT_SIZES {
                look(&mut r, *theme, *z);
                inside(&r, *z, &format!("{name}, the mixer"));
            }
        }
    }

    #[test]
    fn every_dock_tab_fits_the_minimum_window_at_every_size() {
        let mut r = rig();
        let tabs: Vec<DockTab> = {
            let mut v = vec![DockTab::Mixer, DockTab::PianoRoll, DockTab::Record, DockTab::Routing, DockTab::Devices, DockTab::Arrange, DockTab::Commands, DockTab::Tasks, DockTab::History, DockTab::Workflows, DockTab::Cpu, DockTab::Project, DockTab::Tools, DockTab::Studio];
            use crate::tools_ui::Panel;
            v.extend([Panel::Launcher, Panel::Steps, Panel::Harmony, Panel::Takes, Panel::Sample, Panel::Audio, Panel::Capture].map(DockTab::W4));
            // W10: the manual, the large clock and the track manager.
            v.extend([crate::w10::Tab::Manual, crate::w10::Tab::Clock, crate::w10::Tab::Tracks, crate::w10::Tab::Library].map(DockTab::W10));
            // W16 (wave 4): the item lists.
            v.extend([crate::w16::Tab::Lists, crate::w16::Tab::Notes, crate::w16::Tab::Workspace].map(DockTab::W16));
            v
        };
        for z in TEXT_SIZES {
            look(&mut r, ThemeChoice::HighContrast, *z);
            for tab in &tabs {
                let tab = *tab;
                r.rt.update(move |s, _| {
                    s.show_dock = true;
                    s.dock_tab = tab;
                });
                r.settle();
                inside(&r, *z, &format!("{tab:?}"));
            }
        }
    }

    /// W9: every view of the Devices panel (the wave-3 ones included) at the minimum window, with
    /// content in them: an instrument's panel, device cards with a More section open, a rack with
    /// macros (the XY pad) and a zone, the chain canvas with a device selected.
    #[test]
    fn every_devices_view_fits_the_minimum_window_at_every_size() {
        let names: Vec<String> = ["Bass", "Keys"].iter().map(|s| s.to_string()).collect();
        let mut p = FProject::with_tracks(&names, 120);
        p.instruments.insert(p.tracks[0].id.clone(), zene_link::fake::mixer::instrument("tripleoscillator"));
        let ch = p.tracks[0].channel.clone().unwrap();
        let j = |v: serde_json::Value| v;
        let fx = p.edit("plugin.load", &j(serde_json::json!({"target": ch, "device": "dev-10"}))).unwrap().unwrap()["id"].as_str().unwrap().to_string();
        p.edit("plugin.load", &j(serde_json::json!({"target": ch, "device": "dev-15"}))).unwrap();
        for n in ["X", "Y"] {
            p.edit("rack.macro_add", &j(serde_json::json!({"channel": ch, "name": n}))).unwrap();
        }
        p.edit("rack.add_chain", &j(serde_json::json!({"channel": ch}))).unwrap();
        p.edit("rack.zone_add", &j(serde_json::json!({"channel": ch, "chain": 1, "low_key": 36, "high_key": 59}))).unwrap();
        let mut r = rig_of(p);
        let bass = r.rt.state.project.tracks[0].id;
        r.run(Command::SelectTrack(bass));
        r.rt.update(move |s, _| { s.desk.choose("card-more", &format!("{ch};{fx}")); s.desk.rack.node = Some(1); });
        for z in TEXT_SIZES {
            look(&mut r, ThemeChoice::HighContrast, *z);
            for (v, _) in crate::devices_w9::VIEWS {
                r.run(Command::Desk(crate::desk::DeskCmd::View(v)));
                r.settle();
                inside(&r, *z, &format!("Devices {v}"));
            }
        }
        assert!(r.rt.find("xy-pad").is_none(), "the last view shown is not the rack");
        r.run(Command::Desk(crate::desk::DeskCmd::View("rack")));
        r.settle();
        assert!(r.rt.find("xy-pad").is_some(), "the views were shown with their content");
    }

    #[test]
    fn every_modal_fits_the_minimum_window_at_every_size() {
        let mut r = rig();
        for z in TEXT_SIZES {
            look(&mut r, ThemeChoice::Dark, *z);
            for (page, _, _) in crate::prefs::PAGES {
                r.run(Command::Prefs(PrefsCmd::Open(*page)));
                r.settle();
                inside(&r, *z, &format!("Preferences {page:?}"));
            }
            r.run(Command::Prefs(PrefsCmd::Close));
            for (_, key) in crate::ui::MENUS {
                let m = crate::ui::MENUS.iter().find(|x| x.1 == key).unwrap().0;
                r.run(Command::OpenMenu(m));
                r.frames(3);
                inside(&r, *z, &format!("the {key} menu"));
                r.run(Command::CloseOverlays);
            }
            // W8's crossfade editor: bounded by the window, and modal (a Delete behind it does nothing).
            r.rt.update(|s, _| s.arr.xfade = Some(crate::crossfade::XfadeUi { out: 1, inc: 2, overlap: 480, out_len: 480, in_len: 480, out_shape: "linear".into(), in_shape: "linear".into(), mode: "clamp" }));
            r.frames(3);
            inside(&r, *z, "the crossfade editor");
            let tracks = r.rt.state.project.tracks.len();
            r.rt.update(|s, _| s.sel = Selection::Track(s.project.tracks[0].id));
            r.rt.key(rune::KeyEvent { key: rune::Key::Delete, mods: rune::Mods::default() });
            r.frames(2);
            r.settle();
            assert_eq!(r.rt.state.project.tracks.len(), tracks, "nothing behind the crossfade editor took the key");
            r.rt.key(rune::KeyEvent { key: rune::Key::Escape, mods: rune::Mods::default() });
            r.frames(2);
            assert!(r.rt.state.arr.xfade.is_none(), "Escape closes it");
            r.run(Command::OpenPalette);
            r.frames(2);
            inside(&r, *z, "the command palette");
            r.run(Command::CloseOverlays);
            // W10: a floating panel, the tool menu and the Manual.
            r.rt.update(|s, _| { s.show_dock = true; s.dock_tab = DockTab::W10(crate::w10::Tab::Manual); });
            r.run(Command::W10(crate::w10::W10Cmd::Float));
            r.run(Command::W10(crate::w10::W10Cmd::ToolMenu));
            r.run(Command::W10(crate::w10::W10Cmd::More(crate::w10_more::MoreCmd::ToolsMenu)));
            r.settle();
            inside(&r, *z, "a floating panel, the tool menu and the Tools menu");
            r.run(Command::W10(crate::w10::W10Cmd::More(crate::w10_more::MoreCmd::ToolsMenu)));
            r.run(Command::W10(crate::w10::W10Cmd::ToolMenu));
            r.run(Command::W10(crate::w10::W10Cmd::Float));
            r.settle();
            for (c, name, ok) in [(Command::OpenProject, "the Open question", "dialog-ok"), (Command::SaveAs, "the Save As question", "dialog-ok"), (Command::Export(crate::export::ExportCmd::Open), "the render question", "render-start")] {
                r.run(c);
                r.settle();
                inside(&r, *z, name);
                // Its answer is reachable: focused, it is scrolled into the window.
                r.rt.update(move |_, tx| tx.focus(ok, true));
                r.frames(3);
                let v = r.rt.elements().iter().find(|e| e.key.as_deref() == Some(ok)).map(|e| e.visible).unwrap_or_else(|| panic!("{name}: no {ok}"));
                assert!(v[2] > 1.0 && v[3] > 1.0 && v[1] + v[3] <= MIN.1 / z + 1.0, "{name} at {z}: {ok} is not on screen when focused: {v:?}");
                r.run(Command::DialogCancel);
                r.run(Command::Export(crate::export::ExportCmd::CloseDialog));
                r.settle();
            }
        }
    }
}
