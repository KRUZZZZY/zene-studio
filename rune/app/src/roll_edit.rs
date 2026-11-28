//! Piano-roll note edits that are not pointer gestures (Q050-510): the keyboard, the Edit menu,
//! the inspector's fields and scripts. Each is ONE undoable step through `App::edit`, so with an
//! engine it is one engine command where the engine has one for it: a move, transpose, resize,
//! quantise or velocity change of any number of notes is one `note.edit`; a paste or duplicate one
//! `note.add_many` (`note.add` for one note); a cut or delete one `note.remove_many` (`zene_sync`).
//!
//! One grid rule with the arrangement (`App::grid_step`): a nudge goes to the next grid line of the
//! SONG position (the clip's start plus the note's offset), a drag to the nearest one, a typed value
//! is taken as typed. Notes never leave their clip or the key range: an edit that would is held at
//! the edge and the status line says so; a typed value outside is refused with the reason, never
//! silently clamped (the contract's numeric-entry rule).

use crate::model::*;
use crate::state::*;

/// What a note keyboard command does when the piano roll has no notes to act on.
const NO_NOTES: &str = "Select notes in the piano roll first (click a note, Ctrl+A for all, or Shift-drag a box)";

impl App {
    /// The selected notes of the open clip, as they are now.
    pub fn selected_notes(&self) -> Vec<Note> {
        self.pr_notes().iter().filter(|n| self.sel_notes.contains(&n.id)).copied().collect()
    }

    /// Change the selected notes as one step. `f` gets (the open clip's start and length, the
    /// selected notes) and returns them changed; the step is named `label`.
    fn edit_selected(&mut self, label: &'static str, f: impl FnOnce(i64, i64, &mut Vec<Note>) -> Option<String>) {
        let Some((clip, cstart, clen)) = self.pr_geometry() else { return };
        let mut picked = self.selected_notes();
        if picked.is_empty() {
            self.status = NO_NOTES.into();
            return;
        }
        let said = f(cstart, clen, &mut picked);
        self.edit(label, |p| {
            if let Some(notes) = p.clip_mut(clip).and_then(|c| c.notes_mut()) {
                for n in notes.iter_mut() {
                    if let Some(x) = picked.iter().find(|x| x.id == n.id) {
                        *n = *x;
                    }
                }
            }
        });
        if let Some(s) = said {
            self.status = s;
        }
    }

    /// Left/Right: the lead note to the next grid line of the song in that direction; the others
    /// keep their offsets from it.
    pub fn nudge_notes(&mut self, steps: i64) {
        let Some(lead) = self.selected_notes().first().copied() else {
            self.status = NO_NOTES.into();
            return;
        };
        let Some((_, cstart, _)) = self.pr_geometry() else { return };
        let want = self.grid_step(cstart + lead.start, steps) - cstart - lead.start;
        self.move_selected("Nudge notes", want, 0);
    }

    /// Shift+Left/Right: one engine tick (1/48 beat), the finest step, whatever the grid.
    pub fn nudge_notes_fine(&mut self, dir: i64) {
        self.move_selected("Nudge notes", dir.signum() * ENGINE_TICK, 0);
    }

    /// Up/Down: a semitone; Shift+Up/Down: an octave.
    pub fn transpose_notes(&mut self, semitones: i32) {
        self.move_selected(if semitones.abs() >= 12 { "Transpose notes an octave" } else { "Transpose notes" }, 0, semitones);
    }

    fn move_selected(&mut self, label: &'static str, ticks: i64, keys: i32) {
        self.edit_selected(label, |_, clen, notes| {
            let (dt, dp, said) = clamp_move(notes, clen, ticks, keys);
            for n in notes.iter_mut() {
                n.start += dt;
                n.pitch = (n.pitch as i32 + dp) as u8;
            }
            said
        });
    }

