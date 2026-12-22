//! W14: forms for the note, scale, tuning, automation and MIDI commands the Qt app has a UI around
//! and Rune only reached through the generic command form. They use W4's form machinery
//! (`tool_table.rs`, `tool_form.rs`: fields in the UI's units, ranges and choices from the live
//! schema, one engine command a run, a journalled one is one undo step) and are listed in the panels
//! their neighbours live in: the Note Tools tab (one note's values, the note clipboard, a live take,
//! the project's seed), the Harmony tab (scales of your own, the tuning table) and the Record panel
//! (a parameter's automation trim and record flag, the MIDI ports the engine sees).
//!
//! W18 added the forms that make clips, tracks and lanes (`note.move_to_track`, `note.split_by_pitch`,
//! `automation.add_trim`, `automation.write_to_end`; what they need beside their fields is in
//! `w18_tools.rs`). Left out on purpose (still deferred in the inventory): `midi.reconnect_set` (it
//! binds a live MIDI port of the machine), `record.arm_track`/`disarm_track` and the take journal.

use crate::tool_table::{Field, Kind, Src, Target, Tool};

const fn f(name: &'static str, label: &'static str, kind: Kind, default: &'static str) -> Field {
    Field { name, label, kind, default }
}
const fn t(cmd: &'static str, title: &'static str, group: &'static str, target: Target, fields: &'static [Field], help: &'static str) -> Tool {
    Tool { cmd, title, group, target, journal: true, fields, help }
}
const fn read(mut x: Tool) -> Tool {
    x.journal = false;
    x
}

use Kind::*;
use Target::*;

const PARAM: Field = f("parameter", "Parameter (plugin/index)", Text, "inst/0");

pub static W14_TOOLS: &[Tool] = &[
    // ---- the Note Tools tab ----
    t("note.velocity_set", "Set Velocity", "One note", Note, &[f("velocity", "Velocity 0..200", Int, "100")], "Set the selected note's velocity on the engine's 0..200 scale (100 is the default loudness)"),
    t("note.resize", "Set Length", "One note", Note, &[f("length", "Length", Ticks, "1/4")], "Set the selected note's length"),
    t("note.move", "Move To", "One note", Note, &[f("position", "To (song position)", ClipPos, "")], "Move the selected note to a position inside the clip (empty: the play head)"),
    t("note.probability_set", "Set Chance", "One note", Note, &[f("probability", "Chance 0..1", Num, "0.5")], "The chance the selected note plays in a take (1: always; rolled with the project's seed)"),
    t("note.slide_set", "Slide", "One note", Note, &[f("slide", "Slide", Bool, "true")], "Mark the selected note as a slide: its pitch glides from the note before it"),
    t("note.move_to_track", "Move Notes to Track", "Other tracks", Clip, &[f("track", "Track", Choice(Src::NoteTracks), "")], "Move the notes (the selection, else the clip's) out of this clip into a new clip on another instrument track, at the same place"),
    t("note.split_by_pitch", "Split Clip by Pitch", "Other tracks", Clip, &[], "Make one new track per key the clip holds, each a copy of its track whose clip keeps only that key: a drum loop into its drums. The clip itself is kept"),
    read(t("note.copy", "Copy Notes (engine clipboard)", "Clipboard", Clip, &[], "Copy the selection (else the clip's notes) to the engine's note clipboard; no undo step")),
    t("note.cut", "Cut Notes (engine clipboard)", "Clipboard", Clip, &[], "Copy the selection (else the clip's notes) to the engine's note clipboard and delete them"),
    t("note.paste", "Paste Notes (engine clipboard)", "Clipboard", Clip, &[f("position", "Earliest at (song position)", ClipPos, "")], "Add the engine clipboard's notes to the open clip, the earliest at a position (empty: the play head)"),
    t("note.record_on", "Take: Note On", "Live take", Clip, &[f("key", "Key", Key, "C4"), f("velocity", "Velocity 0..200", Int, "100"), f("step", "Snap to", Ticks, "1/16")], "Start a note at the play head as live recording does, held until its note-off. The first note of a take is the take's one undo step"),
    t("note.record_off", "Take: Note Off", "Live take", Clip, &[f("key", "Key", Key, "C4"), f("step", "Snap to", Ticks, "1/16")], "Close the note the key holds where the play head is (inside the take's undo step)"),
    read(t("note.record_end", "Take: End", "Live take", Clip, &[], "End the take: held notes are kept one step long and the take's undo step is closed")),
    read(t("note.random_seed_get", "Read the Project Seed", "Seed", Project, &[], "The number every seeded roll of this project draws from (read only)")),
    t("note.random_seed_set", "Set the Project Seed", "Seed", Project, &[f("seed", "Seed", Int, "42")], "Set the seed saved with the project: Randomise and note chances roll from it, so a take is reproducible"),
    // ---- the Harmony tab ----
    read(t("scale.custom", "List My Scales", "My scales", Project, &[], "The scales defined here, each with its degrees (read only)")),
    t("scale.define", "Define a Scale", "My scales", Project, &[f("name", "Name", Text, "My scale"), f("degrees", "Semitones from the root (empty removes)", Ints, "0, 3, 5, 7, 10")], "Define a scale of your own (kept in the settings): the Scale list, snap and transpose in key take it by name. No semitones removes it"),
    t("scale.from_detected_key", "Scale from the Detected Key", "My scales", Project, &[], "Set the scale context from the key detection stored in the project (Audio tab > Detect)"),
    t("mts.set_tuning", "Tune a Key (table)", "Tuning", Project, &[f("note", "Key", Key, "A4"), f("frequency", "Hz", Num, "432")], "Write one key of the session tuning table and activate it"),
    // ---- the Record panel ----
    read(t("automation.trim_get", "Read a Trim", "Automation trim", SelTrack, &[PARAM], "The offset added to a parameter's written automation as it plays (read only)")),
    t("automation.trim_set", "Set a Trim", "Automation trim", SelTrack, &[PARAM, f("offset", "Offset (the control's unit)", Num, "-10")], "Move a parameter's whole written automation up or down while it plays; the curve itself is not changed"),
    t("automation.add_trim", "Add a Trim Lane", "Automation trim", SelTrack, &[PARAM], "Add a lane under the track whose distance from the middle of the range is added to the parameter's own automation"),
    t("automation.write_to_end", "Write to End", "Automation trim", SelTrack, &[PARAM, f("ticks", "From (song position; empty: play head)", Pos, ""), f("value", "Value (empty: its value now)", Num, "")], "From a position to the song's end the parameter holds one value; every later point is removed"),
    t("automation.record_mode_set", "Automation Record Flag", "Automation trim", SelTrack, &[PARAM, f("mode", "Record", Choice(Src::Schema), "on")], "Write the control's manual value into its automation clip while the transport runs (on), or stop (off)"),
    read(t("automation.last_touched", "Last Touched Parameter", "Automation trim", Project, &[], "The parameter a person or a command changed last, ready for a lane (read only)")),
    read(t("midi.clients_list", "List MIDI Ports", "MIDI ports", Project, &[], "Every MIDI client and port the engine can see right now (read only)")),
];

