//! Carrying out desk commands (W3): acts go to the engine; a typed value is checked (refused with
//! the reason, the text kept, never clamped) and turned into the one command its field names.

use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::*;
use crate::state::*;

/// The command a submitted field asks for: (command, arguments, label), or why it is refused.
fn field_act(key: &str, text: &str) -> Result<(&'static str, Value, &'static str), String> {
    let parts: Vec<&str> = key.split(':').collect();
    let arg = |i: usize| parts.get(i).copied().unwrap_or("").to_string();
    let name = || {
        let n = text.trim();
        if n.is_empty() { Err("A name is needed: nothing was sent".to_string()) } else { Ok(n.to_string()) }
    };
    Ok(match parts[0] {
        "send" => ("mixer.send_to", json!({"channel": arg(1), "to": arg(2), "amount": parse_db(text)?}), "Send Level"),
        "span" => ("mixer.send_pan", json!({"channel": arg(1), "to": arg(2), "pan": parse_in(text, "the send's pan", -100.0, 100.0)? / 100.0}), "Send Pan"),
        "return" => ("mixer.create_return", json!({"channel": arg(1), "name": name()?}), "New Return"),
        "snap-store" => ("mixer.snapshot_store", json!({"name": name()?}), "Store Snapshot"),
        "eq" => {
            let (lo, hi, what) = if arg(2) == "mid_freq" { (100.0, 10000.0, "the mid frequency") } else { (-18.0, 18.0, "the EQ band") };
            ("mixer.channel_eq", json!({"channel": arg(1), arg(2): parse_in(text, what, lo, hi)?}), "Channel EQ")
        }
        "vca-new" => ("vca.create", json!({"name": name()?}), "New VCA Group"),
        "vca-name" => ("vca.rename", json!({"group": arg(1), "name": name()?}), "Rename VCA Group"),
        "vca-gain" => {
            let g = parse_db(text)?;
            if g > 2.0 {
                return Err(format!("{text} dB is above the group fader's +6 dB: not sent"));
            }
            ("vca.set_gain", json!({"group": arg(1), "gain": g}), "VCA Fader")
        }
        "preset" => ("plugin.preset_save", json!({"target": arg(1), "plugin": arg(2), "name": name()?}), "Save Preset"),
        "chain" => ("chain.save", json!({"target": arg(1), "name": name()?}), "Save Chain Preset"),
        // W19: the preset's name is all that follows, a colon in it too.
        "chain-name" => {
            let (was, to) = (key.split_once(':').map_or("", |x| x.1), name()?);
            if was == to {
                return Err(format!("The chain preset is called {to} already: nothing was sent"));
            }
            ("chain.rename", json!({"name": was, "to": to}), "Rename Chain Preset")
        }
        "tmpl" => ("controller.template_save", json!({"name": name()?}), "Save Template"),
        "mod-new" => ("modulator.create", json!({"name": name()?}), "New Modulator"),
        "mod-rate" => {
            let (lo, hi) = (arg(2).parse().unwrap_or(0.01), arg(3).parse().unwrap_or(20.0));
            ("modulator.rate_set", json!({"modulator": arg(1), "rate": parse_in(text, "the rate", lo, hi)?}), "Modulator Rate")
        }
        "mod-depth" => ("modulator.depth_set", json!({"modulator": arg(1), "target": arg(2).parse::<i64>().unwrap_or(0), "depth": parse_in(text, "the depth", -1.0, 1.0)?}), "Modulation Depth"),
        "macro-new" => ("rack.macro_add", json!({"channel": arg(1), "name": name()?}), "Add Macro"),
        "macro" => ("rack.macro_set", json!({"channel": arg(1), "macro": arg(2), "value": parse_in(text, "the macro", 0.0, 1.0)?}), "Set Macro"),
        "pdc" => {
            let v = parse_in(text, "the manual delay", -8192.0, 8192.0)?;
            if v.fract() != 0.0 {
                return Err(format!("{text} is not a whole number of samples: not sent"));
            }
            ("pdc.set_offset", json!({"target": arg(1), "offset_samples": v as i64}), "Manual Delay")
        }
        // W9: a device's compatibility options and parameter aliases, a track's name and note delay.
        "latency" => {
            let v = parse_in(text, "the latency", 0.0, 1048576.0)?;
            if v.fract() != 0.0 {
                return Err(format!("{text} is not a whole number of frames: not sent"));
            }
            ("plugin.options", json!({"target": arg(1), "plugin": arg(2), "latency_override": v as i64}), "Latency Override")
        }
        "scale" => ("plugin.options", json!({"target": arg(1), "plugin": arg(2), "editor_scale": parse_in(text, "the editor zoom", 0.5, 3.0)?}), "Editor Zoom"),
        "alias" => ("plugin.param_rename", json!({"target": arg(1), "plugin": arg(2), "index": arg(3).parse::<i64>().unwrap_or(0), "alias": text.trim()}), "Rename Parameter"),
        "trk-name" => ("track.rename", json!({"track": arg(1), "name": name()?}), "Rename Track"),
        "trk-delay" => {
            let v = parse_in(text, "the note delay", 0.0, 500.0)?;
            if v.fract() != 0.0 {
                return Err(format!("{text} is not a whole number of milliseconds: not sent"));
            }
            ("track.set_delay", json!({"track": arg(1), "delay_ms": v as i64}), "Note Delay")
        }
        "quar" => ("plugin.scan_cache_quarantine_add", json!({"path": name()?, "reason": "quarantined from Rune"}), "Quarantine Plug-in"),
        // W17: a knob of a track's or a song controller's own rows.
        "knob" => return crate::knobs::field_act(&parts, text),
        "ctl-name" => ("songcontroller.rename", json!({"index": parts.get(1).and_then(|i| i.parse::<i64>().ok()), "name": name()?}), "Rename Controller"),
        // W13: the Arrangement views' fields; what is not one of them is W15's typed device or mixer value
        // (`arr13::field_act` falls through to `w15_fields::field_act`, which ends the chain with the refusal).
        _ => return crate::arr13::field_act(&parts, text),
    })
}

