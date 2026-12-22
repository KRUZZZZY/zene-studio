//! The mixing desk beyond the strips (wave 1, W3): sends, returns, sidechains, the routing matrix,
//! solo and listen modes, snapshots, the channel EQ, VCA groups, device presets, A/B, delta,
//! replace and copy, chain presets, modulators, MIDI controller mappings, plug-in delay
//! compensation, the plug-in scan cache and racks. No drawing here (`desk_ui.rs`, `devices_ui.rs`)
//! and no engine I/O (`zene_desk.rs`).
//!
//! **The engine is the source of truth.** Every panel shows the replies of the engine's own reads
//! (`routing.matrix`, `vca.list`, `modulator.get_state`, ...) as last answered; nothing is kept on
//! the UI side but what the user is typing and which choice chip is lit. An edit is one engine
//! command (`DeskCmd::Act`); while it is out the panel says so, and when it is answered (or refused,
//! with the engine's own sentence) every read the panels show is asked again. Another connection's
//! edits arrive as `project_changed` events, which do the same. Enumerations (solo modes, tap points,
//! pan laws, modulator shapes, listen modes) are read from the engine's `control.commands_list`
//! schemas, never written here.
//!
//! **Undo** is the engine's journal: each act is one engine step (measured per command, see the
//! README), named as the panel named it, undone one engine step at a time.

use serde_json::{Value, json};

/// The command groups a desk act may address (the panels' commands; not a generic surface).
pub const GROUPS: &[&str] = &["mixer", "vca", "routing", "chain", "rack", "modulator", "controller", "pdc", "plugin", "track", "midi",
    // W6: the Preferences window's engine pages go through this one read/act link too.
    "settings", "audio", "app", "crash", "telemetry", "safestart", "feedback",
    // W8: the mixer console's view options, meters and plug-in hosting.
    "window", "meter", "oop",
    // W12: the Studio tab's reads take their enumerations from the one catalogue through this link.
    "livecode", "collab", "link", "clock", "surface", "osc", "theme", "session", "automation", "device", "mts",
    // W9: the chain canvas's wiring.
    "patcher",
    // W13: the Arrangement panel's views (`arr13.rs`).
    "pattern", "clip", "comp", "range", "arrangement", "transport", "video",
    // W15: the Console view's buses.
    "bus", "freeze", "note",
    // W16: the Workspace tab's key maps.
    "shortcuts",
    // W17: the controller rack.
    "songcontroller"];

/// Commands that are interface or monitor state in the engine (no journal step, no event).
/// The desk's commands that make no undo step: the one shared list (`step_rules`).
pub const UNJOURNALLED: &[&str] = crate::step_rules::NO_STEP;

/// Why the desk panels are empty without an engine.
pub const NO_DESK: &str = "Sends, routing, groups and device tools are the engine's: the demo's simulation has none (start with --engine-bin)";

