//! The one command layer. A toolbar button, a menu item, a shortcut, the command palette and a
//! command script all build a `Command` and hand it to `App::run`; nothing else edits the project
//! (pointer gestures use the methods in `state.rs`, which record the same undo steps).
//!
//! Ids follow Zene's control surface where an equivalent exists (`transport.play`, `clip.move`,
//! `note.add`, `mixer.set_volume`, `track.set_mute`, `control.undo`), so a later engine bridge can
//! forward them unchanged. Ids with no counterpart there are view-only (`view.*`, `select.*`).

use rune::{Key, KeyEvent};

use crate::demo::{self, ItemKind};
use crate::engine::EngineCommand;
use crate::model::*;
use crate::state::*;
use crate::arrange_cmd::{ArrCmd as AC, Tool};
use crate::prefs::Page;
use crate::prefs_cmd::PrefsCmd;

#[derive(Clone, Debug, PartialEq)]
pub enum Command {
    // transport
    TogglePlay,
    Play,
    Stop,
    Rewind,
    Seek(i64),
    /// Move the play head by this many bars (from where it is, snapped to the bar).
    SeekBars(i64),
    SetTempo(f32),
    NudgeTempo(f32),
    ToggleLoop,
    /// The loop region `[start, end)` in ticks; keeps whether it is on.
    SetLoop { start: i64, end: i64 },
    ToggleMetronome,
    // history
    Undo,
    Redo,
    // selection
    SelectClip(ClipId, bool),
    SelectTrack(TrackId),
    SelectAll,
    Deselect,
    // clips
    MoveClip { id: ClipId, start: i64, track: TrackId },
    ResizeClip { id: ClipId, len: i64 },
    /// Move the selected clip to the nearest track of its type above (-1) or below (1).
    MoveClipLane(i32),
    NudgeSelection(i64),
    DuplicateSelection,
    DeleteSelection,
    SplitAtPlayhead,
    ToggleClipMute,
    SetClipGain(ClipId, f32),
    Rename(String),
    AddItem { item: usize, track: Option<TrackId>, tick: i64 },
    AddSelectedItem,
    // the engine's library (Q050-509)
    /// Search again with the current text and filters.
    LibQuery,
    /// Type this into the search field and search (scripts).
    LibSearch(String),
    LibKind(Option<crate::library::LibKind>),
    LibTag(Option<String>),
    LibRoot(Option<String>),
    /// Clear the search and every filter.
    LibReset,
    LibMore,
    /// Add the item with this key to a track (`None`: a new one) at a tick.
    LibAdd { key: String, track: Option<TrackId>, tick: i64 },
    /// Add the highlighted item: to the selected track when it takes it, else a new track; at the playhead.
    LibAddSelected,
    /// Audition the highlighted item through the engine, or stop.
    LibPreview,
    LibStopPreview,
    NewMidiClip { track: TrackId, tick: i64 },
    // tracks and mixer
    SetVolume(TrackId, f32),
    SetPan(TrackId, f32),
    SetMute(TrackId, bool),
    SetSolo(TrackId, bool),
    ToggleMute,
    ToggleSolo,
    SetTrackColor(TrackId, usize),
    // the engine's mixer and devices (Q050-511); targets and devices are engine ids from the
    // engine's mixer facts (`Engine::mixer_view`), never built by the UI
    /// Give a track on the master (or a shared channel) a mixer channel of its own.
    OwnChannel(TrackId),
    AddChannel,
    /// Remove the channel a bus strip controls (its tracks go to the master).
    RemoveChannel(TrackId),
    /// The track feeds this channel (an engine id; the master included).
    RouteTrack { track: TrackId, channel: String },
    /// The previous (-1) or next (1) channel in the mixer's list.
    RouteTrackStep(TrackId, i32),
    /// Clear every channel's clip light and held peak (meter state: no undo step).
    ClearClips,
    InsertEffect { target: String, device: String },
    RemoveEffect { target: String, plugin: String },
    BypassEffect { target: String, plugin: String, bypass: bool },
    MoveEffect { target: String, plugin: String, position: usize },
    SetParam { target: String, plugin: String, index: i64, value: f64 },
    /// Open the effect picker for a chain (`None` closes it).
    EffectPicker(Option<String>),
    /// Show (or hide, `None`) one device's parameters: (target, device).
    ShowDevice(Option<(String, String)>),
    // notes
    OpenPianoRoll(ClipId),
    AddNote { clip: ClipId, start: i64, len: i64, pitch: u8, vel: u8 },
    RemoveNote { clip: ClipId, note: NoteId },
    SetVelocity { clip: ClipId, note: NoteId, vel: u8 },
    // piano roll keyboard and fields (Q050-510)
    /// Select one note of the open clip (`true`: add or remove it).
    SelectNote(NoteId, bool),
    /// Up/Down: the selected notes a semitone (Shift: an octave, through `MoveClipLane`).
    Transpose(i32),
    /// Shift+Left/Right: the selection by the finest step (one engine tick: 1/48 beat).
    NudgeFine(i64),
    /// `[` / `]`: the selection's ends to the previous or next grid line.
    ResizeSelection(i64),
    /// The selected notes' velocity by this much (1..127).
    NudgeVelocity(i32),
    /// One note's song start, length, pitch and velocity, each as given (`None` keeps it).
    EditNote { note: NoteId, start: Option<i64>, len: Option<i64>, pitch: Option<u8>, vel: Option<u8> },
    Quantize,
    CopyNotes,
    CutNotes,
    PasteNotes,
    InsertNote,
    /// Play the open clip's track alone from the selected note (the engine's audition), or stop.
    AuditionNote,
    // grid
    ToggleSnap,
    SetSnap(Snap),
    // view
    ToggleBrowser,
    ToggleInspector,
    ToggleDock,
    ShowMixer,
    ShowPianoRoll,
    /// The dock's Record panel (Q050-514).
    ShowRecord,
    ZoomIn,
    ZoomOut,
    ZoomFit,
    SetDensity(Density),
    CycleTheme,
    OpenPalette,
    OpenMenu(MenuId),
    CloseOverlays,
    ResetDemo,
    /// Recording (Q050-514): arm, monitor, record/stop, the device and input pair, interrupted takes.
    Record(crate::record_model::RecordOp),
    // engine and window lifetime (Q050-506)
    /// Close the window: asks first when an engine this window started has unsaved changes.
    Quit,
    ExitSave,
    /// Save to this path, then quit (headless and scripts; the dialog has no file picker yet).
    ExitSaveAs(String),
    ExitDiscard,
    ExitCancel,
    EngineReconnect,
    EngineRestart,
    // project files (Q050-512): all on the engine, none waited for (`project_file.rs`)
    NewProject,
    /// Ask for a project to open (a path field with the recent list beside it).
    OpenProject,
    OpenPath(String),
    /// The engine's recent project at this index.
    OpenRecent(usize),
    SaveProject,
    /// Ask where to save.
    SaveAs,
    SaveAsPath(String),
    RevertToSaved,
    OpenRecovery,
    DiscardRecovery,
    /// The open question's default answer (Open, Save, Replace, Revert...).
    DialogOk,
    /// "Don't Save" in the unsaved-changes question.
    DialogDiscard,
    DialogCancel,
    /// Render and export (Q050-513, `export.rs`).
    Export(crate::export::ExportCmd),
    /// Plug-in editors and parameters (Q050-515).
    Plugin(crate::plugins::PluginCmd),
    /// The generic command surface and the shell panels (W1, `surface_ui.rs`, `shell_ui.rs`).
    Surface(crate::surface_ui::SurfaceCmd),
    /// The desk panels: sends, routing, groups, device tools (W3, `desk.rs`).
    Desk(crate::desk::DeskCmd),
    /// W2: clip, track, navigation, range, tempo-map and automation commands (`arrange_cmd.rs`).
    Arr(crate::arrange_cmd::ArrCmd),
    /// Note tools, step grid, harmony, tuning and the clip launcher (W4, `tools_ui.rs`).
    Tools(crate::tools_ui::TCmd),
    /// Files and projects beyond New/Open/Save (wave 2, W5, `proj.rs`): the Project panel.
    Proj(crate::proj::ProjCmd),
    /// Save As the opt-in v2 container (W5).
    SaveAsV2,
    /// The Preferences window: engine settings, devices, keys, appearance, layouts, help (W6, `prefs_cmd.rs`).
    Prefs(crate::prefs_cmd::PrefsCmd),
    /// W20: guided tours and the phase scope.
    Preview(crate::previews::PvCmd),
    /// Recording, takes, the sample editor and audio tools (W7, `w7_ui.rs`).
    W7(crate::w7_ui::WCmd),
    /// Project tools, mastering, metering, hardware I/O and surround (W11, `ptools.rs`).
    Pt(crate::ptools::PtCmd),
    /// W12: live code, collaboration, sync, controllers and OSC, ramps, the accessibility check (`studio.rs`).
    Studio(crate::studio::StudioCmd),
    /// The shell (wave 3, W10, `w10.rs`): manual and context help, views, floating panels, clock, track manager.
    W10(crate::w10::W10Cmd),
    /// The shell, wave 4 (W16, `w16.rs`): the item lists.
    W16(crate::w16::W16Cmd),
    /// W14: the piano roll's tools, single-note audition and key markers (`roll_tools.rs`).
    Roll(crate::roll_tools::RollCmd),
}

/// How menus, the palette and assistive technology write the primary modifier on this platform.
pub const PRIMARY: &str = if cfg!(target_os = "macos") { "Cmd+" } else { "Ctrl+" };

/// A key a command is bound to. `primary` is Ctrl (Cmd on macOS).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Chord {
    pub primary: bool,
    pub shift: bool,
    pub key: ChordKey,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ChordKey {
    Char(char),
    Space,
    Delete,
    Home,
    Left,
    Right,
    Escape,
    Enter,
    Up,
    Down,
    /// A function key (F1 and F6 are the window's own: help, and moving between regions).
    F(u8),
}

const fn key(c: char) -> Option<Chord> {
    Some(Chord { primary: false, shift: false, key: ChordKey::Char(c) })
}
const fn ctrl(c: char) -> Option<Chord> {
    Some(Chord { primary: true, shift: false, key: ChordKey::Char(c) })
}
const fn ctrl_shift(c: char) -> Option<Chord> {
    Some(Chord { primary: true, shift: true, key: ChordKey::Char(c) })
}
const fn named(k: ChordKey) -> Option<Chord> {
    Some(Chord { primary: false, shift: false, key: k })
}
const fn shift_named(k: ChordKey) -> Option<Chord> {
    Some(Chord { primary: false, shift: true, key: k })
}

impl Chord {
    pub fn label(&self) -> String {
        let k = match self.key {
            ChordKey::Char('=') => "+".to_string(),
            ChordKey::Char(c) => c.to_uppercase().to_string(),
            ChordKey::Space => "Space".into(),
            ChordKey::Delete => "Del".into(),
            ChordKey::Home => "Home".into(),
            ChordKey::Left => "Left".into(),
            ChordKey::Right => "Right".into(),
            ChordKey::Escape => "Esc".into(),
            ChordKey::Enter => "Enter".into(),
            ChordKey::Up => "Up".into(),
            ChordKey::Down => "Down".into(),
            ChordKey::F(n) => format!("F{n}"),
        };
        format!("{}{}{k}", if self.primary { PRIMARY } else { "" }, if self.shift { "Shift+" } else { "" })
    }
    pub fn matches(&self, ev: &KeyEvent) -> bool {
        let m = ev.mods;
        match (&ev.key, self.key) {
            (Key::Command(c), ChordKey::Char(k)) => self.primary && c.eq_ignore_ascii_case(&k) && m.shift == self.shift && !m.alt,
            (Key::Text(t), ChordKey::Char(k)) => {
                !self.primary && !m.cmd && !m.alt && t.chars().count() == 1 && t.chars().next().is_some_and(|c| c.eq_ignore_ascii_case(&k)) && (m.shift == self.shift || !k.is_alphabetic())
            }
            (Key::Text(t), ChordKey::Space) => t == " " && !m.cmd && !self.primary,
            (Key::Delete | Key::Backspace, ChordKey::Delete) => !m.cmd,
            (Key::Home, ChordKey::Home) => !m.cmd && !m.shift,
            (Key::Left, ChordKey::Left) | (Key::Right, ChordKey::Right) => !m.cmd && m.shift == self.shift,
            (Key::Escape, ChordKey::Escape) | (Key::Enter, ChordKey::Enter) => true,
            (Key::Up, ChordKey::Up) | (Key::Down, ChordKey::Down) => !m.cmd && m.shift == self.shift,
            (Key::Function(n), ChordKey::F(k)) => *n == k && m.cmd == self.primary && m.shift == self.shift && !m.alt,
            _ => false,
        }
    }
}

/// A command a person can find: it has a name, a menu it lives in and, usually, a key.
pub struct Action {
    pub id: &'static str,
    pub title: &'static str,
    pub menu: MenuId,
    pub chord: Option<Chord>,
    pub help: &'static str,
    pub command: Command,
    /// Start a new group in the menu above this item.
    pub divider: bool,
}

const fn act(id: &'static str, title: &'static str, menu: MenuId, chord: Option<Chord>, help: &'static str, command: Command) -> Action {
    Action { id, title, menu, chord, help, command, divider: false }
}
const fn div(mut a: Action) -> Action {
    a.divider = true;
    a
}

use Command as C;
use MenuId as M;

