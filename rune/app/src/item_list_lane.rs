//! The note list's fifth column (wave 4, W16): while the piano roll's lane shows a property other
//! than velocity (pan, probability, release velocity), the list shows that property too and edits it
//! (Qt `ItemListNoteSources.cpp:107`). The value is the engine's (`note.list`'s row) and an edit is
//! the lane's own command, `note.edit {edits: [{note, FIELD}]}`: one undo step. A value outside the
//! property's range is refused here in words, because the engine would hold it to the range.

use serde_json::{Value, json};

use crate::command::Command;
use crate::model::{ClipId, NoteId};
use crate::state::App;
use crate::table::Column;
use crate::tools::{ToolAsk, ToolEdit};
use crate::tools_ui::{Lane, TCmd, eid};

/// The column, when the roll's lane is not the velocity.
pub fn column(s: &App) -> Option<Column> {
    let (id, title) = match s.tools.lane {
        Lane::Velocity => return None,
        Lane::Pan => ("pan", "Pan"),
        Lane::Probability => ("probability", "Probability"),
        Lane::Release => ("release_velocity", "Release velocity"),
    };
    Some(Column { id, title, editable: true, w: 130.0 })
}

fn value(s: &App, clip: ClipId, note: NoteId) -> Option<f64> {
    s.engine.tools()?.note_row(clip, note)?[s.tools.lane.field().0].as_f64()
}

/// The cell: the engine's value (probability in per cent), or a dash while it is not read.
pub fn cell(s: &App, clip: ClipId, note: NoteId) -> String {
    match (value(s, clip, note), s.tools.lane) {
        (None, _) => "-".into(),
        (Some(v), Lane::Probability) => format!("{}%", (v * 100.0).round()),
        (Some(v), _) => format!("{}", v.round()),
    }
}

/// A typed value as the engine's number: probability "40" or "40%" is 0.4; the others whole numbers.
/// The minus key steps a cell, so a pan to the left can be typed "L40" (and "R40", "C"), and no
/// release velocity ("-1") as "off".
pub fn parse(lane: Lane, text: &str) -> Result<Value, String> {
    let (_, lo, hi) = lane.field();
    let t = text.trim().trim_end_matches('%').trim().to_lowercase();
    let t = match (lane, t.as_str()) {
        (Lane::Pan, "c") => "0".to_string(),
        (Lane::Pan, x) if x.starts_with('l') => format!("-{}", x[1..].trim()),
        (Lane::Pan, x) if x.starts_with('r') => x[1..].trim().to_string(),
        (Lane::Release, "off") => "-1".to_string(),
        _ => t,
    };
    let n: f64 = t.parse().map_err(|_| format!("\"{}\" is not a {}", text.trim(), lane.name().to_lowercase()))?;
    if lane == Lane::Probability {
        return if (0.0..=100.0).contains(&n) { Ok(json!((n.round()) / 100.0)) } else { Err(format!("the probability runs 0 to 100 per cent; {n} is outside it")) };
    }
    if n.fract() != 0.0 || !(lo..=hi).contains(&n) {
        return Err(format!("the {} runs {lo} to {hi} in whole numbers; \"{}\" is outside it", lane.name().to_lowercase(), text.trim()));
    }
    Ok(json!(n as i64))
}

fn send(s: &mut App, clip: ClipId, note: NoteId, v: Value) -> Result<(), String> {
    if s.engine.tools().is_none() {
        return Err("this property is the engine's (start with --engine-bin)".into());
    }
    let (field, name) = (s.tools.lane.field().0, s.tools.lane.name());
    let e = ToolEdit::new("note.edit", json!({"edits": [{"note": eid(note)?, field: v}]})).on_clip(clip);
    s.run(Command::Tools(TCmd::Ask(ToolAsk::Edit(e), Some(match name { "Pan" => "Change note pan", "Probability" => "Change note probability", _ => "Change note release velocity" }))));
    Ok(())
}

pub fn set(s: &mut App, clip: ClipId, note: NoteId, text: &str) -> Result<(), String> {
    let v = parse(s.tools.lane, text)?;
    send(s, clip, note, v)
}

/// One step: a whole number, or one per cent of probability; refused past the range's ends.
pub fn step(s: &mut App, clip: ClipId, note: NoteId, dir: i32) -> Result<(), String> {
    let now = value(s, clip, note).ok_or("the engine's value is still being read")?;
    let text = if s.tools.lane == Lane::Probability { format!("{}", (now * 100.0).round() + dir as f64) } else { format!("{}", now.round() + dir as f64) };
    set(s, clip, note, &text)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_typed_lane_value_is_the_engines_number_or_refused_in_words() {
        assert_eq!(parse(Lane::Pan, "-40"), Ok(json!(-40)));
        assert_eq!((parse(Lane::Pan, "L40"), parse(Lane::Pan, "r 7"), parse(Lane::Pan, "C"), parse(Lane::Release, "off")), (Ok(json!(-40)), Ok(json!(7)), Ok(json!(0)), Ok(json!(-1))));
        assert!(parse(Lane::Pan, "L-40").is_err());
        assert_eq!(parse(Lane::Probability, "40 %"), Ok(json!(0.4)));
        assert_eq!(parse(Lane::Release, "-1"), Ok(json!(-1)));
        assert!(parse(Lane::Pan, "101").unwrap_err().contains("-100 to 100"));
        assert!(parse(Lane::Probability, "140").unwrap_err().contains("0 to 100"));
        assert!(parse(Lane::Release, "x").unwrap_err().contains("not a release velocity"));
        assert!(parse(Lane::Pan, "1.5").is_err());
    }
}
