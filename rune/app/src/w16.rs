//! The shell, wave 4 (W16): the item lists beside the canvases (`item_list.rs`, on the reusable
//! table of `table.rs`), and this lane's dock tabs, commands and script lines. Views: `w16_ui.rs`.

use crate::command::Command;
use crate::item_list::Surface;
use crate::state::*;
use crate::table::{Ask, Hooks, Table, TableState};

/// The dock tabs this lane adds.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Tab {
    /// The item lists: a canvas's items as an editable table (Qt's List button, `window.item_list`).
    Lists,
}

#[derive(Clone, Debug, PartialEq)]
pub enum W16Cmd {
    Show(Tab),
    /// Open the list of a surface (`None`: of the canvas in use), or close it when it shows already.
    List(Option<Surface>),
    /// The list's Insert and Delete buttons (the keys go through the table).
    ListInsert,
    ListRemove,
    ListClose,
}

#[derive(Default)]
pub struct ListUi {
    pub surface: Surface,
    pub table: TableState,
    /// "Not done: ..." after a refused edit, as the Qt list's status line; empty after a done one.
    pub status: String,
}

#[derive(Default)]
pub struct W16Ui {
    pub list: ListUi,
}

/// The surfaces a list exists for.
pub const SURFACES: &[Surface] = &[Surface::Clips, Surface::Notes];

/// The shown surface's table, or why there is none ("No clip open").
pub fn list_table(s: &App) -> Result<Table, String> {
    match s.w16.list.surface {
        Surface::Clips => Ok(crate::item_list::clips_table(s)),
        Surface::Notes => crate::item_list::notes_table(s).ok_or_else(|| "No clip open: open a MIDI clip in the piano roll (double-click it, or select it and press P)".to_string()),
        other => Err(format!("The {} list is not built", other.word())),
    }
}

fn hook_state(s: &mut App) -> &mut TableState {
    &mut s.w16.list.table
}
fn hook_table(s: &App) -> Option<Table> {
    list_table(s).ok()
}
fn hook_ask(s: &mut App, a: Ask) {
    s.list_ask(a);
}
pub const LIST_HOOKS: Hooks = Hooks { state: hook_state, table: hook_table, ask: hook_ask };

/// The surface of the canvas in use: the open clip's notes while the piano roll shows, else the clips.
fn surface_in_use(s: &App) -> Surface {
    if s.show_dock && s.dock_tab == DockTab::PianoRoll && s.pr_clip.is_some() { Surface::Notes } else { Surface::Clips }
}

impl App {
    pub fn run_w16(&mut self, c: W16Cmd) {
        match c {
            W16Cmd::Show(tab) => self.w10_show(DockTab::W16(tab)),
            W16Cmd::List(surface) => {
                let want = surface.unwrap_or_else(|| surface_in_use(self));
                let showing = self.show_dock && self.dock_tab == DockTab::W16(Tab::Lists);
                if showing && (surface.is_none() || self.w16.list.surface == want) {
                    return self.list_ask(Ask::Close);
                }
                if self.w16.list.surface != want {
                    self.w16.list = ListUi { surface: want, ..Default::default() };
                }
                self.dock_tab = DockTab::W16(Tab::Lists);
                self.show_dock = true;
                self.status = format!("List: {} (arrows move, F2 or typing edits, + and - step, Insert, Delete, Escape closes)", want.word());
            }
            W16Cmd::ListInsert => {
                if let Ok(tb) = list_table(self) {
                    self.w16.list.table.follow(&tb);
                    let after = self.w16.list.table.row(&tb).map(|i| tb.rows[i].id.clone());
                    self.list_ask(Ask::Insert(after));
                }
            }
            W16Cmd::ListRemove => {
                if let Ok(tb) = list_table(self) {
                    self.w16.list.table.follow(&tb);
                    let rows = self.w16.list.table.chosen(&tb);
                    if !rows.is_empty() {
                        self.list_ask(Ask::Remove(rows));
                    }
                }
            }
            W16Cmd::ListClose => self.list_ask(Ask::Close),
        }
    }

    /// What the list asked for, run as the canvas's own edit; a refusal is said in the list.
    pub fn list_ask(&mut self, a: Ask) {
        if a == Ask::Close {
            if self.show_dock && self.dock_tab == DockTab::W16(Tab::Lists) {
                self.show_dock = false;
            }
            return;
        }
        let selecting = matches!(a, Ask::Select(_));
        let done = match self.w16.list.surface {
            Surface::Clips => crate::item_list::clips_ask(self, a),
            Surface::Notes => crate::item_list::notes_ask(self, a),
            other => Err(format!("the {} list is not built", other.word())),
        };
        match done {
            Ok(()) if selecting => {}
            Ok(()) => self.w16.list.status.clear(),
            Err(why) => {
                self.w16.list.status = format!("Not done: {why}");
                self.status = self.w16.list.status.clone();
            }
        }
    }
}

/// Script lines: `w16.list [SURFACE]`, `w16.list_key ROW COLUMN TEXT` (type into a cell),
/// `w16.list_insert`, `w16.list_remove`.
pub fn parse(id: &str, rest: &str) -> Option<Result<Command, String>> {
    let c = match id {
        "w16.list" if rest.is_empty() => W16Cmd::List(None),
        "w16.list" => match Surface::parse(rest) {
            Some(x) => W16Cmd::List(Some(x)),
            None => return Some(Err(format!("w16.list: no surface {rest} (clips, notes, controller, automation, comp, xy)"))),
        },
        "w16.list_insert" => W16Cmd::ListInsert,
        "w16.list_remove" => W16Cmd::ListRemove,
        _ => return None,
    };
    Some(Ok(Command::W16(c)))
}