    /// `[` / `]`: each selected note's end to the previous or next grid line of the song.
    pub fn resize_notes_step(&mut self, steps: i64) {
        let grid_step = |t: i64| self.grid_step(t, steps);
        let ends: Vec<(NoteId, i64)> = match self.pr_geometry() {
            Some((_, cstart, _)) => self.selected_notes().iter().map(|n| (n.id, grid_step(cstart + n.start + n.len) - cstart)).collect(),
            None => return,
        };
        // Never shorter than one grid step (or the note's own length, if it is already shorter).
        let g = self.grid(false);
        self.edit_selected("Resize notes", |cstart, clen, notes| {
            let mut held = false;
            for n in notes.iter_mut() {
                let Some(end) = ends.iter().find(|e| e.0 == n.id).map(|e| e.1) else { continue };
                if end > clen {
                    held = true;
                }
                n.len = (end.min(clen) - n.start).max(g.min(n.len).max(ENGINE_TICK));
            }
            held.then(|| format!("Held at the clip's end ({}): a note cannot reach past its clip", bar_beat(cstart + clen)))
        });
    }

    /// Q: the selected notes' starts (every note of the clip when none is selected) to the nearest
    /// line of the grid (the snap value, even with snap off: quantising is asking for the grid).
    pub fn quantize_notes(&mut self) {
        if self.sel_notes.is_empty() {
            self.sel_notes = self.pr_notes().iter().map(|n| n.id).collect();
        }
        let g = self.snap.ticks();
        let label = self.snap.label();
        self.edit_selected("Quantise notes", |cstart, clen, notes| {
            for n in notes.iter_mut() {
                n.start = (snap_to(cstart + n.start, g) - cstart).clamp(0, (clen - n.len).max(0));
            }
            Some(format!("Quantised {} note{} to the {label} grid", notes.len(), if notes.len() == 1 { "" } else { "s" }))
        });
    }

    /// The inspector's and the velocity lane's relative change: every selected note by `d` (1..127).
    pub fn nudge_velocity(&mut self, d: i32) {
        self.edit_selected("Change velocity", |_, _, notes| {
            for n in notes.iter_mut() {
                n.vel = (n.vel as i32 + d).clamp(1, 127) as u8;
            }
            None
        });
    }

    /// Ctrl+C: the selected notes to the piano roll's clipboard (no engine command, no undo step).
    pub fn copy_notes(&mut self) -> bool {
        let mut picked = self.selected_notes();
        if picked.is_empty() {
            self.status = NO_NOTES.into();
            return false;
        }
        let first = picked.iter().map(|n| n.start).min().unwrap_or(0);
        for n in picked.iter_mut() {
            n.start -= first;
        }
        self.status = format!("Copied {} note{}", picked.len(), if picked.len() == 1 { "" } else { "s" });
        self.note_clipboard = picked;
        true
    }

    /// Ctrl+X: copy, then delete (one `note.remove_many`).
    pub fn cut_notes(&mut self) {
        if self.copy_notes() {
            let (clip, ids) = (self.pr_clip, std::mem::take(&mut self.sel_notes));
            self.edit("Cut notes", |p| {
                if let Some(notes) = clip.and_then(|id| p.clip_mut(id)).and_then(|c| c.notes_mut()) {
                    notes.retain(|n| !ids.contains(&n.id));
                }
            });
        }
    }

    /// Ctrl+V: the clipboard's notes, the earliest at the play head when it is inside the open clip
    /// (else at the clip's start); the pasted notes become the selection. Notes that would end past
    /// the clip are left out and the status says how many.
    pub fn paste_notes(&mut self) {
        let Some((clip, cstart, clen)) = self.pr_geometry() else { return };
        if self.note_clipboard.is_empty() {
            self.status = "Nothing to paste: copy notes first (Ctrl+C)".into();
            return;
        }
        let pos = self.position() - cstart;
        let at = if (0..clen).contains(&pos) { snap_floor(cstart + pos, self.grid(false)) - cstart } else { 0 };
        let mut made = Vec::new();
        let mut dropped = 0;
        let clipboard = self.note_clipboard.clone();
        self.edit("Paste notes", |p| {
            let mut next = p.next_id;
            let Some(notes) = p.clip_mut(clip).and_then(|c| c.notes_mut()) else { return };
            for n in &clipboard {
                let start = at + n.start;
                if start + n.len > clen {
                    dropped += 1;
                    continue;
                }
                next += 1;
                made.push(next);
                notes.push(Note { id: next, start, ..*n });
            }
            p.next_id = next;
        });
        self.pr_active = true;
        if !made.is_empty() {
            self.sel_notes = made.clone();
        }
        self.status = match dropped {
            0 => format!("Pasted {} note{} at {}", made.len(), if made.len() == 1 { "" } else { "s" }, bar_beat(cstart + at)),
            d => format!("Pasted {} note{} at {}; {d} would end past the clip and {} left out", made.len(), if made.len() == 1 { "" } else { "s" }, bar_beat(cstart + at), if d == 1 { "was" } else { "were" }),
        };
    }

