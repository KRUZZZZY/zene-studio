//! A reusable table view (wave 4, W16): rows and columns of text with one current cell, row
//! selection, in-place typing, stepping, Insert and Delete, all from the keyboard, named for
//! assistive technology as a grid of rows and cells. It holds no data of its own: the owner hands
//! it a [`Table`] each frame, keeps a [`TableState`], and is told what the person asked for as an
//! [`Ask`] (the owner decides what a typed text means and whether an edit is accepted).
//!
//! Keys on the focused table (the Qt item list's, `src/gui/ItemListPanel.cpp`): arrows move the
//! current cell, Home/End the row's first and last cell (with the primary modifier: the first and
//! last row), Page Up/Down ten rows; F2, Enter or typing edits an editable cell (Enter applies,
//! Escape leaves it as it was); + and - step it; Insert adds an item after the current row; Delete
//! or Backspace removes the selected rows; Shift+Up/Down extends the selection where the table
//! allows several; Escape closes.

use rune::{Cursor, El, GrowthSpec, Key, KeyEvent, TextEdit, Tx, col, row, text_input};

use crate::state::App;
use crate::theme::*;
use crate::ui::label;

/// How many rows Page Up and Page Down move.
pub const PAGE: usize = 10;

#[derive(Clone, Debug, PartialEq)]
pub struct Column {
    pub id: &'static str,
    pub title: &'static str,
    pub editable: bool,
    /// Width in points; the last column takes the rest.
    pub w: f32,
}

#[derive(Clone, Debug, PartialEq)]
pub struct Row {
    /// Stable across reloads (an engine id where there is one): the cursor and the selection follow it.
    pub id: String,
    pub cells: Vec<String>,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Table {
    /// Element key prefix; the focusable grid is `tbl-<key>`.
    pub key: &'static str,
    pub title: String,
    pub columns: Vec<Column>,
    pub rows: Vec<Row>,
    /// Several rows can be selected (Shift+arrows, Shift-click, select all).
    pub multi: bool,
    pub can_insert: bool,
    pub can_remove: bool,
    /// The owner's canvas selection (row ids) when the list follows one: shown as the selection, and
    /// the cursor goes to it when it changes there.
    pub selected: Option<Vec<String>>,
}

#[derive(Default)]
pub struct TableState {
    /// The current row's id and, should that row go, the index it had.
    pub cur: Option<String>,
    pub cur_ix: usize,
    pub col: usize,
    pub sel: Vec<String>,
    /// Where a Shift selection started.
    pub anchor: Option<String>,
    /// The cell being typed into (row id, column) and its text.
    pub edit: Option<(String, usize)>,
    pub text: TextEdit,
    /// The cell to bring into view after the next frame (set by a move).
    pub reveal: bool,
}

/// What the person asked of the table's owner.
#[derive(Clone, Debug, PartialEq)]
pub enum Ask {
    /// The typed `text` for the cell at (`row`, `col`).
    Set { row: String, col: usize, text: String },
    /// + (`1`) or - (`-1`) on an editable cell.
    Step { row: String, col: usize, dir: i32 },
    /// A new item after this row (`None`: the table is empty or has no current row).
    Insert(Option<String>),
    Remove(Vec<String>),
    /// The selection changed from the table (the owner's canvas follows it).
    Select(Vec<String>),
    Close,
}

/// The owner's three hooks: its state, the table as it is now, and what to do with an [`Ask`].
#[derive(Clone, Copy)]
pub struct Hooks {
    pub state: fn(&mut App) -> &mut TableState,
    pub table: fn(&App) -> Option<Table>,
    pub ask: fn(&mut App, Ask),
}

impl Table {
    pub fn row_ix(&self, id: &str) -> Option<usize> {
        self.rows.iter().position(|r| r.id == id)
    }
    pub fn cell(&self, row: &str, col: usize) -> Option<&str> {
        self.rows.get(self.row_ix(row)?)?.cells.get(col).map(String::as_str)
    }
    pub fn grid_key(&self) -> String {
        format!("tbl-{}", self.key)
    }
    pub fn cell_key(&self, row: &str, col: usize) -> String {
        format!("tbl-{}-r{}-c{}", self.key, row, self.columns.get(col).map_or("", |c| c.id))
    }
}

impl TableState {
    /// The current row's index in `tb`: on the canvas's selection when the cursor is not in it, else
    /// the row by id, else the index it had, held inside the table.
    pub fn row(&self, tb: &Table) -> Option<usize> {
        if tb.rows.is_empty() {
            return None;
        }
        if let Some(sel) = tb.selected.as_ref().filter(|v| !v.is_empty() && !self.cur.as_ref().is_some_and(|c| v.contains(c))) {
            if let Some(i) = sel.iter().find_map(|id| tb.row_ix(id)) {
                return Some(i);
            }
        }
        Some(self.cur.as_deref().and_then(|id| tb.row_ix(id)).unwrap_or(self.cur_ix.min(tb.rows.len() - 1)))
    }