pub static ACTIONS: &[Action] = &[
    act("file.new", "New Project", M::File, ctrl('n'), "Start a new project in the engine (its default template). Asks first when the project has unsaved changes", C::NewProject),
    act("file.open", "Open Project...", M::File, ctrl('o'), "Open a project file in the engine: type its path or pick a recent one. Asks first when the project has unsaved changes", C::OpenProject),
    act("file.save", "Save", M::File, ctrl('s'), "Save the project to its file (Save As when it has none). The window title says when it is saved", C::SaveProject),
    act("file.save_as", "Save As...", M::File, ctrl_shift('s'), "Save the project to a new file, which becomes its file. Replacing another file asks first", C::SaveAs),
    act("file.revert", "Revert to Saved", M::File, None, "Reopen the project's file, dropping the unsaved changes (asks first)", C::RevertToSaved),
    // W5: files and projects, complete.
    act("file.start_hub", "Start Hub...", M::File, ctrl_shift('n'), "Start a new project (empty, a document type or a template), reopen a recent one, or find any action", C::Proj(crate::proj::ProjCmd::Menu("menu.start"))),
    act("file.new_from_template", "New from Template...", M::File, None, "Start a new project from a template file (.mpt): the system file dialog, or the templates in your template folder", C::Proj(crate::proj::ProjCmd::Menu("menu.template"))),
    act("file.save_version", "Save as New Version", M::File, None, "Save as the next version of the file (name-01, -02, ...), which becomes the project's file; the previous version stays as it was", C::Proj(crate::proj::ProjCmd::Menu("menu.save_version"))),
    act("file.dialog_browse", "Browse in the File Question", M::File, None, "In the Open or Save As question: choose the file with the system file dialog (the typed path works too)", C::Proj(crate::proj::ProjCmd::Menu("menu.dialog_browse"))),
    act("file.version_up", "Save As: Version Up", M::File, None, "In the Save As question: count the file name's version number up (name-01, -02, ...)", C::Proj(crate::proj::ProjCmd::Version(true))),
    act("file.version_down", "Save As: Version Down", M::File, None, "In the Save As question: count the file name's version number down", C::Proj(crate::proj::ProjCmd::Version(false))),
    act("file.save_v2", "Save as v2 Container...", M::File, None, "Save the project as the opt-in v2 container (a .mmpz the engine writes in its newer format)", C::SaveAsV2),
    act("file.save_template", "Save as Default Template...", M::File, None, "Make this project the default template every new project starts from (asks first; Undo puts the old one back)", C::Proj(crate::proj::ProjCmd::Menu("menu.default_template"))),
    div(act("file.import", "Import...", M::File, None, "Import a MIDI or Hydrogen file's tracks into the session (asks first: the engine cannot undo an import)", C::Proj(crate::proj::ProjCmd::Menu("menu.import")))),
    act("file.interchange", "Import / Export Formats...", M::File, None, "Tracks from another project, DAWproject, AAF, MusicXML and tempo maps", C::Proj(crate::proj::ProjCmd::Menu("menu.exchange"))),
    act("file.export_midi", "Export MIDI...", M::File, ctrl('m'), "Write the session's notes as a Standard MIDI File", C::Proj(crate::proj::ProjCmd::Menu("menu.export_midi"))),
    act("file.export_stems", "Export Tracks (Stems)...", M::File, ctrl_shift('e'), "Render every unmuted track to its own file in a folder", C::Proj(crate::proj::ProjCmd::Menu("menu.stems"))),
    act("file.render_options", "Render Presets and Options...", M::File, None, "Named render presets, dither, resampling, the loudness report, sections, the render queue and range bounce", C::Proj(crate::proj::ProjCmd::Menu("menu.render"))),
    act("file.run_script", "Run Script...", M::File, None, "Run a Lua script in the engine, and set the script memory budget", C::Proj(crate::proj::ProjCmd::Menu("menu.script"))),
    act("file.settings", "Project Settings...", M::File, None, "Tempo, time signature, master volume and pitch, pan law, document type and the project's metadata", C::Proj(crate::proj::ProjCmd::Menu("menu.settings"))),
    div(act("file.render", "Render / Export...", M::File, ctrl_shift('r'), "Render the project to an audio file through the engine (WAV, FLAC, Ogg, MP3): choose the range, the engine's render preset and the file. It runs in the background and can be cancelled", C::Export(crate::export::ExportCmd::Open))),
    act("file.render_status", "Render Status", M::File, None, "Show the running render, or how the last one ended", C::Export(crate::export::ExportCmd::ShowCard)),
    div(act("file.reset_demo", "Reset Demo Project", M::File, None, "Throw away every edit and reload the demo project", C::ResetDemo)),
    div(act("file.quit", "Quit", M::File, ctrl('q'), "Close Zene. If this window started the engine and the project has unsaved changes, you choose to save, discard or cancel first", C::Quit)),
    act("engine.reconnect", "Reconnect", M::Engine, None, "Connect to the engine again after the connection was lost", C::EngineReconnect),
    act("engine.restart", "Restart Engine", M::Engine, None, "Start the engine again after it stopped; it reopens the project's last saved file", C::EngineRestart),
    act("control.undo", "Undo", M::Edit, ctrl('z'), "Undo the last edit", C::Undo),
    act("control.redo", "Redo", M::Edit, ctrl_shift('z'), "Redo the edit you just undid", C::Redo),
    div(act("clip.duplicate", "Duplicate", M::Edit, ctrl('d'), "Copy the selected clips or notes directly after themselves", C::DuplicateSelection)),
    act("clip.delete", "Delete", M::Edit, named(ChordKey::Delete), "Delete the selected clips or notes", C::DeleteSelection),
    act("clip.split", "Split at Playhead", M::Edit, ctrl('e'), "Cut the selected clips where the playhead is", C::SplitAtPlayhead),
    act("clip.toggle_mute", "Mute Clip", M::Edit, key('0'), "Silence the selected clips without removing them", C::ToggleClipMute),
    act("clip.nudge_left", "Nudge Left", M::Edit, named(ChordKey::Left), "Move the selection one grid step earlier", C::NudgeSelection(-1)),
    act("clip.nudge_right", "Nudge Right", M::Edit, named(ChordKey::Right), "Move the selection one grid step later", C::NudgeSelection(1)),
    act("clip.nudge_fine_left", "Nudge Left (Fine)", M::Edit, shift_named(ChordKey::Left), "Move the selected clips or notes 1/48 beat earlier (the engine's resolution), whatever the grid", C::NudgeFine(-1)),
    act("clip.nudge_fine_right", "Nudge Right (Fine)", M::Edit, shift_named(ChordKey::Right), "Move the selected clips or notes 1/48 beat later", C::NudgeFine(1)),
    act("clip.move_up", "Move Up (Track Above, or Notes an Octave)", M::Edit, shift_named(ChordKey::Up), "Move the selected clip to the nearest track of its type above (the engine keeps the clip's id and state); in the piano roll, the selected notes an octave up", C::MoveClipLane(-1)),
    act("clip.move_down", "Move Down (Track Below, or Notes an Octave)", M::Edit, shift_named(ChordKey::Down), "Move the selected clip to the nearest track of its type below; in the piano roll, the selected notes an octave down", C::MoveClipLane(1)),
    act("edit.shorten", "Shorten", M::Edit, key('['), "Move the end of the selected clips or notes to the previous grid line", C::ResizeSelection(-1)),
    act("edit.lengthen", "Lengthen", M::Edit, key(']'), "Move the end of the selected clips or notes to the next grid line", C::ResizeSelection(1)),
    div(act("note.transpose_up", "Transpose Up", M::Notes, named(ChordKey::Up), "Move the selected notes a semitone up (Shift+Up: an octave)", C::Transpose(1))),
    act("note.transpose_down", "Transpose Down", M::Notes, named(ChordKey::Down), "Move the selected notes a semitone down (Shift+Down: an octave)", C::Transpose(-1)),
    act("note.insert", "Add Note", M::Notes, key('n'), "Add a note at the playhead (inside the open clip), at the selected note's pitch and the last length used", C::InsertNote),
    act("note.quantize", "Quantise", M::Notes, key('q'), "Move the selected notes' starts (all the clip's notes when none is selected) to the nearest grid line", C::Quantize),
    act("note.velocity_up", "Velocity +5", M::Notes, None, "Play the selected notes harder", C::NudgeVelocity(5)),
    act("note.velocity_down", "Velocity -5", M::Notes, None, "Play the selected notes softer", C::NudgeVelocity(-5)),
    div(act("note.copy", "Copy Notes", M::Notes, ctrl('c'), "Copy the selected notes of the piano roll", C::CopyNotes)),
    act("note.cut", "Cut Notes", M::Notes, ctrl('x'), "Copy the selected notes and delete them", C::CutNotes),
    act("note.paste", "Paste Notes", M::Notes, ctrl('v'), "Paste copied notes into the open clip at the playhead (inside the clip; else at its start)", C::PasteNotes),
    div(act("note.audition", "Audition from Note", M::Notes, key('a'), "Play the open clip's track alone from the selected note through the engine's audio device (the engine's audition), or stop. Nothing is heard on a silent (Dummy) device", C::AuditionNote)),
    div(act("select.all", "Select All", M::Edit, ctrl('a'), "Select every clip, or every note when the piano roll has the selection", C::SelectAll)),
    act("select.none", "Deselect", M::Edit, named(ChordKey::Escape), "Clear the selection", C::Deselect),
    div(act("grid.toggle_snap", "Snap to Grid", M::Edit, key('g'), "Turn grid snapping on or off. Hold Alt while dragging to bypass it once", C::ToggleSnap)),
    act("grid.snap_bar", "Grid: 1 bar", M::Snap, None, "Snap to whole bars", C::SetSnap(Snap::Bar)),
    act("grid.snap_half", "Grid: 1/2", M::Snap, None, "Snap to half bars", C::SetSnap(Snap::Half)),
    act("grid.snap_beat", "Grid: 1/4", M::Snap, None, "Snap to beats", C::SetSnap(Snap::Beat)),
    act("grid.snap_eighth", "Grid: 1/8", M::Snap, None, "Snap to eighth notes", C::SetSnap(Snap::Eighth)),
    act("grid.snap_sixteenth", "Grid: 1/16", M::Snap, None, "Snap to sixteenth notes", C::SetSnap(Snap::Sixteenth)),
    act("view.browser", "Browser", M::View, key('b'), "Show or hide the browser", C::ToggleBrowser),
    act("view.inspector", "Inspector", M::View, key('i'), "Show or hide the inspector", C::ToggleInspector),
    act("view.mixer", "Mixer", M::View, key('x'), "Show the mixer in the dock, or hide the dock if it is showing", C::ShowMixer),
    act("view.piano_roll", "Piano Roll", M::View, key('p'), "Show the piano roll in the dock, or hide the dock if it is showing", C::ShowPianoRoll),
    act("view.record", "Recording", M::View, None, "Show the Record panel in the dock: the input device, armed tracks, monitoring, takes and interrupted recordings", C::ShowRecord),
    act("view.routing", "Routing", M::View, None, "Show the Routing panel in the dock: the selected channel's sends, returns and sidechains, the routing matrix, solo and listen modes, mixer snapshots, the channel EQ and VCA groups", C::Desk(crate::desk::DeskCmd::Show(false))),
    act("view.devices", "Devices", M::View, None, "Show the Devices panel in the dock: the selected device's presets, A/B, delta, replace and copy, chain presets, modulators, MIDI controller mappings, delay compensation, the plug-in scan cache and racks", C::Desk(crate::desk::DeskCmd::Show(true))),
    // W9: the Devices panel's wave-3 views (devices and racks).
    act("view.device_chain", "Device Chain", M::View, None, "The selected track's or channel's devices as cards in signal order, with insert before/after and the parallel chains", C::Desk(crate::desk::DeskCmd::View("chain"))),
    act("view.rack", "Rack", M::View, None, "The selected channel's rack: routing, parallel chains, split, zones, macros and the XY pad", C::Desk(crate::desk::DeskCmd::View("rack"))),
    act("view.chain_canvas", "Chain Canvas", M::View, None, "The selected chain drawn as devices and cables", C::Desk(crate::desk::DeskCmd::View("canvas"))),
    act("view.drum_rack", "Drum Rack", M::View, None, "The selected drum rack's pads: names, trigger keys, samples and each pad's effects", C::Desk(crate::desk::DeskCmd::View("drums"))),
    act("view.instrument_panel", "Instrument Panel", M::View, None, "The selected instrument track's instrument as grouped knobs, switches and selectors", C::Desk(crate::desk::DeskCmd::View("synth"))),
    act("view.clip_effects", "Clip Effects", M::View, None, "The selected audio clip's own effects, before the track's", C::Desk(crate::desk::DeskCmd::View("clipfx"))),
    // W13 (wave 4): the Arrangement panel's Clip, Video and View views, and the MIDI panic.
    act("arr13.clip", "Clip Gain Envelope, Pre-Fades, Links", M::View, None, "The selected clip's drawn gain envelope, pre-fades, snap point, loop source, link group and controller lanes to and from automation: the Arrangement panel's Clip view", C::Arr(AC::W13(crate::arr13::Cmd::View("clip")))),
    act("arr13.video", "Video Lane", M::View, None, "The project's video track drawn along the song: move, add and remove its clips (the Arrangement panel's Video view)", C::Arr(AC::W13(crate::arr13::Cmd::View("video")))),
    act("arr13.view", "Ruler Lanes, Navigator, Modifier Tools", M::View, None, "The arranger's ruler lanes, navigator and modifier-key tools (the engine's preferences), the time range and the MIDI panic: the Arrangement panel's View view", C::Arr(AC::W13(crate::arr13::Cmd::View("view")))),
    act("arr13.panic", "MIDI Panic", M::Transport, None, "Stop every sounding note of every instrument now (a stuck note); nothing in the project changes", C::Arr(AC::W13(crate::arr13::Cmd::Panic))),
    div(act("view.zoom_in", "Zoom In", M::View, ctrl('='), "Zoom the timeline in. Ctrl+wheel zooms at the pointer", C::ZoomIn)),
    act("view.zoom_out", "Zoom Out", M::View, ctrl('-'), "Zoom the timeline out", C::ZoomOut),
    act("view.zoom_fit", "Zoom to Fit Song", M::View, key('f'), "Fit the whole song in the timeline", C::ZoomFit),
    div(act("view.tracks_compact", "Track Height: Compact", M::View, None, "Shorter lanes, more tracks on screen", C::SetDensity(Density::Compact))),
    act("view.tracks_standard", "Track Height: Standard", M::View, None, "The default lane height", C::SetDensity(Density::Standard)),
    act("view.tracks_tall", "Track Height: Tall", M::View, None, "Taller lanes for detailed clip work", C::SetDensity(Density::Tall)),
    div(act("view.theme", "Switch Theme (System, Light, Dark)", M::View, None, "Follow the system appearance, or force light or dark", C::CycleTheme)),
    act("transport.toggle", "Play / Stop", M::Transport, named(ChordKey::Space), "Start or stop playback. Space works whenever you are not typing in a field; on a focused button Space presses the button", C::TogglePlay),
    act("transport.rewind", "Return to Start", M::Transport, named(ChordKey::Home), "Move the playhead to bar 1", C::Rewind),
    act("transport.back_bar", "Back One Bar", M::Transport, key(','), "Move the playhead one bar earlier", C::SeekBars(-1)),
    act("transport.forward_bar", "Forward One Bar", M::Transport, key('.'), "Move the playhead one bar later", C::SeekBars(1)),
    div(act("transport.loop_toggle", "Loop On / Off", M::Transport, key('l'), "Play round the loop region on the ruler, or stop looping. Drag the ruler's top strip, or type the loop's start and end in the inspector, to set the region", C::ToggleLoop)),
    act("transport.metronome", "Metronome On / Off", M::Transport, key('k'), "Switch the metronome click on or off", C::ToggleMetronome),
    act("transport.record", "Record / Stop Recording", M::Transport, key('r'), "Record a take on every armed audio track from the play head, or stop the recording (the take lands in its clip)", C::Record(crate::record_model::RecordOp::Record { at: 0 })),
    div(act("transport.tempo_up", "Tempo +1", M::Transport, None, "Raise the tempo by 1 bpm", C::NudgeTempo(1.0))),
    act("transport.tempo_down", "Tempo -1", M::Transport, None, "Lower the tempo by 1 bpm", C::NudgeTempo(-1.0)),
    div(act("track.toggle_mute", "Mute Track", M::Transport, key('m'), "Mute or unmute the selected track", C::ToggleMute)),
    act("track.toggle_solo", "Solo Track", M::Transport, key('s'), "Solo or unsolo the selected track", C::ToggleSolo),
    div(act("mixer.add_channel", "Add Mixer Channel", M::Transport, None, "Add an empty mixer channel (a bus to route tracks into). One undo step", C::AddChannel)),
    act("mixer.clear_clips", "Clear Clip Lights", M::Transport, None, "Clear every channel's clip light and held peak. Meter state, not an edit: nothing to undo", C::ClearClips),
    act("window.commands", "Engine Commands", M::Window, ctrl_shift('p'), "Every engine command in groups, with a form made from the engine's description of its arguments: checked before it is sent, its answer shown", C::Surface(crate::surface_ui::SurfaceCmd::Show(DockTab::Commands))),
    act("window.tasks", "Background Tasks", M::Window, None, "The engine's long jobs (renders, stem splits, mastering, indexing, plug-in scans) with progress and Cancel", C::Surface(crate::surface_ui::SurfaceCmd::Show(DockTab::Tasks))),
    act("window.undo_history", "Undo History", M::Window, ctrl_shift('u'), "The engine's undo stack, its record of commands newest first, Undo to Here and the limits", C::Surface(crate::surface_ui::SurfaceCmd::Show(DockTab::History))),
    act("window.workflows", "Workflows", M::Window, None, "Saved workflows: run, record, resume a stopped run, remove, and where they are kept", C::Surface(crate::surface_ui::SurfaceCmd::Show(DockTab::Workflows))),
    act("workflow.stop_recording", "Stop Recording the Workflow", M::Window, None, "Stop recording and save the workflow (one undo step)", C::Surface(crate::surface_ui::SurfaceCmd::WfStop)),
    div(act("window.project", "Project Panel", M::Window, None, "The Project panel in the dock: start, versions, settings, media, import and export, reference, render, stems and scripts", C::Proj(crate::proj::ProjCmd::Show(None)))),
    act("window.versions", "Versions and Alternatives", M::Window, None, "The saved file's revisions (compare, restore), Save as New Version, and the project's alternatives", C::Proj(crate::proj::ProjCmd::Menu("menu.versions"))),
    act("window.media", "Media and Missing Files", M::Window, None, "Files the project uses that are missing (relink them), the media in use, unused files and Collect Media", C::Proj(crate::proj::ProjCmd::Menu("menu.media"))),
    act("window.reference", "Reference Project", M::Window, None, "Open another project beside this one and copy its tracks, clips and devices", C::Proj(crate::proj::ProjCmd::Menu("menu.reference"))),
    act("window.cpu", "CPU Diagnostics", M::Window, None, "How much of each audio period every channel, instrument and device takes; late periods; the audio device", C::Surface(crate::surface_ui::SurfaceCmd::Show(DockTab::Cpu))),
    // ---- W2: the arrangement complete (arrange_cmd.rs) ----
    act("arr.trim_start", "Trim Start to Play Head", M::Clip, key('h'), "Cut the selected clips' heads off at the play head (the end stays, the audio keeps its place): the engine's clip.trim", C::Arr(AC::TrimStart)),
    act("arr.trim_end", "Trim End to Play Head", M::Clip, key('j'), "Cut the selected clips' tails off at the play head", C::Arr(AC::TrimEnd)),
    act("arr.repeat", "Repeat", M::Clip, ctrl('r'), "Put a copy of each selected clip right after it (the engine's clip.repeat)", C::Arr(AC::Repeat)),
    act("clip.effects", "Clip Effects...", M::Clip, None, "The selected audio clip's own effects (they process this clip only, before the track's): the Devices panel's Clip FX view", C::Desk(crate::desk::DeskCmd::View("clipfx"))),
    act("arr.join", "Join MIDI Clips", M::Clip, ctrl('j'), "Glue the selected MIDI clips on one track into one clip", C::Arr(AC::Join)),
    act("arr.consolidate", "Consolidate Audio", M::Clip, None, "Render the selected audio clips of one track into one clip playing a new file", C::Arr(AC::Consolidate)),
    act("arr.crossfade", "Crossfade", M::Clip, None, "Ramp the two selected overlapping audio clips into each other over their overlap", C::Arr(AC::Crossfade)),
    div(act("arr.fade_in", "Fade In (1 beat)", M::Clip, None, "Give the selected clips a one-beat fade-in in the panel's shape (the Arrangement panel types any length)", C::Arr(AC::FadeIn(TPB)))),
    act("arr.fade_out", "Fade Out (1 beat)", M::Clip, None, "Give the selected clips a one-beat fade-out", C::Arr(AC::FadeOut(TPB))),
    act("arr.fades_clear", "Remove Fades", M::Clip, None, "Take the selected clips' fades off", C::Arr(AC::ClearFades)),
    div(act("arr.transpose_up", "Transpose Clip +1", M::Clip, None, "Play the selected clips a semitone higher (non-destructive: the notes keep their keys)", C::Arr(AC::Transpose(1)))),
    act("arr.transpose_down", "Transpose Clip -1", M::Clip, None, "Play the selected clips a semitone lower", C::Arr(AC::Transpose(-1))),
    act("arr.half_time", "Stretch x2 (Half Speed)", M::Clip, None, "Make the selected clips' content twice as long", C::Arr(AC::TimeScale(2.0))),
    act("arr.double_time", "Squeeze x0.5 (Double Speed)", M::Clip, None, "Make the selected clips' content half as long", C::Arr(AC::TimeScale(0.5))),
    act("arr.reverse", "Reverse Audio", M::Clip, None, "Reverse the selected audio clips' sound (the engine's sample.reverse)", C::Arr(AC::Reverse)),
    act("arr.polarity", "Invert Polarity", M::Clip, None, "Flip the selected audio clips' polarity (non-destructive)", C::Arr(AC::Polarity)),
    div(act("arr.lock", "Lock / Unlock Clip", M::Clip, ctrl('l'), "Lock the selected clips against editing, or unlock them", C::Arr(AC::ToggleLock))),
    act("arr.loop", "Loop Clip Content", M::Clip, None, "Loop the first half of each selected clip's content across the clip (the panel types any length; 0 stops it)", C::Arr(AC::LoopClip)),
    act("arr.split_bars", "Split at Every Bar", M::Range, None, "Cut the selected clips at every bar line", C::Arr(AC::SplitAt("bars"))),
    act("arr.split_beats", "Split at Every Beat", M::Range, None, "Cut the selected clips at every beat", C::Arr(AC::SplitAt("beats"))),
    act("arr.split_transients", "Split at Transients", M::Range, None, "Cut the selected audio clips at their hits", C::Arr(AC::SplitAt("transients"))),
    act("arr.split_markers", "Split at Markers", M::Range, None, "Cut the selected clips at every marker", C::Arr(AC::SplitAt("markers"))),
    act("arr.quantize", "Quantise Clip Starts", M::Clip, None, "Move the selected clips' starts to the nearest grid line", C::Arr(AC::QuantizeClips)),
    div(act("arr.link", "Link Clips", M::Clip, None, "Link the selected clips to the first one: they share its notes, name and colour", C::Arr(AC::Link))),
    act("arr.unlink", "Unlink Clip", M::Clip, None, "Take the selected clips out of their link groups (each keeps its content)", C::Arr(AC::Unlink)),
    act("arr.formants", "Keep Formants", M::Clip, None, "Hold the selected audio clips' formants while they are transposed (a voice stays a voice)", C::Arr(AC::Formants(true))),
    act("arr.record_into", "Record into Clip", M::Clip, None, "Arm the selected audio clips to take the input on the next recording pass", C::Arr(AC::RecordInto(true))),
    act("arr.add_instrument", "Add Instrument Track", M::Track, None, "Add an instrument track at the end of the list", C::Arr(AC::AddTrack("instrument"))),
    act("arr.add_audio", "Add Audio Track", M::Track, None, "Add an audio (sample) track", C::Arr(AC::AddTrack("sample"))),
    act("arr.add_automation", "Add Automation Track", M::Track, None, "Add an automation track", C::Arr(AC::AddTrack("automation"))),
    act("arr.add_pattern", "Add Pattern Track", M::Track, None, "Add a pattern (beat/bassline) track", C::Arr(AC::AddTrack("pattern"))),
    act("arr.add_folder", "Add Folder Track", M::Track, None, "Add a folder track to group tracks under", C::Arr(AC::AddTrack("folder"))),
    // W17: the Qt track window.
    act("track.window", "Track Window...", M::Track, None, "The selected instrument or sample track's own window: volume, panning, pitch, every other knob of its own the engine publishes, and a test keyboard (the Devices panel's Track view)", C::Desk(crate::desk::DeskCmd::TrackWindow(None))),
    act("arr.remove_track", "Remove Track", M::Track, None, "Delete the selected track with its clips (one undo step brings it back)", C::Arr(AC::RemoveTrack)),
    div(act("arr.track_up", "Move Track Up", M::Track, None, "Move the selected track one place up", C::Arr(AC::MoveTrack(-1)))),
    act("arr.track_down", "Move Track Down", M::Track, None, "Move the selected track one place down", C::Arr(AC::MoveTrack(1))),
    act("arr.color_next", "Next Track Colour", M::Track, None, "Give the selected track the next colour of the palette (the panel has all eight)", C::Arr(AC::NextColor)),
    act("arr.color_clear", "Remove Track Colour", M::Track, None, "Take the selected track's colour off", C::Arr(AC::ClearColor)),
    act("arr.lock_track", "Lock / Unlock Track", M::Track, None, "Lock the selected track's clips against editing (mute, solo and the mixer stay open), or unlock them", C::Arr(AC::LockTrack)),
    div(act("arr.hide_track", "Hide Track", M::Track, None, "Hide the selected track from the arranger (it still plays)", C::Arr(AC::HideTrack))),
    act("arr.show_all", "Show All Tracks", M::Track, None, "Show every hidden track again", C::Arr(AC::ShowAll)),
    act("arr.into_folder", "Put in Folder Above", M::Track, None, "Put the selected track in the nearest folder track above it", C::Arr(AC::IntoFolder)),
    act("arr.out_of_folder", "Take Out of Folder", M::Track, None, "Take the selected track out of its folder", C::Arr(AC::OutOfFolder)),
    act("arr.collapse", "Collapse / Expand Folder", M::Track, None, "Fold the selected folder's tracks away in the arranger, or unfold them", C::Arr(AC::Collapse)),
    act("arr.pin", "Pin Folder", M::Track, None, "Pin the selected folder", C::Arr(AC::Pin)),
    // W13 (wave 4): the Arrangement panel's Folder, Track and Pattern views.
    act("arr13.folder", "Folder: Routing, Move to Folder, Summary Clips...", M::Track, None, "The selected track's folder (any folder of the song), a folder's mode, pin, collapse state, children and its summary clips drawn: the Arrangement panel's Folder view", C::Arr(AC::W13(crate::arr13::Cmd::View("folder")))),
    act("arr13.track", "Versions, MIDI Input Transform, Takes, New Bus...", M::Track, None, "The selected track's versions, every field of its MIDI input transform, its take lanes and the group comp, and tracks on a new bus: the Arrangement panel's Track view", C::Arr(AC::W13(crate::arr13::Cmd::View("track")))),
    act("arr13.pattern", "Pattern Editor Tracks...", M::Track, None, "The Pattern Editor's own tracks: add and remove them (the Arrangement panel's Pattern view)", C::Arr(AC::W13(crate::arr13::Cmd::View("pattern")))),
    // W8: drawn automation lanes.
    div(act("arr.fold_lanes", "Fold / Unfold Automation Lanes", M::Track, None, "Hide the selected track's automation lanes under it, or show them again (they still play)", C::Arr(AC::FoldLanes(None)))),
    act("arr.lane_mode", "Automation Lane: Next Mode", M::Track, None, "Set the selected automation lane (or the panel's parameter) to the engine's next mode: off, read, touch, latch, write", C::Arr(AC::LaneMode(None))),
    act("arr.add_marker", "Add Marker at Play Head", M::Navigate, key('u'), "Put a marker at the play head (named from the Arrangement panel's Name field)", C::Arr(AC::AddMarker)),
    act("arr.next_marker", "Next Marker", M::Navigate, key('\''), "Move the play head to the next marker", C::Arr(AC::Marker(1))),
    act("arr.prev_marker", "Previous Marker", M::Navigate, key(';'), "Move the play head to the previous marker", C::Arr(AC::Marker(-1))),
    act("arr.save_location", "Save Location", M::Navigate, None, "Remember the play head (and the range) as a memory location", C::Arr(AC::SaveLocation)),
    act("arr.save_selection", "Save Selection", M::Navigate, None, "Remember the selected clips (and the range) under the panel's name", C::Arr(AC::SaveSelection)),
    div(act("arr.next_clip", "Next Clip", M::Navigate, key('w'), "Select the next clip on the selected clip's track", C::Arr(AC::Clip(1)))),
    act("arr.prev_clip", "Previous Clip", M::Navigate, key('y'), "Select the previous clip on the selected clip's track", C::Arr(AC::Clip(-1))),
    act("arr.next_transient", "Next Transient", M::Navigate, None, "Move the play head to the next hit in the audio under it", C::Arr(AC::Transient(1))),
    act("arr.prev_transient", "Previous Transient", M::Navigate, None, "Move the play head to the previous hit in the audio under it", C::Arr(AC::Transient(-1))),
    div(act("arr.zoom_back", "Zoom Back", M::Navigate, ctrl('['), "Go back to the previous zoom", C::Arr(AC::ZoomBack))),
    act("arr.zoom_forward", "Zoom Forward", M::Navigate, ctrl(']'), "Go forward again in the zoom history", C::Arr(AC::ZoomForward)),
    act("arr.zoom_toggle", "Zoom Toggle", M::Navigate, None, "Swap with the zoom you last left", C::Arr(AC::ZoomToggle)),
    act("arr.zoom_loop", "Zoom to Loop", M::Navigate, None, "Fit the loop region in the timeline", C::Arr(AC::ZoomLoop)),
    act("arr.zoom_selection", "Zoom to Selection", M::Navigate, ctrl_shift('f'), "Fit the range, or the selected clips, in the timeline", C::Arr(AC::ZoomSelection)),
    act("arr.fit_tracks", "Fit Tracks", M::Navigate, None, "The tallest track height that shows every track", C::Arr(AC::FitTracks)),
    act("arr.follow", "Follow Playback", M::Navigate, None, "Page the arranger with the play head while playing (on), or leave it where it is (off)", C::Arr(AC::FollowPlayback)),
    div(act("arr.tempo_here", "Add Tempo Change at Play Head", M::Navigate, None, "Add a tempo-map event at the play head with the current tempo (edit it in the Arrangement panel)", C::Arr(AC::TempoHere))),
    act("arr.panel", "Arrangement Panel", M::View, key('v'), "Show the Arrangement panel: clip fades and edits, track, markers, sections, locations, tempo map, automation", C::Arr(AC::ShowPanel)),
    act("arr.tool_select", "Tool: Select", M::Navigate, key('1'), "Click selects, drag moves, a drag on empty lanes selects with a band", C::Arr(AC::Tool(Tool::Select))),
    act("arr.tool_draw", "Tool: Draw", M::Navigate, key('2'), "A click on an empty instrument lane makes a one-bar MIDI clip", C::Arr(AC::Tool(Tool::Draw))),
    act("arr.tool_knife", "Tool: Knife", M::Navigate, key('3'), "A click on a clip splits it there", C::Arr(AC::Tool(Tool::Knife))),
    act("arr.tool_range", "Tool: Range", M::Navigate, key('4'), "A drag on the lanes sets the time range over the tracks it crosses", C::Arr(AC::Tool(Tool::Range))),
    act("arr.tool_audition", "Tool: Audition", M::Navigate, key('5'), "Hold a press on the lanes to play from there, that track alone (the engine's audition)", C::Arr(AC::Tool(Tool::Audition))),
    act("arr.tool_zoom", "Tool: Zoom", M::Navigate, key('6'), "Drag a span to fill the width with it; a click zooms in, Alt-click out", C::Arr(AC::Tool(Tool::Zoom))),
    act("arr.tool_smart", "Tool: Smart", M::Navigate, key('7'), "A clip's upper half draws a range, its lower half moves it; empty lanes draw a range", C::Arr(AC::Tool(Tool::Smart))),
    act("arr.navigator", "Show Navigator", M::Navigate, None, "The whole song in miniature under the ruler, the view outlined: click or drag to go there", C::Arr(AC::Navigator)),
    act("arr.show_transients", "Show Transients", M::Navigate, None, "Mark the hits in audio clips (the engine's transient detection)", C::Arr(AC::ToggleMode("show_transients"))),
    act("arr.zero_crossings", "Snap Cuts to Zero Crossings", M::Navigate, None, "The engine moves a cut in audio to the nearest zero crossing", C::Arr(AC::ToggleMode("snap_to_zero_crossings"))),
    act("arr.crossfade_editor", "Crossfade Editor...", M::Clip, None, "Edit the crossfade of the two selected overlapping audio clips: lengths, shapes and mode, drawn", C::Arr(AC::CrossfadeEditor)),
    div(act("arr.range_loop", "Range from Loop", M::Range, None, "The range is the loop region on every track", C::Arr(AC::RangeFromLoop))),
    act("arr.range_sel", "Range from Selection", M::Range, None, "The range spans the selected clips on their tracks", C::Arr(AC::RangeFromSelection)),
    act("arr.range_take", "Range from Engine", M::Range, None, "Take the time range another client set in the engine (shown in the Arrange tab's View view)", C::Arr(AC::W13(crate::arr13::Cmd::TakeRange))),
    act("arr.range_clear", "Clear Range", M::Range, None, "Forget the range", C::Arr(AC::ClearRange)),
    act("arr.range_split", "Split at Range", M::Range, None, "Cut every clip on the range's tracks at its start and end", C::Arr(AC::RangeOp("split"))),
    act("arr.range_delete", "Delete in Range", M::Range, None, "Remove what lies inside the range, leaving a gap", C::Arr(AC::RangeOp("delete"))),
    act("arr.range_delete_time", "Delete Time", M::Range, ctrl_shift('x'), "Remove the range and close the gap (later clips move left)", C::Arr(AC::RangeOp("delete_ripple"))),
    act("arr.range_insert_time", "Insert Time", M::Range, ctrl_shift('i'), "Insert empty time the range's length at its start (later clips move right)", C::Arr(AC::RangeOp("insert_time"))),
    act("arr.range_crop", "Crop to Range", M::Range, ctrl_shift('c'), "Keep only what lies inside the range on its tracks", C::Arr(AC::RangeOp("crop"))),
    act("arr.range_fade", "Fade Range", M::Range, None, "Fade the audio clips the range touches in and out over it (a crossfade across a cut)", C::Arr(AC::RangeOp("fade"))),
    act("arr.range_consolidate", "Consolidate Range", M::Range, None, "Render each audio track's clips inside the range into one clip", C::Arr(AC::RangeOp("consolidate"))),
    act("arr.range_duplicate", "Duplicate Range", M::Range, None, "Paste what is inside the range right after it", C::Arr(AC::RangeOp("duplicate"))),
    act("arr.range_bounce", "Bounce Range to New Track", M::Range, None, "Render the range's tracks over the range into one audio clip on a new track (the sources are muted; one undo step)", C::Arr(AC::RangeOut(false))),
    act("arr.range_render", "Render Range...", M::Range, None, "Render the range's bars to a file (the render question, with the bars filled in)", C::Arr(AC::RangeOut(true))),
    act("arr.section", "Section from Range", M::Range, None, "Name the range as a song section (the panel's Name field)", C::Arr(AC::SectionFromRange)),
    div(act("arr.overlap", "Overlap Mode: Next", M::Range, None, "Cycle what a clip moved onto others does to them (the engine's modes: trim, crossfade, free)", C::Arr(AC::CycleMode("overlap")))),
    act("arr.ripple", "Ripple Mode: Next", M::Range, None, "Cycle ripple (off, track, all): whether a deletion closes its gap", C::Arr(AC::CycleMode("ripple"))),
    act("arr.snap_edges", "Snap to Clip Edges", M::Range, None, "Moving a clip also snaps to other clips' edges and to markers", C::Arr(AC::ToggleMode("snap_to_edges"))),
    // W4: the dock's launcher, step grid and harmony tabs; the lane under the notes; the launcher menu.
    div(act("view.launcher", "Clip Launcher", M::View, ctrl_shift('l'), "Show the clip launcher in the dock: the engine's Session View grid of cells and scenes", C::Tools(crate::tools_ui::TCmd::Show(crate::tools_ui::Panel::Launcher)))),
    act("view.steps", "Step Grid", M::View, ctrl_shift('t'), "Show the open MIDI clip as a step grid in the dock", C::Tools(crate::tools_ui::TCmd::Show(crate::tools_ui::Panel::Steps))),
    act("view.harmony", "Harmony and Tuning", M::View, ctrl_shift('h'), "Show the scale context, the chord track, the tuning table and the tuner in the dock", C::Tools(crate::tools_ui::TCmd::Show(crate::tools_ui::Panel::Harmony))),
    div(act("note.lane_velocity", "Lane: Velocity", M::Notes, None, "The lane under the notes shows and edits velocity", C::Tools(crate::tools_ui::TCmd::Lane(crate::tools_ui::Lane::Velocity)))),
    act("note.lane_pan", "Lane: Pan", M::Notes, None, "The lane under the notes shows and edits each note's pan (-100..100)", C::Tools(crate::tools_ui::TCmd::Lane(crate::tools_ui::Lane::Pan))),
    act("note.lane_probability", "Lane: Probability", M::Notes, None, "The lane under the notes shows and edits each note's chance of playing (0..1)", C::Tools(crate::tools_ui::TCmd::Lane(crate::tools_ui::Lane::Probability))),
    act("note.lane_release", "Lane: Release Velocity", M::Notes, None, "The lane under the notes shows and edits each note's release velocity", C::Tools(crate::tools_ui::TCmd::Lane(crate::tools_ui::Lane::Release))),
    act("note.transpose_key_up", "Transpose Up in Key", M::Notes, None, "Move the selected notes (else the clip) one degree up in the scale context", C::Tools(crate::tools_ui::TCmd::Key(1))),
    act("note.transpose_key_down", "Transpose Down in Key", M::Notes, None, "Move the selected notes (else the clip) one degree down in the scale context", C::Tools(crate::tools_ui::TCmd::Key(-1))),
    act("note.snap_scale", "Snap to Scale", M::Notes, None, "Move the notes outside the scale context to the nearest key in it", C::Tools(crate::tools_ui::TCmd::Run("scale.snap_notes"))),
    div(act("roll.ctl_lane", "Controller Lane: Next", M::Notes, None, "Show the next drawn controller lane under the notes: the clip's CC lanes, mod wheel, volume, pan, expression, sustain, brightness, pitch bend, aftertouch, the selected note's pitch curve or MPE pressure and timbre", C::Tools(crate::tools_ui::TCmd::CtlLane(None)))),
    act("roll.ctl_lane_off", "Controller Lane: Off", M::Notes, None, "Hide the drawn controller lane", C::Tools(crate::tools_ui::TCmd::CtlOff)),
    div(act("roll.tool_draw", "Tool: Draw", M::Notes, None, "The piano roll's Draw tool: click an empty cell to add a note, drag a note to move it", C::Roll(crate::roll_tools::RollCmd::Tool(crate::roll_tools::NoteTool::Draw)))),
    act("roll.tool_select", "Tool: Select", M::Notes, key('e'), "The piano roll's Select tool: drag on empty cells to select the notes in a box", C::Roll(crate::roll_tools::RollCmd::Tool(crate::roll_tools::NoteTool::Select))),
    act("roll.tool_slice", "Tool: Slice", M::Notes, key('c'), "The piano roll's Slice tool: drag a line down across notes to cut them in two where it ends (one undo step)", C::Roll(crate::roll_tools::RollCmd::Tool(crate::roll_tools::NoteTool::Slice))),
    act("roll.tool_erase", "Tool: Delete", M::Notes, key('d'), "The piano roll's Delete tool: drag across notes to delete them (one undo step)", C::Roll(crate::roll_tools::RollCmd::Tool(crate::roll_tools::NoteTool::Erase))),
    act("roll.tool_audition", "Tool: Play", M::Notes, None, "The piano roll's Play tool: hold a key or a note to hear it through the engine's audio device", C::Roll(crate::roll_tools::RollCmd::Tool(crate::roll_tools::NoteTool::Audition))),
    act("roll.tool_paint", "Tool: Paint", M::Notes, None, "The piano roll's Paint tool: drag to lay a note on every grid cell crossed (one undo step)", C::Roll(crate::roll_tools::RollCmd::Tool(crate::roll_tools::NoteTool::Paint))),
    act("roll.tool_mute", "Tool: Mute", M::Notes, key('t'), "The piano roll's Mute tool: drag across notes to mute them, or unmute when the first is muted (one undo step)", C::Roll(crate::roll_tools::RollCmd::Tool(crate::roll_tools::NoteTool::Mute))),
    act("roll.sound_note", "Sound Selected Note", M::Notes, Some(Chord { primary: false, shift: true, key: ChordKey::Char('a') }), "Press the selected note's key (C4 with none selected) on the clip's track for half a second through the engine's audio device", C::Roll(crate::roll_tools::RollCmd::Sound)),
    act("roll.key_markers", "Key Markers...", M::Notes, None, "Mark the selected note's key, its octaves, the scale or a chord on the piano roll's keyboard, or select every note on the key (also: right-click a key)", C::Roll(crate::roll_tools::RollCmd::Marks(crate::key_marks::MarkCmd::Open(None)))),
    // W18: the classic piano roll's note tools and row height (`roll_classic.rs`).
    act("roll.tool_strum", "Tool: Strum", M::Notes, Some(Chord { primary: false, shift: true, key: ChordKey::Char('j') }), "The piano roll's Strum tool: drag a note of a selected chord to spread the chord's starts; hold Shift to curve the spread (one undo step)", C::Roll(crate::roll_tools::RollCmd::Tool(crate::roll_tools::NoteTool::Strum))),
    act("roll.tool_bend", "Tool: Pitch Bend", M::Notes, Some(Chord { primary: false, shift: true, key: ChordKey::Char('t') }), "The piano roll's Pitch Bend tool: draw a note's pitch curve on the note, a semitone a row (one undo step)", C::Roll(crate::roll_tools::RollCmd::Tool(crate::roll_tools::NoteTool::Bend))),
    div(act("roll.fill", "Fill", M::Notes, Some(Chord { primary: false, shift: true, key: ChordKey::Char('f') }), "Lengthen the selected notes (or all) to the next note's start, the last ones to the end of the bar", C::Roll(crate::roll_tools::RollCmd::Classic(crate::roll_classic::ClassicCmd::Fill)))),
    act("roll.cut_overlaps", "Cut Overlaps", M::Notes, Some(Chord { primary: false, shift: true, key: ChordKey::Char('c') }), "Shorten the selected notes (or all) that reach past the next note's start", C::Roll(crate::roll_tools::RollCmd::Classic(crate::roll_classic::ClassicCmd::CutOverlaps))),
    act("roll.min_length", "Min Length as Last", M::Notes, None, "Lengthen the selected notes (or all) that are shorter than the note last drawn, pressed or resized", C::Roll(crate::roll_tools::RollCmd::Classic(crate::roll_classic::ClassicCmd::MinLength))),
    act("roll.max_length", "Max Length as Last", M::Notes, None, "Shorten the selected notes (or all) that are longer than the note last drawn, pressed or resized", C::Roll(crate::roll_tools::RollCmd::Classic(crate::roll_classic::ClassicCmd::MaxLength))),
    act("roll.glue", "Glue", M::Notes, Some(Chord { primary: false, shift: true, key: ChordKey::Char('g') }), "Join the selected notes (or all) that touch or overlap on one key", C::Roll(crate::roll_tools::RollCmd::Classic(crate::roll_classic::ClassicCmd::Glue))),
    act("roll.reverse", "Reverse Notes", M::Notes, Some(Chord { primary: false, shift: true, key: ChordKey::Char('r') }), "Mirror the selected notes (or all) in time, inside the span they cover", C::Roll(crate::roll_tools::RollCmd::Classic(crate::roll_classic::ClassicCmd::Reverse))),
    div(act("roll.rows_taller", "Taller Key Rows", M::Notes, None, "Zoom the piano roll's key rows in (25% to 400%). Ctrl+wheel over the keyboard does the same", C::Roll(crate::roll_tools::RollCmd::Classic(crate::roll_classic::ClassicCmd::Rows(1))))),
    act("roll.rows_shorter", "Shorter Key Rows", M::Notes, None, "Zoom the piano roll's key rows out", C::Roll(crate::roll_tools::RollCmd::Classic(crate::roll_classic::ClassicCmd::Rows(-1)))),
    act("roll.rows_reset", "Default Key Rows", M::Notes, None, "The piano roll's key rows at 100% height", C::Roll(crate::roll_tools::RollCmd::Classic(crate::roll_classic::ClassicCmd::Rows(0)))),
    act("roll.across", "Note Tools on Selected Clips", M::Notes, None, "Run the note tools on the open clip and every MIDI clip selected in the timeline, as one undo step", C::Tools(crate::tools_ui::TCmd::Across)),
    act("roll.step_input", "Step Input Mode", M::Notes, None, "Enter notes one key at a time at the step cursor: Z..M and Q..P are two octaves, - and = shift them, Right/Left move a step, Escape leaves", C::Tools(crate::tools_ui::TCmd::StepInput)),
    act("note.groove_quantize", "Quantise with Strength and Swing", M::Notes, None, "Quantise with the settings of the Quantise tool in the inspector (grid, strength, swing)", C::Tools(crate::tools_ui::TCmd::Run("groove.quantize"))),
    act("launcher.stop_all", "Stop All Cells", M::Launcher, None, "Stop every playing launcher cell (the engine's command, not an edit)", C::Tools(crate::tools_ui::TCmd::StopAll)),
    act("launcher.back", "Back to Arrangement", M::Launcher, None, "End the session playback: every track plays its arrangement again", C::Tools(crate::tools_ui::TCmd::BackToArrangement)),
    act("launcher.scene_1", "Launch Scene 1", M::Launcher, None, "Launch every cell of the first scene", C::Tools(crate::tools_ui::TCmd::LaunchScene(0))),
    act("launcher.scene_2", "Launch Scene 2", M::Launcher, None, "Launch every cell of the second scene", C::Tools(crate::tools_ui::TCmd::LaunchScene(1))),
    act("launcher.capture_scene", "Capture Scene", M::Launcher, None, "Make a new scene of the cells playing now (one undo step)", C::Tools(crate::tools_ui::TCmd::Run("session.capture_scene"))),
    act("launcher.capture_cell", "Capture into Cell", M::Launcher, None, "Make what was just played the picked cell's pattern (one undo step)", C::Tools(crate::tools_ui::TCmd::Run("session.capture_to_slot"))),
    act("launcher.land", "Land Recorded Launches", M::Launcher, None, "Turn the launches recorded by Arrangement Record into arrangement clips", C::Tools(crate::tools_ui::TCmd::Run("session.arrangement_record_land"))),
    div(act("launcher.perform", "Perform Mode", M::Launcher, None, "Show the launcher as Perform Mode: large scene buttons (1-9), stop all (Escape), the setlist's songs (Page Up/Down), play, tempo and Learn MIDI; again to leave", C::Tools(crate::tools_ui::TCmd::Perform))),
    act("launcher.setlist_next", "Next Setlist Entry", M::Launcher, None, "Open the setlist's next project", C::Tools(crate::tools_ui::TCmd::Run("session.setlist_go"))),
    // ---- W7: the Record menu (RecordLaunchMenus.cpp), the take lanes, the sample editor, audio tools ----
    act("w7.record_options", "Count-In, Pre-Roll and Record Mode...", M::Record, None, "Open the Record Options panel with the count-in, pre-roll and record-mode form", C::W7(crate::w7_ui::WCmd::Form("transport.record_options"))),
    act("w7.metronome_options", "Metronome Sound and Level...", M::Record, None, "Open the Record Options panel with the metronome's sound, level and accent", C::W7(crate::w7_ui::WCmd::Form("transport.metronome_options"))),
    act("w7.route_source", "Record From the Master or a Channel...", M::Record, None, "Choose where a record route takes its audio (the input, the master mix, a mixer channel)", C::W7(crate::w7_ui::WCmd::Form("record.route_source"))),
    div(act("w7.punch_in", "Punch In Here", M::Record, None, "Start the punch region at the play head: recording captures only inside it", C::W7(crate::w7_ui::WCmd::PunchHere("in")))),
    act("w7.punch_out", "Punch Out Here", M::Record, None, "End the punch region at the play head", C::W7(crate::w7_ui::WCmd::PunchHere("out"))),
    act("w7.punch_loop", "Punch Region from Loop", M::Record, None, "Make the loop region the punch region (armed)", C::W7(crate::w7_ui::WCmd::PunchFromLoop)),
    act("w7.punch_clear", "Clear Punch", M::Record, None, "Forget the punch region", C::W7(crate::w7_ui::WCmd::PunchClear)),
    div(act("w7.arm_all", "Arm All Audio Tracks", M::Record, None, "Arm every audio track for recording", C::W7(crate::w7_ui::WCmd::ArmAll(true)))),
    act("w7.disarm_all", "Disarm All Tracks", M::Record, None, "Disarm every track; each take is closed and kept", C::W7(crate::w7_ui::WCmd::ArmAll(false))),
    act("w7.next_take", "Next Take Here", M::Record, None, "The comp at the play head on the selected track plays the next take lane", C::W7(crate::w7_ui::WCmd::TakeHere("next"))),
    act("w7.prev_take", "Previous Take Here", M::Record, None, "The comp at the play head plays the previous take lane", C::W7(crate::w7_ui::WCmd::TakeHere("previous"))),
    div(act("w7.retro_arm", "Arm Retrospective Audio Capture", M::Record, None, "Keep the input's most recent audio, so a take you did not press record for can still be written", C::W7(crate::w7_ui::WCmd::RetroArm(true)))),
    act("w7.retro_write", "Write Retrospective Take", M::Record, None, "Write what retrospective capture holds to a new WAV file", C::W7(crate::w7_ui::WCmd::RetroWrite)),
    act("w7.midi_retro_arm", "Arm MIDI Capture", M::Record, None, "Keep the MIDI played lately, so it can be captured into a clip", C::W7(crate::w7_ui::WCmd::MidiRetroArm(true))),
    act("w7.midi_retro_clip", "Capture MIDI into Clip", M::Record, None, "Write the MIDI capture holds into a new clip on the selected instrument track", C::Tools(crate::tools_ui::TCmd::Run("midi.retro_capture_to_clip"))),
    div(act("view.takes", "Take Lanes", M::Record, ctrl_shift('g'), "Show the selected track's take lanes in the dock: drag along a lane to comp, audition lanes, move comp edges", C::Tools(crate::tools_ui::TCmd::Show(crate::tools_ui::Panel::Takes)))),
    act("view.sample", "Sample Editor", M::Record, ctrl_shift('d'), "Show the selected audio clip's source in the dock: select, edit, normalize, warp, spectrogram", C::Tools(crate::tools_ui::TCmd::Show(crate::tools_ui::Panel::Sample))),
    act("view.capture", "Record Options", M::Record, None, "Show the Record Options panel: count-in, pre-roll, record mode, metronome, punch, MIDI recording, retrospective and sampler capture, input level, input channel and latency offset", C::Tools(crate::tools_ui::TCmd::Show(crate::tools_ui::Panel::Capture))),
    act("view.audio", "Audio Tools", M::Record, None, "Freeze and bounce, clip processing, tempo and key detection, stems and video in the dock", C::Tools(crate::tools_ui::TCmd::Show(crate::tools_ui::Panel::Audio))),
    act("w7.open_sample", "Open in Sample Editor", M::Clip, None, "Open the selected audio clip in the sample editor", C::W7(crate::w7_ui::WCmd::OpenSample)),
    act("w7.audio_to_midi", "Audio to MIDI", M::Clip, None, "Write the notes of the selected audio clip's monophonic line onto a new instrument track", C::Tools(crate::tools_ui::TCmd::Run("clip.audio_to_midi"))),
    act("w7.slice", "Slice to Instrument", M::Clip, None, "Slice the selected audio clip into a new SlicerT track at its transients", C::Tools(crate::tools_ui::TCmd::Run("clip.slice_to_instrument"))),
    act("w7.remove_silence", "Remove Silence", M::Clip, None, "Cut the quiet stretches out of the selected audio clip (the Audio panel sets the threshold)", C::Tools(crate::tools_ui::TCmd::Run("clip.remove_silence"))),
    act("w7.freeze", "Freeze Track", M::Track, None, "Render the selected track and play the render instead of its clips", C::Tools(crate::tools_ui::TCmd::Run("freeze.track"))),
    act("w7.unfreeze", "Unfreeze Track", M::Track, None, "The selected track plays its own clips again", C::Tools(crate::tools_ui::TCmd::Run("freeze.unfreeze"))),
    act("w7.bounce", "Bounce in Place", M::Track, None, "Render the selected track onto a new audio track", C::Tools(crate::tools_ui::TCmd::Run("bounce.land"))),
    act("help.commands", "Search Commands", M::Help, ctrl('k'), "Find any command by name and see where it lives", C::OpenPalette),
    // ---- W6: preferences, devices, customisation and help (prefs_cmd.rs) ----
    div(act("prefs.open", "Preferences...", M::Edit, ctrl(','), "The engine's settings (searchable, by page), presets and backup; audio and MIDI devices; Rune's keys, appearance, layouts and accessibility; privacy, updates and help", C::Prefs(PrefsCmd::Open(Page::Settings)))),
    act("prefs.audio", "Audio and MIDI Devices...", M::Edit, None, "The engine's audio device (kept for its next start), inputs and outputs, MIDI ports, controller reconnect and feedback routing", C::Prefs(PrefsCmd::Open(Page::Audio))),
    act("prefs.appearance", "Appearance...", M::View, None, "Theme (system, light, dark, high contrast) and the interface size", C::Prefs(PrefsCmd::Open(Page::Appearance))),
    act("view.fullscreen", "Full Screen", M::View, None, "Fill the screen with the window, or leave full screen", C::Prefs(PrefsCmd::FullScreen)),
    act("access.say_position", "Say Play Position", M::View, ctrl_shift('y'), "Say where the play head is, through the screen reader", C::Prefs(PrefsCmd::SayPosition)),
    act("access.log", "Accessibility and Announcements...", M::View, None, "The announcement level (all, errors only, off) and the log of what was said", C::Prefs(PrefsCmd::Open(Page::Access))),
    act("window.layouts", "Layouts...", M::Window, None, "Save the panels shown as a named layout, apply or remove one, keep one with this project, full screen", C::Prefs(PrefsCmd::Open(Page::Layouts))),
    act("help.shortcuts", "Keyboard Shortcuts", M::Help, None, "Every key, changed here: conflicts are caught, the map can be exported, imported and reset", C::Prefs(PrefsCmd::Open(Page::Shortcuts))),
    act("help.ask", "Ask...", M::Help, None, "Ask a question: the manual's sections and the commands that answer it (offline), What's New, About", C::Prefs(PrefsCmd::Open(Page::Help))),
    act("help.online", "Online Help", M::Help, None, "Open the product's page in the system browser", C::Prefs(PrefsCmd::Link(String::new()))),
    act("help.privacy", "Crash Reports and Privacy...", M::Help, None, "The crash reporter (on or off, waiting reports), what telemetry would send, safe start", C::Prefs(PrefsCmd::Open(Page::Privacy))),
    act("help.updates", "Check for Updates...", M::Help, None, "Whether Zene may check for a newer version, pre-releases, check now, the download page", C::Prefs(PrefsCmd::Open(Page::Updates))),
    // ---- W12 (wave 3): the Studio tab (studio.rs) ----
    div(act("studio.live", "Live Code...", M::Edit, ctrl_shift('k'), "Schedule Lua the engine evaluates on its own on every bar, beat or transport change: the editor, Schedule, Cancel Schedule, Load Source and the schedule table", C::Studio(crate::studio::StudioCmd::Show(Some(crate::studio::View::Live))))),
    act("studio.collab", "Collaborate...", M::Edit, None, "Host a session (asked first: it opens a network port), copy an invite, join, leave, re-sync, peers and their roles", C::Studio(crate::studio::StudioCmd::Show(Some(crate::studio::View::Collab)))),
    act("studio.sync", "Sync and MIDI Clock...", M::Edit, None, "Ableton Link session sync (tempo, beat phase, start and stop) and the MIDI clock: send clock, follow an external clock, its source and tempo", C::Studio(crate::studio::StudioCmd::Show(Some(crate::studio::View::Sync)))),
    act("studio.control", "Controllers and OSC...", M::Edit, None, "The launcher's controller bindings, bindings to commands and workflows, MPE input, controller re-connection, Mackie Control and the OSC server", C::Studio(crate::studio::StudioCmd::Show(Some(crate::studio::View::Control)))),
    act("studio.ramps", "Ramps and Session Tuning...", M::Edit, None, "The automation switches, each automated parameter's sample or block precision, per-sample modulation and the session tuning table", C::Studio(crate::studio::StudioCmd::Show(Some(crate::studio::View::Ramps)))),
    act("studio.audit", "Accessibility Check", M::Help, None, "Check every control on screen for a name, a role, its state and Tab reachability, and list what fails", C::Studio(crate::studio::StudioCmd::Audit)),
    act("access.say_level", "Say Channel Level", M::View, ctrl_shift('m'), "Say the selected channel's peak and the master's short-term loudness, through the screen reader (the engine's meter.speak)", C::Studio(crate::studio::StudioCmd::SayLevel)),
    act("studio.artic", "Articulations...", M::Edit, None, "The selected instrument track's articulation map: name, keyswitch, program, controller and value; new, duplicate, move, remove (notes follow)", C::Studio(crate::studio::StudioCmd::Show(Some(crate::studio::View::Artic)))),
    act("prefs.colours", "Theme Colours...", M::Edit, None, "Your own colour for each colour role, import and export of a theme file, reset; refused below WCAG contrast unless allowed", C::Prefs(PrefsCmd::Open(Page::Colours))),
    act("prefs.folders", "Plug-in Folders...", M::Edit, None, "Each plug-in format's own folders (searched first), the usual places and what a scan reads; the MIDI interface in use", C::Prefs(PrefsCmd::Open(Page::Folders))),
    act("browser.add_selected", "Add Browser Item to Track", M::File, named(ChordKey::Enter), "Add the highlighted browser item to the selected track at the playhead", C::AddSelectedItem),
    // ---- W11: the Tools menu (the Qt app's Project tools menu, ShellCommandMenus::populateProject) ----
    act("tools.panel", "Project Tools", M::Tools, ctrl_shift('j'), "Show the Tools panel in the dock: the project lists, options, loudness and mastering, masking report, hardware and surround", C::Pt(crate::ptools::PtCmd::Show(None))),
    div(act("tools.list_revisions", "Revisions...", M::Tools, None, "The saved file's revisions (journal and git): restore one, compare one with now", C::Pt(crate::ptools::PtCmd::List("revisions")))),
    act("tools.list_clips", "Clip List...", M::Tools, None, "Every clip of the arrangement, found by name: select or delete one", C::Pt(crate::ptools::PtCmd::List("clips"))),
    act("tools.list_sections", "Sections...", M::Tools, None, "The song's sections: select, edit, remove, add", C::Pt(crate::ptools::PtCmd::List("sections"))),
    act("tools.list_files", "Project Files...", M::Tools, None, "The files the project uses, the missing ones relinked; collect media", C::Pt(crate::ptools::PtCmd::List("files"))),
    act("tools.list_plugins", "Plug-ins in Project...", M::Tools, None, "Every device in the project with its hosting: bypass, open its editor, restart its host, remove", C::Pt(crate::ptools::PtCmd::List("plugins"))),
    act("tools.list_manager", "Plug-in Manager...", M::Tools, None, "Every device this build can load: favourites, hidden, folders; rescan and the folders scanned", C::Pt(crate::ptools::PtCmd::List("manager"))),
    act("tools.list_modules", "Plug-in Modules...", M::Tools, None, "The plug-in modules the scan cache remembers: quarantine one, release it", C::Pt(crate::ptools::PtCmd::List("modules"))),
    act("tools.list_groups", "Groups...", M::Tools, None, "VCA groups: rename, remove, edit set, phase lock, new", C::Pt(crate::ptools::PtCmd::List("groups"))),
    act("tools.list_grooves", "Grooves...", M::Tools, None, "The groove pool: rename, remove, new", C::Pt(crate::ptools::PtCmd::List("grooves"))),
    act("tools.list_release", "Mastering Release...", M::Tools, None, "The mastering release: the songs in order with their processing, fades and gap", C::Pt(crate::ptools::PtCmd::List("release"))),
    act("tools.list_report", "Mastering Report...", M::Tools, None, "The last auto-mastering run's candidates, measured", C::Pt(crate::ptools::PtCmd::List("report"))),
    act("tools.list_safestart", "Safe Start...", M::Tools, None, "What safe start skipped after a crash; acknowledge, skip or load plug-ins next start, clear", C::Pt(crate::ptools::PtCmd::List("safestart"))),
    act("tools.list_locked_tracks", "Locked Tracks...", M::Tools, None, "The tracks locked against editing: unlock one", C::Pt(crate::ptools::PtCmd::List("locked_tracks"))),
    act("tools.list_locked_clips", "Locked Clips...", M::Tools, None, "The clips locked against editing: unlock one", C::Pt(crate::ptools::PtCmd::List("locked_clips"))),
    act("tools.list_queue", "Render Queue...", M::Tools, None, "The render queue's jobs with their reports: cancel, report, queue a render, convert files", C::Pt(crate::ptools::PtCmd::List("queue"))),
    act("tools.list_tasks", "Background Tasks...", M::Tools, None, "Every background task (renders, scans, stems, mastering): cancel one", C::Pt(crate::ptools::PtCmd::List("tasks"))),
    act("tools.list_subprojects", "Subprojects...", M::Tools, None, "This project's subprojects: render one again, open its file, add one", C::Pt(crate::ptools::PtCmd::List("subprojects"))),
    act("tools.list_alternatives", "Alternatives...", M::Tools, None, "The project's alternatives: switch to one, remove one, keep the session as one", C::Pt(crate::ptools::PtCmd::List("alternatives"))),
    act("tools.list_snapshots", "Mixer Snapshots...", M::Tools, None, "The mixer snapshots: recall all or faders only, remove, store", C::Pt(crate::ptools::PtCmd::List("snapshots"))),
    act("tools.list_crash", "Crash Reports...", M::Tools, None, "The crash reporter's reports: keep or discard a waiting one; sending is refused (this build has no upload)", C::Pt(crate::ptools::PtCmd::List("crash"))),
    act("tools.list_livecode", "Live Code Schedule...", M::Tools, None, "The scripts the live-code clock evaluates on each bar or beat: unschedule one, schedule a script", C::Pt(crate::ptools::PtCmd::List("livecode"))),
    div(act("tools.view_options", "Project Options...", M::Tools, None, "Low-latency monitoring, pan law, automation switches, chase notes, preferred format, control room; the menu's forms", C::Pt(crate::ptools::PtCmd::Show(Some(crate::ptools::PtView::Options))))),
    act("tools.view_loudness", "Loudness and Mastering...", M::Tools, None, "The master's loudness drawn, the reference level, measure a file; auto-master with its candidates", C::Pt(crate::ptools::PtCmd::Show(Some(crate::ptools::PtView::Loudness)))),
    act("tools.view_masking", "Masking Report...", M::Tools, None, "Which frequency ranges the ticked channels fight over, and a proposed cut to apply", C::Pt(crate::ptools::PtCmd::Show(Some(crate::ptools::PtView::Masking)))),
    act("tools.view_hardware", "Hardware I/O and Surround...", M::Tools, None, "A channel's hardware output and insert, its speaker format, the surround panner and the downmix", C::Pt(crate::ptools::PtCmd::Show(Some(crate::ptools::PtView::Hardware)))),
    div(act("tools.order_mixer", "Order the Mixer by Tracks", M::Tools, None, "Put the mixer channels in the order of the tracks that use them (one undo step)", C::Pt(crate::ptools::PtCmd::Entry(12)))),
    act("tools.range_bounce_queued", "Bounce the Range to a New Track (Queued)", M::Tools, None, "Render the selected range in the background onto a new track (a render queue job)", C::Pt(crate::ptools::PtCmd::Entry(11))),
    // ---- W10: the shell (w10.rs) ----
    div(act("help.manual", "Manual", M::Help, None, "The product manual, browsable by section, with a find field (Enter: next, Shift+Enter: previous); its links and the commands it names open", C::W10(crate::w10::W10Cmd::ManualAt("intro")))),
    act("help.quickstart", "Quick Start Guides", M::Help, None, "The manual's six quick start guides, in the order most projects need them", C::W10(crate::w10::W10Cmd::ManualAt("quickstart"))),
    act("help.tours", "Guided Tours...", M::Help, None, "The engine's guided tours: each step on a card beside the control it is about", C::Preview(crate::previews::PvCmd::Tours)),
    act("help.reference", "Command Reference", M::Help, None, "Every engine command in groups, with its description and arguments (the Commands panel)", C::Surface(crate::surface_ui::SurfaceCmd::Show(DockTab::Commands))),
    act("help.whats_this", "What's This?", M::Help, None, "Click a control to see what it is, the command it runs and its shortcut (Shift+F1)", C::W10(crate::w10::W10Cmd::WhatsThis(true))),
    act("help.for_this", "Help for This", M::Help, None, "What the control with the keyboard focus is, the command it runs and its shortcut, above the manual at its section (F1)", C::W10(crate::w10::W10Cmd::HelpFor(None))),
    act("help.access_report", "Report an Accessibility Blocker", M::Help, None, "The manual's Access section: the accessibility blocker form and the screen-reader setup", C::W10(crate::w10::W10Cmd::ManualAt("access"))),
    div(act("view.arrange", "Arrange View", M::View, ctrl('1'), "The arranger in the centre with the browser and the inspector", C::W10(crate::w10::W10Cmd::SetView(crate::w10::View::Arrange)))),
    act("view.mix", "Mix View", M::View, ctrl('2'), "The mixer in the dock; the side panels give way unless pinned", C::W10(crate::w10::W10Cmd::SetView(crate::w10::View::Mix))),
    act("view.edit", "Edit View", M::View, ctrl('3'), "The piano roll in the dock; the side panels give way unless pinned", C::W10(crate::w10::W10Cmd::SetView(crate::w10::View::Edit))),
    act("view.float", "Float or Dock Panel", M::View, ctrl_shift('o'), "Float the dock's open panel over the window (drag its title bar to move it), or put it back", C::W10(crate::w10::W10Cmd::Float)),
    act("view.pin_browser", "Pin Browser", M::View, None, "Keep the browser open in every view", C::W10(crate::w10::W10Cmd::Pin(true))),
    act("view.pin_inspector", "Pin Inspector", M::View, None, "Keep the inspector open in every view", C::W10(crate::w10::W10Cmd::Pin(false))),
    act("view.smooth_scroll", "Smooth Scroll", M::View, None, "While playing, the arranger scrolls continuously with the play head instead of a page at a time (the engine's ui/smoothscroll)", C::W10(crate::w10::W10Cmd::UiKey(crate::w10::SMOOTH))),
    act("view.note_labels", "Note Labels in the Piano Roll", M::View, None, "Write each note's name on it in the piano roll (the engine's ui/printnotelabels)", C::W10(crate::w10::W10Cmd::UiKey(crate::w10::LABELS))),
    div(act("view.time_bars", "Show Bars|Beats", M::View, None, "Positions read as bar.beat.tick (transport.time_format)", C::W10(crate::w10::W10Cmd::TimeFormat("bars_beats")))),
    act("view.time_ticks", "Show Ticks", M::View, None, "Positions read as engine ticks (transport.time_format)", C::W10(crate::w10::W10Cmd::TimeFormat("ticks"))),
    act("view.time_clock", "Show Time (min:sec)", M::View, None, "Positions read as minutes and seconds (transport.time_format)", C::W10(crate::w10::W10Cmd::TimeFormat("time"))),
    div(act("window.track_manager", "Track Manager", M::Window, None, "Every track with its type, channel, CPU share, mute, solo and visibility; rename, move, hide, remove, Show All", C::W10(crate::w10::W10Cmd::Show(crate::w10::Tab::Tracks)))),
    act("window.large_clock", "Large Clock", M::Window, None, "The play position big enough to read across the room: bar.beat.tick and min:sec", C::W10(crate::w10::W10Cmd::Show(crate::w10::Tab::Clock))),
    act("window.tuner", "Tuner", M::Window, None, "The tuner (in the Harmony and Tuning panel)", C::Tools(crate::tools_ui::TCmd::Show(crate::tools_ui::Panel::Harmony))),
    act("window.keep_on_top", "Keep on Top", M::Window, None, "Keep the window above other programs' windows (where the window system allows it)", C::W10(crate::w10::W10Cmd::OnTop)),
    act("nav.tool_menu", "Tool Menu at Pointer", M::Navigate, None, "The arranger's and the note editor's tools in a menu at the pointer", C::W10(crate::w10::W10Cmd::ToolMenu)),
    act("window.library", "Library Browser", M::Window, None, "The engine's library by source and folder: tags, categories, collections, history, similar sounds, Send to, and the instrument plug-ins with favourites and folders", C::W10(crate::w10::W10Cmd::Show(crate::w10::Tab::Library))),
    act("window.tools", "Tools", M::Window, None, "Every tool that opens in a panel of its own (the footer's Tools button)", C::W10(crate::w10::W10Cmd::More(crate::w10_more::MoreCmd::ToolsMenu))),
    act("window.crosshair", "Crosshair Cursor", M::Window, None, "A vertical and a horizontal guide through the pointer across the arranger (the engine's view.crosshair)", C::W10(crate::w10::W10Cmd::More(crate::w10_more::MoreCmd::Crosshair))),
    // ---- W16 (wave 4): the project notes (notes.rs) and the item lists (w16.rs) ----
    act("file.project_notes", "Project Notes", M::File, None, "The free text the project carries: read, edited and saved into the project (one undo step)", C::W16(crate::w16::W16Cmd::Show(crate::w16::Tab::Notes))),
    div(act("window.item_list", "Item List", M::Window, ctrl_shift('b'), "The items of the canvas in use as an editable table: the open clip's notes while the piano roll shows, else the arrangement's clips. Again closes it", C::W16(crate::w16::W16Cmd::List(None)))),
    act("window.item_list_clips", "Item List: Clips", M::Window, None, "The arrangement's clips as a table: start and length typed or stepped, Insert, Delete, the selection shared with the arranger", C::W16(crate::w16::W16Cmd::List(Some(crate::item_list::Surface::Clips)))),
    act("window.item_list_notes", "Item List: Notes", M::Window, None, "The open clip's notes as a table: start, pitch, length and velocity typed or stepped, Insert, Delete, the selection shared with the piano roll", C::W16(crate::w16::W16Cmd::List(Some(crate::item_list::Surface::Notes)))),
    act("window.item_list_controller", "Item List: Controller Points", M::Window, None, "The piano roll's controller lane as a table: each point's position and value typed or stepped, Insert, Delete; one engine step for the whole lane", C::W16(crate::w16::W16Cmd::List(Some(crate::item_list::Surface::Controller)))),
    act("window.item_list_automation", "Item List: Automation Points", M::Window, None, "The shown automation lane's points as a table: position and value (a share of the parameter's range) typed or stepped, the stored value beside it", C::W16(crate::w16::W16Cmd::List(Some(crate::item_list::Surface::Automation)))),
    act("window.item_list_comp", "Item List: Comp Segments", M::Window, None, "The take lanes' comp as a table: each segment's start, end and lane typed or stepped; Insert splits a segment, Delete gives it to its neighbour's lane", C::W16(crate::w16::W16Cmd::List(Some(crate::item_list::Surface::Comp)))),
    act("window.phase_scope", "Phase Scope", M::Window, None, "The stereo picture and phase correlation of the selected strip's channel (the master when none is selected)", C::Preview(crate::previews::PvCmd::Scope(None))),
    act("help.appearance", "Appearance...", M::Help, None, "The look the engine keeps for the interface: palette, workspace (standard or touch), interface zoom, accessible mode", C::W16(crate::w16::W16Cmd::Ws(crate::ws::WsCmd::Open("look")))),
    act("window.layouts_engine", "Window Layouts", M::Window, None, "The engine's layout library: the saved layouts (apply, replace, remove) and the layout the project remembers", C::W16(crate::w16::W16Cmd::Ws(crate::ws::WsCmd::Open("layouts")))),
    act("window.key_maps", "Key Maps", M::Window, None, "The shipped keyboard maps (accessibility, Ableton Live, FL Studio, Logic Pro) and a key that loads a plug-in", C::W16(crate::w16::W16Cmd::Ws(crate::ws::WsCmd::Open("keys")))),
    act("window.controller_scripts", "Controller Scripts", M::Window, None, "Lua control-surface scripts on MIDI ports: start one, see what each running script received and sent, stop it", C::W16(crate::w16::W16Cmd::Ws(crate::ws::WsCmd::Open("scripts")))),
    act("window.launcher_tools", "Launcher: Sub-scenes and Playlist", M::Window, None, "The launcher's sub-scenes, scene playlist, cell gestures (launch group, jump, release), recording state and Clear Session", C::W16(crate::w16::W16Cmd::Ws(crate::ws::WsCmd::Open("launcher")))),
    act("file.other_projects", "Other Projects", M::File, None, "Switch to the last or a recent project (keeping this one as the reference if wanted) and copy or paste tracks between projects", C::W16(crate::w16::W16Cmd::Ws(crate::ws::WsCmd::Open("projects")))),
    act("window.sync_engine", "Link Audio, Quantum and Engine Facts", M::Window, None, "The link audio stream between instances, the Link quantum, and this engine's version, id families and file conventions", C::W16(crate::w16::W16Cmd::Ws(crate::ws::WsCmd::Open("sync")))),
    act("window.item_list_xy", "Item List: XY Pad Axes", M::Window, None, "The XY pad's two axes as a table: each macro's value typed or stepped a hundredth", C::W16(crate::w16::W16Cmd::List(Some(crate::item_list::Surface::Xy)))),
];

