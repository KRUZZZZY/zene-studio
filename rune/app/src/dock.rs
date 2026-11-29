//! The bottom dock: labelled tabs for the mixer, the piano roll and recording.

use rune::{Cursor, El, col, icon, row};

use crate::command::Command;
use crate::icons;
use crate::state::*;
use crate::theme::*;
use crate::ui::{icon_button, label, on_cmd};

pub const DOCK_H: f32 = 256.0;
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
            DockTab::W4(p) => Command::Tools(crate::tools_ui::TCmd::Show(p)),
        })
    };
    let side = match s.dock_tab {
        DockTab::Mixer => label(s.engine.meters_note(), T_SMALL, t.text_faint),
        DockTab::PianoRoll => match crate::roll::side_text(s) {
            Some(text) => label(text, T_SMALL, t.text_dim).key("pr-side"),
            None => label("No clip open", T_SMALL, t.text_faint),
        },
        DockTab::Record => label(crate::record_ui::side_text(s), T_SMALL, t.text_dim).key("record-side"),
        DockTab::W4(p) => label(crate::tools_panels::side_text(s, p), T_SMALL, t.text_dim).key("w4-side"),
    };
    // The tabs are one Tab stop (the open one); Left and Right move between them and open them.
    let list = row().key("dock-tabs").role("tablist").label("Dock").focus_group().center_y().h(TABS_H)
        .child(tab("Mixer", &icons::SLIDERS_VERTICAL, DockTab::Mixer, "tab-mixer"))
        .child(tab("Piano Roll", &icons::PIANO, DockTab::PianoRoll, "tab-piano-roll"))
        .child(tab("Record", &icons::MIC, DockTab::Record, "tab-record"))
        .child(tab("Launcher", &icons::GRID_2X2, DockTab::W4(crate::tools_ui::Panel::Launcher), "tab-launcher"))
        .child(tab("Steps", &icons::DRUM, DockTab::W4(crate::tools_ui::Panel::Steps), "tab-steps"))
        .child(tab("Harmony", &icons::GUITAR, DockTab::W4(crate::tools_ui::Panel::Harmony), "tab-harmony"));
    let tabs = row().center_y().w_full().h(TABS_H).fill(t.bar).border_sides([1.0, 0.0, 1.0, 0.0], t.line)
        .child(list)
        .child(row().grow(1.0).min_w(0.0).px(12.0).child(side.truncate().grow(1.0).min_w(0.0)))
        .child(on_cmd(icon_button(t, &icons::CHEVRON_DOWN, "Hide the dock").key("dock-hide").h(22.0).fill(rune::Color::TRANSPARENT).mr(6.0), Command::ToggleDock));
    let body = match s.dock_tab {
        DockTab::Mixer => crate::mixer::view(s, t),
        DockTab::PianoRoll => col().key("piano-roll").role("region").label("Piano roll").grow(1.0).min_h(0.0).w_full().child(crate::roll::view(s, t)),
        DockTab::Record => crate::record_ui::view(s, t),
        DockTab::W4(p) => crate::tools_panels::panel_view(s, t, p),
    };
    col().key("dock").w_full().h(DOCK_H).fill(t.panel).child(tabs).child(body)
}

