//! The Studio tab's Articulations view (wave 3, W12): the Qt app's articulation map editor
//! (`ArticulationMapEditor.cpp`) for the selected instrument track. The table is the engine's
//! (`track.articulations`): number, name, keyswitch, program, controller and value, each cell typed;
//! New, Duplicate, Move Up, Move Down and Remove. Every change sends the whole list as one
//! `track.articulations_set` with `from` (each entry's place in the old list, 0 for a new one), so the
//! notes follow their articulation when it moves and ask for none when it is removed: one engine undo
//! step, the notes included. What the Qt dialog refuses before sending is refused here in its words (a
//! name is needed and is unique, numbers are 0 to 127 or blank, a value needs a controller, at most 64).

use rune::{El, row};
use serde_json::{Value, json};

use crate::desk::DeskView;
use crate::desk_ui::{btn, column, note};
use crate::state::App;
use crate::studio::{StudioCmd, act, cmd};
use crate::studio_plan::Plan;
use crate::theme::*;
use crate::ui::{button, label, on_cmd};

/// The engine's bound (`NoteConditions::MaxArticulations`); past it the engine refuses too.
pub const MAX: usize = 64;
const COLS: [(&str, &str, f32); 5] = [("name", "Name", 130.0), ("keyswitch", "Keyswitch", 70.0), ("program", "Program", 64.0), ("controller", "Controller", 70.0), ("value", "Value", 56.0)];

/// The selected instrument track: (engine id, name).
pub fn track(s: &App) -> Option<(String, String)> {
    let id = s.focus_track()?;
    let t = s.project.track(id)?;
    (t.kind == crate::model::TrackKind::Instrument).then(|| (format!("trk-{id}"), t.name.clone()))
}

pub fn wants(s: &App) -> Vec<(String, Value)> {
    track(s).map(|(t, _)| vec![("track.articulations".to_string(), json!({"track": t}))]).unwrap_or_default()
}

fn list(s: &App, track: &str) -> Option<Vec<Value>> {
    s.engine.desk()?.get("track.articulations", &json!({"track": track}))?["articulations"].as_array().cloned()
}

fn name_of(v: &Value) -> &str {
    v["name"].as_str().unwrap_or("")
}

fn taken(list: &[Value], name: &str, except: Option<usize>) -> bool {
    list.iter().enumerate().any(|(i, x)| Some(i) != except && name_of(x).eq_ignore_ascii_case(name))
}

fn free_name(list: &[Value], base: String) -> String {
    let mut n = base.clone();
    let mut k = 2;
    while taken(list, &n, None) {
        n = format!("{base} {k}");
        k += 1;
    }
    n
}

const NUMBER: &str = "A keyswitch, program, controller or value is 0 to 127, or blank. Nothing was sent";

/// A typed cell: blank removes the number; a keyswitch may be a key's name (C1).
fn number(col: &str, text: &str) -> Result<Option<i64>, String> {
    let t = text.trim();
    if t.is_empty() {
        return Ok(None);
    }
    let n = match t.parse::<i64>() {
        Ok(n) => n,
        Err(_) if col == "keyswitch" => crate::roll_edit::parse_pitch(t).map_err(|_| NUMBER.to_string())? as i64,
        Err(_) => return Err(NUMBER.into()),
    };
    if (0..=127).contains(&n) { Ok(Some(n)) } else { Err(NUMBER.into()) }
}

fn set_cell(list: &mut [Value], i: usize, col: &str, text: &str) -> Result<(), String> {
    if col == "name" {
        let name = text.trim();
        if name.is_empty() {
            return Err("An articulation needs a name. Nothing was sent".into());
        }
        if taken(list, name, Some(i)) {
            return Err(format!("There is already an articulation called \"{name}\". Nothing was sent"));
        }
        list[i]["name"] = json!(name);
        return Ok(());
    }
    if !COLS.iter().any(|c| c.0 == col) {
        return Err(format!("no articulation column {col}"));
    }
    let v = number(col, text)?;
    let o = list[i].as_object_mut().ok_or("not an articulation")?;
    match v {
        Some(n) => o.insert(col.to_string(), json!(n)),
        None => o.remove(col),
    };
    if col == "value" && v.is_some() && !o.contains_key("controller") {
        return Err("Choose a controller first: the value is what it is set to. Nothing was sent".into());
    }
    if col == "controller" && v.is_none() {
        o.remove("value");
    }
    Ok(())
}

