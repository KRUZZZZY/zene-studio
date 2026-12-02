//! W13: the Folder view (Qt `TrackFolderMenu.cpp` and the folder row's summary clips,
//! `TrackFolderLane`): for the selected track, **Move to folder** (No folder, or any folder track of
//! the song: `track.set_folder`); for a folder track its switches (Collapsed, Pinned, Route children
//! through the folder: `track.folder_set_collapsed`, `track.set_pinned`, `track.set_routing`), its
//! children with the mixer channel each plays into, Drum Rack Pads... (the Devices panel's Drums
//! view) and its **summary clips** drawn as a strip (`track.folder_spans`): a press selects one
//! (`track.folder_span_select`, the engine's selection), a drag moves it (one
//! `track.folder_span_move` at the drag's end, snapped to a sixteenth), Left/Right move
//! it a beat (Shift: a bar), Alt+Left/Right move its end, S splits it at the play head, Delete
//! removes its clips; typed beats move it, its edges or the whole folder (`track.folder_move`).

use rune::{Cursor, Drag, El, Key, Phase, Tx, el, row};
use serde_json::{Value, json};

use crate::arr13::{BEAT, answer, beats, read, trk};
use crate::command::Command;
use crate::desk::{DeskCmd, DeskView};
use crate::desk_ui::{act, btn, chip, column, note, value};
use crate::state::*;
use crate::theme::*;
use crate::ui::label;

const STRIP_W: f32 = 340.0;
const STRIP_H: f32 = 44.0;

pub fn wants(s: &App) -> Vec<(String, Value)> {
    let Some(id) = s.focus_track() else { return Vec::new() };
    let tr = trk(id);
    let mut w = vec![read("track.get_state", json!({"track": tr}))];
    if s.engine.desk().and_then(|d| d.get("track.get_state", &json!({"track": tr}))).is_some_and(|v| v["type"] == "folder") {
        w.push(read("track.folder_get_state", json!({"track": tr})));
        w.push(read("track.folder_spans", json!({"folder": tr})));
    }
    w
}

fn span_arg(f: &str, x: &Value) -> Value {
    json!([{"folder": f, "start": x["start"], "end": x["end"]}])
}

/// The folder tracks of the song: (engine id, name).
fn folders(s: &App) -> Vec<(String, String)> {
    let Some(v) = s.engine.arrange() else { return Vec::new() };
    s.project.tracks.iter().map(|t| (trk(t.id), t.name.clone())).filter(|t| v.folders.contains_key(&t.0)).collect()
}

fn move_col(s: &App, t: &Theme, tr: &str, name: &str, st: &Value) -> El {
    let cur = st["folder"].as_str().unwrap_or("");
    let mut c = column(t, "f13-moveto", &format!("Move {name} to folder"), Some(180.0));
    let mut list = rune::col().gap(3.0).role("radiogroup").label("Move to folder");
    list = list.child(chip(t, "f13-to-none".into(), "No folder", "No folder".into(), cur.is_empty(), act("track.set_folder", json!({"track": tr, "folder": ""}), "Take Out of Folder")));
    for (id, n) in folders(s).into_iter().filter(|f| f.0 != tr) {
        list = list.child(chip(t, format!("f13-to-{id}"), &n, format!("Folder {n}"), cur == id, act("track.set_folder", json!({"track": tr, "folder": id}), "Move to Folder")));
    }
    c = c.child(list);
    if folders(s).iter().all(|f| f.0 == tr) {
        c = c.child(note(t, "The song has no other folder track (Track > Add Folder Track makes one)."));
    }
    c
}

fn folder_col(t: &Theme, tr: &str, f: &Value) -> El {
    let on = |k: &str| f[k] == true;
    let sw = |key: &str, text: &str, flag: &str, cmd: &str, label: &'static str| chip(t, key.into(), text, format!("{text}: {}", if on(flag) { "on" } else { "off" }), on(flag), act(cmd, json!({"track": tr, flag: !on(flag)}), label));
    let mut c = column(t, "f13-folder", &format!("Folder {}", f["name"].as_str().unwrap_or("")), Some(240.0))
        .child(row().gap(3.0).flex_wrap().child(sw("f13-collapsed", "Collapsed", "collapsed", "track.folder_set_collapsed", "Collapse Folder")).child(sw("f13-pinned", "Pinned", "pinned", "track.set_pinned", "Pin Folder")))
        .child(sw("f13-routing", "Route children through the folder", "routing", "track.set_routing", "Folder Routing"))
        .child(note(t, if on("routing") { format!("Routing: the folder owns mixer channel {} and its children are summed through it.", f["mixer_channel"]) } else { "Group: each child keeps its own mixer channel.".to_string() }));
    for k in f["children"].as_array().into_iter().flatten() {
        let (n, ty) = (k["name"].as_str().unwrap_or(""), k["type"].as_str().unwrap_or(""));
        c = c.child(row().gap(4.0).center_y().role("listitem").label(format!("Child {n}, {ty} track, mixer channel {}", k["mixer_channel"]))
            .child(label(n.to_string(), T_SMALL, t.text).grow(1.0).truncate()).child(label(format!("{ty}, channel {}", k["mixer_channel"]), T_SMALL, t.text_dim)));
    }
    if f["child_count"] == 0 {
        c = c.child(note(t, "No track is in this folder yet."));
    }
    c.child(btn(t, "f13-pads".into(), "Drum Rack Pads...", "The folder as a drum rack: its sample pads (the Devices panel's Drums view)".into(), Command::Desk(DeskCmd::View("drums"))))
}

