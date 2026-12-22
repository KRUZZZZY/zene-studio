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
    /// The project notes (`notes.rs`; Qt's File > Project Notes).
    Notes,
    /// The interface preferences the engine keeps (`ws.rs`): appearance, layouts, key maps.
    Workspace,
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
    /// The project notes: write the typed text into the project (`true`: formatting may be replaced).
    NotesSave(bool),
    NotesRevert,
    /// The Workspace tab (`ws.rs`).
    Ws(crate::ws::WsCmd),
    /// The Library's folder tree, preview output and Save to Library (`lib_tree.rs`).
    Tree(crate::lib_tree::TreeCmd),
    /// The Workspace tab's Launcher, Other Projects and Sync views (`ws_launch.rs`, `ws_engine.rs`).
    More(crate::ws_launch::MoreCmd),
}

#[derive(Default)]
pub struct ListUi {
    pub surface: Surface,
    pub table: TableState,
    /// "Not done: ..." after a refused edit, as the Qt list's status line; empty after a done one.
    pub status: String,
    /// The window's status line as the last list edit left it: when it changes afterwards (the
    /// engine's refusal of that edit arrives), the list's line says it too.
    pub after: Option<String>,
}

#[derive(Default)]
pub struct W16Ui {
    pub list: ListUi,
    pub notes: crate::notes::NotesUi,
    pub ws: crate::ws::WsUi,
    pub tree: crate::lib_tree::TreeUi,
    pub launch: crate::ws_launch::LaunchUi,
}

/// The surfaces a list exists for.
pub const SURFACES: &[Surface] = &Surface::ALL;

/// The shown surface's table, or why there is none ("No clip open").
pub fn list_table(s: &App) -> Result<Table, String> {
    use crate::item_list_more as more;
    match s.w16.list.surface {
        Surface::Clips => Ok(crate::item_list::clips_table(s)),
        Surface::Notes => crate::item_list::notes_table(s).ok_or_else(|| "No clip open: open a MIDI clip in the piano roll (double-click it, or select it and press P)".to_string()),
        Surface::Automation => more::auto_table(s),
        Surface::Controller => more::ctl_table(s),
        Surface::Comp => more::comp_table(s),
        Surface::Xy => more::xy_table(s),
    }
}

/// The desk reads the shown list needs (the XY pad's rack), while the Lists tab shows.
pub fn wants(s: &App) -> Vec<(String, serde_json::Value)> {
    let on = s.show_dock && s.dock_tab == DockTab::W16(Tab::Lists) && s.w16.list.surface == Surface::Xy;
    let mut w: Vec<_> = crate::desk_ui::selected_channel(s).filter(|_| on).map(|c| ("rack.get_state".to_string(), serde_json::json!({"channel": c.1}))).into_iter().collect();
    w.extend(crate::notes::wants(s));
    w.extend(crate::ws::wants(s));
    w.extend(crate::lib_tree::wants(s));
    w.extend(crate::ws_launch::wants(s));
    w
}

/// Once a frame: the notes editor follows the engine's notes. `true` when a view changed.
pub fn poll(s: &mut App) -> bool {
    let tree = crate::lib_tree::poll(s);
    crate::notes::poll(s) || tree
}

/// The tools' reads the shown list needs (the take lanes' comp).
pub fn tool_wants(s: &App) -> Vec<crate::tools::ToolKey> {
    let on = s.show_dock && s.dock_tab == DockTab::W16(Tab::Lists) && s.w16.list.surface == Surface::Comp;
    s.takes_track().filter(|_| on).map(|t| crate::tools::ToolKey::W7(crate::w7::WKey::Comp(t))).into_iter().collect()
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

/// The surface of the canvas in use: the open clip's notes while the piano roll shows, the comp while the
/// take lanes show, the shown parameter's lane in the Arrangement panel, the XY pad in the rack view, else the clips.
fn surface_in_use(s: &App) -> Surface {
    use crate::tools_ui::Panel;
    match s.dock_tab {
        _ if !s.show_dock => Surface::Clips,
        DockTab::PianoRoll if s.pr_clip.is_some() => Surface::Notes,
        DockTab::W4(Panel::Takes) => Surface::Comp,
        DockTab::Arrange if s.arr.param.is_some() => Surface::Automation,
        DockTab::Devices if s.desk.choice("devices-view") == Some("rack") => Surface::Xy,
        _ => Surface::Clips,
    }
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
            W16Cmd::NotesSave(_) | W16Cmd::NotesRevert => self.run_notes(c),
            W16Cmd::Ws(c) => self.run_ws(c),
            W16Cmd::Tree(c) => self.run_tree(c),
            W16Cmd::More(c) => self.run_ws_more(c),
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
            Surface::Automation => crate::item_list_more::auto_ask(self, a),
            Surface::Controller => crate::item_list_more::ctl_ask(self, a),
            Surface::Comp => crate::item_list_more::comp_ask(self, a),
            Surface::Xy => crate::item_list_more::xy_ask(self, a),
        };
        self.w16.list.after = Some(self.status.clone());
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

/// Script lines: `w16.list [SURFACE]`, `w16.list_insert`, `w16.list_remove`, `w16.notes`,
/// `w16.notes_save [sure]`, `w16.notes_revert`.
pub fn parse(id: &str, rest: &str) -> Option<Result<Command, String>> {
    let c = match id {
        "w16.list" if rest.is_empty() => W16Cmd::List(None),
        "w16.list" => match Surface::parse(rest) {
            Some(x) => W16Cmd::List(Some(x)),
            None => return Some(Err(format!("w16.list: no surface {rest} (clips, notes, controller, automation, comp, xy)"))),
        },
        "w16.notes" => W16Cmd::Show(Tab::Notes),
        "w16.notes_save" => W16Cmd::NotesSave(rest == "sure"),
        "w16.notes_revert" => W16Cmd::NotesRevert,
        "w16.list_insert" => W16Cmd::ListInsert,
        "w16.list_remove" => W16Cmd::ListRemove,
        _ => return crate::ws::parse(id, rest).or_else(|| crate::lib_tree::parse(id, rest)),
    };
    Some(Ok(Command::W16(c)))
}
