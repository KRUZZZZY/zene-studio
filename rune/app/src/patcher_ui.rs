//! W9: the chain canvas (Qt `PatcherCanvas.cpp`, "Chain Canvas..." of the Rack submenu): the
//! selected chain drawn as nodes (Input, then one per device in chain order) and the cables of the
//! engine's effective wiring (`patcher.get_state`), the output node marked OUT.
//!
//! - **Cables**: drag from a node's output port to another node's input port (or focus a node, press
//!   C, focus the other node and press Enter); each cable's midpoint handle is focusable: Delete (or
//!   its Disconnect button) removes it. A node's "Use as output" (or O) makes it the chain's output.
//!   Every cable edit is ONE `patcher.set_wiring` with the whole new wiring, sent only when the
//!   engine says the chain is editable (`editable.editable`); otherwise nothing is sent and the
//!   engine's reason is said, exactly as the Qt canvas does. Reset Wiring sends `patcher.set_wiring`
//!   with no edges (the derived wiring).
//! - **Devices**: a node's Left/Right move the device (`plugin.move`), Delete removes it
//!   (`plugin.unload`), Add device opens the effect list (`plugin.load`, at the end).
//! - **Pointer**: a press on a node or on a cable's handle selects it; the buttons above the canvas
//!   (the Qt canvas's buttons and context menu) act on the selection: Use as output, Move left, Move
//!   right, Remove, Disconnect.
//!
//! A chain renders through its routing graph - and is editable - only when none of its effects has
//! an audio-ports model (of the built-ins: Neural Amp Modeler, RNNoise Denoiser). For every other
//! chain the engine says so and the cables are shown, never changed. A wiring is session state in
//! the engine: no undo step, not saved with the project.

use rune::{Cursor, Drag, El, Key, Phase, Tx, canvas, el, row};
use serde_json::{Value, json};

use crate::desk::{DeskCmd, DeskView};
use crate::desk_ui::{act, btn, chip, column, note};
use crate::state::*;
use crate::theme::*;
use crate::ui::{hint, label};

const NW: f32 = 110.0;
const NH: f32 = 48.0;
const GAP: f32 = 150.0;
const TOP: f32 = 30.0;

fn node_x(i: usize) -> f32 {
    16.0 + i as f32 * GAP
}

/// The chain shown: the chosen one of the selected strip's chains, else the channel's (the Qt canvas
/// opens on a channel), else the track's.
pub fn target(s: &App) -> Option<(String, String)> {
    let id = s.focus_track()?;
    let chains = s.engine.mixer_view()?.strip(id)?.chains.clone();
    let want = s.desk.choice("canvas-target");
    chains.iter().find(|c| Some(c.target.as_str()) == want).or_else(|| chains.iter().find(|c| c.target.starts_with("ch-"))).or(chains.first()).map(|c| (c.target.clone(), c.title.clone()))
}

pub fn wants(s: &App) -> Vec<(String, Value)> {
    target(s).map(|(t, _)| vec![("patcher.get_state".to_string(), json!({"target": t}))]).unwrap_or_default()
}

/// One cable of the wiring.
#[derive(Clone, Debug, PartialEq)]
pub struct Edge {
    pub from: String,
    pub to: String,
    pub from_port: i64,
    pub to_port: i64,
}

pub fn edges(v: &Value) -> Vec<Edge> {
    v["effective_wiring"]["edges"].as_array().into_iter().flatten().map(|e| Edge { from: e["from"].as_str().unwrap_or("").into(), to: e["to"].as_str().unwrap_or("").into(), from_port: e["from_port"].as_i64().unwrap_or(0), to_port: e["to_port"].as_i64().unwrap_or(0) }).collect()
}

fn edges_json(es: &[Edge]) -> Value {
    json!(es.iter().map(|e| json!({"from": e.from, "to": e.to, "from_port": e.from_port, "to_port": e.to_port})).collect::<Vec<_>>())
}