/// Why the loop controls do nothing on an engine that cannot report its loop.
pub const NO_LOOP: &str = "This engine reports no loop (it has no transport.loop_get), so the loop cannot be shown or set";

pub fn action(id: &str) -> Option<&'static Action> {
    ACTIONS.iter().find(|a| a.id == id)
}

pub fn menu_title(m: MenuId) -> &'static str {
    match m {
        M::File => "File",
        M::Edit => "Edit",
        M::View => "View",
        M::Transport => "Transport",
        M::Engine => "Engine",
        M::Help => "Help",
        M::Window => "Window",
        M::Snap => "Edit > Grid",
        M::Notes => "Notes",
        M::Clip => "Clip",
        M::Track => "Track",
        M::Navigate => "Navigate",
        M::Range => "Range",
        M::Launcher => "Launcher",
        M::Record => "Record",
        M::Tools => "Tools",
    }
}

/// The action a key event runs under the DEFAULT bindings (tests). The running app asks Rune's key
/// map, which adds the person's changes: `KeyMap::action_for` (W6).
#[cfg_attr(not(test), allow(dead_code))]
pub fn action_for_key(ev: &KeyEvent) -> Option<&'static Action> {
    ACTIONS.iter().find(|a| a.chord.is_some_and(|c| c.matches(ev)))
}