fn on_key(s: &mut App, f: &str, x: &Value, ev: &rune::KeyEvent) -> bool {
    if ev.mods.ctrl || ev.mods.cmd || ev.mods.logo {
        return false;
    }
    let step = if ev.mods.shift { 4 * BEAT } else { BEAT };
    let mv = |d: i64| act("track.folder_span_move", json!({"spans": span_arg(f, x), "delta": d}), "Move Summary Clip");
    let rs = |d: i64| act("track.folder_span_resize", json!({"spans": span_arg(f, x), "edge": "end", "delta": d}), "Resize Summary Clip");
    let c = match &ev.key {
        Key::Left if ev.mods.alt => rs(-step),
        Key::Right if ev.mods.alt => rs(step),
        Key::Left => mv(-step),
        Key::Right => mv(step),
        Key::Delete | Key::Backspace => act("track.folder_span_delete", json!({"spans": span_arg(f, x)}), "Delete Summary Clip"),
        Key::Enter => select(f, x),
        Key::Text(k) if k == " " => select(f, x),
        Key::Text(k) if k.eq_ignore_ascii_case("s") => act("track.folder_span_split", json!({"spans": span_arg(f, x), "at": s.position() / 10}), "Split Summary Clip"),
        _ => return false,
    };
    s.run(c);
    true
}

fn select(f: &str, x: &Value) -> Command {
    act("track.folder_span_select", json!({"folder": f, "at": x["start"]}), "Select Summary Clip")
}

/// A drag's travel in points as a move in engine ticks: to a sixteenth, or free with `fine`.
pub fn drag_delta(dx: f32, total: i64, fine: bool) -> i64 {
    let raw = (dx as f64 * total as f64 / STRIP_W as f64).round() as i64;
    if fine { raw } else { (raw as f64 / 12.0).round() as i64 * 12 }
}

fn on_drag(s: &mut App, f: &str, key: &str, x: &Value, total: i64, d: &mut Drag, tx: &mut Tx) {
    match d.phase {
        Phase::Up => {
            let was = s.desk.w13.span_drag.take();
            let delta = was.map_or(0, |w| drag_delta(w.1, total, false));
            if d.cancelled() {
                return;
            }
            // A press without travel selects; a drag moves the summary clip's clips once.
            if delta == 0 {
                s.run(select(f, x));
            } else {
                s.run(act("track.folder_span_move", json!({"spans": span_arg(f, x), "delta": delta}), "Move Summary Clip"));
            }
        }
        _ => s.desk.w13.span_drag = Some((key.to_string(), d.dx)),
    }
    tx.instant();
}

fn strip(s: &App, t: &Theme, f: &str, list: &[Value]) -> (El, i64) {
    let total = list.iter().filter_map(|x| x["end"].as_i64()).max().unwrap_or(0).max(16 * BEAT) * 5 / 4;
    let px = |tick: i64| tick as f32 * STRIP_W / total as f32;
    let mut e = el().key("f13-strip").size(STRIP_W, STRIP_H).fill(t.control).border(1.0, t.line).role("group").label(format!("Summary clips of the folder, {} beats shown", beats(total)));
    for (i, x) in list.iter().enumerate() {
        let (a, b, sel) = (x["start"].as_i64().unwrap_or(0), x["end"].as_i64().unwrap_or(0), x["selected"] == true);
        let key = format!("f13-span-{i}");
        let off = s.desk.w13.span_drag.as_ref().filter(|d| d.0 == key).map_or(0.0, |d| d.1);
        let name = format!("Summary clip {}: beats {} to {}, {} clips on {} tracks{}", i + 1, beats(a), beats(b), x["clips"], x["tracks"].as_array().map_or(0, Vec::len), if sel { ", selected" } else { "" });
        let (fk, fd, xk, xd, kd) = (f.to_string(), f.to_string(), x.clone(), x.clone(), key.clone());
        e = e.child(el().key(key).absolute(px(a) + off, 4.0).size((px(b) - px(a)).max(6.0), STRIP_H - 8.0).radius(3.0).fill(if sel { t.accent } else { t.control_hover }).border(1.0, if sel { t.text } else { t.line })
            .role("button").checked(sel).label(name.clone()).help(format!("{name}. Press selects; drag or Left/Right move; Alt+Left/Right move the end; S splits at the play head; Delete removes its clips"))
            .focusable(true).focus_ring(2.0, 1.0, t.accent).cursor(Cursor::Pointer)
            .on_key(move |s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| on_key(s, &fk, &xk, ev))
            .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| on_drag(s, &fd, &kd, &xd, total, d, tx)));
    }
    (e, total)
}

