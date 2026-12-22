//! The Launcher view of the Workspace tab (wave 4, W16): what the Qt launcher's menus offer beyond
//! the grid itself (`SessionGridMenus.cpp`, `SessionGridView.cpp`, `SessionTransportBar.cpp`).
//! **Sub-scenes** (a named subset of one scene's cells that launches on its own): the engine's list
//! (`session.get_state`'s `subscenes`), Create, Rename, Delete (one undo step each) and Launch.
//! **Scene playlist**: `session.set_playlist` chains the named scenes (after so many bars, looping or
//! stopping at the end), Clear takes the chains off. **A cell**: launch a folder column's group
//! (`session.launch_group`), move a playing cell (`session.jump_slot`), let a held cell go
//! (`session.release_slot`). **Recording**: the cell recorder's and Arrangement Record's state
//! (`session.record_slot_status`, `session.arrangement_record_status`, read again every second) and
//! Land Take (`session.record_slot_land`). **Clear Session** is `session.clear`, one undo step.
//! Scenes and columns are typed as the launcher numbers them (from 1); a number outside the grid is
//! sent and refused by the engine in its words.

use rune::{El, Key, KeyEvent, TextEdit, Tx, col, row, text_input};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::DeskView;
use crate::desk_ui::{btn, chip, note};
use crate::state::*;
use crate::theme::*;
use crate::ui::label;
use crate::w16::W16Cmd;
use crate::ws::{group, result, send};

