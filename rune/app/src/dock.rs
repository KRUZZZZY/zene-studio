//! The bottom dock: labelled tabs for the mixer, the piano roll and recording.

use rune::{Cursor, El, col, icon, row};

use crate::command::Command;
use crate::icons;
use crate::state::*;
use crate::theme::*;
use crate::ui::{icon_button, label, on_cmd};

pub const DOCK_H: f32 = 256.0;
/// The least the dock gives way to: its tab strip and a few rows of its panel.
pub const DOCK_MIN: f32 = 120.0;
const TABS_H: f32 = 30.0;

pub fn view(s: &App, t: &Theme) -> El {
    let tab = |name: &str, ic: &'static rune::Icon, which: DockTab, key: &str| {
        let on = s.dock_tab == which;
        let b = row().key(key).center().gap(6.0).h(TABS_H).px(12.0).role("tab").focus_selected(on).focusable(true).cursor(Cursor::Pointer)
            .child(icon(ic, 14.0).color(if on { t.text } else { t.text_faint }))
            .child(label(name, if on { T_STRONG } else { T_BODY }, if on { t.text } else { t.text_dim }));
        // The open tab is bold and underlined; colour is not what marks it.
        let b = if on { b.border_sides([0.0, 0.0, 2.0, 0.0], t.accent).fill(t.panel) } else { b.hover(t.control_hover) };
        on_cmd(b, match which {
            DockTab::Mixer => Command::ShowMixer,
            DockTab::PianoRoll => Command::ShowPianoRoll,
            DockTab::Record => Command::ShowRecord,
            DockTab::Routing => Command::Desk(crate::desk::DeskCmd::Show(false)),
            DockTab::Devices => Command::Desk(crate::desk::DeskCmd::Show(true)),
            DockTab::Arrange => Command::Arr(crate::arrange_cmd::ArrCmd::ShowPanel),
            DockTab::W4(p) => Command::Tools(crate::tools_ui::TCmd::Show(p)),
            DockTab::Project => Command::Proj(crate::proj::ProjCmd::Show(None)),
            DockTab::Tools => Command::Pt(crate::ptools::PtCmd::Show(None)),
            DockTab::Studio => Command::Studio(crate::studio::StudioCmd::Show(None)),
            DockTab::W10(p) => Command::W10(crate::w10::W10Cmd::Show(p)),
            DockTab::W16(p) => Command::W16(crate::w16::W16Cmd::Show(p)),
            tab => Command::Surface(crate::surface_ui::SurfaceCmd::Show(tab)),
        })
    };
    let side = match s.dock_tab {
        DockTab::Mixer => label(s.engine.meters_note(), T_SMALL, t.text_faint),
        DockTab::PianoRoll => match crate::roll::side_text(s) {
            Some(text) => label(text, T_SMALL, t.text_dim).key("pr-side"),
            None => label("No clip open", T_SMALL, t.text_faint),
        },
        DockTab::Record => label(crate::record_ui::side_text(s), T_SMALL, t.text_dim).key("record-side"),
        DockTab::Routing | DockTab::Devices => label(crate::desk_ui::side_text(s), T_SMALL, t.text_dim).key("desk-side"),
        DockTab::Arrange => label(crate::arrange_view::side_text(s), T_SMALL, t.text_dim).key("arrange-side"),
        DockTab::W4(p) => label(crate::tools_panels::side_text(s, p), T_SMALL, t.text_dim).key("w4-side"),
        DockTab::Project => label(crate::proj_ui::side_text(s), T_SMALL, t.text_dim).key("proj-side"),
        DockTab::Tools => label(crate::ptools_ui::side_text(s), T_SMALL, t.text_dim).key("tools-side"),
        DockTab::Studio => label("Live code, collaboration, sync, controllers, ramps, accessibility check", T_SMALL, t.text_dim).key("studio-side"),
        DockTab::W10(p) => label(crate::w10_ui::side_text(s, p), T_SMALL, t.text_dim).key("w10-side"),
        DockTab::W16(p) => label(crate::w16_ui::side_text(s, p), T_SMALL, t.text_dim).key("w16-side"),
        DockTab::Commands => label(s.surface_ui.cmd.clone().unwrap_or_else(|| "Every engine command, with a form".into()), T_SMALL, t.text_dim).key("commands-side"),
        _ => label(crate::shell_ui::side_text(s), T_SMALL, t.text_dim).key("shell-side"),
    };
    // The tabs are one Tab stop (the open one); Left and Right move between them and open them.
    let mut list = row().key("dock-tabs").role("tablist").label("Dock").focus_group().center_y().h(TABS_H)
        .child(tab("Mixer", &icons::SLIDERS_VERTICAL, DockTab::Mixer, "tab-mixer"))
        .child(tab("Piano Roll", &icons::PIANO, DockTab::PianoRoll, "tab-piano-roll"))
        .child(tab("Record", &icons::MIC, DockTab::Record, "tab-record"))
        .child(tab("Routing", &icons::SLIDERS_HORIZONTAL, DockTab::Routing, "tab-routing"))
        .child(tab("Devices", &icons::PIANO, DockTab::Devices, "tab-devices"))
        .child(tab("Arrangement", &icons::LAYERS, DockTab::Arrange, "tab-arrange"))
        .child(tab("Launcher", &icons::GRID_2X2, DockTab::W4(crate::tools_ui::Panel::Launcher), "tab-launcher"))
        .child(tab("Steps", &icons::DRUM, DockTab::W4(crate::tools_ui::Panel::Steps), "tab-steps"))
        .child(tab("Harmony", &icons::GUITAR, DockTab::W4(crate::tools_ui::Panel::Harmony), "tab-harmony"))
        .child(tab("Takes", &icons::LAYERS, DockTab::W4(crate::tools_ui::Panel::Takes), "tab-takes"))
        .child(tab("Sample", &icons::MIC, DockTab::W4(crate::tools_ui::Panel::Sample), "tab-sample"))
        .child(tab("Audio", &icons::SLIDERS_HORIZONTAL, DockTab::W4(crate::tools_ui::Panel::Audio), "tab-audio"))
        .child(tab("Rec Options", &icons::MIC, DockTab::W4(crate::tools_ui::Panel::Capture), "tab-capture"))
        // W10: the manual and the large clock (every platform; the track manager needs an engine).
        .child(tab("Manual", &icons::LIBRARY, DockTab::W10(crate::w10::Tab::Manual), "tab-manual"))
        .child(tab("Clock", &icons::TIMER, DockTab::W10(crate::w10::Tab::Clock), "tab-clock"))
        // W16: the item lists (every platform: the demo's clips and notes list too) and the project notes.
        .child(tab("Lists", &icons::LIST_FILTER, DockTab::W16(crate::w16::Tab::Lists), "tab-lists"))
        .child(tab("Notes", &icons::LIBRARY, DockTab::W16(crate::w16::Tab::Notes), "tab-notes"))
        .child(tab("Workspace", &icons::SETTINGS, DockTab::W16(crate::w16::Tab::Workspace), "tab-workspace"));
    // The engine's shell panels (W1): only with an engine (the demo has no command surface).
    if s.engine.surface().is_some() {
        list = list.child(tab("Commands", &icons::SEARCH, DockTab::Commands, "tab-commands"))
            .child(tab("Tasks", &icons::TIMER, DockTab::Tasks, "tab-tasks"))
            .child(tab("History", &icons::UNDO_2, DockTab::History, "tab-history"))
            .child(tab("Workflows", &icons::REPEAT, DockTab::Workflows, "tab-workflows"))
            .child(tab("CPU", &icons::INFO, DockTab::Cpu, "tab-cpu"))
            .child(tab("Project", &icons::FOLDER, DockTab::Project, "tab-project"))
            .child(tab("Tools", &icons::SLIDERS_HORIZONTAL, DockTab::Tools, "tab-tools"))
            .child(tab("Studio", &icons::REPEAT, DockTab::Studio, "tab-studio"))
            .child(tab("Track Manager", &icons::LIST_FILTER, DockTab::W10(crate::w10::Tab::Tracks), "tab-tracks"))
            .child(tab("Library", &icons::LIBRARY, DockTab::W10(crate::w10::Tab::Library), "tab-library"));
    }
    // Thirteen tabs with an engine do not fit a narrow dock: the tab strip scrolls sideways (a focused
    // tab is scrolled into view; Left/Right reach every tab), the hide button stays in place.
    let list = list.scroll_x().shrink().min_w(0.0);
    let tabs = row().center_y().w_full().h(TABS_H).fill(t.bar).border_sides([1.0, 0.0, 1.0, 0.0], t.line)
        .child(list)
        .child(row().grow(1.0).min_w(0.0).px(12.0).child(side.truncate().grow(1.0).min_w(0.0)))
        .child(on_cmd(icon_button(t, &icons::CHEVRON_DOWN, "Hide the dock").key("dock-hide").h(22.0).fill(rune::Color::TRANSPARENT).mr(6.0), Command::ToggleDock));
    let body = body(s, t, s.dock_tab);
    // At most DOCK_H tall (in the Mix and Edit views (W10) it fills the centre); in a short window it gives way.
    let fill = crate::w10::dock_fills(s);
    let dock = col().key("dock").w_full().shrink().min_h(DOCK_MIN).fill(t.panel);
    let dock = if fill { dock.grow(1.0).min_h(0.0) } else { dock.h(DOCK_H) };
    dock.child(tabs)
        .child(col().key("dock-body").grow(1.0).min_h(0.0).w_full().scroll(rune::ScrollSpec { stick_bottom: false }).child(body))
}