    /// N: a note at the play head (inside the open clip; else just after the selection, else at
    /// the clip's start), on the grid, at the selected note's pitch (else C4) and the last length.
    pub fn insert_note(&mut self) {
        let Some((clip, cstart, clen)) = self.pr_geometry() else {
            self.status = "Open a MIDI clip in the piano roll first (double-click it, or select it and press P)".into();
            return;
        };
        let sel = self.selected_notes();
        let pos = self.position() - cstart;
        let start = if (0..clen).contains(&pos) {
            snap_floor(cstart + pos, self.grid(false)) - cstart
        } else {
            sel.iter().map(|n| n.start + n.len).max().unwrap_or(0)
        };
        if start >= clen {
            self.status = format!("No room: the clip ends at {}", bar_beat(cstart + clen));
            return;
        }
        let pitch = sel.first().map_or(60, |n| n.pitch);
        let len = self.last_note_len.min(clen - start).max(ENGINE_TICK);
        let vel = self.last_vel;
        let mut made = None;
        self.edit("Add note", |p| {
            let id = p.fresh_id();
            if let Some(notes) = p.clip_mut(clip).and_then(|c| c.notes_mut()) {
                notes.push(Note { id, start, len, pitch, vel });
                made = Some(id);
            }
        });
        if let Some(id) = made {
            self.sel_notes = vec![id];
            self.pr_active = true;
            self.status = format!("Added {} at {}", pitch_name(pitch), bar_beat(cstart + start));
        }
    }

    /// A: play the open clip's track alone from the selected note (the engine's audition), or stop
    /// it. The status says what the engine answered; nothing claims a sound.
    pub fn audition_note(&mut self) {
        let Some((clip, cstart, _)) = self.pr_geometry() else { return };
        if self.engine.auditioning() == Some(true) {
            if let Err(e) = self.engine.audition(None) {
                self.status = e;
            }
            return;
        }
        let at = cstart + self.selected_notes().first().map_or(0, |n| n.start);
        let Some(track) = self.project.clip(clip).map(|c| c.track) else { return };
        self.status = match self.engine.audition(Some((track, at))) {
            Ok(()) => format!("Audition from {} asked of the engine", bar_beat(at)),
            Err(e) => e,
        };
    }

    /// Select one note (Enter on a focused note; `additive`: add or remove it).
    pub fn select_note(&mut self, id: NoteId, additive: bool) {
        if !self.pr_notes().iter().any(|n| n.id == id) {
            return;
        }
        self.pr_active = true;
        if additive {
            if let Some(i) = self.sel_notes.iter().position(|n| *n == id) {
                self.sel_notes.remove(i);
            } else {
                self.sel_notes.push(id);
            }
        } else {
            self.sel_notes = vec![id];
        }
    }

    /// The inspector's typed fields and the `note.edit` script line: one note's start (song
    /// position), length, pitch and velocity, each taken exactly; out of the clip or range: refused.
    pub fn edit_note(&mut self, note: NoteId, start: Option<i64>, len: Option<i64>, pitch: Option<u8>, vel: Option<u8>) {
        let Some((clip, cstart, clen)) = self.pr_geometry() else { return };
        let Some(n) = self.pr_notes().iter().find(|n| n.id == note).copied() else { return };
        let new = Note { start: start.map_or(n.start, |s| s - cstart), len: len.unwrap_or(n.len), pitch: pitch.unwrap_or(n.pitch), vel: vel.unwrap_or(n.vel), ..n };
        if new.start < 0 || new.start + new.len > clen {
            self.status = format!("Not changed: the note would reach outside its clip ({} to {})", bar_beat(cstart), bar_beat(cstart + clen));
            return;
        }
        if new.len < ENGINE_TICK || !(1..=127).contains(&new.vel) || new.pitch > PITCH_HI {
            self.status = "Not changed: length must be at least 1/48 beat, velocity 1..127, pitch 0..127".into();
            return;
        }
        self.edit("Edit note", |p| {
            if let Some(x) = p.clip_mut(clip).and_then(|c| c.notes_mut()).and_then(|ns| ns.iter_mut().find(|x| x.id == note)) {
                *x = new;
            }
        });
    }

