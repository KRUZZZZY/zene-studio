//! W8: the arrangement's remaining Qt workflows, as the Arrangement panel's "More" column and
//! menu rows: a clip's free time scale and its VCA edit-group edits (`vca.edit_*`, the phase-locked
//! multitrack edits); a track's role (neutral row / instrument), flatten, spacer, preset save and
//! load, MIDI input transform and articulations; named visibility sets; the arranger's automatic
//! fades, zoom presets, snap to zero crossings and section move. Every value shown is the engine's
//! (`ArrangeView::extra`, read only while a menu or the panel is shown); every edit one engine undo
//! step through `arr_op` (`ArrOp::Raw`), refusals in the engine's words.

use rune::{El, TextEdit, col, row};
use serde_json::{Value, json};
use zene_link::store::Scope;

use crate::arrange_cmd::ArrCmd;
use crate::arrange_model::{ArrOp, ArrangeView};
use crate::command::Command;
use crate::model::*;
use crate::state::*;
use crate::theme::*;
use crate::ui::{button, entry, label, on_cmd, section, toggle};

/// The extras' reads: (name, command, per inspected track).
pub const READS: [(&str, &str, bool); 5] = [("vis_sets", "track.visibility_set_list", false), ("spacers", "track.spacers", false), ("vca", "vca.list", false), ("input_transform", "track.input_transform_get", true), ("articulations", "track.articulations", true)];
/// The Qt menu's automatic fade lengths (ms) and zoom presets (points per bar).
pub const AUTO_FADES: [i64; 5] = [0, 2, 5, 10, 20];
pub const ZOOMS: [f32; 5] = [16.0, 32.0, 64.0, 128.0, 256.0];

#[derive(Default)]
pub struct ExtraUi {
    pub scale_edit: TextEdit,
    pub preset_edit: TextEdit,
    pub set_edit: TextEdit,
    pub spacer_edit: TextEdit,
    pub artic_edit: TextEdit,
    /// The VCA group the clip's group edits use (its engine id).
    pub group: Option<String>,
}

/// A request the extras send (`edit` true: journalled, one undo step).
fn raw(cmd: &'static str, args: Value, tracks: Vec<(&'static str, TrackId)>, clips: Vec<(&'static str, ClipId)>, label: &'static str, edit: bool) -> ArrOp {
    let scopes = if cmd.starts_with("track.") && edit { vec![Scope::Tracks] } else { Vec::new() };
    ArrOp::Raw { cmd, args, tracks, clips, label, edit, scopes }
}

fn e(t: i64) -> i64 {
    (t / 10).max(0)
}

