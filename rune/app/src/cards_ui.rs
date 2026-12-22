//! W9: the Devices panel's "Chain" view, the Qt Devices panel (`shell/DevicePanel.cpp`) for the
//! selected track or channel: a card per device in signal order - the track's instrument, the
//! track's effects, the channel's inserts - and each parallel chain of the channel's rack. A card has
//! its device's name and On/Off (`plugin.bypass`), earlier/later (`plugin.move`), Insert Before /
//! Insert After and Add (`plugin.load` with `position`, and `chain` for a parallel chain: the Qt
//! card menu's entries), its parameters (the inspector and the Device view), remove
//! (`plugin.unload`), and the Qt effect menu's remaining entries: fold (`plugin.fold`), randomise
//! (`plugin.randomise`), blend the A/B slots (`plugin.blend`), its hosting (`oop.get_state`;
//! `oop.restart` where the engine allows it). Find Parameter (`plugin.param_search`) lists the
//! target's parameters by name. The picker lists the engine's effect catalogue.
//!
//! W17: a parallel chain's devices are the same cards (`rack.get_state`'s `device_list`): the engine takes
//! every `plugin.*` edit of one by its id with the channel as target, and `plugin.move` with its `chain` too
//! (without it the engine answers success and moves nothing). A device stays in its chain: the engine moves
//! none to another. The inspector shows the channel's own chain only, so Params opens such a device's
//! parameters beside its card. Its hosting is not shown: `oop.get_state` lists the own chain only.

