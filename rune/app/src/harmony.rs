//! Harmony and tuning (W4): the scale context (`scale.get_state`: what the piano roll highlights
//! and snap and transpose-in-key use), the chord track (`chord.get_state`), the groove pool, the
//! session tuning table (`mts.get_state`) and the tuner's reading (`tuner.get_state`, read ten
//! times a second while shown; on the Dummy device it reads no level and says so). Every change is
//! a form (`tool_form`): one engine command, journalled where the engine journals it.

use rune::{El, col, row};
use serde_json::json;

use crate::command::Command;
use crate::model::{bar_beat, pitch_name};
use crate::state::*;
use crate::theme::*;
use crate::tool_table::HARMONY_GROUPS;
use crate::tools::{ToolAsk, ToolEdit, ToolKey};
use crate::tools_ui::TCmd;
use crate::ui::{button, label, on_cmd, section};

pub fn side_text(s: &App) -> String {
    let v = s.engine.tools();
    let scale = v.and_then(|v| v.got.iter().find(|(k, _)| matches!(k, ToolKey::Scale(_))).map(|(_, g)| g.value.clone()));
    match scale {
        Some(sc) if sc["scale_set"] == true => format!("Scale {} {}", sc["root_name"].as_str().unwrap_or(""), sc["scale"].as_str().unwrap_or("")),
        Some(_) => "No scale context set".into(),
        None => "Harmony and tuning".into(),
    }
}

pub fn view(s: &App, t: &Theme) -> El {
    let mut body = col().key("harmony").role("region").label("Harmony and tuning").grow(1.0).min_h(0.0).w_full().padding(8.0).gap(6.0).scroll(rune::ScrollSpec { stick_bottom: false });
    let Some(tv) = s.engine.tools() else { return body.child(label(crate::tools::NO_TOOLS, T_LABEL, t.text_dim).wrap()) };
    let clip = s.pr_clip.filter(|c| s.project.clip(*c).is_some_and(|c| c.is_midi()));
    let scale = tv.get(&ToolKey::Scale(clip)).or_else(|| tv.get(&ToolKey::Scale(None)));
    let scale_line = match scale {
        Some(sc) if sc["scale_set"] == true => {
            let fit = if sc["note_count"].as_i64().unwrap_or(0) > 0 { format!("; the open clip: {} notes in it, {} out", sc["notes_in_scale"], sc["notes_out_of_scale"]) } else { String::new() };
            format!("Scale context: {} {} (pitch classes {}){fit}", sc["root_name"].as_str().unwrap_or(""), sc["scale"].as_str().unwrap_or(""), sc["pitch_classes"])
        }
        Some(_) => "No scale context is set: choose a scale and root below (the piano roll then shades keys outside it).".into(),
        None => "Reading the scale context...".into(),
    };
    body = body.child(section(t, "Scale context")).child(label(scale_line, T_LABEL, t.text).wrap().key("harmony-scale"));
    if let Some(d) = tv.last.get("scale.detect") {
        body = body.child(label(format!("Detected: {}", crate::tools_panels::answer_text(d)), T_SMALL, t.text_dim).wrap().key("harmony-detected"));
    }
    // The chord track: each chord, its position, and a remove button.
    body = body.child(section(t, "Chord track"));
    match tv.get(&ToolKey::Chords).and_then(|c| c["events"].as_array()) {
        Some(ev) if !ev.is_empty() => {
            let mut list = col().key("chord-list").role("list").label(format!("Chord track, {} chords", ev.len())).gap(2.0);
            for e in ev {
                let pos = e["pos"].as_i64().or(e["position"].as_i64()).unwrap_or(0);
                let name = format!("{} {} at {}", e["root_name"].as_str().map(String::from).unwrap_or_else(|| pitch_name(e["key"].as_i64().unwrap_or(60) as u8)), e["chord"].as_str().or(e["name"].as_str()).unwrap_or(""), bar_beat(pos * crate::tools_ui::TS));
                let rm = ToolEdit::new("chord.remove", json!({"pos": pos})).refreshing(vec![ToolKey::Chords]);
                list = list.child(row().gap(6.0).center_y().role("listitem").label(name.clone())
                    .child(label(name, T_SMALL, t.text).grow(1.0).min_w(0.0))
                    .child(on_cmd(button(t).key(format!("chord-remove-{pos}")).label(format!("Remove the chord at tick {pos}")).child(label("Remove", T_SMALL, t.text)), Command::Tools(TCmd::Ask(ToolAsk::Edit(rm), Some("Remove Chord"))))));
            }
            body = body.child(list);
        }
        Some(_) => body = body.child(label("The chord track is empty.", T_SMALL, t.text_dim)),
        None => body = body.child(label(tv.errors.get(&ToolKey::Chords).cloned().unwrap_or_else(|| "Reading the chord track...".into()), T_SMALL, t.text_dim)),
    }
    if let Some(d) = tv.last.get("chord.detect") {
        let names: Vec<String> = d["slices"].as_array().or(d["chords"].as_array()).into_iter().flatten().take(8).map(|x| x["name"].as_str().or(x["chord"].as_str()).unwrap_or("?").to_string()).collect();
        body = body.child(label(format!("Detected chords: {}", if names.is_empty() { crate::tools_panels::answer_text(d) } else { names.join(", ") }), T_SMALL, t.text_dim).wrap().key("harmony-chords-detected"));
    }
    if let Some(g) = tv.get(&ToolKey::Grooves).and_then(|g| g["templates"].as_array()) {
        let names = g.iter().filter_map(|x| x["name"].as_str()).collect::<Vec<_>>().join(", ");
        body = body.child(label(format!("Groove pool: {}", if names.is_empty() { "empty".into() } else { names }), T_SMALL, t.text_dim).wrap().key("harmony-grooves"));
    }
    // Tuning: the session table and the tuner.
    body = body.child(section(t, "Tuning"));
    if let Some(m) = tv.get(&ToolKey::Mts) {
        let a4 = m["frequencies"].as_array().and_then(|f| f.get(69)).and_then(|x| x.as_f64()).unwrap_or(0.0);
        body = body.child(label(format!("Session tuning table: {}; A4 = {a4:.2} Hz; source {}; MTS-ESP library {}", if m["active"] == true { "ACTIVE (every instrument reads it)" } else { "inactive (12-TET)" }, m["source"].as_str().filter(|x| !x.is_empty()).unwrap_or("none"), m["mts_library"].as_str().unwrap_or("?")), T_SMALL, t.text).wrap().key("harmony-mts"));
    }
    if let Some(tu) = tv.get(&ToolKey::Tuner) {
        let reading = if tu["clear"] == true { format!("{} ({:+.0} cents), {:.1} Hz", tu["note"].as_str().unwrap_or("?"), tu["cents"].as_f64().unwrap_or(0.0), tu["hz"].as_f64().unwrap_or(0.0)) } else { format!("no clear pitch (level {:.4})", tu["level"].as_f64().unwrap_or(0.0)) };
        body = body.child(label(format!("Tuner listening to {}: {reading}", tu["source"].as_str().unwrap_or("?")), T_SMALL, t.text).wrap().key("harmony-tuner").role("status"));
    }
    body.child(crate::tool_form::groups(s, t, HARMONY_GROUPS))
}
