//! The piano roll (Q050-510): the open MIDI clip's notes on a key-by-time grid, its velocity lane,
//! and the gestures that edit them. With an engine every note shown is the engine's (`zene_view`
//! projects `note.list` and the replies), and an edit is committed once at the gesture's end
//! (`zene_sync`), so a drag of any number of notes is one `note.edit` and one undo step.
//!
//! Pointer: click an empty cell to add a note (keep dragging right to set its length), drag a note
//! to move it in time and pitch (the pressed note snaps; the others keep their offsets), drag its
//! right or left edge to resize, click to select (Shift or Ctrl adds or removes), Shift-drag on empty
//! cells for a box selection, right-click deletes, drag in the velocity lane to set how hard a note
//! plays (a selected note's bar changes every selected note by the same amount). Escape during a drag
//! cancels it: nothing is sent.
//!
//! Keyboard (the Edit and Notes menus): notes are focusable named objects (Tab, Enter selects,
//! Shift+Enter adds); Left/Right nudge a grid step, Shift+Left/Right 1/48 beat; Up/Down a semitone,
//! Shift+Up/Down an octave; `[`/`]` shorten or lengthen to the grid; N adds a note at the playhead;
//! Q quantises; Ctrl+A/C/X/V; Delete; Ctrl+D duplicates; A auditions. The inspector types exact
//! values. Only the notes on screen are built, each memoised on what it shows.

use rune::shape::LineCap;
use zene_link::store::model::NoteMark;
use rune::{Cursor, Drag, El, MagnifyEvent, Phase, Shape, Tx, WheelEvent, canvas, col, el, icon, memo, row, text};

use crate::command::Command;
use crate::icons;
use crate::model::*;
use crate::state::*;
use crate::theme::*;
use crate::ui::{button, hint, label, on_cmd};

/// The line beside the dock's tabs: what is open, where it is, and the editing state.
pub fn side_text(s: &App) -> Option<String> {
    let c = s.pr_clip.and_then(|id| s.project.clip(id))?;
    let snap = if s.snap_on { format!("grid {}", s.snap.label()) } else { "snap off".to_string() };
    let audition = match s.engine.auditioning() {
        None => "audition: not available",
        Some(true) => "auditioning (engine)",
        Some(false) => "A auditions",
    };
    let sel = match s.sel_notes.len() {
        0 => String::new(),
        n => format!(" · {n} selected"),
    };
    Some(format!("{} · {} to {} · {} notes{sel} · {snap} · {} · {audition}", c.name, bar_beat(c.start), bar_beat(c.end()), c.notes().len(), crate::roll_tools_ui::tool_text(s)))
}

fn pr_wheel(s: &mut App, e: WheelEvent) -> bool {
    if e.mods.cmd || e.mods.ctrl {
        s.pr_zoom_about((e.dy * 0.004).exp().clamp(0.5, 2.0), e.x);
    } else if e.mods.shift || e.dx.abs() > e.dy.abs() {
        let d = if e.dx.abs() > e.dy.abs() { e.dx } else { e.dy };
        s.pr_set_scroll(s.pr_scroll - d as f64 / s.pr_px_per_tick());
    } else {
        s.pr_set_scroll_y(s.pr_scroll_y - e.dy);
    }
    true
}

pub(crate) fn pitch_at(s: &App, y: f32) -> u8 {
    (PITCH_HI as i32 - ((y + s.pr_scroll_y) / s.row_h()).floor() as i32).clamp(PITCH_LO as i32, PITCH_HI as i32) as u8
}

/// A note's accessible name and value: pitch, song position, length, velocity, selection.
fn note_name(n: &Note, cstart: i64, selected: bool) -> (String, String) {
    let pos = cstart + n.start;
    (
        format!("Note {} at bar {} beat {}{}", pitch_name(n.pitch), pos / BAR + 1, (pos % BAR) / TPB + 1, if selected { ", selected" } else { "" }),
        format!("{}, starts {}, length {}, velocity {}", pitch_name(n.pitch), bar_beat(pos), length_text(n.len), n.vel),
    )
}

