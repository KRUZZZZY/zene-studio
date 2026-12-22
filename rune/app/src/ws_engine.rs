//! The Other Projects and Sync views of the Workspace tab (wave 4, W16).
//!
//! **Other Projects** is the Qt Project > Other Projects menu (`LibraryCommandMenus.cpp:163`):
//! Switch to Last Project, the same keeping this one as the reference, Switch To a recent project
//! (`project.switch`, after this window's own question about unsaved changes, so `save_current` is
//! false as the Qt entries send it), and Paste Tracks From Another Project (`project.paste_tracks`)
//! with its counterpart Copy (`project.copy_tracks`, the selected track). An engine
//! without a clipboard (serve mode without editors) answers the copy with a payload, which the paste gives back.
//!
//! **Sync** is the Qt Sync menu's Link Audio entries and Quantum (`LibraryCommandMenus.cpp:207`):
//! the PCM stream's state (`link.audio_get_state`, read again every second while shown), Start with
//! an optional peer and Stop (`link.audio_set_enabled`), and the Link quantum (`link.set_quantum`).
//! Below it the engine's own facts: its version and protocol (`control.version`), its id families
//! (`control.id_contract`) and the DAWproject and MIDI-file conventions it implements.

use rune::{El, TextEdit, col, row};
use serde_json::{Value, json};

use crate::front::{Answer, Ask, Refusal, Then};
use crate::desk::DeskView;
use crate::desk_ui::{btn, chip, note};
use crate::project_file::FileOp;
use crate::state::*;
use crate::theme::*;
use crate::ui::label;
use crate::ws::{group, result, send};
use crate::ws_launch::{MoreCmd, field, m};

#[derive(Clone, Debug, PartialEq)]
pub enum EngCmd {
    /// `project.switch`: to a path, or to the last project (`true`: keeping this one as reference).
    Switch(Option<String>, bool),
    CopyTracks,
    PasteTracks,
    /// `link.audio_set_enabled`.
    Audio(bool),
    Quantum(i64),
}

#[derive(Default)]
pub struct EngUi {
    pub peer: TextEdit,
    pub port: TextEdit,
}

pub const QUANTA: &[i64] = &[1, 2, 4, 8, 16];
const FACTS: &[(&str, &str)] = &[("control.version", "Engine"), ("control.id_contract", "Ids"), ("dawproject.convention", "DAWproject"), ("interchange.smf_convention", "MIDI files")];

fn e(c: EngCmd) -> crate::command::Command {
    m(MoreCmd::Engine(c))
}

/// The stream's arguments from the typed peer and listen port, or why nothing is sent.
pub fn audio_args(on: bool, peer: &str, port: &str) -> Result<Value, String> {
    if !on {
        return Ok(json!({"enabled": false}));
    }
    let mut a = json!({"enabled": true});
    let (peer, port) = (peer.trim(), port.trim());
    if !peer.is_empty() {
        a["peer"] = json!(peer);
    }
    if !port.is_empty() {
        a["listen_port"] = json!(port.parse::<u16>().map_err(|_| format!("Not sent: the listen port is a number from 0 to 65535, not '{port}'"))?);
    }
    Ok(a)
}

/// The engine's answer to a copy: kept for a paste, here or in another project.
pub fn copied(s: &mut App, name: String, v: &Value) -> Answer {
    let Some(p) = v["payload"].as_str() else { return Err(Refusal { kind: "refused".into(), message: "the engine answered no tracks to keep".into() }) };
    s.w16.ws.said = format!("Copied '{name}': switch to the other project and paste it there");
    s.status = s.w16.ws.said.clone();
    s.front.tracks = Some((name, p.to_string()));
    Ok(json!({}))
}

pub fn run(s: &mut App, c: EngCmd) {
    match c {
        EngCmd::Switch(path, keep_reference) => s.file_replace(FileOp::SwitchProject { path: path.map(Into::into), keep_reference }),
        EngCmd::CopyTracks => match s.focus_track().and_then(crate::w7::etrack) {
            Some(t) => {
                let name = s.focus_track().and_then(|id| s.project.track(id)).map(|t| t.name.clone()).unwrap_or_else(|| t.clone());
                s.w16.ws.said.clear();
                if let Err(why) = s.engine.front_ask(Ask { reply: None, cmd: "project.copy_tracks".into(), args: json!({"tracks": [t]}), then: Then::Tracks(name) }) {
                    s.w16.ws.said = why;
                }
            }
            None => s.w16.ws.said = "Not sent: select a track to copy".into(),
        },
        EngCmd::PasteTracks => {
            // Nothing copied here: the engine's own clipboard, or its refusal.
            let args = s.front.tracks.as_ref().map_or(json!({}), |t| json!({"payload": t.1}));
            send(s, "project.paste_tracks", args, "Project: paste tracks from another project".into());
        }
        EngCmd::Audio(on) => match audio_args(on, &s.w16.launch.eng.peer.text, &s.w16.launch.eng.port.text) {
            Ok(a) => send(s, "link.audio_set_enabled", a, format!("Sync: {} the link audio stream", if on { "start" } else { "stop" })),
            Err(why) => s.w16.ws.said = why,
        },
        EngCmd::Quantum(q) => send(s, "link.set_quantum", json!({"quantum": q}), format!("Sync: quantum {q} beats")),
    }
}