/// Parse one line of a command script: an id, then its arguments.
/// `transport.set_tempo 120`, `clip.move 104 7680 1`, `mixer.set_volume 3 -9.5`.
pub fn parse(line: &str) -> Result<Command, String> {
    let line = line.trim();
    let (id, rest) = line.split_once(char::is_whitespace).unwrap_or((line, ""));
    let args: Vec<&str> = rest.split_whitespace().collect();
    let n = |i: usize| -> Result<i64, String> {
        args.get(i).ok_or(format!("{id}: missing argument {}", i + 1))?.parse::<i64>().map_err(|e| format!("{id}: {e}"))
    };
    let s = |i: usize| -> Result<String, String> { args.get(i).map(|a| a.to_string()).ok_or(format!("{id}: missing argument {}", i + 1)) };
    let f = |i: usize| -> Result<f32, String> {
        args.get(i).ok_or(format!("{id}: missing argument {}", i + 1))?.parse::<f32>().map_err(|e| format!("{id}: {e}"))
    };
    Ok(match id {
        "transport.play" => C::Play,
        "file.quit" => C::Quit,
        "file.open" if !rest.trim().is_empty() => C::OpenPath(rest.trim().to_string()),
        "file.save_as" if !rest.trim().is_empty() => C::SaveAsPath(rest.trim().to_string()),
        "file.open_recent" => C::OpenRecent(n(0)?.max(0) as usize),
        "file.recover" => C::OpenRecovery,
        "dialog.ok" => C::DialogOk,
        "dialog.discard" => C::DialogDiscard,
        "dialog.cancel" => C::DialogCancel,
        "menu.open" => C::OpenMenu(match rest.trim() {
            "file" => MenuId::File,
            "edit" => MenuId::Edit,
            "notes" => MenuId::Notes,
            "launcher" => MenuId::Launcher,
            "view" => MenuId::View,
            "transport" => MenuId::Transport,
            "engine" => MenuId::Engine,
            "help" => MenuId::Help,
            "window" => MenuId::Window,
            "clip" => MenuId::Clip,
            "track" => MenuId::Track,
            "navigate" => MenuId::Navigate,
            "range" => MenuId::Range,
            "record" => MenuId::Record,
            "tools" => MenuId::Tools,
            m => return Err(format!("menu.open: no menu '{m}'")),
        }),
        "exit.save" => C::ExitSave,
        "exit.save_as" => C::ExitSaveAs(rest.trim().to_string()),
        "exit.discard" => C::ExitDiscard,
        "exit.cancel" => C::ExitCancel,
        "engine.reconnect" => C::EngineReconnect,
        "engine.restart" => C::EngineRestart,
        "transport.stop" => C::Stop,
        "transport.seek" => C::Seek(n(0)?),
        "transport.loop_set" => C::SetLoop { start: n(0)?, end: n(1)? },
        "transport.set_tempo" => C::SetTempo(f(0)?),
        "select.clip" => C::SelectClip(n(0)? as u32, false),
        "select.track" => C::SelectTrack(n(0)? as u32),
        "clip.move" => C::MoveClip { id: n(0)? as u32, start: n(1)?, track: n(2)? as u32 },
        "clip.resize" => C::ResizeClip { id: n(0)? as u32, len: n(1)? },
        "clip.set_gain" => C::SetClipGain(n(0)? as u32, f(1)?),
        "clip.rename" => C::Rename(rest.to_string()),
        "clip.add" => C::AddItem { item: n(0)? as usize, track: Some(n(1)? as u32), tick: n(2)? },
        "mixer.set_volume" => C::SetVolume(n(0)? as u32, f(1)?),
        "mixer.set_pan" => C::SetPan(n(0)? as u32, f(1)?),
        "track.set_mute" => C::SetMute(n(0)? as u32, n(1)? != 0),
        "track.set_solo" => C::SetSolo(n(0)? as u32, n(1)? != 0),
        "note.add" => C::AddNote { clip: n(0)? as u32, start: n(1)?, len: n(2)?, pitch: n(3)? as u8, vel: n(4)? as u8 },
        "note.remove" => C::RemoveNote { clip: n(0)? as u32, note: n(1)? as u32 },
        "note.velocity_set" => C::SetVelocity { clip: n(0)? as u32, note: n(1)? as u32, vel: n(2)? as u8 },
        // note.edit NOTE START LEN PITCH VEL (UI ticks; `-` keeps a field)
        "note.edit" => {
            let o = |i: usize| -> Result<Option<i64>, String> { if args.get(i) == Some(&"-") { Ok(None) } else { n(i).map(Some) } };
            C::EditNote { note: n(0)? as u32, start: o(1)?, len: o(2)?, pitch: o(3)?.map(|v| v.clamp(0, 255) as u8), vel: o(4)?.map(|v| v.clamp(0, 255) as u8) }
        }
        "note.select" => C::SelectNote(n(0)? as u32, args.get(1) == Some(&"add")),
        "window.note_editor_set" => C::OpenPianoRoll(n(0)? as u32),
        "browser.search" => C::LibSearch(rest.trim().to_string()),
        "mixer.own_channel" => C::OwnChannel(n(0)? as u32),
        // record.arm TRACK [0|1], record.monitor TRACK off|auto|in
        "record.arm" => C::Record(crate::record_model::RecordOp::Arm { track: n(0)? as u32, on: args.get(1) != Some(&"0") }),
        "record.monitor" => C::Record(crate::record_model::RecordOp::Monitor { track: n(0)? as u32, mode: crate::record_model::Monitor::parse(&s(1)?).ok_or(format!("{id}: off, auto or in"))? }),
        "mixer.remove_channel" => C::RemoveChannel(n(0)? as u32),
        "track.set_mixer_channel" => C::RouteTrack { track: n(0)? as u32, channel: args.get(1).ok_or(format!("{id}: missing argument 2"))?.to_string() },
        "plugin.load" => C::InsertEffect { target: s(0)?, device: s(1)? },
        "plugin.unload" => C::RemoveEffect { target: s(0)?, plugin: s(1)? },
        "plugin.bypass" => C::BypassEffect { target: s(0)?, plugin: s(1)?, bypass: n(2)? != 0 },
        "plugin.move" => C::MoveEffect { target: s(0)?, plugin: s(1)?, position: n(2)?.max(0) as usize },
        "plugin.show" => C::ShowDevice(Some((s(0)?, s(1)?))),
        "plugin.param_set" => C::SetParam { target: s(0)?, plugin: s(1)?, index: n(2)?, value: f(3)? as f64 },
        "browser.kind" => C::LibKind(match rest.trim() {
            "instruments" => Some(crate::library::LibKind::Instrument),
            "audio" => Some(crate::library::LibKind::Audio),
            "midi" => Some(crate::library::LibKind::Midi),
            "presets" => Some(crate::library::LibKind::Preset),
            _ => None,
        }),
        id if id.starts_with("render.") => C::Export(crate::export::parse(id, rest)?),
        id if id.starts_with("prefs.") && crate::prefs_cmd::parse(id, rest).is_ok() => C::Prefs(crate::prefs_cmd::parse(id, rest)?),
        id if id.starts_with("surface.") => C::Surface(crate::surface_ui::parse(id, rest)?),
        id if id.starts_with("desk.") => C::Desk(crate::desk::parse(id, rest)?),
        id if id.starts_with("proj.") => C::Proj(crate::proj::parse(id, rest)?),
        id if id.starts_with("pt.") => C::Pt(crate::ptools::parse(id, rest)?),
        id if id.starts_with("studio.") => crate::studio::parse(id, rest)?,
        id if crate::w16::parse(id, rest.trim()).is_some() => crate::w16::parse(id, rest.trim()).unwrap_or_else(|| Err(String::new()))?,
        id if crate::w10::parse(id, rest.trim()).is_some() => crate::w10::parse(id, rest.trim()).unwrap_or_else(|| Err(String::new()))?,
        id if crate::w7_ui::parse(id, rest).is_some() => crate::w7_ui::parse(id, rest).unwrap_or_else(|| Err(String::new()))?,
        id if crate::tools_panels::parse(id, rest).is_some() => C::Tools(crate::tools_panels::parse(id, rest).unwrap_or_else(|| Err(String::new()))?),
        id if id.starts_with("editor.") || id.starts_with("param.") => C::Plugin(crate::plugins::parse(id, rest)?),
        _ => match crate::arrange_cmd::parse(id, rest) {
            Some(r) => C::Arr(r?),
            None => action(id).map(|a| a.command.clone()).ok_or(format!("unknown command: {id}"))?,
        },
    })
}