    /// Put the cursor on row `i` (held inside the table); `extend` grows the selection from the anchor.
    fn go(&mut self, tb: &Table, i: usize, extend: bool) {
        let Some(last) = tb.rows.len().checked_sub(1) else { return };
        let i = i.min(last);
        let id = tb.rows[i].id.clone();
        if extend && tb.multi {
            // An anchor whose row changed its id (a point moved: its id is its position) is where the cursor was.
            let a = self.anchor.as_deref().and_then(|a| tb.row_ix(a)).unwrap_or(self.cur_ix.min(last));
            self.sel = tb.rows[a.min(i)..=a.max(i)].iter().map(|r| r.id.clone()).collect();
        } else {
            self.anchor = Some(id.clone());
            self.sel = vec![id.clone()];
        }
        self.cur = Some(id);
        self.cur_ix = i;
        self.reveal = true;
    }

    /// Take up the canvas's selection before acting: the rows, and the cursor where `row` shows it.
    pub fn follow(&mut self, tb: &Table) {
        let Some(sel) = &tb.selected else { return };
        if let Some(i) = self.row(tb) {
            if self.cur.as_deref() != Some(tb.rows[i].id.as_str()) {
                self.cur = Some(tb.rows[i].id.clone());
                self.anchor = self.cur.clone();
            }
            self.cur_ix = i;
        }
        self.sel = sel.clone();
    }

    /// The rows an action speaks for: the selection, else the current row.
    pub fn chosen(&self, tb: &Table) -> Vec<String> {
        let sel: Vec<String> = tb.rows.iter().filter(|r| self.sel.contains(&r.id)).map(|r| r.id.clone()).collect();
        if sel.is_empty() { self.row(tb).map(|i| vec![tb.rows[i].id.clone()]).unwrap_or_default() } else { sel }
    }

