//! Engine views and edits beyond the project store (wave 1, W4): the piano roll's note properties
//! and transforms, the step grid, harmony (scale context, chord track, grooves), tuning (the
//! session table, the tuner) and the clip launcher.
//!
//! The engine is the source of truth. The UI names what it shows (`ToolKey`s, once a frame through
//! `Engine::tool(ToolAsk::Want)`); the engine side reads each once, keeps the answer as the
//! engine's own JSON (`ToolsView`), and reads it again when an event, an undo or redo or one of
//! the UI's own edits says it changed. Edits are the engine's commands: a journalled one goes
//! through the store as `Change::Op` (one engine undo step, part of the UI step that sent it,
//! its clip's notes reread at the reply); a command the engine does not journal (a launch, the
//! tuner's source, a selection) is sent as it is and changes no history. Refusals come back with
//! the engine's reason, never a clamped value.

use std::collections::HashMap;

use serde_json::Value;

use crate::model::{ClipId, NoteId, TrackId};

/// Said when there is no engine behind the UI (the demo).
pub const NO_TOOLS: &str = "This needs the engine (start with --engine-bin): the demo has no engine to ask";

/// One engine view the UI can show. Ids are the UI's; the engine side maps them.
#[derive(Clone, Debug, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub enum ToolKey {
    /// `control.commands_list`, read once per connection: the argument schemas forms are built from.
    Schemas,
    /// `note.list`: every field of a clip's notes (pan, probability, mute, release velocity).
    NoteRows(ClipId),
    /// `scale.get_state {clip}`: the scale context and how many of the clip's notes are in it.
    Scale(Option<ClipId>),
    /// `scale.list`: the scales and keys the engine knows.
    ScaleList,
    /// W14: `scale.list {include_chords}`: the engine's chords too (the key markers' "mark chord").
    ChordShapes,
    /// `note.step_get_state {clip, step_ticks}` (engine ticks a step).
    Steps(ClipId, i64),
    KeyNames(TrackId),
    Controllers(ClipId),
    PitchCurve(ClipId, NoteId),
    Expression(ClipId, NoteId),
    /// W8: `note.expression_stream_get`: a note's time-varying MPE expression (drawn lanes).
    ExprStream(ClipId, NoteId),
    Chords,
    Progressions,
    Grooves,
    Session,
    Patterns,
    Follow,
    Setlist,
    Mts,
    Tuner,
    /// Recording, takes and audio editing (W7, `w7.rs`).
    W7(crate::w7::WKey),
}

impl ToolKey {
    /// Views that change without a project event (playback, the tuner) are read again this often
    /// while shown (milliseconds); 0 means only when something says they changed.
    pub fn poll_ms(&self) -> u64 {
        match self {
            ToolKey::Tuner => 100,
            ToolKey::Session | ToolKey::Follow => 250,
            ToolKey::W7(k) => k.poll_ms(),
            _ => 0,
        }
    }
    /// The engine groups whose events make this view stale.
    pub fn groups(&self) -> &'static [&'static str] {
        match self {
            ToolKey::Schemas | ToolKey::ScaleList | ToolKey::ChordShapes | ToolKey::Progressions | ToolKey::Tuner => &[],
            ToolKey::NoteRows(_) | ToolKey::Steps(..) | ToolKey::PitchCurve(..) | ToolKey::Expression(..) | ToolKey::ExprStream(..) => &["note", "groove", "scale", "chord", "clip"],
            ToolKey::Scale(_) => &["scale", "note", "groove", "chord"],
            ToolKey::KeyNames(_) => &["key_names"],
            ToolKey::Controllers(_) => &["clip"],
            ToolKey::Chords => &["chord"],
            ToolKey::Grooves => &["groove"],
            ToolKey::Session | ToolKey::Follow => &["session", "track"],
            ToolKey::Patterns => &["track", "session"],
            ToolKey::Setlist => &["session"],
            ToolKey::Mts => &["mts"],
            ToolKey::W7(k) => k.groups(),
        }
    }
}

