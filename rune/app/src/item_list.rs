//! The item lists (wave 4, W16): what an editing canvas shows, as an editable table beside it
//! (Qt `src/gui/ItemListPanel.cpp` and its sources). Six surfaces, as `window.item_list` names
//! them: the arrangement's clips, the open clip's notes, the controller lane's points, the
//! automation lane's points, the take lanes' comp segments and the XY pad's axes. Each cell edit,
//! Insert and Delete runs the canvas's own edit (the same command path its drawn editor uses, one
//! undo step each), and the selection follows the canvas both ways.
//!
//! The engine's `window.item_list` itself lists its Qt window's canvases: in serve mode it
//! answers `not_found` ("there is no arranger: this instance has no interface"), so the lists here
//! are built from the same data Rune's canvases draw. The table is `table.rs`; this file holds the
//! clips and notes sources and the typed-value rules, `item_list_more.rs` the other four.

use crate::command::Command;
use crate::model::*;
use crate::state::*;
use crate::table::{Ask, Column, Row, Table};

#[derive(Clone, Copy, Debug, PartialEq, Eq, Default)]
pub enum Surface {
    #[default]
    Clips,
    Notes,
    Controller,
    Automation,
    Comp,
    Xy,
}

impl Surface {
    pub const ALL: [Surface; 6] = [Surface::Clips, Surface::Notes, Surface::Controller, Surface::Automation, Surface::Comp, Surface::Xy];
    /// The engine's name for the surface (`window.item_list {surface}`).
    pub fn id(self) -> &'static str {
        match self {
            Surface::Clips => "clips",
            Surface::Notes => "notes",
            Surface::Controller => "controller",
            Surface::Automation => "automation",
            Surface::Comp => "comp",
            Surface::Xy => "xy",
        }
    }
    pub fn word(self) -> &'static str {
        match self {
            Surface::Clips => "Clips",
            Surface::Notes => "Notes",
            Surface::Controller => "Controller",
            Surface::Automation => "Automation",
            Surface::Comp => "Comp",
            Surface::Xy => "XY pad",
        }
    }
    pub fn parse(s: &str) -> Option<Surface> {
        Surface::ALL.into_iter().find(|x| x.id() == s)
    }
}

pub fn col(id: &'static str, title: &'static str, editable: bool, w: f32) -> Column {
    Column { id, title, editable, w }
}

/// A typed length: what `length_text` writes ("1/16", "3 beats", "2 bars", "1 bar 2 beats") and what
/// the piano roll's field takes.
pub fn parse_len(text: &str) -> Result<i64, String> {
    let t = text.trim().to_lowercase();
    if let Some((bars, rest)) = t.split_once("bar") {
        let rest = rest.trim_start_matches('s').trim();
        if !rest.is_empty() {
            let b: i64 = bars.trim().parse().map_err(|_| format!("\"{}\" is not a length", text.trim()))?;
            return Ok(b * BAR + crate::roll_edit::parse_length(rest)?);
        }
    }
    crate::roll_edit::parse_length(&t)
}

/// A whole number in `lo..=hi` (a trailing % is allowed where `percent`), refused outside it.
pub fn parse_int(text: &str, lo: i64, hi: i64, percent: bool, what: &str) -> Result<i64, String> {
    let t = text.trim();
    let t = if percent { t.trim_end_matches('%').trim() } else { t };
    t.parse::<i64>().ok().filter(|n| (lo..=hi).contains(n)).ok_or_else(|| format!("\"{}\" is not {what} ({lo} to {hi})", text.trim()))
}

// ---- the arrangement's clips ----------------------------------------------------------------------

fn clips_in_order(s: &App) -> Vec<&Clip> {
    let mut v: Vec<&Clip> = s.project.clips.iter().collect();
    v.sort_by_key(|c| (s.project.tracks.iter().position(|t| t.id == c.track).unwrap_or(usize::MAX), c.start, c.id));
    v
}

pub fn clips_table(s: &App) -> Table {
    let rows = clips_in_order(s).into_iter().map(|c| Row {
        id: c.id.to_string(),
        cells: vec![s.project.track(c.track).map_or(String::new(), |t| t.name.clone()), c.name.clone(), bar_beat(c.start), length_text(c.len)],
    }).collect();
    Table { key: "clips", title: "Arrangement clips".into(), columns: vec![col("track", "Track", false, 130.0), col("name", "Clip", false, 150.0), col("position", "Start", true, 90.0), col("length", "Length", true, 110.0)],
        rows, multi: true, can_insert: true, can_remove: true, selected: Some(s.sel.clips().iter().map(|c| c.to_string()).collect()) }
}

fn clip_of(s: &App, row: &str) -> Result<Clip, String> {
    row.parse::<ClipId>().ok().and_then(|id| s.project.clip(id)).cloned().ok_or_else(|| "that clip is no longer in the project".to_string())
}