    fn begin_edit(&mut self, tb: &Table, typed: Option<&str>) -> bool {
        let Some(i) = self.row(tb) else { return false };
        if !tb.columns.get(self.col).is_some_and(|c| c.editable) {
            return false;
        }
        let r = &tb.rows[i];
        self.text = TextEdit::new(typed.unwrap_or(r.cells.get(self.col).map_or("", String::as_str)));
        self.text.focused = true;
        self.edit = Some((r.id.clone(), self.col));
        true
    }
}

/// One key on the focused table: whether it was the table's, and what to ask of the owner.
pub fn on_key(tb: &Table, st: &mut TableState, ev: &KeyEvent) -> (bool, Option<Ask>) {
    if st.edit.is_some() {
        return (false, None);
    }
    let primary = ev.mods.ctrl || ev.mods.cmd || ev.mods.logo;
    if ev.mods.alt {
        return (false, None);
    }
    st.follow(tb);
    st.col = st.col.min(tb.columns.len().saturating_sub(1));
    let cur = st.row(tb);
    let before = st.sel.clone();
    let last = tb.rows.len().saturating_sub(1);
    let moved = |st: &mut TableState, to: usize| {
        st.go(tb, to, ev.mods.shift);
        (true, (st.sel != before).then(|| Ask::Select(st.sel.clone())))
    };
    let here = || cur.map(|i| tb.rows[i].id.clone());
    match &ev.key {
        Key::Command('a') if primary && tb.multi => {
            st.sel = tb.rows.iter().map(|r| r.id.clone()).collect();
            (true, Some(Ask::Select(st.sel.clone())))
        }
        _ if primary && !matches!(ev.key, Key::Home | Key::End) => (false, None),
        Key::Up => moved(st, cur.map_or(0, |i| i.saturating_sub(1))),
        Key::Down => moved(st, cur.map_or(0, |i| i + 1)),
        Key::PageUp => moved(st, cur.map_or(0, |i| i.saturating_sub(PAGE))),
        Key::PageDown => moved(st, cur.map_or(0, |i| i + PAGE)),
        Key::Home if primary => moved(st, 0),
        Key::End if primary => moved(st, last),
        Key::Left | Key::Home | Key::Right | Key::End => {
            st.col = match ev.key {
                Key::Left => st.col.saturating_sub(1),
                Key::Home => 0,
                Key::Right => (st.col + 1).min(tb.columns.len().saturating_sub(1)),
                _ => tb.columns.len().saturating_sub(1),
            };
            st.reveal = true;
            (true, None)
        }
        Key::Function(2) | Key::Enter => (st.begin_edit(tb, None), None),
        Key::Insert => (true, tb.can_insert.then(|| Ask::Insert(here()))),
        Key::Delete | Key::Backspace => {
            let rows = st.chosen(tb);
            (true, (tb.can_remove && !rows.is_empty()).then_some(Ask::Remove(rows)))
        }
        Key::Text(t) if t == "+" || t == "=" || t == "-" => {
            let editable = tb.columns.get(st.col).is_some_and(|c| c.editable);
            (true, here().filter(|_| editable).map(|row| Ask::Step { row, col: st.col, dir: if t == "-" { -1 } else { 1 } }))
        }
        Key::Text(t) if !t.trim().is_empty() => (st.begin_edit(tb, Some(t)), None),
        Key::Escape => (true, Some(Ask::Close)),
        _ => (false, None),
    }
}

/// The current cell's words for assistive technology ("Start: 1.1.000, row 2 of 14").
pub fn cell_words(tb: &Table, st: &TableState) -> String {
    match st.row(tb) {
        Some(i) => {
            let c = tb.columns.get(st.col);
            format!("{}: {}, row {} of {}{}", c.map_or("", |c| c.title), tb.rows[i].cells.get(st.col).map_or("", String::as_str), i + 1, tb.rows.len(),
                if c.is_some_and(|c| c.editable) { "" } else { ", not editable" })
        }
        None => "no rows".into(),
    }
}

const HELP: &str = "Arrows move; F2, Enter or typing edits a cell; + and - step it; Insert adds an item after this one, Delete removes the selected ones; Escape closes the list.";

fn cell_el(t: &Theme, tb: &Table, st: &TableState, h: Hooks, r: &Row, ci: usize, current: bool, selected: bool) -> El {
    let c = &tb.columns[ci];
    let textv = r.cells.get(ci).cloned().unwrap_or_default();
    let last = ci + 1 == tb.columns.len();
    let base = row().key(tb.cell_key(&r.id, ci)).h(TARGET).px(6.0).center_y().role("gridcell").label(format!("{}: {}", c.title, textv)).focus_selected(selected).read_only(!c.editable);
    let base = if last { base.grow(1.0).min_w(c.w) } else { base.w(c.w) };
    let base = if current { base.border(2.0, t.accent) } else { base.border_sides([0.0, 1.0, 0.0, 0.0], t.line) };
    if st.edit.as_ref().is_some_and(|e| e.0 == r.id && e.1 == ci) {
        let grid = tb.grid_key();
        let input = text_input(&st.text, T_NUM).key(format!("tbl-{}-edit", tb.key)).single_line().grow(1.0).min_w(0.0).color(t.text).caret(t.accent, t.accent.alpha(0.3))
            .label(format!("{} of row {}", c.title, r.id)).autofocus()
            .on_edit(move |s: &mut App| &mut (h.state)(s).text)
            .on_input_key(move |s: &mut App, ev: &KeyEvent, tx: &mut Tx| {
                let done = match ev.key {
                    Key::Enter => true,
                    Key::Escape => false,
                    _ => return false,
                };
                let st = (h.state)(s);
                let cell = st.edit.take();
                let text = st.text.text.clone();
                st.text.focused = false;
                tx.focus(grid.clone(), true);
                if let (true, Some((row, col))) = (done, cell) {
                    (h.ask)(s, Ask::Set { row, col, text });
                }
                true
            });
        return base.fill(t.bg).child(input);
    }
    let (id, style) = (r.id.clone(), if c.editable { T_NUM } else { T_SMALL });
    let grid = tb.grid_key();
    base.cursor(Cursor::Pointer).child(label(textv, style, if c.editable { t.text } else { t.text_dim }).truncate())
        .on_press_tx(move |s: &mut App, tx: &mut Tx| {
            let Some(tb) = (h.table)(s) else { return };
            let shift = tx.mods().shift;
            let st = (h.state)(s);
            st.follow(&tb);
            let before = st.sel.clone();
            st.edit = None;
            st.col = ci;
            if let Some(i) = tb.row_ix(&id) {
                st.go(&tb, i, shift);
            }
            let sel = st.sel.clone();
            tx.focus(grid.clone(), true);
            if sel != before {
                (h.ask)(s, Ask::Select(sel));
            }
        })
}

/// The table: a header row, the rows (only those near the viewport are laid out) and nothing else;
/// the owner adds its own buttons and status line around it.
pub fn view(t: &Theme, tb: &Table, st: &TableState, h: Hooks) -> El {
    let cur = st.row(tb);
    let mut head = row().key(format!("tbl-{}-head", tb.key)).role("row").label("Column titles").h(TARGET).fill(t.bar).border_sides([0.0, 0.0, 1.0, 0.0], t.line);
    for (ci, c) in tb.columns.iter().enumerate() {
        let e = row().key(format!("tbl-{}-h-{}", tb.key, c.id)).px(6.0).center_y().h(TARGET).role("columnheader").label(c.title).child(label(c.title, T_SECTION, t.text_dim));
        head = head.child(if ci + 1 == tb.columns.len() { e.grow(1.0).min_w(c.w) } else { e.w(c.w) });
    }
    let mut body = col().key(format!("tbl-{}-rows", tb.key)).w_full().growth(GrowthSpec::default()).virtualize(TARGET);
    for (i, r) in tb.rows.iter().enumerate() {
        let selected = tb.selected.as_ref().unwrap_or(&st.sel).contains(&r.id);
        let mut line = row().key(format!("tbl-{}-row-{}", tb.key, r.id)).role("row").label(format!("Row {}: {}", i + 1, r.cells.join(", "))).position_in_set(i + 1, tb.rows.len())
            .focus_selected(selected).w_full().h(TARGET).fill(if selected { t.accent.alpha(0.18) } else if i % 2 == 1 { t.control } else { t.panel });
        for ci in 0..tb.columns.len() {
            line = line.child(cell_el(t, tb, st, h, r, ci, cur == Some(i) && st.col == ci, selected));
        }
        body = body.child(line);
    }
    let active = cur.map(|i| tb.cell_key(&tb.rows[i].id, st.col));
    let mut grid = col().key(tb.grid_key()).role("grid").label(tb.title.clone()).description(HELP).a11y_value(cell_words(tb, st)).focusable(true).focus_ring(2.0, 0.0, t.accent)
        .grow(1.0).min_h(TARGET * 3.0).min_w(0.0).fill(t.panel).border(1.0, t.line)
        .on_key(move |s: &mut App, ev: &KeyEvent, tx: &mut Tx| {
            let Some(tb) = (h.table)(s) else { return false };
            let st = (h.state)(s);
            let (mine, ask) = on_key(&tb, st, ev);
            if std::mem::take(&mut st.reveal) {
                if let Some(i) = st.row(&tb) {
                    tx.scroll_into_view(tb.cell_key(&tb.rows[i].id, st.col));
                }
            }
            if let Some(a) = ask {
                (h.ask)(s, a);
            }
            mine
        });
    if let Some(k) = active {
        grid = grid.active_descendant(k);
    }
    grid.child(head).child(col().key(format!("tbl-{}-scroll", tb.key)).grow(1.0).min_h(0.0).w_full().scroll(rune::ScrollSpec { stick_bottom: false }).child(body))
}

/// Whether the key belongs to a focused table (the window's key map leaves it alone then).
pub fn owns(ev: &KeyEvent) -> bool {
    let chord = (ev.mods.ctrl || ev.mods.cmd || ev.mods.logo) && !matches!(ev.key, Key::Command('a') | Key::Home | Key::End);
    !chord && !ev.mods.alt && !matches!(ev.key, Key::Tab | Key::Function(1))
}

#[cfg(test)]
mod tests {
    use super::*;
    use rune::Mods;

