//! The clip launcher (W4): the engine's Session View grid (`session.get_state`), columns are song
//! tracks and rows scenes. A cell shows what the engine says it holds and whether it is queued or
//! playing (read again every 250 ms while the tab is shown: launches start on the audio thread with
//! no event). Launch, stop, scene launch and stop all are the engine's commands, not journalled; a
//! cell's content, the grid size, scene names and quantisation are journalled edits (one undo step
//! each). The picked cell's editor and the launcher's settings are forms (`tool_form`).

use rune::{Cursor, El, col, icon, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::icons;
use crate::state::*;
use crate::theme::*;
use crate::tool_table::{CELL_GROUPS, LAUNCHER_GROUPS};
use crate::tools::{ToolAsk, ToolKey};
use crate::tools_ui::TCmd;
use crate::ui::{button, label, on_cmd, toggle};

const CELL_W: f32 = 112.0;
const CELL_H: f32 = 26.0;

fn ask(cmd: &'static str, args: Value) -> Command {
    Command::Tools(TCmd::Ask(ToolAsk::Do { cmd, args, refresh: vec![ToolKey::Session, ToolKey::Follow] }, None))
}

/// The side line beside the dock's tabs.
pub fn side_text(s: &App) -> String {
    let Some(v) = s.engine.tools().and_then(|v| v.get(&ToolKey::Session)) else { return "Clip launcher: the engine's Session View".into() };
    let playing = v["columns"].as_array().map_or(0, |c| c.len());
    format!("{} columns x {} scenes · launch on {} · {} cells · {playing} columns active", v["grid"]["tracks"], v["grid"]["scenes"], v["quantisation"].as_str().unwrap_or("?"), v["grid"]["clips"])
}

/// What one column's engine state says about the cell at `scene`: launching, playing, stopping.
fn cell_state(v: &Value, col: usize, scene: usize) -> Option<String> {
    v["columns"].as_array()?.iter().find(|c| c["track"].as_u64().or(c["column"].as_u64()) == Some(col as u64) && c["scene"].as_u64() == Some(scene as u64))
        .map(|c| c["phase"].as_str().or(c["state"].as_str()).unwrap_or("playing").to_string())
}

fn cell_text(slot: Option<&Value>) -> String {
    let Some(sl) = slot else { return "empty".into() };
    let name = sl["name"].as_str().unwrap_or("");
    if !name.is_empty() {
        return name.to_string();
    }
    match sl["type"].as_str() {
        Some("midi") => format!("Pattern {}", sl["pattern"]),
        Some("audio") => std::path::Path::new(sl["source"].as_str().unwrap_or("")).file_name().map_or("audio".into(), |f| f.to_string_lossy().into_owned()),
        _ => "empty".into(),
    }
}

fn cell(s: &App, t: &Theme, v: &Value, col: usize, scene: usize) -> El {
    let slot = v["slots"].as_array().and_then(|a| a.iter().find(|x| x["track"].as_u64() == Some(col as u64) && x["scene"].as_u64() == Some(scene as u64)));
    let state = cell_state(v, col, scene);
    let picked = s.tools.cell == Some((col, scene));
    let text = cell_text(slot);
    let what = format!("Cell column {} scene {}: {text}{}{}", col + 1, scene + 1, state.as_ref().map_or(String::new(), |st| format!(", {st}")), if picked { ", picked" } else { "" });
    let h = crate::look::tap(s, CELL_H);
    let mut b = row().key(format!("cell-{col}-{scene}")).w(CELL_W).h(h).px(4.0).gap(3.0).center_y().radius(4.0).role("button").label(what.clone()).help(what).focusable(true).focus_selected(picked).cursor(Cursor::Pointer)
        .border(if picked { 2.0 } else { 1.0 }, if picked { t.select } else { t.line });
    b = match (&state, slot.is_some()) {
        (Some(st), _) => b.fill(if st.contains("play") { t.accent.alpha(0.35) } else { t.accent.alpha(0.15) }),
        (None, true) => b.fill(t.control),
        _ => b.hover(t.control_hover),
    };
    b = b.child(label(text, T_SMALL, if slot.is_some() { t.text } else { t.text_faint }).truncate().grow(1.0).min_w(0.0));
    if let Some(st) = &state {
        b = b.child(label(st.clone(), T_SMALL, t.text_dim));
    }
    let mut r = row().gap(2.0).child(on_cmd(b, Command::Tools(TCmd::Cell(Some((col, scene))))));
    if slot.is_some() {
        r = r.child(on_cmd(button(t).key(format!("cell-launch-{col}-{scene}")).w(CELL_H.max(h)).h(h).px(0.0).label(format!("Launch cell column {} scene {}", col + 1, scene + 1)).child(icon(&icons::PLAY, 12.0).color(t.text)), ask("session.launch_slot", json!({"track": col, "scene": scene}))));
    }
    r
}

pub fn view(s: &App, t: &Theme) -> El {
    let mut body = col().key("launcher").role("region").label("Clip launcher").grow(1.0).min_h(0.0).w_full().padding(8.0).gap(6.0).scroll(rune::ScrollSpec { stick_bottom: false });
    let Some(tv) = s.engine.tools() else {
        return body.child(label(crate::tools::NO_TOOLS, T_LABEL, t.text_dim).wrap());
    };
    let Some(v) = tv.get(&ToolKey::Session).cloned() else {
        let why = tv.errors.get(&ToolKey::Session).cloned().unwrap_or_else(|| "Reading the engine's Session View...".into());
        return body.child(label(why, T_LABEL, t.text_dim).wrap());
    };
    // W8: Perform Mode replaces the grid with the Perform view.
    if s.tools.follow.perform {
        return crate::perform::view(s, t, &v);
    }
    let follow_on = tv.get(&ToolKey::Follow).and_then(|f| f["follow_actions_enabled"].as_bool());
    // W16: in the touch workspace or accessible mode the cells, scene buttons and stop buttons are 44 high (`look.rs`).
    let h = crate::look::tap(s, CELL_H);
    let bar = row().gap(6.0).center_y().flex_wrap()
        .child(on_cmd(button(t).key("launcher-stop-all").h(crate::look::tap(s, TARGET + 2.0)).label("Stop all cells").child(icon(&icons::SQUARE, 12.0).color(t.text)).child(label("Stop all", T_SMALL, t.text)), ask("session.stop_all", json!({}))))
        .child(on_cmd(button(t).key("launcher-back").label("Back to arrangement: every track plays its arrangement again").child(label("Back to arrangement", T_SMALL, t.text)), ask("session.back_to_arrangement", json!({}))))
        .child(on_cmd(toggle(t, follow_on == Some(true), t.accent).key("launcher-follow").label(format!("Follow actions: {}", match follow_on { Some(true) => "on", Some(false) => "off", None => "unknown" })).child(label("Follow actions", T_SMALL, if follow_on == Some(true) { t.on_accent } else { t.text_dim })), ask("session.set_follow_actions", json!({"enabled": follow_on != Some(true)}))))
        .child(on_cmd(button(t).key("launcher-perform").label("Perform Mode: large scene buttons, setlist and transport").child(label("Perform", T_SMALL, t.text)), Command::Tools(TCmd::Perform)))
        .child(label(format!("Launch on {}", v["quantisation"].as_str().unwrap_or("?")), T_SMALL, t.text_dim));
    body = body.child(bar);
    let (cols, scenes) = (v["grid"]["tracks"].as_u64().unwrap_or(0) as usize, v["grid"]["scenes"].as_u64().unwrap_or(0) as usize);
    if cols == 0 || scenes == 0 {
        body = body.child(label("The grid is empty. Set its size under Grid Size below (columns are song tracks, rows scenes).", T_LABEL, t.text_dim).wrap());
    }
    let lanes: Vec<String> = s.project.tracks.iter().map(|x| x.name.clone()).collect();
    let mut grid = col().key("launcher-grid").role("grid").label(format!("Launcher grid, {cols} columns by {scenes} scenes")).gap(2.0);
    let mut head = row().gap(2.0).child(label("Scene", T_SMALL, t.text_faint).w(96.0));
    for c in 0..cols.min(64) {
        let name = lanes.get(c).cloned().unwrap_or_else(|| format!("Track {}", c + 1));
        head = head.child(label(format!("{} {}", c + 1, name), T_SMALL, t.text_dim).w(CELL_W + CELL_H.max(h) + 2.0).truncate());
    }
    grid = grid.child(head);
    for sc in 0..scenes.min(128) {
        let sname = v["scenes"].as_array().and_then(|a| a.iter().find(|x| x["scene"].as_u64() == Some(sc as u64))).and_then(|x| x["name"].as_str()).filter(|n| !n.is_empty()).map_or(format!("Scene {}", sc + 1), String::from);
        let mut r = row().gap(2.0).center_y().child(on_cmd(button(t).key(format!("scene-launch-{sc}")).w(96.0).h(h).label(format!("Launch {sname}")).child(icon(&icons::PLAY, 11.0).color(t.text)).child(label(sname, T_SMALL, t.text).truncate()), ask("session.launch_scene", json!({"scene": sc}))));
        for c in 0..cols.min(64) {
            r = r.child(cell(s, t, &v, c, sc));
        }
        grid = grid.child(r);
    }
    body = body.child(grid);
    if let Some((c, sc)) = s.tools.cell {
        body = body.child(row().gap(6.0).child(label(format!("Picked: column {}, scene {}", c + 1, sc + 1), T_STRONG, t.text))
            .child(on_cmd(button(t).key("cell-stop").h(crate::look::tap(s, TARGET + 2.0)).label(format!("Stop column {}", c + 1)).child(label("Stop", T_SMALL, t.text)), ask("session.stop_slot", json!({"track": c, "scene": sc})))));
        body = body.child(crate::tool_form::groups(s, t, CELL_GROUPS));
        // W8: the cell's and its scene's follow-action chains, edited as rows.
        body = body.child(crate::follow_ui::chain(s, t, &v, crate::follow_ui::Target::Cell(c, sc))).child(crate::follow_ui::chain(s, t, &v, crate::follow_ui::Target::Scene(sc)));
    } else {
        body = body.child(label("Pick a cell to define its content, launch mode and follow action.", T_SMALL, t.text_faint));
    }
    if let Some(pats) = tv.get(&ToolKey::Patterns).and_then(|p| p["patterns"].as_array()) {
        let list = pats.iter().map(|p| format!("{} {}", p["pattern"], p["name"].as_str().unwrap_or(""))).collect::<Vec<_>>().join(", ");
        body = body.child(label(format!("Patterns a MIDI cell can play: {list}"), T_SMALL, t.text_dim).wrap().key("launcher-patterns"));
    }
    if let Some(sl) = tv.get(&ToolKey::Setlist) {
        let items = sl["items"].as_array().map_or(0, |a| a.len());
        body = body.child(label(format!("Setlist: {items} entries, open now: {}", sl["index"]), T_SMALL, t.text_dim).key("launcher-setlist"));
    }
    body.child(crate::tool_form::groups(s, t, LAUNCHER_GROUPS))
}
