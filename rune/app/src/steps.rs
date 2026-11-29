//! The melodic step grid (W4): the open MIDI clip read as steps (`note.step_get_state`, the
//! engine's own reading of the clip's ordinary notes: nothing is stored apart from them). A cell
//! is a step and a key; pressing an empty one adds a note there, pressing a note removes it, and a
//! picked note's velocity, chance and ratchet step by one engine edit each (`note.step_set`, one
//! undo step per press). With a scale context the engine snaps a new cell's key into the scale.
//! The Beat/Bassline pattern editor of the Qt app edits the tracks inside a pattern track's
//! container, which the control surface does not reach (see the README): this grid works on the
//! song's MIDI clips, as the Qt app's melodic step grid does.

use rune::{Cursor, El, col, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::model::pitch_name;
use crate::state::*;
use crate::theme::*;
use crate::tools::{ToolAsk, ToolEdit, ToolKey};
use crate::tools_ui::TCmd;
use crate::ui::{button, label, on_cmd, toggle};

const CW: f32 = 22.0;
const RH: f32 = 16.0;
const PICK: (&str, &str) = ("note.step_set", "pick");

fn edit(clip: crate::model::ClipId, step_ticks: i64, edits: Value, label: &'static str) -> Command {
    let e = ToolEdit::new("note.step_set", json!({"edits": edits, "step_ticks": step_ticks})).on_clip(clip);
    Command::Tools(TCmd::Ask(ToolAsk::Edit(e), Some(label)))
}

pub fn side_text(s: &App) -> String {
    let Some(c) = s.pr_clip.and_then(|c| s.project.clip(c)) else { return "Step grid: open a MIDI clip".into() };
    let n = s.engine.tools().and_then(|v| v.get(&ToolKey::Steps(c.id, s.tools.step_ticks)).map(|x| x["count"].as_i64().unwrap_or(0)));
    format!("Steps of {} · {} ticks a step · {} notes", c.name, s.tools.step_ticks, n.map_or("?".into(), |n| n.to_string()))
}

pub fn view(s: &App, t: &Theme) -> El {
    let mut body = col().key("steps").role("region").label("Step grid").grow(1.0).min_h(0.0).w_full().padding(8.0).gap(6.0).scroll(rune::ScrollSpec { stick_bottom: false });
    let Some(tv) = s.engine.tools() else { return body.child(label(crate::tools::NO_TOOLS, T_LABEL, t.text_dim).wrap()) };
    let Some(clip) = s.pr_clip.filter(|c| s.project.clip(*c).is_some_and(|c| c.is_midi())) else {
        return body.child(label("Open a MIDI clip (double-click it, or select it and press P) to edit it as steps.", T_LABEL, t.text_dim).wrap());
    };
    let st = s.tools.step_ticks;
    let mut sizes = row().key("step-sizes").role("radiogroup").label("Step size").gap(4.0).child(label("Step", T_SMALL, t.text_dim));
    for (ticks, name) in [(6, "1/32"), (12, "1/16"), (24, "1/8"), (48, "1/4")] {
        let on = st == ticks;
        sizes = sizes.child(on_cmd(toggle(t, on, t.accent).key(format!("chip-step-{ticks}")).role("radio").label(format!("Steps of {name}")).child(label(name, T_SMALL, if on { t.on_accent } else { t.text_dim })), Command::Tools(TCmd::StepTicks(ticks))));
    }
    body = body.child(sizes);
    let Some(v) = tv.get(&ToolKey::Steps(clip, st)).cloned() else {
        return body.child(label(tv.errors.get(&ToolKey::Steps(clip, st)).cloned().unwrap_or_else(|| "Reading the clip's steps...".into()), T_LABEL, t.text_dim).wrap());
    };
    let notes: Vec<Value> = v["notes"].as_array().cloned().unwrap_or_default();
    let steps = v["steps"].as_i64().unwrap_or(16).clamp(1, 128) as usize;
    let keys: Vec<i64> = notes.iter().filter_map(|n| n["key"].as_i64()).collect();
    let hi = (keys.iter().copied().max().unwrap_or(72).max(67) + 2).min(127);
    let lo = (keys.iter().copied().min().unwrap_or(60).min(hi - 12) - 2).max(0).max(hi - 36);
    let picked = s.tools.values.get(&(PICK.0, PICK.1)).cloned();
    let mut grid = col().key("step-grid").role("grid").label(format!("Step grid: {steps} steps, keys {} to {}", pitch_name(lo as u8), pitch_name(hi as u8))).gap(1.0);
    for key in (lo..=hi).rev() {
        let in_scale = notes.iter().find(|n| n["key"] == key).and_then(|n| n["in_scale"].as_bool());
        let mut r = row().gap(1.0).child(label(pitch_name(key as u8), T_SMALL, if in_scale == Some(false) { t.mute } else { t.text_dim }).w(34.0));
        for step in 0..steps {
            let note = notes.iter().find(|n| n["key"] == key && n["step"] == step as i64);
            let id = note.and_then(|n| n["note"].as_str()).map(String::from);
            let is_pick = id.is_some() && id == picked;
            let what = match note {
                Some(n) => format!("Step {} {}: note, velocity {}, chance {}, ratchet {}{}", step + 1, pitch_name(key as u8), n["velocity"], n["chance"], n["ratchet"], if is_pick { ", picked" } else { "" }),
                None => format!("Step {} {}: empty", step + 1, pitch_name(key as u8)),
            };
            let beat = step as i64 * st % 48 == 0;
            let mut c = row().key(format!("step-{step}-{key}")).size(CW, RH).radius(2.0).role("button").label(what.clone()).help(what).focusable(true).cursor(Cursor::Pointer)
                .border(if is_pick { 2.0 } else { 1.0 }, if is_pick { t.select } else if beat { t.grid_bar } else { t.line });
            c = if let Some(n) = note { c.fill(t.bg.mix(t.accent, 0.35 + 0.6 * (n["velocity"].as_f64().unwrap_or(100.0) / 200.0) as f32)) } else { c.hover(t.control_hover) };
            let cmd = match &id {
                Some(id) if is_pick => edit(clip, st, json!([{"note": id, "remove": true}]), "Remove step"),
                Some(id) => Command::Tools(TCmd::Set { tool: PICK.0, field: PICK.1, value: id.clone() }),
                None => edit(clip, st, json!([{"step": step, "key": key}]), "Add step"),
            };
            r = r.child(on_cmd(c, cmd));
        }
        grid = grid.child(r);
    }
    body = body.child(label("Press an empty cell to add a note; press a note to pick it, press it again to remove it.", T_SMALL, t.text_faint).wrap()).child(grid);
    if let Some(n) = picked.as_ref().and_then(|p| notes.iter().find(|n| n["note"].as_str() == Some(p.as_str()))) {
        let id = n["note"].as_str().unwrap_or("").to_string();
        let mut props = row().key("step-props").gap(6.0).flex_wrap().child(label(format!("Picked {} at step {}", pitch_name(n["key"].as_i64().unwrap_or(60) as u8), n["step"].as_i64().unwrap_or(0) + 1), T_STRONG, t.text));
        for (field, by, lo, hi, lbl) in [("velocity", 10.0, 0.0, 200.0, "Velocity"), ("chance", 0.1, 0.0, 1.0, "Chance"), ("ratchet", 1.0, 1.0, 16.0, "Ratchet")] {
            let cur = n[field].as_f64().unwrap_or(0.0);
            let b = |sign: f64, txt: &str| {
                let nv = ((cur + sign * by) * 100.0).round() / 100.0;
                let ok = (lo..=hi).contains(&nv);
                let what = format!("{lbl} {txt} (now {cur})");
                let e = button(t).key(format!("step-{field}-{}", if sign < 0.0 { "dec" } else { "inc" })).label(what.clone()).help(what).child(label(txt, T_SMALL, t.text));
                if ok { on_cmd(e, edit(clip, st, json!([{"note": id, field: if field == "ratchet" { json!(nv as i64) } else if field == "velocity" { json!(nv as i64) } else { json!(nv) }}]), "Change step")) } else { e.fill(t.panel) }
            };
            props = props.child(label(format!("{lbl} {cur}"), T_SMALL, t.text_dim)).child(b(-1.0, "-")).child(b(1.0, "+"));
        }
        body = body.child(props);
    }
    let fill = ToolEdit::new("note.step_fill", json!({"step_ticks": st})).on_clip(clip);
    body.child(on_cmd(button(t).key("step-fill").label("Fill the clip's occupied steps with new keys of the scale (one undo step)").border(1.0, t.line).child(label("Fill steps with scale keys", T_SMALL, t.text)), Command::Tools(TCmd::Ask(ToolAsk::Edit(fill), Some("Fill steps")))))
}