pub fn wants(s: &App) -> Vec<(String, Value)> {
    let r = |c: &str| (c.to_string(), json!({}));
    if crate::ws::shown(s, "projects") {
        vec![r("project.recent")]
    } else if crate::ws::shown(s, "sync") {
        let mut w = vec![r("link.audio_get_state"), r("link.get_state")];
        w.extend(FACTS.iter().map(|f| r(f.0)));
        w
    } else {
        Vec::new()
    }
}

pub fn projects(s: &App, t: &Theme, d: &DeskView) -> El {
    let mut list = col().key("proj-recent").role("list").label("Recent projects").w_full().gap(2.0);
    match d.get("project.recent", &json!({})) {
        Some(v) => {
            let items = v["projects"].as_array().cloned().unwrap_or_default();
            if items.is_empty() {
                list = list.child(note(t, "No other recent project."));
            }
            for (i, p) in items.iter().enumerate() {
                let (name, path) = (p["name"].as_str().unwrap_or("?").to_string(), p["path"].as_str().unwrap_or("").to_string());
                let gone = if p["exists"] == false { " (file missing)" } else { "" };
                list = list.child(row().key(format!("proj-row-{i}")).role("listitem").label(format!("{name}{gone}: {path}")).center_y().gap(6.0).w_full()
                    .child(label(format!("{name}{gone}"), T_LABEL, t.text).w(160.0).truncate())
                    .child(label(path.clone(), T_SMALL, t.text_faint).grow(1.0).min_w(0.0).truncate())
                    .child(btn(t, format!("proj-switch-{i}"), "Switch To", format!("Switch to {name}"), e(EngCmd::Switch(Some(path), false)))));
            }
        }
        None => list = list.child(note(t, d.failure("project.recent", &json!({})).map_or("Reading the recent projects...".to_string(), |f| format!("The engine refused to list the recent projects: {f}")))),
    }
    col().key("projects-view").w_full().gap(8.0)
        .child(group(t, "proj-switch", "Switch project").child(note(t, "Switching asks about unsaved changes first; an unsaved session that is left is kept as one engine undo step."))
            .child(row().gap(6.0).center_y().flex_wrap()
                .child(btn(t, "proj-last".into(), "Switch to Last Project", "Switch to the most recent other project (again switches back)".into(), e(EngCmd::Switch(None, false))))
                .child(btn(t, "proj-last-ref".into(), "Switch to Last Project, Keeping This One as Reference", "Switch, and keep this project open as the reference project".into(), e(EngCmd::Switch(None, true)))))
            .child(list))
        .child(group(t, "proj-tracks", "Tracks between projects").child(note(t, "Copy puts the selected track (device, effects, clips, automation) on the engine window's clipboard; Paste adds the copied tracks to this project, each with its mixer channel (one undo step)."))
            .child(row().gap(6.0).center_y().flex_wrap()
                .child(btn(t, "proj-copy".into(), "Copy Selected Track", "Copy the selected track for another project".into(), e(EngCmd::CopyTracks)))
                .child(btn(t, "proj-paste".into(), "Paste Tracks From Another Project", "Paste the copied tracks into this project".into(), e(EngCmd::PasteTracks)))))
        .child(result(s, t, "proj-result", "Project"))
}

/// One fact of a reply as words: text and numbers as they are, a list by its length.
fn fact(k: &str, v: &Value) -> Option<String> {
    let name = k.replace('_', " ");
    match v {
        Value::String(x) => Some(format!("{name}: {x}")),
        Value::Number(_) | Value::Bool(_) => Some(format!("{name}: {v}")),
        _ => None,
    }
}