/// The wiring with a cable added, or why it cannot be (as the Qt canvas: no loop onto itself, nothing
/// into the input, no second cable between the same ports).
pub fn connected(es: &[Edge], from: &str, to: &str) -> Result<Vec<Edge>, String> {
    if from == to {
        return Err("A cable cannot go from a device to itself".into());
    }
    if to == "input" {
        return Err("Nothing can be wired into the chain's input".into());
    }
    if es.iter().any(|e| e.from == from && e.to == to) {
        return Err("Those two are wired already".into());
    }
    let mut v = es.to_vec();
    v.push(Edge { from: from.into(), to: to.into(), from_port: 0, to_port: 0 });
    Ok(v)
}

pub fn node_ref(i: usize) -> String {
    if i == 0 { "input".into() } else { format!("effect:{}", i - 1) }
}

fn state(s: &App) -> Option<(String, Value)> {
    let (t, _) = target(s)?;
    let v = s.engine.desk()?.get("patcher.get_state", &json!({"target": t}))?.clone();
    Some((t, v))
}

/// Send a whole new wiring when the engine says the chain is editable; otherwise say its reason.
fn rewire(s: &mut App, es: Vec<Edge>, output: Option<String>, label: &str) {
    let Some((t, v)) = state(s) else { return };
    if v["editable"]["editable"] != true {
        s.status = format!("The cables are shown but cannot be changed here: {}", v["editable"]["reason"].as_str().unwrap_or("the engine says this chain is not editable"));
        return;
    }
    let out = output.unwrap_or_else(|| v["effective_wiring"]["output"].as_str().unwrap_or("").to_string());
    s.run(act("patcher.set_wiring", json!({"target": t, "edges": edges_json(&es), "output": out}), label));
}

fn connect(s: &mut App, from: &str, to: &str) {
    let Some((_, v)) = state(s) else { return };
    match connected(&edges(&v), from, to) {
        Ok(es) => rewire(s, es, None, "Connect"),
        Err(e) => s.status = e,
    }
}

/// Make node `i` the chain's output.
fn use_as_output(s: &mut App, i: usize) {
    let es = state(s).map(|x| edges(&x.1)).unwrap_or_default();
    rewire(s, es, Some(node_ref(i)), "Use as Output");
}

/// Move the device of node `i` (1..=n) one slot left (`by` -1) or right (+1).
fn move_node(s: &mut App, i: usize, n: usize, plugin: Option<String>, by: i64) {
    let Some((t, _)) = state(s) else { return };
    let to = i as i64 - 1 + by;
    if to < 0 || to as usize >= n {
        s.status = "The device is at the end of the chain already".into();
    } else if let Some(p) = plugin {
        s.run(act("plugin.move", json!({"target": t, "plugin": p, "position": to}), "Move Device"));
        s.desk.rack.node = Some((i as i64 + by) as usize);
    }
}

fn remove_node(s: &mut App, plugin: Option<String>) {
    let Some((t, _)) = state(s) else { return };
    if let Some(p) = plugin {
        s.run(act("plugin.unload", json!({"target": t, "plugin": p}), "Remove Device"));
        s.desk.rack.node = None;
    }
}

fn disconnect(s: &mut App, from: &str, to: &str) {
    let es: Vec<Edge> = state(s).map(|x| edges(&x.1)).unwrap_or_default().into_iter().filter(|x| !(x.from == from && x.to == to)).collect();
    rewire(s, es, None, "Disconnect");
    s.desk.rack.cable = None;
}

fn node_key(s: &mut App, i: usize, n: usize, plugin: Option<String>, ev: &rune::KeyEvent) -> bool {
    let r = node_ref(i);
    if state(s).is_none() { return false; }
    match &ev.key {
        Key::Text(c) if c == "c" || c == "C" => {
            s.desk.rack.cable_from = Some(r.clone());
            s.status = format!("A cable from {r}: focus the device it goes to and press Enter (Escape cancels)");
        }
        Key::Escape if s.desk.rack.cable_from.is_some() => s.desk.rack.cable_from = None,
        Key::Enter => match s.desk.rack.cable_from.take() {
            Some(from) => connect(s, &from, &r),
            None => return false,
        },
        Key::Text(c) if (c == "o" || c == "O") && i > 0 => use_as_output(s, i),
        Key::Left | Key::Right if i > 0 => move_node(s, i, n, plugin, if ev.key == Key::Left { -1 } else { 1 }),
        Key::Delete | Key::Backspace if i > 0 => remove_node(s, plugin),
        _ => return false,
    }
    true
}

