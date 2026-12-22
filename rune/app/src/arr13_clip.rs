//! W13: the Clip view, the selected clip's remaining Qt workflows (`ShellCommandMenus.cpp`
//! `populateClip`, `sampleClipMenus`; the clip's drawn gain envelope): the **gain envelope** of an
//! audio clip drawn over the clip's gain curve (`clip.fade_curve`: fades, envelope and gain as the
//! engine computes them) with its points as handles: a drag moves one (one `clip.gain_envelope_set`
//! at the drag's end), arrows move it a sixteenth or a dB (Shift: a beat, 6 dB), Delete removes it,
//! a press on the empty editor or a typed "beat dB" adds one, Clear removes all; **pre-fades**, the
//! **snap point**, the **loop source** the import detected, **Tempo Map From This Audio**; the
//! **link group** (members, in sync or divergent, Sync, Make Unique) and a MIDI clip's
//! **controller lanes to and from automation**.

use rune::{Cursor, Drag, El, Key, Phase, Tx, canvas, el, row};
use serde_json::{Value, json};

use crate::arr13::{BEAT, answer, beats, read, say, sel_clip, trk};
use crate::command::Command;
use crate::desk::{DeskCmd, DeskView};
use crate::desk_ui::{act, btn, chip, column, note, value};
use crate::state::*;
use crate::theme::*;
use crate::ui::{entry, label};

const W: f32 = 420.0;
const H: f32 = 120.0;
const DB_LO: f64 = -60.0;
const DB_HI: f64 = 24.0;

pub fn wants(s: &App) -> Vec<(String, Value)> {
    let Some((c, audio, _)) = sel_clip(s) else { return Vec::new() };
    let me = json!({"clip": c});
    // `clip.get_state` for the snap point (`snap_ticks`, published since the engine built from 9366e3f4af).
    let mut w = vec![read("clip.link_get_state", me.clone()), read("clip.fade_curve", json!({"clip": c, "points": 64})), read("clip.get_state", me.clone())];
    if audio {
        w.extend([read("clip.gain_envelope_get", me.clone()), read("clip.pre_fade", me.clone()), read("clip.source_get_state", me)]);
    } else if let Some(t) = s.focus_track() {
        w.extend([read("clip.controllers_get", me), read("automation.get_state", json!({"track": trk(t)}))]);
    }
    w
}

fn y_of(db: f64) -> f32 {
    ((DB_HI - db.clamp(DB_LO, DB_HI)) / (DB_HI - DB_LO)) as f32 * H
}
fn db_of_gain(g: f64) -> f64 {
    if g <= 0.001 { DB_LO } else { 20.0 * g.log10() }
}

/// The envelope's points as the engine last answered them: (tick, dB).
pub fn points(s: &App, clip: &str) -> Vec<(i64, f64)> {
    s.engine.desk().and_then(|d| d.get("clip.gain_envelope_get", &json!({"clip": clip}))).and_then(|v| v["points"].as_array().cloned()).unwrap_or_default()
        .iter().filter_map(|p| p["tick"].as_i64().zip(p["gain_db"].as_f64())).collect()
}

fn set(clip: &str, pts: &[(i64, f64)], label: &str) -> Command {
    let list: Vec<Value> = pts.iter().map(|(t, g)| json!({"tick": t, "gain_db": (g * 10.0).round() / 10.0})).collect();
    act("clip.gain_envelope_set", json!({"clip": clip, "points": list}), label)
}

/// A typed "beat dB" as an envelope point, or why not.
pub fn parse_point(text: &str) -> Result<(i64, f64), String> {
    let mut it = text.split_whitespace();
    match (it.next().and_then(|b| b.parse::<f64>().ok()), it.next().and_then(|g| g.trim_end_matches("dB").parse::<f64>().ok()), it.next()) {
        (Some(b), Some(g), None) if b.is_finite() && g.is_finite() => Ok(((b * BEAT as f64).round() as i64, g)),
        _ => Err(format!("\"{}\" is not a point: type the beat from the clip's start and the gain in dB, like \"1.5 -6\"", text.trim())),
    }
}

fn add_typed(s: &mut App, text: String) -> bool {
    let Some((c, _, _)) = sel_clip(s) else { return false };
    match parse_point(&text) {
        Ok((tick, g)) => {
            let mut pts = points(s, &c);
            pts.retain(|p| p.0 != tick);
            pts.push((tick, g));
            pts.sort_by_key(|p| p.0);
            s.desk.w13.env_sel = pts.iter().position(|p| p.0 == tick).unwrap_or(0);
            s.run(set(&c, &pts, "Gain Envelope Point"));
            true
        }
        Err(e) => {
            s.status = e;
            false
        }
    }
}

