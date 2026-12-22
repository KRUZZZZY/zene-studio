//! W8: keyboard step input in the piano roll, as the Qt note editor's Step input mode
//! (`src/gui/noteeditor/NoteStepInput.cpp`): with it on, one computer key enters one note at the
//! step cursor and the cursor moves on by the grid. The keys are the Qt mode's two QWERTY rows an
//! octave apart (Z is C3, Q is C4; sharps on the row above each natural); `-` and `=` shift the
//! octave, Right and Left move the cursor a step without a note (a rest, or back), Escape leaves
//! the mode. Each key is ONE `note.step_input` (one engine undo step) at the cursor, with the grid
//! step, the last note length and velocity.
//!
//! W19: a MIDI keyboard enters notes too, as in Qt: the engine takes the keys the clip's track receives
//! (`note.step_input_set`; Rune opens no MIDI port), keys held together as one step, each at the same cursor, which is the engine's:
//! [`poll`] sends this mode's clip, grid, length and moves, and follows the cursor a played key moved
//! (`note.step_input_get`). Which keyboard the track hears is chosen in the Instrument view (`MIDI in`).

use rune::{Key, KeyEvent};
use serde_json::{Value, json};

use crate::model::*;
use crate::state::*;
use crate::tools::{ToolAsk, ToolEdit};
use crate::tools_ui::TCmd;

/// The Qt mode's keys and the semitones above Z's key (C3, MIDI 48) each plays.
const KEYS: [(&str, i32); 34] = [
    ("z", 0), ("s", 1), ("x", 2), ("d", 3), ("c", 4), ("v", 5), ("g", 6), ("b", 7), ("h", 8), ("n", 9), ("j", 10), ("m", 11),
    (",", 12), ("l", 13), (".", 14), (";", 15), ("/", 16),
    ("q", 12), ("2", 13), ("w", 14), ("3", 15), ("e", 16), ("r", 17), ("5", 18), ("t", 19), ("6", 20), ("y", 21), ("7", 22), ("u", 23),
    ("i", 24), ("9", 25), ("o", 26), ("0", 27), ("p", 28),
];
const BASE: i32 = 48;

/// The key a typed character enters in step input, with the octave shift.
pub fn key_of(ch: &str, octave: i32) -> Option<u8> {
    let k = KEYS.iter().find(|(c, _)| c.eq_ignore_ascii_case(ch))?.1 + BASE + 12 * octave;
    (0..128).contains(&k).then_some(k as u8)
}

const SET: &str = "note.step_input_set";
const GET: &str = "note.step_input_get";
/// The act's name, by which its answer is known to need no words.
pub const LABEL: &str = "MIDI Step Input";

/// What the engine was told of the mode: the clip, the grid step and the note length in engine ticks.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct StepLink {
    told: Option<(String, i64, i64)>,
    /// The cursor as last told or read, in UI ticks: another one is this UI's own move.
    at: i64,
}

/// The mode's read, while an engine that has it enters a MIDI keyboard's notes.
pub fn wants(s: &App) -> Vec<(String, Value)> {
    // (Asked at once: the first read is also what has the engine's commands listed.)
    let known = s.engine.desk().is_some_and(|d| d.commands.is_empty() || crate::knobs::has(d, SET));
    let clip = s.pr_geometry().filter(|_| s.tools.ctl.step && known).and_then(|g| s.engine_clip_id(g.0));
    clip.map(|c| (GET.to_string(), json!({"clip": c}))).into_iter().collect()
}

/// Once a frame: keep the engine's step input at this mode's clip, grid and cursor, and this cursor at the engine's.
pub fn poll(s: &mut App) -> bool {
    let has = s.engine.desk().is_some_and(|d| crate::knobs::has(d, SET));
    let now = Some(&s.tools.ctl).filter(|c| c.step && has).and_then(|_| s.pr_geometry()).and_then(|g| s.engine_clip_id(g.0)).map(|c| {
        (c, s.grid(false).max(ENGINE_TICK) / ENGINE_TICK, s.last_note_len.max(ENGINE_TICK) / ENGINE_TICK)
    });
    let (was, cursor) = (s.tools.ctl.midi.clone(), s.tools.ctl.cursor);
    let run = |s: &mut App, a: Value| {
        let status = s.status.clone();
        s.run(crate::desk_ui::act(SET, a, LABEL));
        s.status = status;
    };
    let Some(me) = now else {
        if let Some((clip, ..)) = was.told {
            s.tools.ctl.midi = StepLink::default();
            run(s, json!({"clip": clip, "enabled": false}));
            return true;
        }
        return false;
    };
    if was.told.as_ref() != Some(&me) || was.at != cursor {
        s.tools.ctl.midi = StepLink { told: Some(me.clone()), at: cursor };
        run(s, json!({"clip": me.0, "enabled": true, "step": me.1, "length": me.2, "position": cursor / ENGINE_TICK}));
        return true;
    }
    let args = json!({"clip": me.0});
    let read = s.engine.desk().filter(|d| d.settled(GET, &args)).and_then(|d| d.get(GET, &args)).filter(|v| v["enabled"] == true).and_then(|v| v["cursor"].as_i64());
    match read.map(|c| c * ENGINE_TICK).filter(|c| *c != cursor) {
        // A key was played: the cursor is where the engine put it.
        Some(at) => {
            (s.tools.ctl.cursor, s.tools.ctl.midi.at) = (at, at);
            true
        }
        None => false,
    }
}