/// The list after `a`, and each new entry's place in the old one (1-based; 0: new).
fn change(s: &App, old: &[Value], a: &str, arg: &str) -> Result<(Vec<Value>, Vec<usize>), String> {
    let mut list = old.to_vec();
    let mut from: Vec<usize> = (1..=old.len()).collect();
    let row = |text: &str| text.parse::<usize>().ok().filter(|i| *i < old.len()).ok_or_else(|| format!("no articulation {text}"));
    let full = || format!("A track holds at most {MAX} articulations. Nothing was sent");
    match a {
        "ar.new" => {
            if list.len() >= MAX {
                return Err(full());
            }
            let wanted = s.studio.text("ar.name").trim().to_string();
            if !wanted.is_empty() && taken(&list, &wanted, None) {
                return Err(format!("There is already an articulation called \"{wanted}\". Nothing was sent"));
            }
            let name = if wanted.is_empty() { free_name(&list, format!("Articulation {}", list.len() + 1)) } else { wanted };
            list.push(json!({"name": name}));
            from.push(0);
        }
        "ar.dup" => {
            let i = row(arg)?;
            if list.len() >= MAX {
                return Err(full());
            }
            let mut copy = list[i].clone();
            copy["name"] = json!(free_name(&list, format!("{} copy", name_of(&list[i]))));
            list.insert(i + 1, copy);
            from.insert(i + 1, 0);
        }
        "ar.up" | "ar.down" => {
            let i = row(arg)?;
            let j = if a == "ar.up" { i.checked_sub(1) } else { Some(i + 1).filter(|j| *j < list.len()) }.ok_or(if a == "ar.up" { "It is already the first" } else { "It is already the last" })?;
            list.swap(i, j);
            from.swap(i, j);
        }
        "ar.remove" => {
            let i = row(arg)?;
            list.remove(i);
            from.remove(i);
        }
        "ar.cell" => {
            let p: Vec<&str> = arg.split('.').collect();
            let [_, i, col] = p[..] else { return Err("ar.cell takes ar.ROW.COLUMN".into()) };
            let i = row(i)?;
            set_cell(&mut list, i, col, s.studio.text(arg))?;
        }
        _ => return Err(format!("no Studio action {a}")),
    }
    Ok((list, from))
}

/// One articulation action as the engine's command, or the reason nothing is sent.
pub fn plan(s: &mut App, a: &str, arg: &str) -> Result<Plan, String> {
    let (track, _) = track(s).ok_or("Select an instrument track first: its articulations are edited here")?;
    let old = list(s, &track).ok_or("The track's articulations are still being read: nothing was sent")?;
    let (new, from) = change(s, &old, a, arg)?;
    if a == "ar.cell" {
        s.studio.texts.retain(|t| t.0 != arg);
    }
    if a == "ar.new" {
        s.studio.set_text("ar.name", "");
    }
    if new == old {
        s.status = "Articulations: nothing changed, nothing sent".into();
        return Ok(None);
    }
    Ok(Some(("artic".into(), "track.articulations_set", json!({"track": track, "articulations": new, "from": from}), "Articulations".into())))
}