/// The shortest clip the arrangement makes (`Command::ResizeClip`'s rule): a sixteenth.
const CLIP_MIN: i64 = TPB / 4;

fn clip_set(s: &mut App, c: &Clip, col: usize, value: i64) -> Result<(), String> {
    match col {
        2 if value < 0 => Err("a clip cannot start before bar 1".into()),
        2 => Ok(s.run(Command::MoveClip { id: c.id, start: value, track: c.track })),
        _ if value < CLIP_MIN => Err(format!("the shortest clip is {}", length_text(CLIP_MIN))),
        _ => Ok(s.run(Command::ResizeClip { id: c.id, len: value })),
    }
}

pub fn clips_ask(s: &mut App, a: Ask) -> Result<(), String> {
    match a {
        Ask::Set { row, col, text } => {
            let c = clip_of(s, &row)?;
            let v = if col == 2 { parse_position(&text)? } else { parse_len(&text)? };
            clip_set(s, &c, col, v)
        }
        // One engine tick, as the Qt list steps a clip.
        Ask::Step { row, col, dir } => {
            let c = clip_of(s, &row)?;
            clip_set(s, &c, col, if col == 2 { c.start } else { c.len } + dir as i64 * ENGINE_TICK)
        }
        Ask::Insert(after) => {
            let after = after.and_then(|r| clip_of(s, &r).ok());
            let track = after.as_ref().map(|c| c.track).or(s.focus_track()).ok_or("choose a clip or a track first")?;
            if !s.project.accepts(track, true) {
                return Err(format!("\"{}\" takes no empty clip: an audio clip comes from a file (the browser), and only instrument tracks hold MIDI clips", s.project.track(track).map_or("", |t| t.name.as_str())));
            }
            let (tick, trim) = (after.map_or(0, |c| c.end()), !s.engine.owns_overlap());
            let mut made = None;
            s.edit("New clip", |p| {
                let id = p.fresh_id();
                p.clips.push(Clip { id, track, start: tick, len: BAR, name: "New clip".into(), gain_db: 0.0, muted: false, kind: ClipKind::Midi { notes: Vec::new() } });
                if trim { p.trim_under(&[id]); }
                made = Some(id);
            });
            if let Some(id) = made {
                s.select_clip(id, false);
            }
            Ok(())
        }
        Ask::Remove(rows) => {
            let ids: Vec<ClipId> = rows.iter().filter_map(|r| r.parse().ok()).collect();
            s.clear_selection();
            s.edit("Delete clips", |p| p.clips.retain(|c| !ids.contains(&c.id)));
            Ok(())
        }
        Ask::Select(rows) => {
            let ids: Vec<ClipId> = rows.iter().filter_map(|r| r.parse().ok()).filter(|id| s.project.clip(*id).is_some()).collect();
            s.sel_notes.clear();
            s.pr_active = false;
            s.sel = if ids.is_empty() { Selection::None } else { Selection::Clips(ids) };
            s.sync_name_edit(false);
            Ok(())
        }
        Ask::Close => Ok(()),
    }
}

// ---- the open clip's notes ------------------------------------------------------------------------

/// The open clip's notes in the keyboard's order: by start, then pitch.
fn notes_in_order(s: &App) -> Vec<Note> {
    let mut v = s.pr_notes().to_vec();
    v.sort_by_key(|n| (n.start, n.pitch, n.id));
    v
}

pub fn notes_table(s: &App) -> Option<Table> {
    let (clip, cstart, _) = s.pr_geometry()?;
    let name = s.project.clip(clip).map_or("", |c| c.name.as_str());
    let lane = crate::item_list_lane::column(s);
    let rows = notes_in_order(s).into_iter().map(|n| {
        let mut cells = vec![bar_beat(cstart + n.start), pitch_name(n.pitch), length_text(n.len), n.vel.to_string()];
        cells.extend(lane.as_ref().map(|_| crate::item_list_lane::cell(s, clip, n.id)));
        Row { id: n.id.to_string(), cells }
    }).collect();
    let mut columns = vec![col("position", "Start", true, 100.0), col("key", "Pitch", true, 80.0), col("length", "Length", true, 110.0), col("velocity", "Velocity", true, 90.0)];
    columns.extend(lane);
    Some(Table { key: "notes", title: format!("Notes of {}", if name.is_empty() { "the clip" } else { name }), columns,
        rows, multi: true, can_insert: true, can_remove: true, selected: Some(s.sel_notes.iter().map(|n| n.to_string()).collect()) })
}

fn note_of(s: &App, row: &str) -> Result<Note, String> {
    row.parse::<NoteId>().ok().and_then(|id| s.pr_notes().iter().find(|n| n.id == id).copied()).ok_or_else(|| "that note is no longer in the clip".to_string())
}

