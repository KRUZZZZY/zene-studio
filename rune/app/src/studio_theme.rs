//! Preferences > Colours (wave 3, W12): the user's own theme colours, the Qt app's Appearance colour
//! roles (`theme.get`: every role, its colour, whether it is the user's; the pairs below WCAG contrast;
//! when the Qt window applies them). A role's colour is typed (`theme.set_token`; blank puts the
//! palette's own back), a change the engine finds below AA contrast is refused in its words unless
//! Allow Low Contrast is on, a theme file is imported (on top, or replacing) and exported
//! (`theme.import`, `theme.export`), and Reset All drops every override (`theme.reset`): each one engine
//! undo step, kept in the engine's configuration.
//!
//! **Rune draws the user's colours at once**: an overridden role that Rune's palette has (`SLOTS`,
//! 16 of the engine's 31) replaces Rune's colour in the light and dark themes; the high-contrast theme
//! is never changed (its 7:1 pairs are a promise). The other roles are the Qt window's alone and are
//! listed as such. The overrides are remembered from the engine's last answer, which is read from the
//! start (W16: one plain `theme.get`, without the command catalogue) and again whenever the engine changes.

use rune::{Color, El, col, row};
use serde_json::{Value, json};

use crate::desk::DeskView;
use crate::desk_ui::{btn, note};
use crate::state::App;
use crate::studio::{StudioCmd, act, cmd, run};
use crate::studio_plan::Plan;
use crate::studio_ui::{field, outcome, pending, status, switch};
use crate::theme::*;
use crate::ui::{button, label, on_cmd};

/// The engine's roles Rune's palette has a colour for.
pub const SLOTS: [&str; 16] = ["accent", "base", "panel", "raised", "control", "controlHover", "separator", "gridBar", "gridBeat", "text", "textMuted", "textDisabled", "textOnAccent", "selected", "meterLow", "meterHigh"];

pub fn parse_hex(text: &str) -> Option<Color> {
    let h = text.trim().strip_prefix('#')?;
    (h.len() == 6).then(|| u32::from_str_radix(h, 16).ok()).flatten().map(rgb)
}

fn slot<'a>(t: &'a mut Theme, role: &str) -> Option<&'a mut Color> {
    Some(match role {
        "accent" => &mut t.accent,
        "base" => &mut t.bg,
        "panel" => &mut t.panel,
        "raised" => &mut t.bar,
        "control" => &mut t.control,
        "controlHover" => &mut t.control_hover,
        "separator" => &mut t.line,
        "gridBar" => &mut t.grid_bar,
        "gridBeat" => &mut t.grid_beat,
        "text" => &mut t.text,
        "textMuted" => &mut t.text_dim,
        "textDisabled" => &mut t.text_faint,
        "textOnAccent" => &mut t.on_accent,
        "selected" => &mut t.select,
        "meterLow" => &mut t.meter,
        "meterHigh" => &mut t.meter_hot,
        _ => return None,
    })
}

/// `base` with the user's overridden roles.
pub fn apply(s: &App, mut base: Theme) -> Theme {
    for (role, c) in &s.studio.colours {
        if let Some(x) = slot(&mut base, role) {
            *x = *c;
        }
    }
    base
}

/// Read from the start (W16): `theme.get` needs no enumerations, so it is one of the desk's plain reads
/// (`w10::PLAIN`) and does not pull the command catalogue.
pub fn desk_wants(s: &App) -> Vec<(String, Value)> {
    if s.engine.desk().is_some() { vec![("theme.get".into(), json!({}))] } else { Vec::new() }
}

/// Once a frame: the overrides of the engine's newest `theme.get`.
pub fn follow(s: &mut App) {
    let Some(v) = s.engine.desk().and_then(|d| d.get("theme.get", &json!({}))) else { return };
    let now: Vec<(String, Color)> = v["colors"].as_array().into_iter().flatten().filter(|c| c["overridden"] == true)
        .filter_map(|c| Some((c["name"].as_str()?.to_string(), parse_hex(c["color"].as_str()?)?))).collect();
    if now != s.studio.colours {
        s.studio.colours = now;
    }
}

fn low(s: &App) -> bool {
    s.studio.choice("th.low") == Some("on")
}

fn file(s: &App) -> Result<String, String> {
    let p = s.studio.text("th.file").trim().to_string();
    if p.is_empty() {
        return Err("Type the theme file's full path first: nothing was sent".into());
    }
    if !std::path::Path::new(&p).is_absolute() {
        return Err(format!("'{p}' is not a full path. Nothing was sent"));
    }
    Ok(p)
}