/// A dock panel's body (also shown floating, W10).
pub fn body(s: &App, t: &Theme, tab: DockTab) -> El {
    match tab {
        DockTab::Mixer => crate::mixer::view(s, t),
        DockTab::PianoRoll => col().key("piano-roll").role("region").label("Piano roll").grow(1.0).min_h(0.0).w_full().child(crate::roll::view(s, t)),
        DockTab::Record => crate::record_ui::view(s, t),
        DockTab::Commands => crate::surface_ui::view(s, t),
        DockTab::Tasks => crate::shell_ui::tasks_view(s, t),
        DockTab::History => crate::shell_ui::history_view(s, t),
        DockTab::Workflows => crate::shell_ui::workflows_view(s, t),
        DockTab::Cpu => crate::shell_ui::cpu_view(s, t),
        DockTab::Routing => crate::desk_ui::view(s, t),
        DockTab::Devices => crate::devices_ui::view(s, t),
        DockTab::Arrange => crate::arrange_view::view(s, t),
        DockTab::W4(p) => crate::tools_panels::panel_view(s, t, p),
        DockTab::Project => crate::proj_ui::view(s, t),
        DockTab::Tools => crate::ptools_ui::view(s, t),
        DockTab::Studio => crate::studio_ui::view(s, t),
        DockTab::W10(p) => crate::w10_ui::panel_view(s, t, p),
        DockTab::W16(p) => crate::w16_ui::panel_view(s, t, p),
    }
}
