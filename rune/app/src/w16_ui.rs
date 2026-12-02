//! The views of the wave-4 shell lane (W16): the Lists dock tab. State and commands: `w16.rs`.

use rune::{El, col, row};

use crate::command::Command;
use crate::desk_ui::{btn, chip, note};
use crate::state::*;
use crate::theme::*;
use crate::ui::label;
use crate::w16::{LIST_HOOKS, SURFACES, Tab, W16Cmd};

fn w(c: W16Cmd) -> Command {
    Command::W16(c)
}

pub fn panel_view(s: &App, t: &Theme, tab: Tab) -> El {
    match tab {
        Tab::Lists => lists_view(s, t),
    }
}

pub fn side_text(s: &App, tab: Tab) -> String {
    match tab {
        Tab::Lists => match crate::w16::list_table(s) {
            Ok(tb) => format!("{}: {} row{}", tb.title, tb.rows.len(), if tb.rows.len() == 1 { "" } else { "s" }),
            Err(why) => why,
        },
    }
}

/// The item list: the surface chooser, the table, Insert / Delete / Close and the status line.
pub fn lists_view(s: &App, t: &Theme) -> El {
    let l = &s.w16.list;
    let mut chips = row().key("list-surfaces").role("radiogroup").label("List of").gap(4.0).center_y().child(label("List of", T_SMALL, t.text_dim));
    for x in SURFACES {
        chips = chips.child(chip(t, format!("list-of-{}", x.id()), x.word(), format!("List of: {}", x.word()), l.surface == *x, w(W16Cmd::List(Some(*x)))));
    }
    let table = crate::w16::list_table(s);
    let (ins, del) = table.as_ref().map_or((false, false), |tb| (tb.can_insert, tb.can_remove));
    let mut bar = row().gap(6.0).center_y().child(chips).child(row().grow(1.0));
    if ins {
        bar = bar.child(btn(t, "list-insert".into(), "Insert", "Add an item after the current one (Insert)".into(), w(W16Cmd::ListInsert)));
    }
    if del {
        bar = bar.child(btn(t, "list-delete".into(), "Delete", "Remove the selected items (Delete)".into(), w(W16Cmd::ListRemove)));
    }
    bar = bar.child(btn(t, "list-close".into(), "Close", "Close the list (Escape)".into(), w(W16Cmd::ListClose)));
    let body = match &table {
        Ok(tb) => crate::table::view(t, tb, &l.table, LIST_HOOKS),
        Err(why) => col().grow(1.0).child(note(t, why.clone())),
    };
    let status = row().key("list-status").role("status").label("List status").h(TARGET).center_y().child(label(l.status.clone(), T_SMALL, t.text));
    col().key("lists-panel").role("region").label("Item list").grow(1.0).min_h(0.0).w_full().padding(8.0).gap(6.0).fill(t.panel).child(bar).child(body).child(status)
}
