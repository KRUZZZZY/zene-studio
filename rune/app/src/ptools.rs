//! Project tools, mastering, metering and hardware (wave 3, W11): the dock's **Tools** panel and
//! the **Tools** menu, the Rune side of the Qt app's Project tools menu
//! (`ShellCommandMenus::populateProject`, `LibraryCommandMenus::populateProject`), its masking
//! report (`MixerMaskingReport.cpp`), the mixer channel's Hardware I/O and Surround menus
//! (`MixerHardwareMenu.cpp`, `SurroundPanner.cpp`), the loudness readout (`TransportReadouts.cpp`
//! MX-132) and the crash reports.
//!
//! - **Lists** (`ptools_lists.rs`): the Qt app's list surfaces as data; each row action is one engine
//!   command; an action that asks opens its form (the generic command form, W1) with the row's fields
//!   filled in; one that cannot be taken back asks first, naming the row.
//! - **Options**: each of the Project menu's switches as the engine's own choices (its schema's enum,
//!   or on/off), the current value read from the command itself (asked with no arguments it
//!   reports); the menu's form entries open their forms filled with the engine's current values.
//! - **Loudness**: the master's loudness tap drawn (momentary, short-term, integrated, true peak),
//!   armed and disarmed, the reference level, a rendered file measured; auto-mastering (genre and
//!   delivery target from the engine's schema, the run followed as a background job, its candidates
//!   measured).
//! - **Masking**: tick channels, priorities, Report (changes nothing), apply one clash's cut.
//! - **Hardware**: a channel's hardware output, insert and latency ping, its speaker format, the
//!   surround panner drawn as a pad, the downmix options.
//!
//! The engine is the truth: every value shown is the answer to a read made only while its view is
//! shown (the Project panel's read link, W5: `zene_proj.rs`), asked again after any event or answered
//! act; every act is one engine command on the command surface's runner (W1: its own connection,
//! named in the journal mirror when the catalogue says it makes an undo step), and a refusal is shown
//! in the engine's words. No optimistic display: the panel says what was sent until the engine answers.

use serde_json::{Value, json};

use crate::state::*;

pub const NO_TOOLS: &str = "Project tools, mastering, metering and hardware are the engine's: the demo has none (start with --engine-bin)";

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PtView {
    Lists,
    Options,
    Loudness,
    Masking,
    Hardware,
}

impl PtView {
    pub const ALL: [PtView; 5] = [PtView::Lists, PtView::Options, PtView::Loudness, PtView::Masking, PtView::Hardware];
    pub fn id(self) -> &'static str {
        match self {
            PtView::Lists => "lists",
            PtView::Options => "options",
            PtView::Loudness => "loudness",
            PtView::Masking => "masking",
            PtView::Hardware => "hardware",
        }
    }
    pub fn title(self) -> &'static str {
        match self {
            PtView::Lists => "Lists",
            PtView::Options => "Options",
            PtView::Loudness => "Loudness and Mastering",
            PtView::Masking => "Masking Report",
            PtView::Hardware => "Hardware and Surround",
        }
    }
    pub fn parse(id: &str) -> Option<PtView> {
        PtView::ALL.into_iter().find(|v| v.id() == id)
    }
}

/// A switch of the Project menu: the engine's values for `key` of `cmd`, run at once.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Choice {
    pub label: &'static str,
    pub cmd: &'static str,
    pub key: &'static str,
    /// Where the current value is read: (command, field); the command itself when `None`.
    pub read: Option<(&'static str, &'static str)>,
}

const fn ch(label: &'static str, cmd: &'static str, key: &'static str) -> Choice {
    Choice { label, cmd, key, read: None }
}

