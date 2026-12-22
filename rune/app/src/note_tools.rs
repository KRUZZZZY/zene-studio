//! The piano roll's note properties and note tools in the inspector (W4). Properties are the
//! engine's `note.list` fields the UI model does not carry (pan, probability, mute, release
//! velocity), shown for the selection and changed for every selected note in ONE `note.edit` (one
//! engine undo step); slide is set the same way (`note.list` does not report it: see the README).
//! Below them, every note tool (`tool_table`), each one engine command on the selection or, with
//! nothing selected, the whole clip. The lane under the notes can show any of the properties.

use rune::{El, col, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::state::*;
use crate::theme::*;
use crate::tool_table::NOTE_GROUPS;
use crate::tools::{ToolAsk, ToolEdit, ToolKey};
use crate::tools_ui::{Lane, TCmd, eid};
use crate::ui::{button, label, on_cmd, section, toggle};

/// One `note.edit` setting `field` on every selected note (`None`: nothing selected or unnamed).
pub fn set_all(s: &App, field: &str, value: Value, label: &'static str) -> Result<Command, String> {
    let (clip, _, _) = s.pr_geometry().ok_or("Open a MIDI clip first")?;
    if s.sel_notes.is_empty() {
        return Err("Select notes first".into());
    }
    let edits: Vec<Value> = s.sel_notes.iter().map(|n| eid(*n).map(|id| json!({"note": id, field: value.clone()}))).collect::<Result<_, _>>()?;
    let e = ToolEdit::new("note.edit", json!({"edits": edits})).on_clip(clip);
    Ok(Command::Tools(TCmd::Ask(ToolAsk::Edit(e), Some(label))))
}

/// The selection's value of a `note.list` field: one value, "mixed", or "?" before it was read.
fn common(s: &App, field: &str) -> Option<Option<Value>> {
    let (clip, _, _) = s.pr_geometry()?;
    let v = s.engine.tools()?;
    let vals: Vec<Option<&Value>> = s.sel_notes.iter().map(|n| v.note_row(clip, *n).map(|r| &r[field])).collect();
    if vals.iter().any(|x| x.is_none()) {
        return None;
    }
    let first = vals[0].cloned();
    Some(if vals.iter().all(|x| x.cloned() == first) { first } else { None })
}

fn prop_row(s: &App, t: &Theme, name: &str, field: &'static str, steps: &[(&'static str, Value)], key: &str) -> El {
    let shown = match common(s, field) {
        None => "?".to_string(),
        Some(None) => "mixed".into(),
        Some(Some(v)) => v.to_string(),
    };
    let mut r = row().key(format!("np-{key}")).center_y().gap(4.0).h(TARGET + 2.0).child(label(name, T_SMALL, t.text_dim).w(70.0)).child(label(shown.clone(), T_NUM_SMALL, t.text).w(44.0));
    for (txt, v) in steps.iter().cloned() {
        let what = format!("{name} of the selected notes: {txt} (now {shown}); one undo step");
        let c = set_all(s, field, v, "Change note property");
        let b = button(t).key(format!("np-{key}-{}", txt.replace(' ', "").replace('%', "pc"))).label(what.clone()).help(what).px(5.0).child(label(txt, T_SMALL, t.text));
        r = r.child(match c { Ok(c) => on_cmd(b, c), Err(_) => b.fill(t.panel) });
    }
    r
}

pub fn section_view(s: &App, t: &Theme) -> El {
    let mut c = col().key("note-tools").gap(4.0).child(el_line(t));
    if s.engine.tools().is_none() {
        return c.child(label("Note properties and tools need the engine (start with --engine-bin)", T_SMALL, t.text_faint).wrap());
    }
    // The lane under the notes.
    let mut lanes = row().key("lane-choice").role("radiogroup").label("The lane under the notes").gap(3.0).flex_wrap().child(label("Lane", T_SMALL, t.text_dim));
    for l in Lane::ALL {
        let on = s.tools.lane == l;
        lanes = lanes.child(on_cmd(toggle(t, on, t.accent).key(format!("chip-lane-{}", l.field().0)).role("radio").label(format!("Lane shows {}", l.name())).child(label(l.name(), T_SMALL, if on { t.on_accent } else { t.text_dim })), Command::Tools(TCmd::Lane(l))));
    }
    c = c.child(lanes);
    if !s.sel_notes.is_empty() {
        c = c.child(section(t, "Note properties"))
            .child(prop_row(s, t, "Pan", "pan", &[("L", json!(-100)), ("C", json!(0)), ("R", json!(100))], "pan"))
            .child(prop_row(s, t, "Probability", "probability", &[("25%", json!(0.25)), ("50%", json!(0.5)), ("100%", json!(1.0))], "prob"))
            .child(prop_row(s, t, "Muted", "muted", &[("Mute", json!(1)), ("Unmute", json!(0))], "mute"))
            .child(prop_row(s, t, "Release vel.", "release_velocity", &[("none", json!(-1)), ("64", json!(64)), ("127", json!(127))], "rel"));
        let mut slide = row().key("np-slide").gap(4.0).child(label("Slide", T_SMALL, t.text_dim).w(70.0));
        for (txt, v) in [("Mark slide", 1), ("Clear slide", 0)] {
            if let Ok(cmd) = set_all(s, "slide", json!(v), "Change slide") {
                slide = slide.child(on_cmd(button(t).key(format!("np-slide-{v}")).label(format!("{txt} on the selected notes (one undo step)")).child(label(txt, T_SMALL, t.text)), cmd));
            }
        }
        c = c.child(slide);
    }
    if let Some(cl) = s.pr_geometry().map(|g| g.0) {
        if let Some(lanes) = s.engine.tools().and_then(|v| v.get(&ToolKey::Controllers(cl))).and_then(|v| v["lanes"].as_array()) {
            let names = lanes.iter().map(|l| format!("{} ({} points)", l["lane"].as_str().unwrap_or("?"), l["points"].as_array().map_or(0, |p| p.len()))).collect::<Vec<_>>().join(", ");
            c = c.child(label(format!("Controller lanes: {}", if names.is_empty() { "none".into() } else { names }), T_SMALL, t.text_dim).wrap().key("np-controllers"));
        }
    }
    let scope = if s.sel_notes.is_empty() { "the whole clip (nothing selected)".to_string() } else { format!("the {} selected notes", s.sel_notes.len()) };
    let (on, clips) = (s.tools.across, crate::w18_tools::across_clips(s).len());
    let scope = if on { format!("the open clip and every selected MIDI clip ({clips} in all)") } else { scope };
    let across = on_cmd(toggle(t, on, t.accent).key("nt-across").role("switch").checked(on).label("Selected clips: run the note tools on every selected MIDI clip")
        .child(label("Selected clips", T_SMALL, if on { t.on_accent } else { t.text_dim })), Command::Tools(TCmd::Across));
    c.child(section(t, "Note tools")).child(row().child(across)).child(label(format!("Each runs once on {scope}: one engine step."), T_SMALL, t.text_faint).wrap())
        .child(crate::tool_form::groups(s, t, NOTE_GROUPS))
}

fn el_line(t: &Theme) -> El {
    rune::el().h(1.0).my(2.0).fill(t.line)
}
