//! W14: the marked keys of the piano roll and the keyboard's menu, as the classic Qt piano roll's
//! semitone-marker menu (`PianoRoll.cpp`, `markSemiTone`): mark or unmark the key, the same key in
//! every octave, the scale or a chord built on the key, unmark all, and select every note on the key.
//! Marks are view state, as in the Qt editor (they shade rows; nothing is sent to the engine). The
//! scale is the engine's scale context (`scale.get_state`) and the chords are the engine's own
//! (`scale.list {include_chords}`: the entries that are not scales), each built from the key the
//! menu was opened on, as the Qt menu builds them.
//!
//! The menu opens with a right-click on the roll's keyboard, or Notes > Key Markers on the lead
//! selected note's key (C4 with nothing selected). It is modal: Escape or a press outside closes it.

use std::collections::BTreeSet;

use rune::{Cursor, El, col, row};

use crate::command::Command;
use crate::model::*;
use crate::roll_tools::RollCmd;
use crate::state::*;
use crate::theme::*;
use crate::tools::ToolKey;
use crate::ui::{label, on_cmd, section};

#[derive(Clone, Debug, Default)]
pub struct Marks {
    pub keys: BTreeSet<u8>,
    /// The key the menu is open on and where (window points).
    pub menu: Option<(u8, [f32; 2])>,
    /// Which of the engine's chords "Mark Chord" builds.
    pub chord: usize,
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum MarkCmd {
    /// Open the menu on a key at a window point (`None`: the lead selected note's key, by the keyboard).
    Open(Option<(u8, [f32; 2])>),
    Close,
    Key,
    Octaves,
    Scale,
    Chord,
    /// The next (or previous) of the engine's chords.
    ChordStep(i32),
    Clear,
    SelectOnKey,
}

/// The engine's chords: (name, semitones above the root).
pub fn chords(s: &App) -> Vec<(String, Vec<u8>)> {
    let Some(v) = s.engine.tools().and_then(|v| v.get(&ToolKey::ChordShapes)) else { return Vec::new() };
    v["scales"].as_array().into_iter().flatten().filter(|x| x["is_scale"] == false)
        .map(|x| (x["name"].as_str().unwrap_or("?").to_string(), degrees(&x["degrees"]))).collect()
}

fn degrees(v: &serde_json::Value) -> Vec<u8> {
    v.as_array().into_iter().flatten().filter_map(|d| d.as_u64().map(|d| (d % 12) as u8)).collect()
}

/// The scale context's name and degrees, when one is set.
pub fn scale(s: &App) -> Option<(String, Vec<u8>)> {
    let v = s.engine.tools()?.get(&ToolKey::Scale(s.pr_clip))?;
    (v["scale_set"] == true).then(|| (v["scale"].as_str().unwrap_or("").to_string(), degrees(&v["degrees"])))
}

pub fn wants(s: &App) -> Vec<ToolKey> {
    if s.rollx.marks.menu.is_some() { vec![ToolKey::ChordShapes] } else { Vec::new() }
}

/// Every key whose distance above `root` is one of `steps` (semitones, within an octave).
fn built_on(root: u8, steps: &[u8]) -> impl Iterator<Item = u8> + '_ {
    (PITCH_LO..=PITCH_HI).filter(move |k| steps.contains(&((*k as i32 - root as i32).rem_euclid(12) as u8)))
}

impl App {
    pub fn mark_cmd(&mut self, c: MarkCmd) {
        let key = self.rollx.marks.menu.map(|m| m.0);
        match (c, key) {
            (MarkCmd::Open(at), _) => {
                if self.pr_clip.is_none() {
                    self.status = "Open a MIDI clip first".into();
                    return;
                }
                let lead = self.selected_notes().first().map_or(60, |n| n.pitch);
                let r = self.pr_rect;
                // By the roll's keyboard; before the roll has been laid out (a headless snapshot), mid-window.
                let by_keys = if r[2] > 0.0 { [(r[0] - KEYS_W + 8.0).max(0.0), r[1] + 8.0] } else { [280.0, 240.0] };
                self.rollx.marks.menu = Some(at.unwrap_or((lead, by_keys)));
                self.menu = None;
            }
            (MarkCmd::Close, _) => self.rollx.marks.menu = None,
            (MarkCmd::ChordStep(by), _) => {
                let n = chords(self).len().max(1) as i32;
                self.rollx.marks.chord = (self.rollx.marks.chord as i32 + by).rem_euclid(n) as usize;
            }
            (MarkCmd::Clear, _) => {
                self.rollx.marks.keys.clear();
                self.rollx.marks.menu = None;
                self.status = "Every key mark removed".into();
            }
            (_, None) => {}
            (c, Some(key)) => {
                self.mark_on(c, key);
                self.rollx.marks.menu = None;
            }
        }
    }

