//! W9: a device card's "More" section (the rest of the Qt effect menu, `EffectDeviceMenu.cpp`):
//! Compatibility and Editor (`plugin.options`: keep running, the generic editor, the latency delay
//! compensation uses instead of the device's own, the editor's zoom), Rename Parameter
//! (`plugin.param_rename`: an alias per parameter, an empty one puts the own name back), and for the
//! two devices the Qt menu singles out: a Convolution Reverb's impulse response
//! (`plugin.impulse_load`, the chosen file) and a Recorder's take (`plugin.record` on/off: no undo
//! step, the engine's answer is said; `plugin.recorder_land` puts the last take on a new track).
//! W19: a device that holds an amp model (Neural Amp) opens another here (`plugin.open_file`).
//! Reads while open: `plugin.options` and the chain's `dsp.get_state` (the plug-in's name).

use rune::{El, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::{DeskCmd, DeskView};
use crate::desk_ui::{act, btn, chip, note, value};
use crate::mixer_model::DeviceView;
use crate::state::*;
use crate::theme::*;
use crate::ui::{label, section};

/// The card whose More section is open: (target, plugin).
pub fn open(s: &App) -> Option<(String, String)> {
    let v = s.desk.choice("card-more").filter(|x| !x.is_empty())?;
    v.split_once(';').map(|(a, b)| (a.to_string(), b.to_string()))
}

pub fn wants(s: &App) -> Vec<(String, Value)> {
    open(s).map(|(t, p)| vec![("plugin.options".to_string(), json!({"target": t, "plugin": p})), ("dsp.get_state".to_string(), json!({"target": t}))]).unwrap_or_default()
}

/// The button on a card that opens or closes its More section.
pub fn toggle(s: &App, t: &Theme, target: &str, dv: &DeviceView) -> El {
    let me = (target.to_string(), dv.id.clone());
    let on = open(s).as_ref() == Some(&me);
    chip(t, format!("card-more-{}", dv.id), "More", format!("Compatibility, parameter names and file options of {}", dv.name), on, Command::Desk(DeskCmd::Choose { slot: "card-more".into(), value: if on { String::new() } else { format!("{target};{}", dv.id) } }))
}

/// The engine's plug-in name of a device (`dsp.get_state`), once read.
fn plugin_name(d: &DeskView, target: &str, id: &str) -> Option<String> {
    let v = d.get("dsp.get_state", &json!({"target": target}))?;
    let own = v["chains"][0]["devices"].as_array()?.iter().find(|x| x["id"] == id);
    // W17: or a device of the rack's parallel chains.
    own.or_else(|| crate::knobs::rack_device(d.get("rack.get_state", &json!({"channel": target}))?, id).map(|x| x.1))?["plugin"].as_str().map(String::from)
}

/// W19: what a device says of its amp model, in the engine's words, and whether the model failed; `None`
/// for a device without one (or an engine that does not publish it).
pub fn model(dev: &Value) -> Option<(String, bool)> {
    let state = dev["model_state"].as_str()?;
    let (path, said) = (dev["model_path"].as_str().unwrap_or(""), dev["model_status"].as_str().unwrap_or(state));
    let file = path.rsplit(['/', '\\']).next().unwrap_or(path);
    // The engine's words carry the whole path; the card has room for the file's name.
    let said = if path.is_empty() { said.to_string() } else { said.replace(path, file) };
    Some((if path.is_empty() || said.contains(file) { said } else { format!("{file}: {said}") }, state == "failed"))
}

/// Whether a device in this answer (`rack.get_state`, `dsp.get_state`) is still loading its model.
pub fn loading(v: &Value) -> bool {
    v["chains"].as_array().into_iter().flatten().flat_map(|k| k["device_list"].as_array().or(k["devices"].as_array()).into_iter().flatten()).any(|x| x["model_state"] == "loading")
}

fn names(s: &App, t: &Theme, target: &str, dv: &DeviceView, o: &Value) -> El {
    let mut c = rune::col().gap(2.0).key(format!("more-names-{}", dv.id)).role("list").label(format!("Parameter names of {}", dv.name));
    for p in &dv.params {
        let alias = o["aliases"][&p.name].as_str().unwrap_or("").to_string();
        let key = format!("alias:{target}:{}:{}", dv.id, p.index);
        let shown = if alias.is_empty() { p.name.clone() } else { format!("{alias} ({})", p.name) };
        c = c.child(row().gap(3.0).center_y().role("listitem").label(shown.clone())
            .child(label(shown, T_SMALL, t.text_dim).grow(1.0).truncate())
            .child(value(s, t, key, &format!("Your name for {} of {} (empty: its own name)", p.name, dv.name), if alias.is_empty() { "Rename...".into() } else { alias.clone() }, alias, 90.0)));
    }
    c
}

/// The More section of one card.
pub fn more(s: &App, t: &Theme, d: &DeskView, target: &str, dv: &DeviceView) -> El {
    let dev = json!({"target": target, "plugin": dv.id});
    let with = |k: &str, v: Value| { let mut a = dev.clone(); a[k] = v; a };
    let (id, name) = (dv.id.clone(), dv.name.clone());
    let mut c = rune::col().key(format!("more-{id}")).role("group").label(format!("More of {name}")).w(300.0).padding(6.0).gap(3.0).radius(6.0).fill(t.panel).border(1.0, t.line)
        .child(section(t, &format!("{name}: compatibility and editor")));
    let Some(o) = d.get("plugin.options", &dev).cloned() else {
        return c.child(note(t, d.failure("plugin.options", &dev).unwrap_or("Reading the device's options...")));
    };
    let (keep, generic, lat) = (o["keep_running"] == true, o["generic_editor"] == true, o["latency_override"].as_i64().unwrap_or(-1));
    c = c.child(row().gap(3.0).flex_wrap()
        .child(chip(t, format!("more-keep-{id}"), "Keep running", format!("Never put {name} to sleep on silence"), keep, act("plugin.options", with("keep_running", json!(!keep)), "Keep Running")))
        .child(chip(t, format!("more-generic-{id}"), "Generic editor", format!("Open the host's generic controls instead of {name}'s own window"), generic, act("plugin.options", with("generic_editor", json!(!generic)), "Generic Editor"))));
    let shown = if lat < 0 { "its own".to_string() } else { format!("{lat} frames") };
    c = c.child(row().gap(3.0).center_y().child(label("Latency compensated:", T_SMALL, t.text_dim))
        .child(value(s, t, format!("latency:{target}:{id}"), &format!("Latency of {name} for delay compensation, in frames"), shown, if lat < 0 { String::new() } else { lat.to_string() }, 76.0))
        .child(btn(t, format!("more-latency-own-{id}"), "Own", format!("Use the latency {name} reports itself"), if lat < 0 { Command::Desk(DeskCmd::Say(format!("{name} uses its own latency already"))) } else { act("plugin.options", with("latency_override", json!(-1)), "Latency Override") })));
    let scale = o["editor_scale"].as_f64().unwrap_or(1.0);
    c = c.child(row().gap(3.0).center_y().child(label("Editor zoom:", T_SMALL, t.text_dim))
        .child(value(s, t, format!("scale:{target}:{id}"), &format!("Zoom {name}'s own window opens at (0.5 to 3)"), format!("{scale}"), format!("{scale}"), 56.0)));
    match plugin_name(d, target, &id).as_deref() {
        Some("convolutionreverb") => {
            let f = crate::drum_ui::chosen(s);
            c = c.child(section(t, "Impulse response")).child(crate::drum_ui::file_row(s, t, "more"))
                .child(btn(t, format!("more-impulse-{id}"), "Load the chosen file", format!("Load the chosen audio file into {name} as its impulse response"), act("plugin.impulse_load", with("path", json!(f)), "Load Impulse Response")));
        }
        Some("insertrecorder") => {
            c = c.child(section(t, "Recorder")).child(row().gap(3.0).flex_wrap()
                .child(btn(t, format!("more-rec-on-{id}"), "Record", format!("Record what passes {name} to a new take (no sound is changed)"), act("plugin.record", with("on", json!(true)), "Record What Passes Here")))
                .child(btn(t, format!("more-rec-off-{id}"), "Stop", format!("Stop {name}'s take"), act("plugin.record", with("on", json!(false)), "Stop Recording")))
                .child(btn(t, format!("more-rec-land-{id}"), "Take to a new track", format!("Put {name}'s last take on a new audio track"), act("plugin.recorder_land", dev.clone(), "Put the Last Take on a New Track"))))
                .child(note(t, "The engine reports a take only in its answer to Record and Stop (shown in the status line)."));
        }
        // W19: any device that holds an amp model says so in its row.
        _ if crate::knobs::device_of(d, target, &id).and_then(model).is_some() => {
            let f = crate::drum_ui::chosen(s);
            let go = if f.is_empty() { Command::Desk(DeskCmd::Say("Choose a .nam file first".into())) } else { act("plugin.open_file", with("path", json!(f)), "Open Amp Model") };
            c = c.child(section(t, "Amp model")).child(crate::drum_ui::file_row(s, t, "more"))
                .child(btn(t, format!("more-model-{id}"), "Open the chosen file", format!("Open the chosen .nam file in {name} as its amp model"), go));
        }
        _ => {}
    }
    c.child(section(t, "Parameter names")).child(names(s, t, target, dv, &o))
}