fn spans_col(s: &App, t: &Theme, f: &str, sp: &Value) -> El {
    let list = sp["spans"].as_array().cloned().unwrap_or_default();
    let mut c = column(t, "f13-spans", "Summary clips", Some(STRIP_W + 20.0));
    if list.is_empty() {
        return c.child(note(t, "The folder's tracks hold no clip: there is no summary clip to draw."));
    }
    c = c.child(strip(s, t, f, &list).0);
    let here = s.position() / 10;
    match list.iter().find(|x| x["selected"] == true) {
        Some(x) => {
            let (a, b) = (x["start"].as_i64().unwrap_or(0), x["end"].as_i64().unwrap_or(0));
            let key = |k: &str| format!("{k}:{f}:{a}:{b}");
            c = c.child(label(format!("Selected: beats {} to {}, {} clips", beats(a), beats(b), x["clips"]), T_SMALL, t.text))
                .child(row().gap(4.0).center_y().child(label("Move by", T_SMALL, t.text_dim)).child(value(s, t, key("f13-span-move"), "Move the summary clip by beats", "0".into(), "1".into(), 56.0))
                    .child(label("Start by", T_SMALL, t.text_dim)).child(value(s, t, key("f13-span-start"), "Move the summary clip's start by beats", "0".into(), "1".into(), 56.0))
                    .child(label("End by", T_SMALL, t.text_dim)).child(value(s, t, key("f13-span-end"), "Move the summary clip's end by beats", "0".into(), "-1".into(), 56.0)))
                .child(row().gap(3.0).flex_wrap()
                    .child(btn(t, "f13-split".into(), "Split at play head", format!("Cut the summary clip's clips at the play head (beat {})", beats(here)), act("track.folder_span_split", json!({"spans": span_arg(f, x), "at": here}), "Split Summary Clip")))
                    .child(btn(t, "f13-delete".into(), "Delete", "Delete every clip of the summary clip".into(), act("track.folder_span_delete", json!({"spans": span_arg(f, x)}), "Delete Summary Clip")))
                    .child(btn(t, "f13-unselect".into(), "Select none", "Clear the summary-clip selection".into(), act("track.folder_span_select", json!({}), "Select No Summary Clip"))));
        }
        None => c = c.child(note(t, "Press a summary clip to select it; its edits act on every clip of the folder's tracks under it.")),
    }
    c.child(row().gap(4.0).center_y().child(label("Move the whole folder by", T_SMALL, t.text_dim)).child(value(s, t, format!("f13-move:{f}"), "Move every clip in the folder by beats", "0".into(), "4".into(), 56.0)))
}

pub fn view(s: &App, t: &Theme, d: &DeskView, r0: El) -> El {
    let Some(id) = s.focus_track() else {
        return r0.child(column(t, "f13-none", "Folder", None).child(note(t, "Select a track: any track can be moved to a folder, and a folder track shows its mode, children and summary clips.")));
    };
    let tr = trk(id);
    let name = s.project.track(id).map(|x| x.name.clone()).unwrap_or_default();
    let st = match answer(d, t, "track.get_state", &json!({"track": tr}), "f13-wait", "the track") {
        Ok(v) => v,
        Err(e) => return r0.child(e),
    };
    let mut r = r0.child(move_col(s, t, &tr, &name, st));
    if st["type"] != "folder" {
        return r.child(column(t, "f13-nofolder", "Folder", Some(300.0)).child(note(t, format!("{name} is not a folder track. A folder track (Track > Add Folder Track) has a mode, a pin, a collapse state and summary clips."))).child(say_btn(t)));
    }
    match answer(d, t, "track.folder_get_state", &json!({"track": tr}), "f13-wait2", "the folder") {
        Ok(f) => r = r.child(folder_col(t, &tr, f)),
        Err(e) => return r.child(e),
    }
    match answer(d, t, "track.folder_spans", &json!({"folder": tr}), "f13-wait3", "the summary clips") {
        Ok(sp) => r.child(spans_col(s, t, &tr, sp)),
        Err(e) => r.child(e),
    }
}

fn say_btn(t: &Theme) -> El {
    btn(t, "f13-add-folder".into(), "Add folder track", "Add a folder track to group tracks under".into(), Command::Arr(crate::arrange_cmd::ArrCmd::AddTrack("folder")))
}

#[cfg(test)]
mod tests {
    use super::drag_delta;

    #[test]
    fn a_drag_snaps_to_a_sixteenth_unless_fine() {
        // 340 points show 960 ticks: 17 points are 48 ticks.
        assert_eq!((drag_delta(17.0, 960, false), drag_delta(18.0, 960, false), drag_delta(18.0, 960, true), drag_delta(-1.0, 960, false)), (48, 48, 51, 0));
    }
}
