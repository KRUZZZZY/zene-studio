//! The W4 tools' script lines (`tools.*`, `view.launcher|steps|harmony`), the dock panels' entry
//! points and an engine answer in a line.

use serde_json::Value;

use crate::state::App;
use crate::tool_table::tool;
use crate::tools_ui::{Lane, Panel, TCmd};

/// Script lines for the tools (`None`: not a tools line).
pub fn parse(id: &str, rest: &str) -> Option<Result<TCmd, String>> {
    let words: Vec<&str> = rest.split_whitespace().collect();
    let cmd_of = |w: Option<&&str>| w.and_then(|c| tool(c)).map(|t| t.cmd).ok_or(format!("{id}: no such tool '{}'", w.unwrap_or(&"")));
    Some(match id {
        "tools.run" => cmd_of(words.first()).map(TCmd::Run),
        "tools.set" => cmd_of(words.first()).and_then(|c| {
            let f = words.get(1).and_then(|f| tool(c).and_then(|t| t.fields.iter().find(|x| x.name == *f))).map(|f| f.name).ok_or(format!("{id}: no such field"))?;
            Ok(TCmd::Set { tool: c, field: f, value: words[2..].join(" ") })
        }),
        "tools.lane" => Lane::ALL.iter().find(|l| l.name().split(' ').next().unwrap_or("").eq_ignore_ascii_case(rest.trim())).map(|l| TCmd::Lane(*l)).ok_or(format!("{id}: velocity, pan, probability or release")),
        "tools.cell" => match (words.first().and_then(|c| c.parse().ok()), words.get(1).and_then(|c| c.parse().ok())) {
            (Some(c), Some(sc)) => Ok(TCmd::Cell(Some((c, sc)))),
            _ => Err(format!("{id}: COLUMN SCENE (numbers from 0)")),
        },
        "tools.open" => cmd_of(words.first()).map(|c| TCmd::Open(Some(c))),
        "view.launcher" => Ok(TCmd::Show(Panel::Launcher)),
        "view.steps" => Ok(TCmd::Show(Panel::Steps)),
        "view.harmony" => Ok(TCmd::Show(Panel::Harmony)),
        _ => return None,
    })
}

/// An engine answer in a line: its scalar fields, at most a few, lists by their length.
pub fn answer_text(v: &Value) -> String {
    let Some(o) = v.as_object() else { return v.to_string() };
    let parts: Vec<String> = o.iter().filter(|(k, _)| *k != "clip" && *k != "track").take(6).map(|(k, x)| match x {
        Value::Array(a) => format!("{k}: {} items", a.len()),
        Value::Object(_) => format!("{k}: {{...}}"),
        Value::String(s) => format!("{k}: {s}"),
        x => format!("{k}: {x}"),
    }).collect();
    parts.join(", ")
}

/// The dock's line beside the tabs for a W4 panel.
pub fn side_text(s: &App, p: Panel) -> String {
    match p {
        Panel::Launcher => crate::launcher::side_text(s),
        Panel::Steps => crate::steps::side_text(s),
        Panel::Harmony => crate::harmony::side_text(s),
        Panel::Takes | Panel::Sample | Panel::Audio | Panel::Capture => crate::w7_ui::side_text(s, p),
    }
}

pub fn panel_view(s: &App, t: &crate::theme::Theme, p: Panel) -> rune::El {
    match p {
        Panel::Launcher => crate::launcher::view(s, t),
        Panel::Steps => crate::steps::view(s, t),
        Panel::Harmony => crate::harmony::view(s, t),
        Panel::Takes => crate::takes_view::view(s, t),
        Panel::Sample => crate::wave_edit::view(s, t),
        Panel::Audio => crate::audio_view::view(s, t),
        Panel::Capture => crate::rec_extras::view(s, t),
    }
}
