//! The Studio tab's frame and its first views (wave 3, W12): the view chooser, the shared pieces
//! (typed fields, choice chips, a section's result line, the hosting question), Live Code,
//! Collaborate, and Sync and MIDI Clock. The other views are `studio_ui2.rs`; what each action
//! sends is `studio.rs` and `studio_plan.rs`.

use rune::{El, col, row, text_input};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::DeskView;
use crate::desk_ui::{btn, chip, column, note};
use crate::state::App;
use crate::studio::*;
use crate::surface::RunState;
use crate::theme::*;
use crate::ui::{button, label, on_cmd};

fn edit_field(s: &mut App) -> &mut rune::TextEdit {
    &mut s.studio.edit
}

/// A typed field: pressed, it is typed into; Enter keeps the text for the section's buttons.
pub fn field(s: &App, t: &Theme, key: &str, name: &str, hint: &str, w: f32) -> El {
    if s.studio.editing.as_deref() == Some(key) {
        return crate::ui::entry(t, &format!("sedit-{key}"), name, w, &s.studio.edit, edit_field, |s, _| {
            let k = s.studio.editing.clone().unwrap_or_default();
            s.run(cmd(StudioCmd::Submit(k)));
            s.studio.editing.is_none()
        });
    }
    let v = s.studio.text(key);
    let shown = if v.is_empty() { hint.to_string() } else { v.to_string() };
    let words = format!("{name}: {}", if v.is_empty() { "empty".to_string() } else { v.to_string() });
    on_cmd(button(t).key(format!("sf-{key}")).w(w).h(22.0).label(words.clone()).help(format!("{words}. Press to type")).child(label(shown, T_SMALL, if v.is_empty() { t.text_faint } else { t.text }).truncate()), cmd(StudioCmd::Edit(Some((key.to_string(), v.to_string())))))
}

/// The engine's choices for `slot` as chips; `lit` is the engine's current value when it has one.
pub fn chips(s: &App, t: &Theme, slot: &str, title: &str, values: &[String], lit: Option<&str>) -> El {
    let mut r = row().key(format!("sc-{slot}")).role("radiogroup").label(title.to_string()).w_full().flex_wrap().gap(3.0).center_y().child(label(format!("{title}:"), T_SMALL, t.text_dim));
    if values.is_empty() {
        return r.child(label("reading the engine's choices ...", T_SMALL, t.text_faint));
    }
    let lit = lit.map(String::from).or_else(|| s.studio.choice(slot).map(String::from));
    for v in values {
        r = r.child(chip(t, format!("sc-{slot}-{v}"), v, format!("{title}: {v}"), lit.as_deref() == Some(v.as_str()), cmd(StudioCmd::Choose(slot.into(), v.clone()))));
    }
    r
}

/// An on/off switch whose state is the engine's (`on`), each press one engine command.
pub fn switch(t: &Theme, key: &str, name: &str, on: bool, c: Command) -> El {
    let b = crate::ui::toggle(t, on, t.accent).key(key.to_string()).role("switch").label(format!("{name}: {}", if on { "on" } else { "off" })).help(name.to_string())
        .child(label(if on { "On" } else { "Off" }, T_SMALL, if on { t.on_accent } else { t.text_dim }));
    row().gap(6.0).center_y().child(on_cmd(b, c)).child(label(name.to_string(), T_SMALL, t.text))
}

/// The newest run of section `sec`, in a sentence (the engine's refusal in its words).
pub fn outcome(s: &App, t: &Theme, sec: &str) -> El {
    let Some(r) = crate::studio::outcome(s, sec) else { return col() };
    let words = match &r.state {
        RunState::Done(v) => format!("{}: done{}", crate::surface_model::title_of(&r.cmd), v["last_notice"].as_str().filter(|n| !n.is_empty()).map_or(String::new(), |n| format!(". {n}"))),
        _ => r.sentence(),
    };
    let failed = matches!(r.state, RunState::Failed { .. });
    label(words.clone(), T_SMALL, if failed { t.mute } else { t.text_dim }).wrap().key(format!("so-{sec}")).role("status").label(words)
}

/// A live sentence of the engine's state, named for assistive technology as it reads.
pub fn status(t: &Theme, key: &str, words: impl Into<String>) -> El {
    let w = words.into();
    label(w.clone(), T_SMALL, t.text).wrap().key(key.to_string()).role("status").label(w)
}

pub fn get<'a>(d: &'a DeskView, c: &str) -> Option<&'a Value> {
    d.get(c, &json!({}))
}

