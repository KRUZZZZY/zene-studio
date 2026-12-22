//! W14: what the piano roll's tools draw and where their presses come from (`roll_tools.rs` has the
//! rules): the stroke's preview over the grid, the keyboard column's presses (hold a key to hear it,
//! right-click for the key markers), the held and marked keys, the Note editor section of the tool
//! menu at the pointer, and the pointer and window size the menu is placed by.

use rune::shape::LineCap;
use rune::{Cursor, Drag, El, Phase, Shape, Tx, canvas, el, row};

use crate::command::Command;
use crate::key_marks::MarkCmd;
use crate::model::*;
use crate::roll_tools::{NoteTool, RollCmd};
use crate::state::*;
use crate::theme::*;
use crate::ui::{label, section};

/// The root follows the pointer (window points) and its own size, for the menus that open at the
/// pointer and stay inside the window. A pointer move never re-runs the view.
pub fn track_pointer(root: El) -> El {
    root.on_pointer_move_local(|s: &mut App, p: rune::PointerEvent, tx: &mut Tx| {
        s.rollx.pointer = Some([p.window_x, p.window_y]);
        tx.live_only();
    })
    .on_layout(|s: &mut App, r: [f32; 4]| s.rollx.window = [r[2], r[3]])
}

/// The tool menu's height with both sections, for keeping it inside the window.
fn menu_height(s: &App) -> f32 {
    8.0 + 2.0 * 20.0 + (7 + crate::roll_tools::offered(s).len()) as f32 * 25.0
}

/// Where the tool menu opens: at the pointer last seen anywhere in the window (the arranger's own
/// tracking is newer over the lanes), kept inside the window.
pub fn menu_at(s: &App) -> [f32; 2] {
    let [x, y] = s.rollx.pointer.or(s.w10.more.pointer).unwrap_or([260.0, 120.0]);
    let [ww, wh] = if s.rollx.window[0] > 0.0 { s.rollx.window } else { [1100.0, 640.0] };
    [x.min(ww - 204.0).max(0.0), y.min(wh - menu_height(s) - 4.0).max(0.0)]
}

/// The tool menu's second section: the note editor's tools, as the engine lists them.
pub fn menu_section(mut m: El, s: &App, t: &Theme) -> El {
    m = m.child(section(t, "Note editor").pt(4.0));
    for (id, tool) in crate::roll_tools::offered(s) {
        let on = tool == Some(s.rollx.tool);
        let title = tool.map_or(id.clone(), |x| x.title().to_string());
        let b = row().key(format!("note-tool-{id}")).fill(if on { t.control } else { rune::Color::TRANSPARENT }).role("menuitemradio").checked(on).focusable(true).h(24.0).px(6.0).radius(4.0).center_y().label(format!("{title} (note editor)"))
            .child(label(title, T_BODY, if tool.is_some() { t.text } else { t.text_faint }).grow(1.0))
            .children(on.then(|| label("in use", T_SMALL, t.accent)));
        m = m.child(match tool {
            Some(x) => b.cursor(Cursor::Pointer).hover(t.control_hover).help(x.help().to_string()).on_press(move |s: &mut App| {
                s.w10.tool_menu = false;
                s.run(Command::Roll(RollCmd::Tool(x)));
            }),
            None => b.disabled(true).help("The engine lists this tool; this build of the piano roll does not have it".to_string()),
        });
    }
    m
}

/// "tool Draw" for the line beside the dock's tabs.
pub fn tool_text(s: &App) -> String {
    format!("tool {}", s.rollx.tool.title())
}

/// The cursor over the grid's empty cells, by tool (the Qt canvas's `toolCursor`).
pub fn cursor(s: &App) -> Cursor {
    match s.rollx.tool {
        NoteTool::Draw | NoteTool::Paint => Cursor::Crosshair,
        NoteTool::Select => Cursor::Default,
        NoteTool::Slice => Cursor::ResizeColumn,
        NoteTool::Erase => Cursor::NotAllowed,
        NoteTool::Audition => Cursor::Pointer,
        NoteTool::Mute => Cursor::ResizeRow,
        NoteTool::Strum => Cursor::Default,
        NoteTool::Bend => Cursor::Crosshair,
    }
}

fn rect(sh: Shape, x: f32, y: f32, w: f32, h: f32, c: rune::Color) -> Shape {
    sh.fill(vec![[x, y], [x + w, y], [x + w, y + h], [x, y + h]], c)
}

/// Marked keys' rows, shaded across the grid.
pub fn shade_marks(s: &App, t: &Theme, mut rows: Shape, w: f32, h: f32) -> Shape {
    for k in &s.rollx.marks.keys {
        let y = (PITCH_HI - *k) as f32 * s.row_h() - s.pr_scroll_y;
        if y + s.row_h() >= 0.0 && y <= h {
            rows = rect(rows, 0.0, y, w, s.row_h(), t.accent.alpha(0.16));
        }
    }
    rows
}