    /// Refill the note fields from the single selected note, except one being edited.
    pub fn sync_note_fields(&mut self) -> bool {
        let one = match self.sel_notes[..] {
            [id] => self.pr_notes().iter().find(|n| n.id == id).copied(),
            _ => None,
        };
        let cstart = self.pr_geometry().map_or(0, |g| g.1);
        let want = match one {
            Some(n) => [pitch_name(n.pitch), bar_beat(cstart + n.start), length_text(n.len), n.vel.to_string()],
            None => Default::default(),
        };
        let mut changed = false;
        for (e, w) in [&mut self.note_pitch_edit, &mut self.note_start_edit, &mut self.note_len_edit, &mut self.note_vel_edit].into_iter().zip(want) {
            if !e.focused && e.text != w {
                *e = rune::TextEdit::new(w);
                changed = true;
            }
        }
        changed
    }
}

/// A typed pitch: a MIDI number (`60`) or a name (`C4`, `c#4`, `Db3`, `C-1`). C4 is 60.
pub fn parse_pitch(text: &str) -> Result<u8, String> {
    let t = text.trim();
    let bad = || format!("\"{t}\" is not a pitch: type a note name such as C4, F#3 or Bb2, or a MIDI number 0..127");
    if let Ok(n) = t.parse::<i64>() {
        return u8::try_from(n).ok().filter(|n| *n <= 127).ok_or_else(|| format!("{n} is outside the key range 0..127"));
    }
    let mut chars = t.chars();
    let base = match chars.next().map(|c| c.to_ascii_uppercase()) {
        Some('C') => 0,
        Some('D') => 2,
        Some('E') => 4,
        Some('F') => 5,
        Some('G') => 7,
        Some('A') => 9,
        Some('B') => 11,
        _ => return Err(bad()),
    };
    let rest: String = chars.collect();
    let (shift, oct) = match rest.chars().next() {
        Some('#') => (1, &rest[1..]),
        Some('b') if rest.len() > 1 => (-1, &rest[1..]),
        _ => (0, rest.as_str()),
    };
    let oct: i64 = oct.parse().map_err(|_| bad())?;
    let n = (oct + 1) * 12 + base + shift;
    u8::try_from(n).ok().filter(|n| *n <= 127).ok_or_else(|| format!("{t} is outside the key range C-1..G9 (MIDI 0..127)"))
}

/// A typed note length: `1/16` (of a 4/4 bar, as the roll writes lengths), a number of beats (`1`,
/// `0.5`, `1 beat`) or of bars (`2 bars`). It must be a whole number of engine ticks (1/48 beat);
/// otherwise it is refused with the nearest lengths named, never rounded behind the user's back.
pub fn parse_length(text: &str) -> Result<i64, String> {
    let t = text.trim().to_lowercase();
    let bad = || format!("\"{}\" is not a length: type 1/16, 1/8, 1/4 (of a bar), a number of beats such as 1 or 0.5, or 2 bars", text.trim());
    let ticks = if let Some((a, b)) = t.split_once('/') {
        let (a, b): (f64, f64) = (a.trim().parse().map_err(|_| bad())?, b.trim().parse().map_err(|_| bad())?);
        if b <= 0.0 {
            return Err(bad());
        }
        a * BAR as f64 / b
    } else if let Some(n) = t.strip_suffix("bars").or_else(|| t.strip_suffix("bar")) {
        n.trim().parse::<f64>().map_err(|_| bad())? * BAR as f64
    } else {
        let n = t.strip_suffix("beats").or_else(|| t.strip_suffix("beat")).unwrap_or(&t);
        n.trim().parse::<f64>().map_err(|_| bad())? * TPB as f64
    };
    if !ticks.is_finite() || ticks < ENGINE_TICK as f64 {
        return Err(format!("{} is shorter than the engine's resolution (1/48 beat)", text.trim()));
    }
    let whole = (ticks / ENGINE_TICK as f64).round() as i64 * ENGINE_TICK;
    if (ticks - whole as f64).abs() > 1e-6 {
        return Err(format!("{} is not a whole number of the engine's 1/48-beat steps: the nearest lengths are {} and {}", text.trim(), length_text(whole.max(ENGINE_TICK)), length_text(whole + ENGINE_TICK)));
    }
    Ok(whole)
}
