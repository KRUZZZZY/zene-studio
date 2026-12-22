//! W17: the song's controllers, the Qt controller rack (`ControllerRackView.cpp`), as the first column of
//! Devices > Control. Every act is one `songcontroller.*` command and one undo step; a refusal (removing a
//! controller that still drives something, connecting a parameter twice) is shown in the engine's words.
//!
//! - **The list** (`songcontroller.list`): each controller's name (typed: `rename`), place (`move`), how many
//!   parameters it drives, and an LFO's six knobs (`param_set`, drawn by `knobs.rs`). `rename` and `move` are
//!   offered when the engine's catalogue has them. A peak controller belongs to its Peak Controller effect: it has no
//!   knobs here, and the engine removes it with that effect only.
//! - **Connecting** (`connect` / `disconnect`): a parameter is picked once, from the devices of the selected track or
//!   of its mixer channel (`dsp.get_state`), and every controller has Connect for it. The engine tells how many
//!   parameters a controller drives but not which, so Disconnect is of the picked parameter, and a track's own
//!   volume or panning cannot be picked: the engine has no parameter id for them.

use rune::{El, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::{DeskCmd, DeskView};
use crate::desk_ui::{act, btn, chip, column, note, value};
use crate::knobs::{self, Owner};
use crate::state::*;
use crate::theme::*;
use crate::ui::label;

/// Parameters of one device listed at a time.
const PAGE: usize = 40;

/// Where a parameter can be picked: the selected track, and the channel it feeds.
fn sources(s: &App) -> Vec<(String, String)> {
    let mut v = Vec::new();
    if let Some(t) = s.focus_track().and_then(|id| s.project.tracks.iter().find(|x| x.id == id)) {
        v.push((format!("trk-{}", t.id), t.name.clone()));
    }
    if let Some((_, ch, name)) = crate::desk_ui::selected_channel(s) {
        v.push((ch, format!("{name} (channel)")));
    }
    v
}

fn source(s: &App) -> Option<(String, String)> {
    let all = sources(s);
    let cur = s.desk.choice("ctl-from");
    all.iter().find(|x| Some(x.0.as_str()) == cur).or(all.first()).cloned()
}

pub fn wants(s: &App) -> Vec<(String, Value)> {
    let mut w = vec![("songcontroller.list".to_string(), json!({}))];
    if let Some((id, _)) = source(s) {
        w.push(("dsp.get_state".into(), json!({"target": id})));
    }
    w
}

/// A target's devices with their parameters: (id, name, [(index, name)]).
fn devices(d: &DeskView, target: &str) -> Vec<(String, String, Vec<(i64, String)>)> {
    let Some(chain) = d.get("dsp.get_state", &json!({"target": target})).map(|v| v["chains"][0].clone()) else { return Vec::new() };
    let dev = |x: &Value| {
        let ps = x["parameters"].as_array().into_iter().flatten().filter_map(|p| Some((p["index"].as_i64()?, p["name"].as_str()?.to_string()))).collect::<Vec<_>>();
        Some((x["id"].as_str()?.to_string(), x["display_name"].as_str().or(x["name"].as_str()).unwrap_or("").to_string(), ps))
    };
    dev(&chain["instrument"]).into_iter().chain(chain["devices"].as_array().into_iter().flatten().filter_map(dev)).filter(|x| !x.2.is_empty()).collect()
}

/// The picked parameter: the arguments that name it, and what to call it.
struct Pick {
    target: String,
    param: String,
    name: String,
}

fn pick(s: &App, d: &DeskView) -> Option<Pick> {
    let (target, _) = source(s)?;
    let c = s.desk.choice("ctl-param")?;
    let (dev, ix) = c.strip_prefix(&format!("{target};"))?.split_once('/')?;
    let ds = devices(d, &target);
    let (_, dn, ps) = ds.iter().find(|x| x.0 == dev)?;
    let (_, pn) = ps.iter().find(|p| p.0.to_string() == ix)?;
    Some(Pick { param: format!("{dev}/{ix}"), name: format!("{pn} of {dn}"), target })
}

fn choose(slot: &str, value: String) -> Command {
    Command::Desk(DeskCmd::Choose { slot: slot.into(), value })
}

fn picker(s: &App, t: &Theme, d: &DeskView, picked: Option<&Pick>) -> El {
    let c = rune::col().key("ctl-pick").role("group").label("Parameter to connect").w_full().padding(6.0).gap(3.0).radius(6.0).border(1.0, t.line).child(crate::ui::section(t, "Parameter to connect"));
    let Some((src, _)) = source(s) else { return c.child(note(t, "Select a track or a mixer strip: its devices' parameters are listed here.")) };
    let mut from = row().gap(2.0).flex_wrap().key("ctl-from").role("radiogroup").label("Whose devices");
    for (id, n) in sources(s) {
        from = from.child(chip(t, format!("ctl-from-{id}"), &n, format!("Parameters of {n}'s devices"), id == src, choose("ctl-from", id.clone())));
    }
    let c = c.child(from);
    let ds = devices(d, &src);
    if ds.is_empty() {
        let why = d.failure("dsp.get_state", &json!({"target": src})).map_or("It has no device with parameters.".to_string(), String::from);
        return c.child(note(t, if d.get("dsp.get_state", &json!({"target": src})).is_none() && d.failure("dsp.get_state", &json!({"target": src})).is_none() { "Reading its devices...".into() } else { why }));
    }
    let cur = s.desk.choice("ctl-dev").and_then(|x| ds.iter().position(|v| v.0 == x)).unwrap_or(0);
    let mut dv = row().gap(2.0).flex_wrap().key("ctl-devs").role("radiogroup").label("Device");
    for (i, (id, n, ps)) in ds.iter().enumerate() {
        dv = dv.child(chip(t, format!("ctl-dev-{id}"), n, format!("{n}, {} parameters", ps.len()), i == cur, choose("ctl-dev", id.clone())));
    }
    let (dev, dn, ps) = &ds[cur];
    let pages = ps.len().div_ceil(PAGE);
    let at = s.desk.choice("ctl-page").and_then(|p| p.strip_prefix(&format!("{dev};"))?.parse::<usize>().ok()).unwrap_or(0).min(pages - 1);
    let mut list = row().gap(2.0).flex_wrap().key("ctl-params").role("radiogroup").label(format!("Parameters of {dn}"));
    for (ix, n) in ps.iter().skip(at * PAGE).take(PAGE) {
        let on = picked.is_some_and(|p| p.param == format!("{dev}/{ix}"));
        list = list.child(chip(t, format!("ctl-param-{dev}-{ix}"), n, format!("{n} of {dn}"), on, choose("ctl-param", format!("{src};{dev}/{ix}"))));
    }
    let mut c = c.child(dv).child(list);
    if pages > 1 {
        c = c.child(row().gap(3.0).center_y()
            .child(btn(t, "ctl-page-prev".into(), "<", "Earlier parameters".into(), choose("ctl-page", format!("{dev};{}", at.saturating_sub(1)))))
            .child(label(format!("Page {} of {pages}", at + 1), T_SMALL, t.text_dim))
            .child(btn(t, "ctl-page-next".into(), ">", "Later parameters".into(), choose("ctl-page", format!("{dev};{}", (at + 1).min(pages - 1))))));
    }
    match picked {
        Some(p) => c.child(row().gap(4.0).center_y().child(label(p.name.clone(), T_SMALL, t.text).grow(1.0).truncate())
            .child(btn(t, "ctl-disconnect".into(), "Disconnect", format!("Take {} off the controller that drives it", p.name), act("songcontroller.disconnect", json!({"track": p.target, "parameter": p.param}), "Disconnect Controller")))),
        None => c.child(note(t, "Pick a parameter, then press Connect on a controller.")),
    }
}

fn card(s: &App, t: &Theme, d: &DeskView, k: &Value, n: usize, picked: Option<&Pick>) -> El {
    let i = k["index"].as_i64().unwrap_or(0);
    let (name, kind, uses) = (k["name"].as_str().unwrap_or("").to_string(), k["type"].as_str().unwrap_or(""), k["connections"].as_i64().unwrap_or(0));
    let kind = match kind { "lfo" => "LFO", "peak" => "Peak", x => x };
    let drives = match uses { 0 => "drives nothing".to_string(), 1 => "drives 1 parameter".into(), x => format!("drives {x} parameters") };
    let mut head = row().gap(3.0).center_y().flex_wrap();
    head = if knobs::has(d, "songcontroller.rename") {
        head.child(value(s, t, format!("ctl-name:{i}"), &format!("Name of controller {}", i + 1), name.clone(), name.clone(), 130.0))
    } else {
        head.child(label(name.clone(), T_LABEL, t.text).truncate().w(130.0))
    };
    head = head.child(label(format!("{kind}, {drives}"), T_SMALL, t.text_dim));
    if knobs::has(d, "songcontroller.move") {
        let mv = |to: i64| act("songcontroller.move", json!({"index": i, "to": to}), "Move Controller");
        head = head.children((i > 0).then(|| btn(t, format!("ctl-up-{i}"), "Up", format!("Move {name} up"), mv(i - 1))))
            .children((i + 1 < n as i64).then(|| btn(t, format!("ctl-down-{i}"), "Down", format!("Move {name} down"), mv(i + 1))));
    }
    if let Some(p) = picked {
        head = head.child(btn(t, format!("ctl-connect-{i}"), "Connect", format!("Let {name} drive {}", p.name), act("songcontroller.connect", json!({"index": i, "track": p.target, "parameter": p.param}), "Connect Controller")));
    }
    head = head.child(btn(t, format!("ctl-remove-{i}"), "Remove", format!("Remove {name}"), act("songcontroller.remove", json!({"index": i}), "Remove Controller")));
    let rs = knobs::rows(k);
    let c = rune::col().key(format!("ctl-card-{i}")).role("group").label(format!("Controller {}: {name}, {kind}, {drives}", i + 1)).w_full().padding(6.0).gap(4.0).radius(6.0).border(1.0, t.line).child(head);
    if rs.is_empty() { c.child(note(t, "Its settings are those of its effect, in that device's card.")) } else { c.child(knobs::group(s, t, &Owner::Controller(i, name), &rs)) }
}

pub fn view(s: &App, t: &Theme, d: &DeskView) -> El {
    let mut c = column(t, "ctl-rack", "Song controllers", None).grow(2.0)
        .child(row().child(btn(t, "ctl-add".into(), "Add LFO", "Add an LFO controller to the song".into(), act("songcontroller.add", json!({}), "Add Controller"))));
    let Some(v) = d.get("songcontroller.list", &json!({})) else {
        return c.child(note(t, d.failure("songcontroller.list", &json!({})).unwrap_or("Reading the song's controllers...").to_string()));
    };
    let list = v["controllers"].as_array().cloned().unwrap_or_default();
    if list.is_empty() {
        return c.child(note(t, "The song has no controller. An LFO moves the parameters it is connected to; a peak controller comes with a Peak Controller effect."));
    }
    let picked = pick(s, d);
    for k in &list {
        c = c.child(card(s, t, d, k, list.len(), picked.as_ref()));
    }
    c.child(picker(s, t, d, picked.as_ref()))
}