/// What a stroke in progress would do, drawn over the notes: the notes an erase or mute stroke
/// crossed, the cells a paint stroke fills, the slice line and where it cuts.
pub fn overlay(s: &App, t: &Theme, w: f32, h: f32) -> Option<El> {
    let x = &s.rollx;
    if x.stroke.is_empty() && x.painted.is_empty() && x.line.is_none() {
        return None;
    }
    let row_y = |p: u8| (PITCH_HI - p) as f32 * s.row_h() - s.pr_scroll_y;
    let mut sh = Shape::new();
    let tint = if x.tool == NoteTool::Erase { t.meter_hot } else { t.text_faint };
    for n in s.pr_notes().iter().filter(|n| x.stroke.contains(&n.id)) {
        let (nx, nw) = (s.pr_tick_to_x(n.start as f64), ((n.len as f64 * s.pr_px_per_tick()) as f32).max(4.0));
        sh = rect(sh, nx, row_y(n.pitch) + 1.0, nw, s.row_h() - 2.0, tint.alpha(0.7));
    }
    let len = s.last_note_len.min(s.grid(false)).max(ENGINE_TICK);
    for (p, start) in &x.painted {
        sh = rect(sh, s.pr_tick_to_x(*start as f64), row_y(*p) + 1.0, ((len as f64 * s.pr_px_per_tick()) as f32 - 1.0).max(3.0), s.row_h() - 2.0, t.accent.alpha(0.65));
    }
    if let Some([_, y0, x1, y1]) = x.line {
        sh = sh.line([x1, y0.min(y1)], [x1, y0.max(y1).max(y0.min(y1) + 1.0)], 2.0, LineCap::Butt, t.select);
    }
    Some(canvas(sh).key("pr-stroke").absolute(0.0, 0.0).size(w, h).inert())
}

/// A press on a note with a stroke tool: the stroke takes it (true), at the note's place in the grid.
pub fn note_drag(s: &mut App, d: &mut Drag, tx: &mut Tx, nid: NoteId) -> bool {
    if !s.rollx.tool.strokes() {
        return false;
    }
    let Some(n) = s.pr_notes().iter().find(|n| n.id == nid).copied() else { return true };
    let (x, y) = (s.pr_tick_to_x(n.start as f64) + d.x, (PITCH_HI - n.pitch) as f32 * s.row_h() - s.pr_scroll_y + 1.0 + d.y);
    s.tool_stroke(d.phase, x, y, d.cancelled(), tx.mods());
    tx.instant();
    true
}

/// The keyboard column: a held press sounds the key (sliding moves to the next key), a right-click
/// opens the key markers on that key; held and marked keys are shown on it.
pub fn keys(mut keys: El, s: &App, t: &Theme, h: f32) -> El {
    let held = crate::roll_tools::held(s);
    let key_y = |k: u8| (PITCH_HI - k) as f32 * s.row_h() - s.pr_scroll_y;
    for k in s.rollx.marks.keys.iter().filter(|k| key_y(**k) + s.row_h() >= 0.0 && key_y(**k) <= h) {
        keys = keys.child(el().key(format!("pr-mark-{k}")).absolute(0.0, key_y(*k)).size(4.0, s.row_h() - 1.0).fill(t.accent).label(format!("{} is marked", pitch_name(*k))).inert());
    }
    for k in held.iter().filter(|k| key_y(**k) + s.row_h() >= 0.0 && key_y(**k) <= h) {
        keys = keys.child(el().key(format!("pr-held-{k}")).absolute(0.0, key_y(*k)).size(KEYS_W - 1.0, s.row_h() - 1.0).fill(t.select.alpha(0.6)).label(format!("{} is held by the engine's audition", pitch_name(*k))).inert());
    }
    let said = if held.is_empty() { String::new() } else { format!("; the engine holds {}", held.iter().map(|k| pitch_name(*k)).collect::<Vec<_>>().join(", ")) };
    keys.role("group").label(format!("Keyboard: hold a key to hear it, right-click for key markers{said}")).cursor(Cursor::Pointer)
        .on_drag(|s: &mut App, d: &mut Drag, tx: &mut Tx| {
            match d.phase {
                Phase::Down | Phase::Move => {
                    s.pr_active = true;
                    s.sound_on(crate::roll::pitch_at(s, d.y), s.last_vel, true);
                }
                Phase::Up => s.sound_off(),
            }
            tx.instant();
        })
        .on_secondary_press_local(|s: &mut App, p: rune::PointerEvent, _tx: &mut Tx| {
            let key = crate::roll::pitch_at(s, p.y);
            s.run(Command::Roll(RollCmd::Marks(MarkCmd::Open(Some((key, [p.window_x, p.window_y]))))));
        })
}
