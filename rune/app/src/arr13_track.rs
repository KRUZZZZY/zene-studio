//! W13: the Track view (the Qt track context menu's remaining entries, `ShellCommandMenus.cpp`
//! `populateTrack` and `ShellMenuEntries.cpp` `trackVersionEntries`): **Versions** (the track's
//! versions with the one playing lit: switch, Keep as a Version with a typed name, Forget),
//! **MIDI input transform** (every field of `track.input_transform_set` typed: channel, key range,
//! transpose, velocity scale and offset, fixed velocity; Snap to Scale; Reset), **Tracks on a new
//! bus** (`track.add_to_new_bus`: count, type, names) and **Takes** (the take lanes of
//! `comp.lane_list`, Add Take Lane, and Comp These Tracks Together: `comp.select_group` over the
//! time range on the range's tracks, else the selected clips' tracks).

use rune::{El, row};
use serde_json::{Value, json};

use crate::arr13::{answer, beats, read, say, trk, whole};
use crate::command::Command;
use crate::desk::{DeskCmd, DeskView};
use crate::desk_ui::{act, btn, chip, column, note, value};
use crate::model::TrackKind;
use crate::rack_ui::note_name;
use crate::state::*;
use crate::theme::*;
use crate::ui::{entry, label, on_do};

pub fn wants(s: &App) -> Vec<(String, Value)> {
    let Some(id) = s.focus_track() else { return Vec::new() };
    let tr = trk(id);
    let mut w = vec![read("track.version_list", json!({"track": tr})), read("comp.lane_list", json!({"track": tr}))];
    if s.project.track(id).is_some_and(|t| t.kind == TrackKind::Instrument) {
        w.push(read("track.input_transform_get", json!({"track": tr})));
    }
    w
}

/// The name Keep as a Version gives when none is typed (the Qt menu's default).
pub fn default_version(count: usize) -> String {
    if count == 0 { "Main".into() } else { format!("Version {}", count + 1) }
}

fn keep(s: &mut App, text: String) -> bool {
    let Some(tr) = s.focus_track().map(trk) else { return false };
    let count = s.engine.desk().and_then(|d| d.get("track.version_list", &json!({"track": tr}))).and_then(|v| v["versions"].as_array().map(Vec::len)).unwrap_or(0);
    let name = if text.trim().is_empty() { default_version(count) } else { text.trim().to_string() };
    s.run(act("track.version_save", json!({"track": tr, "name": name}), "Keep as a Version"));
    s.desk.w13.version = rune::TextEdit::default();
    true
}

fn versions_col(s: &App, t: &Theme, tr: &str, name: &str, v: &Value) -> El {
    let list: Vec<String> = v["versions"].as_array().into_iter().flatten().filter_map(|x| x.as_str().map(String::from)).collect();
    let active = v["active"].as_str().unwrap_or("");
    let mut c = column(t, "t13-versions", &format!("Versions of {name}"), Some(280.0));
    let mut rows = rune::col().gap(3.0).role("radiogroup").label("Track versions");
    for (i, n) in list.iter().enumerate() {
        let on = n == active;
        let sw = if on { say(format!("'{n}' is the version playing")) } else { act("track.version_switch", json!({"track": tr, "name": n}), "Switch Version") };
        rows = rows.child(row().gap(4.0).center_y()
            .child(chip(t, format!("t13-ver-{i}"), n, format!("Version {n}{}", if on { ", playing" } else { "" }), on, sw).grow(1.0))
            .child(btn(t, format!("t13-ver-rm-{i}"), "Forget", format!("Forget version {n} (the track's clips stay as they are)"), act("track.version_remove", json!({"track": tr, "name": n}), "Forget Version"))));
    }
    c = c.child(rows);
    if list.is_empty() {
        c = c.child(note(t, "No version is kept yet. Keeping one stores the track's clips under a name; switching puts a kept version's clips back."));
    }
    c.child(row().gap(4.0).center_y()
        .child(entry(t, "t13-ver-name", &format!("Name for the version to keep (empty: {})", default_version(list.len())), 130.0, &s.desk.w13.version, |s| &mut s.desk.w13.version, keep))
        .child(on_do(crate::ui::button(t).key("t13-ver-keep").label("Keep as a version").help("Keep the track's clips as a version under the typed name and make it the one playing").child(label("Keep as a version", T_SMALL, t.text)), |s: &mut App| {
            let text = s.desk.w13.version.text.clone();
            keep(s, text);
        })))
}