pub static CHOICES: &[Choice] = &[
    ch("Low-Latency Monitoring", "transport.low_latency", "enabled"),
    ch("Pan Law", "mixer.options", "pan_law"),
    ch("Automation Read", "automation.switches", "read"),
    ch("Automation Write", "automation.switches", "write"),
    ch("Punched Automation Writes", "automation.switches", "punched_writes"),
    ch("Latency-Compensated Automation", "automation.latency_compensation", "enabled"),
    ch("Chase Notes", "transport.midi_options", "chase"),
    ch("Preferred Plug-in Format", "plugin.prefer_format", "format"),
    Choice { label: "Loudness Meter", cmd: "meter.arm", key: "enabled", read: Some(("meter.get_state", "armed")) },
    ch("Control Room: Dim", "monitor.control_room", "dim"),
    ch("Control Room: Mono", "monitor.control_room", "mono"),
    ch("Control Room: Cut", "monitor.control_room", "cut"),
];

/// A form entry or an act of the Project menu: `cmd` with `fixed`; through its form when `ask`,
/// filled with what `defaults` reads (command, field: the reply itself when empty, minus `file`).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Entry {
    pub label: &'static str,
    pub cmd: &'static str,
    pub fixed: &'static str,
    pub ask: bool,
    pub show: bool,
    pub defaults: Option<(&'static str, &'static str)>,
    pub help: &'static str,
}

const fn en(label: &'static str, cmd: &'static str, fixed: &'static str, ask: bool, help: &'static str) -> Entry {
    Entry { label, cmd, fixed, ask, show: false, defaults: None, help }
}