    fn tb(n: usize, multi: bool) -> Table {
        let c = |id, title, editable| Column { id, title, editable, w: 80.0 };
        Table { key: "t", title: "Things".into(), columns: vec![c("name", "Name", false), c("start", "Start", true), c("len", "Length", true)],
            rows: (0..n).map(|i| Row { id: format!("r{i}"), cells: vec![format!("n{i}"), format!("{i}"), "4".into()] }).collect(), multi, can_insert: true, can_remove: true, selected: None }
    }
    fn k(key: Key) -> KeyEvent {
        KeyEvent { key, mods: Mods::default() }
    }
    fn shift(key: Key) -> KeyEvent {
        KeyEvent { key, mods: Mods { shift: true, ..Mods::default() } }
    }

    #[test]
    fn the_table_moves_selects_edits_steps_inserts_and_removes_from_the_keyboard() {
        let (t, mut st) = (tb(30, true), TableState::default());
        assert_eq!(on_key(&t, &mut st, &k(Key::Down)), (true, Some(Ask::Select(vec!["r1".into()]))), "the first Down leaves the implicit first row");
        assert_eq!(on_key(&t, &mut st, &k(Key::PageDown)).1, Some(Ask::Select(vec!["r11".into()])));
        assert_eq!(on_key(&t, &mut st, &shift(Key::Down)).1, Some(Ask::Select(vec!["r11".into(), "r12".into()])), "Shift extends from the anchor");
        assert_eq!(st.chosen(&t), vec!["r11".to_string(), "r12".to_string()]);
        assert_eq!(on_key(&t, &mut st, &k(Key::Delete)).1, Some(Ask::Remove(vec!["r11".into(), "r12".into()])));
        // A read-only cell is not typed into or stepped; an editable one is.
        assert_eq!(on_key(&t, &mut st, &k(Key::Function(2))), (false, None), "column 0 is not editable");
        assert_eq!(on_key(&t, &mut st, &k(Key::Text("+".into()))), (true, None));
        on_key(&t, &mut st, &k(Key::Right));
        assert_eq!(on_key(&t, &mut st, &k(Key::Text("-".into()))).1, Some(Ask::Step { row: "r12".into(), col: 1, dir: -1 }));
        assert_eq!(on_key(&t, &mut st, &k(Key::Text("7".into()))), (true, None), "typing starts the edit with what was typed");
        assert_eq!((st.edit.clone(), st.text.text.as_str()), (Some(("r12".to_string(), 1)), "7"));
        assert_eq!(on_key(&t, &mut st, &k(Key::Down)), (false, None), "while a cell is edited the keys are the field's");
        st.edit = None;
        assert!(on_key(&t, &mut st, &k(Key::Enter)).0);
        assert_eq!(st.text.text, "12", "Enter edits what the cell holds");
        st.edit = None;
        assert_eq!(on_key(&t, &mut st, &k(Key::Insert)).1, Some(Ask::Insert(Some("r12".into()))));
        assert_eq!(on_key(&t, &mut st, &k(Key::Escape)).1, Some(Ask::Close));
        // The ends: the row's cells, and with the primary modifier the table's rows.
        on_key(&t, &mut st, &k(Key::End));
        assert_eq!(st.col, 2);
        let ctrl = |key| KeyEvent { key, mods: Mods { ctrl: true, ..Mods::default() } };
        on_key(&t, &mut st, &ctrl(Key::End));
        assert_eq!(st.cur.as_deref(), Some("r29"));
        on_key(&t, &mut st, &k(Key::Down));
        assert_eq!(st.cur.as_deref(), Some("r29"), "held at the last row");
        assert_eq!(on_key(&t, &mut st, &ctrl(Key::Command('a'))).1.map(|a| matches!(a, Ask::Select(v) if v.len() == 30)), Some(true));
        assert_eq!(cell_words(&t, &st), "Length: 4, row 30 of 30");
    }

