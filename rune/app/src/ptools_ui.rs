//! The dock's Tools panel (wave 3, W11): the view chooser, the lists (`ptools_lists.rs`), the
//! options, the results of this panel's runs and the question before an act that cannot be taken
//! back. Loudness, masking and hardware are `ptools_ui2.rs`.

use rune::{El, col, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk_ui::{btn, chip, column, note};
use crate::ptools::*;
use crate::ptools_lists as lists;
use crate::state::*;
use crate::surface::RunState;
use crate::theme::*;
use crate::ui::label;

pub fn pt(c: PtCmd) -> Command {
    Command::Pt(c)
}

pub fn side_text(s: &App) -> String {
    if s.engine.surface().is_none() {
        return NO_TOOLS.into();
    }
    match (s.ptools.view(), s.ptools.list.and_then(lists::find)) {
        (PtView::Lists, Some(l)) => format!("Tools: {}", l.title),
        (v, _) => format!("Tools: {}", v.title()),
    }
}

/// The engine's answer to `cmd` (as last read), or why there is none yet.
pub fn read<'a>(s: &'a App, cmd: &str, args: &Value) -> Result<&'a Value, String> {
    let v = s.engine.proj().ok_or(NO_TOOLS.to_string())?;
    v.get(cmd, args).ok_or_else(|| v.failure(cmd, args).map_or("Reading the engine's answer ...".to_string(), |f| format!("The engine refused: {f}")))
}

pub fn view(s: &App, t: &Theme) -> El {
    let body = row().key("tools-panel").role("region").label("Project tools").grow(1.0).min_h(0.0).w_full().gap(1.0).fill(t.line);
    if s.engine.surface().is_none() {
        return body.child(col().grow(1.0).padding(14.0).fill(t.panel).child(label(NO_TOOLS, T_BODY, t.text_dim).wrap()));
    }
    let v = s.ptools.view();
    let mut chooser = col().key("pt-chooser").role("radiogroup").label("Tools view").w(176.0).h_full().padding(6.0).gap(3.0).fill(t.panel).scroll(rune::ScrollSpec { stick_bottom: false });
    for x in PtView::ALL {
        chooser = chooser.child(chip(t, format!("pt-view-{}", x.id()), x.title(), format!("Show {}", x.title()), v == x, pt(PtCmd::Show(Some(x)))));
    }
    let content = match v {
        PtView::Lists => lists_view(s, t),
        PtView::Options => options_view(s, t),
        PtView::Loudness => crate::ptools_ui2::loudness_view(s, t),
        PtView::Masking => crate::ptools_ui2::masking_view(s, t),
        PtView::Hardware => crate::ptools_ui2::hardware_view(s, t),
    };
    let mut right = col().grow(1.0).min_w(0.0).h_full();
    if let Some(q) = &s.ptools.confirm {
        right = right.child(row().key("pt-confirm").role("alertdialog").label(q.text.clone()).w_full().gap(8.0).padding(6.0).fill(t.bg).center_y()
            .child(label(q.text.clone(), T_SMALL, t.text).wrap().grow(1.0).min_w(0.0))
            .child(btn(t, "pt-confirm-no".into(), "No", "No: change nothing".into(), pt(PtCmd::Confirm(false))))
            .child(btn(t, "pt-confirm-yes".into(), "Yes", "Yes: carry it out".into(), pt(PtCmd::Confirm(true)))));
    }
    body.child(chooser).child(right.child(row().key("pt-content").grow(1.0).min_h(0.0).w_full().gap(1.0).scroll_x().child(content).child(results(s, t))))
}

/// The outcome of a run in one line: the engine's reply in a few words, or its refusal.
pub fn outcome_words(s: &App, seq: u64, label_: &str, show: bool) -> (String, bool) {
    let Some(r) = s.engine.surface().and_then(|v| v.run(seq)) else { return (format!("{label_}: sent"), false) };
    match &r.state {
        RunState::Done(v) if show => (format!("{label_}: {}", crate::proj_ui::summary(v)), false),
        RunState::Done(_) => (format!("{label_}: done"), false),
        RunState::Failed { kind, message } => (format!("{label_}: {}", crate::surface_model::refusal(kind, message)), true),
        _ => (r.sentence(), false),
    }
}

/// The Results log (as the Qt list dialog keeps one): this panel's runs, newest first.
fn results(s: &App, t: &Theme) -> El {
    let mut c = column(t, "pt-results", "Results", Some(250.0));
    if s.ptools.runs.is_empty() {
        return c.child(note(t, "Nothing run from this panel yet. Each act is one engine command; its outcome, or the engine's refusal in its own words, shows here."));
    }
    for (i, (seq, what, show)) in s.ptools.runs.iter().rev().take(12).enumerate() {
        let (words, failed) = outcome_words(s, *seq, what, *show);
        c = c.child(label(words.clone(), T_SMALL, if failed { t.mute } else { t.text_dim }).wrap().key(format!("pt-result-{i}")).role("status").label(words));
    }
    c
}

fn lists_view(s: &App, t: &Theme) -> El {
    let mut pick = column(t, "pt-lists", "Lists", Some(170.0));
    for l in lists::LISTS {
        pick = pick.child(chip(t, format!("pt-list-{}", l.id), l.title, format!("Show the {}", l.title), s.ptools.list == Some(l.id), pt(PtCmd::List(l.id))));
    }
    let Some(l) = s.ptools.list.and_then(lists::find) else {
        return row().h_full().gap(1.0).child(pick).child(column(t, "pt-list", "List", Some(420.0)).child(note(t, "Pick a list: each row's actions are the engine's commands, as in the Qt app's Project menu.")));
    };
    row().h_full().gap(1.0).child(pick).child(table(s, t, l))
}