/// A drag from node `i`'s output port: dropped over another node's input side, a cable.
fn port_drag(s: &mut App, i: usize, n: usize, d: &mut Drag, tx: &mut Tx) {
    match d.phase {
        Phase::Down => s.desk.rack.cable_from = Some(node_ref(i)),
        Phase::Move => {}
        Phase::Up => {
            let from = s.desk.rack.cable_from.take();
            // The pointer, in canvas points (the port sits at the node's right edge, mid-height).
            let (x, y) = (node_x(i) + NW + d.dx, TOP + NH / 2.0 + d.dy);
            let hit = (1..n).find(|&k| x >= node_x(k) - 12.0 && x <= node_x(k) + NW / 2.0 && y >= TOP - 12.0 && y <= TOP + NH + 12.0);
            match (from, hit, d.cancelled()) {
                (Some(f), Some(k), false) => connect(s, &f, &node_ref(k)),
                (Some(_), None, false) => s.status = "Drop the cable on a device's input (its left side)".into(),
                _ => {}
            }
        }
    }
    tx.instant();
}

fn bezier(a: [f32; 2], b: [f32; 2]) -> Vec<[f32; 2]> {
    let reach = ((b[0] - a[0]) / 2.0).abs().max(40.0);
    let (c1, c2) = ([a[0] + reach, a[1]], [b[0] - reach, b[1]]);
    (0..=28).map(|k| {
        let u = k as f32 / 28.0;
        let m = 1.0 - u;
        [m * m * m * a[0] + 3.0 * m * m * u * c1[0] + 3.0 * m * u * u * c2[0] + u * u * u * b[0], m * m * m * a[1] + 3.0 * m * m * u * c1[1] + 3.0 * m * u * u * c2[1] + u * u * u * b[1]]
    }).collect()
}

fn index_of(r: &str) -> usize {
    if r == "input" { 0 } else { r.strip_prefix("effect:").and_then(|x| x.parse::<usize>().ok()).map_or(0, |k| k + 1) }
}