/// "Reading ..." or the engine's refusal, for a read not answered yet.
pub fn pending(t: &Theme, d: &DeskView, c: &str, args: &Value) -> El {
    note(t, d.failure(c, args).map_or_else(|| format!("Reading {c} ..."), |why| format!("{c}: the engine refused: {why}")))
}

pub fn view(s: &App, t: &Theme) -> El {
    let body = row().key("studio").role("region").label("Studio").grow(1.0).min_h(0.0).w_full().gap(1.0).fill(t.line);
    let Some(d) = s.engine.desk() else { return body.child(col().grow(1.0).padding(14.0).fill(t.panel).child(note(t, NO_ENGINE))) };
    let mut views = col().key("studio-views").role("radiogroup").label("Studio view").w(132.0).h_full().padding(6.0).gap(4.0).fill(t.panel).scroll(rune::ScrollSpec { stick_bottom: false });
    for (v, id, title) in VIEWS {
        views = views.child(chip(t, format!("studio-view-{id}"), title, format!("Show {title}"), s.studio.view == *v, cmd(StudioCmd::Show(Some(*v)))).w_full());
    }
    let cols = match s.studio.view {
        View::Live => live(s, t, d),
        View::Collab => collab(s, t, d),
        View::Sync => sync(s, t, d),
        View::Control => crate::studio_ui2::control(s, t, d),
        View::Ramps => crate::studio_ui2::ramps(s, t, d),
        View::Access => crate::studio_ui2::access(s, t),
        View::Artic => crate::studio_artic::view(s, t, d),
    };
    body.child(views).child(cols)
}

/// The view's columns: each scrolls on its own; the row scrolls sideways when they do not fit.
pub fn columns(list: Vec<El>) -> El {
    let mut r = row().grow(1.0).min_w(0.0).h_full().gap(1.0).scroll_x();
    for c in list {
        r = r.child(c);
    }
    r
}

/// Hosting opens a network port: asked first, as the Qt app's prompt asks (Yes sends `consent: true`).
fn host_question(t: &Theme) -> El {
    let q = "Host a collaboration session? This opens a TCP port on this computer (and, with Open the router port on, asks your router to open it to the internet). Anyone you give an invite to can edit this project until you stop hosting. An invite carries the session key: share it like a password.";
    row().key("studio-host-ask").role("alertdialog").label(q).w_full().gap(8.0).padding(6.0).fill(t.bg).center_y()
        .child(label(q, T_SMALL, t.text).wrap().grow(1.0).min_w(0.0))
        .child(btn(t, "studio-host-no".into(), "No", "No: do not host".into(), cmd(StudioCmd::HostNo)))
        .child(btn(t, "studio-host-yes".into(), "Host", "Yes: host the session".into(), cmd(StudioCmd::Host(true))))
}

fn source_editor(s: &App, t: &Theme) -> El {
    let input = text_input(&s.studio.source, T_READOUT).key("lc-source").color(t.text).caret(t.accent, t.accent.alpha(0.3)).label("Lua source to schedule")
        .on_edit(|s: &mut App| &mut s.studio.source);
    col().w_full().h(110.0).padding(6.0).radius(4.0).fill(t.bg).border(1.0, t.line).focus_within_ring(2.0, 0.0, t.accent).scroll(rune::ScrollSpec { stick_bottom: false }).child(input)
}

