//! W13: the Pattern view, the track list of the Pattern Editor (Qt `PatternEditor.cpp`): the song's
//! patterns (number, name, the pattern track that plays each, length), and the editor's own tracks
//! (`pattern.get_state`: not song tracks) with the clip each pattern plays on them and its note
//! count; Add a track (`pattern.track_add`: the engine's types, a name, an instrument plug-in) and
//! Remove (`pattern.track_remove`), one undo step each. The engine's `track.*` commands do not reach
//! a Pattern Editor track (mute, solo, rename, move: "no track trk-<n>"), so those are shown as the
//! engine reports them and not offered; the notes inside the clips are the note tools' (W14).

use rune::{El, row};
use serde_json::{Value, json};

use crate::arr13::answer;
use crate::command::Command;
use crate::desk::{DeskCmd, DeskView};
use crate::desk_ui::{act, btn, chip, column, note};
use crate::state::*;
use crate::theme::*;
use crate::ui::{entry, label, on_do};

/// The engine's own sentence for a `track.*` command aimed at a Pattern Editor track (measured).
pub const UNREACHABLE: &str = "Mute, solo, rename and reorder are not offered here: the engine's track commands do not reach a Pattern Editor track (track.rename answers \"no track trk-<n>\").";

fn add(s: &mut App) {
    let u = &s.desk.w13;
    let mut a = json!({});
    let ty = s.desk.choice("p13-type").map(String::from);
    if let Some(t) = &ty { a["type"] = json!(t); }
    if !u.pat_name.text.trim().is_empty() { a["name"] = json!(u.pat_name.text.trim()); }
    if !u.pat_instrument.text.trim().is_empty() && ty.as_deref().is_none_or(|t| t == "instrument") { a["instrument"] = json!(u.pat_instrument.text.trim()); }
    s.run(act("pattern.track_add", a, "Add Pattern Editor Track"));
}

fn patterns_col(t: &Theme, v: &Value) -> El {
    let cur = v["current"].as_i64().unwrap_or(-1);
    let mut c = column(t, "p13-patterns", &format!("Patterns ({})", v["pattern_count"]), Some(250.0));
    for p in v["patterns"].as_array().into_iter().flatten() {
        let (i, n) = (p["pattern"].as_i64().unwrap_or(0), p["name"].as_str().unwrap_or(""));
        let text = format!("{i}: {n}, {} bar{}{}", p["length_bars"], if p["length_bars"] == 1 { "" } else { "s" }, if i == cur { ", shown in the editor" } else { "" });
        c = c.child(row().role("listitem").label(format!("Pattern {text}")).child(label(text, T_SMALL, if i == cur { t.text } else { t.text_dim }).wrap()));
    }
    if v["pattern_count"] == 0 {
        c = c.child(note(t, "The song has no pattern. Adding a Pattern Editor track makes the first pattern track with it."));
    }
    c
}

fn tracks_col(t: &Theme, v: &Value) -> El {
    let cur = v["current"].as_i64().unwrap_or(-1);
    let mut c = column(t, "p13-tracks", &format!("Pattern Editor tracks ({})", v["track_count"]), Some(400.0));
    for r in v["tracks"].as_array().into_iter().flatten() {
        let (id, n, ty) = (r["track"].as_str().unwrap_or("").to_string(), r["name"].as_str().unwrap_or(""), r["type"].as_str().unwrap_or(""));
        let clip = r["clips"].as_array().into_iter().flatten().find(|x| x["pattern"].as_i64() == Some(cur.max(0)));
        let notes = clip.and_then(|x| x["notes"].as_i64()).map_or(String::new(), |k| format!(", {k} notes"));
        let what = format!("{ty}{}{notes}", if r["muted"] == true { ", muted" } else { "" });
        c = c.child(row().gap(4.0).center_y().role("listitem").label(format!("Pattern Editor track {}: {n}, {what}", r["index"].as_i64().unwrap_or(0) + 1))
            .child(label(format!("{} {n}", r["index"].as_i64().unwrap_or(0) + 1), T_SMALL, t.text).grow(1.0).truncate())
            .child(label(what, T_SMALL, t.text_dim))
            .child(btn(t, format!("p13-rm-{id}"), "Remove", format!("Remove {n} from the Pattern Editor, with its clips (Undo builds it again)"), act("pattern.track_remove", json!({"track": id}), "Remove Pattern Editor Track"))));
    }
    if v["track_count"] == 0 {
        c = c.child(note(t, "The Pattern Editor has no track."));
    }
    c.child(note(t, UNREACHABLE))
}

fn add_col(s: &App, t: &Theme, d: &DeskView) -> El {
    let types = d.choices("pattern.track_add", "type");
    let cur = s.desk.choice("p13-type").map(String::from).or_else(|| types.first().cloned()).unwrap_or_default();
    let mut ty = row().gap(3.0).flex_wrap().role("radiogroup").label("Type of the new Pattern Editor track");
    for x in &types {
        ty = ty.child(chip(t, format!("p13-type-{x}"), x, format!("A new {x} track"), *x == cur, Command::Desk(DeskCmd::Choose { slot: "p13-type".into(), value: x.clone() })));
    }
    let line = |name: &str, e: El| row().gap(4.0).center_y().child(label(name.to_string(), T_SMALL, t.text_dim).w(70.0)).child(e);
    let mut c = column(t, "p13-add", "Add a track", Some(260.0)).child(ty)
        .child(line("Name", entry(t, "p13-name", "Name of the new Pattern Editor track (empty: the engine's)", 150.0, &s.desk.w13.pat_name, |s| &mut s.desk.w13.pat_name, |s, _| { add(s); true })));
    if cur == "instrument" || cur.is_empty() {
        c = c.child(line("Instrument", entry(t, "p13-instrument", "Instrument plug-in of this build, like kicker (empty: the default)", 150.0, &s.desk.w13.pat_instrument, |s| &mut s.desk.w13.pat_instrument, |s, _| { add(s); true })));
    }
    c.child(on_do(crate::ui::button(t).key("p13-add-track").label("Add Pattern Editor track").help("Add the track to the Pattern Editor with one clip per pattern (one undo step)").child(label("Add track", T_SMALL, t.text)), add))
}

pub fn view(s: &App, t: &Theme, d: &DeskView, r0: El) -> El {
    match answer(d, t, "pattern.get_state", &json!({}), "p13-wait", "the Pattern Editor") {
        Ok(v) => r0.child(patterns_col(t, v)).child(tracks_col(t, v)).child(add_col(s, t, d)),
        Err(e) => r0.child(e).child(add_col(s, t, d)),
    }
}