fn graph(s: &App, t: &Theme, tg: &str, v: &Value, names: &[(String, String)]) -> El {
    let n = names.len() + 1;
    let es = edges(v);
    let out = v["effective_wiring"]["output"].as_str().unwrap_or("").to_string();
    let w = node_x(n) + 30.0;
    let h = TOP + NH + 50.0;
    let mut sh = rune::Shape::new();
    for e in &es {
        let (a, b) = (index_of(&e.from), index_of(&e.to));
        let sel = s.desk.rack.cable.as_ref().is_some_and(|c| c.0 == e.from && c.1 == e.to);
        sh = sh.stroke(bezier([node_x(a) + NW, TOP + NH / 2.0], [node_x(b), TOP + NH / 2.0]), if sel { 3.5 } else { 2.5 }, if sel { t.select } else { t.meter });
    }
    let mut c = el().key("canvas-graph").size(w, h).fill(t.bg).border(1.0, t.line).role("group").label(format!("Chain canvas of {tg}: {} devices, {} cables, output {out}", names.len(), es.len()))
        .child(canvas(sh).absolute(0.0, 0.0).size(w, h).inert());
    for k in 0..n {
        let r = node_ref(k);
        let (title, plugin) = if k == 0 { ("Input".to_string(), None) } else { (names[k - 1].1.clone(), Some(names[k - 1].0.clone())) };
        let is_out = r == out;
        let from_me = s.desk.rack.cable_from.as_deref() == Some(r.as_str());
        let picked = s.desk.rack.node == Some(k);
        let p2 = plugin.clone();
        let node = el().key(format!("canvas-node-{k}")).absolute(node_x(k), TOP).size(NW, NH).radius(6.0).fill(t.control).border(if from_me || picked { 2.5 } else { 1.0 }, if from_me || picked { t.select } else { t.line })
            .role("listitem").label(format!("{title}{}{}{}", if is_out { ", the chain's output" } else { "" }, if from_me { ", a cable starts here" } else { "" }, if picked { ", selected" } else { "" })).focusable(true).focus_ring(2.0, 1.0, t.accent).cursor(Cursor::Pointer)
            .on_press(move |s: &mut App| { s.desk.rack.node = Some(k); s.desk.rack.cable = None; })
            .child(label(title.clone(), T_SMALL, t.text).absolute(8.0, 8.0).w(NW - 16.0).truncate())
            .child(label(if k == 0 { "source".to_string() } else { format!("slot {k}") }, T_SMALL, t.text_faint).absolute(8.0, 26.0))
            .on_key(move |s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| node_key(s, k, n - 1, p2.clone(), ev));
        c = c.child(hint(node, s, "C starts a cable, Enter on another device ends it; O makes it the output; Left/Right move it; Delete removes it"));
        if k > 0 {
            c = c.child(el().absolute(node_x(k) - 6.0, TOP + NH / 2.0 - 6.0).size(12.0, 12.0).radius(6.0).fill(t.accent).inert());
        }
        let port = el().key(format!("canvas-out-{k}")).absolute(node_x(k) + NW - 6.0, TOP + NH / 2.0 - 6.0).size(12.0, 12.0).radius(6.0).fill(t.meter).cursor(Cursor::Crosshair).hit()
            .help(format!("Drag from {title}'s output to another device's input to connect them"))
            .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| port_drag(s, k, n, d, tx));
        c = c.child(port);
        if is_out {
            c = c.child(label("OUT", T_SMALL, t.accent).absolute(node_x(k) + NW + 10.0, TOP + NH + 6.0));
        }
    }
    for (i, e) in es.iter().enumerate() {
        let (a, b) = (index_of(&e.from), index_of(&e.to));
        let (mx, my) = ((node_x(a) + NW + node_x(b)) / 2.0, TOP + NH / 2.0 + if b > a + 1 || b <= a { 30.0 } else { 0.0 });
        let (f, to) = (e.from.clone(), e.to.clone());
        let name = format!("Cable from {} to {}", e.from, e.to);
        let sel = s.desk.rack.cable.as_ref().is_some_and(|c| c.0 == e.from && c.1 == e.to);
        let (f2, to2) = (f.clone(), to.clone());
        c = c.child(el().key(format!("canvas-cable-{i}")).absolute(mx - 6.0, my - 6.0).size(12.0, 12.0).radius(6.0).fill(if sel { t.select } else { t.text_dim }).role("listitem").label(format!("{name}{}", if sel { ", selected" } else { "" })).focusable(true).focus_ring(2.0, 1.0, t.select).cursor(Cursor::Pointer)
            .help("Press to select the cable; Delete disconnects it")
            .on_press(move |s: &mut App| { s.desk.rack.cable = Some((f2.clone(), to2.clone())); s.desk.rack.node = None; })
            .on_key(move |s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| {
                if !matches!(ev.key, Key::Delete | Key::Backspace) { return false; }
                disconnect(s, &f, &to);
                true
            }));
    }
    c
}

/// The Qt canvas's buttons and context menu, for the selected device or cable.
fn selection_bar(s: &App, t: &Theme, names: &[(String, String)]) -> El {
    let mut r = row().gap(3.0).flex_wrap().key("canvas-selection").role("group").label("The selected device or cable");
    let n = names.len();
    if let Some(k) = s.desk.rack.node.filter(|k| *k >= 1 && *k <= n) {
        let (id, name) = names[k - 1].clone();
        let b = |key: &str, text: &str, what: String, f: Box<dyn Fn(&mut App)>| crate::ui::on_do(crate::ui::button(t).key(key.to_string()).h(TARGET).label(what.clone()).help(what).child(label(text, T_SMALL, t.text)), f);
        let (i1, i2, i3) = (id.clone(), id.clone(), id.clone());
        r = r.child(label(format!("{name}:"), T_SMALL, t.text_dim))
            .child(b("canvas-sel-output", "Use as output", format!("Make {name} the chain's output"), Box::new(move |s| use_as_output(s, k))))
            .child(b("canvas-sel-left", "Move left", format!("Move {name} one slot earlier"), Box::new(move |s| move_node(s, k, n, Some(i1.clone()), -1))))
            .child(b("canvas-sel-right", "Move right", format!("Move {name} one slot later"), Box::new(move |s| move_node(s, k, n, Some(i2.clone()), 1))))
            .child(b("canvas-sel-remove", "Remove", format!("Remove {name} from the chain"), Box::new(move |s| remove_node(s, Some(i3.clone())))));
    } else if let Some((f, to)) = s.desk.rack.cable.clone() {
        let what = format!("Disconnect the cable from {f} to {to}");
        r = r.child(label(format!("Cable {f} to {to}:"), T_SMALL, t.text_dim))
            .child(crate::ui::on_do(crate::ui::button(t).key("canvas-sel-disconnect").h(TARGET).label(what.clone()).help(what).child(label("Disconnect", T_SMALL, t.text)), move |s| disconnect(s, &f, &to)));
    } else {
        r = r.child(note(t, "Press a device or a cable's handle to select it."));
    }
    r
}