/// The left and right resize grips of a note `w` points wide.
fn grips(nid: NoteId, w: f32, rh: f32) -> (El, El) {
    let g = |left: bool| {
        el().absolute(if left { 0.0 } else { (w - 6.0).max(1.0) }, 0.0).size(if w >= 14.0 { 5.0 } else { 3.0 }, (rh - 2.0).max(1.5)).cursor(Cursor::ResizeColumn).hit()
            .key(format!("note-{}-{nid}", if left { "start" } else { "end" }))
            .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| {
                match d.phase {
                    Phase::Down => {
                        if !s.sel_notes.contains(&nid) {
                            s.sel_notes = vec![nid];
                        }
                        s.begin_note_gesture(if left { "Resize note start" } else { "Resize note" });
                    }
                    Phase::Move => {
                        let dt = (d.dx as f64 / s.pr_px_per_tick()) as i64;
                        let grid = s.grid(tx.mods().alt);
                        if left { s.resize_notes_left(dt, grid) } else { s.resize_notes(dt, grid) }
                    }
                    Phase::Up => {
                        if d.cancelled() { s.cancel_gesture() } else { s.end_gesture() }
                    }
                }
                tx.instant();
            })
    };
    (g(true), g(false))
}

/// One note on the grid, at `(x, y)` and `w` points wide.
#[allow(clippy::too_many_arguments)]
fn note_el(t: &Theme, n: &Note, mark: &NoteMark, selected: bool, cid: ClipId, cstart: i64, hue: rune::Color, x: f32, y: f32, w: f32, rh: f32, names: bool, stroke: bool) -> El {
    let nid = n.id;
    let (pitch, vel) = (n.pitch, n.vel);
    let (name, mut value) = note_name(n, cstart, selected);
    if !mark.lyric.is_empty() {
        value.push_str(&format!(", lyric {}", mark.lyric));
    }
    for (on, word) in [(mark.slide, ", slide"), (mark.muted, ", muted")] {
        if on {
            value.push_str(word);
        }
    }
    let w = w.max(4.0) - 1.0;
    let (left, right) = grips(nid, w, rh);
    // Lightness follows velocity, so loudness reads without the lane.
    let mut ne = el().key(format!("note-{nid}")).absolute(x, y + 1.0).size(w, (rh - 2.0).max(1.5)).radius(2.0)
        .fill(t.bg.mix(hue, 0.4 + 0.6 * n.vel as f32 / 127.0)).cursor(Cursor::Grab)
        .role("listitem").label(name).a11y_value(value).focusable(true).focus_selected(selected).focus_ring(2.0, 1.0, t.accent)
        .on_key(move |s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| {
            // A focused note makes the roll the place the keys speak for (S5 defect 3); Enter selects it.
            s.pr_active = true;
            if ev.key == rune::Key::Enter {
                s.run(Command::SelectNote(nid, ev.mods.shift));
                return true;
            }
            false
        });
    ne = if selected { ne.border(2.0, t.select) } else { ne.border(1.0, t.bg.alpha(0.6)) };
    // W10: note names only when the engine's ui/printnotelabels is on (the demo shows them).
    // W18: a sung note shows its syllable instead, as in the Qt editor, whatever that setting says.
    let shown = if !mark.lyric.is_empty() { Some(mark.lyric.clone()) } else { (w >= 30.0 && names).then(|| pitch_name(n.pitch)) };
    if let Some(txt) = shown.filter(|_| w >= 14.0 && rh >= crate::roll_classic::TEXT_ROW) {
        ne = ne.child(el().absolute(4.0, -1.0).size(w - 6.0, rh).clip_rounded(0.0).inert().child(text(txt).font(T_SMALL).color(t.on_accent_for(hue)).absolute(0.0, 0.0).inert()));
    }
    // W18: a slide note has a band at its end in the text colour, as in the Qt editor.
    if mark.slide {
        ne = ne.child(el().key(format!("note-slide-{nid}")).absolute((w - 3.0).max(0.0), 0.0).size(3.0, (rh - 2.0).max(1.5)).fill(t.text).inert());
    }
    // W14: with a stroke tool (erase, mute, slice, paint, audition) the note has no resize grips and
    // its press belongs to the stroke.
    if !stroke {
        ne = ne.child(left).child(right);
    }
    ne
        .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| {
            if crate::roll_tools_ui::note_drag(s, d, tx, nid) {
                return;
            }
            match d.phase {
                Phase::Down => {
                    s.pr_active = true;
                    // W14: a pressed note sounds while it is held (the engine's single-note audition).
                    s.sound_on(pitch, vel, false);
                    let add = tx.mods().ctrl || tx.mods().cmd;
                    // W8: Shift-click extends the selection over the range from the lead note to this one.
                    if tx.mods().shift && !add && !s.sel_notes.is_empty() {
                        s.select_note_range(nid);
                    } else if add || tx.mods().shift {
                        if let Some(i) = s.sel_notes.iter().position(|n| *n == nid) { s.sel_notes.remove(i); } else { s.sel_notes.push(nid); }
                    } else if !s.sel_notes.contains(&nid) {
                        s.sel_notes = vec![nid];
                    }
                    // The pressed note leads: it is the one that snaps.
                    if let Some(i) = s.sel_notes.iter().position(|n| *n == nid) {
                        s.sel_notes.swap(0, i);
                        s.begin_note_gesture("Move notes");
                        if let Some(i) = s.note_origin.iter().position(|n| n.id == nid) { s.note_origin.swap(0, i); }
                        // As in Qt, the note last pressed sets the length of the next one drawn (and "as last").
                        s.last_note_len = s.note_origin[0].len;
                    }
                }
                Phase::Move => {
                    let dt = (d.dx as f64 / s.pr_px_per_tick()) as i64;
                    s.drag_notes(dt, -(d.dy / s.row_h()).round() as i32, s.grid(tx.mods().alt));
                    // The key follows the note to its new row.
                    if let Some(n) = s.pr_notes().iter().find(|n| n.id == nid).copied() {
                        s.sound_on(n.pitch, n.vel, false);
                    }
                }
                Phase::Up => {
                    s.sound_off();
                    if d.cancelled() { s.cancel_gesture() } else { s.end_gesture() }
                }
            }
            tx.instant();
        })
        .on_secondary_press(move |s: &mut App, p, tx: &mut Tx| {
            if s.rollx.tool == crate::roll_tools::NoteTool::Bend && !tx.by_keys() && !tx.mods().shift {
                return s.bend_remove_at(p.x - s.pr_rect[0], p.y - s.pr_rect[1]);
            }
            // W8: Shift+right-click, the Menu key or Shift+F10 open the note's context menu (the Notes
            // menu on the selection); a plain right-click deletes the note, as the Qt editor's does.
            if tx.by_keys() || tx.mods().shift {
                if !s.sel_notes.contains(&nid) {
                    s.sel_notes = vec![nid];
                }
                s.pr_active = true;
                s.run(Command::OpenMenu(MenuId::Notes));
            } else {
                s.run(Command::RemoveNote { clip: cid, note: nid })
            }
        })
}