fn facts(t: &Theme, d: &DeskView) -> El {
    let mut g = group(t, "eng-facts", "This engine");
    for (cmd, title) in FACTS {
        let Some(v) = d.get(cmd, &json!({})) else {
            g = g.child(note(t, d.failure(cmd, &json!({})).map_or(format!("Reading {cmd}..."), |f| format!("{cmd} refused: {f}"))));
            continue;
        };
        let mut lines: Vec<String> = v.as_object().into_iter().flatten().filter_map(|(k, x)| fact(k, x)).collect();
        for f in v["families"].as_array().into_iter().flatten() {
            lines.push(format!("{} ({}, {}): {} now", f["form"].as_str().unwrap_or("?"), f["persistence"].as_str().unwrap_or("?"), f["document"].as_str().unwrap_or("?"), f["count"]));
        }
        let key = format!("eng-{}", cmd.replace('.', "-"));
        let mut c = col().key(key).role("group").label(title.to_string()).w_full().gap(2.0).child(label(title.to_string(), T_LABEL, t.text_dim));
        for l in lines {
            c = c.child(label(l, T_SMALL, t.text).wrap());
        }
        g = g.child(c);
    }
    g
}

pub fn sync(s: &App, t: &Theme, d: &DeskView) -> El {
    let u = &s.w16.launch.eng;
    let audio = match d.get("link.audio_get_state", &json!({})) {
        Some(a) => {
            let st = &a["stats"];
            let words = format!("Link audio stream: {}{}. Listening on {}:{}, peer {}, {} ms latency. Packets {} in, {} out; {} lost, {} underruns.",
                if a["running"] == true { "running" } else { "stopped" }, a["error"].as_str().filter(|x| !x.is_empty()).map_or(String::new(), |x| format!(" ({x})")),
                a["bind_address"].as_str().unwrap_or("?"), if a["running"] == true { &a["bound_port"] } else { &a["listen_port"] },
                a["peer"].as_str().filter(|p| !p.is_empty()).map_or("none (receive only)".to_string(), |p| format!("{p}:{}", a["peer_port"])), a["latency_ms"],
                st["packets_received"], st["packets_sent"], st["lost_packets"], st["underruns"]);
            let on = a["running"] == true;
            col().w_full().gap(6.0).child(row().key("audio-state").role("status").label(words.clone()).w_full().child(note(t, words)))
                .child(row().gap(6.0).center_y().flex_wrap()
                    .child(field(t, "audio-peer", "Peer to send the master mix to (IPv4 address; empty: receive only)", "Peer IPv4 (optional)", &u.peer, 180.0, |s| &mut s.w16.launch.eng.peer, MoreCmd::Engine(EngCmd::Audio(true))))
                    .child(field(t, "audio-port", "Listen port (empty: the engine's)", "Listen port", &u.port, 100.0, |s| &mut s.w16.launch.eng.port, MoreCmd::Engine(EngCmd::Audio(true))))
                    .child(chip(t, "audio-on".into(), if on { "Stream On" } else { "Stream Off" }, format!("Link audio stream: {}", if on { "on" } else { "off" }), on, e(EngCmd::Audio(!on)))))
        }
        None => col().child(note(t, d.failure("link.audio_get_state", &json!({})).map_or("Reading the link audio stream...".to_string(), |f| format!("The engine refused to read the stream: {f}")))),
    };
    let q = d.get("link.get_state", &json!({})).and_then(|v| v["quantum"].as_i64());
    let mut quanta = row().key("sync-quantum").role("radiogroup").label("Link quantum in beats").gap(6.0).center_y().flex_wrap();
    for x in QUANTA {
        quanta = quanta.child(chip(t, format!("sync-quantum-{x}"), &x.to_string(), format!("Quantum {x} beats"), q == Some(*x), e(EngCmd::Quantum(*x))));
    }
    col().key("sync-view").w_full().gap(8.0)
        .child(group(t, "audio-group", "Link audio").child(note(t, "A PCM stream between Zene instances (float32 stereo over UDP) - not Link tempo sync, which is in Studio > Sync."))
            .child(audio))
        .child(group(t, "quantum-group", "Link quantum").child(note(t, format!("The cycle the shared beat phase is measured against: {} beats now (one undo step a change).", q.map_or("?".to_string(), |q| q.to_string()))))
            .child(quanta))
        .child(facts(t, d))
        .child(result(s, t, "sync-result", "Sync"))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_stream_is_started_with_only_what_was_typed_and_a_fact_is_its_text_or_number() {
        assert_eq!(audio_args(false, "10.0.0.2", "9"), Ok(json!({"enabled": false})));
        assert_eq!(audio_args(true, " ", ""), Ok(json!({"enabled": true})));
        assert_eq!(audio_args(true, "127.0.0.1", "0"), Ok(json!({"enabled": true, "peer": "127.0.0.1", "listen_port": 0})));
        assert!(audio_args(true, "", "70000").unwrap_err().contains("0 to 65535"));
        assert_eq!(fact("format_version", &json!("1.0")), Some("format version: 1.0".into()));
        assert_eq!(fact("proto", &json!(1)), Some("proto: 1".into()));
        assert_eq!(fact("families", &json!([])), None);
    }
}
