//! W17: the song's controllers, the Qt controller rack (`ControllerRackView.cpp`), as the first column of
//! Devices > Control. Every act is one `songcontroller.*` command and one undo step; a refusal (removing a
//! controller that still drives something, connecting a parameter twice) is shown in the engine's words.
//!
//! - **The list** (`songcontroller.list`): each controller's name (typed: `rename`), place (`move`), what it
//!   drives by full name (`drives`, W19), each with its own Disconnect, and an LFO's six knobs (`param_set`, drawn by `knobs.rs`). `rename` and `move` are
//!   offered when the engine's catalogue has them. A peak controller belongs to its Peak Controller effect: it has no
//!   knobs here, and the engine removes it with that effect only.
//! - **Connecting** (`connect` / `disconnect`): a parameter is picked once, and every controller has Connect for it:
//!   one of the track's own knobs (`track.param_list`, sent as `track` + `param`, W19) or of the devices of the
//!   selected track, the Pattern Editor track whose window is open, or the mixer channel (`dsp.get_state`).
//! - **Two parameters of one name** (two tracks called Keys): the engine finds a full name's first parameter, so a
//!   name that two connections share is not disconnected from the list but by picking the parameter.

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

/// The picker's first "device" of a track: its own knobs.
const OWN: &str = "own";

/// Where a parameter can be picked: the open window's Pattern Editor track, the selected track, and the channel it feeds.
fn sources(s: &App) -> Vec<(String, String)> {
    let mut v = Vec::new();
    if let Some(w) = crate::track_window::shown(s).filter(|w| w.pattern) {
        v.push((w.id, w.name));
    }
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
        if own_knobs(&id) {
            w.push(("track.param_list".into(), json!({"track": id})));
        }
        w.push(("dsp.get_state".into(), json!({"target": id})));
    }
    w
}

/// Only a track has knobs of its own (a channel's fader is not one: the engine names none).
fn own_knobs(target: &str) -> bool {
    target.starts_with("trk-")
}

/// A device of the picker: its id, its name and its parameters (index or knob name, what to call it).
type Device = (String, String, Vec<(String, String)>);

/// A track's own knobs, then a target's devices, each with their parameters.
fn devices(d: &DeskView, target: &str) -> Vec<Device> {
    let own = d.get("track.param_list", &json!({"track": target})).filter(|_| own_knobs(target)).map(|v| {
        let ps = knobs::rows(v).iter().map(|r| (r.param.clone(), crate::track_window::full_name(r))).collect();
        (OWN.to_string(), "Its own knobs".to_string(), ps)
    });
    let chain = d.get("dsp.get_state", &json!({"target": target})).map_or(Value::Null, |v| v["chains"][0].clone());
    let dev = |x: &Value| {
        let ps = x["parameters"].as_array().into_iter().flatten().filter_map(|p| Some((p["index"].as_i64()?.to_string(), p["name"].as_str()?.to_string()))).collect::<Vec<_>>();
        Some((x["id"].as_str()?.to_string(), x["display_name"].as_str().or(x["name"].as_str()).unwrap_or("").to_string(), ps))
    };
    own.into_iter().chain(dev(&chain["instrument"])).chain(chain["devices"].as_array().into_iter().flatten().filter_map(dev)).filter(|x| !x.2.is_empty()).collect()
}

/// The picked parameter: its device and place there, the arguments that name it, and what to call it.
struct Pick {
    id: String,
    args: Value,
    name: String,
}

impl Pick {
    fn with(&self, index: i64) -> Value {
        let mut a = self.args.clone();
        a["index"] = json!(index);
        a
    }
}