/// Everything a note element shows, hashed.
fn note_version(s: &App, n: &Note, mark: &NoteMark, selected: bool, cstart: i64, x: f32, y: f32, w: f32, color: usize) -> u64 {
    use std::hash::{Hash, Hasher};
    let mut h = std::collections::hash_map::DefaultHasher::new();
    ((n.id, n.start, n.len, n.pitch, n.vel), (&mark.lyric, mark.slide, mark.muted), cstart, selected, [x, y, w, s.row_h()].map(f32::to_bits), s.theme, color).hash(&mut h);
    h.finish()
}

pub fn view(s: &App, t: &Theme) -> El {
    let Some(clip) = s.pr_clip.and_then(|id| s.project.clip(id)) else {
        let target = s.focus_track().filter(|id| s.project.accepts(*id, true));
        let mut e = col().grow(1.0).center().gap(8.0)
            .child(icon(&icons::PIANO, 22.0).color(t.text_faint))
            .child(label("No MIDI clip is open.", T_STRONG, t.text))
            .child(label("Double-click a MIDI clip in the timeline, or select one and press P.", T_LABEL, t.text_dim));
        if let Some(id) = target {
            let tick = snap_floor(s.position(), BAR);
            e = e.child(on_cmd(button(t).key("pr-new-clip").border(1.0, t.line).child(icon(&icons::PLUS, 13.0).color(t.text))
                .child(label(format!("New clip on {} at the playhead", s.project.track(id).map_or("", |t| t.name.as_str())), T_LABEL, t.text)), Command::NewMidiClip { track: id, tick }));
        }
        return e;
    };
    let (cid, cstart, clen) = (clip.id, clip.start, clip.len);
    let color = s.project.track(clip.track).map_or(0, |t| t.color);
    let hue = t.track(color);
    let (w, h) = (s.pr_rect[2].max(100.0), s.pr_rect[3].max(40.0));
    let sy = s.pr_scroll_y;

    // Keys, a name on every C and the key under each visible row's own label.
    let mut keys = el().key("pr-keys").w(KEYS_W).h_full().fill(t.bg).border_sides([0.0, 1.0, 0.0, 0.0], t.line).clip_rounded(0.0)
        .on_wheel(|s: &mut App, mut e: WheelEvent, _tx: &mut Tx| {
            // W18: Ctrl+wheel on the keyboard is the row height, a level every 40 points.
            if e.mods.cmd || e.mods.ctrl {
                s.rollx.wheel += e.dy;
                if s.rollx.wheel.abs() >= 40.0 {
                    let by = s.rollx.wheel.signum() as i8;
                    s.rollx.wheel = 0.0;
                    s.zoom_rows(by, e.y);
                }
                return true;
            }
            e.mods = rune::Mods::default();
            pr_wheel(s, e)
        });
    let white = if t.dark { t.text.mix(t.bg, 0.22) } else { rune::Color::WHITE };
    let black = if t.dark { t.bg } else { t.text };
    let mut rows = Shape::new();
    for p in PITCH_LO..=PITCH_HI {
        let y = (PITCH_HI - p) as f32 * s.row_h() - sy;
        if y + s.row_h() < 0.0 || y > h {
            continue;
        }
        let is_black = is_black_key(p);
        keys = keys.child(el().absolute(0.0, y).size(if is_black { KEYS_W * 0.62 } else { KEYS_W - 1.0 }, s.row_h() - 1.0).corners([0.0, 2.0, 2.0, 0.0]).fill(if is_black { black } else { white }));
        // A track's own key name (a drum map, W4) on its key; else a name on every C.
        if let Some(n) = crate::roll_extras::key_name(s, clip.track, p).filter(|_| s.row_h() >= crate::roll_classic::TEXT_ROW) {
            keys = keys.child(text(n).font(T_SMALL).color(if is_black { t.text } else if t.dark { t.bg } else { t.text }).absolute(2.0, y - 0.5).w(KEYS_W - 4.0).truncate());
        } else if p % 12 == 0 {
            keys = keys.child(text(pitch_name(p)).font(T_SMALL).color(if t.dark { t.bg } else { t.text }).absolute(KEYS_W - 25.0, y - 0.5));
        }
        if p % 12 == 0 {
            rows = rows.line([0.0, y + s.row_h() - 0.5], [w, y + s.row_h() - 0.5], 1.0, LineCap::Butt, t.grid_bar);
        }
        if is_black {
            rows = rows.fill(vec![[0.0, y], [w, y], [w, y + s.row_h()], [0.0, y + s.row_h()]], t.text.alpha(if t.dark { 0.045 } else { 0.06 }));
        }
    }
    // W4: keys outside the scale context shaded, its root marked; the track's other clips as ghosts.
    let rows = crate::roll_extras::ghosts(s, t, crate::roll_extras::shade_scale(s, t, rows, w, h), w, h);
    let rows = crate::roll_tools_ui::shade_marks(s, t, rows, w, h);
    let keys = crate::roll_tools_ui::keys(keys, s, t, h);
    let mut rows = rows;
    // Time grid: the song's lines (the arrangement's), so a clip that starts off the grid shows them
    // where they are; finer lines appear as the zoom makes room.
    let g = s.snap.ticks();
    let sub = if s.pr_ppb * g as f32 / TPB as f32 >= 8.0 { g } else if s.pr_ppb >= 8.0 { TPB } else { BAR };
    let mut tick = snap_floor(cstart + s.pr_scroll as i64, sub) - cstart;
    loop {
        let x = s.pr_tick_to_x(tick as f64).round() + 0.5;
        if x > w {
            break;
        }
        if x >= 0.0 {
            let abs = tick + cstart;
            let c = if abs % BAR == 0 { t.line } else if abs % TPB == 0 { t.grid_bar } else { t.grid_beat };
            rows = rows.line([x, 0.0], [x, h], 1.0, LineCap::Butt, c);
        }
        tick += sub;
    }
    let mut grid = el().key("pr-grid").grow(1.0).min_w(0.0).h_full().fill(t.bg).clip_rounded(0.0).cursor(crate::roll_tools_ui::cursor(s))
        .role("grid").label(format!("Piano roll of {}, {} notes", clip.name, clip.notes().len()))
        .on_layout(|s: &mut App, r: [f32; 4]| {
            s.pr_rect = r;
            s.pr_set_scroll_y(s.pr_scroll_y);
        })
        .child(canvas(rows).absolute(0.0, 0.0).size(w, h));
    // The clip's bounds: before its start and after its end are shaded and named.
    let start_x = s.pr_tick_to_x(0.0);
    if start_x > 0.0 {
        grid = grid.child(el().absolute(0.0, 0.0).size(start_x, h).fill(t.bar.alpha(0.7)).help("Before the start of the clip"));
    }
    let end_x = s.pr_tick_to_x(clen as f64);
    if end_x < w {
        grid = grid.child(el().key("pr-clip-end").absolute(end_x.max(0.0), 0.0).size(w - end_x.max(0.0), h).fill(t.bar.alpha(0.7)).border_sides([0.0, 0.0, 0.0, 2.0], t.text_faint)
            .help(format!("Past the end of the clip ({}): notes stay inside it. Lengthen the clip in the timeline first", bar_beat(cstart + clen))));
    }
    let mut vel = el().key("pr-velocity").grow(1.0).min_w(0.0).h(VEL_H).fill(t.bg).border_sides([1.0, 0.0, 0.0, 0.0], t.line).clip_rounded(0.0).cursor(Cursor::ResizeRow)
        .role("group").label("Velocity lane");
    // The velocity bars of the notes in view: one shape; selected ones outlined and labelled.
    let sel: std::collections::HashSet<NoteId> = s.sel_notes.iter().copied().collect();
    let stroke = s.rollx.tool.strokes();
    let mut bars = Shape::new();
    // W18: the engine's lyric, slide and mute of each note, from the store's own read of the clip.
    let (marks, plain) = (s.engine.note_marks(cid).filter(|m| !m.is_empty()), NoteMark::default());
    let mut labels = 0;
    for n in clip.notes() {
        let x = s.pr_tick_to_x(n.start as f64);
        let nw = (n.len as f64 * s.pr_px_per_tick()) as f32;
        if x > w || x + nw < 0.0 {
            continue;
        }
        let selected = sel.contains(&n.id);
        let names = crate::w10::note_labels(s);
        let vh = (n.vel as f32 / 127.0 * (VEL_H - 8.0)).max(2.0);
        let (y0, x1) = (VEL_H - vh, x + 5.0);
        bars = bars.fill(vec![[x, y0], [x1, y0], [x1, VEL_H], [x, VEL_H]], t.bg.mix(hue, 0.4 + 0.6 * n.vel as f32 / 127.0));
        if selected {
            bars = bars.line([x, y0], [x1, y0], 2.0, LineCap::Butt, t.select);
            if labels < 4 {
                labels += 1;
                vel = vel.child(text(format!("{}", n.vel)).font(T_NUM_SMALL).color(t.text).absolute(x + 8.0, (y0 - 2.0).clamp(0.0, VEL_H - 14.0)).inert());
            }
        }
        let y = (PITCH_HI - n.pitch) as f32 * s.row_h() - sy;
        if y + s.row_h() < 0.0 || y > h {
            continue;
        }
        // Only the notes on screen are built, and each again only when what it shows changed.
        let mark = marks.and_then(|m| m.get(&format!("note-{}", n.id))).unwrap_or(&plain);
        let ver = note_version(s, n, mark, selected, cstart, x, y, nw, color);
        // W14: a note the engine reports muted is grey, as the Qt editor draws it.
        let nhue = if mark.muted { t.text_faint } else { hue };
        grid = grid.child(memo(format!("note-{}", n.id), ver ^ ((names as u64) << 63) ^ ((stroke as u64) << 62), || note_el(t, n, mark, selected, cid, cstart, nhue, x, y, nw, s.row_h(), names, stroke)));
    }
    vel = vel.child(canvas(bars).absolute(0.0, 0.0).size(w, VEL_H).inert());
    // W4: the lane can show another note property instead (pan, probability, release velocity).
    let other_lane = s.tools.lane != crate::tools_ui::Lane::Velocity;
    if let Some([x0, y0, x1, y1]) = s.marquee {
        grid = grid.child(el().absolute(x0.min(x1), y0.min(y1)).size((x1 - x0).abs(), (y1 - y0).abs()).fill(t.select.alpha(0.12)).border(1.0, t.select).border_dash(4.0, 3.0).inert());
    }
    // What the drag would do, beside the lead note: feedforward before the commit.
    if let (Some(tag), Some(lead)) = (&s.pr_tag, s.sel_notes.first().and_then(|id| clip.notes().iter().find(|n| n.id == *id))) {
        let x = s.pr_tick_to_x(lead.start as f64).clamp(0.0, (w - 160.0).max(0.0));
        let y = ((PITCH_HI - lead.pitch) as f32 * s.row_h() - sy - 18.0).clamp(0.0, (h - 16.0).max(0.0));
        grid = grid.child(row().key("pr-tag").absolute(x, y).h(16.0).px(5.0).radius(3.0).fill(t.panel).border(1.0, t.select).child(label(tag.clone(), T_NUM_SMALL, t.text)).inert());
    }
    if let Some(c) = crate::roll_classic::curves(s, t, w, h) {
        grid = grid.child(c);
    }
    if let Some(o) = crate::roll_tools_ui::overlay(s, t, w, h) {
        grid = grid.child(o);
    }
    grid = grid.child(el().key("pr-playhead").absolute(0.0, 0.0).size(1.5, h).fill(t.accent).live_offset(&s.live.pr_playhead).inert());
    // W8: the step input cursor.
    if s.tools.ctl.step {
        let x = s.pr_tick_to_x(s.tools.ctl.cursor as f64);
        grid = grid.child(el().key("pr-step-cursor").absolute(x - 1.0, 0.0).size(3.0, h).fill(t.select.alpha(0.8)).label(format!("Step input cursor at {}", bar_beat(cstart + s.tools.ctl.cursor))).inert());
    }
    let grid = hint(grid, s, "Click an empty cell to add a note (drag right to set its length). Shift-drag selects a box. Wheel scrolls pitch, Shift+wheel time, Ctrl+wheel zooms")
        .on_wheel(|s: &mut App, e: WheelEvent, _tx: &mut Tx| pr_wheel(s, e))
        .on_magnify(|s: &mut App, e: MagnifyEvent, _tx: &mut Tx| {
            s.pr_zoom_about((1.0 + e.delta).clamp(0.5, 2.0), e.x);
            true
        })
        .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| grid_drag(s, d, tx, cid));
    // W18: a curve's nodes lie off their note's row, so the Pitch Bend tool's right-click is the grid's too.
    let grid = if s.rollx.tool == crate::roll_tools::NoteTool::Bend {
        grid.on_secondary_press_local(|s: &mut App, p: rune::PointerEvent, _tx: &mut Tx| s.bend_remove_at(p.x, p.y))
    } else {
        grid
    };
    let vel = hint(vel, s, "Velocity. Drag up or down under a note to set how hard it is played; a selected note's bar moves every selected note")
        .on_wheel(|s: &mut App, mut e: WheelEvent, _tx: &mut Tx| {
            // Over the velocity lane the wheel only scrolls time.
            e.dx = if e.dx != 0.0 { e.dx } else { e.dy };
            e.dy = 0.0;
            pr_wheel(s, e)
        })
        .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| velocity_drag(s, d, tx, cid));
    let vel = if other_lane { crate::roll_extras::lane(s, t, cid, w) } else { vel };
    let lane_name = if other_lane { s.tools.lane.name() } else { "Vel" };
    let out = col().grow(1.0).min_h(0.0).w_full()
        .child(row().grow(1.0).min_h(0.0).w_full().child(keys).child(grid))
        .child(row().w_full().h(VEL_H)
            .child(col().center().w(KEYS_W).h(VEL_H).fill(t.panel).border_sides([1.0, 1.0, 0.0, 0.0], t.line).child(label(lane_name, T_SMALL, t.text_dim).truncate()).child(label(if other_lane { "" } else { "1-127" }, T_SMALL, t.text_faint)))
            .child(vel));
    // W8: the drawn controller lane (CC, pitch bend, aftertouch, a note's pitch curve or MPE stream).
    match crate::ctl_lane::row(s, t, w) {
        Some(c) => out.child(c),
        None => out,
    }
}