impl App {
    pub fn run_desk(&mut self, c: DeskCmd) {
        match c {
            DeskCmd::Act { cmd, args, label } => {
                if cmd == "plugin.delta" {
                    let k = format!("delta:{}:{}", args["target"].as_str().unwrap_or(""), args["plugin"].as_str().unwrap_or(""));
                    self.desk.choose(&k, if args["on"] == true { "on" } else { "off" });
                }
                if let Some((c, l)) = crate::knobs::own_act(&cmd, &label) {
                    return self.knob_act(c, &args, l);
                }
                match self.engine.desk_act(&cmd, &args, &label) {
                    Ok(()) => self.status = format!("{label}: sent"),
                    Err(e) => self.status = e,
                }
            }
            DeskCmd::Edit(None) => self.desk.editing = None,
            DeskCmd::Edit(Some((key, text))) => {
                self.desk.edit = rune::TextEdit::new(&text);
                self.desk.edit.focused = true;
                self.desk.editing = Some(key);
            }
            DeskCmd::Submit(key) => {
                if self.desk.editing.as_deref() != Some(key.as_str()) {
                    self.status = format!("{key} is not being typed into");
                    return;
                }
                let text = self.desk.edit.text.clone();
                match field_act(&key, &text) {
                    Ok((cmd, args, label)) => {
                        self.desk.editing = None;
                        self.run(Command::Desk(DeskCmd::Act { cmd: cmd.into(), args, label: label.into() }));
                    }
                    Err(e) => self.status = e,
                }
            }
            DeskCmd::Choose { slot, value } => self.desk.choose(&slot, &value),
            DeskCmd::Show(devices) => self.show_tab(if devices { DockTab::Devices } else { DockTab::Routing }),
            DeskCmd::Say(text) => self.status = text,
            DeskCmd::TrackWindow(id) => self.open_track_window(id),
            DeskCmd::View(v) => {
                // Shown, never toggled away (a view's menu item always shows it).
                self.show_dock = true;
                self.dock_tab = DockTab::Devices;
                self.desk.choose("devices-view", v);
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::field_act;

    #[test]
    fn typed_fields_become_one_command_or_are_refused_with_the_reason() {
        let (c, a, _) = field_act("send:ch-1:ch-2", "-6").unwrap();
        assert_eq!(c, "mixer.send_to");
        assert!((a["amount"].as_f64().unwrap() - 0.501).abs() < 0.001);
        assert!(field_act("eq:ch-1:low", "30").unwrap_err().contains("outside"), "refused, not clamped (the engine would clamp it silently)");
        assert!(field_act("vca-gain:vca-0", "+9").is_err());
        assert!(field_act("pdc:ch-1", "1.5").is_err());
        assert!(field_act("snap-store", "  ").is_err());
        assert_eq!(field_act("eq:ch-1:mid_freq", "2000").unwrap().1["mid_freq"], 2000.0);
    }
}