fn pick(s: &App, d: &DeskView) -> Option<Pick> {
    let (target, _) = source(s)?;
    let c = s.desk.choice("ctl-param")?;
    let (dev, ix) = c.strip_prefix(&format!("{target};"))?.split_once('/')?;
    let ds = devices(d, &target);
    let (_, dn, ps) = ds.iter().find(|x| x.0 == dev)?;
    let (_, pn) = ps.iter().find(|p| p.0 == ix)?;
    let id = format!("{dev}/{ix}");
    Some(if dev == OWN {
        Pick { args: json!({"track": target, "param": ix}), name: format!("{pn} of {}", source(s)?.1), id }
    } else {
        Pick { args: json!({"track": target, "parameter": id}), name: format!("{pn} of {dn}"), id }
    })
}

fn choose(slot: &str, value: String) -> Command {
    Command::Desk(DeskCmd::Choose { slot: slot.into(), value })
}

fn picker(s: &App, t: &Theme, d: &DeskView, picked: Option<&Pick>) -> El {
    let c = rune::col().key("ctl-pick").role("group").label("Parameter to connect").w_full().padding(6.0).gap(3.0).radius(6.0).border(1.0, t.line).child(crate::ui::section(t, "Parameter to connect"));
    let Some((src, _)) = source(s) else { return c.child(note(t, "Select a track or a mixer strip: its own knobs and its devices' parameters are listed here.")) };
    let mut from = row().gap(2.0).flex_wrap().key("ctl-from").role("radiogroup").label("Whose devices");
    for (id, n) in sources(s) {
        from = from.child(chip(t, format!("ctl-from-{id}"), &n, format!("Parameters of {n} and its devices"), id == src, choose("ctl-from", id.clone())));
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
        let on = picked.is_some_and(|p| p.id == format!("{dev}/{ix}"));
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
            .child(btn(t, "ctl-disconnect".into(), "Disconnect", format!("Take {} off the controller that drives it", p.name), act("songcontroller.disconnect", p.args.clone(), "Disconnect Controller")))),
        None => c.child(note(t, "Pick a parameter, then press Connect on a controller.")),
    }
}

/// What a controller drives, by full name, each with its Disconnect; nothing from an engine that lists only how many.
fn driven(t: &Theme, d: &DeskView, k: &Value, i: i64, who: &str) -> Option<El> {
    let of = |k: &Value| k["drives"].as_array().into_iter().flatten().filter_map(|n| n.as_str().map(String::from)).collect::<Vec<_>>();
    let list = d.get("songcontroller.list", &json!({})).and_then(|v| v["controllers"].as_array()).into_iter().flatten().flat_map(of).collect::<Vec<_>>();
    let mine = of(k);
    if mine.is_empty() { return None; }
    let mut c = rune::col().w_full().gap(1.0).key(format!("ctl-drives-{i}")).role("list").label(format!("Driven by {who}"));
    for (n, full) in mine.iter().enumerate() {
        let r = row().w_full().gap(3.0).center_y().key(format!("ctl-drive-{i}-{n}")).role("listitem").label(full.clone()).child(label(full.clone(), T_SMALL, t.text).grow(1.0).truncate());
        c = c.child(if list.iter().filter(|x| *x == full).count() > 1 {
            r.child(label("two of this name: pick it below", T_SMALL, t.text_faint))
        } else {
            r.child(btn(t, format!("ctl-drive-off-{i}-{n}"), "Disconnect", format!("Take {full} off {who}"), act("songcontroller.disconnect", json!({"target": full}), "Disconnect Controller")))
        });
    }
    Some(c)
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
        head = head.child(btn(t, format!("ctl-connect-{i}"), "Connect", format!("Let {name} drive {}", p.name), act("songcontroller.connect", p.with(i), "Connect Controller")));
    }
    head = head.child(btn(t, format!("ctl-remove-{i}"), "Remove", format!("Remove {name}"), act("songcontroller.remove", json!({"index": i}), "Remove Controller")));
    let rs = knobs::rows(k);
    let targets = driven(t, d, k, i, &name);
    let c = rune::col().key(format!("ctl-card-{i}")).role("group").label(format!("Controller {}: {name}, {kind}, {drives}", i + 1)).w_full().padding(6.0).gap(4.0).radius(6.0).border(1.0, t.line).child(head).children(targets);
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