fn key_point(s: &mut App, clip: &str, len: i64, i: usize, ev: &rune::KeyEvent) -> bool {
    if ev.mods.ctrl || ev.mods.cmd || ev.mods.alt || ev.mods.logo {
        return false;
    }
    let mut pts = points(s, clip);
    let Some(&(t, g)) = pts.get(i) else { return false };
    let (dt, dg) = if ev.mods.shift { (BEAT, 6.0) } else { (BEAT / 4, 1.0) };
    let to = match ev.key {
        Key::Left => (t - dt, g),
        Key::Right => (t + dt, g),
        Key::Up => (t, g + dg),
        Key::Down => (t, g - dg),
        Key::Delete | Key::Backspace => {
            pts.remove(i);
            s.desk.w13.env_sel = i.saturating_sub(1);
            s.run(set(clip, &pts, "Remove Gain Envelope Point"));
            return true;
        }
        _ => return false,
    };
    if !(0..=len).contains(&to.0) || !(DB_LO..=DB_HI).contains(&to.1) {
        s.status = format!("An envelope point stays inside the clip (0 to {} beats) and between -60 and +24 dB", beats(len));
        return true;
    }
    pts[i] = to;
    s.run(set(clip, &pts, "Gain Envelope Point"));
    true
}

/// A handle's place for a drag that travelled (dx, dy) points from (tick, dB): held inside the editor.
pub fn dragged(from: (i64, f64), dx: f32, dy: f32, len: i64) -> (i64, f64) {
    let t = from.0 + (dx as f64 * len as f64 / W as f64).round() as i64;
    let g = from.1 - dy as f64 * (DB_HI - DB_LO) / H as f64;
    (t.clamp(0, len), (g.clamp(DB_LO, DB_HI) * 10.0).round() / 10.0)
}

fn drag_point(s: &mut App, clip: &str, len: i64, i: usize, d: &mut Drag, tx: &mut Tx) {
    let mut pts = points(s, clip);
    let Some(&from) = pts.get(i) else { return };
    let at = dragged(from, d.dx, d.dy, len);
    match d.phase {
        Phase::Up => {
            s.desk.w13.env_drag = None;
            s.desk.w13.env_sel = i;
            if !d.cancelled() && at != from {
                pts[i] = at;
                pts.sort_by_key(|p| p.0);
                s.run(set(clip, &pts, "Gain Envelope Point"));
            }
        }
        _ => s.desk.w13.env_drag = Some((i, at.0, at.1)),
    }
    tx.instant();
}

/// A press on the empty editor adds a point there.
fn press_empty(s: &mut App, clip: &str, len: i64, d: &mut Drag, tx: &mut Tx) {
    if d.phase == Phase::Up && !d.cancelled() && d.dx.abs() < 3.0 && d.dy.abs() < 3.0 {
        let tick = ((d.x / d.w.max(1.0)) as f64 * len as f64).round() as i64;
        let g = DB_HI - (d.y / d.h.max(1.0)) as f64 * (DB_HI - DB_LO);
        let mut pts = points(s, clip);
        let at = (tick.clamp(0, len), (g.clamp(DB_LO, DB_HI) * 10.0).round() / 10.0);
        pts.retain(|p| p.0 != at.0);
        pts.push(at);
        pts.sort_by_key(|p| p.0);
        s.desk.w13.env_sel = pts.iter().position(|p| p.0 == at.0).unwrap_or(0);
        s.run(set(clip, &pts, "Gain Envelope Point"));
    }
    tx.instant();
}

