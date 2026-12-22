//! The Scripts view of the Workspace tab (wave 4, W16): Lua control-surface scripts, the Qt
//! Customise > Controller Scripts menu (`ShellCommandMenusCustomise.cpp:55`: Start Script..., Script
//! State, Stop Script...). Start is `controller.script_start` (a name, an absolute .lua file and,
//! when the script is to hear a controller, the MIDI client's input and output port names), the
//! list is `controller.script_state` (read again every second while shown: the counters move with
//! no event) and Stop is `controller.script_stop`. Running scripts are device state: not recorded,
//! not saved, no undo step. A refusal (an unreadable file, a Lua error with its line) is the engine's.

use rune::{El, col, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::DeskView;
use crate::desk_ui::{btn, note};
use crate::state::*;
use crate::theme::*;
use crate::ui::label;
use crate::w16::W16Cmd;
use crate::ws::{WsCmd, field, group, result, send};

fn w(c: WsCmd) -> Command {
    Command::W16(W16Cmd::Ws(c))
}

/// The arguments of a start from the typed fields, or why nothing is sent.
pub fn start_args(name: &str, path: &str, input: &str, output: &str) -> Result<Value, String> {
    let (name, path) = (name.trim(), path.trim());
    if name.is_empty() {
        return Err("Not sent: a controller script needs a name".into());
    }
    if !std::path::Path::new(path).is_absolute() {
        return Err("Not sent: the script is an absolute path to a .lua file".into());
    }
    let mut a = json!({"name": name, "path": path});
    for (k, v) in [("input", input.trim()), ("output", output.trim())] {
        if !v.is_empty() {
            a[k] = json!(v);
        }
    }
    Ok(a)
}

pub fn run(s: &mut App, c: WsCmd) {
    match c {
        WsCmd::ScriptStart => {
            let u = &s.w16.ws;
            match start_args(&u.script_name.text, &u.script_path.text, &u.script_in.text, &u.script_out.text) {
                Ok(a) => {
                    let label = format!("Script: start {}", a["name"].as_str().unwrap_or(""));
                    send(s, "controller.script_start", a, label);
                }
                Err(why) => s.w16.ws.said = why,
            }
        }
        WsCmd::ScriptStop(name) => send(s, "controller.script_stop", json!({"name": name}), format!("Script: stop {name}")),
        _ => {}
    }
}

fn state_words(x: &Value) -> String {
    let mut w = vec![if x["running"] == true { "running" } else { "stopped" }.to_string()];
    if x["faulted"] == true {
        w.push("faulted".into());
    }
    if x["port_lost"] == true {
        w.push("input port lost".into());
    }
    if x["output_port_lost"] == true {
        w.push("output port lost".into());
    }
    w.join(", ")
}

fn script(t: &Theme, i: usize, x: &Value) -> El {
    let name = x["name"].as_str().unwrap_or("").to_string();
    let port = |k: &str| x[k].as_str().filter(|p| !p.is_empty()).unwrap_or("none").to_string();
    let counts = format!("{} events received, {} handled, {} dropped; {} commands run, {} feedback messages sent; {} errors, {} reconnects",
        x["received"], x["handled"], x["dropped"], x["commands"], x["feedback_sent"], x["errors"], x["reconnects"]);
    let mut c = col().key(format!("script-{i}")).role("listitem").label(format!("Script {name}: {}", state_words(x))).w_full().gap(2.0).padding(6.0).radius(4.0).border(1.0, t.line)
        .child(row().center_y().gap(6.0).w_full()
            .child(label(format!("{name} ({})", state_words(x)), T_LABEL, t.text).grow(1.0).min_w(0.0).truncate())
            .child(btn(t, format!("script-stop-{i}"), "Stop", format!("Stop script {name} and release its MIDI ports"), w(WsCmd::ScriptStop(name.clone())))))
        .child(note(t, format!("{} · input {} · output {}", x["path"].as_str().unwrap_or(""), port("input"), port("output"))))
        .child(row().key(format!("script-counts-{i}")).role("status").label(counts.clone()).child(note(t, counts)));
    if let Some(e) = x["last_error"].as_str().filter(|e| !e.is_empty()) {
        c = c.child(label(format!("Last error: {e}"), T_SMALL, t.meter_hot).wrap());
    }
    for l in x["log"].as_array().into_iter().flatten().rev().take(5) {
        c = c.child(note(t, l.as_str().map_or(l.to_string(), String::from)));
    }
    c
}

pub fn view(s: &App, t: &Theme, d: &DeskView) -> El {
    let u = &s.w16.ws;
    let mut list = col().key("script-list").role("list").label("Running scripts").w_full().gap(4.0);
    match d.get("controller.script_state", &json!({})) {
        Some(v) => {
            let scripts = v["scripts"].as_array().cloned().unwrap_or_default();
            if scripts.is_empty() {
                list = list.child(note(t, "No controller script is running."));
            }
            for (i, x) in scripts.iter().enumerate() {
                list = list.child(script(t, i, x));
            }
        }
        None => list = list.child(note(t, d.failure("controller.script_state", &json!({})).map_or("Reading the running scripts...".to_string(), |f| format!("The engine refused to read the scripts: {f}")))),
    }
    col().key("scripts-view").w_full().gap(8.0)
        .child(group(t, "script-start", "Start a controller script")
            .child(note(t, "A Lua script hears a controller's MIDI (on_midi), runs engine commands and sends feedback. It runs sandboxed: no files, no system access. A running script of the same name is replaced."))
            .child(row().gap(6.0).center_y().flex_wrap()
                .child(field(t, "script-name", "Script name", "Name", &u.script_name, 140.0, |s| &mut s.w16.ws.script_name, WsCmd::ScriptStart))
                .child(field(t, "script-path", "Script file (absolute path to a .lua file)", "/path/to/script.lua", &u.script_path, 320.0, |s| &mut s.w16.ws.script_path, WsCmd::ScriptStart)))
            .child(row().gap(6.0).center_y().flex_wrap()
                .child(field(t, "script-in", "MIDI input port (optional)", "Input port", &u.script_in, 200.0, |s| &mut s.w16.ws.script_in, WsCmd::ScriptStart))
                .child(field(t, "script-out", "MIDI output port (optional)", "Output port", &u.script_out, 200.0, |s| &mut s.w16.ws.script_out, WsCmd::ScriptStart))
                .child(btn(t, "script-start-btn".into(), "Start Script", "Start the script under the name".into(), w(WsCmd::ScriptStart))))
            .child(note(t, "Port names are the MIDI client's, as Studio > Controllers lists them for Mackie Control; without them the script runs unbound.")))
        .child(group(t, "script-state", "Script state").child(list))
        .child(result(s, t, "script-result", "Script"))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_start_needs_a_name_and_an_absolute_file_and_names_only_the_ports_given() {
        // A path that is absolute on the platform under test: "/x/pad.lua" is not one on Windows.
        let abs = if cfg!(windows) { "C:\\x\\pad.lua" } else { "/x/pad.lua" };
        assert_eq!(start_args(" pad ", abs, "", " "), Ok(json!({"name": "pad", "path": abs})));
        assert_eq!(start_args("pad", abs, "In 1", "Out 1"), Ok(json!({"name": "pad", "path": abs, "input": "In 1", "output": "Out 1"})));
        assert!(start_args("", abs, "", "").unwrap_err().contains("needs a name"));
        assert!(start_args("pad", "pad.lua", "", "").unwrap_err().contains("absolute path"));
    }
}
