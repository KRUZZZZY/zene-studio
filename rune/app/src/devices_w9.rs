//! W9: the Devices panel's wave-3 views and their reads, in one place so the shared panel files
//! (`devices_ui.rs`, `desk_ui.rs`) carry one line each: Chain (device cards, `cards_ui.rs`), Rack
//! (`rack_ui.rs` with the XY pad), Canvas (the chain canvas, `patcher_ui.rs`), Drums (`drum_ui.rs`),
//! Synth (a built-in instrument's panel, `synth_ui.rs`) and Clip FX (`clipfx_ui.rs`).

use rune::El;
use serde_json::Value;

use crate::desk::DeskView;
use crate::state::*;
use crate::theme::Theme;

/// Every view of the Devices panel, in the chooser's order.
pub const VIEWS: &[(&str, &str)] = &[("device", "Device"), ("control", "Control"), ("track", "Track"), ("instrument", "Instrument"), ("chain", "Chain"), ("rack", "Rack"), ("canvas", "Canvas"), ("drums", "Drums"), ("synth", "Synth"), ("clipfx", "Clip FX")];

fn shown(s: &App) -> &str {
    s.desk.choice("devices-view").unwrap_or("device")
}

/// The reads of a wave-3 view while it is shown (`None`: not one of these views).
pub fn wants(s: &App) -> Option<Vec<(String, Value)>> {
    Some(match shown(s) {
        "track" => crate::track_window::wants(s),
        "chain" => crate::cards_ui::wants(s),
        "rack" => crate::rack_ui::wants(s),
        "canvas" => crate::patcher_ui::wants(s),
        "drums" => crate::drum_ui::wants(s),
        "synth" => crate::synth_ui::wants(s),
        "clipfx" => crate::clipfx_ui::wants(s),
        _ => return None,
    })
}

pub fn view(s: &App, t: &Theme, d: &DeskView, v: &str) -> Option<El> {
    Some(match v {
        "track" => crate::track_window::view(s, t, d),
        "chain" => crate::cards_ui::view(s, t, d),
        "rack" => crate::rack_ui::view(s, t, d),
        "canvas" => crate::patcher_ui::view(s, t, d),
        "drums" => crate::drum_ui::view(s, t, d),
        "synth" => crate::synth_ui::view(s, t),
        "clipfx" => crate::clipfx_ui::view(s, t, d),
        _ => return None,
    })
}

/// The hosting entry of a device in `oop.get_state`: an effect (`fx-<n>`) or the instrument (`inst`).
pub fn hosting_of(d: &DeskView, target: &str, plugin: &str) -> Option<Value> {
    let v = d.get("oop.get_state", &serde_json::json!({}))?;
    let c = v["chains"].as_array()?.iter().find(|c| c["id"] == target)?;
    if plugin == "inst" {
        return c["instrument"].is_object().then(|| c["instrument"].clone());
    }
    c["devices"].as_array()?.iter().find(|x| x["device"] == plugin).cloned()
}