fn envelope_col(s: &App, t: &Theme, clip: &str, len: i64, env: &Value, curve: Option<&Value>) -> El {
    let pts: Vec<(i64, f64)> = env["points"].as_array().into_iter().flatten().filter_map(|p| p["tick"].as_i64().zip(p["gain_db"].as_f64())).collect();
    let x_of = |tick: f64| (tick / len.max(1) as f64) as f32 * W;
    let line: Vec<[f32; 2]> = curve.and_then(|c| c["curve"].as_array()).into_iter().flatten().filter_map(|p| p["tick"].as_f64().zip(p["gain"].as_f64())).map(|(tk, g)| [x_of(tk), y_of(db_of_gain(g))]).collect();
    let mut sh = rune::Shape::new().stroke(vec![[0.0, y_of(0.0)], [W, y_of(0.0)]], 1.0, t.grid_beat);
    if line.len() > 1 {
        sh = sh.stroke(line, 1.5, t.accent);
    }
    let (ck, lk) = (clip.to_string(), len);
    let mut ed = el().key("c13-env").size(W, H).fill(t.control).border(1.0, t.line).role("group").label(format!("Gain envelope: {} points over {} beats, -60 to +24 dB. Press to add a point", pts.len(), beats(len)))
        .cursor(Cursor::Crosshair).child(canvas(sh).absolute(0.0, 0.0).size(W, H).inert())
        .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| press_empty(s, &ck, lk, d, tx));
    for (i, (tk, g)) in pts.iter().enumerate() {
        let (tk, g) = s.desk.w13.env_drag.filter(|d| d.0 == i).map_or((*tk, *g), |d| (d.1, d.2));
        let name = format!("Envelope point {}: beat {}, {:+.1} dB", i + 1, beats(tk), g);
        let (c1, c2) = (clip.to_string(), clip.to_string());
        ed = ed.child(el().key(format!("c13-pt-{i}")).absolute(x_of(tk as f64) - 6.0, y_of(g) - 6.0).size(12.0, 12.0).radius(6.0).fill(if s.desk.w13.env_sel == i { t.accent } else { t.text }).border(1.0, t.panel)
            .role("slider").label(name.clone()).a11y_value(format!("{:+.1} dB at beat {}", g, beats(tk))).help(format!("{name}. Drag, or arrows (Shift: a beat, 6 dB); Delete removes it"))
            .focusable(true).focus_ring(2.0, 1.0, t.accent).cursor(Cursor::Pointer)
            .on_key(move |s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| key_point(s, &c1, len, i, ev))
            .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| drag_point(s, &c2, len, i, d, tx)));
    }
    let here = (s.position() / 10 - s.sel.clips().first().and_then(|id| s.project.clip(*id)).map_or(0, |c| c.start / 10)).clamp(0, len);
    let mut with_here = pts.clone();
    with_here.retain(|p| p.0 != here);
    with_here.push((here, 0.0));
    with_here.sort_by_key(|p| p.0);
    column(t, "c13-envelope", "Gain envelope", Some(W + 20.0)).child(ed)
        .child(row().gap(4.0).center_y().child(label("Point", T_SMALL, t.text_dim))
            .child(entry(t, "c13-env-typed", "Add or replace a point: the beat from the clip's start and the gain in dB, like 1.5 -6", 110.0, &s.desk.w13.param, |s| &mut s.desk.w13.param, add_typed))
            .child(btn(t, "c13-env-here".into(), "Add at play head", format!("Add a 0 dB point at the play head (beat {} of the clip)", beats(here)), set(clip, &with_here, "Gain Envelope Point")))
            .child(btn(t, "c13-env-clear".into(), "Clear", "Remove every point of the envelope".into(), if pts.is_empty() { say("The envelope has no point") } else { set(clip, &[], "Clear Gain Envelope") })))
        .child(note(t, format!("{} of {} points. The line is the clip's whole gain curve as the engine computes it: gain, fades and this envelope.", pts.len(), env["max_points"].as_i64().unwrap_or(32))))
}