pub static ENTRIES: &[Entry] = &[
    Entry { defaults: Some(("transport.groove", "")), ..en("Global Swing...", "transport.groove", "{}", true, "Every off-beat note of the grid played later by the swing amount; the notes do not move. One undo step") },
    Entry { defaults: Some(("transport.midi_options", "")), ..en("MIDI Playback Offset...", "transport.midi_options", "{}", true, "Start every note this many milliseconds later, to line up a slow instrument (a preference)") },
    Entry { defaults: Some(("monitor.control_room", "")), ..en("Control Room...", "monitor.control_room", "{}", true, "What the speakers get after the master: speaker A/B/C and its trim, dim level (never a render)") },
    Entry { defaults: Some(("project.settings", "")), ..en("Project Settings...", "project.settings", "{}", true, "Tempo, metre, master volume and pitch, document type, with the project's current values filled in") },
    Entry { defaults: Some(("project.metadata", "metadata")), ..en("Project Info...", "project.metadata", "{}", true, "The project's title, artist and other metadata, filled in from the project") },
    en("Collect Media...", "project.collect_media", "{}", true, "Copy every file the project uses into its media folder and point the project at the copies"),
    en("Save as Template...", "project.save_as_template", "{}", true, "Write the session as the default template every new project starts from (Undo restores the old one)"),
    en("Import Tracks...", "project.import_tracks", "{}", true, "Copy tracks (devices, clips, automation) from another project file"),
    en("Hand Off...", "project.handoff", "{}", true, "Write a folder someone else can open: the session, its media and a HANDOFF.json"),
    en("Keep as an Alternative...", "project.alternative_save", "{}", true, "Keep the session as a named alternative of this project"),
    en("Add Subproject...", "project.subproject_add", "{}", true, "Place another project here: rendered onto a new track, linked so it can be rendered again"),
    en("Bounce the Range to a New Track", "render.queue_bounce", r#"{"operation":"range_bounce"}"#, false, "Render the selected range in the background onto a new track (a render queue job)"),
    en("Order the Mixer by Tracks", "mixer.order_by_tracks", "{}", false, "Put the mixer channels in the order of the tracks that use them. One undo step"),
    Entry { show: true, ..en("Find a Channel...", "mixer.find", "{}", true, "The channels whose name holds the text") },
    en("Colour a Group's Channels...", "vca.color_members", "{}", true, "Give every member channel of a VCA group one colour"),
    en("Next Transient", "arrangement.next_transient", "{}", false, "Move the play head to the next hit in the audio"),
    en("Previous Transient", "arrangement.next_transient", r#"{"direction":"previous"}"#, false, "Move the play head to the previous hit in the audio"),
    en("Disarm All Tracks", "record.disarm_all", "{}", false, "Disarm every track"),
    Entry { show: true, ..en("Mastering Status", "mastering.get_state", "{}", false, "The last auto-mastering run: its state and candidates") },
    Entry { show: true, ..en("Loudness Reading", "meter.get_state", "{}", false, "The master's loudness now (the tap must be armed)") },
    Entry { show: true, ..en("Render Through Hardware (Real Time)...", "render.realtime", "{}", true, "Play the song through the audio device so the hardware inserts that are on are heard, and record the master") },
    en("Cue Mixes...", "mixer.cue_master", "{}", true, "A cue mix's level, output and whether it follows the listen bus"),
    en("Interface Channels...", "audio.io_setup", "{}", true, "Name and group the audio interface's channels"),
    // The selected track's instrument opens a file (an .sf2 in Sf2 Player, a .pat in PatMan, an .sfz, a sample),
    // and a sample track gets a test signal (the Qt sample track's Insert Test Signal...): the selected track filled in.
    en("Open a File in the Selected Track's Instrument...", "plugin.open_file", "{}", true, "What the instrument window's Open button does: a SoundFont in Sf2 Player, a GUS patch in PatMan, an .sfz, a sample"),
    en("Insert Test Signal...", "sample.generate", r#"{"position":0,"length":192,"kind":"tone"}"#, true, "A tone, white or pink noise or silence as a new audio clip on the selected sample track (one undo step)"),
];

/// A question before an act that cannot be taken back.
#[derive(Clone, Debug, PartialEq)]
pub struct Ask {
    pub text: String,
    pub cmd: String,
    pub args: Value,
    pub label: String,
    pub show: bool,
}

/// The Tools panel's interface state.
#[derive(Clone, Debug, Default)]
pub struct PtState {
    pub view: Option<PtView>,
    pub list: Option<&'static str>,
    pub row: Option<usize>,
    pub find: String,
    pub confirm: Option<Ask>,
    /// Runs from this panel, newest last: (seq, what was asked, the reply matters).
    pub runs: Vec<(u64, String, bool)>,
    /// Masking: ticked channels, their priorities, the report run, the picked clash.
    pub ticked: Vec<String>,
    pub priority: Vec<(String, String)>,
    pub report: Option<u64>,
    pub clash: Option<usize>,
    /// Hardware: the channel shown.
    pub channel: Option<String>,
    /// The pad's point while it is dragged (x, y in -1..1), sent at the release.
    pub pad: Option<(f64, f64)>,
    /// Mastering's chosen genre and delivery target.
    pub genre: Option<String>,
    pub target: Option<String>,
}

impl PtState {
    pub fn view(&self) -> PtView {
        self.view.unwrap_or(PtView::Lists)
    }
    pub fn priority_of(&self, ch: &str) -> &str {
        self.priority.iter().find(|p| p.0 == ch).map_or("middle", |p| p.1.as_str())
    }
    pub fn ran(&mut self, seq: u64, label: String, show: bool) {
        self.runs.push((seq, label, show));
        if self.runs.len() > 24 {
            self.runs.remove(0);
        }
    }
}

/// A Tools panel action from a button, the menu, the command layer or a script.
#[derive(Clone, Debug, PartialEq)]
pub enum PtCmd {
    Show(Option<PtView>),
    List(&'static str),
    Row(usize),
    Act(usize),
    Extra(usize),
    Find(String),
    Confirm(bool),
    /// A switch: (choice index, value).
    Choice(usize, String),
    Entry(usize),
    Arm(bool),
    Reference,
    Measure(Option<String>),
    Genre(String),
    Target(String),
    Master,
    Tick(String),
    Priority(String, String),
    Report,
    Clash(usize),
    Apply,
    Channel(String),
    Output(String),
    Insert(Option<bool>),
    Ping,
    Format(String),
    /// The pad at (x, y): sent with the LFE and spread fields.
    Pan(f64, f64),
    PanOff,
    Downmix(bool),
}

/// The typed fields of this panel live in the Project panel's field store (W5), under `pt.`.
pub fn field_text(s: &App, key: &str) -> String {
    s.proj.text(key).trim().to_string()
}

/// The reads the shown view needs (none while the panel is hidden).
pub fn wants(s: &App) -> Vec<(String, Value)> {
    if !s.show_dock || s.dock_tab != DockTab::Tools {
        return Vec::new();
    }
    let r = |c: &str, a: Value| (c.to_string(), a);
    let file = s.engine.file_info().and_then(|i| i.file).map(|f| f.display().to_string());
    match s.ptools.view() {
        PtView::Lists => s.ptools.list.and_then(crate::ptools_lists::find).map(|l| vec![r(l.list, crate::ptools_lists::list_args(l, file.as_deref(), &s.ptools.find))]).unwrap_or_default(),
        PtView::Options => {
            let mut w: Vec<(String, Value)> = Vec::new();
            for c in CHOICES {
                let (cmd, _) = c.read.unwrap_or((c.cmd, c.key));
                if !w.iter().any(|x| x.0 == cmd) {
                    w.push(r(cmd, json!({})));
                }
            }
            for e in ENTRIES.iter().filter_map(|e| e.defaults) {
                if !w.iter().any(|x| x.0 == e.0) {
                    w.push(r(e.0, json!({})));
                }
            }
            w
        }
        PtView::Loudness => vec![r("meter.get_state", json!({})), r("meter.set_reference", json!({})), r("mastering.get_state", json!({}))],
        PtView::Masking => vec![r("routing.matrix", json!({}))],
        PtView::Hardware => {
            let mut w = vec![r("routing.matrix", json!({})), r("audio.io_list", json!({})), r("mixer.downmix_options", json!({}))];
            if let Some(c) = &s.ptools.channel {
                w.push(r("mixer.hardware_get", json!({"channel": c})));
                w.push(r("mixer.surround_get", json!({"channel": c})));
            }
            w
        }
    }
}

/// A script line of this panel.
pub fn parse(id: &str, rest: &str) -> Result<PtCmd, String> {
    let rest = rest.trim();
    let mut it = rest.split_whitespace();
    let mut nth = || it.next().map(String::from).ok_or(format!("{id}: missing argument"));
    let num = |t: &str| t.parse::<usize>().map_err(|e| format!("{id}: {e}"));
    Ok(match id {
        "pt.show" => PtCmd::Show(Some(PtView::parse(rest).ok_or(format!("pt.show: no view '{rest}'"))?)),
        "pt.list" => PtCmd::List(crate::ptools_lists::find(rest).ok_or(format!("pt.list: no list '{rest}'"))?.id),
        "pt.row" => PtCmd::Row(num(rest)?),
        "pt.act" => PtCmd::Act(num(rest)?),
        "pt.extra" => PtCmd::Extra(num(rest)?),
        "pt.find" => PtCmd::Find(rest.into()),
        "pt.yes" => PtCmd::Confirm(true),
        "pt.no" => PtCmd::Confirm(false),
        "pt.choose" => {
            let label = nth()?;
            let i = CHOICES.iter().position(|c| c.cmd == label || c.label == label).ok_or(format!("pt.choose: no switch '{label}'"))?;
            PtCmd::Choice(i, nth()?)
        }
        "pt.entry" => PtCmd::Entry(ENTRIES.iter().position(|e| e.label.trim_end_matches("...") == rest || e.cmd == rest).ok_or(format!("pt.entry: no entry '{rest}'"))?),
        "pt.arm" => PtCmd::Arm(rest != "off"),
        "pt.measure" => PtCmd::Measure((!rest.is_empty()).then(|| rest.to_string())),
        "pt.master" => PtCmd::Master,
        "pt.tick" => PtCmd::Tick(rest.into()),
        "pt.report" => PtCmd::Report,
        "pt.clash" => PtCmd::Clash(num(rest)?),
        "pt.apply" => PtCmd::Apply,
        "pt.channel" => PtCmd::Channel(rest.into()),
        "pt.format" => PtCmd::Format(rest.into()),
        "pt.pan" => {
            let x: f64 = nth()?.parse().map_err(|e| format!("{id}: {e}"))?;
            let y: f64 = nth()?.parse().map_err(|e| format!("{id}: {e}"))?;
            PtCmd::Pan(x, y)
        }
        _ => return Err(format!("unknown command: {id}")),
    })
}