impl App {
    /// Run a script: one command a line; blank lines and `#` comments are skipped.
    pub fn run_script(&mut self, text: &str) -> Result<usize, String> {
        let mut ran = 0;
        for (i, line) in text.lines().enumerate() {
            let line = line.trim();
            if line.is_empty() || line.starts_with('#') {
                continue;
            }
            let c = parse(line).map_err(|e| format!("line {}: {e}", i + 1))?;
            self.run(c);
            ran += 1;
        }
        Ok(ran)
    }

    pub fn run(&mut self, command: Command) {
        match command {
            C::TogglePlay => {
                let c = if self.playing() { C::Stop } else { C::Play };
                self.run(c);
            }
            C::Play => {
                if self.position() >= self.project.length {
                    self.engine.send(EngineCommand::Seek(0));
                }
                self.engine.send(EngineCommand::Play);
            }
            C::Stop => self.engine.send(EngineCommand::Stop),
            C::Rewind => {
                self.engine.send(EngineCommand::Seek(0));
                self.set_scroll(0.0);
            }
            C::Seek(t) => {
                let end = self.project.length.max(self.project.loop_region.map_or(0, |l| l.end));
                self.engine.send(EngineCommand::Seek(t.clamp(0, end)));
            }
            C::SeekBars(n) => {
                let to = snap_floor(self.position(), BAR) + n * BAR;
                self.run(C::Seek(to.max(0)));
            }
            C::SetTempo(bpm) => {
                // Validated, never silently rounded: the engine takes whole BPM (TempoRule).
                let rule = self.engine.tempo_rule();
                match rule.parse(&bpm.to_string()) {
                    Ok(v) => self.edit("Change tempo", |p| p.tempo = v),
                    Err(e) => self.status = e,
                }
            }
            C::NudgeTempo(d) => match self.engine.tempo_rule().step(self.project.tempo, d) {
                Some(t) => self.run(C::SetTempo(t)),
                None => self.status = format!("The tempo is already at the {} of its range", if d > 0.0 { "top" } else { "bottom" }),
            },
            C::ToggleLoop => match self.project.loop_region {
                Some(l) => self.edit(if l.enabled { "Loop off" } else { "Loop on" }, |p| p.loop_region = Some(LoopRegion { enabled: !l.enabled, ..l })),
                None => self.status = NO_LOOP.into(),
            },
            C::SetLoop { start, end } => match self.project.loop_region {
                None => self.status = NO_LOOP.into(),
                Some(_) if start < 0 || end <= start => {
                    self.status = format!("The loop was not changed: its end ({}) must be after its start ({})", bar_beat(end), bar_beat(start));
                }
                Some(l) => self.edit("Set loop", |p| p.loop_region = Some(LoopRegion { start, end, ..l })),
            },
            C::ToggleMetronome => {
                let on = self.engine.snapshot().metronome.unwrap_or(false);
                self.engine.send(EngineCommand::Metronome(!on));
            }
            C::Undo => self.undo(),
            C::Redo => self.redo(),
            C::SelectClip(id, additive) => {
                if self.project.clip(id).is_some() { self.select_clip(id, additive); }
            }
            C::SelectTrack(id) => {
                if self.project.track(id).is_some() { self.select_track(id); }
            }
            C::SelectAll => {
                if self.notes_active() {
                    self.pr_active = true;
                    self.sel_notes = self.pr_notes().iter().map(|n| n.id).collect();
                } else {
                    self.sel_notes.clear();
                    self.sel = Selection::Clips(self.project.clips.iter().map(|c| c.id).collect());
                    self.sync_name_edit(false);
                }
            }
            C::Deselect => self.clear_selection(),
            C::MoveClip { id, start, track } => {
                let trim = !self.engine.owns_overlap();
                match self.project.clip(id).map(|c| (c.is_midi(), self.project.accepts(track, c.is_midi()))) {
                    Some((_, true)) => self.edit("Move clip", |p| {
                        if let Some(c) = p.clip_mut(id) {
                            c.start = start.max(0);
                            c.track = track;
                        }
                        if trim { p.trim_under(&[id]); }
                    }),
                    Some((midi, false)) => {
                        let to = self.project.track(track).map_or("that track".to_string(), |t| format!("\"{}\"", t.name));
                        self.status = format!("The clip was not moved: {to} is not {} track (a clip moves only between tracks of its own type)", if midi { "an instrument" } else { "an audio" });
                    }
                    None => {}
                }
            }
            C::ResizeClip { id, len } => {
                let trim = !self.engine.owns_overlap();
                self.edit("Resize clip", |p| {
                    if let Some(c) = p.clip_mut(id) { c.len = len.max(TPB / 4); }
                    if trim { p.trim_under(&[id]); }
                })
            }
            C::MoveClipLane(dir) if self.notes_active() => self.transpose_notes(-dir * 12),
            C::MoveClipLane(dir) => self.move_selection_lane(dir),
            C::SelectNote(id, add) => self.select_note(id, add),
            C::Transpose(d) if self.notes_active() => self.transpose_notes(d),
            C::Transpose(_) => self.status = "Up and Down transpose the selected notes in the piano roll".into(),
            C::NudgeFine(d) if self.notes_active() => self.nudge_notes_fine(d),
            C::NudgeFine(d) => {
                let ids = self.sel.clips().to_vec();
                self.edit("Nudge clips", |p| {
                    if ids.iter().filter_map(|id| p.clip(*id)).all(|c| c.start + d * ENGINE_TICK >= 0) {
                        for id in &ids {
                            if let Some(c) = p.clip_mut(*id) { c.start += d * ENGINE_TICK; }
                        }
                    }
                });
            }
            C::ResizeSelection(steps) if self.notes_active() => self.resize_notes_step(steps),
            C::ResizeSelection(steps) => {
                let ends: Vec<(ClipId, i64)> = self.sel.clips().iter().filter_map(|id| self.project.clip(*id)).map(|c| (c.id, self.grid_step(c.end(), steps) - c.start)).collect();
                let trim = !self.engine.owns_overlap();
                self.edit("Resize clips", |p| {
                    for (id, len) in &ends {
                        if let Some(c) = p.clip_mut(*id) { c.len = (*len).max(TPB / 4); }
                    }
                    if trim { p.trim_under(&ends.iter().map(|e| e.0).collect::<Vec<_>>()); }
                });
            }
            C::NudgeVelocity(d) => self.nudge_velocity(d),
            C::EditNote { note, start, len, pitch, vel } => self.edit_note(note, start, len, pitch, vel),
            C::Quantize => self.quantize_notes(),
            // W2: with no piano-roll selection, the clipboard keys copy, cut and paste clips.
            C::CopyNotes if !self.notes_active() && !self.sel.clips().is_empty() => self.run_arrange(crate::arrange_cmd::ArrCmd::CopyClips),
            C::CutNotes if !self.notes_active() && !self.sel.clips().is_empty() => self.run_arrange(crate::arrange_cmd::ArrCmd::CutClips),
            C::PasteNotes if !self.notes_active() && self.arr.copied.is_some() => self.run_arrange(crate::arrange_cmd::ArrCmd::PasteClips),
            C::CopyNotes => {
                self.copy_notes();
            }
            C::CutNotes => self.cut_notes(),
            C::PasteNotes => self.paste_notes(),
            C::InsertNote => self.insert_note(),
            C::AuditionNote => self.audition_note(),
            C::NudgeSelection(steps) => {
                if self.notes_active() {
                    self.nudge_notes(steps);
                } else {
                    // One grid rule everywhere: the lead clip lands on the next grid line in that
                    // direction (as a drag and the inspector's steppers land), the others keep
                    // their offsets from it.
                    let ids = self.sel.clips().to_vec();
                    let Some(lead) = ids.first().and_then(|id| self.project.clip(*id)).map(|c| c.start) else { return };
                    let d = self.grid_step(lead, steps) - lead;
                    let trim = !self.engine.owns_overlap();
                    self.edit("Nudge clips", |p| {
                        if ids.iter().filter_map(|id| p.clip(*id)).all(|c| c.start + d >= 0) {
                            for id in &ids {
                                if let Some(c) = p.clip_mut(*id) { c.start += d; }
                            }
                            if trim { p.trim_under(&ids); }
                        }
                    });
                }
            }
            C::DuplicateSelection => self.duplicate(),
            C::DeleteSelection => {
                if self.notes_active() {
                    let (clip, ids) = (self.pr_clip, std::mem::take(&mut self.sel_notes));
                    self.edit("Delete notes", |p| {
                        if let Some(notes) = clip.and_then(|id| p.clip_mut(id)).and_then(|c| c.notes_mut()) {
                            notes.retain(|n| !ids.contains(&n.id));
                        }
                    });
                } else {
                    let ids = self.sel.clips().to_vec();
                    if !ids.is_empty() {
                        self.edit("Delete clips", |p| p.clips.retain(|c| !ids.contains(&c.id)));
                    }
                }
            }
            C::SplitAtPlayhead => {
                let (at, ids) = (self.position(), self.sel.clips().to_vec());
                let cut: Vec<ClipId> = ids.iter().copied().filter(|id| self.project.clip(*id).is_some_and(|c| c.start < at && at < c.end())).collect();
                if cut.is_empty() {
                    self.status = if ids.is_empty() { "Select the clips to split first".into() } else { format!("Nothing was split: the playhead ({}) is not inside a selected clip", bar_beat(at)) };
                    return;
                }
                if self.engine.owns_overlap() {
                    // The engine's own split: it names the right halves; the selection follows them.
                    let parts: Vec<(ClipId, u32)> = cut.iter().map(|id| (*id, self.project.fresh_id())).collect();
                    match self.engine.intent(&self.project, &crate::engine::Intent::Split { parts, at }) {
                        Some(Ok(())) => {
                            self.record_engine_step("Split clips");
                            self.status = format!("Split {} clip{} at {}", cut.len(), if cut.len() == 1 { "" } else { "s" }, bar_beat(at));
                        }
                        Some(Err(e)) => self.status = format!("Nothing was split: {e}"),
                        None => {}
                    }
                    return;
                }
                self.edit("Split clips", |p| {
                    for id in ids {
                        let Some(c) = p.clip(id).filter(|c| c.start < at && at < c.end()).cloned() else { continue };
                        let new_id = p.fresh_id();
                        let mut tail = c.clone();
                        tail.id = new_id;
                        tail.start = at;
                        tail.len = c.end() - at;
                        let cut = at - c.start;
                        match &mut tail.kind {
                            ClipKind::Audio { offset, .. } => *offset += cut,
                            ClipKind::Midi { notes } => {
                                notes.retain(|n| n.start >= cut);
                                notes.iter_mut().for_each(|n| n.start -= cut);
                                let mut next = p.next_id;
                                notes.iter_mut().for_each(|n| { next += 1; n.id = next; });
                                p.next_id = next;
                            }
                            ClipKind::Other { .. } => {}
                        }
                        if let Some(head) = p.clip_mut(id) {
                            head.len = cut;
                            if let Some(notes) = head.notes_mut() { notes.retain(|n| n.start < cut); }
                        }
                        p.clips.push(tail);
                    }
                });
            }
            C::ToggleClipMute => {
                let ids = self.sel.clips().to_vec();
                self.edit("Mute clips", |p| {
                    let all = ids.iter().filter_map(|id| p.clip(*id)).all(|c| c.muted);
                    for id in &ids {
                        if let Some(c) = p.clip_mut(*id) { c.muted = !all; }
                    }
                });
            }
            C::SetClipGain(id, db) => self.edit("Change clip gain", |p| {
                if let Some(c) = p.clip_mut(id) { c.gain_db = db.clamp(-24.0, 12.0); }
            }),
            C::Rename(name) => {
                let name = name.trim().to_string();
                if name.is_empty() { return; }
                match self.sel.clone() {
                    Selection::Track(t) => self.edit("Rename track", |p| {
                        if let Some(t) = p.track_mut(t) { t.name = name; }
                    }),
                    Selection::Clips(v) if v.len() == 1 => self.edit("Rename clip", |p| {
                        if let Some(c) = p.clip_mut(v[0]) { c.name = name; }
                    }),
                    _ => {}
                }
            }
            C::AddSelectedItem if self.lib_on() => self.run(C::LibAddSelected),
            C::AddItem { .. } | C::AddSelectedItem if self.engine.link_status().is_some() => {
                self.status = "The demo library is not on the engine: its sounds are made up. The engine's library is in the browser".into();
            }
            C::LibQuery => {
                self.lib_filter.text = self.search.text.clone();
                let f = self.lib_filter.clone();
                self.engine.library_query(&f);
            }
            C::LibSearch(text) => {
                self.search = rune::TextEdit::new(text);
                self.run(C::LibQuery);
            }
            C::LibKind(k) => {
                self.lib_filter.kind = k;
                self.run(C::LibQuery);
            }
            C::LibTag(tag) => {
                self.lib_filter.tag = tag;
                self.run(C::LibQuery);
            }
            C::LibRoot(r) => {
                self.lib_filter.root = r;
                self.run(C::LibQuery);
            }
            C::LibReset => {
                self.search = rune::TextEdit::new("");
                self.lib_filter = Default::default();
                self.run(C::LibQuery);
            }
            C::LibMore => self.engine.library_more(),
            C::LibAdd { key, track, tick } => self.add_lib_item(&key, track, tick),
            C::LibAddSelected => {
                let Some(key) = self.lib_sel.clone() else {
                    self.status = "Highlight an item in the browser first".into();
                    return;
                };
                let Some(item) = self.lib_item(&key).cloned() else { return };
                let track = self.focus_track().filter(|t| self.project.track(*t).is_some_and(|tr| item.accepts(Some(tr.kind)).is_ok()));
                let tick = snap_floor(self.position(), self.grid(false));
                self.add_lib_item(&key, track, tick);
            }
            C::LibPreview => {
                let Some(item) = self.lib_sel.clone().and_then(|k| self.lib_item(&k).cloned()) else { return };
                match (&item.path, item.kind) {
                    (Some(p), crate::library::LibKind::Audio) if item.problem.is_none() => {
                        self.engine.library_preview(Some(p));
                        self.status = format!("Preview of {} asked of the engine (it plays on the engine's audio device)", item.name);
                    }
                    _ => self.status = format!("Preview is not available for {}: the engine previews audio files only", item.name),
                }
            }
            C::LibStopPreview => self.engine.library_preview(None),
            C::AddItem { item, track, tick } => self.add_item(item, track, tick),
            C::AddSelectedItem => {
                let Some(item) = self.browse_sel else { return };
                let midi = demo::LIBRARY[item].kind == ItemKind::Midi;
                let track = self.focus_track().filter(|t| self.project.accepts(*t, midi));
                let tick = snap_floor(self.position(), self.grid(false));
                self.add_item(item, track, tick);
            }
            C::NewMidiClip { track, tick } => {
                if !self.project.accepts(track, true) { return; }
                let mut made = None;
                let trim = !self.engine.owns_overlap();
                self.edit("New clip", |p| {
                    let id = p.fresh_id();
                    p.clips.push(Clip { id, track, start: tick, len: BAR, name: "New clip".into(), gain_db: 0.0, muted: false, kind: ClipKind::Midi { notes: Vec::new() } });
                    if trim { p.trim_under(&[id]); }
                    made = Some(id);
                });
                if let Some(id) = made {
                    self.select_clip(id, false);
                    self.run(C::OpenPianoRoll(id));
                }
            }
            C::SetVolume(id, db) => self.edit("Change volume", |p| {
                if let Some(t) = p.track_mut(id) { t.volume_db = db.clamp(-60.0, 6.0); }
            }),
            C::SetPan(id, pan) => self.edit("Change pan", |p| {
                if let Some(t) = p.track_mut(id) { t.pan = pan.clamp(-1.0, 1.0); }
            }),
            C::SetMute(id, on) => self.edit(if on { "Mute track" } else { "Unmute track" }, |p| {
                if let Some(t) = p.track_mut(id) { t.mute = on; }
            }),
            C::SetSolo(id, on) => self.edit(if on { "Solo track" } else { "Unsolo track" }, |p| {
                if let Some(t) = p.track_mut(id) { t.solo = on; }
            }),
            C::ToggleMute => {
                if let Some(t) = self.focus_track().and_then(|t| self.project.track(t)) {
                    let c = C::SetMute(t.id, !t.mute);
                    self.run(c);
                } else {
                    self.status = "Select a track to mute it".into();
                }
            }
            C::ToggleSolo => {
                if let Some(t) = self.focus_track().and_then(|t| self.project.track(t)) {
                    let c = C::SetSolo(t.id, !t.solo);
                    self.run(c);
                } else {
                    self.status = "Select a track to solo it".into();
                }
            }
            C::SetTrackColor(id, color) => self.edit("Change track colour", |p| {
                if let Some(t) = p.track_mut(id) { t.color = color; }
            }),
            C::OwnChannel(_) | C::AddChannel | C::RemoveChannel(_) | C::RouteTrack { .. } | C::RouteTrackStep(..) | C::ClearClips
            | C::InsertEffect { .. } | C::RemoveEffect { .. } | C::BypassEffect { .. } | C::MoveEffect { .. } | C::SetParam { .. }
            | C::EffectPicker(_) | C::ShowDevice(_) => self.run_mixer(command),
            C::OpenPianoRoll(id) => {
                let Some(c) = self.project.clip(id).filter(|c| c.is_midi()) else {
                    self.status = "The piano roll edits MIDI clips. Audio clips have no notes".into();
                    return;
                };
                // Centre the clip's notes vertically; an empty clip opens around middle C.
                let (lo, hi) = c.notes().iter().fold((127u8, 0u8), |(lo, hi), n| (lo.min(n.pitch), hi.max(n.pitch)));
                let mid = if lo > hi { 60.0 } else { (lo as f32 + hi as f32) / 2.0 };
                self.pr_set_scroll_y((PITCH_HI as f32 - mid) * self.row_h() - 70.0);
                if self.pr_clip != Some(id) {
                    self.sel_notes.clear();
                    self.pr_scroll = 0.0;
                }
                self.pr_clip = Some(id);
                self.pr_active = true;
                self.show_dock = true;
                self.dock_tab = DockTab::PianoRoll;
            }
            C::AddNote { clip, start, len, pitch, vel } => {
                self.edit("Add note", |p| {
                    let id = p.fresh_id();
                    if let Some(notes) = p.clip_mut(clip).and_then(|c| c.notes_mut()) {
                        notes.push(Note { id, start: start.max(0), len: len.max(ENGINE_TICK), pitch: pitch.clamp(PITCH_LO, PITCH_HI), vel: vel.clamp(1, 127) });
                    }
                });
            }
            C::RemoveNote { clip, note } => {
                self.sel_notes.retain(|n| *n != note);
                self.edit("Delete note", |p| {
                    if let Some(notes) = p.clip_mut(clip).and_then(|c| c.notes_mut()) { notes.retain(|n| n.id != note); }
                });
            }
            C::SetVelocity { clip, note, vel } => self.edit("Change velocity", |p| {
                if let Some(n) = p.clip_mut(clip).and_then(|c| c.notes_mut()).and_then(|ns| ns.iter_mut().find(|n| n.id == note)) {
                    n.vel = vel.clamp(1, 127);
                }
            }),
            C::ToggleSnap => {
                self.snap_on = !self.snap_on;
                self.status = if self.snap_on { format!("Snap on: {}", self.snap.label()) } else { "Snap off".into() };
            }
            C::SetSnap(s) => {
                self.snap = s;
                self.snap_on = true;
            }
            C::ToggleBrowser => self.show_browser = !self.show_browser,
            C::ToggleInspector => self.show_inspector = !self.show_inspector,
            C::ToggleDock => self.show_dock = !self.show_dock,
            C::ShowMixer => self.show_tab(DockTab::Mixer),
            C::ShowRecord => self.show_tab(DockTab::Record),
            C::Record(op) => self.record_op(op),
            C::ShowPianoRoll => {
                // Bring the selected MIDI clip along, so the key does what the eye expects.
                if let Some(id) = self.sel.clips().first().copied().filter(|id| self.project.clip(*id).is_some_and(|c| c.is_midi())) {
                    if self.pr_clip != Some(id) || !self.show_dock || self.dock_tab != DockTab::PianoRoll {
                        return self.run(C::OpenPianoRoll(id));
                    }
                }
                self.show_tab(DockTab::PianoRoll);
            }
            C::ZoomIn => self.zoom_about(1.25, self.lanes_width() / 2.0),
            C::ZoomOut => self.zoom_about(0.8, self.lanes_width() / 2.0),
            C::ZoomFit => self.zoom_fit(),
            C::SetDensity(d) => self.density = d,
            C::CycleTheme => {
                self.theme = match self.theme {
                    None => Some(false),
                    Some(false) => Some(true),
                    Some(true) => None,
                };
                // Rune's settings follow (W6): the cycle leaves high contrast for system, light, dark.
                self.prefs.rune.theme = match self.theme {
                    None => crate::prefs::ThemeChoice::System,
                    Some(false) => crate::prefs::ThemeChoice::Light,
                    Some(true) => crate::prefs::ThemeChoice::Dark,
                };
                let _ = self.prefs.persist();
                self.status = match self.theme {
                    None => "Theme: follow system",
                    Some(false) => "Theme: light",
                    Some(true) => "Theme: dark",
                }
                .into();
            }
            C::OpenPalette => {
                self.menu = None;
                self.context = None;
                let mut query = rune::TextEdit::new("");
                query.focused = true;
                self.palette = Some(Palette { query, picked: 0 });
                // The engine's commands join the palette's actions once read (W1).
                let _ = self.engine.surface_ask(crate::surface::SurfaceAsk::Catalog);
            }
            C::OpenMenu(m) => {
                self.context = None;
                self.menu = if self.menu == Some(m) { None } else { Some(m) };
            }
            C::CloseOverlays => {
                self.menu = None;
                self.context = None;
                self.palette = None;
                self.arr.band = None;
            }
            C::Quit => self.request_exit(),
            C::ExitSave => self.finish_exit(zene_link::ExitChoice::Save),
            C::ExitSaveAs(path) => self.finish_exit(zene_link::ExitChoice::SaveAs(path.into())),
            C::ExitDiscard => self.finish_exit(zene_link::ExitChoice::Discard),
            C::ExitCancel => self.finish_exit(zene_link::ExitChoice::Cancel),
            C::EngineReconnect => self.engine.reconnect(),
            C::NewProject | C::OpenProject | C::OpenPath(_) | C::OpenRecent(_) | C::SaveProject | C::SaveAs | C::SaveAsPath(_) | C::RevertToSaved
            | C::OpenRecovery | C::DiscardRecovery | C::DialogOk | C::DialogDiscard | C::DialogCancel => self.run_file(command),
            C::EngineRestart => self.engine.restart(),
            C::Export(c) => self.run_export(c),
            C::Plugin(c) => self.run_plugin(c),
            C::Surface(c) => self.run_surface(c),
            C::Desk(c) => self.run_desk(c),
            C::Arr(c) => self.run_arrange(c),
            C::Tools(c) => self.run_tool(c),
            C::Proj(c) => self.run_proj(c),
            C::Pt(c) => self.run_ptools(c),
            C::SaveAsV2 => self.run_file(command),
            C::Prefs(c) => self.run_prefs(c),
            C::Preview(c) => crate::previews::run(self, c),
            C::W7(c) => self.run_w7(c),
            C::Studio(c) => self.run_studio(c),
            C::W10(c) => self.run_w10(c),
            C::W16(c) => self.run_w16(c),
            C::Roll(c) => self.roll_cmd(c),
            C::ResetDemo if self.engine.link_status().is_some() => {
                self.status = "Reset Demo Project only applies to the demo; the engine's project was not changed".into();
            }
            C::ResetDemo => {
                let fresh = demo::project();
                self.edit("Reset demo project", |p| *p = fresh);
                self.clear_selection();
                self.engine.send(EngineCommand::Stop);
                self.engine.send(EngineCommand::Seek(0));
            }
        }
        self.ensure_meters();
    }

