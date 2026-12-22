//! The engine commands the note tools, harmony and tuning panels offer (W4), as forms: each field
//! is typed or stepped in the UI's units and turned into the engine's argument on Run. Ranges and
//! choices come from the live `control.commands_list` schema when the engine publishes them (never
//! a copy here); the defaults are where a form starts. Every run is one engine command: a
//! journalled one is one engine undo step and one UI step named by its title.

/// Where a form's command acts.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Target {
    /// The open clip (its notes; `scope: selection` when notes are selected).
    Clip,
    /// The one selected note of the open clip.
    Note,
    /// The open clip's track.
    Track,
    /// The project (the scale context, the chord track, the tuning table, the tuner).
    Project,
    /// The launcher cell picked in the Launcher tab (`track` = its column, `scene` = its row).
    Cell,
    /// The picked cell's scene row only.
    Scene,
    /// W7: the selected track (`track`).
    SelTrack,
    /// W7: the selected track as `target` (`pdc.set_offset`).
    SelTarget,
    /// W7: the one selected audio clip (`clip`).
    AudioClip,
}

/// Where a choice field's values come from.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Src {
    /// The enum the engine publishes for this argument.
    Schema,
    /// `scale.list`'s scale names.
    Scales,
    /// `scale.list`'s twelve keys (sent as the key's index or name, as the argument takes).
    Roots,
    /// `chord.progression_list`'s chord names.
    Chords,
    /// The project's groove pool.
    Grooves,
    /// W7: the engine's mixer channels other than the master (engine ids).
    Buses,
    /// W7: every track and channel by engine id (a chain to print through).
    Targets,
    /// W18: the instrument tracks other than the open clip's, as `name (id)`.
    NoteTracks,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    Int,
    Num,
    Bool,
    Text,
    Choice(Src),
    /// A root as its index 0..11 (the argument is an integer).
    RootIndex,
    /// A length typed as 1/16, 0.5 beats or 2 bars, sent as engine ticks (48 a beat).
    Ticks,
    /// A signed length (`-1/16`).
    SignedTicks,
    /// A pitch typed as C4 or 60.
    Key,
    /// A song position (bar.beat.tick; empty: the play head), sent as engine ticks.
    Pos,
    /// A song position inside the open clip, sent as engine ticks from the clip's start.
    ClipPos,
    /// Points typed `tick:value, tick:value` (ticks in engine ticks), sent as `[{tick, <value>}]`.
    Points(&'static str),
    /// Paths separated by `;`, sent as a list.
    Paths,
    /// W14: whole numbers separated by `,` or spaces, sent as a list (empty: the argument is left out).
    Ints,
}

#[derive(Clone, Copy, Debug)]
pub struct Field {
    /// The argument name; `a.b` puts `b` inside the object `a`.
    pub name: &'static str,
    pub label: &'static str,
    pub kind: Kind,
    /// Where the form starts; empty means the argument is left out.
    pub default: &'static str,
}

#[derive(Clone, Copy, Debug)]
pub struct Tool {
    pub cmd: &'static str,
    pub title: &'static str,
    /// The panel section it is listed under.
    pub group: &'static str,
    pub target: Target,
    /// The engine journals it (one undo step); otherwise it is a read or view state.
    pub journal: bool,
    pub fields: &'static [Field],
    pub help: &'static str,
}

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

const TRANSFORM_WHERE: &[Field] = &[
    f("action", "Do", Choice(Src::Schema), "velocity_set"), f("amount", "Amount", Int, "100"),
    f("filter.key_min", "Lowest key", Key, ""), f("filter.key_max", "Highest key", Key, ""),
    f("filter.velocity_min", "Velocity from", Int, ""), f("filter.velocity_max", "Velocity to", Int, ""),
    f("filter.scale", "Scale", Choice(Src::Schema), ""), f("filter.invert", "Invert", Bool, ""),
];
const SELECT_WHERE: &[Field] = &[
    f("additive", "Add to selection", Bool, ""),
    f("filter.key_min", "Lowest key", Key, ""), f("filter.key_max", "Highest key", Key, ""),
    f("filter.velocity_min", "Velocity from", Int, ""), f("filter.velocity_max", "Velocity to", Int, ""),
    f("filter.scale", "Scale", Choice(Src::Schema), ""), f("filter.invert", "Invert", Bool, ""),
];