fn audio_col(s: &App, t: &Theme, d: &DeskView, clip: &str) -> El {
    let me = json!({"clip": clip});
    let mut c = column(t, "c13-audio", "Audio clip", Some(300.0));
    if let Some(p) = d.get("clip.pre_fade", &me) {
        let f = |k: &str| p[k].as_i64().unwrap_or(0);
        c = c.child(row().gap(4.0).center_y().child(label("Pre-fade in", T_SMALL, t.text_dim).grow(1.0)).child(value(s, t, format!("c13-pre-in:{clip}"), "Pre-fade in, beats before the clip (0..80)", beats(f("fade_in")), beats(f("fade_in")), 56.0)))
            .child(row().gap(4.0).center_y().child(label("Pre-fade out", T_SMALL, t.text_dim).grow(1.0)).child(value(s, t, format!("c13-pre-out:{clip}"), "Pre-fade out, beats after the clip (0..80)", beats(f("fade_out")), beats(f("fade_out")), 56.0)))
            .child(note(t, format!("Hidden audio before the in-point for the fade-in: {} beats.", beats(f("lead_ticks")))));
    }
    if let Some(v) = d.get("clip.source_get_state", &me) {
        let tempo = if v["source_tempo"]["found"] == true { format!("{:.1} BPM", v["source_tempo"]["bpm"].as_f64().unwrap_or(0.0)) } else { "no tempo found".into() };
        let key = if v["source_key"]["found"] == true { format!("{} {}", v["source_key"]["tonic"].as_str().unwrap_or(""), v["source_key"]["scale"].as_str().unwrap_or("")) } else { "no key found".into() };
        c = c.child(crate::ui::section(t, "Loop source")).child(label(format!("{}: {tempo}, {key}", if v["analysed"] == true { "Analysed" } else { "Not analysed" }), T_SMALL, t.text).wrap())
            .child(note(t, format!("Loop mode {}; tempo {}followed, key {}followed; plays {} ({}), transposed {:+}.", v["loop_mode"].as_str().unwrap_or(""), if v["tempo_followed"] == true { "" } else { "not " },
                if v["key_followed"] == true { "" } else { "not " }, v["tempo_mode"].as_str().unwrap_or(""), v["stretch"].as_str().unwrap_or(""), v["transpose_applied"].as_i64().unwrap_or(0))));
    }
    c.child(crate::ui::section(t, "Beat mapping"))
        .child(row().gap(4.0).center_y().child(btn(t, "c13-tempo-map".into(), "Tempo map from this audio", "Write a tempo event at every hit of the clip so the grid follows the playing (one beat a hit)".into(), act("transport.tempo_map_from_clip", me, "Tempo Map From Audio")))
            .child(label("beats a hit", T_SMALL, t.text_dim)).child(value(s, t, format!("c13-beats:{clip}"), "Beats each hit is after the one before (1..16); Enter writes the map", "1".into(), "2".into(), 40.0)))
}

fn common_col(s: &App, t: &Theme, d: &DeskView, clip: &str) -> El {
    let me = json!({"clip": clip});
    // The engine's own value, where it publishes one (an older engine answered a snap point only when it was set).
    let snap = d.get("clip.get_state", &me).and_then(|v| v["snap_ticks"].as_i64()).map(beats);
    let mut c = column(t, "c13-link", "Snap point and link group", Some(300.0))
        .child(row().gap(4.0).center_y().child(label("Snap point", T_SMALL, t.text_dim).grow(1.0)).child(value(s, t, format!("c13-snap:{clip}"), "Snap point, beats from the clip's start (0: the start)", snap.clone().unwrap_or_else(|| "set...".into()), snap.clone().unwrap_or_else(|| "0".into()), 56.0)))
        .child(note(t, if snap.is_some() { "The snap point is the engine's (0: the clip's start)." } else { "This engine does not report the clip's snap point: none is shown." }));
    let Some(v) = d.get("clip.link_get_state", &me) else { return c.child(note(t, "Reading the link group...")) };
    if v["linked"] != true {
        return c.child(note(t, "This clip is in no link group (Clip > Link Clips makes one)."));
    }
    let g = &v["groups"][0];
    let ids = |k: &str| g[k].as_array().into_iter().flatten().filter_map(|x| x.as_str()).collect::<Vec<_>>().join(", ");
    c = c.child(label(format!("Group {}: {} members sharing their {}, {} notes", g["group"], g["size"], g["content"].as_str().unwrap_or(""), g["notes"]), T_SMALL, t.text).wrap())
        .child(note(t, format!("Reference {}. In sync: {}. Divergent: {}.", g["reference"].as_str().unwrap_or(""), ids("in_sync"), if g["divergent"].as_array().is_some_and(|x| !x.is_empty()) { ids("divergent") } else { "none".into() })));
    c.child(row().gap(3.0).flex_wrap()
        .child(btn(t, "c13-link-sync".into(), "Sync group to this clip", "Give every other member of the link group this clip's content".into(), act("clip.link_sync", me.clone(), "Sync Link Group")))
        .child(btn(t, "c13-link-unique".into(), "Make unique", "Take this clip out of its link group with a copy of its content".into(), act("clip.link_make_unique", me, "Make Clip Unique"))))
}

fn chosen_lane(s: &App, lanes: &[String]) -> Option<String> {
    let typed = s.desk.w13.lane.text.trim();
    if !typed.is_empty() {
        return Some(typed.to_string());
    }
    s.desk.choice("c13-lane").map(String::from).filter(|l| lanes.contains(l)).or_else(|| lanes.first().cloned())
}

