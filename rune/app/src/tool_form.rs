//! A tool's form (W4): its fields (stepped, cycled, switched, or pressed to type) and its Run
//! button. Every control is a `Command::Tools`, so keys, scripts and the pointer take one path;
//! every node has a role, a name and its value.

use rune::{Cursor, El, col, icon, row};

use crate::command::Command;
use crate::icons;
use crate::state::*;
use crate::theme::*;
use crate::tool_table::{Field, Kind, Tool};
use crate::tools_ui::TCmd;
use crate::ui::{button, entry, icon_button, label, on_cmd, section, toggle};

fn cmd(c: TCmd) -> Command {
    Command::Tools(c)
}

fn key_of(tl: &Tool, fd: &Field) -> String {
    format!("tf-{}-{}", tl.cmd.replace('.', "-"), fd.name.replace('.', "-"))
}

fn edit_field(s: &mut App) -> &mut rune::TextEdit {
    &mut s.tools.edit
}

fn submit(s: &mut App, text: String) -> bool {
    let Some((tool, field)) = s.tools.editing else { return true };
    s.run(cmd(TCmd::Set { tool, field, value: text }));
    true
}

/// How a field's text reads to a person (a switch says on or off; empty says what it means).
fn shown(fd: &Field, text: &str) -> String {
    match fd.kind {
        Kind::Bool => if matches!(text, "true" | "on" | "yes" | "1") { "on".into() } else { "off".into() },
        Kind::Pos | Kind::ClipPos if text.is_empty() => "play head".into(),
        _ if text.is_empty() => "(left out)".into(),
        _ => text.to_string(),
    }
}

fn field_row(s: &App, t: &Theme, tl: &'static Tool, fd: &'static Field) -> El {
    let k = key_of(tl, fd);
    let text = s.tool_text(tl.cmd, fd);
    let r = row().key(format!("{k}-row")).center_y().gap(4.0).h(TARGET + 2.0).child(label(fd.label, T_SMALL, t.text_dim).w(92.0).truncate());
    if s.tools.editing == Some((tl.cmd, fd.name)) {
        return r.child(entry(t, &format!("{k}-entry"), &format!("Type {} for {}", fd.label, tl.title), 120.0, &s.tools.edit, edit_field, submit));
    }
    let name = format!("{} of {}: {}", fd.label, tl.title, shown(fd, &text));
    match fd.kind {
        Kind::Bool => {
            let on = shown(fd, &text) == "on";
            r.child(on_cmd(toggle(t, on, t.accent).key(k).label(name).child(label(if on { "On" } else { "Off" }, T_SMALL, if on { t.on_accent } else { t.text_dim })), cmd(TCmd::Step { tool: tl.cmd, field: fd.name, by: 1 })))
        }
        _ => {
            let stepped = matches!(fd.kind, Kind::Int | Kind::Num | Kind::Choice(_) | Kind::RootIndex);
            let b = |ic: &'static rune::Icon, what: String, kk: String, by: i32| on_cmd(icon_button(t, ic, &what).key(kk).w(20.0).h(20.0), cmd(TCmd::Step { tool: tl.cmd, field: fd.name, by }));
            let value = row().key(k.clone()).grow(1.0).min_w(0.0).h(20.0).px(4.0).radius(3.0).center_y().role("button").focusable(true).cursor(Cursor::Text).hover(t.control_hover).border(1.0, t.line)
                .label(format!("{name}. Press to type")).help(fd.label).child(label(shown(fd, &text), T_NUM_SMALL, t.text).truncate());
            let mut r = r;
            if stepped {
                r = r.child(b(&icons::MINUS, format!("{} down", fd.label), format!("{k}-dec"), -1));
            }
            r = r.child(on_cmd(value, cmd(TCmd::EditField(Some((tl.cmd, fd.name))))));
            if stepped {
                r = r.child(b(&icons::PLUS, format!("{} up", fd.label), format!("{k}-inc"), 1));
            }
            r
        }
    }
}

/// One tool: a row with its title (press to open its form) and Run; open, its fields.
pub fn tool_view(s: &App, t: &Theme, tl: &'static Tool) -> El {
    let open = s.tools.open == Some(tl.cmd);
    let base = tl.cmd.replace('.', "-");
    let what = if open { format!("Hide the settings of {}", tl.title) } else { format!("Show the settings of {}", tl.title) };
    let head = row().center_y().gap(4.0).h(TARGET + 2.0)
        .child(on_cmd(button(t).key(format!("tool-open-{base}")).grow(1.0).min_w(0.0).label(what).help(tl.help).fill(rune::Color::TRANSPARENT)
            .child(icon(if open { &icons::CHEVRON_DOWN } else { &icons::CHEVRON_RIGHT }, 12.0).color(t.text_faint))
            .child(label(tl.title, T_LABEL, t.text).truncate().grow(1.0).min_w(0.0)), cmd(TCmd::Open(if open { None } else { Some(tl.cmd) }))))
        .child(on_cmd(button(t).key(format!("tool-run-{base}")).label(format!("Run {}: {}", tl.title, tl.help)).help(tl.help).border(1.0, t.line).child(label("Run", T_SMALL, t.text)), cmd(TCmd::Run(tl.cmd))));
    let mut c = col().key(format!("tool-{base}")).role("group").label(tl.title).gap(2.0).child(head);
    if open {
        c = c.child(label(tl.help, T_SMALL, t.text_faint).wrap());
        for fd in tl.fields {
            c = c.child(field_row(s, t, tl, fd));
        }
        if let Some(v) = s.engine.tools().and_then(|v| v.last.get(tl.cmd)) {
            c = c.child(label(format!("Last answer: {}", crate::w14_tools::answer(tl.cmd, v).unwrap_or_else(|| crate::tools_panels::answer_text(v))), T_SMALL, t.text_dim).wrap().key(format!("tool-answer-{base}")));
        }
    }
    c
}

/// The tools of these groups, each under its section title.
pub fn groups(s: &App, t: &Theme, groups: &[&str]) -> El {
    let mut c = col().gap(4.0);
    for g in groups {
        c = c.child(section(t, g));
        for tl in crate::tool_table::all().filter(|x| x.group == *g) {
            c = c.child(tool_view(s, t, tl));
        }
    }
    c
}
