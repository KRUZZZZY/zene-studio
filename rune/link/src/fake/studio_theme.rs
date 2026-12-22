//! The fake engine's colour roles (`theme.*`), split from `studio.rs` (W12): the roles and the dark
//! palette's colours, the overrides, the contrast refusal in the engine's words, and the three edits.

use std::collections::BTreeMap;

use serde_json::{Value, json};

use super::{FStudio, NOTE};
use crate::fake::project::Reply;

/// The engine's colour roles and the dark palette's colours (theme.export on `0.4.0-alpha.8831`).
pub const ROLES: &[(&str, &str)] = &[
    ("accent", "#2fc9b5"), ("accentHover", "#5ad8c7"), ("base", "#101114"), ("clipAutomation", "#9a7aea"), ("clipMidi", "#2fc9b5"), ("clipPattern", "#e6b34a"),
    ("clipSample", "#4a90e2"), ("control", "#292d33"), ("controlHover", "#33383f"), ("focusRing", "#7ab4ff"), ("gridBar", "#4a5059"), ("gridBeat", "#31353c"),
    ("gridStep", "#23262b"), ("keyBlackRow", "#16181b"), ("keyWhiteRow", "#1c1f23"), ("meterHigh", "#ff5468"), ("meterLow", "#4fd98a"), ("meterMid", "#ffc24d"),
    ("panel", "#17191d"), ("play", "#4fd98a"), ("playhead", "#f2f4f7"), ("raised", "#1f2227"), ("record", "#ff5468"), ("scaleRow", "#1d2b2a"),
    ("selected", "#3b4149"), ("separator", "#2a2e34"), ("text", "#eceef1"), ("textDisabled", "#6a707a"), ("textMuted", "#a8afb9"), ("textOnAccent", "#0a0b0d"), ("warning", "#ffc24d"),
];

pub(super) fn colors(s: &FStudio) -> Vec<Value> {
    ROLES.iter().map(|(n, c)| match s.theme.get(*n) {
        Some(o) => json!({"name": n, "color": o, "overridden": true}),
        None => json!({"name": n, "color": c, "overridden": false}),
    }).collect()
}

pub(super) fn theme_json(s: &FStudio) -> Value {
    json!({"applies": "next_start", "applies_note": NOTE, "colors": colors(s), "contrast_failures": [], "overrides": s.theme, "palette": "dark", "restart_pending": false, "restart_required": true})
}

fn hex(c: &str) -> Option<[f64; 3]> {
    let h = c.strip_prefix('#').filter(|h| h.len() == 6)?;
    let v = u32::from_str_radix(h, 16).ok()?;
    Some([(v >> 16) as f64, ((v >> 8) & 255) as f64, (v & 255) as f64])
}

fn luminance(c: [f64; 3]) -> f64 {
    let l = |x: f64| {
        let x = x / 255.0;
        if x <= 0.03928 { x / 12.92 } else { ((x + 0.055) / 1.055).powf(2.4) }
    };
    0.2126 * l(c[0]) + 0.7152 * l(c[1]) + 0.0722 * l(c[2])
}

fn ratio(a: &str, b: &str) -> f64 {
    let (Some(a), Some(b)) = (hex(a), hex(b)) else { return 21.0 };
    let (x, y) = (luminance(a) + 0.05, luminance(b) + 0.05);
    if x > y { x / y } else { y / x }
}

/// A subset of the engine's declared text/surface pairs (the fake checks these; the engine has more).
const PAIRS: &[(&str, &str, &str, f64)] = &[("text on base", "text", "base", 4.5), ("text on panel", "text", "panel", 4.5), ("accent text on panel", "accent", "panel", 4.5), ("text on accent", "textOnAccent", "accent", 4.5)];

fn color_of(over: &BTreeMap<String, String>, role: &str) -> String {
    over.get(role).cloned().unwrap_or_else(|| ROLES.iter().find(|r| r.0 == role).map(|r| r.1.to_string()).unwrap_or_default())
}

/// The engine's contrast refusal, in its words, for the pairs a change breaks.
fn contrast(before: &BTreeMap<String, String>, after: &BTreeMap<String, String>) -> Result<(), (&'static str, String)> {
    let bad: Vec<String> = PAIRS.iter().filter_map(|(name, fg, bg, need)| {
        let r = ratio(&color_of(after, fg), &color_of(after, bg));
        (r < *need && ratio(&color_of(before, fg), &color_of(before, bg)) >= *need).then(|| format!("'{name}' {r:.2}:1 ({} on {}, needs {need}:1)", color_of(after, fg), color_of(after, bg)))
    }).collect();
    if bad.is_empty() {
        return Ok(());
    }
    Err(("refused", format!("this change puts text or a control below WCAG AA contrast: {}. Choose another colour, or pass allow_low_contrast true ('Allow low contrast') to keep it anyway", bad.join("; "))))
}

pub(super) fn theme_edit(s: &mut FStudio, cmd: &str, a: &Value) -> Reply {
    let mut next = s.theme.clone();
    match cmd {
        "theme.set_token" => {
            let (name, color) = (a["name"].as_str().unwrap_or(""), a["color"].as_str().unwrap_or(""));
            if !ROLES.iter().any(|r| r.0 == name) {
                return Err(("invalid_args", format!("'{name}' is not a colour role")));
            }
            if color.is_empty() {
                next.remove(name);
            } else if hex(color).is_none() {
                return Err(("invalid_args", format!("'{color}' is not a colour of the form #rrggbb")));
            } else {
                next.insert(name.to_string(), color.to_lowercase());
            }
        }
        "theme.reset" => next.clear(),
        _ => {
            let colours = match a["file"].as_str() {
                Some(f) => {
                    let text = std::fs::read_to_string(f).map_err(|e| ("invalid_args", format!("cannot read '{f}': {}", if e.kind() == std::io::ErrorKind::NotFound { "No such file or directory".to_string() } else { e.to_string() })))?;
                    serde_json::from_str::<Value>(&text).map_err(|e| ("invalid_args", format!("'{f}' is not a theme: {e}")))?["colors"].clone()
                }
                None => a["colors"].clone(),
            };
            if a["replace"] == true {
                next.clear();
            }
            for (k, v) in colours.as_object().into_iter().flatten() {
                next.insert(k.clone(), v.as_str().unwrap_or("").to_lowercase());
            }
        }
    }
    if a["allow_low_contrast"] != true {
        contrast(&s.theme, &next)?;
    }
    let changed = next != s.theme;
    s.theme = next;
    if cmd == "theme.reset" {
        return Ok(json!({"changed": changed, "overrides": s.theme}));
    }
    let mut r = theme_json(s);
    r["changed"] = json!(changed);
    Ok(r)
}