/// A desk action from a panel, the command layer or a script.
#[derive(Clone, Debug, PartialEq)]
pub enum DeskCmd {
    /// One engine command, as the panel built it, named for the history and the status line.
    Act { cmd: String, args: Value, label: String },
    /// Start typing into field `key` (`None`: stop), its text set to `text`.
    Edit(Option<(String, String)>),
    /// The typed text of field `key` was submitted.
    Submit(String),
    /// A choice chip: `slot` (tap point, solo mode chosen for a new sidechain, ...) set to `value`.
    Choose { slot: String, value: String },
    /// Show the Routing (`false`) or Devices (`true`) tab of the dock.
    Show(bool),
    /// Say why a button does nothing (a value at the edge of the engine's range).
    Say(String),
    /// W9: show the Devices panel on one of its views (`devices_w9::VIEWS`).
    View(&'static str),
    /// W17: show a track's window: a Pattern Editor track by its engine id, or the selected track (`None`).
    TrackWindow(Option<String>),
}

/// What the UI keeps for the desk panels: typing and choices only.
#[derive(Default)]
pub struct DeskUi {
    /// The field being typed into and its text.
    pub editing: Option<String>,
    pub edit: rune::TextEdit,
    /// Lit choice chips by slot.
    pub choices: Vec<(String, String)>,
    /// W8: the Devices panel's Instrument view (`instrument_ui.rs`).
    pub instr: crate::instrument_ui::InstrUi,
    /// W9: the Rack, Canvas, Drums, Synth and Clip FX views (`rack_ui.rs`).
    pub rack: crate::rack_ui::RackUi,
    /// W13: the Arrangement panel's views (`arr13.rs`).
    pub w13: crate::arr13::Ui,
    /// W17: a knob being turned (`knobs.rs`) and the track window (`track_window.rs`).
    pub knob: crate::knobs::KnobUi,
    pub win: crate::track_window::WinUi,
    /// W17: the open bus menu and where it is (`bus_menu.rs`).
    pub bus_menu: Option<(crate::model::TrackId, [f32; 2])>,
}

impl DeskUi {
    pub fn choice(&self, slot: &str) -> Option<&str> {
        self.choices.iter().find(|c| c.0 == slot).map(|c| c.1.as_str())
    }
    pub fn choose(&mut self, slot: &str, value: &str) {
        self.choices.retain(|c| c.0 != slot);
        self.choices.push((slot.to_string(), value.to_string()));
    }
}

/// The engine's answers the panels show.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct DeskView {
    /// The tracks last copied from an engine that has no clipboard (`project.copy_tracks`' payload): the paste gives them back.
    pub copied_tracks: Option<String>,
    /// Last answer per read key (`rkey`).
    pub reads: Vec<(String, Value)>,
    /// Why a read failed, in the engine's words.
    pub failed: Vec<(String, String)>,
    /// Enumerations from the schemas: (`cmd.arg`, values).
    pub enums: Vec<(String, Vec<String>)>,
    /// W17: the ids of the engine's commands (the catalogue), so a panel offers only what this engine has.
    pub commands: Vec<String>,
    /// W17: the reads whose answer is out of date and asked again (or about to be).
    pub rereading: Vec<String>,
    /// Acts in flight, by label.
    pub pending: Vec<String>,
    /// The newest act's outcome (label, refusal) for the panels' result line.
    pub last: Option<(String, Option<String>)>,
    pub version: u64,
}

impl DeskView {
    pub fn get(&self, cmd: &str, args: &Value) -> Option<&Value> {
        let k = rkey(cmd, args);
        self.reads.iter().find(|r| r.0 == k).map(|r| &r.1)
    }
    pub fn failure(&self, cmd: &str, args: &Value) -> Option<&str> {
        let k = rkey(cmd, args);
        self.failed.iter().find(|r| r.0 == k).map(|r| r.1.as_str())
    }
    /// The engine's enumeration for `cmd`'s argument `arg` (empty until the schemas are read).
    pub fn choices(&self, cmd: &str, arg: &str) -> Vec<String> {
        let k = format!("{cmd}.{arg}");
        self.enums.iter().find(|e| e.0 == k).map(|e| e.1.clone()).unwrap_or_default()
    }
    /// W17: whether what `get` answers for this read is the engine's state after every act sent.
    pub fn settled(&self, cmd: &str, args: &Value) -> bool {
        self.pending.is_empty() && !self.rereading.contains(&rkey(cmd, args))
    }
    pub fn busy(&self, label: &str) -> bool {
        self.pending.iter().any(|p| p == label)
    }
}

/// The key of a read: its command and arguments.
pub fn rkey(cmd: &str, args: &Value) -> String {
    format!("{cmd} {args}")
}

/// Why a command is not a desk act (`None`: it is).
pub fn refuse(cmd: &str) -> Option<String> {
    let group = cmd.split('.').next().unwrap_or("");
    (!GROUPS.contains(&group) && !crate::w10::ACTS.contains(&cmd)).then(|| format!("{cmd} is not a mixer or device command"))
}

/// A command as a step's name when the panel gave none: `mixer.send_to` is "Send To (mixer)".
pub fn title(cmd: &str) -> String {
    let (group, verb) = cmd.split_once('.').unwrap_or(("", cmd));
    let words: Vec<String> = verb.split('_').map(|w| {
        let mut c = w.chars();
        c.next().map(|f| f.to_uppercase().collect::<String>() + c.as_str()).unwrap_or_default()
    }).collect();
    format!("{} ({group})", words.join(" "))
}