impl App {
    /// Shift-click: the notes between the lead note and `to` in time and pitch join the selection.
    pub fn select_note_range(&mut self, to: NoteId) {
        let notes = self.pr_notes().to_vec();
        let (Some(a), Some(b)) = (self.sel_notes.first().and_then(|id| notes.iter().find(|n| n.id == *id)), notes.iter().find(|n| n.id == to)) else { return };
        let (t0, t1) = (a.start.min(b.start), a.start.max(b.start));
        let (p0, p1) = (a.pitch.min(b.pitch), a.pitch.max(b.pitch));
        for n in notes.iter().filter(|n| (t0..=t1).contains(&n.start) && (p0..=p1).contains(&n.pitch)) {
            if !self.sel_notes.contains(&n.id) {
                self.sel_notes.push(n.id);
            }
        }
        self.status = format!("{} notes selected (Shift-click selects the range from the lead note)", self.sel_notes.len());
    }

    pub fn toggle_step_input(&mut self) {
        let u = &mut self.tools.ctl;
        u.step = !u.step;
        if !u.step {
            self.status = "Step input off".into();
            return;
        }
        let Some((_, cstart, clen)) = self.pr_geometry() else {
            self.tools.ctl.step = false;
            self.status = "Open a MIDI clip in the piano roll first".into();
            return;
        };
        // A phrase starts where the play head is inside the clip, on the grid (else the clip's start).
        let at = self.position() - cstart;
        let g = self.grid(false).max(ENGINE_TICK);
        self.tools.ctl.cursor = if (0..=clen).contains(&at) { snap_floor(at, g) } else { 0 };
        self.tools.ctl.octave = 0;
        self.pr_active = true;
        self.status = format!("Step input on at {}: Z..M and Q..P enter notes, - and = shift the octave, Right/Left move a step, Escape leaves", bar_beat(cstart + self.tools.ctl.cursor));
    }

    /// A key in step input: entered here (true) or left to the rest of the window.
    pub fn step_key(&mut self, ev: &KeyEvent) -> bool {
        if !self.tools.ctl.step || ev.mods.cmd || ev.mods.ctrl || ev.mods.alt {
            return false;
        }
        let Some((cid, cstart, clen)) = self.pr_geometry() else { return false };
        let g = self.grid(false).max(ENGINE_TICK);
        match &ev.key {
            Key::Escape => self.toggle_step_input(),
            Key::Right => self.tools.ctl.cursor = (self.tools.ctl.cursor + g).min(clen),
            Key::Left => self.tools.ctl.cursor = (self.tools.ctl.cursor - g).max(0),
            Key::Text(t) if t == "-" || t == "=" => {
                self.tools.ctl.octave = (self.tools.ctl.octave + if t == "=" { 1 } else { -1 }).clamp(-4, 5);
                self.status = format!("Step input octave: Z is {}", pitch_name((BASE + 12 * self.tools.ctl.octave).clamp(0, 127) as u8));
            }
            Key::Text(t) => {
                let Some(k) = key_of(t, self.tools.ctl.octave) else { return false };
                let at = self.tools.ctl.cursor;
                if at >= clen {
                    self.status = "The step cursor is at the end of the clip: lengthen the clip, or move the cursor back (Left)".into();
                    return true;
                }
                let len = self.last_note_len.max(ENGINE_TICK).min(clen - at);
                let vel = (self.last_vel as i64 * 100 / 127).clamp(1, 200);
                let e = ToolEdit::new("note.step_input", json!({"key": k, "position": at / 10, "step": g / 10, "length": len / 10, "velocity": vel})).on_clip(cid);
                self.run(crate::command::Command::Tools(TCmd::Ask(ToolAsk::Edit(e), Some("Step Input"))));
                self.tools.ctl.cursor = (at + g).min(clen);
                self.status = format!("Step: {} at {}", pitch_name(k), bar_beat(cstart + at));
            }
            _ => return false,
        }
        true
    }
}
