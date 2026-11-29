//! What the engine side of the generic command surface shows the UI (W1): the engine's catalogue,
//! the commands run through it and their outcomes, and the shell panels' reads (background tasks,
//! the undo history's counts and command record, workflows, CPU load). The engine side is
//! `zene_surface.rs`; the UI is `surface_ui.rs` and `shell_ui.rs`. Platform-neutral data only.

use std::collections::{HashMap, HashSet, VecDeque};

use serde_json::Value;

use crate::surface_model::Catalog;

/// Runs kept for the UI (the oldest go first).
pub const MAX_RUNS: usize = 64;

/// Why a command was run, which says where its outcome is shown.
#[derive(Clone, Debug, PartialEq)]
pub enum Purpose {
    /// The generic form: the outcome is shown under the form, structured.
    Form,
    /// A panel's button (Cancel a task, Run a workflow): the outcome is a status sentence, and the
    /// panel's reads are refreshed.
    Action(String),
    /// `control.history_jump` from the undo history: the UI's own history steps are dropped after it.
    Jump,
}

/// A read a shell panel shows, refreshed while the panel is on screen.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub enum ReadKind {
    /// `task.list`: the long jobs (renders, stem splits, mastering, indexing) with progress and Cancel.
    Tasks,
    /// `app.tasks`: every background task (plug-in scans, peak reads too), string ids.
    AppTasks,
    /// `control.undo_depth`: the engine's own counts and bounds.
    UndoDepth,
    /// `control.transactions`: the record of mutating commands, with their classes.
    Transactions,
    /// `workflow.list` and `workflow.status`.
    Workflows,
    WorkflowStatus,
    /// `mixer.cpu_load`: per channel, per instrument, late periods, the audio device.
    CpuLoad,
}

impl ReadKind {
    pub fn command(self) -> &'static str {
        match self {
            ReadKind::Tasks => "task.list",
            ReadKind::AppTasks => "app.tasks",
            ReadKind::UndoDepth => "control.undo_depth",
            ReadKind::Transactions => "control.transactions",
            ReadKind::Workflows => "workflow.list",
            ReadKind::WorkflowStatus => "workflow.status",
            ReadKind::CpuLoad => "mixer.cpu_load",
        }
    }
    /// How often a watched read is asked again, in milliseconds.
    pub fn period_ms(self) -> u64 {
        match self {
            ReadKind::Tasks | ReadKind::AppTasks | ReadKind::UndoDepth | ReadKind::Transactions => 500,
            ReadKind::Workflows | ReadKind::WorkflowStatus | ReadKind::CpuLoad => 1000,
        }
    }
    pub const ALL: [ReadKind; 7] = [ReadKind::Tasks, ReadKind::AppTasks, ReadKind::UndoDepth, ReadKind::Transactions, ReadKind::Workflows, ReadKind::WorkflowStatus, ReadKind::CpuLoad];
}

#[derive(Clone, Debug, PartialEq)]
pub enum RunState {
    /// Waiting for a free runner (at most a few run at once).
    Queued,
    Running,
    Done(Value),
    /// The engine's typed refusal (kind, reason), or the link's own failure (kind "link").
    Failed { kind: String, message: String },
}

#[derive(Clone, Debug, PartialEq)]
pub struct Run {
    pub seq: u64,
    pub cmd: String,
    pub args: Value,
    pub purpose: Purpose,
    pub state: RunState,
    /// Milliseconds from sending to the reply.
    pub took_ms: Option<f64>,
    /// The engine says it changes the project (an undo step); its outcome rereads what it may change.
    pub mutating: bool,
}

impl Run {
    pub fn finished(&self) -> bool {
        matches!(self.state, RunState::Done(_) | RunState::Failed { .. })
    }
    /// The outcome in one sentence for the status line.
    pub fn sentence(&self) -> String {
        let name = crate::surface_model::title_of(&self.cmd);
        match &self.state {
            RunState::Queued => format!("{name}: waiting for a free runner"),
            RunState::Running => format!("{name}: running in the engine (nothing waits for it)"),
            RunState::Done(_) => format!("{name}: done{}", self.took_ms.map_or(String::new(), |ms| format!(" in {ms:.0} ms"))),
            RunState::Failed { kind, message } => format!("{name}: {}", crate::surface_model::refusal(kind, message)),
        }
    }
}

#[derive(Clone, Debug, Default, PartialEq)]
pub enum CatalogState {
    #[default]
    NotAsked,
    Reading,
    Ready(Catalog),
    Failed(String),
}

#[derive(Clone, Debug, Default)]
pub struct SurfaceView {
    pub catalog: CatalogState,
    pub runs: VecDeque<Run>,
    /// The newest answer of each read (`Err`: the engine's refusal, said as it said it).
    pub reads: HashMap<ReadKind, Result<Value, String>>,
    /// The reads a panel on screen asked to follow.
    pub watching: HashSet<ReadKind>,
    /// The project's objects an id field picks from: (kind, engine id, name), from the store.
    pub ids: Vec<(crate::surface_model::IdKind, String, String)>,
    /// Bumped whenever anything here changed (the view re-runs: `SHOWN_SEEN` in `poll`).
    pub version: u64,
}

impl SurfaceView {
    pub fn catalog(&self) -> Option<&Catalog> {
        match &self.catalog {
            CatalogState::Ready(c) => Some(c),
            _ => None,
        }
    }
    pub fn run(&self, seq: u64) -> Option<&Run> {
        self.runs.iter().find(|r| r.seq == seq)
    }
    pub fn read(&self, k: ReadKind) -> Option<&Value> {
        self.reads.get(&k).and_then(|r| r.as_ref().ok())
    }
}

/// What the UI asks of the engine side.
#[derive(Clone, Debug, PartialEq)]
pub enum SurfaceAsk {
    /// Read the catalogue (once per connection; a no-op when it is read or being read).
    Catalog,
    /// Run a command. `Ok(seq)` names the run.
    Run { cmd: String, args: Value, purpose: Purpose },
    /// Follow (or stop following) a read while a panel shows it; following asks for it at once.
    Watch(ReadKind, bool),
    /// Ask for a read now.
    Refresh(ReadKind),
}

/// Commands whose state and history a dedicated Rune path owns. The generic form hands them to that
/// path, so the two never disagree: undo and redo go through the UI's history (`zene_history`), a
/// jump drops the UI's own steps afterwards, project files go through the File commands (unsaved
/// changes are asked about first, the recent list and recovery follow), quitting through the close
/// question.
pub fn dedicated(cmd: &str, args: &Value) -> Option<crate::command::Command> {
    use crate::command::Command as C;
    let path = || args["path"].as_str().filter(|p| !p.is_empty()).map(String::from);
    Some(match cmd {
        "control.undo" => C::Undo,
        "control.redo" => C::Redo,
        "control.quit" => C::Quit,
        "project.new" => C::NewProject,
        "project.open" => match path() {
            Some(p) => C::OpenPath(p),
            None => C::OpenProject,
        },
        "project.save" => match path() {
            Some(p) => C::SaveAsPath(p),
            None => C::SaveProject,
        },
        "transport.play" => C::Play,
        "transport.stop" => C::Stop,
        _ => return None,
    })
}