/// A press on empty cells: add a note there (a drag sets its length), or with Shift draw a box.
fn grid_drag(s: &mut App, d: &mut Drag, tx: &mut Tx, cid: ClipId) {
    // W14: a stroke tool takes the whole gesture; the Select tool draws its box without Shift.
    if s.tool_stroke(d.phase, d.x, d.y, d.cancelled(), tx.mods()) {
        tx.instant();
        return;
    }
    match d.phase {
        Phase::Down if tx.mods().shift || s.rollx.tool == crate::roll_tools::NoteTool::Select => {
            s.pr_active = true;
            s.marquee = Some([d.x, d.y, d.x, d.y]);
            s.sel_notes.clear();
        }
        Phase::Down => {
            s.pr_active = true;
            let Some((_, cstart, clen)) = s.pr_geometry() else { return };
            let start = snap_floor(cstart + s.pr_x_to_tick(d.x).max(0.0) as i64, s.grid(tx.mods().alt)) - cstart;
            if start < 0 || start >= clen {
                s.status = format!("That is outside the clip ({} to {}). Lengthen the clip in the timeline first", bar_beat(cstart), bar_beat(cstart + clen));
                return;
            }
            let pitch = pitch_at(s, d.y);
            s.begin_gesture("Add note");
            let id = s.project.fresh_id();
            let note = Note { id, start, len: s.last_note_len.min(clen - start).max(ENGINE_TICK), pitch, vel: s.last_vel };
            if let Some(notes) = s.project.clip_mut(cid).and_then(|c| c.notes_mut()) { notes.push(note); }
            s.sel_notes = vec![id];
            s.note_origin = vec![note];
            s.pr_tag = Some(note_tag(&note, cstart));
            s.sound_on(pitch, note.vel, false);
        }
        Phase::Move => {
            if let Some(m) = &mut s.marquee {
                m[2] = d.x;
                m[3] = d.y;
                let (m, sy) = (*m, s.pr_scroll_y);
                let (t0, t1) = (s.pr_x_to_tick(m[0].min(m[2])) as i64, s.pr_x_to_tick(m[0].max(m[2])) as i64);
                let (ya, yb) = (m[1].min(m[3]) + sy, m[1].max(m[3]) + sy);
                s.sel_notes = s.pr_notes().iter().filter(|n| {
                    let y = (PITCH_HI - n.pitch) as f32 * s.row_h();
                    n.start < t1 && n.start + n.len > t0 && y < yb && y + s.row_h() > ya
                }).map(|n| n.id).collect();
            } else if s.gesture.is_some() && d.dx.abs() >= 3.0 {
                // Click-drag right from where the note was added: its length, to the grid.
                let Some(o) = s.note_origin.first().copied() else { return };
                let dt = (d.dx as f64 / s.pr_px_per_tick()) as i64 - o.len;
                s.resize_notes(dt.max(-o.len), s.grid(tx.mods().alt));
            }
        }
        Phase::Up => {
            s.marquee = None;
            s.sound_off();
            if d.cancelled() { s.cancel_gesture() } else { s.end_gesture() }
        }
    }
    tx.instant();
}

