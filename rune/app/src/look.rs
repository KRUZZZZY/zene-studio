//! The Appearance view of the Workspace tab (wave 4, W16): the look the engine keeps for the
//! interface, `window.appearance` (Qt: Help > Appearance..., `HelpCenter.cpp:493`, and Customise >
//! Theme's Palette, Workspace, Interface Zoom and Accessible Mode, `WorkspaceMenus.cpp:182`). Each
//! control is one `window.appearance` call with one field and one undo step; the engine's answer is
//! what is shown. The engine's own window takes the look at its next start (its `applies_note` is
//! shown); Rune follows two of the fields at once: in the touch workspace or accessible mode the
//! launcher's cells, scene buttons and stop buttons are at least 44 logical pixels high (`tap`, as
//! `SessionGridView.cpp:125`), and turning accessible mode on here puts Rune on its high-contrast
//! theme. The zoom is typed in per cent and refused here outside 50..300, because the engine would
//! hold it to that range without saying so.

use rune::{El, TextEdit, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::DeskView;
use crate::desk_ui::{btn, chip, note};
use crate::state::*;
use crate::theme::*;
use crate::ui::label;
use crate::w16::W16Cmd;
use crate::ws::{WsCmd, field, group, result};

pub const FIELDS: &[&str] = &["palette", "workspace", "accessible", "scale", "density"];
/// The Qt menu's Interface Zoom entries, in per cent.
pub const ZOOMS: &[i64] = &[75, 100, 125, 150, 175, 200];
/// The side a touch target is held to (`Appearance.h`: `touchTargetSide`).
pub const TOUCH: f32 = 44.0;
const CMD: &str = "window.appearance";

fn w(c: WsCmd) -> Command {
    Command::W16(W16Cmd::Ws(c))
}

pub fn read(s: &App) -> Option<&Value> {
    s.engine.desk()?.get(CMD, &json!({}))
}

/// The height the launcher's tap targets are held to: 44 in the touch workspace or accessible mode.
pub fn tap(s: &App, standard: f32) -> f32 {
    match read(s) {
        Some(v) if v["workspace"] == "touch" || v["accessible"] == true => standard.max(TOUCH),
        _ => standard,
    }
}

fn words(v: &str) -> String {
    let mut c = v.replace('_', " ");
    if let Some(f) = c.get_mut(0..1) {
        f.make_ascii_uppercase();
    }
    c
}

/// A typed zoom in per cent ("125", "125 %", "1.25x" is not taken): the scale, or why not.
pub fn parse_zoom(text: &str) -> Result<f64, String> {
    let t = text.trim().trim_end_matches('%').trim();
    let p: f64 = t.parse().map_err(|_| format!("'{}' is not a zoom in per cent (50 to 300)", text.trim()))?;
    if !(50.0..=300.0).contains(&p) {
        return Err(format!("The zoom is 50 to 300 per cent; {p} is outside it"));
    }
    Ok((p / 100.0 * 100.0).round() / 100.0)
}

pub fn run(s: &mut App, c: WsCmd) {
    match c {
        WsCmd::Look(f, v) => {
            let label = format!("Appearance: {} {}", words(f).to_lowercase(), v.as_str().map_or(v.to_string(), |x| words(x).to_lowercase()));
            // Accessible mode draws with the high-contrast palette whatever the palette says: Rune's does too.
            if f == "accessible" && v == true || f == "density" && v != "standard" {
                s.run(Command::Prefs(crate::prefs_cmd::PrefsCmd::Theme(crate::prefs::ThemeChoice::HighContrast)));
            }
            crate::ws::send(s, CMD, json!({f: v}), label);
        }
        WsCmd::Zoom => match parse_zoom(&s.w16.ws.zoom.text) {
            Ok(z) => {
                s.w16.ws.zoom = TextEdit::default();
                crate::ws::send(s, CMD, json!({"scale": z}), format!("Appearance: zoom {}%", (z * 100.0).round()));
            }
            Err(why) => {
                s.w16.ws.said = format!("Not sent: {why}");
                s.status = s.w16.ws.said.clone();
            }
        },
        _ => {}
    }
}

pub fn side_text(s: &App) -> String {
    match read(s) {
        Some(v) => format!("Engine look: {} palette, {} workspace, zoom {}%, accessible mode {}", v["palette"].as_str().unwrap_or("?").replace('_', " "), v["workspace"].as_str().unwrap_or("?"),
            (v["scale"].as_f64().unwrap_or(1.0) * 100.0).round(), if v["accessible"] == true { "on" } else { "off" }),
        None => "The look the engine keeps for the interface".into(),
    }
}

/// One radio row over an enumeration the engine publishes.
fn radio(t: &Theme, d: &DeskView, v: &Value, f: &'static str, title: &str) -> El {
    let mut r = row().key(format!("look-{f}")).role("radiogroup").label(title.to_string()).gap(6.0).center_y().flex_wrap();
    for x in d.choices(CMD, f) {
        r = r.child(chip(t, format!("look-{f}-{x}"), &words(&x), format!("{title}: {}", words(&x)), v[f] == x.as_str(), w(WsCmd::Look(f, json!(x)))));
    }
    r
}

pub fn view(s: &App, t: &Theme, d: &DeskView) -> El {
    let Some(v) = d.get(CMD, &json!({})) else {
        let why = d.failure(CMD, &json!({})).map_or("Reading the engine's appearance...".to_string(), |f| format!("The engine refused to read the appearance: {f}"));
        return group(t, "look-none", "Appearance").child(note(t, why));
    };
    if d.choices(CMD, "palette").is_empty() {
        return group(t, "look-none", "Appearance").child(note(t, "Reading the engine's command catalogue (the palettes and workspaces it offers)..."));
    }
    let on = v["accessible"] == true;
    let scale = v["scale"].as_f64().unwrap_or(1.0);
    let mut zooms = row().key("look-scale").role("radiogroup").label("Interface zoom").gap(6.0).center_y().flex_wrap();
    for z in ZOOMS {
        zooms = zooms.child(chip(t, format!("look-scale-{z}"), &format!("{z}%"), format!("Interface zoom {z}%"), (scale * 100.0 - *z as f64).abs() < 0.5, w(WsCmd::Look("scale", json!(*z as f64 / 100.0)))));
    }
    zooms = zooms.child(field(t, "look-zoom", "Interface zoom in per cent", &format!("{}", (scale * 100.0).round()), &s.w16.ws.zoom, 84.0, |s| &mut s.w16.ws.zoom, WsCmd::Zoom))
        .child(btn(t, "look-zoom-set".into(), "Set", "Set the typed zoom (50 to 300 per cent)".into(), w(WsCmd::Zoom)));
    let access = row().gap(6.0).center_y().flex_wrap()
        .child(chip(t, "look-accessible".into(), if on { "On" } else { "Off" }, format!("Accessible mode: {}", if on { "on" } else { "off" }), on, w(WsCmd::Look("accessible", json!(!on)))))
        .child(note(t, "Larger click targets, strong focus rings, the high-contrast palette and reduced motion."));
    let pending = if v["restart_pending"] == true { " A change is waiting for that start." } else { "" };
    let h = tap(s, 26.0);
    col_of(t)
        .child(group(t, "look-engine", "Appearance").child(note(t, format!("{}{pending}", v["applies_note"].as_str().unwrap_or("The engine's own window takes these at its next start."))))
            .child(label("Palette", T_LABEL, t.text_dim)).child(radio(t, d, v, "palette", "Palette"))
            .child(label("Workspace", T_LABEL, t.text_dim)).child(radio(t, d, v, "workspace", "Workspace"))
            .child(note(t, "Touch: the launcher's cells, scene buttons and stop buttons are at least 44 pixels high at 100% zoom."))
            .child(label("Interface zoom", T_LABEL, t.text_dim)).child(zooms)
            .child(label("Accessible mode", T_LABEL, t.text_dim)).child(access)
            .child(label("Density (the older setting)", T_LABEL, t.text_dim)).child(radio(t, d, v, "density", "Density"))
            .child(note(t, "Comfortable and Touch both turn accessible mode on, Standard turns it off; the workspace is chosen above.")))
        .child(group(t, "look-rune", "In this window")
            .child(row().key("look-rune-now").role("status").label("What this window follows").w_full().child(note(t, format!("Followed at once: the launcher's tap targets are {h} pixels high (workspace {}, accessible mode {}); turning accessible mode on switches this window to its high-contrast theme. Not followed: this window's other controls stay {TARGET} pixels at its own interface size, and its palette and size are its own preferences.",
                v["workspace"].as_str().unwrap_or("?"), if on { "on" } else { "off" }))))
            .child(row().child(btn(t, "look-rune-prefs".into(), "This Window's Theme and Size...", "Open Preferences > Appearance: this window's theme and interface size".into(), Command::Prefs(crate::prefs_cmd::PrefsCmd::Open(crate::prefs::Page::Appearance))))))
        .child(result(s, t, "look-result", "Appearance"))
}

fn col_of(_t: &Theme) -> El {
    rune::col().key("look-view").w_full().gap(8.0)
}