#[derive(Clone, Debug, PartialEq)]
pub enum XCmd {
    TimeScale,
    Vca(&'static str),
    VcaGroup,
    Role,
    Flatten,
    Spacer(i64),
    PresetSave,
    PresetLoad,
    Transform(&'static str, i64),
    TransformReset,
    ArticAdd,
    ArticRemove(usize),
    SetSave,
    SetApply(String),
    SetRemove(String),
    AutoFade(i64),
    Zoom(usize),
    ZeroCrossings,
    SectionMove(String, &'static str),
}

impl App {
    fn ex_track(&mut self) -> Option<TrackId> {
        let t = self.focus_track();
        if t.is_none() { self.status = "Select a track first".into(); }
        t
    }
    fn ex_clip(&mut self) -> Option<Clip> {
        let c = self.sel.clips().first().and_then(|id| self.project.clip(*id)).cloned();
        if c.is_none() { self.status = "Select a clip first".into(); }
        c
    }
    fn ex_view(&self, k: &str) -> Value {
        self.engine.arrange().and_then(|v| v.extra.get(k).cloned()).unwrap_or(Value::Null)
    }

    pub fn run_extra(&mut self, c: XCmd) {
        let here = self.position();
        match c {
            XCmd::TimeScale => {
                let txt = self.arr.extra.scale_edit.text.trim().to_string();
                match txt.parse::<f64>() {
                    Ok(f) if (0.125..=8.0).contains(&f) => { if let Some(cl) = self.ex_clip() { self.arr_op(ArrOp::TimeScale { clip: cl.id, factor: f }); } }
                    _ => self.status = format!("\"{txt}\" is not a time-scale factor in 0.125..8 (2 makes the clip twice as long)"),
                }
            }
            XCmd::VcaGroup => {
                let ids: Vec<String> = self.ex_view("vca")["groups"].as_array().into_iter().flatten().filter_map(|g| g["id"].as_str().map(String::from)).collect();
                let next = self.arr.extra.group.as_ref().and_then(|g| ids.iter().position(|x| x == g)).map_or(0, |i| (i + 1) % ids.len().max(1));
                self.arr.extra.group = ids.get(next).cloned();
                self.status = self.arr.extra.group.as_ref().map_or("There are no VCA groups (the Routing panel's VCA groups make one)".into(), |g| format!("Clip edits with VCA group {g}"));
            }
            XCmd::Vca(kind) => self.vca_edit(kind, here),
            XCmd::Role => {
                let Some(t) = self.ex_track() else { return };
                let neutral = self.project.track(t).is_some_and(|x| x.kind != TrackKind::Instrument);
                self.arr_op(raw("track.set_role", json!({"role": if neutral { "instrument" } else { "neutral" }}), vec![("track", t)], vec![], if neutral { "Make Instrument Track" } else { "Make Neutral Row" }, true));
            }
            XCmd::Flatten => { if let Some(t) = self.ex_track() { self.arr_op(raw("track.flatten", json!({}), vec![("track", t)], vec![], "Flatten Track", true)); } }
            XCmd::Spacer(h) => {
                let Some(t) = self.ex_track() else { return };
                let lbl = self.arr.extra.spacer_edit.text.trim().to_string();
                self.arr_op(raw("track.set_spacer", json!({"height": h, "label": lbl}), vec![("track", t)], vec![], if h == 0 { "Remove Spacer" } else { "Spacer" }, true));
            }
            XCmd::PresetSave | XCmd::PresetLoad => {
                let Some(t) = self.ex_track() else { return };
                let p = self.arr.extra.preset_edit.text.trim().to_string();
                if !std::path::Path::new(&p).is_absolute() { return self.status = "Type the preset's absolute path (.xpf) first".into(); }
                let load = c == XCmd::PresetLoad;
                self.arr_op(raw(if load { "track.preset_load" } else { "track.preset_save" }, json!({"path": p}), vec![("track", t)], vec![], "Load Track Preset", load));
            }
            XCmd::Transform(field, by) => {
                let Some(t) = self.ex_track() else { return };
                let cur = self.ex_view("input_transform")["transform"][field].as_i64().unwrap_or(if field == "velocity_scale" { 100 } else { 0 });
                self.arr_op(raw("track.input_transform_set", json!({field: cur + by}), vec![("track", t)], vec![], "MIDI Input Transform", true));
            }
            XCmd::TransformReset => { if let Some(t) = self.ex_track() { self.arr_op(raw("track.input_transform_set", json!({"reset": true}), vec![("track", t)], vec![], "MIDI Input Transform", true)); } }
            XCmd::ArticAdd | XCmd::ArticRemove(_) => self.articulation(c),
            XCmd::SetSave => {
                let name = self.arr.extra.set_edit.text.trim().to_string();
                if name.is_empty() { return self.status = "Type a name for the visibility set first".into(); }
                let shown: Vec<TrackId> = self.project.lanes().map(|t| t.id).collect();
                let keys: Vec<&'static str> = (0..shown.len()).map(|i| SET_KEYS[i.min(SET_KEYS.len() - 1)]).collect();
                if shown.len() > SET_KEYS.len() { return self.status = format!("A set from here holds at most {} tracks", SET_KEYS.len()); }
                // The members are mapped one by one (engine ids), then gathered into 'tracks'.
                let mut args = json!({"name": name});
                for (i, k) in keys.iter().enumerate() { args[*k] = json!(shown[i]); }
                self.arr_op(raw("track.visibility_set_save", args, keys.iter().copied().zip(shown).collect(), vec![], "Save Visibility Set", true));
            }
            XCmd::SetApply(n) => { self.arr_op(raw("track.visibility_set_apply", json!({"name": n}), vec![], vec![], "Apply Visibility Set", true)); }
            XCmd::SetRemove(n) => { self.arr_op(raw("track.visibility_set_remove", json!({"name": n}), vec![], vec![], "Remove Visibility Set", true)); }
            XCmd::AutoFade(ms) => { self.arr_op(ArrOp::Modes { key: "auto_fade_ms".into(), value: json!(ms) }); }
            XCmd::Zoom(i) => {
                let bar_px = ZOOMS[i.min(ZOOMS.len() - 1)];
                let beats = crate::metre::Metre::of(self.engine.arrange()).at(self.scroll as i64).bar_len() as f32 / TPB as f32;
                self.ppb = (bar_px / beats.max(1.0)).clamp(2.5, 160.0);
                let sc = self.scroll;
                self.set_scroll(sc);
                self.status = format!("Zoom: {bar_px} points a bar");
            }
            XCmd::ZeroCrossings => self.run_arrange(ArrCmd::ToggleMode("snap_to_zero_crossings")),
            XCmd::SectionMove(id, mode) => { self.arr_op(raw("section.move", json!({"section": id, "start": e(here), "mode": mode}), vec![], vec![], "Move Section", true)); }
        }
    }

    fn vca_edit(&mut self, kind: &'static str, here: i64) {
        let Some(cl) = self.ex_clip() else { return };
        let Some(g) = self.arr.extra.group.clone().or_else(|| self.ex_view("vca")["groups"][0]["id"].as_str().map(String::from)) else {
            return self.status = "There are no VCA groups (the Routing panel's VCA groups make one, with its tracks as the edit set)".into();
        };
        let off = self.engine.arrange().and_then(|v| v.clips.get(&format!("clip-{}", cl.id)).map(|f| f.offset)).unwrap_or(0);
        let args = match kind {
            "move" => json!({"group": g, "position": e(here)}),
            "split" => json!({"group": g, "position": e(here)}),
            "trim" => json!({"group": g, "start": e(here)}),
            "fade" => json!({"group": g, "fade_in": e(TPB), "fade_out": e(TPB)}),
            _ => json!({"group": g, "offset": e(off) + e(TPB)}),
        };
        let cmd = match kind { "move" => "vca.edit_move", "split" => "vca.edit_split", "trim" => "vca.edit_trim", "fade" => "vca.edit_fade", _ => "vca.edit_slip" };
        let mut op = raw(cmd, args, vec![], vec![("clip", cl.id)], "VCA Group Edit", true);
        if let ArrOp::Raw { scopes, .. } = &mut op { scopes.extend([Scope::Tracks, Scope::ClipStates]); }
        self.arr_op(op);
    }

    fn articulation(&mut self, c: XCmd) {
        let Some(t) = self.ex_track() else { return };
        let mut list: Vec<Value> = self.ex_view("articulations")["articulations"].as_array().cloned().unwrap_or_default();
        match c {
            XCmd::ArticRemove(i) if i < list.len() => { list.remove(i); }
            XCmd::ArticAdd => {
                let txt = self.arr.extra.artic_edit.text.trim().to_string();
                let (name, key) = txt.rsplit_once(' ').map_or((txt.as_str(), ""), |(a, b)| (a, b));
                let Ok(k) = crate::roll_edit::parse_pitch(key) else { return self.status = format!("Type a name and a keyswitch key, like \"Legato C1\" (\"{txt}\")") };
                list.push(json!({"name": name, "keyswitch": k}));
            }
            _ => return,
        }
        self.arr_op(raw("track.articulations_set", json!({"articulations": list}), vec![("track", t)], vec![], "Articulations", true));
    }
}

/// Argument names a visibility set's members are mapped under before the engine gets them as
/// `tracks` (`ArrOp::Raw` maps one id per argument; `zene_arrange` gathers `t<n>` into the list).
pub const SET_KEYS: [&str; 64] = ["t0", "t1", "t2", "t3", "t4", "t5", "t6", "t7", "t8", "t9", "t10", "t11", "t12", "t13", "t14", "t15", "t16", "t17", "t18", "t19", "t20", "t21", "t22", "t23", "t24", "t25", "t26", "t27", "t28", "t29", "t30", "t31", "t32", "t33", "t34", "t35", "t36", "t37", "t38", "t39", "t40", "t41", "t42", "t43", "t44", "t45", "t46", "t47", "t48", "t49", "t50", "t51", "t52", "t53", "t54", "t55", "t56", "t57", "t58", "t59", "t60", "t61", "t62", "t63"];

/// `t<n>` arguments gathered into `tracks` (a visibility set's members), in order.
pub fn gather_tracks(a: &mut Value) {
    if a.get("t0").is_none() {
        return;
    }
    let mut list = Vec::new();
    for k in SET_KEYS {
        if let Some(v) = a.as_object_mut().and_then(|o| o.remove(k)) {
            list.push(v);
        }
    }
    a["tracks"] = json!(list);
}

fn btn(t: &Theme, key: &str, name: &str, c: XCmd) -> El {
    on_cmd(button(t).key(key.to_string()).label(name.to_string()).help(name.to_string()).child(label(name.to_string(), T_SMALL, t.text)), Command::Arr(ArrCmd::Extra(c)))
}

fn line(t: &Theme, s: String) -> El {
    label(s, T_SMALL, t.text_dim).wrap()
}

/// The Arrangement panel's "More" column.
pub fn column(s: &App, v: &ArrangeView, t: &Theme) -> El {
    let mut c = col().key("arr-more").w(300.0).h_full().min_h(0.0).padding(10.0).gap(5.0).fill(t.panel).scroll(rune::ScrollSpec { stick_bottom: false }).child(section(t, "More"));
    // The selected clip: free time scale and VCA edit-group edits.
    c = c.child(row().gap(4.0).child(label("Scale x", T_SMALL, t.text_dim)).child(entry(t, "arr-scale", "Time-scale factor 0.125..8", 60.0, &s.arr.extra.scale_edit, |s| &mut s.arr.extra.scale_edit, |s, _| { s.run_extra(XCmd::TimeScale); true })));
    let groups: Vec<String> = v.extra.get("vca").and_then(|g| g["groups"].as_array()).into_iter().flatten().map(|g| format!("{} ({}){}", g["name"].as_str().unwrap_or(""), g["id"].as_str().unwrap_or(""), if g["phase_locked"] == true { "" } else { ", phase lock off" })).collect();
    let g = s.arr.extra.group.clone().unwrap_or_else(|| "the first group".into());
    c = c.child(line(t, if groups.is_empty() { "VCA groups: none".into() } else { format!("VCA groups: {}; clip edits use {g}", groups.join(", ")) }))
        .child(row().gap(3.0).flex_wrap().child(btn(t, "arr-vca-group", "Next group", XCmd::VcaGroup)).child(btn(t, "arr-vca-move", "Move with group", XCmd::Vca("move"))).child(btn(t, "arr-vca-split", "Split with group", XCmd::Vca("split")))
            .child(btn(t, "arr-vca-trim", "Trim start with group", XCmd::Vca("trim"))).child(btn(t, "arr-vca-fade", "Fade 1 beat with group", XCmd::Vca("fade"))).child(btn(t, "arr-vca-slip", "Slip +1 beat with group", XCmd::Vca("slip"))))
        .child(on_cmd(button(t).key("arr-xfade-editor").label("Crossfade editor: lengths, shapes and mode, drawn").child(label("Crossfade editor...", T_SMALL, t.text)), Command::Arr(ArrCmd::CrossfadeEditor)));
    // The selected track.
    let tr = s.focus_track().and_then(|id| s.project.track(id)).map(|x| (x.name.clone(), x.kind));
    if let Some((name, kind)) = tr {
        c = c.child(section(t, &format!("Track {name}")))
            .child(row().gap(3.0).flex_wrap().child(btn(t, "arr-role", if kind == TrackKind::Instrument { "Make neutral row" } else { "Make instrument" }, XCmd::Role)).child(btn(t, "arr-flatten", "Flatten", XCmd::Flatten)))
            .child(row().gap(4.0).child(label("Spacer", T_SMALL, t.text_dim)).child(entry(t, "arr-spacer", "Spacer label", 90.0, &s.arr.extra.spacer_edit, |s| &mut s.arr.extra.spacer_edit, |s, _| { s.run_extra(XCmd::Spacer(24)); true }))
                .child(btn(t, "arr-spacer-add", "Add spacer", XCmd::Spacer(24))).child(btn(t, "arr-spacer-rm", "Remove", XCmd::Spacer(0))))
            .child(row().gap(4.0).child(label("Preset", T_SMALL, t.text_dim)).child(entry(t, "arr-preset", "Track preset path (.xpf)", 120.0, &s.arr.extra.preset_edit, |s| &mut s.arr.extra.preset_edit, |s, _| { s.run_extra(XCmd::PresetSave); true })))
            .child(row().gap(3.0).child(btn(t, "arr-preset-save", "Save preset", XCmd::PresetSave)).child(btn(t, "arr-preset-load", "Load preset", XCmd::PresetLoad)));
        if let Some(x) = v.extra.get("input_transform").map(|x| x["transform"].clone()) {
            let f = |k: &str| x[k].as_i64().unwrap_or(0);
            c = c.child(line(t, format!("MIDI input: transpose {:+}, velocity {}% {:+}, keys {}..{}, fixed velocity {}{}", f("transpose"), f("velocity_scale"), f("velocity_offset"), f("key_low"), f("key_high"), f("fixed_velocity"), if x["active"] == true { "" } else { " (identity)" })))
                .child(row().gap(3.0).flex_wrap().child(btn(t, "arr-it-tr-down", "Transpose -1", XCmd::Transform("transpose", -1))).child(btn(t, "arr-it-tr-up", "Transpose +1", XCmd::Transform("transpose", 1)))
                    .child(btn(t, "arr-it-vel-down", "Velocity -10%", XCmd::Transform("velocity_scale", -10))).child(btn(t, "arr-it-vel-up", "Velocity +10%", XCmd::Transform("velocity_scale", 10))).child(btn(t, "arr-it-reset", "Reset", XCmd::TransformReset)));
        }
        if let Some(a) = v.extra.get("articulations").and_then(|x| x["articulations"].as_array().cloned()) {
            for (i, x) in a.iter().enumerate() {
                c = c.child(row().gap(4.0).center_y().role("listitem").label(format!("Articulation {}: {}", i + 1, x["name"].as_str().unwrap_or(""))).child(label(format!("{} {}", i + 1, x["name"].as_str().unwrap_or("")), T_SMALL, t.text).grow(1.0)).child(btn(t, &format!("arr-artic-rm-{i}"), "Remove", XCmd::ArticRemove(i))));
            }
            c = c.child(row().gap(4.0).child(label("Articulation", T_SMALL, t.text_dim)).child(entry(t, "arr-artic", "Articulation: name and keyswitch key, like Legato C1", 110.0, &s.arr.extra.artic_edit, |s| &mut s.arr.extra.artic_edit, |s, _| { s.run_extra(XCmd::ArticAdd); true })).child(btn(t, "arr-artic-add", "Add articulation", XCmd::ArticAdd)));
        }
    }
    // Visibility sets.
    c = c.child(section(t, "Visibility sets")).child(row().gap(4.0).child(entry(t, "arr-set", "Name for a visibility set of the tracks shown now", 120.0, &s.arr.extra.set_edit, |s| &mut s.arr.extra.set_edit, |s, _| { s.run_extra(XCmd::SetSave); true })).child(btn(t, "arr-set-save", "Save shown tracks", XCmd::SetSave)));
    for x in v.extra.get("vis_sets").and_then(|x| x["sets"].as_array()).into_iter().flatten() {
        let n = x["name"].as_str().unwrap_or("").to_string();
        c = c.child(row().gap(4.0).center_y().role("listitem").label(format!("Visibility set {n}, {} tracks{}", x["track_count"], if x["active"] == true { ", active" } else { "" }))
            .child(label(format!("{n} ({})", x["track_count"]), T_SMALL, t.text).grow(1.0)).child(btn(t, &format!("arr-set-apply-{n}"), "Apply", XCmd::SetApply(n.clone()))).child(btn(t, &format!("arr-set-rm-{n}"), "Remove", XCmd::SetRemove(n.clone()))));
    }
    // The arranger's automatic fades, zoom presets, zero crossings, and section moves.
    let mut fades = row().gap(3.0).flex_wrap().role("radiogroup").label("Automatic fades");
    let cur = v.modes["auto_fade_ms"].as_i64();
    for ms in AUTO_FADES {
        fades = fades.child(on_cmd(toggle(t, cur == Some(ms), t.accent).key(format!("arr-autofade-{ms}")).label(format!("Automatic fades {}", if ms == 0 { "off".to_string() } else { format!("{ms} ms") })).child(label(if ms == 0 { "off".to_string() } else { format!("{ms}") }, T_SMALL, if cur == Some(ms) { t.on_accent } else { t.text })), Command::Arr(ArrCmd::Extra(XCmd::AutoFade(ms)))));
    }
    let mut zooms = row().gap(3.0).flex_wrap().label("Zoom presets, points a bar");
    for (i, z) in ZOOMS.iter().enumerate() {
        zooms = zooms.child(btn(t, &format!("arr-zoom-{i}"), &format!("{z} a bar"), XCmd::Zoom(i)));
    }
    c = c.child(section(t, "Arranger")).child(line(t, "Automatic fades (ms)".into())).child(fades).child(zooms)
        .child(on_cmd(toggle(t, v.modes["snap_to_zero_crossings"] == true, t.accent).key("arr-zero").label("Snap cuts to zero crossings").child(label("Snap cuts to zero crossings", T_SMALL, if v.modes["snap_to_zero_crossings"] == true { t.on_accent } else { t.text })), Command::Arr(ArrCmd::Extra(XCmd::ZeroCrossings))));
    for x in &v.sections {
        c = c.child(row().gap(3.0).center_y().role("listitem").label(format!("Section {}", x.name)).child(label(x.name.clone(), T_SMALL, t.text).grow(1.0))
            .child(btn(t, &format!("arr-secmove-{}", x.id), "Move to play head", XCmd::SectionMove(x.id.clone(), "gap")))
            .child(btn(t, &format!("arr-secripple-{}", x.id), "Move, ripple", XCmd::SectionMove(x.id.clone(), "ripple"))));
    }
    c
}