/// A device's hosting as controls (the Qt effect menu's hosting mode): where it runs, the two modes
/// as chips where the engine says the device can choose (`oop.set_mode`), Restart for a running
/// client (`oop.restart`), and otherwise the engine's reason. `kp` prefixes the keys.
pub fn hosting_row(t: &Theme, kp: &str, target: &str, plugin: &str, dv: &Value) -> El {
    use crate::desk_ui::{act, btn, chip, note};
    let h = &dv["hosting"];
    let state = h["state"].as_str().unwrap_or("in-process").to_string();
    let name = dv["label"].as_str().unwrap_or(plugin).to_string();
    let separate = state == "separate-process";
    let dev = serde_json::json!({"target": target, "plugin": plugin});
    let mut r = rune::row().gap(3.0).center_y().flex_wrap().key(format!("{kp}-{target}-{plugin}")).role("group").label(format!("Hosting of {name} on {target}: {state}"))
        .child(crate::ui::label(format!("{name}: {state}"), crate::theme::T_SMALL, t.text));
    if h["can_choose_mode"] == true {
        for (m, on) in [("in-process", !separate), ("separate-process", separate)] {
            let mut a = dev.clone();
            a["mode"] = serde_json::json!(m);
            r = r.child(chip(t, format!("{kp}-{target}-{plugin}-{m}"), m, format!("Run {name} {}", if m == "in-process" { "in this process" } else { "in a process of its own (a crash in it cannot take the engine down)" }), on, act("oop.set_mode", a, "Hosting Mode")));
        }
        if h["can_restart"] == true && separate {
            r = r.child(btn(t, format!("{kp}-restart-{target}-{plugin}"), "Restart", format!("Start {name}'s client process again"), act("oop.restart", dev, "Restart Process")));
        }
    } else {
        r = r.child(note(t, h["family"]["reason"].as_str().unwrap_or("this device runs in this process").to_string()));
    }
    r
}

/// The engine id of a UI track.
pub fn trk(id: crate::model::TrackId) -> String {
    format!("trk-{id}")
}

/// A mixer strip's tooltip (the Qt strip's, `MixerLatencyText.h`): its name, then from `pdc.report`
/// the latency its effects add, a hardware insert's, the point its input is aligned to and, on the
/// master, the whole mix's - each in frames (the report carries no sample rate to turn them into
/// milliseconds), and nothing more where they are all 0.
pub fn strip_tip(s: &App, info: Option<&crate::mixer_model::StripInfo>, name: &str) -> String {
    let found = info.and_then(|i| i.channel.clone()).and_then(|ch| {
        let r = s.engine.desk()?.get("pdc.report", &serde_json::json!({}))?;
        let c = r["channels"].as_array()?.iter().find(|c| c["id"] == ch.as_str())?.clone();
        Some((c, r["total_latency_frames"].as_i64().unwrap_or(0)))
    });
    match found {
        Some((c, total)) => format!("{name}{}", latency_lines(&c, total)),
        None => name.to_string(),
    }
}

/// The latency lines of one `pdc.report` channel (empty when it adds and waits for nothing).
pub fn latency_lines(c: &Value, total: i64) -> String {
    let n = |k: &str| c[k].as_i64().unwrap_or(0);
    let mut tip = String::new();
    if n("chain_latency_frames") > 0 {
        tip.push_str(&format!("\nEffects latency: {} frames", n("chain_latency_frames")));
    }
    match c["hardware_insert_latency_source"].as_str().unwrap_or("off") {
        src @ ("override" | "measured") => tip.push_str(&format!("\nHardware insert latency: {} frames ({})", n("hardware_insert_latency_frames"), if src == "override" { "typed" } else { "measured" })),
        "unmeasured" => tip.push_str("\nHardware insert latency: not measured (ping it or type a figure)"),
        _ => {}
    }
    if n("input_latency_frames") > 0 {
        tip.push_str(&format!("\nInput aligned to {} frames", n("input_latency_frames")));
    }
    if c["is_master"] == true && total > 0 {
        tip.push_str(&format!("\nMix latency, compensated: {total} frames"));
    }
    tip
}

#[cfg(test)]
mod tests {
    use serde_json::json;

    #[test]
    fn a_strip_tooltip_says_its_delay_compensation_as_the_qt_strip_does() {
        assert_eq!(super::latency_lines(&json!({"chain_latency_frames": 0, "input_latency_frames": 0, "hardware_insert_latency_source": "off"}), 0), "");
        let t = super::latency_lines(&json!({"is_master": true, "chain_latency_frames": 64, "input_latency_frames": 128, "hardware_insert_latency_source": "unmeasured"}), 192);
        assert_eq!(t, "\nEffects latency: 64 frames\nHardware insert latency: not measured (ping it or type a figure)\nInput aligned to 128 frames\nMix latency, compensated: 192 frames");
    }
}