fn live(s: &App, t: &Theme, d: &DeskView) -> El {
    let hooks = choices(s, "livecode.schedule", "hook");
    let editor = column(t, "lc-editor", "Live Code: a Lua script the engine evaluates on its own", Some(430.0))
        .child(note(t, "Lua evaluated on the chosen boundary, for example: if song.position_bars() % 4 == 0 then transport.set_tempo(120) end. Scheduling an id that already exists replaces its script."))
        .child(source_editor(s, t))
        .child(row().gap(6.0).center_y().child(field(s, t, "lc.id", "Schedule id", "lc-1 (empty: the clock picks)", 170.0))
            .child(field(s, t, "lc.budget", "Instructions per fire", "0: the engine's", 130.0)))
        .child(chips(s, t, "lc.hook", "Hook", &hooks, None))
        .child(row().gap(4.0)
            .child(btn(t, "lc-schedule".into(), "Schedule", "Compile-check and schedule the editor's source on the chosen boundary".into(), act("lc.schedule", "")))
            .child(btn(t, "lc-undo".into(), "Undo", "Undo the last edit (the engine's journal): restores the script a schedule replaced, or rearms a cancelled one".into(), Command::Undo)))
        .child(row().gap(4.0).child(field(s, t, "lc.path", "Lua file to open", "full path of a .lua file", 250.0))
            .child(btn(t, "lc-file".into(), "Open File", "Read the .lua file into the editor; scheduling is a separate step".into(), act("lc.file", ""))))
        .child(outcome(s, t, "live"));
    let mut table = column(t, "lc-table", "Scheduled scripts", Some(380.0));
    match get(d, "livecode.get_state") {
        None => table = table.child(pending(t, d, "livecode.get_state", &json!({}))),
        Some(v) => {
            let c = &v["counters"];
            table = table.child(note(t, format!("{} scheduled; fires {}, errors {}, over budget {}; the clock polls every {} ms", v["count"], c["fires"], c["errors"], c["budget_exceeded"], v["poll_ms"])));
            for x in v["schedules"].as_array().into_iter().flatten() {
                let id = x["id"].as_str().unwrap_or("").to_string();
                let words = format!("{id}: every {}, budget {}, {} bytes, fired {}, errors {}, over budget {}, last fire {}{}", x["hook"].as_str().unwrap_or(""), x["budget"], x["source_bytes"], x["fires"], x["errors"], x["budget_exceeded"],
                    if x["last_fire_ticks"].as_i64().unwrap_or(-1) < 0 { "never".to_string() } else { format!("at tick {}", x["last_fire_ticks"]) },
                    x["last_error"].as_str().filter(|e| !e.is_empty()).map_or(String::new(), |e| format!("; last failure: {e}")));
                table = table.child(row().key(format!("lc-row-{id}")).role("listitem").label(words.clone()).gap(4.0).center_y().w_full()
                    .child(label(words, T_SMALL, t.text).wrap().grow(1.0).min_w(0.0))
                    .child(btn(t, format!("lc-load-{id}"), "Load Source", format!("Put the captured script of {id} into the editor"), act("lc.load", &id)))
                    .child(btn(t, format!("lc-cancel-{id}"), "Cancel Schedule", format!("Take {id} off the clock (Undo rearms it)"), run("live", "livecode.unschedule", json!({"id": id}), "Cancel Schedule"))));
            }
        }
    }
    columns(vec![editor, table])
}

fn peers(v: &Value) -> Vec<(String, Option<i64>)> {
    let mut out = Vec::new();
    if let Some(h) = v.get("host") {
        out.push((format!("{} - host (you), listening on port {}", h["name"].as_str().unwrap_or(""), h["port"]), None));
        for p in h["peers"].as_array().into_iter().flatten() {
            out.push((format!("{} ({}) - {}", p["name"].as_str().unwrap_or(""), p["role"].as_str().unwrap_or(""), if p["connected"] != false { "connected" } else { "disconnected" }), p["id"].as_i64()));
        }
    }
    if let Some(p) = v.get("peer") {
        out.push((format!("host at {} - {}; your role {}", p["host"].as_str().unwrap_or(""), p["state"].as_str().unwrap_or(""), p["role"].as_str().unwrap_or("")), None));
    }
    out
}