pub static TOOLS: &[Tool] = &[
    // ---- pitch ----
    t("note.transpose", "Transpose", "Pitch", Clip, &[f("semitones", "Semitones", Int, "12")], "Move the notes (the selection, else the clip) by semitones; a note stops at the lowest or highest key"),
    t("note.transpose_in_key", "Transpose in Key", "Pitch", Clip, &[f("steps", "Scale steps", Int, "1")], "Move the notes by scale degrees of the scale context (Harmony), so they stay in key"),
    t("note.invert", "Invert", "Pitch", Clip, &[f("pivot", "Around key", Key, "")], "Mirror the pitches around a key (empty: the middle of their range)"),
    t("scale.snap_notes", "Snap to Scale", "Pitch", Clip, &[], "Move every note outside the scale context to the nearest key in it"),
    t("note.follow_chords", "Follow Chord Track", "Pitch", Clip, &[f("mode", "To", Choice(Src::Schema), "chord")], "Move the notes to the nearest tone of the chord (or scale) the chord track plays where each sounds"),
    // ---- timing ----
    t("groove.quantize", "Quantise (strength, swing)", "Timing", Clip, &[f("grid", "Grid", Ticks, "1/16"), f("strength", "Strength 0..1", Num, "1"), f("swing", "Swing 0..1", Num, "0"), f("mode", "Mode", Choice(Src::Schema), "nearest"), f("humanise_ticks", "Humanise ticks", Int, "0"), f("humanise_velocity", "Humanise velocity", Int, "0")], "Quantise onto a grid with a strength, swing on odd steps and optional humanising (one undo step)"),
    t("note.restore_timing", "Restore Timing", "Timing", Clip, &[f("freeze", "Freeze as it is", Bool, "")], "Put back the timing the notes had before their first quantise"),
    t("groove.apply", "Groove Quantise", "Timing", Clip, &[f("name", "Groove", Choice(Src::Grooves), ""), f("strength", "Strength 0..1", Num, "1")], "Snap the notes to a groove of the project's pool (extract one first)"),
    t("groove.extract", "Extract Groove", "Timing", Clip, &[f("name", "Name", Text, "Groove 1"), f("grid", "Grid", Ticks, "1/16")], "Capture the clip's feel into a named groove of the project's pool"),
    t("note.rotate", "Rotate", "Timing", Clip, &[f("amount", "By", SignedTicks, "1/16")], "Move the notes later (negative: earlier), wrapping round inside the clip"),
    t("note.scale", "Stretch", "Timing", Clip, &[f("time_factor", "Time x", Num, "2"), f("length_factor", "Length x", Num, "")], "Scale positions about the first note, and lengths (x2 doubles, x0.5 halves)"),
    t("note.randomize", "Randomise", "Timing", Clip, &[f("velocity_jitter", "Velocity 0..1", Num, "0.2"), f("position_jitter", "Timing 0..1", Num, "0"), f("seed", "Seed", Int, "")], "Roll velocities and timing with the project's seeded randomisation"),
    // ---- velocity and properties ----
    t("note.velocity_scale", "Scale Velocity", "Velocity", Clip, &[f("factor", "Factor", Num, "1.2")], "Multiply velocities (engine 0..200 scale, clamped by the engine)"),
    t("note.velocity_offset", "Offset Velocity", "Velocity", Clip, &[f("delta", "By (0..200 scale)", Int, "10")], "Add to velocities (engine 0..200 scale)"),
    t("note.transform_where", "Find and Change", "Velocity", Clip, TRANSFORM_WHERE, "Change the notes inside the bounds: remove, transpose, set or offset velocity, mute or unmute"),
    read(t("note.select_where", "Select Where", "Velocity", Clip, SELECT_WHERE, "Select the notes inside the bounds (view state: no undo step)")),
    // ---- pattern ----
    t("note.duplicate", "Duplicate", "Pattern", Clip, &[f("grid", "Snap to", Ticks, "")], "Copy the notes to just after themselves"),
    t("note.repeat", "Repeat", "Pattern", Clip, &[f("count", "Times", Int, "2"), f("interval", "Every", Ticks, "1/8")], "Repeat each note a number of times at an interval"),
    t("note.ratchet", "Ratchet", "Pattern", Clip, &[f("count", "Hits", Int, "2")], "Split each note into equal repeats"),
    t("note.flam", "Flam", "Pattern", Clip, &[f("offset", "Ticks before", Int, "3"), f("velocity", "Velocity 0.05..1", Num, "0.5")], "Put a grace note just before each note"),
    t("note.arpeggiate", "Arpeggiate", "Pattern", Clip, &[f("rate", "Step", Ticks, "1/16"), f("pattern", "Pattern", Choice(Src::Schema), "up")], "Play each chord as a run"),
    t("note.slice", "Slice at", "Pattern", Clip, &[f("at", "At (song position)", ClipPos, "")], "Cut the notes in two at a position inside the clip (empty: the play head)"),
    t("note.generate", "Generate Rhythm", "Pattern", Clip, &[f("kind", "Kind", Choice(Src::Schema), "euclid"), f("pulses", "Pulses", Int, "5"), f("steps", "Steps", Int, "16"), f("step", "Step", Ticks, "1/16"), f("key", "Key", Key, "C3"), f("rotate", "Rotate", Int, "0")], "Write a euclidean or random rhythm from the clip's start"),
    t("note.generate_melody", "Generate Melody", "Pattern", Clip, &[f("contour", "Contour", Choice(Src::Schema), "walk"), f("count", "Notes", Int, "8"), f("low", "Lowest", Key, "C4"), f("high", "Highest", Key, "C5"), f("step", "Step", Ticks, "1/8"), f("length", "Length", Ticks, "1/8")], "Generate a line in the scale context"),
    t("note.group", "Group", "Pattern", Clip, &[], "Make the notes one group (selecting one selects all)"),
    t("note.ungroup", "Ungroup", "Pattern", Clip, &[], "Release the notes from their groups"),
    t("note.slide_clear", "Clear Slides", "Pattern", Clip, &[], "Clear the slide flag of the notes"),
    // ---- expression and lanes ----
    t("note.lyrics", "Lyrics", "Expression", Clip, &[f("text", "Syllables", Text, "la la la")], "Lay syllables (split at spaces and hyphens) on the notes in time order"),
    t("note.pitch_curve_set", "Pitch Curve", "Expression", Note, &[f("points", "tick:semitones", Points("semitones"), "0:0, 24:2")], "Replace the selected note's pitch curve (ticks from its start, 48 a beat)"),
    t("note.expression_set", "MPE Expression", "Expression", Note, &[f("pitch", "Pitch cents", Int, "0"), f("pressure", "Pressure", Int, "64"), f("timbre", "Timbre", Int, "64")], "Set the selected note's per-note expression"),
    t("note.expression_clear", "Clear Expression", "Expression", Note, &[], "Drop the selected note's per-note expression"),
    t("clip.controllers_set", "Controller Lane", "Expression", Clip, &[f("lane", "Lane", Text, "cc:1"), f("points", "tick:value", Points("value"), "0:0, 96:127")], "Replace a controller lane (cc:<n>, pitchbend, aftertouch, program); no points removes it"),
    t("note.step_input", "Step Input", "Expression", Clip, &[f("key", "Key", Key, "C4"), f("step", "Advance", Ticks, "1/16"), f("length", "Length", Ticks, ""), f("velocity", "Velocity 0..200", Int, "100"), f("position", "From", ClipPos, "")], "Put a note at the step cursor and move the cursor on"),
    t("key_names.set", "Name a Key", "Expression", Track, &[f("key", "Key", Key, "C3"), f("name", "Name (empty removes)", Text, "Kick")], "Name a key of the track: the keyboard shows it"),
    t("key_names.preset", "Key Names Preset", "Expression", Track, &[f("preset", "Preset", Choice(Src::Schema), "gm_drums")], "General MIDI drum names, or none"),
    // ---- harmony (the Harmony tab) ----
    t("scale.set", "Scale", "Scale", Project, &[f("scale", "Scale", Choice(Src::Scales), "Major")], "The scale context: highlighted in the piano roll, used by snap, transpose in key and the step grid"),
    t("scale.root_set", "Root", "Scale", Project, &[f("root", "Key", Choice(Src::Roots), "C")], "The scale context's root"),
    read(t("scale.detect", "Detect Key", "Scale", Clip, &[], "The key and scale the open clip fits best (read only)")),
    t("chord.set", "Add Chord", "Chord track", Project, &[f("chord", "Chord", Choice(Src::Chords), "Major"), f("root", "Root", RootIndex, "0"), f("octave", "Octave", Int, "4"), f("pos", "At", Pos, ""), f("length", "Length (empty holds)", Ticks, "")], "Write a chord into the chord track at a position (the play head when empty)"),
    t("chord.remove", "Remove Chord", "Chord track", Project, &[f("pos", "At", Pos, "")], "Remove the chord at a position"),
    t("chord.clear", "Clear Chord Track", "Chord track", Project, &[], "Empty the chord track"),
    read(t("chord.detect", "Detect Chords", "Chord track", Clip, &[f("window_ticks", "Window ticks", Int, "")], "What chords the open clip spells (read only)")),
    t("chord.detect_to_track", "Chords to Track", "Chord track", Clip, &[f("append", "Append", Bool, "")], "Detect the open clip's chords and write them into the chord track"),
    t("chord.progression_generate", "Generate Progression", "Chord track", Clip, &[f("progression", "Progression", Choice(Src::Schema), "I-V-vi-IV"), f("root", "Root", RootIndex, "0"), f("scale", "Scale", Choice(Src::Schema), "Major"), f("pattern", "Pattern", Choice(Src::Schema), "block"), f("octave", "Octave", Int, "4"), f("step_ticks", "Each chord", Ticks, "1 bar"), f("replace", "Replace notes", Bool, "true")], "Write a named progression into the open clip as notes"),
    t("chord.track_write", "Write Chord Track", "Chord track", Clip, &[f("pattern", "Pattern", Choice(Src::Schema), "block"), f("replace", "Replace notes", Bool, "true")], "Write the chord track's chords into the open clip as notes"),
    t("chord.follow_set", "Follow Chords", "Chord track", Track, &[f("mode", "Mode", Choice(Src::Schema), "chord")], "Make the open clip's track follow the chord track while it plays"),
    // ---- tuning (the Harmony tab) ----
    t("mts.load_scale", "Load Scala Scale", "Tuning", Project, &[f("path", "File (.scl)", Text, "")], "Parse a Scala .scl file and activate the session tuning table"),
    t("mts.load_keymap", "Load Keymap", "Tuning", Project, &[f("path", "File (.kbm)", Text, "")], "Parse a Scala .kbm keymap into the session table"),
    t("mts.set_note", "Tune a Key", "Tuning", Project, &[f("note", "Key", Key, "A4"), f("frequency", "Hz", Num, "440")], "Set one key's frequency and activate the table"),
    t("mts.reset", "Reset Tuning", "Tuning", Project, &[], "Back to 12-TET, inactive"),
    t("mts.master_set", "MTS-ESP Master", "Tuning", Project, &[f("enabled", "Publish", Bool, "true")], "Publish the table through MTS-ESP (needs the MTS-ESP library)"),
    read(t("tuner.set", "Tuner Source", "Tuning", Project, &[f("source", "Listen to", Choice(Src::Schema), "master"), f("reference_hz", "A4 Hz", Num, "440")], "What the tuner listens to (session state: not saved)")),
    // ---- the clip launcher (the Launcher tab) ----
    t("session.set_slot", "Set Cell", "Cell", Cell, &[f("type", "Content", Choice(Src::Schema), "midi"), f("pattern", "Pattern number", Int, "0"), f("source", "Audio file", Text, ""), f("name", "Name", Text, ""), f("mode", "Launch mode", Choice(Src::Schema), "trigger"), f("quantisation", "Launch on", Choice(Src::Schema), "global"), f("legato", "Legato", Bool, ""), f("follow.type", "Follow action", Choice(Src::Schema), ""), f("follow.time_bars", "After bars", Num, "1"), f("follow.chance", "Chance 0..1", Num, "1")], "Define the picked cell: a pattern (MIDI) or an audio file, how it launches, and its follow action"),
    t("session.clear_slot", "Empty Cell", "Cell", Cell, &[], "Empty the picked cell (it stops if it plays)"),
    read(t("session.record_slot", "Record into Cell", "Cell", Cell, &[f("bars", "Bars", Int, "1")], "Record audio into the picked empty cell of an audio track's column (needs an input device)")),
    t("session.capture_to_slot", "Capture into Cell", "Cell", Cell, &[f("bars", "Bars", Int, "")], "Make what was just played (retrospective MIDI capture) the picked cell's pattern"),
    t("session.set_scene", "Scene Name", "Scene", Scene, &[f("name", "Name", Text, "Scene"), f("tempo", "Tempo override", Num, ""), f("tempo_override", "Use tempo", Bool, "")], "Name the picked cell's scene; optionally give it a tempo"),
    t("session.set_grid", "Grid Size", "Launcher", Project, &[f("scenes", "Scenes", Int, "4"), f("tracks", "Columns", Int, "4")], "Resize the grid (columns are song tracks, rows are scenes)"),
    t("session.set_quantisation", "Launch Quantisation", "Launcher", Project, &[f("quantisation", "Launch on", Choice(Src::Schema), "bar")], "The grid line cells set to 'global' wait for"),
    t("session.capture_scene", "Capture Scene", "Launcher", Project, &[f("name", "Name", Text, "Captured")], "A new scene from the cells playing now"),
    read(t("session.arrangement_record_arm", "Arrangement Record", "Launcher", Project, &[f("armed", "Armed", Bool, "true")], "Record the launches into the arrangement (land them afterwards)")),
    t("session.arrangement_record_land", "Land Recorded Launches", "Launcher", Project, &[], "Turn the recorded launches into arrangement clips (one undo step)"),
    t("session.setlist", "Setlist", "Setlist", Project, &[f("items", "Project files (; between)", Paths, "")], "The ordered project files to play through (a preference, not in the project)"),
    read(t("session.setlist_go", "Open Setlist Entry", "Setlist", Project, &[f("to", "Which (next, previous, index)", Text, "next")], "Open the next, previous or a numbered setlist entry (as Open does)")),
];

pub fn tool(cmd: &str) -> Option<&'static Tool> {
    all().find(|t| t.cmd == cmd)
}

/// Every form: W4's and W7's (`w7.rs`).
pub fn all() -> impl Iterator<Item = &'static Tool> {
    TOOLS.iter().chain(crate::w7::W7_TOOLS.iter()).chain(crate::w14_tools::W14_TOOLS.iter())
}

/// The sections of the note tools list, in order.
pub const NOTE_GROUPS: &[&str] = &["Pitch", "Timing", "Velocity", "Pattern", "Expression", "One note", "Other tracks", "Clipboard", "Live take", "Seed"];
pub const HARMONY_GROUPS: &[&str] = &["Scale", "My scales", "Chord track", "Tuning"];
pub const LAUNCHER_GROUPS: &[&str] = &["Launcher", "Setlist"];
pub const CELL_GROUPS: &[&str] = &["Cell", "Scene"];