/// What the UI asks the engine side for.
#[derive(Clone, Debug, PartialEq)]
pub enum ToolAsk {
    /// The views shown this frame: each is read if it is unknown or stale (or due, for a polled view).
    Want(Vec<ToolKey>),
    /// Read a view again now.
    Refresh(ToolKey),
    /// A journalled edit: `cmd` with `args`, where `clip`/`track` (UI ids) are added as the engine's
    /// ids; `select` first makes those notes the engine's selection (`note.select`, not journalled)
    /// for a `scope: selection` command; `notes_of` names the clip whose notes it rewrites (reread at
    /// the reply). The views in `refresh` are read again at the reply.
    Edit(ToolEdit),
    /// A command the engine does not journal (launch, stop, tuner source, follow arming): sent as it
    /// is, its answer kept as `last` and said; no history step.
    Do { cmd: &'static str, args: Value, refresh: Vec<ToolKey> },
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct ToolEdit {
    pub cmd: &'static str,
    pub args: Value,
    pub clip: Option<ClipId>,
    pub track: Option<TrackId>,
    /// Arguments that are note ids (`note`, or a list under `notes`): UI note ids, mapped.
    pub note: Option<NoteId>,
    pub notes: Option<Vec<NoteId>>,
    pub select: Option<Vec<NoteId>>,
    pub notes_of: Option<ClipId>,
    pub refresh: Vec<ToolKey>,
    /// Store scopes (engine ids) reread at the reply, beside the notes of `notes_of` (W7: clip and
    /// track edits outside the store's own commands).
    pub scopes: Vec<zene_link::store::Scope>,
}

impl ToolEdit {
    pub fn new(cmd: &'static str, args: Value) -> ToolEdit {
        ToolEdit { cmd, args, ..Default::default() }
    }
    /// On a clip: its id is added and its notes are reread at the reply.
    pub fn on_clip(mut self, clip: ClipId) -> ToolEdit {
        self.clip = Some(clip);
        self.notes_of = Some(clip);
        self
    }
    pub fn refreshing(mut self, keys: Vec<ToolKey>) -> ToolEdit {
        self.refresh.extend(keys);
        self
    }
}

/// One view as the engine last answered it.
#[derive(Clone, Debug, PartialEq)]
pub struct Got {
    pub value: Value,
    /// An event or edit said it changed; it is read again while it is wanted.
    pub stale: bool,
}

/// The engine's answers the UI draws from. `version` changes whenever any of it does.
#[derive(Clone, Debug, Default)]
pub struct ToolsView {
    pub got: HashMap<ToolKey, Got>,
    /// The engine's refusal of a read, by view.
    pub errors: HashMap<ToolKey, String>,
    /// The answer to the newest edit or command, by command (what it reported: counts, ids, ticks).
    pub last: HashMap<&'static str, Value>,
    pub version: u64,
    /// Reads or edits are in flight (the window keeps taking frames until they land).
    pub pending: bool,
    /// How many times the engine refused (or the link failed) each command sent as `ToolAsk::Do`.
    pub refusals: HashMap<&'static str, u64>,
}

impl ToolsView {
    pub fn get(&self, k: &ToolKey) -> Option<&Value> {
        self.got.get(k).map(|g| &g.value)
    }
    /// The argument schema of `cmd` from the live surface (`None` before it was read).
    pub fn schema(&self, cmd: &str) -> Option<&Value> {
        self.get(&ToolKey::Schemas)?["commands"].as_array()?.iter().find(|c| c["id"] == cmd).map(|c| &c["args_schema"])
    }
    /// One property of `cmd`'s argument schema.
    pub fn arg(&self, cmd: &str, name: &str) -> Option<&Value> {
        self.schema(cmd).map(|s| &s["properties"][name]).filter(|v| !v.is_null())
    }
    /// The enum the engine publishes for an argument (empty when it publishes none).
    pub fn choices(&self, cmd: &str, name: &str) -> Vec<String> {
        self.arg(cmd, name).and_then(|a| a["enum"].as_array()).map(|v| v.iter().filter_map(|x| x.as_str().map(String::from)).collect()).unwrap_or_default()
    }
    /// The range the engine publishes for a numeric argument.
    pub fn range(&self, cmd: &str, name: &str) -> (Option<f64>, Option<f64>) {
        self.arg(cmd, name).map_or((None, None), |a| (a["minimum"].as_f64(), a["maximum"].as_f64()))
    }
    /// The extra fields of one note (`note.list`'s row), by engine row.
    pub fn note_row(&self, clip: ClipId, note: NoteId) -> Option<&Value> {
        let want = format!("note-{note}");
        self.get(&ToolKey::NoteRows(clip))?["notes"].as_array()?.iter().find(|n| n["note"].as_str().or(n["id"].as_str()) == Some(want.as_str()))
    }
}
