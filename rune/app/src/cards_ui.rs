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
//! A parallel chain's devices are not listed by any engine read (`rack.get_state` gives each
//! chain's device count, `dsp.get_state` the channel's own chain only), so its card says how many
//! devices it holds and offers Add: the engine gap is in the W9 report.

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
    let mut w = vec![("oop.get_state".to_string(), json!({}))];
    if let Some((_, ch, _)) = crate::desk_ui::selected_channel(s) {
        w.push(("rack.get_state".into(), json!({"channel": ch})));
    }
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

fn hosting(d: &DeskView, target: &str, id: &str) -> Option<Value> {
    let v = d.get("oop.get_state", &json!({}))?;
    v["chains"].as_array()?.iter().filter(|c| c["id"] == target).flat_map(|c| c["devices"].as_array().cloned().unwrap_or_default()).find(|x| x["id"] == id || x["plugin"] == id).map(|x| x["hosting"].clone())
}

fn card(s: &App, t: &Theme, d: &DeskView, target: &str, i: usize, n: usize, dv: &DeviceView) -> El {
    let (id, name) = (dv.id.clone(), dv.name.clone());
    let dev = json!({"target": target, "plugin": id});
    let with = |k: &str, v: Value| { let mut a = dev.clone(); a[k] = v; a };
    let mut c = rune::col().key(format!("card-{target}-{id}")).role("group").label(format!("{name}, device {} of {n} on {target}, {}", i + 1, if dv.enabled { "on" } else { "bypassed" }))
        .w(168.0).padding(6.0).gap(3.0).radius(6.0).fill(t.control).border(1.0, if dv.enabled { t.line } else { t.mute })
        .child(row().gap(3.0).center_y().child(label(name.clone(), T_LABEL, t.text).grow(1.0).truncate())
            .child(chip(t, format!("card-on-{id}"), if dv.enabled { "On" } else { "Off" }, format!("{name} on (press to bypass)"), dv.enabled, act("plugin.bypass", with("bypass", json!(dv.enabled)), if dv.enabled { "Bypass Device" } else { "Device On" }))));
    let mut mv = row().gap(2.0).flex_wrap();
    if i > 0 {
        mv = mv.child(btn(t, format!("card-left-{id}"), "<", format!("Move {name} earlier"), act("plugin.move", with("position", json!(i - 1)), "Move Device")));
    }
    if i + 1 < n {
        mv = mv.child(btn(t, format!("card-right-{id}"), ">", format!("Move {name} later"), act("plugin.move", with("position", json!(i + 1)), "Move Device")));
    }
    mv = mv.child(btn(t, format!("card-before-{id}"), "Before", format!("Insert an effect before {name}"), insert_at(target, 0, Some(i))))
        .child(btn(t, format!("card-after-{id}"), "After", format!("Insert an effect after {name}"), insert_at(target, 0, Some(i + 1))));
    c = c.child(mv).child(row().gap(2.0).flex_wrap()
        .child(btn(t, format!("card-params-{id}"), "Params", format!("Show {name}'s parameters in the inspector"), Command::ShowDevice(Some((target.to_string(), id.clone())))))
        .child(btn(t, format!("card-fold-{id}"), "Fold", format!("Fold or open {name}'s card (view only, saved with the device)"), act("plugin.fold", dev.clone(), "Fold Device")))
        .child(btn(t, format!("card-rand-{id}"), "Random", format!("Move {name}'s parameters a quarter of the way to random values"), act("plugin.randomise", with("amount", json!(0.25)), "Randomise Device")))
        .child(btn(t, format!("card-blend-{id}"), "Blend A/B", format!("Set {name} half-way between its stored A and B settings"), act("plugin.blend", with("amount", json!(0.5)), "Blend A and B")))
        .child(btn(t, format!("card-rm-{id}"), "Remove", format!("Remove {name}"), act("plugin.unload", dev.clone(), "Remove Device")))
        .child(crate::card_more::toggle(s, t, target, dv)));
    if let Some(h) = hosting(d, target, &id) {
        let state = h["state"].as_str().unwrap_or("in-process").to_string();
        c = c.child(label(format!("Hosting: {state}"), T_SMALL, t.text_faint).truncate());
        if h["can_restart"] == true {
            c = c.child(btn(t, format!("card-restart-{id}"), "Restart process", format!("Start {name}'s client process again"), act("oop.restart", dev.clone(), "Restart Process")));
        }
    }
    c
}