/// Before a form's command is sent (10_000_000: ids below it are the engine's, as `engine_clip_id`). `note.copy` is a read (no undo step), and a read is sent as it
/// is: the engine's selection is made the roll's first, so `scope: selection` copies what is selected.
pub fn before(s: &mut crate::state::App, tl: &Tool) {
    if tl.cmd != "note.copy" || s.sel_notes.is_empty() {
        return;
    }
    let Some(clip) = s.pr_clip.and_then(|c| s.engine_clip_id(c)) else { return };
    let ids: Vec<String> = s.sel_notes.iter().filter(|n| **n < 10_000_000).map(|n| format!("note-{n}")).collect();
    let _ = s.engine.tool(crate::tools::ToolAsk::Do { cmd: "note.select", args: serde_json::json!({"clip": clip, "notes": ids}), refresh: vec![] });
}

/// What a W14 read's answer says, in words (the generic line only counts lists): the scales with
/// their degrees, the MIDI clients with every port, the seed, the trim.
pub fn answer(cmd: &str, v: &serde_json::Value) -> Option<String> {
    let nums = |x: &serde_json::Value| x.as_array().into_iter().flatten().map(|d| d.to_string()).collect::<Vec<_>>().join(" ");
    Some(match cmd {
        "scale.custom" | "scale.define" => {
            let all: Vec<String> = v["scales"].as_object().into_iter().flatten().map(|(n, d)| format!("{n} ({})", nums(d))).collect();
            if all.is_empty() { "no scales of your own".into() } else { all.join("; ") }
        }
        "midi.clients_list" => {
            let clients: Vec<String> = v["clients"].as_array().into_iter().flatten().map(|c| {
                let ports: Vec<String> = c["ports"].as_array().into_iter().flatten()
                    .map(|p| format!("{} {}{}", p["name"].as_str().unwrap_or("?"), p["direction"].as_str().unwrap_or(""), if p["bound"] == true { ", bound" } else { "" })).collect();
                format!("{}: {}", c["name"].as_str().unwrap_or("?"), if ports.is_empty() { "no ports".into() } else { ports.join(", ") })
            }).collect();
            format!("{}: {}", v["client"].as_str().unwrap_or("MIDI"), if clients.is_empty() { "no MIDI clients".into() } else { clients.join("; ") })
        }
        "note.random_seed_get" | "note.random_seed_set" => format!("seed {}{}", v["seed"], if v["seed"] == 0 { " (the default: nothing is saved for it)" } else { " (saved with the project)" }),
        "automation.trim_get" | "automation.trim_set" => format!("trim of {}: {}", v["parameter"].as_str().unwrap_or("?"), v["offset"]),
        _ => return None,
    })
}