fn transform_col(s: &App, t: &Theme, tr: &str, v: &Value) -> El {
    let x = &v["transform"];
    let f = |k: &str| x[k].as_i64().unwrap_or(0);
    let mut c = column(t, "t13-input", "MIDI input transform", Some(300.0))
        .child(note(t, if x["active"] == true { "Applied to live MIDI input (not to clips)." } else { "Identity: live input passes unchanged." }));
    let fields: [(&str, &str, String); 7] = [("channel", "Channel (0: any)", f("channel").to_string()), ("key_low", "Lowest key", note_name(f("key_low"))), ("key_high", "Highest key", note_name(f("key_high"))),
        ("transpose", "Transpose (semitones)", format!("{:+}", f("transpose"))), ("velocity_scale", "Velocity scale (%)", f("velocity_scale").to_string()), ("velocity_offset", "Velocity offset", format!("{:+}", f("velocity_offset"))),
        ("fixed_velocity", "Fixed velocity (0: off)", f("fixed_velocity").to_string())];
    for (k, name, shown) in fields {
        c = c.child(row().gap(4.0).center_y().child(label(name, T_SMALL, t.text_dim).grow(1.0)).child(value(s, t, format!("t13-it:{tr}:{k}"), name, shown.clone(), shown.trim_start_matches('+').to_string(), 64.0)));
    }
    let snap = x["scale_mask"].as_i64().unwrap_or(0) != 0;
    c.child(row().gap(3.0).flex_wrap()
        .child(chip(t, "t13-it-snap".into(), "Snap to scale", format!("Snap live notes to the scale: {}", if snap { "on" } else { "off" }), snap, act("track.input_transform_set", json!({"track": tr, "scale_snap": !snap}), "MIDI Input Transform")))
        .child(btn(t, "t13-it-reset".into(), "Reset", "Restore the identity transform".into(), act("track.input_transform_set", json!({"track": tr, "reset": true}), "MIDI Input Transform"))))
}

fn add_bus(s: &mut App) {
    let u = &s.desk.w13;
    let count = match whole(if u.bus_count.text.trim().is_empty() { "1" } else { &u.bus_count.text }, "the number of tracks") {
        Ok(n) => n,
        Err(e) => return s.status = e,
    };
    let mut a = json!({"count": count});
    for (k, v) in [("bus_name", u.bus_name.text.trim()), ("name", u.track_name.text.trim())] {
        if !v.is_empty() { a[k] = json!(v); }
    }
    if let Some(ty) = s.desk.choice("t13-bus-type") { a["type"] = json!(ty); }
    s.run(act("track.add_to_new_bus", a, "Add Tracks on a New Bus"));
}

fn bus_col(s: &App, t: &Theme, d: &DeskView) -> El {
    let types = d.choices("track.add_to_new_bus", "type");
    let cur = s.desk.choice("t13-bus-type").map(String::from).or_else(|| types.first().cloned()).unwrap_or_default();
    let mut ty = row().gap(3.0).flex_wrap().role("radiogroup").label("Type of the new tracks");
    for x in &types {
        ty = ty.child(chip(t, format!("t13-bus-type-{x}"), x, format!("New {x} tracks"), *x == cur, Command::Desk(DeskCmd::Choose { slot: "t13-bus-type".into(), value: x.clone() })));
    }
    let line = |name: &str, e: El| row().gap(4.0).center_y().child(label(name.to_string(), T_SMALL, t.text_dim).w(70.0)).child(e);
    column(t, "t13-bus", "Tracks on a new bus", Some(260.0))
        .child(line("Tracks", entry(t, "t13-bus-count", "How many tracks (1..64; empty: 1)", 60.0, &s.desk.w13.bus_count, |s| &mut s.desk.w13.bus_count, |s, _| { add_bus(s); true })))
        .child(ty)
        .child(line("Bus name", entry(t, "t13-bus-name", "Name of the bus channel (empty: Bus <n>)", 150.0, &s.desk.w13.bus_name, |s| &mut s.desk.w13.bus_name, |s, _| { add_bus(s); true })))
        .child(line("Track name", entry(t, "t13-bus-track", "Name of the tracks, numbered when several (empty: the engine's)", 150.0, &s.desk.w13.track_name, |s| &mut s.desk.w13.track_name, |s, _| { add_bus(s); true })))
        .child(on_do(crate::ui::button(t).key("t13-bus-add").label("Add tracks on a new bus").help("Add the tracks, all playing into one new mixer channel (one undo step)").child(label("Add", T_SMALL, t.text)), add_bus))
}

/// The time range of the arranger (Rune's own, the one its Range menu works on) as engine ticks
/// and the tracks a group comp is made on: the range's when it names some, else the selected
/// clips', else the track.
fn comp_over(s: &App, tr: &str) -> (Option<(i64, i64)>, Vec<String>) {
    let over = s.arr.range.as_ref().map(|r| (r.start / 10, r.end / 10));
    let named: Vec<String> = s.arr.range.as_ref().map(|r| r.tracks.iter().map(|t| trk(*t)).collect()).unwrap_or_default();
    if !named.is_empty() {
        return (over, named);
    }
    let mut of_clips: Vec<String> = s.sel.clips().iter().filter_map(|c| s.project.clip(*c)).map(|c| trk(c.track)).collect();
    of_clips.sort();
    of_clips.dedup();
    (over, if of_clips.len() > 1 { of_clips } else { vec![tr.to_string()] })
}