    pub fn show_tab(&mut self, tab: DockTab) {
        if self.show_dock && self.dock_tab == tab {
            self.show_dock = false;
        } else {
            self.show_dock = true;
            self.dock_tab = tab;
        }
    }

    /// The browser shows the engine's library, not the demo's.
    pub fn lib_on(&self) -> bool {
        self.engine.library().is_some()
    }
    pub fn lib_item(&self, key: &str) -> Option<&crate::library::LibItem> {
        self.engine.library()?.items.iter().find(|i| i.key == key)
    }

    /// Put an engine library item on the timeline (or a new track), as the engine's own command:
    /// one engine undo step; a refusal before sending marks the row and says why.
    fn add_lib_item(&mut self, key: &str, track: Option<TrackId>, tick: i64) {
        let Some(item) = self.lib_item(key).cloned() else { return };
        let lane = track.and_then(|t| self.project.track(t)).map(|t| t.kind);
        if let Err(e) = item.accepts(lane) {
            self.engine.library_fail(key, &e);
            self.status = format!("Nothing was added: {e}");
            return;
        }
        let local = self.project.fresh_id();
        match self.engine.intent(&self.project, &crate::engine::Intent::AddContent { item: item.clone(), track, tick, local }) {
            Some(Ok(())) => {
                self.record_engine_step(match item.kind {
                    crate::library::LibKind::Instrument | crate::library::LibKind::Preset => "Add instrument track",
                    _ => "Add clip from browser",
                });
                if track.is_some() && matches!(item.kind, crate::library::LibKind::Audio | crate::library::LibKind::Midi) {
                    self.sel = Selection::Clips(vec![local]);
                    self.sync_name_edit(false);
                }
                self.status = format!("Adding {} in the engine", item.name);
            }
            Some(Err(e)) => self.status = format!("Nothing was added: {e}"),
            None => {}
        }
    }

