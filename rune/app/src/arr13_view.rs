//! W13: the View view, the arranger's remaining small Qt entries: the **ruler lanes** shown under the
//! bar ruler (`arrangement.ruler_lanes`), the **navigator** (`arrangement.navigator`), a second tool
//! on a **modifier key** (`arrangement.modifier_tools`; the tools are the engine's own list), the
//! **time range** with Clear (Rune's own and, with `range.clear`, the engine's), and the **MIDI
//! panic** (`transport.panic`). The three view settings are the engine's preferences (its
//! configuration, shared with the Qt window): this panel shows and sets them; Rune's own ruler does
//! not hide a lane by them.

use rune::{El, row};
use serde_json::{Value, json};

use crate::arr13::{beats, read, say};
use crate::desk::DeskView;
use crate::command::Command;
use crate::desk_ui::{act, btn, chip, column, note};
use crate::state::*;
use crate::theme::*;
use crate::ui::label;

pub const RULER_LANES: [&str; 4] = ["sections", "markers", "tempo", "chords"];
pub const MODIFIERS: [&str; 3] = ["alt", "ctrl", "shift"];

pub fn wants() -> Vec<(String, Value)> {
    ["arrangement.ruler_lanes", "arrangement.navigator", "arrangement.modifier_tools", "range.get"].iter().map(|c| read(c, json!({}))).collect()
}

fn ruler_col(t: &Theme, d: &DeskView) -> El {
    let mut c = column(t, "v13-ruler", "Ruler lanes and navigator", Some(260.0));
    if let Some(v) = d.get("arrangement.ruler_lanes", &json!({})) {
        let mut r = row().gap(3.0).flex_wrap().role("group").label("Ruler lanes shown");
        for k in RULER_LANES {
            let on = v[k] == true;
            r = r.child(chip(t, format!("v13-ruler-{k}"), k, format!("Ruler lane {k}: {}", if on { "shown" } else { "hidden" }), on, act("arrangement.ruler_lanes", json!({k: !on}), "Ruler Lanes")));
        }
        c = c.child(r);
    }
    if let Some(v) = d.get("arrangement.navigator", &json!({})) {
        let on = v["visible"] == true;
        c = c.child(chip(t, "v13-navigator".into(), "Navigator", format!("Navigator under the arranger: {}", if on { "shown" } else { "hidden" }), on, act("arrangement.navigator", json!({"visible": !on}), "Navigator")));
    }
    c.child(note(t, "These are the engine's view preferences (kept in its configuration)."))
}

fn modifier_col(t: &Theme, d: &DeskView) -> El {
    let tools = d.choices("arrangement.set_tool", "tool");
    let binds = d.get("arrangement.modifier_tools", &json!({})).map(|v| v["bindings"].clone()).unwrap_or(Value::Null);
    let mut c = column(t, "v13-modifiers", "Modifier tools", Some(380.0)).child(note(t, "While the key is held over the arranger its tool is the one lit; letting go puts the previous tool back."));
    for m in MODIFIERS {
        let cur = binds[m].as_str().unwrap_or("");
        let mut r = row().gap(3.0).flex_wrap().center_y().role("radiogroup").label(format!("Tool while {m} is held")).child(label(m, T_SMALL, t.text_dim).w(34.0))
            .child(chip(t, format!("v13-mod-{m}-none"), "none", format!("{m}: no tool"), cur.is_empty(), act("arrangement.modifier_tools", json!({m: ""}), "Modifier Tool")));
        for tool in &tools {
            r = r.child(chip(t, format!("v13-mod-{m}-{tool}"), tool, format!("{m}: the {tool} tool"), cur == tool, act("arrangement.modifier_tools", json!({m: tool}), "Modifier Tool")));
        }
        c = c.child(r);
    }
    c
}

fn range_col(s: &App, t: &Theme, d: &DeskView) -> El {
    let mut c = column(t, "v13-range", "Time range and panic", Some(280.0));
    // Rune's own range (the one its Range menu works on; the engine is given it with each operation).
    let clear = |go: Command| btn(t, "v13-range-clear".into(), "Clear range", "Clear the time range, here and in the engine".into(), go);
    match &s.arr.range {
        Some(r) => {
            let over = if r.tracks.is_empty() { "every track".to_string() } else { format!("{} tracks", r.tracks.len()) };
            c = c.child(label(format!("Range: beats {} to {} over {over}", beats(r.start / 10), beats(r.end / 10)), T_SMALL, t.text).wrap())
                .child(clear(Command::Arr(crate::arrange_cmd::ArrCmd::W13(crate::arr13::Cmd::ClearRange))));
        }
        None => c = c.child(note(t, "No time range is set.")).child(clear(say("No time range is set"))),
    }
    // The engine's range, when another client set one that is not the one shown here.
    if let Some(r) = d.get("range.get", &json!({})).and_then(crate::w18_tools::engine_range).filter(|r| s.arr.range.as_ref() != Some(r)) {
        let over = if r.tracks.is_empty() { "every track".to_string() } else { format!("{} tracks", r.tracks.len()) };
        c = c.child(label(format!("The engine's range: beats {} to {} over {over}", beats(r.start / 10), beats(r.end / 10)), T_SMALL, t.text_dim).wrap().key("v13-range-engine"))
            .child(btn(t, "v13-range-take".into(), "Use it here", "Make the engine's time range the one the Range menu works on".into(), Command::Arr(crate::arrange_cmd::ArrCmd::W13(crate::arr13::Cmd::TakeRange))));
    }
    c.child(crate::ui::section(t, "MIDI")).child(btn(t, "v13-panic".into(), "Panic: stop every note", "Stop every sounding note of every instrument now (a stuck note); nothing in the project changes".into(), act("transport.panic", json!({}), "MIDI Panic")))
}

pub fn view(s: &App, t: &Theme, d: &DeskView, r0: El) -> El {
    r0.child(ruler_col(t, d)).child(modifier_col(t, d)).child(range_col(s, t, d))
}
