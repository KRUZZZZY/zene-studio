//! W17: a bus strip's own menu in the Mixer, with the one entry the Qt mixer's channel menu keeps for a bus
//! (`MixerBusFreezeMenu.cpp`): Freeze bus renders what the bus plays and plays the render instead
//! (`freeze.bus`), Unfreeze bus plays its inputs live again (`freeze.unfreeze_bus`). Each is one undo step, and
//! what the engine refuses (nothing routed in, frozen already) is said in its words.
//!
//! Which strips are buses and which are frozen is `bus.list`'s answer: a plain mixer channel has no such menu, as
//! in Qt. It opens from the strip's kind line (a button, by pointer or keyboard) or a right-click on the strip,
//! and closes with Escape or a press anywhere else.

use rune::{Cursor, El, el, row};
use serde_json::json;

use crate::command::Command;
use crate::desk_ui::act;
use crate::model::TrackId;
use crate::state::*;
use crate::theme::*;
use crate::ui::{label, on_do};

/// The bus a strip stands for: its channel id, and whether it is frozen. `None`: not a bus.
pub fn bus(s: &App, id: TrackId) -> Option<(String, bool)> {
    let ch = s.engine.mixer_view()?.strip(id)?.channel.clone()?;
    let v = s.engine.desk()?.get("bus.list", &json!({}))?;
    v["buses"].as_array()?.iter().find(|b| b["id"] == ch.as_str()).map(|b| (ch, b["frozen"] == true))
}

/// The strip's kind line as the button that opens the menu.
pub fn opener(t: &Theme, id: TrackId, name: &str, frozen: bool, line: El) -> El {
    let what = format!("Bus menu of {name}{}", if frozen { ", frozen" } else { "" });
    on_do(row().key(format!("bus-menu-{id}")).h(TARGET).px(4.0).radius(4.0).center_y().role("button").focusable(true).cursor(Cursor::Pointer).hover(t.control_hover)
        .label(what).help("Freeze or unfreeze this bus (also a right-click on the strip)").child(line), move |s| open(s, id, None))
}

/// Open the menu of a strip, at a point of the window or where the pointer is.
pub fn open(s: &mut App, id: TrackId, at: Option<[f32; 2]>) {
    let [x, y] = at.unwrap_or_else(|| crate::roll_tools_ui::menu_at(s));
    let [w, h] = if s.rollx.window[0] > 0.0 { s.rollx.window } else { [1100.0, 640.0] };
    s.desk.bus_menu = bus(s, id).map(|_| (id, [x.min(w - 184.0).max(0.0), y.min(h - 72.0).max(0.0)]));
}

/// The open menu, over everything else.
pub fn layer(s: &App, t: &Theme) -> Option<El> {
    let (id, [x, y]) = s.desk.bus_menu?;
    let (ch, frozen) = bus(s, id)?;
    let name = s.project.track(id).map_or(ch.clone(), |b| b.name.clone());
    let (text, cmd, step) = if frozen { ("Unfreeze bus", "freeze.unfreeze_bus", "Unfreeze Bus") } else { ("Freeze bus", "freeze.bus", "Freeze Bus") };
    let go: Command = act(cmd, json!({"channel": ch}), step);
    let item = row().key("bus-menu-freeze").role("menuitem").focusable(true).cursor(Cursor::Pointer).h(TARGET).px(6.0).radius(4.0).center_y().label(format!("{text}: {name}")).hover(t.control_hover)
        .child(label(text, T_BODY, t.text)).on_press(move |s: &mut App| { s.desk.bus_menu = None; s.run(go.clone()); });
    let menu = rune::col().key("bus-menu").role("menu").label(format!("Bus {name}")).absolute(x, y).w(180.0).padding(4.0).gap(1.0).radius(6.0).fill(t.panel).border(1.0, t.line)
        .child(crate::ui::section(t, &name)).child(item);
    let close = el().key("bus-menu-close").pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0)).hit().a11y_hidden().on_press(|s: &mut App| s.desk.bus_menu = None);
    Some(el().key("bus-menu-layer").pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0)).child(close).child(menu))
}