fn collab(s: &App, t: &Theme, d: &DeskView) -> El {
    let Some(v) = get(d, "collab.get_state") else { return pending(t, d, "collab.get_state", &json!({})) };
    let mode = v["mode"].as_str().unwrap_or("idle");
    let roles = choices(s, "collab.invite", "role");
    let mut who = column(t, "co-peers", "Who is connected", Some(300.0))
        .child(status(t, "co-status", format!("Collaboration is {mode}. {}", v["last_notice"].as_str().unwrap_or(""))));
    if v["available"] == false {
        who = who.child(note(t, v["reason"].as_str().unwrap_or("This engine was built without collaboration.")));
    }
    for (i, (words, id)) in peers(v).into_iter().enumerate() {
        let mut r = row().key(format!("co-peer-{i}")).role("listitem").label(words.clone()).gap(4.0).center_y().w_full().child(label(words, T_SMALL, t.text).wrap().grow(1.0).min_w(0.0));
        if let Some(id) = id {
            for role in &roles {
                r = r.child(btn(t, format!("co-role-{id}-{role}"), role, format!("Make peer {id} a {role}"), act("collab.role", &format!("{id}:{role}"))));
            }
        }
        who = who.child(r);
    }
    who = who.child(note(t, v["undo"].as_str().unwrap_or("")));
    let invite = match crate::studio::outcome(s, "invite").map(|r| &r.state) {
        Some(RunState::Done(x)) => col().w_full().gap(2.0).child(label(format!("Invite ({} at {}). It carries the session key: send it only to that person. {}", x["role"].as_str().unwrap_or(""), x["address"].as_str().unwrap_or(""), x["warning"].as_str().unwrap_or("")), T_SMALL, t.text_dim).wrap())
            .child(label(x["invite"].as_str().unwrap_or("").to_string(), T_READOUT, t.text).key("co-invite").role("textbox").label("The invite, to copy").selectable(true)),
        _ => outcome(s, t, "invite"),
    };
    let mut host = column(t, "co-host-col", "Host", Some(320.0));
    if s.studio.ask_host {
        host = host.child(host_question(t));
    }
    let host = host
        .child(row().gap(4.0).child(field(s, t, "co.name", "Your name for peers", "your name", 150.0)).child(field(s, t, "co.port", "TCP port", "41740", 80.0)))
        .child(chips(s, t, "co.map", "Open the router port", &["on".to_string(), "off".to_string()], None))
        .child(row().gap(4.0).child(btn(t, "co-host".into(), "Host...", "Host a session (asked first: it opens a network port)".into(), cmd(StudioCmd::Host(false))))
            .child(btn(t, "co-stop".into(), "Stop hosting", "Disconnect every peer and remove the router mapping".into(), run("collab", "collab.stop", json!({}), "Stop Hosting"))))
        .child(chips(s, t, "co.role", "Role the invite grants", &roles, None))
        .child(row().gap(4.0).child(btn(t, "co-copy".into(), "Copy invite", "The invite for the chosen role (the router's address when it worked, else the LAN address)".into(), act("collab.invite", "auto")))
            .child(btn(t, "co-copy-lan".into(), "Copy LAN invite", "The invite with this computer's LAN address".into(), act("collab.invite", "lan"))))
        .child(invite);
    let join = column(t, "co-join-col", "Join", Some(300.0))
        .child(field(s, t, "co.invite", "Invite to join", "paste an invite (ZENE1-...)", 260.0))
        .child(row().gap(4.0).child(btn(t, "co-join".into(), "Join", "Join with the invite: the host's project replaces the open one".into(), act("collab.join", "")))
            .child(btn(t, "co-leave".into(), "Leave", "Leave the session; the project stays open here as it was".into(), run("collab", "collab.leave", json!({}), "Leave Session")))
            .child(btn(t, "co-resync".into(), "Re-sync", "Send the host's project again".into(), run("collab", "collab.resync", json!({}), "Re-sync"))))
        .child(outcome(s, t, "collab"));
    columns(vec![who, host, join])
}

fn port_chips(s: &App, t: &Theme, slot: &str, title: &str, ports: &[String], lit: Option<&str>, any: bool) -> El {
    let mut v: Vec<String> = ports.to_vec();
    if any {
        v.insert(0, String::new());
    }
    let mut r = row().key(format!("sc-{slot}")).role("radiogroup").label(title.to_string()).w_full().flex_wrap().gap(3.0).center_y().child(label(format!("{title}:"), T_SMALL, t.text_dim));
    if v.is_empty() {
        return r.child(label("the engine's MIDI client has no such port", T_SMALL, t.text_faint));
    }
    let lit = s.studio.choice(slot).or(lit);
    for (i, p) in v.iter().enumerate() {
        let shown = if p.is_empty() { "Any Input" } else { p.as_str() };
        r = r.child(chip(t, format!("sc-{slot}-{i}"), shown, format!("{title}: {shown}"), lit == Some(p.as_str()), cmd(StudioCmd::Choose(slot.into(), p.clone()))));
    }
    r
}

fn strings(v: &Value) -> Vec<String> {
    v.as_array().into_iter().flatten().filter_map(|x| x.as_str().map(String::from)).collect()
}

fn link_words(v: &Value) -> String {
    let n = v["peer_count"].as_i64().unwrap_or(0);
    if v["enabled"] != true {
        return "Sync (Link): Disabled.".into();
    }
    format!("Sync (Link): Enabled - {n} peer(s) connected. Session tempo {:.2} BPM; this engine {:.2} BPM, phase error {:.3} beats.", v["session_tempo"].as_f64().unwrap_or(0.0), v["engine_tempo"].as_f64().unwrap_or(0.0), v["phase_error_beats"].as_f64().unwrap_or(0.0))
}

