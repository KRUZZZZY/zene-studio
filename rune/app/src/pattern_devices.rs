//! W17: what a Pattern Editor track plays, edited in place: its devices in the track window, and its notes as steps
//! in the Pattern view (the Qt pattern editor's beat rows).
//!
//! - **Devices** (`dsp.get_state` with the track as target): the instrument, its parameters as knobs, choosing
//!   another (`plugin.load`; the engine keeps no undo of a replaced instrument, and the list says so), and the
//!   effects as the Chain view's cards (`cards_ui.rs`).
//! - **Steps** (`note.step_get_state` of the clip the shown pattern plays on the track): a button per sixteenth.
//!   Pressing an empty step adds a note one step long at A4, the key the Qt editor's steps play; pressing a step
//!   that has notes removes them (`note.step_set`). One press, one undo step. A step whose notes are of other keys is
//!   shown as filled too, and says which.
//!
//! An engine before `zene-w5` has no track by a Pattern Editor track's id for either: its refusal is shown instead.

use rune::{El, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::{DeskCmd, DeskView};
use crate::desk_ui::{act, btn, chip, note};
use crate::knobs::Owner;
use crate::mixer_model::DeviceView;
use crate::state::*;
use crate::theme::*;
use crate::ui::label;

/// The key a new step plays (Qt's `DefaultKey`).
const KEY: i64 = 69;
/// Steps drawn of one clip (four bars of sixteenths).
const STEPS: i64 = 64;

fn choose(slot: &str, value: String) -> Command {
    Command::Desk(DeskCmd::Choose { slot: slot.into(), value })
}

// ---- devices ----------------------------------------------------------------------------------

pub fn wants(s: &App, track: &str) -> Vec<(String, Value)> {
    let mut w = vec![("dsp.get_state".to_string(), json!({"target": track}))];
    if s.desk.choice("pt-inst") == Some(track) {
        w.push(("plugin.list".into(), json!({"kind": "instrument"})));
    }
    w
}

/// The instrument and the effects of a Pattern Editor track.
pub fn devices(s: &App, t: &Theme, d: &DeskView, track: &str, name: &str, synth: bool) -> El {
    let c = rune::col().w_full().gap(4.0).key("pt-devices").role("group").label(format!("Devices of {name}")).child(crate::ui::section(t, "Instrument and effects"));
    let args = json!({"target": track});
    let Some(v) = d.get("dsp.get_state", &args) else {
        return c.child(note(t, d.failure("dsp.get_state", &args).map_or("Reading its devices...".to_string(), |e| format!("The engine: {e}"))));
    };
    let chain = &v["chains"][0];
    let mut c = c;
    if synth {
        // An instrument track the Pattern Editor made without a plug-in has none until one is chosen.
        let has = chain["instrument"].is_object();
        let inst = chain["instrument"]["display_name"].as_str().unwrap_or("No instrument");
        let (list, knobs) = (s.desk.choice("pt-inst") == Some(track), s.desk.choice("cards-knobs") == Some("inst"));
        c = c.child(row().gap(4.0).center_y().child(label(inst.to_string(), T_LABEL, t.text))
            .children(has.then(|| chip(t, "pt-params".into(), "Params", format!("{inst}'s parameters"), knobs, choose("cards-knobs", if knobs { String::new() } else { "inst".into() }))))
            .child(chip(t, "pt-change".into(), if has { "Change..." } else { "Choose..." }, format!("Choose the instrument of {name}"), list, choose("pt-inst", if list { String::new() } else { track.into() }))));
        if list {
            c = c.child(instruments(t, d, track, name));
        }
        if knobs && has {
            c = c.child(crate::knobs::group(s, t, &Owner::Device(track.into(), "inst".into(), inst.into()), &crate::knobs::device_rows(&chain["instrument"])));
        }
    }
    let fx: Vec<DeviceView> = chain["devices"].as_array().into_iter().flatten().map(crate::cards_ui::device_view).collect();
    c.child(row().key("pt-scroll").w_full().scroll_x().child(crate::cards_ui::chain_row(s, t, d, track, 0, "Effects", &fx)))
}

fn instruments(t: &Theme, d: &DeskView, track: &str, name: &str) -> El {
    let args = json!({"kind": "instrument"});
    let mut c = rune::col().w_full().gap(3.0).key("pt-insts").role("group").label(format!("Instruments for {name}"))
        .child(note(t, "The chosen instrument replaces the one there, with its settings; the engine cannot undo that."));
    let Some(v) = d.get("plugin.list", &args) else {
        return c.child(note(t, d.failure("plugin.list", &args).unwrap_or("Reading the instruments...").to_string()));
    };
    let mut g = row().w_full().gap(2.0).flex_wrap();
    for x in v["devices"].as_array().into_iter().flatten().filter(|x| x["loadable"] != false) {
        let (id, n) = (x["id"].as_str().unwrap_or("").to_string(), x["display_name"].as_str().unwrap_or("").to_string());
        let go = act("plugin.load", json!({"target": track, "device": id}), "Choose Instrument");
        g = g.child(crate::ui::on_do(crate::ui::button(t).key(format!("pt-inst-{id}")).h(TARGET).label(format!("Load {n} into {name}")).child(label(n, T_SMALL, t.text)), move |s: &mut App| {
            s.run(go.clone());
            s.desk.choose("pt-inst", "");
        }));
    }
    c = c.child(g);
    c
}

// ---- steps ------------------------------------------------------------------------------------

/// The pattern whose steps are shown: the chosen one, else the one the engine's editor shows.
pub fn pattern(s: &App, v: &Value) -> i64 {
    let has = |n: i64| v["patterns"].as_array().is_some_and(|p| p.iter().any(|x| x["pattern"].as_i64() == Some(n)));
    s.desk.choice("p13-pattern").and_then(|p| p.parse().ok()).filter(|n| has(*n)).unwrap_or_else(|| v["current"].as_i64().unwrap_or(0).max(0))
}

/// The clip a pattern plays on a track, by the row of `pattern.get_state`.
pub fn clip_of(r: &Value, pattern: i64) -> Option<String> {
    (r["type"] == "instrument").then_some(())?;
    r["clips"].as_array()?.iter().find(|c| c["pattern"].as_i64() == Some(pattern))?["clip"].as_str().map(String::from)
}

/// The step reads of the shown pattern: one per instrument track.
pub fn step_wants(s: &App) -> Vec<(String, Value)> {
    let Some(v) = s.engine.desk().and_then(|d| d.get("pattern.get_state", &json!({}))) else { return Vec::new() };
    let p = pattern(s, v);
    v["tracks"].as_array().into_iter().flatten().filter_map(|r| clip_of(r, p)).map(|c| ("note.step_get_state".to_string(), json!({"clip": c}))).collect()
}

/// The chips that choose the pattern whose steps are shown.
pub fn pattern_chips(s: &App, t: &Theme, v: &Value) -> El {
    let cur = pattern(s, v);
    let mut c = row().gap(3.0).center_y().flex_wrap().key("p13-shown").role("radiogroup").label("Pattern whose steps are shown").child(label("Steps of", T_SMALL, t.text_dim));
    for p in v["patterns"].as_array().into_iter().flatten() {
        let (i, n) = (p["pattern"].as_i64().unwrap_or(0), p["name"].as_str().unwrap_or("").to_string());
        c = c.child(chip(t, format!("p13-show-{i}"), &n, format!("Show the steps of pattern {i}: {n}"), i == cur, choose("p13-pattern", i.to_string())));
    }
    c
}

/// One track's steps in the shown pattern.
pub fn steps(t: &Theme, d: &DeskView, clip: &str, track: &str, name: &str) -> El {
    let args = json!({"clip": clip});
    let Some(v) = d.get("note.step_get_state", &args) else {
        return note(t, d.failure("note.step_get_state", &args).map_or("Reading its steps...".to_string(), |e| format!("Its steps cannot be edited here: {e}")));
    };
    let n = v["steps"].as_i64().unwrap_or(16);
    let mut r = row().gap(2.0).flex_wrap().key(format!("p13-steps-{track}")).role("group").label(format!("Steps of {name}"));
    for k in 0..n.clamp(0, STEPS) {
        let here: Vec<&Value> = v["notes"].as_array().into_iter().flatten().filter(|x| x["step"].as_i64() == Some(k)).collect();
        let on = !here.is_empty();
        let keys: Vec<String> = here.iter().filter_map(|x| x["key"].as_i64()).map(crate::rack_ui::note_name).collect();
        let edits: Vec<Value> = if on { here.iter().map(|x| json!({"note": x["note"], "remove": true})).collect() } else { vec![json!({"step": k, "key": KEY})] };
        let c = act("note.step_set", json!({"clip": clip, "edits": edits}), if on { "Clear Step" } else { "Set Step" });
        let what = format!("Step {} of {name}{}", k + 1, if on { format!(": {}", keys.join(", ")) } else { String::new() });
        // Four to a beat: the beats are told apart by a gap.
        r = r.child(crate::ui::on_cmd(crate::ui::toggle(t, on, t.accent).key(format!("p13-step-{track}-{k}")).w(TARGET).h(TARGET).label(what.clone()).help(what), c));
        if k % 4 == 3 && k + 1 < n {
            r = r.child(rune::el().w(3.0).h(TARGET));
        }
    }
    if n > STEPS {
        r = r.child(note(t, format!("The first {STEPS} of {n} steps.")));
    }
    r
}

/// Open the window of a track (the row's Open button).
pub fn open(t: &Theme, id: &str, n: &str) -> El {
    btn(t, format!("p13-open-{id}"), "Open", format!("The window of {n}: its instrument, effects and own knobs"), Command::Desk(DeskCmd::TrackWindow(Some(id.to_string()))))
}