pub fn plan(s: &mut App, a: &str, arg: &str) -> Result<Plan, String> {
    let some = |c: &'static str, args: Value, label: &str| Ok(Some(("theme".to_string(), c, args, label.to_string())));
    match a {
        "th.set" => {
            let role = arg.strip_prefix("th.").unwrap_or(arg);
            let color = s.studio.text(arg).trim().to_string();
            s.studio.texts.retain(|t| t.0 != arg);
            let mut args = json!({"name": role, "color": color});
            if low(s) {
                args["allow_low_contrast"] = json!(true);
            }
            some("theme.set_token", args, "Theme Colour")
        }
        "th.own" => some("theme.set_token", json!({"name": arg, "color": ""}), "Palette's Own Colour"),
        "th.low" => {
            let v = if low(s) { "off" } else { "on" };
            s.studio.choose("th.low", v);
            Ok(None)
        }
        "th.import" => {
            let mut args = json!({"file": file(s)?, "replace": arg == "replace"});
            if low(s) {
                args["allow_low_contrast"] = json!(true);
            }
            some("theme.import", args, "Import Theme")
        }
        "th.export" => some("theme.export", json!({"file": file(s)?}), "Export Theme"),
        _ => Err(format!("no Studio action {a}")),
    }
}

fn role_row(s: &App, t: &Theme, c: &Value) -> El {
    let (name, hex) = (c["name"].as_str().unwrap_or(""), c["color"].as_str().unwrap_or(""));
    let own = c["overridden"] == true;
    let key = format!("th.{name}");
    let here = if SLOTS.contains(&name) { "drawn by Rune" } else { "the Qt window's only" };
    let words = format!("{name}: {hex}{} ({here})", if own { ", yours" } else { "" });
    let swatch = col().w(18.0).h(18.0).radius(3.0).fill(parse_hex(hex).unwrap_or(t.control)).border(1.0, t.line);
    let edit = if s.studio.editing.as_deref() == Some(key.as_str()) {
        field(s, t, &key, &format!("Colour of {name}"), "#rrggbb", 96.0)
    } else {
        on_cmd(button(t).key(format!("th-{name}")).w(96.0).h(22.0).label(format!("Colour of {words}")).help(format!("{words}. Press to type a colour (#rrggbb); Enter sends it; blank puts the palette's own back")).child(label(hex.to_string(), T_SMALL, t.text)),
            cmd(StudioCmd::Edit(Some((key, hex.to_string())))))
    };
    let mut r = row().key(format!("th-row-{name}")).role("listitem").label(words).gap(6.0).center_y().w_full().child(swatch)
        .child(label(name.to_string(), T_SMALL, t.text).w(110.0)).child(edit).child(label(format!("{}{here}", if own { "yours; " } else { "" }), T_SMALL, t.text_faint).grow(1.0).min_w(0.0).truncate());
    if own {
        r = r.child(btn(t, format!("th-own-{name}"), "Palette's own", format!("Put the palette's own colour back for {name}"), act("th.own", name)));
    }
    r
}

pub fn page(s: &App, t: &Theme, d: &DeskView) -> El {
    let Some(v) = d.get("theme.get", &json!({})) else { return pending(t, d, "theme.get", &json!({})) };
    let n = v["overrides"].as_object().map_or(0, |o| o.len());
    let mut c = col().key("prefs-colours").w_full().gap(4.0)
        .child(status(t, "th-status", format!("{n} colour(s) of your own on the {} palette. Rune draws them at once (not in High contrast); the Qt window from its next start.", v["palette"].as_str().unwrap_or(""))));
    for f in v["contrast_failures"].as_array().into_iter().flatten() {
        c = c.child(note(t, format!("Below WCAG contrast: {}", f.as_str().map(String::from).unwrap_or_else(|| f.to_string()))));
    }
    c = c.child(switch(t, "th-low", "Allow low contrast (send a colour even when it puts text or a control below WCAG AA)", low(s), act("th.low", "")));
    for x in v["colors"].as_array().into_iter().flatten() {
        c = c.child(role_row(s, t, x));
    }
    c.child(row().gap(4.0).center_y().flex_wrap().child(field(s, t, "th.file", "Theme file", "full path of a theme file (.json)", 260.0))
        .child(btn(t, "th-import".into(), "Import", "Take the file's colours on top of yours".into(), act("th.import", "")))
        .child(btn(t, "th-import-replace".into(), "Import, replacing", "Take the file's colours instead of yours".into(), act("th.import", "replace")))
        .child(btn(t, "th-export".into(), "Export", "Write every colour role as it will be drawn to the file".into(), act("th.export", ""))))
        .child(row().gap(4.0).child(btn(t, "th-reset".into(), "Reset All Colours", "Drop every colour of your own: the palette as shipped".into(), run("theme", "theme.reset", json!({}), "Reset Theme Colours")))
            .child(btn(t, "th-undo".into(), "Undo", "Undo the last edit (the engine's journal)".into(), crate::command::Command::Undo)))
        .child(outcome(s, t, "theme"))
}