#[derive(Clone, Debug, PartialEq)]
pub enum MoreCmd {
    SubCreate,
    SubRename(i64),
    SubDelete(i64),
    SubLaunch(i64),
    /// `session.set_playlist` (`true`: clear the chains of the typed scenes).
    Playlist(bool),
    Loop,
    /// `launch_group`, `jump_slot` or `release_slot` on the typed cell.
    Cell(&'static str),
    Land,
    ClearSession,
    /// The Other Projects and Sync views (`ws_engine.rs`).
    Engine(crate::ws_engine::EngCmd),
}

#[derive(Default)]
pub struct LaunchUi {
    pub sub_scene: TextEdit,
    pub sub_cols: TextEdit,
    pub sub_name: TextEdit,
    pub list_scenes: TextEdit,
    pub list_bars: TextEdit,
    pub list_loop: bool,
    pub cell_col: TextEdit,
    pub cell_scene: TextEdit,
    pub cell_bar: TextEdit,
    pub eng: crate::ws_engine::EngUi,
}

pub fn m(c: MoreCmd) -> Command {
    Command::W16(W16Cmd::More(c))
}

/// A one-line text field; Enter runs `submit`, Escape leaves it.
pub fn field(t: &Theme, key: &str, name: &str, hint: &str, edit: &TextEdit, w: f32, which: fn(&mut App) -> &mut TextEdit, submit: MoreCmd) -> El {
    let input = text_input(edit, T_READOUT).key(key.to_string()).single_line().grow(1.0).color(t.text).caret(t.accent, t.accent.alpha(0.3)).label(name.to_string()).placeholder(hint.to_string(), t.text_faint)
        .on_edit(which)
        .on_submit(move |s: &mut App, _tx: &mut Tx| s.run(m(submit.clone())))
        .on_input_key(move |s: &mut App, ev: &KeyEvent, tx: &mut Tx| {
            if ev.key == Key::Escape {
                which(s).focused = false;
                tx.blur();
                return true;
            }
            false
        });
    row().key(format!("{key}-box")).w(w).h(TARGET).px(6.0).center_y().radius(4.0).fill(t.bg).border(1.0, t.line).focus_within_ring(2.0, 0.0, t.accent).child(input)
}

/// A number typed from 1 as the engine counts it from 0, or why not.
pub fn from_one(text: &str, what: &str) -> Result<i64, String> {
    match text.trim().parse::<i64>() {
        Ok(n) if n >= 1 => Ok(n - 1),
        _ => Err(format!("Not sent: {what} is a number from 1, not '{}'", text.trim())),
    }
}

/// "1, 3 2" as engine numbers (from 0), or why not.
pub fn list_from_one(text: &str, what: &str) -> Result<Vec<i64>, String> {
    let parts: Vec<&str> = text.split(|c: char| c == ',' || c.is_whitespace()).filter(|p| !p.is_empty()).collect();
    if parts.is_empty() {
        return Err(format!("Not sent: name {what} (numbers from 1, separated by commas)"));
    }
    parts.iter().map(|p| from_one(p, what)).collect()
}

fn cell(u: &LaunchUi) -> Result<(i64, i64), String> {
    Ok((from_one(&u.cell_col.text, "the column")?, from_one(&u.cell_scene.text, "the scene")?))
}

fn plan(s: &App, c: &MoreCmd) -> Result<(&'static str, Value, String), String> {
    let u = &s.w16.launch;
    Ok(match c {
        MoreCmd::SubCreate => {
            let (sc, cols) = (from_one(&u.sub_scene.text, "the scene")?, list_from_one(&u.sub_cols.text, "the sub-scene's columns")?);
            let mut a = json!({"scene": sc, "tracks": cols});
            if !u.sub_name.text.trim().is_empty() {
                a["name"] = json!(u.sub_name.text.trim());
            }
            ("session.subscene_create", a, format!("Launcher: create a sub-scene of scene {}", sc + 1))
        }
        MoreCmd::SubRename(i) => {
            let n = u.sub_name.text.trim();
            if n.is_empty() {
                return Err("Not sent: type the sub-scene's new name in the Name field".into());
            }
            ("session.subscene_rename", json!({"subscene": i, "name": n}), format!("Launcher: rename sub-scene {} to {n}", i + 1))
        }
        MoreCmd::SubDelete(i) => ("session.subscene_delete", json!({"subscene": i}), format!("Launcher: delete sub-scene {}", i + 1)),
        MoreCmd::SubLaunch(i) => ("session.subscene_launch", json!({"subscene": i}), format!("Launcher: launch sub-scene {}", i + 1)),
        MoreCmd::Playlist(clear) => {
            let scenes = list_from_one(&u.list_scenes.text, "the scenes in the order they play")?;
            let mut a = json!({"scenes": scenes});
            if *clear {
                a["clear"] = json!(true);
                return Ok(("session.set_playlist", a, "Launcher: take the playlist chains off the scenes".into()));
            }
            let bars = u.list_bars.text.trim();
            if !bars.is_empty() {
                a["bars"] = json!(bars.parse::<f64>().ok().filter(|b| *b > 0.0).ok_or(format!("Not sent: the bars are a number above 0, not '{bars}'"))?);
            }
            if u.list_loop {
                a["loop"] = json!(true);
            }
            ("session.set_playlist", a, "Launcher: play the scenes one after another".into())
        }
        MoreCmd::Cell(what) => {
            let (t, sc) = cell(u)?;
            let mut a = json!({"track": t, "scene": sc});
            match *what {
                "group" => ("session.launch_group", a, format!("Launcher: launch the group of column {} in scene {}", t + 1, sc + 1)),
                "jump" => {
                    let bar: f64 = u.cell_bar.text.trim().parse().ok().filter(|b| *b >= 1.0).ok_or("Not sent: the bar to jump to is a number from 1".to_string())?;
                    a["position_ticks"] = json!(((bar - 1.0) * 192.0).round() as i64);
                    ("session.jump_slot", a, format!("Launcher: move the cell of column {} in scene {} to bar {bar}", t + 1, sc + 1))
                }
                _ => ("session.release_slot", a, format!("Launcher: let go of the cell of column {} in scene {}", t + 1, sc + 1)),
            }
        }
        MoreCmd::Land => ("session.record_slot_land", json!({}), "Launcher: land the recorded take in its cell".into()),
        MoreCmd::ClearSession => ("session.clear", json!({}), "Launcher: clear the whole session".into()),
        MoreCmd::Loop | MoreCmd::Engine(_) => return Err(String::new()),
    })
}

impl App {
    pub fn run_ws_more(&mut self, c: MoreCmd) {
        match c {
            MoreCmd::Loop => self.w16.launch.list_loop = !self.w16.launch.list_loop,
            MoreCmd::Engine(c) => crate::ws_engine::run(self, c),
            c => match plan(self, &c) {
                Ok((cmd, args, label)) => send(self, cmd, args, label),
                Err(why) => {
                    self.w16.ws.said = why.clone();
                    self.status = why;
                }
            },
        }
    }
}

pub fn wants(s: &App) -> Vec<(String, Value)> {
    let r = |c: &str| (c.to_string(), json!({}));
    if crate::ws::shown(s, "launcher") { vec![r("session.get_state"), r("session.record_slot_status"), r("session.arrangement_record_status")] } else { crate::ws_engine::wants(s) }
}

fn status(t: &Theme, key: &str, text: String) -> El {
    row().key(key.to_string()).role("status").label(text.clone()).w_full().child(note(t, text))
}

fn subscenes(s: &App, t: &Theme, v: &Value) -> El {
    let u = &s.w16.launch;
    let mut list = col().key("sub-list").role("list").label("Sub-scenes").w_full().gap(2.0);
    let subs = v["subscenes"].as_array().cloned().unwrap_or_default();
    if subs.is_empty() {
        list = list.child(note(t, "No sub-scenes yet."));
    }
    for x in &subs {
        let i = x["subscene"].as_i64().unwrap_or(0);
        let name = x["name"].as_str().unwrap_or("").to_string();
        let cols: Vec<String> = x["tracks"].as_array().into_iter().flatten().filter_map(Value::as_i64).map(|c| (c + 1).to_string()).collect();
        let words = format!("{name}: scene {}, column{} {}", x["scene"].as_i64().unwrap_or(0) + 1, if cols.len() == 1 { "" } else { "s" }, cols.join(", "));
        list = list.child(row().key(format!("sub-row-{i}")).role("listitem").label(words.clone()).center_y().gap(6.0).w_full().flex_wrap()
            .child(label(words, T_LABEL, t.text).grow(1.0).min_w(80.0).truncate())
            .child(btn(t, format!("sub-launch-{i}"), "Launch", format!("Launch sub-scene {name}"), m(MoreCmd::SubLaunch(i))))
            .child(btn(t, format!("sub-rename-{i}"), "Rename", format!("Rename sub-scene {name} to the typed name (one undo step)"), m(MoreCmd::SubRename(i))))
            .child(btn(t, format!("sub-delete-{i}"), "Delete", format!("Delete sub-scene {name}; its cells stay (one undo step)"), m(MoreCmd::SubDelete(i)))));
    }
    group(t, "sub-group", "Sub-scenes").child(note(t, "A named subset of one scene's cells that launches on its own, on the lines the whole scene would."))
        .child(row().gap(6.0).center_y().flex_wrap()
            .child(field(t, "sub-scene", "Scene of the sub-scene", "Scene", &u.sub_scene, 70.0, |s| &mut s.w16.launch.sub_scene, MoreCmd::SubCreate))
            .child(field(t, "sub-cols", "Columns of the sub-scene", "Columns: 1, 2", &u.sub_cols, 130.0, |s| &mut s.w16.launch.sub_cols, MoreCmd::SubCreate))
            .child(field(t, "sub-name", "Sub-scene name", "Name", &u.sub_name, 160.0, |s| &mut s.w16.launch.sub_name, MoreCmd::SubCreate))
            .child(btn(t, "sub-create".into(), "Create Sub-scene", "Make a sub-scene of the scene's cells in the columns (one undo step)".into(), m(MoreCmd::SubCreate))))
        .child(list)
}

fn chains(v: &Value) -> String {
    let parts: Vec<String> = v["scenes"].as_array().into_iter().flatten().filter_map(|sc| {
        let f = sc["follow_actions"].as_array()?.first()?;
        let n = sc["scene"].as_i64()? + 1;
        Some(match f["type"].as_str()? {
            "jump" => format!("scene {n} goes to scene {} after {} bar(s)", f["jump_to"].as_i64().unwrap_or(0) + 1, f["time_bars"]),
            kind => format!("scene {n}: {kind} after {} bar(s)", f["time_bars"]),
        })
    }).collect();
    if parts.is_empty() { "No scene has a chain.".into() } else { format!("Chains now: {}.", parts.join("; ")) }
}

pub fn view(s: &App, t: &Theme, d: &DeskView) -> El {
    let Some(v) = d.get("session.get_state", &json!({})) else {
        let why = d.failure("session.get_state", &json!({})).map_or("Reading the launcher...".to_string(), |f| format!("The engine refused to read the launcher: {f}"));
        return group(t, "launch-none", "Launcher").child(note(t, why));
    };
    let u = &s.w16.launch;
    let g = &v["grid"];
    let rec = d.get("session.record_slot_status", &json!({}));
    let arr = d.get("session.arrangement_record_status", &json!({}));
    let rec_words = rec.map_or("Reading the cell recorder...".to_string(), |r| match r["state"].as_str().unwrap_or("?") {
        "idle" => "Cell recorder: idle.".to_string(),
        st => format!("Cell recorder: {st}, column {} scene {}, {:.1} s taken, {} dropped.", r["track"].as_i64().unwrap_or(0) + 1, r["scene"].as_i64().unwrap_or(0) + 1, r["seconds"].as_f64().unwrap_or(0.0), r["dropped"]),
    });
    let arr_words = arr.map_or("Reading Arrangement Record...".to_string(), |a| format!("Arrangement Record: {}, {} launches recorded, {} waiting, {} dropped, {} clip(s) to land, {} still playing.",
        if a["armed"] == true { "armed" } else { "not armed" }, a["recorded"], a["pending"], a["dropped"], a["landable_pairs"], a["open_starts"]));
    col().key("launch-view").w_full().gap(8.0)
        .child(status(t, "launch-grid", format!("The launcher has {} scene(s) and {} column(s), {} filled cell(s).", g["scenes"], g["tracks"], g["clips"])))
        .child(subscenes(s, t, v))
        .child(group(t, "list-group", "Scene playlist").child(note(t, "Play scenes one after another: each jumps to the next after the bars (the row's length when left out); the last stops, or loops back to the first."))
            .child(row().gap(6.0).center_y().flex_wrap()
                .child(field(t, "list-scenes", "Scenes in the order they play", "Scenes: 1, 2, 3", &u.list_scenes, 160.0, |s| &mut s.w16.launch.list_scenes, MoreCmd::Playlist(false)))
                .child(field(t, "list-bars", "Bars each scene plays (optional)", "Bars", &u.list_bars, 70.0, |s| &mut s.w16.launch.list_bars, MoreCmd::Playlist(false)))
                .child(chip(t, "list-loop".into(), "Loop", format!("Loop back to the first scene: {}", if u.list_loop { "on" } else { "off" }), u.list_loop, m(MoreCmd::Loop)))
                .child(btn(t, "list-set".into(), "Set Playlist", "Chain the scenes (one undo step)".into(), m(MoreCmd::Playlist(false))))
                .child(btn(t, "list-clear".into(), "Clear Chains", "Take the chains off the typed scenes (one undo step)".into(), m(MoreCmd::Playlist(true)))))
            .child(status(t, "list-now", chains(v))))
        .child(group(t, "cell-group", "A cell").child(note(t, "Launch Group needs the column of a folder track; Jump moves a playing cell; Release is letting go of a held (Gate or Repeat) cell."))
            .child(row().gap(6.0).center_y().flex_wrap()
                .child(field(t, "cell-col", "Column of the cell", "Column", &u.cell_col, 80.0, |s| &mut s.w16.launch.cell_col, MoreCmd::Cell("release")))
                .child(field(t, "cell-scene", "Scene of the cell", "Scene", &u.cell_scene, 70.0, |s| &mut s.w16.launch.cell_scene, MoreCmd::Cell("release")))
                .child(btn(t, "cell-group-launch".into(), "Launch Group", "Launch every cell of the folder column's tracks in the scene".into(), m(MoreCmd::Cell("group"))))
                .child(btn(t, "cell-release".into(), "Release", "Let go of the cell".into(), m(MoreCmd::Cell("release"))))
                .child(field(t, "cell-bar", "Bar of the clip to jump to", "Bar", &u.cell_bar, 60.0, |s| &mut s.w16.launch.cell_bar, MoreCmd::Cell("jump")))
                .child(btn(t, "cell-jump".into(), "Jump", "Move the playing cell to the bar of its clip, at once".into(), m(MoreCmd::Cell("jump"))))))
        .child(group(t, "rec-group", "Recording").child(status(t, "rec-slot", rec_words)).child(status(t, "rec-arr", arr_words))
            .child(row().child(btn(t, "rec-land".into(), "Land Take", "Write the finished cell take as the cell's audio clip (one undo step)".into(), m(MoreCmd::Land)))))
        .child(group(t, "clear-group", "Session").child(note(t, "Clear Session empties the whole launcher: no grid, no cell, no scene setting; every playing cell stops."))
            .child(row().child(btn(t, "session-clear".into(), "Clear Session", "Empty the whole launcher (one undo step)".into(), m(MoreCmd::ClearSession)))))
        .child(result(s, t, "launch-result", "Launcher"))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn scenes_and_columns_are_typed_from_one_and_sent_from_nought() {
        assert_eq!(from_one(" 3 ", "the scene"), Ok(2));
        assert!(from_one("0", "the scene").unwrap_err().contains("from 1"));
        assert_eq!(list_from_one("1, 3 2", "the scenes"), Ok(vec![0, 2, 1]));
        assert!(list_from_one(" ", "the scenes").unwrap_err().starts_with("Not sent: name the scenes"));
        assert!(list_from_one("1, x", "the scenes").is_err());
        let v = json!({"scenes": [{"scene": 0, "follow_actions": [{"type": "jump", "jump_to": 1, "time_bars": 2}]}, {"scene": 1, "follow_actions": [{"type": "stop", "jump_to": 0, "time_bars": 2}]}, {"scene": 2, "follow_actions": []}]});
        assert_eq!(chains(&v), "Chains now: scene 1 goes to scene 2 after 2 bar(s); scene 2: stop after 2 bar(s).");
    }
}