    #[test]
    fn the_cursor_survives_a_reload_by_id_and_by_place_and_a_single_table_selects_one_row() {
        let (t, mut st) = (tb(5, false), TableState::default());
        on_key(&t, &mut st, &k(Key::Down));
        on_key(&t, &mut st, &shift(Key::Down));
        assert_eq!(st.sel, vec!["r2".to_string()], "Shift does not extend a single-selection table");
        // The rows reorder: the cursor stays on its row by id.
        let mut moved = t.clone();
        moved.rows.swap(2, 4);
        assert_eq!(st.row(&moved), Some(4));
        // Its row goes: the cursor keeps its place, held inside the table.
        let mut gone = t.clone();
        gone.rows.truncate(2);
        assert_eq!(st.row(&gone), Some(1));
        assert_eq!(st.row(&tb(0, false)), None);
        assert_eq!(on_key(&tb(0, false), &mut st, &k(Key::Delete)), (true, None), "nothing to remove in an empty table");
        // A selection made on the canvas is shown, and taken up by the next key.
        let canvas = Table { selected: Some(vec!["r3".to_string()]), ..t.clone() };
        assert_eq!(st.row(&canvas), Some(3), "the cursor shows on the canvas's selection");
        assert_eq!(on_key(&canvas, &mut st, &k(Key::Up)).1, Some(Ask::Select(vec!["r2".into()])), "and moves from there");
        assert!(owns(&k(Key::Delete)) && !owns(&k(Key::Tab)) && !owns(&KeyEvent { key: Key::Command('z'), mods: Mods { ctrl: true, ..Mods::default() } }));
    }
}
