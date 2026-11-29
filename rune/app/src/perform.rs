//! W8: Perform Mode (the Qt app's `PerformView`), shown in the Launcher tab: one large button per
//! scene (keys 1-9 launch, Up/Down select, Enter launches the selected one), STOP ALL (Escape), the
//! setlist's previous and next song (Page Up / Page Down), the playing and next scene, play and stop
//! (Space, the transport's own key), the play position, tempo down and up one BPM, and Learn MIDI
//! (`session.bind_learn`: the engine's answer is shown; Rune opens no MIDI port). Everything is the
//! engine's: `session.get_state`, `session.follow_get_state` (the playing scene), `session.setlist`
//! and the transport, read while the view is shown; launches and stops are not journalled.

use rune::{El, Key, KeyEvent, col, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::state::*;
use crate::theme::*;
use crate::tools::{ToolAsk, ToolKey};
use crate::tools_ui::TCmd;
use crate::ui::{button, label, on_do};

fn ask(s: &mut App, cmd: &'static str, args: Value) {
    s.run(Command::Tools(TCmd::Ask(ToolAsk::Do { cmd, args, refresh: vec![ToolKey::Session, ToolKey::Follow, ToolKey::Setlist] }, None)));
}

fn scenes(v: &Value) -> Vec<String> {
    let n = v["grid"]["scenes"].as_u64().unwrap_or(0) as usize;
    (0..n).map(|i| v["scenes"].as_array().and_then(|a| a.iter().find(|x| x["scene"].as_u64() == Some(i as u64))).and_then(|x| x["name"].as_str()).filter(|x| !x.is_empty()).map_or(format!("Scene {}", i + 1), String::from)).collect()
}

fn big(t: &Theme, key: String, name: String, text: String, f: impl Fn(&mut App) + 'static) -> El {
    on_do(button(t).key(key).h(44.0).px(14.0).label(name.clone()).help(name).child(label(text, T_STRONG, t.text)), f)
}

fn launch(s: &mut App, sc: usize) {
    s.tools.follow.perform_sel = sc;
    ask(s, "session.launch_scene", json!({"scene": sc}));
}

fn song(s: &mut App, to: &'static str) {
    ask(s, "session.setlist_go", json!({"to": to}));
}

/// The Perform view (the Launcher tab while Perform Mode is on).
pub fn view(s: &App, t: &Theme, v: &Value) -> El {
    let tv = s.engine.tools();
    let names = scenes(v);
    let active = tv.and_then(|x| x.get(&ToolKey::Follow)).and_then(|f| f["active_scene"].as_i64()).filter(|a| *a >= 0).map(|a| a as usize);
    let next = active.map_or(0, |a| a + 1).min(names.len().saturating_sub(1));
    let sl = tv.and_then(|x| x.get(&ToolKey::Setlist)).cloned().unwrap_or_default();
    let items = sl["items"].as_array().cloned().unwrap_or_default();
    let song_line = if items.is_empty() { "No setlist (Launcher grid > Setlist...)".to_string() } else { format!("Song {} of {}", sl["index"].as_i64().unwrap_or(-1) + 1, items.len()) };
    let pos = s.position();
    let playing = s.playing();
    let mut grid = row().key("perform-scenes").gap(6.0).flex_wrap().role("group").label("Scenes");
    for (i, n) in names.iter().enumerate().take(64) {
        let sel = s.tools.follow.perform_sel == i;
        let what = format!("Launch {n}{}{}", if active == Some(i) { ", playing" } else { "" }, if sel { ", selected" } else { "" });
        let mut b = on_do(button(t).key(format!("perform-scene-{i}")).w(150.0).h(64.0).label(what.clone()).help(format!("{what} (key {})", i + 1)).child(label(n.clone(), T_STRONG, t.text)), move |s| launch(s, i));
        if active == Some(i) {
            b = b.fill(t.accent.alpha(0.4));
        }
        if sel {
            b = b.border(2.0, t.select);
        }
        grid = grid.child(b);
    }
    col().key("perform").role("region").label("Perform mode").grow(1.0).min_h(0.0).w_full().padding(12.0).gap(10.0).scroll(rune::ScrollSpec { stick_bottom: false })
        .child(row().gap(8.0).center_y().flex_wrap()
            .child(big(t, "perform-stop-all".into(), "Stop every playing clip (Escape)".into(), "STOP ALL".into(), |s| ask(s, "session.stop_all", json!({}))))
            .child(big(t, "perform-prev-song".into(), "Open the setlist's previous song (Page Up)".into(), "Previous song".into(), |s| song(s, "previous")))
            .child(label(song_line, T_STRONG, t.text).key("perform-song"))
            .child(big(t, "perform-next-song".into(), "Open the setlist's next song (Page Down)".into(), "Next song".into(), |s| song(s, "next"))))
        .child(row().gap(10.0).center_y().flex_wrap()
            .child(label(format!("Playing: {}", active.and_then(|a| names.get(a)).map_or("nothing", |x| x.as_str())), T_STRONG, t.text).key("perform-playing"))
            .child(label(names.get(next).map_or("Next: no scenes".to_string(), |x| format!("Next: {x}")), T_BODY, t.text_dim))
            .child(big(t, "perform-play".into(), "Start or stop the transport (Space)".into(), if playing { "Stop".into() } else { "Play".into() }, |s| s.run(Command::TogglePlay)))
            .child(label(format!("Bar {} · Beat {}", pos / crate::model::BAR + 1, (pos % crate::model::BAR) / crate::model::TPB + 1), T_BODY, t.text))
            .child(big(t, "perform-tempo-down".into(), "Tempo down one BPM".into(), "-".into(), |s| { let b = s.project.tempo - 1.0; s.run(Command::SetTempo(b)) }))
            .child(label(format!("{} BPM", s.project.tempo.round()), T_STRONG, t.text).key("perform-tempo"))
            .child(big(t, "perform-tempo-up".into(), "Tempo up one BPM".into(), "+".into(), |s| { let b = s.project.tempo + 1.0; s.run(Command::SetTempo(b)) }))
            .child(big(t, "perform-learn".into(), "Learn MIDI: bind the selected scene to the next controller note".into(), "Learn MIDI".into(), |s| { let sc = s.tools.follow.perform_sel; ask(s, "session.bind_learn", json!({"action": "scene", "scene": sc})) })))
        .child(grid)
        .child(big(t, "perform-leave".into(), "Leave Perform Mode (the launcher grid again)".into(), "Leave Perform Mode".into(), |s| s.run(Command::Tools(TCmd::Perform))))
}

impl App {
    pub fn toggle_perform(&mut self) {
        self.tools.follow.perform = !self.tools.follow.perform;
        if self.tools.follow.perform {
            self.show_dock = true;
            self.dock_tab = DockTab::W4(crate::tools_ui::Panel::Launcher);
        }
        self.status = if self.tools.follow.perform { "Perform Mode: 1-9 launch scenes, Up/Down select, Enter launches, Escape stops all, Page Up/Down change song".into() } else { "Perform Mode off".into() };
    }

    /// Perform Mode's keys while its view is shown: true when one was taken.
    pub fn perform_key(&mut self, ev: &KeyEvent) -> bool {
        if !self.tools.follow.perform || !self.show_dock || self.w4_panel() != Some(crate::tools_ui::Panel::Launcher) || ev.mods.cmd || ev.mods.ctrl {
            return false;
        }
        let n = self.engine.tools().and_then(|v| v.get(&ToolKey::Session)).map_or(0, |v| v["grid"]["scenes"].as_u64().unwrap_or(0) as usize);
        match &ev.key {
            Key::Text(c) if c.len() == 1 && ("1"..="9").contains(&c.as_str()) => {
                let sc = c.parse::<usize>().unwrap_or(1) - 1;
                if sc < n { launch(self, sc) } else { self.status = format!("There is no scene {}", sc + 1) }
            }
            Key::Up => self.tools.follow.perform_sel = self.tools.follow.perform_sel.saturating_sub(1),
            Key::Down => self.tools.follow.perform_sel = (self.tools.follow.perform_sel + 1).min(n.saturating_sub(1)),
            Key::Enter => { let sc = self.tools.follow.perform_sel; launch(self, sc) }
            Key::Escape => ask(self, "session.stop_all", json!({})),
            Key::PageDown => song(self, "next"),
            Key::PageUp => song(self, "previous"),
            _ => return false,
        }
        true
    }
}