fn table(s: &App, t: &Theme, l: &'static lists::ListSpec) -> El {
    let file = s.engine.file_info().and_then(|i| i.file).map(|f| f.display().to_string());
    let args = lists::list_args(l, file.as_deref(), &s.ptools.find);
    let mut c = column(t, "pt-list", l.title, Some(470.0));
    c = c.child(row().gap(4.0).center_y().child(label("Find:", T_SMALL, t.text_dim))
        .child(crate::proj_ui::field(s, t, "pt.find", "Find", if l.filter_arg.is_some() { "the engine's own search" } else { "filter the rows" }, 180.0))
        .child(btn(t, "pt-find".into(), "Find", format!("Find in the {}", l.title), pt(PtCmd::Find(s.proj.text("pt.find").to_string())))));
    let listed = match read(s, l.list, &args) {
        Ok(v) => v,
        Err(e) => return c.child(note(t, e)),
    };
    let sum = lists::summary(l, listed);
    if !sum.is_empty() {
        c = c.child(label(sum, T_SMALL, t.text_dim).wrap().key("pt-summary"));
    }
    let rows = lists::rows(l, listed);
    let cols = lists::columns(l, &rows);
    let find = if l.filter_arg.is_some() { "" } else { s.ptools.find.as_str() };
    let shown: Vec<&Value> = rows.iter().filter(|r| lists::matches(r, &cols, find)).collect();
    c = c.child(label(format!("{} row(s)", shown.len()), T_SMALL, t.text_faint).key("pt-count"));
    let mut grid = col().key("pt-rows").role("listbox").label(format!("{} rows", l.title)).focus_group().gap(1.0).w_full();
    for (i, r) in shown.iter().take(200).enumerate() {
        let text = cols.iter().map(|k| lists::cell(&r[k.as_str()])).filter(|x| !x.is_empty()).collect::<Vec<_>>().join("  |  ");
        let on = s.ptools.row == Some(i);
        grid = grid.child(chip(t, format!("pt-row-{i}"), &text, format!("Row {} of {}: {text}", i + 1, shown.len()), on, pt(PtCmd::Row(i))).role("option").w_full());
    }
    c = c.child(grid);
    if shown.is_empty() {
        c = c.child(note(t, "The engine lists nothing here."));
    }
    let mut acts = row().w_full().flex_wrap().gap(3.0);
    for (i, a) in l.actions.iter().enumerate() {
        acts = acts.child(btn(t, format!("pt-act-{i}"), a.label, format!("{} the selected row ({})", a.label.trim_end_matches("..."), a.cmd), pt(PtCmd::Act(i))));
    }
    for (i, e) in l.extras.iter().enumerate() {
        acts = acts.child(btn(t, format!("pt-extra-{i}"), e.label, format!("{} ({})", e.label.trim_end_matches("..."), e.cmd), pt(PtCmd::Extra(i))));
    }
    c.child(acts)
}

/// A switch's current value: read from the command (or its read), shown as the engine's value.
fn current(s: &App, c: &Choice) -> Option<String> {
    let (cmd, key) = c.read.unwrap_or((c.cmd, c.key));
    let v = s.engine.proj()?.get(cmd, &json!({}))?;
    Some(match &v[key] {
        Value::Bool(b) => (if *b { "on" } else { "off" }).to_string(),
        Value::String(x) => x.clone(),
        Value::Null => return None,
        x => x.to_string(),
    })
}

fn options_view(s: &App, t: &Theme) -> El {
    let mut sw = column(t, "pt-options", "Switches", Some(430.0));
    for (i, c) in CHOICES.iter().enumerate() {
        let now = current(s, c);
        let values = s.choice_values(c);
        let mut r = row().key(format!("pt-choice-{i}")).role("radiogroup").label(format!("{}: {}", c.label, now.clone().unwrap_or_else(|| "reading".into()))).w_full().flex_wrap().gap(3.0).center_y()
            .child(label(format!("{}:", c.label), T_SMALL, t.text_dim).w(170.0));
        if values.is_empty() {
            r = r.child(label("reading the engine's choices ...", T_SMALL, t.text_faint));
        }
        for v in values {
            let on = now.as_deref() == Some(v.as_str()) || (v.is_empty() && now.as_deref() == Some(""));
            let shown = if v.is_empty() { "every format" } else { v.as_str() };
            r = r.child(chip(t, format!("pt-choice-{i}-{}", if v.is_empty() { "all" } else { v.as_str() }), shown, format!("{}: {shown}", c.label), on, pt(PtCmd::Choice(i, v.clone()))));
        }
        sw = sw.child(r);
    }
    let mut en = column(t, "pt-entries", "Project menu", Some(300.0));
    for (i, e) in ENTRIES.iter().enumerate() {
        en = en.child(btn(t, format!("pt-entry-{i}"), e.label, format!("{}: {}", e.label.trim_end_matches("..."), e.help), pt(PtCmd::Entry(i))).w_full());
    }
    row().h_full().gap(1.0).child(sw).child(en)
}