fn midi_col(s: &App, t: &Theme, d: &DeskView, clip: &str, tr: &str) -> El {
    let lanes: Vec<String> = d.get("clip.controllers_get", &json!({"clip": clip})).and_then(|v| v["lanes"].as_array().cloned()).unwrap_or_default().iter().filter_map(|l| l["lane"].as_str().map(String::from)).collect();
    let params: Vec<(String, String)> = d.get("automation.get_state", &json!({"track": tr})).and_then(|v| v["tracks"][0]["parameters"].as_array().cloned()).unwrap_or_default().iter().take(64)
        .filter_map(|p| p["id"].as_str().zip(p["name"].as_str()).map(|(a, b)| (a.to_string(), b.to_string()))).collect();
    let lane = chosen_lane(s, &lanes);
    let par = s.desk.choice("c13-param").map(String::from).filter(|p| params.iter().any(|x| x.0 == *p)).or_else(|| params.first().map(|p| p.0.clone()));
    let mut c = column(t, "c13-cc", "Controllers and automation", Some(360.0));
    let mut lr = row().gap(3.0).flex_wrap().role("radiogroup").label("Controller lane");
    for l in &lanes {
        lr = lr.child(chip(t, format!("c13-lane-{l}"), l, format!("Controller lane {l}"), lane.as_deref() == Some(l.as_str()), Command::Desk(DeskCmd::Choose { slot: "c13-lane".into(), value: l.clone() })));
    }
    c = c.child(lr).child(row().gap(4.0).center_y().child(label("Lane", T_SMALL, t.text_dim))
        .child(entry(t, "c13-lane-typed", "A lane to write: cc:<0..127> (empty: the lit lane)", 110.0, &s.desk.w13.lane, |s| &mut s.desk.w13.lane, |_, _| true)));
    let mut pr = row().gap(3.0).flex_wrap().role("radiogroup").label("Device parameter");
    for (id, n) in &params {
        pr = pr.child(chip(t, format!("c13-param-{id}"), n, format!("Parameter {n} ({id})"), par.as_deref() == Some(id.as_str()), Command::Desk(DeskCmd::Choose { slot: "c13-param".into(), value: id.clone() })));
    }
    c = c.child(pr);
    let go = |cmd: &str, label: &str| match (&lane, &par) {
        (Some(l), Some(p)) => act(cmd, json!({"clip": clip, "lane": l, "parameter": p}), label),
        (None, _) => say("Type a lane (like cc:1), or draw one in the piano roll's controller lanes first"),
        (_, None) => say("The clip's track has no device parameter to automate"),
    };
    c.child(row().gap(3.0).flex_wrap()
        .child(btn(t, "c13-to-auto".into(), "Lane to automation", "Copy the controller lane to the parameter's automation (CC 0..127 spans the parameter's range)".into(), go("clip.controllers_to_automation", "Controllers to Automation")))
        .child(btn(t, "c13-from-auto".into(), "Automation to lane", "Copy the parameter's automation inside the clip into the controller lane, replacing it".into(), go("clip.controllers_from_automation", "Controllers From Automation"))))
}

pub fn view(s: &App, t: &Theme, d: &DeskView, r0: El) -> El {
    let Some((clip, audio, len)) = sel_clip(s) else {
        return r0.child(column(t, "c13-none", "Clip", None).child(note(t, "Select a clip: an audio clip shows its gain envelope, pre-fades and loop source; a MIDI clip its controller lanes; both the snap point and the link group.")));
    };
    let mut r = r0;
    if audio {
        r = match answer(d, t, "clip.gain_envelope_get", &json!({"clip": clip}), "c13-wait", "the gain envelope") {
            Ok(env) => r.child(envelope_col(s, t, &clip, len, env, d.get("clip.fade_curve", &json!({"clip": clip, "points": 64})))),
            Err(e) => r.child(e),
        };
        r = r.child(audio_col(s, t, d, &clip));
    } else if let Some(tr) = s.focus_track() {
        r = r.child(midi_col(s, t, d, &clip, &trk(tr)));
    }
    r.child(common_col(s, t, d, &clip))
}

#[cfg(test)]
mod tests {
    use super::{dragged, parse_point};

    #[test]
    fn a_typed_point_is_beats_and_db_and_a_drag_stays_inside_the_editor() {
        assert_eq!(parse_point("1.5 -6"), Ok((72, -6.0)));
        assert_eq!(parse_point(" 0 3dB "), Ok((0, 3.0)));
        assert!(parse_point("1.5").is_err() && parse_point("a b").is_err() && parse_point("1 2 3").is_err());
        // 420 points are the clip's 192 ticks; 120 points are 84 dB.
        assert_eq!(dragged((0, 0.0), 210.0, 10.0, 192), (96, -7.0));
        assert_eq!(dragged((96, 0.0), 900.0, -900.0, 192), (192, 24.0));
    }
}
