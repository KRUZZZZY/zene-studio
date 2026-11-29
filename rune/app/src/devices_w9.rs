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
pub const VIEWS: &[(&str, &str)] = &[("device", "Device"), ("control", "Control"), ("instrument", "Instrument"), ("chain", "Chain"), ("rack", "Rack"), ("canvas", "Canvas"), ("drums", "Drums"), ("synth", "Synth"), ("clipfx", "Clip FX")];

fn shown(s: &App) -> &str {
    s.desk.choice("devices-view").unwrap_or("device")
}

/// The reads of a wave-3 view while it is shown (`None`: not one of these views).
pub fn wants(s: &App) -> Option<Vec<(String, Value)>> {
    Some(match shown(s) {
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
        "chain" => crate::cards_ui::view(s, t, d),
        "rack" => crate::rack_ui::view(s, t, d),
        "canvas" => crate::patcher_ui::view(s, t, d),
        "drums" => crate::drum_ui::view(s, t, d),
        "synth" => crate::synth_ui::view(s, t),
        "clipfx" => crate::clipfx_ui::view(s, t, d),
        _ => return None,
    })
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
