//! The bottom dock: two labelled tabs, the mixer and the piano roll.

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
        let b = row().key(key).center().gap(6.0).h(TABS_H).px(12.0).role("tab").checked(on).focusable(true).cursor(Cursor::Pointer)
            .child(icon(ic, 14.0).color(if on { t.text } else { t.text_faint }))
            .child(label(name, if on { T_STRONG } else { T_BODY }, if on { t.text } else { t.text_dim }));
        // The open tab is bold and underlined; colour is not what marks it.
        let b = if on { b.border_sides([0.0, 0.0, 2.0, 0.0], t.accent).fill(t.panel) } else { b.hover(t.control_hover) };
        on_cmd(b, if which == DockTab::Mixer { Command::ShowMixer } else { Command::ShowPianoRoll })
    };
    let side = match s.dock_tab {
        DockTab::Mixer => label(s.engine.meters_note(), T_SMALL, t.text_faint),
        DockTab::PianoRoll => match crate::roll::side_text(s) {
            Some(text) => label(text, T_SMALL, t.text_dim).key("pr-side"),
            None => label("No clip open", T_SMALL, t.text_faint),
        },
    };
    let tabs = row().center_y().w_full().h(TABS_H).fill(t.bar).border_sides([1.0, 0.0, 1.0, 0.0], t.line)
        .child(tab("Mixer", &icons::SLIDERS_VERTICAL, DockTab::Mixer, "tab-mixer"))
        .child(tab("Piano Roll", &icons::PIANO, DockTab::PianoRoll, "tab-piano-roll"))
        .child(row().grow(1.0).min_w(0.0).px(12.0).child(side.truncate().grow(1.0).min_w(0.0)))
        .child(on_cmd(icon_button(t, &icons::CHEVRON_DOWN, "Hide the dock").key("dock-hide").h(22.0).fill(rune::Color::TRANSPARENT).mr(6.0), Command::ToggleDock));
    let body = match s.dock_tab {
        DockTab::Mixer => crate::mixer::view(s, t),
        DockTab::PianoRoll => crate::roll::view(s, t),
    };
    col().key("dock").w_full().h(DOCK_H).fill(t.panel).child(tabs).child(body)
}

