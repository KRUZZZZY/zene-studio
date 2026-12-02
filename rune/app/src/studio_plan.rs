//! The Studio tab's actions that take typed values (wave 3, W12): each is checked here (the engine's
//! schema ranges, a pitch, a path) and becomes one engine command, or is refused with the reason and
//! nothing is sent. Buttons with fixed arguments send theirs directly (`studio::run`).

use serde_json::{Value, json};

use crate::state::App;
use crate::studio::int_arg;

/// (section, command, arguments, label) or nothing to send (the action was the UI's own).
pub type Plan = Option<(String, &'static str, Value, String)>;

fn some(sec: &str, c: &'static str, args: Value, label: &str) -> Result<Plan, String> {
    Ok(Some((sec.to_string(), c, args, label.to_string())))
}

fn need(text: &str, what: &str) -> Result<String, String> {
    let t = text.trim();
    if t.is_empty() { Err(format!("Type {what} first: nothing was sent")) } else { Ok(t.to_string()) }
}

/// An optional MIDI channel typed 1..16 (empty or "any": every channel, the engine's -1).
fn channel(text: &str) -> Result<i64, String> {
    let t = text.trim();
    if t.is_empty() || t.eq_ignore_ascii_case("any") {
        return Ok(-1);
    }
    match t.parse::<i64>() {
        Ok(n) if (1..=16).contains(&n) => Ok(n - 1),
        _ => Err(format!("'{t}' is not a MIDI channel: type 1 to 16, or leave it empty for any channel")),
    }
}

/// A 1-based track or scene number as the engine's 0-based index.
fn index(s: &App, text: &str, what: &str, arg: &str) -> Result<i64, String> {
    let n = int_arg(s, &format!("{}", text.trim().parse::<i64>().map_err(|_| format!("'{}' is not a {what} number", text.trim()))? - 1), what, "session.bind", arg)?;
    Ok(n)
}

fn on(arg: &str) -> bool {
    arg == "on"
}

pub fn plan(s: &mut App, a: &str, arg: &str) -> Result<Plan, String> {
    let t = |k: &str| s.studio.text(k).to_string();
    match a {
        "lc.schedule" => {
            let source = need(&s.studio.source.text, "the Lua to schedule")?;
            let mut args = json!({"source": source, "hook": s.studio.choice("lc.hook").unwrap_or("bar")});
            if !t("lc.id").trim().is_empty() {
                args["id"] = json!(t("lc.id").trim());
            }
            if !t("lc.budget").trim().is_empty() {
                args["budget"] = json!(int_arg(s, &t("lc.budget"), "the instructions per fire", "livecode.schedule", "budget")?);
            }
            some("live", "livecode.schedule", args, "Schedule Live Code")
        }
        "lc.load" => {
            s.studio.loading = Some(arg.to_string());
            Ok(None)
        }
        "lc.file" => {
            let path = need(&t("lc.path"), "the .lua file's full path")?;
            let text = std::fs::read_to_string(&path).map_err(|e| format!("Open File: cannot read {path}: {e}"))?;
            s.studio.source = rune::TextEdit::new(&text);
            s.status = format!("Read {path} into the editor: scheduling is a separate step");
            Ok(None)
        }
        "collab.host" => {
            let mut args = json!({"consent": true, "map_port": s.studio.choice("co.map") != Some("off")});
            if !t("co.name").trim().is_empty() {
                args["name"] = json!(t("co.name").trim());
            }
            if !t("co.port").trim().is_empty() {
                args["port"] = json!(int_arg(s, &t("co.port"), "the port", "collab.host", "port")?);
            }
            some("collab", "collab.host", args, "Host Collaboration")
        }
        "collab.invite" => some("invite", "collab.invite", json!({"role": s.studio.choice("co.role").unwrap_or("editor"), "scope": arg}), "Copy Invite"),
        "collab.join" => {
            let mut args = json!({"invite": need(&t("co.invite"), "an invite (ZENE1-...)")?});
            if !t("co.name").trim().is_empty() {
                args["name"] = json!(t("co.name").trim());
            }
            some("collab", "collab.join", args, "Join Session")
        }
        "collab.role" => {
            let (peer, role) = arg.split_once(':').ok_or("collab.role takes PEER:ROLE")?;
            some("collab", "collab.set_role", json!({"peer": peer.parse::<i64>().map_err(|_| "no such peer")?, "role": role}), "Peer Role")
        }
        "link.tempo" => {
            let bpm: f64 = t("sy.tempo").trim().parse().map_err(|_| format!("'{}' is not a tempo in BPM", t("sy.tempo").trim()))?;
            if !(bpm.is_finite() && bpm > 0.0) {
                return Err(format!("{bpm} is not a tempo: not sent"));
            }
            some("sync", "link.set_session_tempo", json!({"bpm": bpm}), "Declare Session Tempo")
        }
        "link.quantum" => some("sync", "link.set_quantum", json!({"quantum": int_arg(s, arg, "the quantum", "link.set_quantum", "quantum")?}), "Link Quantum"),
        "clock.send" => {
            let mut args = json!({"enabled": on(arg)});
            if let Some(p) = s.studio.choice("ck.out") {
                args["port"] = json!(p);
            }
            some("clock", "clock.master_set", args, if on(arg) { "Send MIDI Clock" } else { "Stop Sending MIDI Clock" })
        }
        "clock.follow" => {
            let mut args = json!({"enabled": on(arg), "follow_tempo": s.studio.choice("ck.tempo") == Some("on"), "source_port": s.studio.choice("ck.src").unwrap_or("")});
            if !t("ck.drift").trim().is_empty() {
                args["drift_bound_ms"] = json!(int_arg(s, &t("ck.drift"), "the drift bound", "clock.slave_set", "drift_bound_ms")?);
            }
            some("clock", "clock.slave_set", args, if on(arg) { "Follow External Clock" } else { "Stop Following Clock" })
        }
        "bind.add" => {
            let action = s.studio.choice("bd.action").unwrap_or("scene").to_string();
            let key = crate::roll_edit::parse_pitch(&t("bd.key")).map_err(|e| format!("Bind: {e}"))?;
            let mut args = json!({"action": action, "key": key, "channel": channel(&t("bd.ch"))?});
            if action == "slot" {
                args["track"] = json!(index(s, &t("bd.track"), "track", "track")?);
            }
            if action != "stop_all" {
                args["scene"] = json!(index(s, &t("bd.scene"), "scene", "scene")?);
            }
            some("bind", "session.bind", args, "Bind Controller Note")
        }
        "bind.learn" => {
            let action = s.studio.choice("bd.action").unwrap_or("scene").to_string();
            let mut args = json!({"action": action});
            if action == "slot" {
                args["track"] = json!(index(s, &t("bd.track"), "track", "track")?);
            }
            if action != "stop_all" {
                args["scene"] = json!(index(s, &t("bd.scene"), "scene", "scene")?);
            }
            some("bind", "session.bind_learn", args, "Learn Controller Note")
        }
        "ctl.connect" => {
            let input = s.studio.choice("ctl.in").ok_or("Choose the controller's input port first: nothing was sent")?.to_string();
            some("mcu", "session.bindings_connect", json!({"input": input}), "Open Launcher Controller")
        }
        "bind.remove" => {
            let (k, c) = arg.split_once(':').ok_or("bind.remove takes KEY:CHANNEL")?;
            some("bind", "session.unbind", json!({"key": k.parse::<i64>().unwrap_or(-1), "channel": c.parse::<i64>().unwrap_or(-1)}), "Remove Controller Binding")
        }
        "cbind.add" => {
            let trigger = s.studio.choice("cb.trigger").unwrap_or("note").to_string();
            let mut args = json!({"trigger": trigger, "channel": channel(&t("cb.ch"))?});
            if trigger == "cc" {
                args["controller"] = json!(int_arg(s, &need(&t("cb.num"), "the controller number")?, "the controller number", "session.bind_command", "controller")?);
            } else {
                args["key"] = json!(crate::roll_edit::parse_pitch(&t("cb.num")).map_err(|e| format!("Bind: {e}"))?);
            }
            match (t("cb.cmd").trim(), t("cb.wf").trim()) {
                ("", "") => return Err("Type the command id (for example transport.play) or a workflow's name: nothing was sent".into()),
                (c, "") => args["command"] = json!(c),
                (_, w) => args["workflow"] = json!(w),
            }
            some("cbind", "session.bind_command", args, "Bind Controller to Command")
        }
        "cbind.remove" => {
            let p: Vec<&str> = arg.split(':').collect();
            let [trigger, n, ch] = p[..] else { return Err("cbind.remove takes TRIGGER:NUMBER:CHANNEL".into()) };
            let num = if trigger == "cc" { "controller" } else { "key" };
            some("cbind", "session.unbind_command", json!({"trigger": trigger, num: n.parse::<i64>().unwrap_or(-1), "channel": ch.parse::<i64>().unwrap_or(-1)}), "Remove Command Binding")
        }
        "mcu.connect" => {
            let input = s.studio.choice("mcu.in").ok_or("Choose the surface's input port first: nothing was sent")?.to_string();
            let output = s.studio.choice("mcu.out").ok_or("Choose the surface's output port first: nothing was sent")?.to_string();
            some("mcu", "surface.mcu_connect", json!({"input": input, "output": output}), "Connect Mackie Control")
        }
        "mcu.bank" => some("mcu", "surface.mcu_bank", json!({"bank": int_arg(s, arg, "the bank", "surface.mcu_bank", "bank")?}), "Surface Bank"),
        "osc.start" => {
            let addr = if t("osc.addr").trim().is_empty() { "127.0.0.1".to_string() } else { t("osc.addr").trim().to_string() };
            let port = if t("osc.port").trim().is_empty() { 9000 } else { int_arg(s, &t("osc.port"), "the port", "osc.start", "port")? };
            some("osc", "osc.start", json!({"address": addr, "port": port, "scope": s.studio.choice("osc.scope").unwrap_or("remote")}), "Start OSC Server")
        }
        "ramp.set" => {
            let p: Vec<&str> = arg.splitn(3, '|').collect();
            let [track, param, mode] = p[..] else { return Err("ramp.set takes TRACK|PARAMETER|MODE".into()) };
            some("ramps", "automation.ramp_set", json!({"track": track, "parameter": param, "mode": mode}), "Automation Precision")
        }
        "ps.set" => {
            let p: Vec<&str> = arg.splitn(3, '|').collect();
            let [m, target, v] = p[..] else { return Err("ps.set takes MODULATOR|TARGET|on/off".into()) };
            some("ramps", "modulator.per_sample_set", json!({"modulator": m, "target": target.parse::<i64>().unwrap_or(-1), "per_sample": on(v)}), "Per-Sample Modulation")
        }
        "mts.scale" => some("tuning", "mts.load_scale", json!({"path": need(&t("mts.scale"), "the .scl file's full path")?}), "Load Scala Scale"),
        "mts.keymap" => some("tuning", "mts.load_keymap", json!({"path": need(&t("mts.keymap"), "the .kbm file's full path")?}), "Load Keymap"),
        "import.loopwarp" => some("import", "settings.set", json!({"key": "import/loopwarp", "value": if on(arg) { "follow_project" } else { "keep_unstretched" }}), "Auto-Warp Dropped Loops"),
        _ if a.starts_with("ar.") => crate::studio_artic::plan(s, a, arg),
        _ if a.starts_with("th.") => crate::studio_theme::plan(s, a, arg),
        _ => paths(s, a, arg),
    }
}

/// Preferences > Folders: a plug-in format's own folders, added to or removed from (`plugin.paths_set`
/// replaces the whole list, so it is built from the engine's last answer).
fn paths(s: &App, a: &str, arg: &str) -> Result<Plan, String> {
    let (format, dir) = arg.split_once('|').unwrap_or((arg, ""));
    let have: Vec<String> = s.engine.desk().and_then(|d| d.get("plugin.paths_get", &json!({}))).and_then(|v| v["formats"].as_array().cloned()).unwrap_or_default()
        .into_iter().find(|f| f["format"] == format).and_then(|f| f["dirs"].as_array().cloned()).unwrap_or_default()
        .into_iter().filter_map(|d| d.as_str().map(String::from)).collect();
    let dirs: Vec<String> = match a {
        "paths.add" => {
            let new = need(s.studio.text(&format!("pa.{format}")), "a folder's full path")?;
            if !std::path::Path::new(&new).is_absolute() {
                return Err(format!("'{new}' is not a full path: a plug-in folder is absolute. Nothing was sent"));
            }
            let mut v: Vec<String> = have.into_iter().filter(|d| *d != new).collect();
            v.push(new);
            v
        }
        "paths.remove" => have.into_iter().filter(|d| d != dir).collect(),
        "paths.clear" => Vec::new(),
        _ => return Err(format!("no Studio action {a}")),
    };
    some("paths", "plugin.paths_set", json!({"format": format, "dirs": dirs}), "Plug-in Folders")
}