pub fn view(s: &App, t: &Theme, d: &DeskView) -> El {
    let r0 = row().grow(1.0).min_w(0.0).h_full().gap(1.0);
    let Some((tg, title)) = target(s) else {
        return r0.child(column(t, "canvas-none", "Chain canvas", None).child(note(t, "Select a track or a channel: its effect chain is drawn here.")));
    };
    let mut c = column(t, "canvas", &format!("Chain canvas: {title}"), None);
    let chains = s.focus_track().and_then(|id| s.engine.mixer_view()?.strip(id).map(|x| x.chains.clone())).unwrap_or_default();
    let mut pick = row().gap(2.0).key("canvas-targets").role("radiogroup").label("Chain shown");
    for ch in &chains {
        pick = pick.child(chip(t, format!("canvas-target-{}", ch.target), &ch.title, format!("Draw {} ({})", ch.title, ch.target), ch.target == tg, crate::command::Command::Desk(DeskCmd::Choose { slot: "canvas-target".into(), value: ch.target.clone() })));
    }
    c = c.child(pick);
    let Some(v) = d.get("patcher.get_state", &json!({"target": tg})).cloned() else {
        return r0.child(c.child(note(t, d.failure("patcher.get_state", &json!({"target": tg})).unwrap_or("Reading the chain's wiring..."))));
    };
    let names: Vec<(String, String)> = chains.iter().find(|x| x.target == tg).map(|x| x.devices.iter().map(|d| (d.id.clone(), d.name.clone())).collect()).unwrap_or_default();
    let editable = v["editable"]["editable"] == true;
    c = c.child(row().gap(3.0).flex_wrap()
            .child(btn(t, "canvas-add".into(), "Add device...", "Add an effect at the end of this chain".into(), crate::command::Command::Desk(DeskCmd::Choose { slot: "insert".into(), value: format!("{tg};0;") })))
            .child(btn(t, "canvas-reset".into(), "Reset wiring", "Wire the chain in its plain order again".into(), act("patcher.set_wiring", json!({"target": tg}), "Reset Wiring"))))
        .child(selection_bar(s, t, &names))
        .child(rune::col().scroll_x().child(graph(s, t, &tg, &v, &names)))
        .child(note(t, if editable { "Drag from an output port to an input port to connect; Delete on a cable's handle disconnects it.".to_string() } else { format!("The cables are shown but cannot be changed here: {}", v["editable"]["reason"].as_str().unwrap_or("")) }));
    let r0 = r0.child(c);
    match s.desk.choice("insert").filter(|x| !x.is_empty()) {
        Some(at) => r0.child(crate::cards_ui::picker(s, t, at)),
        None => r0,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_new_cable_keeps_the_wiring_and_refuses_what_the_qt_canvas_refuses() {
        let es = vec![Edge { from: "input".into(), to: "effect:0".into(), from_port: 0, to_port: 0 }];
        let v = connected(&es, "input", "effect:1").unwrap();
        assert_eq!(v.len(), 2);
        assert!(connected(&es, "effect:0", "effect:0").is_err());
        assert!(connected(&es, "effect:0", "input").is_err());
        assert!(connected(&es, "input", "effect:0").is_err(), "a duplicate");
        assert_eq!(node_ref(0), "input");
        assert_eq!(index_of("effect:2"), 3);
    }
}