use rune::{El, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::{DeskCmd, DeskView};
use crate::desk_ui::{act, btn, chip, column, note};
use crate::mixer_model::DeviceView;
use crate::state::*;
use crate::theme::*;
use crate::ui::{entry, label};

pub fn wants(s: &App) -> Vec<(String, Value)> {
    let mut w = vec![("oop.get_state".to_string(), json!({})), ("controller.surface_state".to_string(), json!({}))];
    if let Some((_, ch, _)) = crate::desk_ui::selected_channel(s) {
        w.push(("rack.get_state".into(), json!({"channel": ch})));
    }
    // W19: a track's own devices, for what the mixer's picture of them leaves out (an amp's model).
    w.extend(targets(s).into_iter().filter(|c| c.0.starts_with("trk-") && !c.2.is_empty()).map(|c| ("dsp.get_state".to_string(), json!({"target": c.0}))));
    if let Some((tg, q)) = search(s) {
        w.push(("plugin.param_search".into(), json!({"target": tg, "query": q})));
    }
    w.extend(crate::card_more::wants(s));
    w
}

fn search(s: &App) -> Option<(String, String)> {
    let q = s.desk.choice("cards-find").filter(|q| !q.is_empty())?.to_string();
    let ts = targets(s);
    let t = ts.iter().find(|x| x.0.starts_with("ch-")).or(ts.first())?;
    Some((t.0.clone(), q))
}

/// The selected strip's chains: (target, title, devices).
fn targets(s: &App) -> Vec<(String, String, Vec<DeviceView>)> {
    let Some(id) = s.focus_track() else { return Vec::new() };
    s.engine.mixer_view().and_then(|m| m.strip(id)).map(|st| st.chains.iter().map(|c| (c.target.clone(), c.title.clone(), c.devices.clone())).collect()).unwrap_or_default()
}

/// The picker's slot value: `target;chain;position` (position empty: at the end).
fn insert_at(target: &str, chain: i64, pos: Option<usize>) -> Command {
    Command::Desk(DeskCmd::Choose { slot: "insert".into(), value: format!("{target};{chain};{}", pos.map(|p| p.to_string()).unwrap_or_default()) })
}


fn card(s: &App, t: &Theme, d: &DeskView, target: &str, chain: i64, i: usize, n: usize, dv: &DeviceView) -> El {
    let (id, name) = (dv.id.clone(), dv.name.clone());
    let dev = json!({"target": target, "plugin": id});
    let with = |k: &str, v: Value| { let mut a = dev.clone(); a[k] = v; a };
    let mut c = rune::col().key(format!("card-{target}-{id}")).role("group").label(format!("{name}, device {} of {n} on {target}, {}", i + 1, if dv.enabled { "on" } else { "bypassed" }))
        .w(168.0).padding(6.0).gap(3.0).radius(6.0).fill(t.control).border(1.0, if dv.enabled { t.line } else { t.mute })
        .child(row().gap(3.0).center_y().child(label(name.clone(), T_LABEL, t.text).grow(1.0).truncate())
            .child(chip(t, format!("card-on-{id}"), if dv.enabled { "On" } else { "Off" }, format!("{name} on (press to bypass)"), dv.enabled, act("plugin.bypass", with("bypass", json!(dv.enabled)), if dv.enabled { "Bypass Device" } else { "Device On" }))));
    let to = |p: usize| { let mut a = with("position", json!(p)); if chain > 0 { a["chain"] = json!(chain); } act("plugin.move", a, "Move Device") };
    let mut mv = row().gap(2.0).flex_wrap();
    if i > 0 {
        mv = mv.child(btn(t, format!("card-left-{id}"), "<", format!("Move {name} earlier"), to(i - 1)));
    }
    if i + 1 < n {
        mv = mv.child(btn(t, format!("card-right-{id}"), ">", format!("Move {name} later"), to(i + 1)));
    }
    mv = mv.child(btn(t, format!("card-before-{id}"), "Before", format!("Insert an effect before {name}"), insert_at(target, chain, Some(i))))
        .child(btn(t, format!("card-after-{id}"), "After", format!("Insert an effect after {name}"), insert_at(target, chain, Some(i + 1))));
    c = c.child(mv).child(row().gap(2.0).flex_wrap()
        .child(btn(t, format!("card-params-{id}"), "Params", format!("Show {name}'s parameters {}", if inspected(s, target, &id) { "in the inspector" } else { "beside its card" }), params(s, target, &id)))
        .child(btn(t, format!("card-fold-{id}"), "Fold", format!("Fold or open {name}'s card (view only, saved with the device)"), act("plugin.fold", dev.clone(), "Fold Device")))
        // W15: as the Qt menu, Randomise (the engine's own amount), Randomise by... and Blend A and B... (typed amounts).
        .child(btn(t, format!("card-rand-{id}"), "Random", format!("Randomise {name}'s parameters (the engine's amount)"), act("plugin.randomise", dev.clone(), "Randomise Device")))
        .child(crate::desk_ui::value(s, t, format!("rand:{target}:{id}"), &format!("Randomise {name} by an amount (0 to 1, or a percentage)"), "by...".into(), "0.25".into(), 44.0))
        .child(crate::desk_ui::value(s, t, format!("blend:{target}:{id}"), &format!("Blend {name} between its stored A (0) and B (1) settings"), "Blend A/B...".into(), "0.5".into(), 84.0))
        .child(btn(t, format!("card-rm-{id}"), "Remove", format!("Remove {name}"), act("plugin.unload", dev.clone(), "Remove Device")))
        .child(crate::card_more::toggle(s, t, target, dv)));
    if let Some((said, failed)) = crate::knobs::device_of(d, target, &id).and_then(crate::card_more::model) {
        c = c.child(label(said.clone(), T_SMALL, if failed { t.mute } else { t.text_dim }).key(format!("card-model-{id}")).role("status").label(format!("Amp model of {name}: {said}")).wrap());
    }
    if let Some(h) = crate::devices_w9::hosting_of(d, target, &id) {
        c = c.child(crate::devices_w9::hosting_row(t, "card-host", target, &id, &h));
    }
    c
}

/// Whether the inspector can show this device: it has the song tracks' and channels' own chains only.
fn inspected(s: &App, target: &str, id: &str) -> bool {
    s.engine.mixer_view().is_some_and(|m| m.device(target, id).is_some())
}

/// Show a device's parameters: in the inspector, or for one it does not have beside its card (again: close).
fn params(s: &App, target: &str, id: &str) -> Command {
    if inspected(s, target, id) {
        return Command::ShowDevice(Some((target.to_string(), id.to_string())));
    }
    let open = s.desk.choice("cards-knobs") == Some(id);
    Command::Desk(DeskCmd::Choose { slot: "cards-knobs".into(), value: if open { String::new() } else { id.to_string() } })
}

/// The parameters of a parallel chain's or a Pattern Editor track's device, as knobs and switches.
fn knobs_of(s: &App, t: &Theme, d: &DeskView, ch: &str, dv: &DeviceView) -> Option<El> {
    let dev = crate::knobs::device_of(d, ch, &dv.id)?;
    let owner = crate::knobs::Owner::Device(ch.to_string(), dv.id.clone(), dv.name.clone());
    Some(rune::col().key(format!("card-knobs-{}", dv.id)).role("group").label(format!("Parameters of {}", dv.name)).w(280.0).padding(6.0).radius(6.0).border(1.0, t.line).child(crate::knobs::group(s, t, &owner, &crate::knobs::device_rows(dev))))
}

pub fn chain_row(s: &App, t: &Theme, d: &DeskView, target: &str, chain: i64, title: &str, devices: &[DeviceView]) -> El {
    let (key, add) = if chain > 0 { (format!("cards-{target}-{chain}"), format!("cards-add-chain-{chain}")) } else { (format!("cards-{target}"), format!("cards-add-{target}")) };
    let mut r = row().gap(4.0).key(key).role("group").label(format!("{title} ({target})"))
        .child(rune::col().w(70.0).gap(2.0).child(label(title, T_SMALL, t.text_dim).wrap())
            .child(btn(t, add, "Add", format!("Add an effect at the end of {title}"), insert_at(target, chain, None))));
    for (i, dv) in devices.iter().enumerate() {
        r = r.child(card(s, t, d, target, chain, i, devices.len(), dv));
        if crate::card_more::open(s).is_some_and(|o| o.0 == target && o.1 == dv.id) {
            r = r.child(crate::card_more::more(s, t, d, target, dv));
        }
        if s.desk.choice("cards-knobs") == Some(&dv.id) && !inspected(s, target, &dv.id) {
            r = r.children(knobs_of(s, t, d, target, dv));
        }
    }
    if devices.is_empty() {
        r = r.child(note(t, "No devices."));
    }
    r
}

pub fn picker(s: &App, t: &Theme, at: &str) -> El {
    let parts: Vec<&str> = at.split(';').collect();
    let (target, chain, pos) = (parts[0].to_string(), parts.get(1).and_then(|x| x.parse::<i64>().ok()).unwrap_or(0), parts.get(2).and_then(|x| x.parse::<i64>().ok()));
    let mut c = column(t, "cards-pick", &format!("Insert an effect ({})", if chain > 0 { format!("parallel chain {chain}") } else { pos.map_or("at the end".into(), |p| format!("at slot {}", p + 1)) }), Some(240.0))
        .child(entry(t, "cards-find-fx", "Filter the effects by name", 200.0, &s.desk.rack.find, |s| &mut s.desk.rack.find, |_s, _| true))
        .child(btn(t, "cards-pick-cancel".into(), "Cancel", "Close the effect list".into(), Command::Desk(DeskCmd::Choose { slot: "insert".into(), value: String::new() })));
    let q = s.desk.rack.find.text.trim().to_lowercase();
    let cat = s.engine.mixer_view().map(|m| m.catalog.clone()).unwrap_or_default();
    for e in cat.iter().filter(|e| e.problem.is_none() && (q.is_empty() || e.name.to_lowercase().contains(&q))).take(40) {
        let mut a = json!({"target": target, "device": e.device});
        if chain > 0 { a["chain"] = json!(chain); }
        if let Some(p) = pos { a["position"] = json!(p); }
        let go = act("plugin.load", a, "Insert Effect");
        c = c.child(crate::ui::on_do(crate::ui::button(t).key(format!("cards-pick-{}", e.device)).h(TARGET).label(format!("Insert {} here", e.name)).child(label(e.name.clone(), T_SMALL, t.text)), move |s: &mut App| {
            s.run(go.clone());
            s.desk.choose("insert", "");
            s.desk.rack.find = rune::TextEdit::default();
        }));
    }
    c
}

/// A device of `rack.get_state`'s or `dsp.get_state`'s lists, as a card shows it.
pub fn device_view(x: &Value) -> DeviceView {
    let params = x["parameters"].as_array().into_iter().flatten().map(|p| crate::mixer_model::ParamView {
        index: p["index"].as_i64().unwrap_or(0), name: p["name"].as_str().unwrap_or("").into(), value: p["value"].as_f64().unwrap_or(0.0), min: p["min"].as_f64().unwrap_or(0.0),
        max: p["max"].as_f64().unwrap_or(1.0), step: p["step"].as_f64().unwrap_or(0.0), boolean: p["type"] == "boolean", read_only: p["read_only"] == true }).collect();
    DeviceView { id: x["id"].as_str().unwrap_or("").into(), name: x["display_name"].as_str().unwrap_or("").into(), enabled: x["enabled"] == true, pending: false, params }
}

/// The rack's parallel chains, a row of cards each.
fn rack_rows(s: &App, t: &Theme, d: &DeskView, ch: &str, r: &Value) -> Vec<El> {
    let rows: Vec<El> = r["chains"].as_array().into_iter().flatten().filter_map(|k| Some((k["chain"].as_i64().filter(|c| *c > 0)?, k)))
        .map(|(i, k)| chain_row(s, t, d, ch, i, &format!("Parallel chain {i}"), &k["device_list"].as_array().into_iter().flatten().map(device_view).collect::<Vec<_>>())).collect();
    if rows.is_empty() { vec![row().gap(4.0).child(label("Parallel chains", T_SMALL, t.text_dim).w(70.0)).child(note(t, "None: the Rack view adds one."))] } else { rows }
}

fn found(t: &Theme, d: &DeskView, tg: &str, q: &str) -> El {
    let mut c = rune::col().gap(2.0).key("cards-found").role("list").label(format!("Parameters matching {q}"));
    for p in d.get("plugin.param_search", &json!({"target": tg, "query": q})).and_then(|v| v["parameters"].as_array().cloned()).unwrap_or_default() {
        let (pl, dn, n) = (p["plugin"].as_str().unwrap_or("").to_string(), p["device"].as_str().unwrap_or("").to_string(), p["name"].as_str().unwrap_or("").to_string());
        let ptg = p["target"].as_str().unwrap_or(tg).to_string();
        c = c.child(btn(t, format!("cards-found-{pl}-{}", p["index"]), &format!("{dn}: {n}"), format!("Show {dn}'s parameters ({n})"), { let chain = d.get("rack.get_state", &json!({"channel": ptg})).and_then(|r| crate::knobs::rack_device(r, &pl)).map_or(0, |x| x.0); if chain > 0 { Command::Desk(DeskCmd::Choose { slot: "cards-knobs".into(), value: pl }) } else { Command::ShowDevice(Some((ptg, pl))) } }));
    }
    c
}

pub fn view(s: &App, t: &Theme, d: &DeskView) -> El {
    let r0 = row().grow(1.0).min_w(0.0).h_full().gap(1.0);
    let chains = targets(s);
    if chains.is_empty() {
        return r0.child(column(t, "cards-none", "Chain", None).child(note(t, "Select a track or a mixer channel to see its devices.")));
    }
    let mut main = column(t, "cards", "Devices in signal order", None);
    if let Some(id) = s.focus_track() {
        let tg = crate::devices_w9::trk(id);
        if let Some(inst) = s.engine.plugins().and_then(|p| p.instrument(&tg)).cloned() {
            main = main.child(row().gap(4.0).key("cards-inst").role("group").label(format!("Instrument {}", inst.name)).child(label("Instrument", T_SMALL, t.text_dim).w(70.0))
                .child(rune::col().w(168.0).padding(6.0).gap(3.0).radius(6.0).fill(t.control).border(1.0, t.line).child(label(inst.name.clone(), T_LABEL, t.text))
                    .child(btn(t, "card-inst-panel".into(), "Panel", format!("Show {}'s panel (Synth view)", inst.name), Command::Desk(DeskCmd::Choose { slot: "devices-view".into(), value: "synth".into() })))));
        }
    }
    let mut rows = rune::col().gap(6.0);
    for (tg, title, devs) in &chains {
        rows = rows.child(chain_row(s, t, d, tg, 0, title, devs));
    }
    if let Some((_, ch, _)) = crate::desk_ui::selected_channel(s) {
        if let Some(r) = d.get("rack.get_state", &json!({"channel": ch})) {
            rows = rack_rows(s, t, d, &ch, r).into_iter().fold(rows, |c, r| c.child(r));
        }
    }
    let q = s.desk.choice("cards-find").unwrap_or("").to_string();
    // The scroller is a box of its own: a column that scrolls sideways lays its rows side by side.
    main = main.child(row().key("cards-scroll").w_full().scroll_x().child(rows)).child(row().gap(3.0).center_y().child(label("Find parameter:", T_SMALL, t.text_dim))
        .child(entry(t, "cards-find", "Find a parameter of this track or channel by name (Enter)", 150.0, &s.desk.rack.pfind, |s| &mut s.desk.rack.pfind, |s, text| { s.desk.choose("cards-find", text.trim()); true })));
    if let Some((tg, q)) = search(s).filter(|_| !q.is_empty()) {
        main = main.child(found(t, d, &tg, &q));
    }
    let r0 = r0.child(main);
    match s.desk.choice("insert").filter(|x| !x.is_empty()) {
        Some(at) => r0.child(picker(s, t, at)),
        None => r0,
    }
}
