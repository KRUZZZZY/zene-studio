//! Keyboard accessibility items Q050-516 left open (wave 2, W6).
//!
//! **Shift+arrow fine steps on faders and pans.** Rune gives a focused slider its plain arrows
//! (`on_step`: 1 dB a step on a fader, 5 on a pan) and hands Shift-modified keys to the app, where
//! Shift+Left/Right would nudge the selection instead. So while a mixer fader or pan has focus,
//! Shift+arrows are its fine steps here: 0.1 dB on a fader, 1 (of 100) on a pan, each one edit
//! through the command layer (an engine undo step that the engine merges as it merges fader moves).
//! Page Up/Down and Home/End stay Rune's (10 steps, the ends).
//!
//! **Enter presses the focused control.** Rune follows AppKit: Space presses a focused button and
//! Return goes to the window's default button or the app. Keyboard users of a DAW expect Return to
//! press what has focus (Windows, the web), so Return with no modifier on a focused control (not a
//! text field, list row or link, which take it themselves, and not a fader, pan or the ruler) is
//! delivered as Space to that control. If nothing takes it, the Space is dropped (it never starts
//! playback). With nothing focused, Return keeps its menu meaning (add the browser item).

use std::cell::Cell;

use rune::{Key, KeyEvent, Mods, Tx};

use crate::command::Command;
use crate::state::App;

thread_local! {
    /// A Space this module sent for a Return, not yet taken by a control.
    static SENT_SPACE: Cell<bool> = const { Cell::new(false) };
}

/// Return on a focused control: sent on as Space. True when the key was taken.
pub fn enter_presses(ev: &KeyEvent, tx: &mut Tx) -> bool {
    let Some(f) = tx.focused() else { return false };
    if ev.key != Key::Enter || ev.mods != Mods::default() || crate::ui::space_plays_on(Some(f)) {
        return false;
    }
    SENT_SPACE.with(|c| c.set(true));
    tx.send_key(KeyEvent { key: Key::Text(" ".into()), mods: Mods::default() });
    true
}

/// The Space sent for a Return reached the app: no control took it, so it does nothing.
pub fn swallow_sent_space(ev: &KeyEvent) -> bool {
    ev.key == Key::Text(" ".into()) && SENT_SPACE.with(|c| c.replace(false))
}

/// Once a frame: a sent Space was delivered (taken or dropped) by now.
pub fn frame() {
    SENT_SPACE.with(|c| c.set(false));
}

/// The fine step of a focused fader or pan (`focused` is the focused element's key). True when it
/// was one and the key was taken.
pub fn fine_step(s: &mut App, focused: Option<&str>, ev: &KeyEvent) -> bool {
    if !ev.mods.shift || ev.mods.cmd || ev.mods.alt {
        return false;
    }
    let dir: f32 = match ev.key {
        Key::Right | Key::Up => 1.0,
        Key::Left | Key::Down => -1.0,
        _ => return false,
    };
    let Some(k) = focused else { return false };
    let id = |p: &str| k.strip_prefix(p).and_then(|r| r.parse::<u32>().ok());
    if let Some(t) = id("fader-") {
        let Some(db) = s.project.track(t).map(|x| x.volume_db) else { return false };
        let next = ((db.max(-60.0) + dir * 0.1) * 10.0).round() / 10.0;
        s.run(Command::SetVolume(t, next.clamp(-60.0, 6.0)));
        return true;
    }
    if let Some(t) = id("pan-") {
        let Some(p) = s.project.track(t).map(|x| x.pan) else { return false };
        s.run(Command::SetPan(t, ((p + dir * 0.01) * 100.0).round().clamp(-100.0, 100.0) / 100.0));
        return true;
    }
    false
}