/// A linear gain as decibels (`-inf` at 0).
pub fn db_text(gain: f64) -> String {
    if gain <= 0.000_001 { "-inf dB".into() } else { format!("{:.1} dB", 20.0 * gain.log10()) }
}

/// A gain moved by `db` decibels (from silence, the first step is -60 dB).
pub fn gain_step(gain: f64, db: f64) -> f64 {
    if gain <= 0.000_001 {
        return if db > 0.0 { 0.001 } else { 0.0 };
    }
    let v = gain * 10f64.powf(db / 20.0);
    if v < 0.001 { 0.0 } else { v }
}

/// A typed gain: decibels (`-6`, `-6 dB`, `-inf`) as linear gain, or why it is refused.
pub fn parse_db(text: &str) -> Result<f64, String> {
    let t = text.trim().trim_end_matches("dB").trim_end_matches("db").trim();
    if t.eq_ignore_ascii_case("-inf") || t.eq_ignore_ascii_case("off") {
        return Ok(0.0);
    }
    let v: f64 = t.parse().map_err(|_| format!("'{text}' is not a level in dB (for example -6, 0, -inf)"))?;
    if !v.is_finite() {
        return Err(format!("'{text}' is not a level in dB"));
    }
    Ok(10f64.powf(v / 20.0))
}

/// A typed number checked against an inclusive range the engine documents; refused, never clamped.
pub fn parse_in(text: &str, what: &str, lo: f64, hi: f64) -> Result<f64, String> {
    let v: f64 = text.trim().parse().map_err(|_| format!("'{text}' is not a number for {what}"))?;
    if !(lo..=hi).contains(&v) {
        return Err(format!("{what} {v} is outside {lo}..{hi}: not sent"));
    }
    Ok(v)
}

/// One line of a command script:
/// `desk.act CMD JSON-ARGS [LABEL]`, `desk.show routing|devices`, `desk.edit KEY [TEXT]`,
/// `desk.submit KEY`, `desk.choose SLOT VALUE`.
pub fn parse(id: &str, rest: &str) -> Result<DeskCmd, String> {
    let rest = rest.trim();
    let (first, tail) = rest.split_once(char::is_whitespace).unwrap_or((rest, ""));
    Ok(match id {
        "desk.act" => {
            if let Some(why) = refuse(first) {
                return Err(why);
            }
            let mut de = serde_json::Deserializer::from_str(tail.trim()).into_iter::<Value>();
            let args = match de.next() {
                Some(Ok(v)) => v,
                Some(Err(e)) => return Err(format!("desk.act {first}: {e}")),
                None => json!({}),
            };
            let label = tail.trim()[de.byte_offset()..].trim();
            DeskCmd::Act { cmd: first.to_string(), args, label: if label.is_empty() { title(first) } else { label.to_string() } }
        }
        "desk.show" => DeskCmd::Show(first == "devices"),
        "desk.view" => DeskCmd::View(crate::devices_w9::VIEWS.iter().find(|v| v.0 == first).map(|v| v.0).ok_or_else(|| format!("desk.view: no Devices view '{first}'"))?),
        "desk.edit" => DeskCmd::Edit(Some((first.to_string(), tail.trim().to_string()))),
        "desk.submit" => DeskCmd::Submit(first.to_string()),
        "desk.choose" => DeskCmd::Choose { slot: first.to_string(), value: tail.trim().to_string() },
        _ => return Err(format!("unknown command: {id}")),
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn levels_are_typed_in_db_and_ranges_refuse_rather_than_clamp() {
        assert!((parse_db("-6").unwrap() - 0.501).abs() < 0.001);
        assert_eq!(parse_db("-inf").unwrap(), 0.0);
        assert!(parse_db("loud").is_err());
        assert!(parse_in("19", "the low band", -18.0, 18.0).unwrap_err().contains("outside"));
        assert_eq!(db_text(1.0), "0.0 dB");
        assert!((gain_step(1.0, -6.0) - 0.501).abs() < 0.001);
        assert_eq!(gain_step(0.0, 1.0), 0.001);
        assert!(matches!(parse("desk.act", "mixer.send_to {\"channel\":\"ch-1\",\"to\":\"ch-2\"} Add Send").unwrap(), DeskCmd::Act { label, .. } if label == "Add Send"));
        assert!(parse("desk.act", "project.save {}").is_err(), "not a desk command");
    }
}