/// A drag in the velocity lane: the note whose bar is nearest the pointer (a selected note wins a
/// tie) takes the height; when it is selected, every selected note moves by the same amount.
fn velocity_drag(s: &mut App, d: &mut Drag, tx: &mut Tx, cid: ClipId) {
    match d.phase {
        Phase::Down | Phase::Move => {
            if d.phase == Phase::Down {
                s.pr_active = true;
                let tick = s.pr_x_to_tick(d.x) as i64;
                let reach = (10.0 / s.pr_px_per_tick()) as i64;
                let pick = s.pr_notes().iter().filter(|n| tick >= n.start - reach && tick < n.start + n.len.max(reach))
                    .min_by_key(|n| ((n.start - tick).abs(), !s.sel_notes.contains(&n.id))).map(|n| n.id);
                let Some(id) = pick else { return };
                if !s.sel_notes.contains(&id) {
                    s.sel_notes = vec![id];
                } else if let Some(i) = s.sel_notes.iter().position(|n| *n == id) {
                    s.sel_notes.swap(0, i);
                }
                s.begin_note_gesture("Change velocity");
            }
            let Some(lead) = s.note_origin.first().copied() else { return };
            let v = ((1.0 - (d.y - 4.0) / (VEL_H - 8.0)) * 127.0).round().clamp(1.0, 127.0) as i32;
            let dv = v - lead.vel as i32;
            s.last_vel = v as u8;
            let origin = s.note_origin.clone();
            if let Some(notes) = s.project.clip_mut(cid).and_then(|c| c.notes_mut()) {
                for o in &origin {
                    if let Some(n) = notes.iter_mut().find(|n| n.id == o.id) {
                        n.vel = (o.vel as i32 + dv).clamp(1, 127) as u8;
                    }
                }
            }
            let cstart = s.pr_geometry().map_or(0, |g| g.1);
            s.pr_tag = Some(note_tag(&Note { vel: v as u8, ..lead }, cstart));
        }
        Phase::Up => {
            if d.cancelled() { s.cancel_gesture() } else { s.end_gesture() }
        }
    }
    tx.instant();
}
