//! W15 (wave 4): the Console view's "Mixer tools" column, the mixer channel menu's entries that had
//! no place in Rune (`src/gui/shell/ShellCommandMenus.cpp:423-481`, `ShellMenuEntries.cpp:128`):
//!
//! - buses: New Bus (`bus.create`), the engine's list (`bus.list`), the selected channel routed
//!   into one (`mixer.route_to`) and Delete Return (`bus.remove`, which the engine cannot undo: the
//!   button says so);
//! - Adjust Channels Together (`mixer.adjust`): the channels ticked under "Route many" plus the
//!   selected one, turned by a typed amount of dB or panned by a typed amount;
//! - the crossfader (`mixer.crossfader`): the selected channel's side from the engine's list, the
//!   position typed (-100 = side A only .. 100 = side B only);
//! - Compare Channel EQ (`mixer.eq_compare`): the selected channel against the first ticked one;
//! - what uses the selected channel (`routing.usage`);
//! - the out-of-process families and their crash counts (`oop.list_families`), cleared by
//!   `oop.reset_crashes`.
//!
//! Reads and acts are the desk's; a typed value outside its range is refused with the reason and
//! never clamped.

use rune::{El, col, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::{DeskCmd, DeskView};
use crate::desk::parse_in;
use crate::desk_ui::{act, btn, chip, column, note, value};
use crate::state::*;
use crate::theme::*;
use crate::ui::label;

type Act = (&'static str, Value, &'static str);

/// The channels ticked under "Route many".
fn ticked(s: &App) -> Vec<String> {
    s.desk.choice("route-many").map(|x| x.split(',').filter(|y| !y.is_empty()).map(String::from).collect()).unwrap_or_default()
}

/// The reads the column needs while the Console view shows.
pub fn wants(s: &App, sel: Option<&str>) -> Vec<(String, Value)> {
    let mut w: Vec<(String, Value)> = ["bus.list", "mixer.crossfader", "oop.list_families"].iter().map(|c| (c.to_string(), json!({}))).collect();
    if let Some(ch) = sel {
        w.push(("mixer.crossfader".into(), json!({"channel": ch})));
        w.push(("routing.usage".into(), json!({"channel": ch})));
        if let Some(b) = ticked(s).into_iter().find(|b| b != ch) {
            w.push(("mixer.eq_compare".into(), json!({"a": ch, "b": b, "points": 8})));
        }
    }
    w
}

/// The typed fields of this column: `gangdb:<ids>`, `gangpan:<ids>`, `xfade`.
pub fn field_act(kind: &str, parts: &[&str], text: &str) -> Result<Act, String> {
    let ids = || -> Vec<&str> { parts.get(1).map(|x| x.split(',').filter(|y| !y.is_empty()).collect()).unwrap_or_default() };
    Ok(match kind {
        "gangdb" => ("mixer.adjust", json!({"channels": ids(), "volume_db": parse_in(text, "the amount", -60.0, 60.0)?}), "Adjust Channels Together"),
        "gangpan" => ("mixer.adjust", json!({"channels": ids(), "pan": parse_in(text, "the pan offset", -200.0, 200.0)? / 100.0}), "Adjust Channels Together"),
        "xfade" => ("mixer.crossfader", json!({"position": parse_in(text, "the crossfader", -100.0, 100.0)? / 100.0}), "Crossfader Position"),
        _ => return Err(format!("no desk field {kind}: nothing was sent")),
    })
}

fn open(t: &Theme, key: &str, text: &str, name: String, field: String, start: &str) -> El {
    btn(t, key.into(), text, name, Command::Desk(DeskCmd::Edit(Some((field, start.into())))))
}

fn field(s: &App, t: &Theme, key: &str, name: &str) -> El {
    if s.desk.editing.as_deref() == Some(key) { value(s, t, key.to_string(), name, String::new(), String::new(), 120.0) } else { row() }
}

fn names(v: &Value) -> String {
    let n: Vec<&str> = v.as_array().into_iter().flatten().filter_map(|x| x.as_str()).collect();
    if n.is_empty() { "none".into() } else { n.join(", ") }
}

fn buses(t: &Theme, d: &DeskView, sel: Option<&str>, mut c: El) -> El {
    c = c.child(label("Buses", T_STRONG, t.text)).child(btn(t, "mt-bus-new".into(), "New bus", "Make a bus channel (the engine names it)".into(), act("bus.create", json!({}), "New Bus")));
    let list = d.get("bus.list", &json!({})).and_then(|v| v["buses"].as_array().cloned()).unwrap_or_default();
    if list.is_empty() {
        c = c.child(note(t, "No bus yet"));
    }
    for b in &list {
        let (id, name) = (b["id"].as_str().unwrap_or("").to_string(), b["name"].as_str().unwrap_or("").to_string());
        let mut r = row().gap(3.0).center_y().role("group").label(format!("Bus {name}")).child(label(format!("{name} ({id})"), T_SMALL, t.text).w(110.0));
        if let Some(ch) = sel.filter(|ch| *ch != id) {
            r = r.child(btn(t, format!("mt-bus-route-{id}"), "Route here", format!("Route {ch} into {name} at unity"), act("mixer.route_to", json!({"channel": ch, "to": id}), "Route to Bus")));
        }
        c = c.child(r.child(btn(t, format!("mt-bus-remove-{id}"), "Delete", format!("Delete {name} (the engine cannot undo this)"), act("bus.remove", json!({"channel": id}), "Delete Return"))));
    }
    c
}

fn crossfader(s: &App, t: &Theme, d: &DeskView, sel: Option<&str>, mut c: El) -> El {
    let pos = d.get("mixer.crossfader", &json!({})).and_then(|v| v["position"].as_f64());
    let shown = pos.map_or("reading...".to_string(), |p| format!("{:.0}", p * 100.0));
    c = c.child(label("Crossfader", T_STRONG, t.text)).child(row().gap(3.0).center_y().child(label(format!("Position {shown} (-100 A .. 100 B)"), T_SMALL, t.text))
        .child(open(t, "mt-xf-pos", "Set...", "Type the crossfader position".into(), "xfade".into(), &shown))).child(field(s, t, "xfade", "Crossfader position (-100 .. 100)"));
    if let Some(ch) = sel {
        let side = d.get("mixer.crossfader", &json!({"channel": ch})).and_then(|v| v["side"].as_str().map(String::from)).unwrap_or_default();
        let mut r = row().gap(3.0).flex_wrap().role("radiogroup").label("Crossfader side").child(label("Side:", T_SMALL, t.text_dim));
        for x in d.choices("mixer.crossfader", "side") {
            r = r.child(chip(t, format!("mt-xf-side-{x}"), &x, format!("Crossfader side {x} for {ch}"), side == x, act("mixer.crossfader", json!({"channel": ch, "side": x}), "Crossfader Side")));
        }
        c = c.child(r);
    }
    c
}

fn compare(t: &Theme, d: &DeskView, a: &str, b: &str, c: El) -> El {
    let Some(v) = d.get("mixer.eq_compare", &json!({"a": a, "b": b, "points": 8})) else { return c.child(note(t, "Comparing...")) };
    let band = |x: &Value| format!("low {:+.1} dB, mid {:+.1} dB at {:.0} Hz, high {:+.1} dB", x["low"].as_f64().unwrap_or(0.0), x["mid"].as_f64().unwrap_or(0.0), x["mid_freq"].as_f64().unwrap_or(0.0), x["high"].as_f64().unwrap_or(0.0));
    let far = v["curve"].as_array().into_iter().flatten().map(|p| (p["hz"].as_f64().unwrap_or(0.0), p["b_db"].as_f64().unwrap_or(0.0) - p["a_db"].as_f64().unwrap_or(0.0))).fold((0.0, 0.0), |m: (f64, f64), p| if p.1.abs() > m.1.abs() { p } else { m });
    c.child(col().key("mt-eq".to_string()).role("group").label(format!("EQ of {a} against {b}")).gap(2.0)
        .child(note(t, format!("{a}: {}", band(&v["a"])))).child(note(t, format!("{b}: {}", band(&v["b"]))))
        .child(note(t, format!("{b} minus {a}: {}", band(&v["difference"]))))
        .child(note(t, if far.1 == 0.0 { "The two responses are the same".to_string() } else { format!("Furthest apart: {:+.1} dB near {:.0} Hz", far.1, far.0) })))
}

/// The "Mixer tools" column.
pub fn tools_col(s: &App, t: &Theme, d: &DeskView, sel: Option<&str>) -> El {
    let mut c = buses(t, d, sel, column(t, "mx-tools", "Mixer tools", Some(300.0)));
    let picked = ticked(s);
    let mut gang: Vec<String> = picked.clone();
    gang.extend(sel.filter(|ch| !picked.iter().any(|p| p == ch)).map(String::from));
    c = c.child(label("Adjust channels together", T_STRONG, t.text));
    if gang.is_empty() {
        c = c.child(note(t, "Select a strip, and tick channels under Route many"));
    } else {
        let ids = gang.join(",");
        let (kd, kp) = (format!("gangdb:{ids}"), format!("gangpan:{ids}"));
        c = c.child(note(t, format!("{}: turned and panned together, one undo step", gang.join(", "))))
            .child(row().gap(3.0).child(open(t, "mt-gang-db", "Level by...", "Turn these channels up or down by a typed amount of dB".into(), kd.clone(), "0"))
                .child(open(t, "mt-gang-pan", "Pan by...", "Pan these channels by a typed amount (-100 left .. 100 right)".into(), kp.clone(), "0")))
            .child(field(s, t, &kd, "Level change in dB")).child(field(s, t, &kp, "Pan change"));
    }
    c = crossfader(s, t, d, sel, c);
    if let Some(ch) = sel {
        c = c.child(label("Compare channel EQ", T_STRONG, t.text));
        c = match picked.iter().find(|b| *b != ch) {
            Some(b) => compare(t, d, ch, b, c),
            None => c.child(note(t, "Tick a channel under Route many to compare its EQ with the selected one")),
        };
        if let Some(u) = d.get("routing.usage", &json!({"channel": ch})) {
            c = c.child(label("What uses this channel", T_STRONG, t.text))
                .child(note(t, format!("Tracks: {}. Receives from: {}. Sends to: {}", names(&u["tracks"]), names(&u["receives_from"]), names(&u["sends_to"]))).key("mt-usage".to_string()));
        }
    }
    if let Some(f) = d.get("oop.list_families", &json!({})) {
        c = c.child(label("Separate-process hosting", T_STRONG, t.text));
        for x in f["families"].as_array().into_iter().flatten() {
            c = c.child(note(t, format!("{}: {}, {} crashes of {} allowed", x["label"].as_str().unwrap_or(""), x["availability"].as_str().unwrap_or(""), x["record"]["crashes"], f["bounds"]["max_crashes_per_client"])));
        }
        c = c.child(btn(t, "mt-oop-reset".into(), "Reset crash counts", "Clear this session's crash counts (lifts a crash-loop refusal)".into(), act("oop.reset_crashes", json!({}), "Reset Crash Counts")));
    }
    c
}