fn cell(s: &App, t: &Theme, i: usize, x: &Value, c: (&str, &str, f32)) -> El {
    let key = format!("ar.{i}.{}", c.0);
    if s.studio.editing.as_deref() == Some(key.as_str()) {
        return crate::studio_ui::field(s, t, &key, c.1, "", c.2);
    }
    let shown = match &x[c.0] {
        Value::String(v) => v.clone(),
        Value::Number(n) if c.0 == "keyswitch" => format!("{n} {}", crate::model::pitch_name(n.as_i64().unwrap_or(0).clamp(0, 127) as u8)),
        Value::Number(n) => n.to_string(),
        _ => String::new(),
    };
    let typed = x[c.0].as_str().map(String::from).or(x[c.0].as_i64().map(|n| n.to_string())).unwrap_or_default();
    let words = format!("{} of articulation {}: {}", c.1, i + 1, if shown.is_empty() { "blank" } else { shown.as_str() });
    on_cmd(button(t).key(format!("ar-{i}-{}", c.0)).w(c.2).h(22.0).label(words.clone()).help(format!("{words}. Press to type; Enter sends it")).child(label(if shown.is_empty() { "-".to_string() } else { shown }, T_SMALL, t.text).truncate()),
        cmd(StudioCmd::Edit(Some((key, typed)))))
}

pub fn view(s: &App, t: &Theme, d: &DeskView) -> El {
    let Some((track, name)) = track(s) else {
        return crate::studio_ui::columns(vec![column(t, "ar-none", "Articulations", Some(420.0)).child(note(t, "Select an instrument track: its articulations (what is sent just before a note to switch the instrument: a keyswitch key, a program change, a control change) are edited here."))]);
    };
    let args = json!({"track": track});
    let mut c = column(t, "ar-table", &format!("Articulations of {name}"), Some(760.0));
    let Some(v) = d.get("track.articulations", &args) else { return crate::studio_ui::columns(vec![c.child(crate::studio_ui::pending(t, d, "track.articulations", &args))]) };
    let list = v["articulations"].as_array().cloned().unwrap_or_default();
    c = c.child(crate::studio_ui::status(t, "ar-status", format!("{} of {MAX} articulations. A note asks for one by its number (the piano roll's note properties).", list.len())));
    let mut head = row().gap(4.0).center_y().child(label("#", T_SMALL, t.text_dim).w(22.0));
    for col in COLS {
        head = head.child(label(col.1, T_SMALL, t.text_dim).w(col.2));
    }
    c = c.child(head);
    for (i, x) in list.iter().enumerate() {
        let n = name_of(x).to_string();
        let mut r = row().key(format!("ar-row-{i}")).role("listitem").label(format!("Articulation {}: {n}", i + 1)).gap(4.0).center_y().child(label((i + 1).to_string(), T_SMALL, t.text_dim).w(22.0));
        for col in COLS {
            r = r.child(cell(s, t, i, x, col));
        }
        let ix = i.to_string();
        c = c.child(r.child(btn(t, format!("ar-dup-{i}"), "Duplicate", format!("Copy {n}, right after it"), act("ar.dup", &ix)))
            .child(btn(t, format!("ar-up-{i}"), "Up", format!("Move {n} up; notes that ask for it follow"), act("ar.up", &ix)))
            .child(btn(t, format!("ar-down-{i}"), "Down", format!("Move {n} down; notes that ask for it follow"), act("ar.down", &ix)))
            .child(btn(t, format!("ar-remove-{i}"), "Remove", format!("Remove {n}; notes that asked for it then ask for none"), act("ar.remove", &ix))));
    }
    let done = match crate::studio::outcome(s, "artic").map(|r| &r.state) {
        Some(crate::surface::RunState::Done(v)) if v["notes_remapped"].as_i64().unwrap_or(0) > 0 => crate::studio_ui::status(t, "so-artic", format!("{} note(s) now follow their articulation to its new place.", v["notes_remapped"])),
        _ => crate::studio_ui::outcome(s, t, "artic"),
    };
    let c = c.child(row().gap(4.0).center_y().child(crate::studio_ui::field(s, t, "ar.name", "Name of the new articulation", "name (empty: Articulation N)", 190.0))
        .child(btn(t, "ar-new".into(), "New", "Add an articulation at the end".into(), act("ar.new", "")))
        .child(btn(t, "ar-undo".into(), "Undo", "Undo the last edit (the engine's journal): the map and the notes it moved".into(), crate::command::Command::Undo)))
        .child(done);
    crate::studio_ui::columns(vec![c])
}