fn clock_words(v: &Value) -> String {
    let (m, sl) = (&v["master"], &v["slave"]);
    let sending = if m["enabled"] != true { "not sending" } else if m["port_ready"] == true { "sending" } else { "sending, no output port" };
    let follow = if sl["enabled"] != true { "not following".to_string() } else if sl["locked"] != true { "following: no lock".to_string() } else { format!("following: locked at {:.1} BPM", sl["tempo_bpm"].as_f64().unwrap_or(0.0)) };
    format!("Clock {sending}, {follow}. {} clock message(s) sent; {} received, {} ignored from another port.", m["emitted_total"], sl["pulses"], sl["ignored"])
}

fn sync(s: &App, t: &Theme, d: &DeskView) -> El {
    let mut link = column(t, "sy-link", "Session sync (Ableton Link)", Some(360.0));
    match get(d, "link.get_state") {
        None => link = link.child(pending(t, d, "link.get_state", &json!({}))),
        Some(v) => {
            let on = v["enabled"] == true;
            link = link.child(status(t, "sy-status", link_words(v)))
                .child(note(t, "Play in time with Ableton Live, Bitwig, Reason and other Link apps on this network: a shared tempo and beat phase (joining announces this computer on the local network)."))
                .child(switch(t, "sy-sync", "Sync", on, run("sync", "link.set_enabled", json!({"enabled": !on}), if on { "Sync Off" } else { "Sync On" })))
                .child(switch(t, "sy-startstop", "Share start and stop", v["start_stop_sync"] == true, run("sync", "link.set_start_stop_sync", json!({"start_stop_sync": v["start_stop_sync"] != true}), "Share Start and Stop")));
            let q = v["quantum"].as_i64().unwrap_or(4);
            let mut qs = row().key("sy-quantum").role("radiogroup").label("Quantum (beats)").w_full().flex_wrap().gap(3.0).center_y().child(label("Quantum:", T_SMALL, t.text_dim));
            for n in [1i64, 2, 3, 4, 6, 8, 16] {
                qs = qs.child(chip(t, format!("sy-q-{n}"), &n.to_string(), format!("Quantum {n} beats"), q == n, act("link.quantum", &n.to_string())));
            }
            link = link.child(qs).child(row().gap(4.0).center_y().child(field(s, t, "sy.tempo", "Session tempo to declare (BPM)", "BPM", 90.0))
                .child(btn(t, "sy-tempo".into(), "Declare tempo", "Declare this tempo to every peer".into(), act("link.tempo", ""))));
            for p in v["peers"].as_array().into_iter().flatten() {
                link = link.child(note(t, format!("Peer {}: {:.2} BPM, quantum {}", p["name"].as_str().or(p["id"].as_str()).unwrap_or("?"), p["tempo"].as_f64().unwrap_or(0.0), p["quantum"])));
            }
        }
    }
    let link = link.child(outcome(s, t, "sync"));
    let mut clock = column(t, "sy-clock", "MIDI Clock", Some(380.0));
    match get(d, "clock.get_state") {
        None => clock = clock.child(pending(t, d, "clock.get_state", &json!({}))),
        Some(v) => {
            let (m, sl) = (&v["master"], &v["slave"]);
            let midi = get(d, "midi.device_list");
            let outs = midi.map(|x| strings(&x["writable"])).unwrap_or_default();
            let ins = midi.map(|x| strings(&x["readable"])).unwrap_or_default();
            let sending = m["enabled"] == true;
            let following = sl["enabled"] == true;
            clock = clock.child(status(t, "ck-status", clock_words(v)))
                .child(port_chips(s, t, "ck.out", "Send on", &outs, m["port"].as_str(), false))
                .child(switch(t, "ck-send", "Send Clock (clock, start, stop and song position on the transport's own edges)", sending, act("clock.send", if sending { "off" } else { "on" })))
                .child(port_chips(s, t, "ck.src", "Clock Source", &ins, sl["source_port"].as_str(), true))
                .child(chips(s, t, "ck.tempo", "Follow Its Tempo", &["on".to_string(), "off".to_string()], Some(if sl["follow_tempo"] == true { "on" } else { "off" })))
                .child(field(s, t, "ck.drift", "Drift bound in ms", &format!("{} ms", sl["drift_bound_ms"]), 90.0))
                .child(switch(t, "ck-follow", "Follow External Clock (measure the tempo of an incoming MIDI clock)", following, act("clock.follow", if following { "off" } else { "on" })));
        }
    }
    let clock = clock.child(outcome(s, t, "clock"));
    columns(vec![link, clock])
}