fn takes_col(s: &App, t: &Theme, tr: &str, lanes: &Value) -> El {
    let list = lanes["tracks"][0]["lanes"].as_array().cloned().unwrap_or_default();
    let cur = s.desk.choice("t13-lane").and_then(|x| x.parse::<i64>().ok()).or_else(|| list.first().and_then(|l| l["lane"].as_i64()));
    let mut c = column(t, "t13-takes", "Takes and comping", Some(320.0));
    let mut rows = rune::col().gap(3.0).role("radiogroup").label("Take lanes");
    for l in &list {
        let (i, n) = (l["lane"].as_i64().unwrap_or(0), l["name"].as_str().unwrap_or(""));
        rows = rows.child(chip(t, format!("t13-lane-{i}"), &format!("Lane {i} {n} ({} takes)", l["take_count"]), format!("Take lane {i} {n}, {} takes", l["take_count"]), cur == Some(i), Command::Desk(DeskCmd::Choose { slot: "t13-lane".into(), value: i.to_string() })));
    }
    c = c.child(rows);
    if list.is_empty() {
        c = c.child(note(t, "The track has no take lane."));
    }
    c = c.child(row().gap(4.0).center_y()
        .child(entry(t, "t13-lane-name", "Name for a new take lane", 120.0, &s.desk.w13.lane, |s| &mut s.desk.w13.lane, |s, text| { add_lane(s, text); true }))
        .child(on_do(crate::ui::button(t).key("t13-lane-add").label("Add take lane").help("Add a take lane to the track").child(label("Add take lane", T_SMALL, t.text)), |s: &mut App| {
            let text = s.desk.w13.lane.text.clone();
            add_lane(s, text);
        })));
    let (over, tracks) = comp_over(s, tr);
    let names: Vec<String> = tracks.iter().map(|id| s.project.track(crate::auto_lanes::ui_id(id)).map_or(id.clone(), |x| x.name.clone())).collect();
    let go = match (cur, over) {
        (None, _) => say("Add a take lane first: a comp takes a range from a lane"),
        (_, None) => say("Set a time range first (the Range tool, or Range > Range from Loop): the comp is made over it"),
        (Some(l), Some((a, b))) => act("comp.select_group", json!({"tracks": tracks, "lane": l, "begin": a, "end": b}), "Comp Tracks Together"),
    };
    let said = match over {
        Some((a, b)) => format!("Range: beats {} to {}. Tracks: {}.", beats(a), beats(b), names.join(", ")),
        None => format!("No time range is set. Tracks: {}.", names.join(", ")),
    };
    c.child(note(t, said)).child(btn(t, "t13-comp-group".into(), "Comp these tracks together", "Take the range from the chosen lane on every one of these tracks, in one undo step".into(), go))
}

fn add_lane(s: &mut App, text: String) {
    let Some(tr) = s.focus_track().map(trk) else { return };
    let mut a = json!({"track": tr});
    if !text.trim().is_empty() { a["name"] = json!(text.trim()); }
    s.run(act("comp.lane_add", a, "Add Take Lane"));
    s.desk.w13.lane = rune::TextEdit::default();
}

pub fn view(s: &App, t: &Theme, d: &DeskView, r0: El) -> El {
    let Some(id) = s.focus_track() else {
        return r0.child(column(t, "t13-none", "Track", Some(300.0)).child(note(t, "Select a track for its versions, MIDI input transform and take lanes."))).child(bus_col(s, t, d));
    };
    let tr = trk(id);
    let (name, kind) = s.project.track(id).map_or((String::new(), TrackKind::Other), |x| (x.name.clone(), x.kind));
    let mut r = r0;
    r = match answer(d, t, "track.version_list", &json!({"track": tr}), "t13-wait", "the versions") {
        Ok(v) => r.child(versions_col(s, t, &tr, &name, v)),
        Err(e) => r.child(e),
    };
    if kind == TrackKind::Instrument {
        r = match answer(d, t, "track.input_transform_get", &json!({"track": tr}), "t13-wait2", "the MIDI input transform") {
            Ok(v) => r.child(transform_col(s, t, &tr, v)),
            Err(e) => r.child(e),
        };
    }
    r = match answer(d, t, "comp.lane_list", &json!({"track": tr}), "t13-wait3", "the take lanes") {
        Ok(v) => r.child(takes_col(s, t, &tr, v)),
        Err(e) => r.child(e),
    };
    r.child(bus_col(s, t, d))
}

#[cfg(test)]
mod tests {
    #[test]
    fn the_default_version_name_is_the_qt_menus() {
        assert_eq!((super::default_version(0), super::default_version(1), super::default_version(4)), ("Main".to_string(), "Version 2".to_string(), "Version 5".to_string()));
    }
}