    /// Whether Delete, Duplicate, Nudge and Select All speak for notes rather than clips.
    pub fn notes_active(&self) -> bool {
        (self.pr_active || !self.sel_notes.is_empty()) && self.show_dock && self.dock_tab == DockTab::PianoRoll && self.pr_clip.is_some()
    }
    pub fn pr_notes(&self) -> &[Note] {
        self.pr_clip.and_then(|id| self.project.clip(id)).map_or(&[], |c| c.notes())
    }

    fn duplicate(&mut self) {
        if self.notes_active() {
            let (clip, ids) = (self.pr_clip, self.sel_notes.clone());
            let mut made = Vec::new();
            let mut dropped = 0;
            self.edit("Duplicate notes", |p| {
                let mut next = p.next_id;
                let Some(c) = clip.and_then(|id| p.clip_mut(id)) else { return };
                let len = c.len;
                let Some(notes) = c.notes_mut() else { return };
                let picked: Vec<Note> = notes.iter().filter(|n| ids.contains(&n.id)).copied().collect();
                let (lo, hi) = picked.iter().fold((i64::MAX, 0), |(lo, hi), n| (lo.min(n.start), hi.max(n.start + n.len)));
                for mut n in picked {
                    n.start += hi - lo;
                    if n.start + n.len > len {
                        dropped += 1;
                        continue;
                    }
                    next += 1;
                    n.id = next;
                    made.push(n.id);
                    notes.push(n);
                }
                p.next_id = next;
            });
            if !made.is_empty() { self.sel_notes = made; }
            if dropped > 0 {
                self.status = format!("{dropped} cop{} would end past the clip and {} left out: notes stay inside their clip", if dropped == 1 { "y" } else { "ies" }, if dropped == 1 { "was" } else { "were" });
            }
            return;
        }
        let ids = self.sel.clips().to_vec();
        if ids.is_empty() { return; }
        if self.engine.owns_overlap() {
            // The engine's own copy (notes, fades, gain and source included); the block keeps its shape.
            let picked: Vec<Clip> = ids.iter().filter_map(|id| self.project.clip(*id)).cloned().collect();
            let (lo, hi) = picked.iter().fold((i64::MAX, 0), |(lo, hi), c| (lo.min(c.start), hi.max(c.end())));
            let parts: Vec<(ClipId, u32, i64)> = picked.iter().map(|c| (c.id, self.project.fresh_id(), c.start + hi - lo)).collect();
            let made: Vec<ClipId> = parts.iter().map(|p| p.1).collect();
            match self.engine.intent(&self.project, &crate::engine::Intent::Duplicate { parts }) {
                Some(Ok(())) => {
                    self.record_engine_step("Duplicate clips");
                    self.sel = Selection::Clips(made);
                    self.sync_name_edit(false);
                }
                Some(Err(e)) => self.status = format!("Nothing was duplicated: {e}"),
                None => {}
            }
            return;
        }
        let mut made = Vec::new();
        self.edit("Duplicate clips", |p| {
            let picked: Vec<Clip> = ids.iter().filter_map(|id| p.clip(*id)).cloned().collect();
            let (lo, hi) = picked.iter().fold((i64::MAX, 0), |(lo, hi), c| (lo.min(c.start), hi.max(c.end())));
            for mut c in picked {
                c.id = p.fresh_id();
                c.start += hi - lo;
                if let Some(notes) = c.notes_mut() {
                    for n in notes { n.id = { p.next_id += 1; p.next_id }; }
                }
                made.push(c.id);
                p.clips.push(c);
            }
            p.trim_under(&made);
        });
        if !made.is_empty() {
            self.sel = Selection::Clips(made);
            self.sync_name_edit(false);
        }
    }

