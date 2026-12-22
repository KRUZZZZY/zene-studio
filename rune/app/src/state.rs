//! Application state: the project, the engine behind its boundary, undo history, selection
//! and view state. Views read it; only `command.rs` and the gesture methods here change it.

use rune::{Live, LiveText, TextEdit};

use crate::art::Art;
use crate::demo;
use crate::engine::{Engine, EngineCommand, SimEngine};
use crate::model::*;

#[derive(Clone, Debug, PartialEq, Default)]
pub enum Selection {
    #[default]
    None,
    Track(TrackId),
    Clips(Vec<ClipId>),
}

impl Selection {
    pub fn has_clip(&self, id: ClipId) -> bool {
        matches!(self, Selection::Clips(v) if v.contains(&id))
    }
    pub fn clips(&self) -> &[ClipId] {
        match self {
            Selection::Clips(v) => v,
            _ => &[],
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum DockTab {
    Mixer,
    PianoRoll,
    /// The input, armed tracks, takes and interrupted recordings (Q050-514).
    Record,
    /// Every engine command with its generated form (W1, `surface_ui.rs`).
    Commands,
    /// The shell panels (W1, `shell_ui.rs`): background tasks, undo history, workflows, CPU load.
    Tasks,
    History,
    Workflows,
    Cpu,
    /// Sends, returns, sidechains, the routing matrix, solo/listen, snapshots, EQ, VCA groups (W3).
    Routing,
    /// Device presets, A/B, chain presets, modulators, controllers, latency, scan cache, racks (W3).
    Devices,
    /// W2: markers, sections, locations, tempo map, clip edits, track, automation, arranger modes.
    Arrange,
    /// The clip launcher, the step grid, harmony and tuning (W4).
    W4(crate::tools_ui::Panel),
    /// Files and projects (W5): start, versions, settings, media, interchange, reference, render, stems, scripts.
    Project,
    /// W11: project tools lists and options, loudness and mastering, masking report, hardware and surround.
    Tools,
    /// W12 (wave 3): live code, collaboration, sync and MIDI clock, controllers and OSC, ramps and
    /// tuning, the accessibility check (`studio_ui.rs`).
    Studio,
    /// W10: the manual, the large clock, the track manager (`w10.rs`).
    W10(crate::w10::Tab),
    /// W16 (wave 4): the item lists (`w16.rs`).
    W16(crate::w16::Tab),
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Density {
    Compact,
    Standard,
    Tall,
    /// W8: an exact height in points (Fit Tracks: every lane fits).
    Fit(u16),
}

impl Density {
    pub fn track_height(self) -> f32 {
        match self {
            Density::Compact => 40.0,
            Density::Standard => 56.0,
            Density::Tall => 80.0,
            Density::Fit(h) => h as f32,
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum MenuId {
    File,
    Edit,
    View,
    Transport,
    Engine,
    Help,
    Snap,
    /// The piano roll's note commands (Q050-510).
    Notes,
    /// The shell's panels and tools (W1): engine commands, background tasks, undo history, workflows.
    Window,
    /// W2: the selected clips' commands (also the clip's context menu), the track list's, the
    /// markers/locations/zoom/clip-step commands and the time range's operations.
    Clip,
    Track,
    Navigate,
    Range,
    /// The clip launcher's commands (W4).
    Launcher,
    /// W7: recording, takes, the sample editor and audio tools.
    Record,
    /// W11: the Qt app's Project tools menu: lists, options, mastering, masking, hardware.
    Tools,
}

/// A context menu opened at a window point.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct ContextMenu {
    pub x: f32,
    pub y: f32,
}

/// A browser item being dragged, and where it would land.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct ItemDrag {
    /// Index into the demo library, or (`lib`) into the engine library's items.
    pub item: usize,
    pub lib: bool,
    /// Pointer, in window points.
    pub x: f32,
    pub y: f32,
    pub target: Option<DropTarget>,
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct DropTarget {
    /// The lane to drop on; `None` makes a new track below the last lane.
    pub track: Option<TrackId>,
    pub tick: i64,
    /// The lane refuses the item (the reason is the item's `accepts`); nothing is sent on drop.
    pub refused: bool,
}

pub struct Palette {
    pub query: TextEdit,
    pub picked: usize,
}

/// One strip's meter, bound to live values so playback redraws without re-running the view.
pub struct MeterLive {
    pub track: TrackId,
    /// Fill rect in the header's horizontal meter, `[x, y, w, h]` in its parent's points.
    pub header: Live<[f32; 4]>,
    /// Fill rect in the mixer strip's vertical meter.
    pub strip: Live<[f32; 4]>,
    /// Peak-hold line in the mixer strip.
    pub hold: Live<[f32; 4]>,
}

pub const HEADER_METER_W: f32 = 56.0;
pub const HEADER_METER_H: f32 = 4.0;
pub const STRIP_METER_W: f32 = 8.0;
pub const STRIP_METER_H: f32 = 98.0;

pub const IDLE_HINT: &str = "Hover a control to see what it does. Ctrl+K searches every command.";
pub const HEADER_W: f32 = 196.0;
pub const RULER_H: f32 = 30.0;
/// The ruler's top strip, where a drag sets the loop region; below it a click or drag seeks.
pub const LOOP_H: f32 = 11.0;
pub const VEL_H: f32 = 52.0;
pub const KEYS_W: f32 = 46.0;
pub const NOTE_H: f32 = 14.0;
/// The key range: the engine's (MIDI 0..127, `note.edit`'s schema). The roll shows all of it.
pub const PITCH_LO: u8 = 0;
pub const PITCH_HI: u8 = 127;
/// The engine's time resolution in UI ticks (48 engine ticks a beat): the finest note step.
pub const ENGINE_TICK: i64 = 10;

pub struct Lives {
    pub playhead: Live<[f32; 2]>,
    pub pr_playhead: Live<[f32; 2]>,
    pub position: LiveText,
    pub clock: LiveText,
    /// The help line: what the hovered control does.
    pub hint: LiveText,
    pub meters: Vec<MeterLive>,
}

/// The question asked before closing with unsaved changes in an engine this window started.
#[derive(Clone, Debug, PartialEq)]
pub struct ExitPrompt {
    /// The project's file; `None` when it was never saved (Save cannot work then).
    pub file: Option<std::path::PathBuf>,
    /// The engine answered just now (false: it could not be asked, so the worst is assumed).
    pub known: bool,
    /// Why the last choice did not go through (a refused save), shown in the dialog.
    pub problem: Option<String>,
    /// Save As named an existing file: a second press replaces it (the file is named first).
    pub replace: Option<std::path::PathBuf>,
}

pub struct App {
    pub project: Project,
    pub engine: Box<dyn Engine>,
    /// (the project before the step, its name, the engine's token for it). With an engine the
    /// project is an empty marker: the engine's journal holds the history.
    pub undo: Vec<(Project, &'static str, u64)>,
    pub redo: Vec<(Project, &'static str, u64)>,
    /// The project as it was when the gesture in progress began.
    pub gesture: Option<(Project, &'static str)>,

    pub sel: Selection,
    /// Selected notes in the piano roll's clip. Selecting clips clears it and vice versa, so
    /// Delete and Duplicate always have one unambiguous target.
    pub sel_notes: Vec<NoteId>,

    pub snap_on: bool,
    pub snap: Snap,
    /// Arrangement zoom, in points per beat, and the tick at the lanes' left edge.
    pub ppb: f32,
    pub scroll: f64,
    pub density: Density,
    pub show_browser: bool,
    pub show_inspector: bool,
    pub show_dock: bool,
    pub dock_tab: DockTab,
    /// `None` follows the system; `Some(dark)` is the user's choice.
    pub theme: Option<bool>,

    pub pr_clip: Option<ClipId>,
    pub pr_ppb: f32,
    /// Ticks from the clip's start at the grid's left edge.
    pub pr_scroll: f64,
    pub last_note_len: i64,
    /// Vertical scroll of the piano roll's key rows, in points.
    pub pr_scroll_y: f32,
    /// Vertical scroll of the arrangement lanes, in points.
    pub scroll_y: f32,
    /// The notes a note drag started from (the drag applies deltas to these).
    pub note_origin: Vec<Note>,
    /// A marquee being dragged in the piano roll, `[x0, y0, x1, y1]` in grid points.
    pub marquee: Option<[f32; 4]>,
    pub last_vel: u8,
    /// The piano roll is where the user is working (they opened it, clicked or focused in it):
    /// Delete, Duplicate, Select All, the arrows and the clipboard speak for its notes.
    pub pr_active: bool,
    /// Notes copied or cut in the piano roll, start relative to the earliest (UI state: the engine's
    /// own clipboard follows its note selection, which this UI does not drive).
    pub note_clipboard: Vec<Note>,
    /// What a note drag would do, drawn beside the lead note: pitch, start and length.
    pub pr_tag: Option<String>,
    /// Typed entry for a selected note's pitch, start, length and velocity (inspector).
    pub note_pitch_edit: TextEdit,
    pub note_start_edit: TextEdit,
    pub note_len_edit: TextEdit,
    pub note_vel_edit: TextEdit,
    /// Scroll position when a middle-button pan began.
    pub pan_origin: (f64, f32),
    /// Whether the last view was built while playing (poll re-runs the view when it flips).
    pub was_playing: bool,
    /// Edit target while the palette is closed (the field accessor must return something).
    pub scratch: TextEdit,

    pub menu: Option<MenuId>,
    pub context: Option<ContextMenu>,
    pub palette: Option<Palette>,

    pub search: TextEdit,
    /// The engine library's filter (the search text is `search`), and the highlighted item's key.
    pub lib_filter: crate::library::LibFilter,
    pub lib_sel: Option<String>,
    /// The browser list's rect, for asking for the next page when its end scrolls into view.
    pub lib_list_rect: [f32; 4],
    pub filter_kind: Option<demo::ItemKind>,
    pub filter_pack: Option<usize>,
    pub browse_sel: Option<usize>,
    pub item_drag: Option<ItemDrag>,

    pub name_edit: TextEdit,
    /// What `name_edit` currently mirrors, so a selection change refills it once.
    pub name_for: Selection,
    /// Typed entry for the tempo (transport bar) and the loop's start and end (inspector). Each
    /// shows the current value while it is not being edited (`sync_fields`).
    pub tempo_edit: TextEdit,
    pub loop_start_edit: TextEdit,
    pub loop_end_edit: TextEdit,
    /// Typed entry for a single selected clip's start (inspector).
    pub clip_start_edit: TextEdit,
    /// Where a ruler drag would seek: drawn at once, sent once at the drag's end.
    pub seek_preview: Option<i64>,
    /// Typed entry for the selected strip's volume (dB) and pan (Q050-511).
    pub vol_edit: TextEdit,
    pub pan_edit: TextEdit,
    /// The chain (engine target) whose effect picker is open, and the device whose parameters show.
    pub fx_picker: Option<String>,
    pub fx_open: Option<(String, String)>,

    pub hint: &'static str,
    pub status: String,
    /// The close-the-window question, while it is open (an engine this window started has unsaved changes).
    pub exit_prompt: Option<ExitPrompt>,
    /// The window may close now (`poll` quits the app).
    pub quit_requested: bool,
    /// The File commands' open question (Q050-512).
    pub file_dialog: Option<crate::project_file::FileDialog>,
    /// The render question and the render card (Q050-513).
    pub export: crate::export::ExportUi,
    /// Plug-in parameters and editors (Q050-515): a drag in progress, the filter, the typed entry.
    pub plugins: crate::plugins::PluginUi,
    /// The generic command surface's form and the shell panels' fields (W1).
    pub surface_ui: crate::surface_ui::SurfaceUi,
    /// The desk panels' typing and choices (W3).
    pub desk: crate::desk::DeskUi,
    /// W2: the arranger's tool, range, zoom history and the arrangement panel's entries.
    pub arr: crate::arrange_cmd::ArrangeUi,
    /// Note tools, step grid, harmony and launcher forms and picks (W4).
    pub tools: crate::tools_ui::ToolsUi,
    /// The Project panel's view, typing, choices and runs; a system file dialog to show (W5).
    pub proj: crate::proj::ProjUi,
    /// The Preferences window and Rune's own settings: keys, theme, size, layouts (W6, `prefs.rs`).
    pub prefs: crate::prefs::Prefs,
    /// W7: the take lanes', sample editor's and Record extras' interface state.
    pub w7: crate::w7_ui::W7Ui,
    /// W11: the Tools panel's view, list, row, question, runs, masking and hardware picks.
    pub ptools: crate::ptools::PtState,
    /// W12: the Studio tab's view, typing, live-code editor, runs and announcement memory (`studio.rs`).
    pub studio: crate::studio::StudioUi,
    /// W10: the shell's manual, views, floating panel, track manager and indicators (`w10.rs`).
    pub w10: crate::w10::W10Ui,
    /// W16 (wave 4): the item lists and the shell's wave-4 panels (`w16.rs`).
    pub w16: crate::w16::W16Ui,
    /// W20: this window as the engine's front end, and the guided tour (`front.rs`, `tour.rs`).
    pub front: crate::front::FrontUi,
    /// W20: the guided tour, the phase scope and the video lane's pictures (`previews.rs`).
    pub previews: crate::previews::Previews,
    /// W14: the piano roll's tool, strokes, held audition key and key marks (`roll_tools.rs`).
    pub rollx: crate::roll_tools::RollX,
    /// The recovery copy already offered (offered once).
    pub recovery_seen: Option<std::path::PathBuf>,
    /// The close question's Save As path, for a project that was never saved.
    pub exit_path: TextEdit,
    /// The last engine-link status the status bar announced.
    pub link_seen: Option<zene_link::Status>,
    /// A notice about the engine (what a crash lost) kept until the engine is ready again, so the
    /// status line still says it when the restart is over.
    pub link_notice: Option<String>,

    /// The mixer's horizontal scroll (offset, viewport width), set by its scroll handler; the view
    /// builds only the strips near it in a large project.
    pub mixer_view: std::rc::Rc<std::cell::Cell<(f32, f32)>>,
    /// Observed window rects, for hit-testing drops and sizing the visible range.
    pub lanes_rect: [f32; 4],
    pub pr_rect: [f32; 4],
    pub live: Lives,
    pub art: Art,
}

impl App {
    pub fn new() -> App {
        let project = demo::project();
        let engine = Box::new(SimEngine::new(project.tempo));
        App::with(project, engine)
    }

    /// The app on a given project and engine (the demo and the simulation, or a real engine).
    pub fn with(project: Project, engine: Box<dyn Engine>) -> App {
        let live = Lives {
            playhead: Live::new([0.0, 0.0]),
            pr_playhead: Live::new([-10.0, 0.0]),
            position: LiveText::new("1.1.000"),
            clock: LiveText::new("0:00.0"),
            hint: LiveText::new(IDLE_HINT),
            meters: project
                .tracks
                .iter()
                .map(|t| MeterLive {
                    track: t.id,
                    header: Live::new([0.0, 0.0, 0.0, HEADER_METER_H]),
                    strip: Live::new([0.0, STRIP_METER_H, STRIP_METER_W, 0.0]),
                    hold: Live::new([0.0, STRIP_METER_H, STRIP_METER_W, 0.0]),
                })
                .collect(),
        };
        let mut app = App {
            project,
            engine,
            undo: Vec::new(),
            redo: Vec::new(),
            gesture: None,
            sel: Selection::None,
            sel_notes: Vec::new(),
            snap_on: true,
            snap: Snap::Beat,
            ppb: 10.5,
            scroll: 0.0,
            density: Density::Standard,
            show_browser: true,
            show_inspector: true,
            show_dock: true,
            dock_tab: DockTab::Mixer,
            theme: None,
            pr_clip: None,
            pr_ppb: 44.0,
            pr_scroll: 0.0,
            last_note_len: TPB / 2,
            pr_scroll_y: 420.0,
            scroll_y: 0.0,
            note_origin: Vec::new(),
            marquee: None,
            last_vel: 96,
            pr_active: false,
            note_clipboard: Vec::new(),
            pr_tag: None,
            note_pitch_edit: TextEdit::new(""),
            note_start_edit: TextEdit::new(""),
            note_len_edit: TextEdit::new(""),
            note_vel_edit: TextEdit::new(""),
            pan_origin: (0.0, 0.0),
            was_playing: false,
            scratch: TextEdit::new(""),
            menu: None,
            context: None,
            palette: None,
            search: TextEdit::new(""),
            lib_filter: Default::default(),
            lib_sel: None,
            lib_list_rect: [0.0; 4],
            filter_kind: None,
            filter_pack: None,
            browse_sel: None,
            item_drag: None,
            name_edit: TextEdit::new(""),
            name_for: Selection::None,
            tempo_edit: TextEdit::new(""),
            loop_start_edit: TextEdit::new(""),
            loop_end_edit: TextEdit::new(""),
            clip_start_edit: TextEdit::new(""),
            seek_preview: None,
            vol_edit: TextEdit::new(""),
            pan_edit: TextEdit::new(""),
            fx_picker: None,
            fx_open: None,
            hint: "",
            status: String::new(),
            exit_prompt: None,
            quit_requested: false,
            file_dialog: None,
            export: Default::default(),
            plugins: Default::default(),
            surface_ui: Default::default(),
            desk: Default::default(),
            arr: Default::default(),
            tools: crate::tools_ui::ToolsUi { step_ticks: 12, ..Default::default() },
            proj: Default::default(),
            prefs: Default::default(),
            w7: Default::default(),
            ptools: Default::default(),
            studio: Default::default(),
            w10: Default::default(),
            w16: Default::default(),
            front: Default::default(),
            previews: Default::default(),
            rollx: Default::default(),
            recovery_seen: None,
            exit_path: TextEdit::new(""),
            link_seen: None,
            link_notice: None,
            mixer_view: Default::default(),
            lanes_rect: [432.0, 98.0, 686.0, 390.0],
            pr_rect: [282.0, 518.0, 836.0, 174.0],
            live,
            art: Art::new(),
        };
        app.sync_live();
        app.sync_fields();
        app
    }

    // ---- time and geometry -------------------------------------------------------------

    pub fn px_per_tick(&self) -> f64 {
        self.ppb as f64 / TPB as f64
    }
    pub fn tick_to_x(&self, tick: f64) -> f32 {
        ((tick - self.scroll) * self.px_per_tick()) as f32
    }
    pub fn x_to_tick(&self, x: f32) -> f64 {
        self.scroll + x as f64 / self.px_per_tick()
    }
    pub fn pr_px_per_tick(&self) -> f64 {
        self.pr_ppb as f64 / TPB as f64
    }
    pub fn pr_tick_to_x(&self, tick: f64) -> f32 {
        ((tick - self.pr_scroll) * self.pr_px_per_tick()) as f32
    }
    pub fn pr_x_to_tick(&self, x: f32) -> f64 {
        self.pr_scroll + x as f64 / self.pr_px_per_tick()
    }
    /// The snap grid in ticks; 1 when snapping is off or bypassed.
    pub fn grid(&self, bypass: bool) -> i64 {
        if self.snap_on && !bypass { self.snap.ticks() } else { 1 }
    }
    pub fn track_height(&self) -> f32 {
        self.density.track_height()
    }
    pub fn lanes_width(&self) -> f32 {
        self.lanes_rect[2].max(100.0)
    }

    pub fn set_scroll(&mut self, tick: f64) {
        let visible = self.lanes_width() as f64 / self.px_per_tick();
        let max = (self.project.length as f64 + 4.0 * BAR as f64 - visible).max(0.0);
        self.scroll = tick.clamp(0.0, max);
    }
    /// Zoom by `factor`, keeping the tick under lane x `anchor` where it is.
    pub fn zoom_about(&mut self, factor: f32, anchor: f32) {
        let tick = self.x_to_tick(anchor);
        self.ppb = (self.ppb * factor).clamp(2.5, 160.0);
        self.set_scroll(tick - anchor as f64 / self.px_per_tick());
    }
    pub fn zoom_fit(&mut self) {
        self.ppb = (self.lanes_width() / (self.project.length as f32 / TPB as f32 + 2.0)).clamp(2.5, 160.0);
        self.scroll = 0.0;
    }
    pub fn pr_set_scroll(&mut self, tick: f64) {
        let len = self.pr_clip.and_then(|id| self.project.clip(id)).map_or(BAR, |c| c.len) as f64;
        let visible = self.pr_rect[2].max(100.0) as f64 / self.pr_px_per_tick();
        self.pr_scroll = tick.clamp(0.0, (len + BAR as f64 - visible).max(0.0));
    }
    pub fn pr_zoom_about(&mut self, factor: f32, anchor: f32) {
        let tick = self.pr_x_to_tick(anchor);
        self.pr_ppb = (self.pr_ppb * factor).clamp(8.0, 240.0);
        self.pr_set_scroll(tick - anchor as f64 / self.pr_px_per_tick());
    }

    // ---- undoable edits ----------------------------------------------------------------

    /// One undoable step: `f` edits the project; nothing is recorded if it changed nothing.
    pub fn edit(&mut self, label: &'static str, f: impl FnOnce(&mut Project)) {
        let before = self.project.clone();
        f(&mut self.project);
        if self.project != before {
            self.record(before, label);
            self.after_project_change();
        }
    }
    /// Record one undo step. With an engine its journal holds the history: only the step's name
    /// is kept here (for the menu label), not a copy of the project.
    fn record(&mut self, before: Project, label: &'static str) {
        if self.engine.owns_history() {
            // Sends the step's edits now and names them, so its undo unwinds exactly those.
            let token = self.engine.mark(&self.project);
            self.engine.name_step(token, label);
            self.undo.push((history_marker(), label, token));
        } else {
            self.undo.push((before, label, 0));
        }
        self.redo.clear();
    }
    /// Record a step the engine carried out itself (an `Intent`): nothing to diff, only its name.
    pub fn record_engine_step(&mut self, label: &'static str) {
        let token = self.engine.mark(&self.project);
        self.engine.name_step(token, label);
        self.undo.push((history_marker(), label, token));
        self.redo.clear();
    }
    /// A drag starts: remember the project, so the whole drag is one undo step.
    pub fn begin_gesture(&mut self, label: &'static str) {
        if self.gesture.is_none() {
            self.gesture = Some((self.project.clone(), label));
        }
    }
    pub fn end_gesture(&mut self) {
        self.pr_tag = None;
        if let Some((before, label)) = self.gesture.take() {
            if self.project != before {
                self.record(before, label);
            }
            self.after_project_change();
        }
    }
    pub fn cancel_gesture(&mut self) {
        self.pr_tag = None;
        if let Some((before, _)) = self.gesture.take() {
            self.project = before;
            self.after_project_change();
        }
    }
    pub fn undo(&mut self) {
        if self.engine.owns_history() {
            return self.journal_step(false);
        }
        if let Some((p, label, t)) = self.undo.pop() {
            self.redo.push((std::mem::replace(&mut self.project, p), label, t));
            self.status = format!("Undid: {label}");
            self.after_project_change();
        }
    }
    pub fn redo(&mut self) {
        if self.engine.owns_history() {
            return self.journal_step(true);
        }
        if let Some((p, label, t)) = self.redo.pop() {
            self.undo.push((std::mem::replace(&mut self.project, p), label, t));
            self.status = format!("Redid: {label}");
            self.after_project_change();
        }
    }
    /// Undo or redo in the engine's journal (Q050-512): the engine says what its next step is. The
    /// UI's own step is unwound whole (it may be several engine commands); another connection's
    /// step, or a seek, is one engine step; a save on top is not undone (see `zene_journal.rs`).
    fn journal_step(&mut self, redo: bool) {
        use crate::project_file::UndoTarget;
        let what = if redo { "Redo" } else { "Undo" };
        let own_top = if redo { self.redo.last() } else { self.undo.last() }.map(|s| s.2);
        match self.engine.undo_target(redo, own_top) {
            UndoTarget::Own(token) => {
                let (from, to) = if redo { (&mut self.redo, &mut self.undo) } else { (&mut self.undo, &mut self.redo) };
                let label = match from.iter().position(|s| s.2 == token) {
                    Some(i) => {
                        let s = from.remove(i);
                        let l = s.1;
                        to.push(s);
                        l
                    }
                    None => "",
                };
                self.engine.journal(token, redo, label);
                self.status = format!("{what} sent to the engine ({label})");
            }
            UndoTarget::Engine(label) => {
                self.engine.journal(0, redo, &label);
                self.status = format!("{what} sent to the engine ({label})");
            }
            UndoTarget::Blocked(why) => self.status = why,
            UndoTarget::Nothing => self.status = format!("Nothing to {} in the engine's history", what.to_lowercase()),
        }
    }
    /// Drop selection and editor targets that no longer exist, and tell the engine what it
    /// needs to know.
    pub fn after_project_change(&mut self) {
        let p = &self.project;
        self.sel = match std::mem::take(&mut self.sel) {
            Selection::Clips(v) => {
                let v: Vec<ClipId> = v.into_iter().filter(|id| p.clip(*id).is_some()).collect();
                if v.is_empty() { Selection::None } else { Selection::Clips(v) }
            }
            Selection::Track(t) if p.track(t).is_none() => Selection::None,
            other => other,
        };
        if self.pr_clip.is_some_and(|id| p.clip(id).is_none_or(|c| !c.is_midi())) {
            self.pr_clip = None;
            self.pr_active = false;
        }
        let notes = self.pr_clip.and_then(|id| p.clip(id)).map(|c| c.notes());
        self.sel_notes.retain(|n| notes.is_some_and(|ns| ns.iter().any(|x| x.id == *n)));
        self.engine.send(EngineCommand::SetTempo(self.project.tempo));
        self.sync_name_edit(true);
    }

    // ---- selection ---------------------------------------------------------------------

    pub fn select_clip(&mut self, id: ClipId, additive: bool) {
        self.sel_notes.clear();
        self.pr_active = false;
        self.sel = match (&self.sel, additive) {
            (Selection::Clips(v), true) => {
                let mut v = v.clone();
                if let Some(i) = v.iter().position(|c| *c == id) { v.remove(i); } else { v.push(id); }
                if v.is_empty() { Selection::None } else { Selection::Clips(v) }
            }
            _ => Selection::Clips(vec![id]),
        };
        self.sync_name_edit(false);
    }
    pub fn select_track(&mut self, id: TrackId) {
        self.sel_notes.clear();
        self.pr_active = false;
        self.sel = Selection::Track(id);
        self.sync_name_edit(false);
    }
    pub fn clear_selection(&mut self) {
        self.sel_notes.clear();
        self.sel = Selection::None;
        self.sync_name_edit(false);
    }
    /// The track the selection speaks for: the selected track, or the first selected clip's.
    pub fn focus_track(&self) -> Option<TrackId> {
        match &self.sel {
            Selection::Track(t) => Some(*t),
            Selection::Clips(v) => v.first().and_then(|id| self.project.clip(*id)).map(|c| c.track),
            Selection::None => None,
        }
    }
    /// Keep the inspector's name field showing the selected thing's name.
    pub fn sync_name_edit(&mut self, force: bool) {
        if !force && self.name_for == self.sel {
            return;
        }
        let name = match &self.sel {
            Selection::Track(t) => self.project.track(*t).map(|t| t.name.clone()),
            Selection::Clips(v) if v.len() == 1 => self.project.clip(v[0]).map(|c| c.name.clone()),
            _ => None,
        }
        .unwrap_or_default();
        if self.name_edit.text != name {
            let focused = self.name_edit.focused;
            self.name_edit = TextEdit::new(name);
            self.name_edit.focused = focused && self.name_for == self.sel;
        }
        self.name_for = self.sel.clone();
    }

    // ---- gestures the views drive ------------------------------------------------------

    /// Move the selected clips by a tick delta and a lane delta from where the gesture began.
    pub fn drag_clips(&mut self, dticks: i64, dlanes: i32, grid: i64) {
        let Some((origin, _)) = &self.gesture else { return };
        let ids = self.sel.clips().to_vec();
        let Some(lead) = ids.first().and_then(|id| origin.clip(*id)) else { return };
        // Snap the lead clip's start; the others keep their offsets from it.
        let lead_start = snap_to(lead.start + dticks, grid).max(0);
        let min_start = ids.iter().filter_map(|id| origin.clip(*id)).map(|c| c.start).min().unwrap_or(0);
        let delta = (lead_start - lead.start).max(-min_start);
        // A lane change applies only if every clip lands on a lane of its own kind.
        let lane_of = |id: ClipId| origin.clip(id).and_then(|c| origin.lane_index(c.track));
        let moved: Option<Vec<(ClipId, TrackId)>> = ids
            .iter()
            .map(|&id| {
                let lane = lane_of(id)? as i32 + dlanes;
                let track = origin.lane_at(usize::try_from(lane).ok()?)?;
                origin.accepts(track.id, origin.clip(id)?.is_midi()).then_some((id, track.id))
            })
            .collect();
        let mut next = origin.clone();
        for &id in &ids {
            let Some(c) = next.clip_mut(id) else { continue };
            c.start += delta;
            if let Some(m) = &moved {
                if let Some((_, t)) = m.iter().find(|(c, _)| *c == id) { c.track = *t; }
            }
        }
        self.project = next;
    }
    /// Resize one clip from its right edge.
    pub fn drag_clip_end(&mut self, id: ClipId, dticks: i64, grid: i64) {
        let Some((origin, _)) = &self.gesture else { return };
        let Some(o) = origin.clip(id) else { return };
        let min = if grid > 1 { grid } else { TPB / 4 };
        let end = snap_to(o.end() + dticks, grid).max(o.start + min);
        let len = end - o.start;
        if let Some(c) = self.project.clip_mut(id) { c.len = len; }
    }
    /// A clip gesture ends: apply the overlap rule (the demo's; an engine applies its own), then
    /// record the step.
    pub fn finish_clip_gesture(&mut self) {
        if !self.engine.owns_overlap() && self.gesture.as_ref().is_some_and(|(before, _)| *before != self.project) {
            let ids = self.sel.clips().to_vec();
            self.project.trim_under(&ids);
        }
        self.end_gesture();
    }

    /// Where a browser item would land for a pointer at window point `(x, y)`.
    pub fn drop_target(&self, item: usize, x: f32, y: f32, scroll_y: f32, bypass_snap: bool) -> Option<DropTarget> {
        let [lx, ly, lw, lh] = self.lanes_rect;
        if x < lx || x > lx + lw || y < ly || y > ly + lh {
            return None;
        }
        let midi = demo::LIBRARY[item].kind == demo::ItemKind::Midi;
        let tick = snap_floor(self.x_to_tick(x - lx).max(0.0) as i64, self.grid(bypass_snap));
        let lane = ((y - ly + scroll_y) / self.track_height()).floor() as usize;
        match self.project.lane_at(lane) {
            Some(t) if self.project.accepts(t.id, midi) => Some(DropTarget { track: Some(t.id), tick, refused: false }),
            Some(_) => None,
            None => Some(DropTarget { track: None, tick, refused: false }),
        }
    }

    /// Where an engine library item would land for a pointer at `(x, y)`, and whether that lane
    /// refuses it (wrong type, an instrument onto an existing track).
    pub fn lib_drop_target(&self, item: &crate::library::LibItem, x: f32, y: f32, scroll_y: f32, bypass_snap: bool) -> Option<DropTarget> {
        let [lx, ly, lw, lh] = self.lanes_rect;
        if x < lx || x > lx + lw || y < ly || y > ly + lh {
            return None;
        }
        let tick = snap_floor(self.x_to_tick(x - lx).max(0.0) as i64, self.grid(bypass_snap));
        let lane = ((y - ly + scroll_y) / self.track_height()).floor() as usize;
        match self.project.lane_at(lane) {
            Some(t) => Some(DropTarget { track: Some(t.id), tick, refused: item.accepts(Some(t.kind)).is_err() }),
            None => Some(DropTarget { track: None, tick, refused: item.accepts(None).is_err() }),
        }
    }

    /// Keep the lanes' vertical scroll inside the track list.
    pub fn set_scroll_y(&mut self, y: f32) {
        let content = self.project.lanes().count() as f32 * self.track_height() + 28.0;
        self.scroll_y = y.clamp(0.0, (content - self.lanes_rect[3]).max(0.0));
    }
    pub fn pr_set_scroll_y(&mut self, y: f32) {
        let content = (PITCH_HI - PITCH_LO + 1) as f32 * self.row_h();
        self.pr_scroll_y = y.clamp(0.0, (content - self.pr_rect[3]).max(0.0));
    }

    // ---- note gestures -----------------------------------------------------------------
    //
    // One grid rule with the arrangement: a drag snaps the SONG position (clip start plus the note's
    // offset) to the nearest grid line, so a note in a clip that starts off the grid still lands on
    // the arrangement's lines. Notes never leave their clip (start at or after its start, end at or
    // before its end) or the key range (0..127); a drag that would is held at the edge and the status
    // says so.

    /// A note drag starts: remember the selected notes as they are.
    pub fn begin_note_gesture(&mut self, label: &'static str) {
        self.begin_gesture(label);
        self.pr_active = true;
        let ids = self.sel_notes.clone();
        self.note_origin = self.pr_notes().iter().filter(|n| ids.contains(&n.id)).copied().collect();
    }
    /// The open clip's (id, start, length).
    pub fn pr_geometry(&self) -> Option<(ClipId, i64, i64)> {
        self.pr_clip.and_then(|id| self.project.clip(id)).map(|c| (c.id, c.start, c.len))
    }
    /// Move the notes of the gesture by a tick and pitch delta; the first one snaps.
    pub fn drag_notes(&mut self, dticks: i64, dpitch: i32, grid: i64) {
        let Some(lead) = self.note_origin.first().copied() else { return };
        let Some((clip, cstart, clen)) = self.pr_geometry() else { return };
        let want = snap_to(cstart + lead.start + dticks, grid) - cstart - lead.start;
        let origin = self.note_origin.clone();
        let (delta, dp, clamped) = clamp_move(&origin, clen, want, dpitch);
        if let Some(notes) = self.project.clip_mut(clip).and_then(|c| c.notes_mut()) {
            for o in &origin {
                if let Some(n) = notes.iter_mut().find(|n| n.id == o.id) {
                    n.start = o.start + delta;
                    n.pitch = (o.pitch as i32 + dp) as u8;
                }
            }
        }
        if let Some(c) = clamped {
            self.status = c;
        }
        let l = Note { start: lead.start + delta, pitch: (lead.pitch as i32 + dp) as u8, ..lead };
        self.pr_tag = Some(note_tag(&l, cstart));
    }
    /// Resize the notes of the gesture from their right edges (the end snaps).
    pub fn resize_notes(&mut self, dticks: i64, grid: i64) {
        let Some((clip, cstart, clen)) = self.pr_geometry() else { return };
        let min = if grid > 1 { grid.min(TPB / 8).max(ENGINE_TICK) } else { ENGINE_TICK };
        let origin = self.note_origin.clone();
        let (mut last, mut clamped) = (None, false);
        if let Some(notes) = self.project.clip_mut(clip).and_then(|c| c.notes_mut()) {
            for o in &origin {
                if let Some(n) = notes.iter_mut().find(|n| n.id == o.id) {
                    let end = snap_to(cstart + o.start + o.len + dticks, grid) - cstart;
                    if end > clen {
                        clamped = true;
                    }
                    n.len = (end.min(clen) - o.start).max(min);
                    last = Some(*n);
                }
            }
        }
        if clamped {
            self.status = format!("Held at the clip's end ({}): a note cannot reach past its clip. Lengthen the clip in the timeline first", bar_beat(cstart + clen));
        }
        if let Some(l) = last {
            self.last_note_len = l.len;
            self.pr_tag = Some(note_tag(&l, cstart));
        }
    }
    /// Resize the notes of the gesture from their left edges: the start snaps, the end stays.
    pub fn resize_notes_left(&mut self, dticks: i64, grid: i64) {
        let Some((clip, cstart, _)) = self.pr_geometry() else { return };
        let min = if grid > 1 { grid.min(TPB / 8).max(ENGINE_TICK) } else { ENGINE_TICK };
        let origin = self.note_origin.clone();
        let (mut last, mut clamped) = (None, false);
        if let Some(notes) = self.project.clip_mut(clip).and_then(|c| c.notes_mut()) {
            for o in &origin {
                if let Some(n) = notes.iter_mut().find(|n| n.id == o.id) {
                    let end = o.start + o.len;
                    let want = snap_to(cstart + o.start + dticks, grid) - cstart;
                    if want < 0 {
                        clamped = true;
                    }
                    n.start = want.clamp(0, end - min);
                    n.len = end - n.start;
                    last = Some(*n);
                }
            }
        }
        if clamped {
            self.status = format!("Held at the clip's start ({}): a note cannot start before its clip", bar_beat(cstart));
        }
        if let Some(l) = last {
            self.pr_tag = Some(note_tag(&l, cstart));
        }
    }

    // ---- live values -------------------------------------------------------------------

    /// Push engine state into the live values the playhead, readouts and meters are bound to.
    pub fn sync_live(&mut self) {
        let snap = self.engine.snapshot();
        let pos = self.seek_preview.map_or(snap.position, |t| t as f64);
        self.live.playhead.set([self.tick_to_x(pos), 0.0]);
        let pr_x = match self.pr_clip.and_then(|id| self.project.clip(id)) {
            Some(c) => self.pr_tick_to_x(pos - c.start as f64),
            None => -10.0,
        };
        self.live.pr_playhead.set([pr_x, 0.0]);
        self.live.position.set(crate::w10::position_text(self, pos));
        self.live.clock.set(clock_text(pos, self.project.tempo));
        for m in &self.live.meters {
            let (level, hold) = snap.meter(m.track);
            m.header.set([0.0, 0.0, HEADER_METER_W * level, HEADER_METER_H]);
            m.strip.set([0.0, STRIP_METER_H * (1.0 - level), STRIP_METER_W, STRIP_METER_H * level]);
            let hy = (STRIP_METER_H * (1.0 - hold)).min(STRIP_METER_H - 1.5);
            m.hold.set([0.0, hy, STRIP_METER_W, if hold > 0.01 { 1.5 } else { 0.0 }]);
        }
    }
    /// Refill the typed-entry fields with the current values, except one being edited.
    pub fn sync_fields(&mut self) -> bool {
        let rule = self.engine.tempo_rule();
        let lp = self.project.loop_region;
        let clip_start = match &self.sel {
            Selection::Clips(v) if v.len() == 1 => self.project.clip(v[0]).map_or(String::new(), |c| bar_beat(c.start)),
            _ => String::new(),
        };
        let strip = match &self.sel {
            Selection::Track(id) => self.project.track(*id).filter(|t| t.strip),
            _ => None,
        };
        let want = [
            rule.text(self.project.tempo),
            lp.map_or(String::new(), |l| bar_beat(l.start)),
            lp.map_or(String::new(), |l| bar_beat(l.end)),
            clip_start,
            strip.map_or(String::new(), |t| crate::mixer::volume_entry_text(t.volume_db)),
            strip.map_or(String::new(), |t| pan_text(t.pan)),
        ];
        let mut changed = self.sync_note_fields();
        for (e, w) in [&mut self.tempo_edit, &mut self.loop_start_edit, &mut self.loop_end_edit, &mut self.clip_start_edit, &mut self.vol_edit, &mut self.pan_edit].into_iter().zip(want) {
            if !e.focused && e.text != w {
                *e = TextEdit::new(w);
                changed = true;
            }
        }
        changed
    }
    pub fn meter(&self, id: TrackId) -> Option<&MeterLive> {
        self.live.meters.iter().find(|m| m.track == id)
    }
    /// A new strip needs live values of its own.
    pub fn ensure_meters(&mut self) {
        for t in &self.project.tracks {
            if !self.live.meters.iter().any(|m| m.track == t.id) {
                self.live.meters.push(MeterLive {
                    track: t.id,
                    header: Live::new([0.0, 0.0, 0.0, HEADER_METER_H]),
                    strip: Live::new([0.0, STRIP_METER_H, STRIP_METER_W, 0.0]),
                    hold: Live::new([0.0, STRIP_METER_H, STRIP_METER_W, 0.0]),
                });
            }
        }
    }

    pub fn playing(&self) -> bool {
        self.engine.snapshot().playing
    }
    pub fn position(&self) -> i64 {
        self.engine.snapshot().position as i64
    }
}

impl Default for App {
    fn default() -> Self {
        App::new()
    }
}

/// How far a set of notes may move: `want` ticks and `dpitch` keys, held so every note stays in
/// `[0, clen]` and in the key range. Returns (ticks, keys, a sentence when something was held).
pub fn clamp_move(notes: &[Note], clen: i64, want: i64, dpitch: i32) -> (i64, i32, Option<String>) {
    if notes.is_empty() {
        return (0, 0, None);
    }
    let lo = -notes.iter().map(|n| n.start).min().unwrap_or(0);
    let hi = notes.iter().map(|n| clen - n.start - n.len).min().unwrap_or(0).max(0);
    let delta = want.clamp(lo.min(0), hi.max(lo.min(0)));
    let (plo, phi) = notes.iter().fold((127i32, 0i32), |(a, b), n| (a.min(n.pitch as i32), b.max(n.pitch as i32)));
    let dp = dpitch.clamp(PITCH_LO as i32 - plo, PITCH_HI as i32 - phi);
    let mut why = Vec::new();
    if delta != want {
        why.push(if want < delta { "the clip's start" } else { "the clip's end" });
    }
    if dp != dpitch {
        why.push(if dpitch > dp { "the top of the key range (G9, MIDI 127)" } else { "the bottom of the key range (C-1, MIDI 0)" });
    }
    let said = (!why.is_empty()).then(|| format!("Held at {}: notes stay inside their clip and the key range", why.join(" and ")));
    (delta, dp, said)
}

/// A note as the drag tag and the accessibility value say it: pitch, song position, length, velocity.
pub fn note_tag(n: &Note, clip_start: i64) -> String {
    format!("{} · {} · {} · vel {}", pitch_name(n.pitch), bar_beat(clip_start + n.start), length_text(n.len), n.vel)
}

/// What an undo step holds when the engine's journal owns the history: nothing to restore.
fn history_marker() -> Project {
    Project { name: String::new(), tempo: 0.0, loop_region: None, tracks: Vec::new(), clips: Vec::new(), length: 0, next_id: 0 }
}

/// Fader travel (0 bottom, 1 top) to decibels: +6 at the top, 0 dB near three quarters,
/// minus infinity at the bottom.
pub fn fader_to_db(p: f32) -> f32 {
    let p = p.clamp(0.0, 1.0);
    if p <= 0.004 { -60.0 } else { (6.0 - 66.0 * (1.0 - p).powf(1.7)).max(-60.0) }
}

pub fn db_to_fader(db: f32) -> f32 {
    if db <= -60.0 { 0.0 } else { 1.0 - ((6.0 - db.min(6.0)) / 66.0).powf(1.0 / 1.7) }
}

// ---- closing the window and following the engine link (Q050-506) ----------------------------

impl App {
    /// `Command::Quit`: close at once when nothing can be lost, else ask (`exit_prompt`).
    pub fn request_exit(&mut self) {
        use zene_link::ExitCheck;
        // A recording in progress is stopped first, so its takes land before the unsaved-changes question.
        if self.engine.recording().is_some_and(|r| r.recording()) {
            self.run(crate::command::Command::Stop);
        }
        match self.engine.exit_check() {
            ExitCheck::NoEngine => self.quit_requested = true,
            ExitCheck::Detach => self.finish_exit(zene_link::ExitChoice::Discard),
            ExitCheck::Clean => match self.engine.stop_if_clean() {
                Ok(_) => self.quit_requested = true,
                // It changed between the check and the stop: ask after all.
                Err(_) => self.exit_prompt = Some(ExitPrompt { file: None, known: false, problem: None, replace: None }),
            },
            ExitCheck::Unsaved { file, known } => {
                self.status = "The project has unsaved changes: save, discard or cancel".into();
                self.exit_prompt = Some(ExitPrompt { file, known, problem: None, replace: None });
            }
        }
    }

    /// "Save As and close" for a project that was never saved: the typed path, with the product's
    /// extension; an existing file is named and replaced only on a second press.
    pub fn exit_save_as(&mut self) {
        use crate::project_file::{typed_path, with_project_extension};
        let p = match typed_path(&self.exit_path.text).map(with_project_extension) {
            Ok(p) => p,
            Err(e) => {
                if let Some(x) = &mut self.exit_prompt {
                    x.problem = Some(e);
                }
                return;
            }
        };
        if let Some(x) = &mut self.exit_prompt {
            if p.exists() && x.replace.as_ref() != Some(&p) {
                x.problem = Some(format!("{} already exists. Press Save As and close again to replace it (the engine keeps the replaced file as {}.rev0).", p.display(), p.display()));
                x.replace = Some(p);
                return;
            }
        }
        self.finish_exit(zene_link::ExitChoice::SaveAs(p));
    }

    /// Carry out the choice made in the close dialog (or by a script).
    pub fn finish_exit(&mut self, choice: zene_link::ExitChoice) {
        use zene_link::ExitOutcome;
        match self.engine.exit(choice) {
            Ok(ExitOutcome::Cancelled) => {
                self.exit_prompt = None;
                self.status = "Nothing was closed".into();
            }
            Ok(ExitOutcome::LeftRunning { pid }) => {
                self.exit_prompt = None;
                self.status = format!("The engine (process {pid}) is still saving and was left running");
                self.quit_requested = true;
            }
            Ok(_) => {
                self.exit_prompt = None;
                self.quit_requested = true;
            }
            Err(e) => {
                let problem = e.to_string();
                self.status = problem.clone();
                match &mut self.exit_prompt {
                    Some(p) => p.problem = Some(problem),
                    None => self.exit_prompt = Some(ExitPrompt { file: None, known: false, problem: Some(problem), replace: None }),
                }
            }
        }
    }

    /// A newer model of the same project from the engine. The selection is UI state (the engine
    /// has none without its Qt window): it stays on the same objects, by id, following objects the
    /// engine has just named (`remap`: local id -> engine id), and drops what no longer exists.
    /// Not an undo step. The name field is refilled only if the selection changed, so text being
    /// typed is kept.
    pub fn apply_engine_update(&mut self, p: Project, remap: &[(u32, u32)]) {
        let m = |id: u32| remap.iter().find(|r| r.0 == id).map_or(id, |r| r.1);
        self.sel = match std::mem::take(&mut self.sel) {
            Selection::Track(t) => Selection::Track(m(t)),
            Selection::Clips(v) => Selection::Clips(v.into_iter().map(m).collect()),
            Selection::None => Selection::None,
        };
        self.name_for = match std::mem::take(&mut self.name_for) {
            Selection::Track(t) => Selection::Track(m(t)),
            Selection::Clips(v) => Selection::Clips(v.into_iter().map(m).collect()),
            Selection::None => Selection::None,
        };
        self.pr_clip = self.pr_clip.map(m);
        for n in self.sel_notes.iter_mut() {
            *n = m(*n);
        }
        self.project = p;
        let p = &self.project;
        self.sel = match std::mem::take(&mut self.sel) {
            Selection::Clips(v) => {
                let v: Vec<ClipId> = v.into_iter().filter(|id| p.clip(*id).is_some()).collect();
                if v.is_empty() { Selection::None } else { Selection::Clips(v) }
            }
            Selection::Track(t) if p.track(t).is_none() => Selection::None,
            other => other,
        };
        if let Some(gone) = self.pr_clip.filter(|id| p.clip(*id).is_none_or(|c| !c.is_midi())) {
            // The clip open in the piano roll was deleted (by an undo, a redo or another client):
            // the roll closes and says so; nothing else is touched.
            self.pr_clip = None;
            self.pr_active = false;
            self.status = format!("The piano roll closed: its clip ({gone}) is no longer in the engine's project");
        }
        let notes = self.pr_clip.and_then(|id| p.clip(id)).map(|c| c.notes());
        let before = self.sel_notes.len();
        self.sel_notes.retain(|n| notes.is_some_and(|ns| ns.iter().any(|x| x.id == *n)));
        if self.sel_notes.len() < before && self.pr_clip.is_some() {
            self.status = format!("{} selected note{} no longer in the engine's project", before - self.sel_notes.len(), if before - self.sel_notes.len() == 1 { " is" } else { "s are" });
        }
        self.ensure_meters();
        self.sync_name_edit(false);
    }

    /// Once per frame: a new model from the engine, notices, and status changes worth announcing.
    /// Returns whether the view must be rebuilt.
    pub fn follow_link(&mut self) -> bool {
        let mut changed = false;
        if let Some(p) = self.engine.take_reload() {
            self.project = p;
            self.undo.clear();
            self.redo.clear();
            self.gesture = None;
            self.clear_selection();
            self.pr_clip = None;
            self.ensure_meters();
            self.zoom_fit();
            changed = true;
        }
        if let Some((p, remap)) = self.engine.take_update() {
            self.apply_engine_update(p, &remap);
            changed = true;
        }
        // The engine replaced its project (new, open, revert), or the link may have missed journal
        // events (a reconnect): the UI's own steps are no longer known to be the engine's.
        if self.engine.take_history_reset() {
            self.undo.clear();
            self.redo.clear();
            changed = true;
        }
        if self.offer_recovery() {
            changed = true;
        }
        for n in self.engine.take_notices() {
            self.link_notice = Some(n);
        }
        // Steps an undo also unwound (the engine had merged them): not undoable a second time.
        let absorbed = self.engine.take_absorbed();
        if !absorbed.is_empty() {
            self.undo.retain(|s| !absorbed.contains(&s.2));
            changed = true;
        }
        let st = self.engine.link_status().cloned();
        if st != self.link_seen {
            if let Some(s) = &st {
                self.status = match (&self.link_notice, s.is_ready()) {
                    // Ready again after a crash: keep saying what was lost.
                    (Some(n), true) => format!("{n} The engine is ready again."),
                    (Some(n), false) => format!("{n} {}", s.sentence()),
                    (None, true) if self.engine.loading() => "Engine ready; reading its project...".to_string(),
                    (None, _) => s.sentence(),
                };
                if s.is_ready() {
                    self.link_notice = None;
                }
            }
            self.link_seen = st;
            changed = true;
        } else if let Some(n) = &self.link_notice {
            if !self.status.starts_with(n.as_str()) {
                self.status = n.clone();
                changed = true;
            }
        }
        // Results (a refused edit, the telemetry source) come after the link status: they are newer.
        for m in self.engine.take_messages() {
            self.status = m;
            changed = true;
        }
        changed
    }
}