/// One note's cell as a number: the song start, the pitch, the length, the velocity (1..127).
fn note_set(s: &mut App, n: &Note, col: usize, v: i64) -> Result<(), String> {
    let byte = |v: i64, lo: i64, what: &str| u8::try_from(v).ok().filter(|b| (lo..=127).contains(&(*b as i64))).ok_or(format!("{what} runs {lo} to 127"));
    let before = s.status.clone();
    match col {
        0 => s.edit_note(n.id, Some(v), None, None, None),
        1 => s.edit_note(n.id, None, None, Some(byte(v, 0, "the pitch")?), None),
        2 => s.edit_note(n.id, None, Some(v), None, None),
        _ => s.edit_note(n.id, None, None, None, Some(byte(v, 1, "the velocity")?)),
    }
    // `edit_note` refuses in the status line (outside the clip, too short): the list says it too.
    if s.status != before && s.status.starts_with("Not changed") { Err(s.status.trim_start_matches("Not changed: ").to_string()) } else { Ok(()) }
}

pub fn notes_ask(s: &mut App, a: Ask) -> Result<(), String> {
    let (clip, cstart, clen) = s.pr_geometry().ok_or("no clip is open")?;
    match a {
        Ask::Set { row, col: 4, text } => {
            let n = note_of(s, &row)?.id;
            crate::item_list_lane::set(s, clip, n, &text)
        }
        Ask::Step { row, col: 4, dir } => {
            let n = note_of(s, &row)?.id;
            crate::item_list_lane::step(s, clip, n, dir)
        }
        Ask::Set { row, col, text } => {
            let n = note_of(s, &row)?;
            let v = match col {
                0 => parse_position(&text)?,
                1 => crate::roll_edit::parse_pitch(&text)? as i64,
                2 => parse_len(&text)?,
                _ => parse_int(&text, 1, 127, false, "a velocity")?,
            };
            note_set(s, &n, col, v)
        }
        // Start and length step by the grid, pitch and velocity by one (the Qt list's steps).
        Ask::Step { row, col, dir } => {
            let n = note_of(s, &row)?;
            let (d, g) = (dir as i64, s.snap.ticks());
            let v = match col {
                0 => cstart + n.start + d * g,
                1 => n.pitch as i64 + d,
                2 => n.len + d * g,
                _ => n.vel as i64 + d,
            };
            note_set(s, &n, col, v)
        }
        Ask::Insert(after) => {
            let after = after.and_then(|r| note_of(s, &r).ok());
            let start = after.map_or(0, |n| n.start + n.len);
            if start >= clen {
                return Err(format!("no room: the clip ends at {}", bar_beat(cstart + clen)));
            }
            let (pitch, len, vel) = (after.map_or(60, |n| n.pitch), s.last_note_len.min(clen - start).max(ENGINE_TICK), s.last_vel);
            let mut made = None;
            s.edit("Add note", |p| {
                let id = p.fresh_id();
                if let Some(notes) = p.clip_mut(clip).and_then(|c| c.notes_mut()) {
                    notes.push(Note { id, start, len, pitch, vel });
                    made = Some(id);
                }
            });
            s.sel_notes = made.into_iter().collect();
            Ok(())
        }
        Ask::Remove(rows) => {
            let ids: Vec<NoteId> = rows.iter().filter_map(|r| r.parse().ok()).collect();
            s.sel_notes.retain(|n| !ids.contains(n));
            s.edit("Delete notes", |p| {
                if let Some(notes) = p.clip_mut(clip).and_then(|c| c.notes_mut()) {
                    notes.retain(|n| !ids.contains(&n.id));
                }
            });
            Ok(())
        }
        Ask::Select(rows) => {
            s.sel_notes = rows.iter().filter_map(|r| r.parse().ok()).collect();
            s.pr_active = true;
            Ok(())
        }
        Ask::Close => Ok(()),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn typed_lengths_read_what_the_list_writes_and_numbers_are_refused_outside_their_range() {
        for ticks in [TPB / 4, TPB, 3 * TPB, BAR, 2 * BAR, BAR + 2 * TPB, 3 * BAR + TPB / 2] {
            assert_eq!(parse_len(&length_text(ticks)), Ok(ticks), "{}", length_text(ticks));
        }
        assert!(parse_len("soon").is_err());
        assert_eq!(parse_int("40 %", 0, 100, true, "a share"), Ok(40));
        assert!(parse_int("40%", 0, 100, false, "a velocity").is_err());
        assert!(parse_int("128", 1, 127, false, "a velocity").unwrap_err().contains("1 to 127"));
        assert_eq!(Surface::parse("xy"), Some(Surface::Xy));
        assert_eq!(Surface::ALL.map(Surface::id), ["clips", "notes", "controller", "automation", "comp", "xy"], "the engine's surface names");
    }
}