    /// Where a move of `steps` grid steps from `tick` lands: the next grid line in that direction
    /// (the grid is the snap value; with snap off, exactly one step of it from where it is). The
    /// keyboard nudge and the inspector's steppers use it; a drag snaps to the nearest line.
    pub fn grid_step(&self, tick: i64, steps: i64) -> i64 {
        let g = self.snap.ticks();
        if steps == 0 {
            return tick;
        }
        let on = if self.snap_on {
            if steps > 0 { snap_floor(tick, g) + g * steps } else { snap_floor(tick + g - 1, g) + g * steps }
        } else {
            tick + g * steps
        };
        on.max(0)
    }

    /// Move the selected clips to the nearest lane above (`dir < 0`) or below of their own type.
    fn move_selection_lane(&mut self, dir: i32) {
        let ids = self.sel.clips().to_vec();
        let Some(lead) = ids.first().and_then(|id| self.project.clip(*id)).cloned() else {
            self.status = "Select a clip to move it to another track".into();
            return;
        };
        let lanes: Vec<&Track> = self.project.lanes().collect();
        let Some(at) = lanes.iter().position(|t| t.id == lead.track) else { return };
        let want = self.project.track(lead.track).map(|t| t.kind);
        let mut i = at as i64;
        let target = loop {
            i += dir.signum() as i64;
            let Some(t) = usize::try_from(i).ok().and_then(|i| lanes.get(i)) else { break None };
            if Some(t.kind) == want { break Some(t.id); }
        };
        let Some(to) = target else {
            self.status = format!("No {} track {} this one", if lead.is_midi() { "instrument" } else { "audio" }, if dir < 0 { "above" } else { "below" });
            return;
        };
        let trim = !self.engine.owns_overlap();
        self.edit("Move clip to track", |p| {
            if let Some(c) = p.clip_mut(lead.id) { c.track = to; }
            if trim { p.trim_under(&[lead.id]); }
        });
    }

    /// Put a browser item on the timeline; with no usable track it gets a new one.
    pub fn add_item(&mut self, item: usize, track: Option<TrackId>, tick: i64) {
        let Some(it) = demo::LIBRARY.get(item) else { return };
        let midi = it.kind == ItemKind::Midi;
        let track = track.filter(|t| self.project.accepts(*t, midi));
        let mut made = None;
        self.edit("Add clip from browser", |p| {
            let track = track.unwrap_or_else(|| {
                let id = p.fresh_id();
                let lanes = p.lanes().count();
                let at = p.tracks.iter().rposition(|t| matches!(t.kind, TrackKind::Audio | TrackKind::Instrument)).map_or(0, |i| i + 1);
                p.tracks.insert(at, Track {
                    id,
                    name: it.name.split_whitespace().next().unwrap_or("Track").to_string(),
                    kind: if midi { TrackKind::Instrument } else { TrackKind::Audio },
                    color: (demo::PACKS[it.pack].color + lanes) % 8,
                    volume_db: -6.0,
                    pan: 0.0,
                    mute: false,
                    solo: false,
                    output: None,
                    source: if midi { demo::PACKS[it.pack].name.to_string() } else { String::new() },
                    strip: true,
                    hidden: false,
                });
                id
            });
            let id = p.fresh_id();
            let seed = item as u32 * 7 + 3;
            let kind = if midi {
                let mut next = p.next_id;
                let notes = demo::synth_notes(it.flavor, it.beats, seed, &mut next);
                p.next_id = next;
                ClipKind::Midi { notes }
            } else {
                ClipKind::Audio { peaks: demo::synth_peaks(it.flavor, it.beats, seed), offset: 0 }
            };
            p.clips.push(Clip { id, track, start: tick.max(0), len: it.beats as i64 * TPB, name: it.name.into(), gain_db: 0.0, muted: false, kind });
            p.trim_under(&[id]); // the demo's own overlap rule (an engine's AddItem is an Intent)
            p.length = p.length.max(p.clips.iter().map(|c| c.end()).max().unwrap_or(0));
            made = Some(id);
        });
        if let Some(id) = made {
            self.ensure_meters();
            self.select_clip(id, false);
            self.status = format!("Added {}", it.name);
        }
    }
}