fn chain_row(s: &App, t: &Theme, d: &DeskView, target: &str, title: &str, devices: &[DeviceView]) -> El {
    let mut r = row().gap(4.0).key(format!("cards-{target}")).role("group").label(format!("{title} ({target})"))
        .child(rune::col().w(70.0).gap(2.0).child(label(title, T_SMALL, t.text_dim).wrap())
            .child(btn(t, format!("cards-add-{target}"), "Add", format!("Add an effect at the end of {title}"), insert_at(target, 0, None))));
    for (i, dv) in devices.iter().enumerate() {
        r = r.child(card(s, t, d, target, i, devices.len(), dv));
        if crate::card_more::open(s).is_some_and(|o| o.0 == target && o.1 == dv.id) {
            r = r.child(crate::card_more::more(s, t, d, target, dv));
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

fn rack_row(t: &Theme, ch: &str, r: &Value) -> El {
    let mut row0 = row().gap(4.0).key("cards-rack").role("group").label("Parallel chains of the channel's rack").child(label("Parallel chains", T_SMALL, t.text_dim).w(70.0));
    let mut any = false;
    for k in r["chains"].as_array().into_iter().flatten().filter(|k| k["chain"].as_i64().unwrap_or(0) > 0) {
        any = true;
        let i = k["chain"].as_i64().unwrap_or(0);
        row0 = row0.child(rune::col().w(168.0).padding(6.0).gap(3.0).radius(6.0).fill(t.control).border(1.0, t.line).role("group").label(format!("Parallel chain {i}: {} devices", k["devices"]))
            .child(label(format!("Parallel chain {i}"), T_LABEL, t.text))
            .child(label(format!("{} device(s); the engine lists no chain's devices beyond the count", k["devices"]), T_SMALL, t.text_faint).wrap())
            .child(btn(t, format!("cards-add-chain-{i}"), "Add device", format!("Add an effect to parallel chain {i}"), insert_at(ch, i, None))));
    }
    if !any {
        row0 = row0.child(note(t, "None: the Rack view adds one."));
    }
    row0
}

fn found(t: &Theme, d: &DeskView, tg: &str, q: &str) -> El {
    let mut c = rune::col().gap(2.0).key("cards-found").role("list").label(format!("Parameters matching {q}"));
    for p in d.get("plugin.param_search", &json!({"target": tg, "query": q})).and_then(|v| v["parameters"].as_array().cloned()).unwrap_or_default() {
        let (pl, dn, n) = (p["plugin"].as_str().unwrap_or("").to_string(), p["device"].as_str().unwrap_or("").to_string(), p["name"].as_str().unwrap_or("").to_string());
        let ptg = p["target"].as_str().unwrap_or(tg).to_string();
        c = c.child(btn(t, format!("cards-found-{pl}-{}", p["index"]), &format!("{dn}: {n}"), format!("Show {dn}'s parameters ({n})"), Command::ShowDevice(Some((ptg, pl)))));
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
    let mut rows = rune::col().gap(6.0).scroll_x();
    for (tg, title, devs) in &chains {
        rows = rows.child(chain_row(s, t, d, tg, title, devs));
    }
    if let Some((_, ch, _)) = crate::desk_ui::selected_channel(s) {
        if let Some(r) = d.get("rack.get_state", &json!({"channel": ch})) {
            rows = rows.child(rack_row(t, &ch, r));
        }
    }
    let q = s.desk.choice("cards-find").unwrap_or("").to_string();
    main = main.child(rows).child(row().gap(3.0).center_y().child(label("Find parameter:", T_SMALL, t.text_dim))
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
