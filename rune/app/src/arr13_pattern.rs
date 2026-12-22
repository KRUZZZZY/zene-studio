//! W13: the Pattern view, the track list of the Pattern Editor (Qt `PatternEditor.cpp`): the song's
//! patterns (number, name, the pattern track that plays each, length), and the editor's own tracks
//! (`pattern.get_state`: not song tracks) with the clip each pattern plays on them and its note
//! count; Add a track (`pattern.track_add`: the engine's types, a name, an instrument plug-in) and
//! Remove (`pattern.track_remove`), one undo step each. W17: each track's name (typed: `track.rename`),
//! mute and solo (`track.set_mute`, `track.set_solo`: a solo is among the Pattern Editor's own tracks,
//! and mutes the others, as the engine reports them), one undo step each, and Open: the track's own
//! knobs, instrument and effects in the track window (`track_window.rs`); and under each instrument track the steps
//! of the shown pattern's clip (`pattern_devices.rs`).

use rune::{El, row};
use serde_json::{Value, json};

use crate::arr13::answer;
use crate::command::Command;
use crate::desk::{DeskCmd, DeskView};
use crate::desk_ui::{act, btn, chip, column, note, value};
use crate::state::*;
use crate::theme::*;
use crate::ui::{entry, label, on_do};

/// What the engine still refuses on a Pattern Editor track (measured on `zene-w5`).
pub const UNREACHABLE: &str = "A Pattern Editor track cannot be reordered here: the engine's track.move takes the song's own tracks only.";

/// A Pattern Editor track's name, mute and solo as controls; `kp` starts their keys.
pub fn name_mute_solo(s: &App, t: &Theme, kp: &str, r: &Value) -> El {
    let (id, n) = (r["track"].as_str().unwrap_or("").to_string(), r["name"].as_str().unwrap_or("").to_string());
    let (muted, soloed) = (r["muted"] == true, r["soloed"] == true);
    row().gap(3.0).center_y()
        .child(value(s, t, format!("trk-name:{id}"), &format!("Name of Pattern Editor track {}", r["index"].as_i64().unwrap_or(0) + 1), n.clone(), n.clone(), 130.0))
        .child(chip(t, format!("{kp}-mute-{id}"), "Mute", format!("Mute {n}"), muted, act("track.set_mute", json!({"track": id, "muted": !muted}), if muted { "Unmute Track" } else { "Mute Track" })))
        .child(chip(t, format!("{kp}-solo-{id}"), "Solo", format!("Solo {n} among the Pattern Editor's tracks"), soloed, act("track.set_solo", json!({"track": id, "solo": !soloed}), if soloed { "Unsolo Track" } else { "Solo Track" })))
}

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
    let mut c = column(t, "p13-patterns", &format!("Patterns ({})", v["pattern_count"]), Some(256.0));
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

fn tracks_col(s: &App, t: &Theme, d: &DeskView, v: &Value) -> El {
    let cur = v["current"].as_i64().unwrap_or(-1);
    let shown = crate::pattern_devices::pattern(s, v);
    let mut c = column(t, "p13-tracks", &format!("Pattern Editor tracks ({})", v["track_count"]), None).child(crate::pattern_devices::pattern_chips(s, t, v));
    for r in v["tracks"].as_array().into_iter().flatten() {
        let (id, n, ty) = (r["track"].as_str().unwrap_or("").to_string(), r["name"].as_str().unwrap_or(""), r["type"].as_str().unwrap_or(""));
        let clip = r["clips"].as_array().into_iter().flatten().find(|x| x["pattern"].as_i64() == Some(cur.max(0)));
        let notes = clip.and_then(|x| x["notes"].as_i64()).map_or(String::new(), |k| format!(", {k} notes"));
        let what = format!("{ty}{}{}{notes}", if r["muted"] == true { ", muted" } else { "" }, if r["soloed"] == true { ", soloed" } else { "" });
        c = c.child(row().gap(4.0).center_y().role("listitem").label(format!("Pattern Editor track {}: {n}, {what}", r["index"].as_i64().unwrap_or(0) + 1))
            .child(label(format!("{}", r["index"].as_i64().unwrap_or(0) + 1), T_SMALL, t.text_dim).w(16.0))
            .child(name_mute_solo(s, t, "p13", r))
            .child(label(what, T_SMALL, t.text_dim).grow(1.0).truncate())
            .children((ty != "automation").then(|| crate::pattern_devices::open(t, &id, n)))
            .child(btn(t, format!("p13-rm-{id}"), "Remove", format!("Remove {n} from the Pattern Editor, with its clips (Undo builds it again)"), act("pattern.track_remove", json!({"track": id}), "Remove Pattern Editor Track"))));
        c = c.children(crate::pattern_devices::clip_of(r, shown).map(|clip| crate::pattern_devices::steps(t, d, &clip, &id, n)));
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
    let mut c = rune::col().key("p13-add").role("group").label("Add a track").w_full().gap(4.0).child(crate::ui::section(t, "Add a track")).child(ty)
        .child(line("Name", entry(t, "p13-name", "Name of the new Pattern Editor track (empty: the engine's)", 150.0, &s.desk.w13.pat_name, |s| &mut s.desk.w13.pat_name, |s, _| { add(s); true })));
    if cur == "instrument" || cur.is_empty() {
        c = c.child(line("Instrument", entry(t, "p13-instrument", "Instrument plug-in of this build, like kicker (empty: the default)", 150.0, &s.desk.w13.pat_instrument, |s| &mut s.desk.w13.pat_instrument, |s, _| { add(s); true })));
    }
    c.child(on_do(crate::ui::button(t).key("p13-add-track").label("Add Pattern Editor track").help("Add the track to the Pattern Editor with one clip per pattern (one undo step)").child(label("Add track", T_SMALL, t.text)), add))
}

pub fn view(s: &App, t: &Theme, d: &DeskView, r0: El) -> El {
    match answer(d, t, "pattern.get_state", &json!({}), "p13-wait", "the Pattern Editor") {
        Ok(v) => r0.child(patterns_col(t, v).child(add_col(s, t, d))).child(tracks_col(s, t, d, v)),
        Err(e) => r0.child(e.child(add_col(s, t, d))),
    }
}