    fn mark_on(&mut self, c: MarkCmd, key: u8) {
        let name = pitch_name(key);
        match c {
            MarkCmd::Key => {
                let on = !self.rollx.marks.keys.remove(&key);
                if on {
                    self.rollx.marks.keys.insert(key);
                }
                self.status = format!("{name} {}", if on { "marked" } else { "unmarked" });
            }
            MarkCmd::Octaves => {
                // As the Qt menu: when the key is marked, the key leaves in every octave; else it joins.
                let on = !self.rollx.marks.keys.contains(&key);
                for k in built_on(key, &[0]) {
                    if on { self.rollx.marks.keys.insert(k); } else { self.rollx.marks.keys.remove(&k); }
                }
                self.status = format!("{} in every octave {}", &name[..name.len() - name.chars().rev().take_while(|c| c.is_ascii_digit() || *c == '-').count()], if on { "marked" } else { "unmarked" });
            }
            MarkCmd::Scale => match scale(self) {
                Some((n, steps)) => {
                    self.rollx.marks.keys = built_on(key, &steps).collect();
                    self.status = format!("Marked the scale {n} from {name}");
                }
                None => self.status = "No scale is set: choose one in Harmony first".into(),
            },
            MarkCmd::Chord => match chords(self).get(self.rollx.marks.chord) {
                Some((n, steps)) => {
                    self.rollx.marks.keys = built_on(key, steps).collect();
                    self.status = format!("Marked the chord {n} on {name} in every octave");
                }
                None => self.status = "The engine's chords are not read yet (or this is the demo)".into(),
            },
            MarkCmd::SelectOnKey => {
                self.sel_notes = self.pr_notes().iter().filter(|n| n.pitch == key).map(|n| n.id).collect();
                self.pr_active = true;
                self.status = format!("{} note{} on {name} selected", self.sel_notes.len(), if self.sel_notes.len() == 1 { "" } else { "s" });
            }
            _ => {}
        }
    }
}

fn item(t: &Theme, key: &str, text: String, help: &str, enabled: bool, c: MarkCmd) -> El {
    let r = row().key(format!("km-{key}")).role("menuitem").focusable(true).h(24.0).px(6.0).radius(4.0).center_y().label(text.clone()).help(help.to_string())
        .child(label(text, T_BODY, if enabled { t.text } else { t.text_faint }));
    if enabled { on_cmd(r.cursor(Cursor::Pointer).hover(t.control_hover), Command::Roll(RollCmd::Marks(c))) } else { r.disabled(true) }
}

/// The keyboard's menu, over the window.
pub fn layer(root: El, s: &App, t: &Theme) -> El {
    let Some((key, [x, y])) = s.rollx.marks.menu else { return root };
    let name = pitch_name(key);
    let marked = s.rollx.marks.keys.contains(&key);
    let sc = scale(s);
    let ch = chords(s);
    let chord = ch.get(s.rollx.marks.chord).map(|c| c.0.clone());
    let [ww, wh] = s.rollx.window;
    let (mw, mh) = (270.0, 232.0);
    let (x, y) = (x.min((ww - mw - 4.0).max(0.0)), y.min((wh - mh - 4.0).max(0.0)));
    let step = |k: &str, txt: &str, by: i32| on_cmd(row().key(format!("km-chord-{k}")).role("button").focusable(true).cursor(Cursor::Pointer).w(22.0).h(22.0).center().radius(4.0).hover(t.control_hover)
        .label(format!("{txt} chord")).child(label(if by < 0 { "<" } else { ">" }, T_BODY, t.text)), Command::Roll(RollCmd::Marks(MarkCmd::ChordStep(by))));
    let menu = col().key("key-menu").role("menu").label(format!("Key markers for {name}")).absolute(x, y).w(mw).padding(4.0).gap(1.0).radius(6.0).fill(t.panel).border(1.0, t.line)
        .modal(true, |s: &mut App| s.rollx.marks.menu = None).focus_group()
        .child(section(t, &format!("Key {name}")).px(6.0).py(2.0))
        .child(item(t, "key", format!("{} {name}", if marked { "Unmark" } else { "Mark" }), "Mark or unmark this key: its row is shaded", true, MarkCmd::Key))
        .child(item(t, "octaves", format!("{} it in every octave", if marked { "Unmark" } else { "Mark" }), "Mark or unmark the same key in every octave", true, MarkCmd::Octaves))
        .child(item(t, "scale", sc.as_ref().map_or("Mark the scale (none is set)".to_string(), |(n, _)| format!("Mark the scale {n} from {name}")), "Mark the keys of the scale context, built on this key", sc.is_some(), MarkCmd::Scale))
        .child(row().center_y().gap(2.0)
            .child(item(t, "chord", chord.as_ref().map_or("Mark a chord (needs the engine)".to_string(), |n| format!("Mark the chord {n}")), "Mark the keys of the chosen chord, built on this key, in every octave", chord.is_some(), MarkCmd::Chord).grow(1.0))
            .children(chord.is_some().then(|| step("prev", "Previous", -1))).children(chord.is_some().then(|| step("next", "Next", 1))))
        .child(item(t, "clear", "Unmark all".into(), "Remove every key mark", !s.rollx.marks.keys.is_empty(), MarkCmd::Clear))
        .child(item(t, "select", format!("Select all notes on {name}"), "Select every note of the open clip on this key", true, MarkCmd::SelectOnKey));
    root.child(menu)
}
