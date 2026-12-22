//! The frame: menu bar, transport, the three regions, the help line, and the overlays
//! (menus, command palette, drag ghost). Also the small widget helpers every region uses.

use rune::{Cursor, Cx, El, Icon, Key, KeyEvent, Tx, col, el, icon, row, text, text_input};

use crate::command::{ACTIONS, Action, Command, menu_title};
use crate::demo;
use crate::icons;
use crate::model::*;
use crate::state::*;
use crate::theme::*;
use crate::{browser, dock, inspector, timeline};

pub const MENU_H: f32 = 28.0;
pub const TRANSPORT_H: f32 = 46.0;
pub const STATUS_H: f32 = 24.0;

pub fn th(s: &App, cx: &Cx<App>) -> Theme {
    // W6: Rune's theme choice (high contrast is a third table), else the system's appearance.
    s.theme_now(cx.system_dark())
}

// ---- widgets ---------------------------------------------------------------------------

/// Show `what` in the help line while the pointer is over `e`. Moves a live value only.
pub fn hint(e: El, s: &App, what: &'static str) -> El {
    let live = s.live.hint.clone();
    e.on_hover_change_any(move |on, tx| {
        live.set(if on { what } else { IDLE_HINT });
        tx.live_only();
    })
}

/// Run `f` on press. A pointer press hands the keyboard back to the window, so Space keeps
/// meaning play; a keyboard press (Space or Enter on the focused control) keeps focus.
pub fn on_do(e: El, f: impl Fn(&mut App) + 'static) -> El {
    e.on_press_tx(move |s: &mut App, tx: &mut Tx| {
        f(s);
        if !tx.by_keys() {
            tx.blur();
        }
    })
}

pub fn on_cmd(e: El, c: Command) -> El {
    on_do(e, move |s| s.run(c.clone()))
}

pub fn label(s: impl Into<String>, style: rune::TextStyle, c: rune::Color) -> El {
    text(s).font(style).color(c)
}

pub fn button(t: &Theme) -> El {
    row().center().gap(6.0).h(TARGET + 2.0).px(8.0).radius(5.0).fill(t.control).hover(t.control_hover)
        .role("button").focusable(true).cursor(Cursor::Pointer)
}

pub fn icon_button(t: &Theme, ic: &'static Icon, name: &str) -> El {
    button(t).w(28.0).px(0.0).label(name).help(name).child(icon(ic, 16.0).color(t.text))
}

/// A two-state button. On: filled, with the state also carried by `checked` for assistive
/// tech and by the caller's text; off: an outline.
pub fn toggle(t: &Theme, on: bool, on_color: rune::Color) -> El {
    let e = row().center().gap(5.0).h(TARGET).px(7.0).radius(5.0).role("button").checked(on).focusable(true).cursor(Cursor::Pointer);
    if on { e.fill(on_color) } else { e.border(1.0, t.line).hover(t.control_hover) }
}

/// "M" or "S": a letter that inverts when on.
pub fn letter_toggle(t: &Theme, letter: &str, on: bool, on_color: rune::Color, name: &str) -> El {
    toggle(t, on, on_color).w(TARGET).px(0.0).label(name).help(name)
        .child(label(letter, T_SECTION, if on { t.on_accent } else { t.text_dim }))
}

pub fn section(t: &Theme, title: &str) -> El {
    label(title.to_uppercase(), T_SECTION, t.text_faint)
}

/// Label, minus, value, plus: a single-pointer alternative to every drag.
pub fn stepper(t: &Theme, name: &str, value: String, dec: Command, inc: Command) -> El {
    let b = |ic: &'static Icon, what: String, c: Command| {
        let key = format!("step-{}", what.to_lowercase().replace(' ', "-"));
        on_cmd(button(t).key(key).w(TARGET).h(TARGET).px(0.0).label(what.clone()).help(what).child(icon(ic, 13.0).color(t.text)), c)
    };
    row().center_y().gap(4.0).h(TARGET + 2.0)
        .child(label(name, T_LABEL, t.text_dim).w(62.0))
        .child(b(&icons::MINUS, format!("{name} down"), dec))
        .child(row().center().grow(1.0).h(TARGET).radius(4.0).fill(t.bg).border(1.0, t.line).child(label(value, T_NUM, t.text)))
        .child(b(&icons::PLUS, format!("{name} up"), inc))
}

/// A pattern from the art library under a translucent track colour.
pub fn cover(s: &App, t: &Theme, pattern: usize, color: usize, w: f32, h: f32, r: f32) -> El {
    let mut e = el().size(w, h).radius(r).clip_rounded(r).fill(t.track_wash(color, 0.5));
    if let Some(img) = s.art.pattern(pattern) {
        e = e.child(el().absolute(0.0, (h - w) / 2.0).size(w, w).pixels(img.pixels()));
    }
    e.child(el().absolute(0.0, 0.0).size(w, h).fill(t.track(color).alpha(if t.dark { 0.7 } else { 0.6 })))
}

// ---- the frame -------------------------------------------------------------------------

pub fn view(s: &App, cx: &mut Cx<App>) -> El {
    let t = th(s, cx);
    // W6: the interface size chosen in Preferences > Appearance (a page zoom of the whole window).
    cx.zoom(s.prefs.rune.text_size);
    cx.focus_ring(2.0, 1.0, t.accent);
    let mut mid = row().grow(1.0).min_h(0.0).w_full();
    if s.show_browser {
        mid = mid.child(browser::view(s, &t));
    }
    let mut center = col().grow(1.0).min_w(0.0).h_full().min_h(0.0);
    // W10: the Mix and Edit views give the centre to the dock's panel.
    if !crate::w10::dock_fills(s) {
        center = center.child(timeline::view(s, &t));
    }
    if s.show_dock {
        center = center.child(dock::view(s, &t));
    }
    mid = mid.child(center);
    if s.show_inspector {
        mid = mid.child(inspector::view(s, &t));
    }
    let mut root = col().key("app-root").w_full().h_full().fill(t.bg).on_key(focused_transport_key)
        .child(menu_bar(s, &t)).child(transport(s, &t)).child(mid).child(status(s, &t));
    if let Some(m) = s.menu {
        root = root.child(scrim(None)).child(dropdown(s, &t, m, cx));
    }
    if let Some(d) = &s.item_drag {
        root = root.child(drag_ghost(s, &t, d));
    }
    if let Some(p) = &s.palette {
        root = root.child(scrim(Some(t.scrim))).child(palette(s, &t, p));
    }
    if let Some(p) = &s.exit_prompt {
        // Modal: the scrim takes presses without closing anything; only a choice ends it.
        root = root.child(el().key("exit-scrim").pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0)).hit().fill(t.scrim)).child(exit_dialog(s, &t, p));
    }
    let root = crate::export_ui::layer(root, s, &t);
    let root = crate::prefs_ui::layer(root, s, &t);
    let root = crate::previews::layer(root, s, &t);
    let root = crate::crossfade::layer(root, s, &t);
    let root = crate::file_ui::layer(root, s, &t);
    // W14: the root follows the pointer for the tool menu; the roll keyboard's key-marker menu.
    let root = crate::key_marks::layer(crate::roll_tools_ui::track_pointer(root), s, &t);
    crate::w10_ui::layer(root, s, &t)
}

/// Transport keys while a control other than a text field has focus (S5 defect 4: Space did not
/// start playback while a mixer control had focus, because Rune gives Space to the focused
/// control). Text fields never reach this handler: Rune keeps their keys. Space on a focused
/// button still presses it (the platform convention); on a slider or the ruler, which have no
/// press of their own, it plays or stops.
fn focused_transport_key(s: &mut App, ev: &KeyEvent, tx: &mut Tx) -> bool {
    // A menu, the palette or a dialog owns the keyboard while it is open.
    if s.menu.is_some() || s.palette.is_some() || s.file_dialog.is_some() || s.export.dialog.is_some() || s.exit_prompt.is_some() || s.prefs.open.is_some() || s.arr.xfade.is_some() {
        return false;
    }
    let Some(a) = s.prefs.keys().action_for(ev) else { return false };
    if !is_transport_key(&a.command) || (a.command == Command::TogglePlay && !space_plays_on(tx.focused())) {
        return false;
    }
    s.menu = None;
    s.run(a.command.clone());
    true
}

pub fn is_transport_key(c: &Command) -> bool {
    matches!(c, Command::TogglePlay | Command::Rewind | Command::ToggleLoop | Command::ToggleMetronome | Command::SeekBars(_))
}

/// Focused elements that take Space as play/stop: the ones with no press of their own.
pub const SPACE_PLAYS_ON: &[&str] = &["fader-", "pan-", "ruler"];

pub fn space_plays_on(focused: Option<&str>) -> bool {
    focused.is_none_or(|k| SPACE_PLAYS_ON.iter().any(|p| k.starts_with(p)))
}

/// A typed numeric entry: shows the value while not edited; Enter applies it through `submit`
/// (which validates and says why a value was refused, keeping the text); Escape puts the value back.
pub fn entry(t: &Theme, key: &str, name: &str, w: f32, edit: &rune::TextEdit, field: fn(&mut App) -> &mut rune::TextEdit, submit: fn(&mut App, String) -> bool) -> El {
    let input = text_input(edit, T_READOUT).key(key.to_string()).single_line().w(w - 12.0).color(t.text).caret(t.accent, t.accent.alpha(0.3)).label(name.to_string())
        .on_edit(field)
        .on_submit(move |s: &mut App, tx: &mut Tx| {
            let text = field(s).text.clone();
            if submit(s, text) {
                field(s).focused = false;
                tx.blur();
            }
        })
        .on_input_key(move |s: &mut App, ev: &KeyEvent, tx: &mut Tx| {
            if ev.key == Key::Escape {
                field(s).focused = false;
                s.sync_fields();
                tx.blur();
                return true;
            }
            false
        });
    row().center().w(w).h(22.0).px(6.0).radius(4.0).fill(t.bg).border(1.0, t.line).focus_within_ring(2.0, 0.0, t.accent).child(input)
}

fn submit_tempo(s: &mut App, text: String) -> bool {
    match s.engine.tempo_rule().parse(&text) {
        Ok(v) => {
            s.run(Command::SetTempo(v));
            true
        }
        Err(e) => {
            s.status = e;
            false
        }
    }
}

/// Everything under an overlay: a press here closes it.
fn scrim(fill: Option<rune::Color>) -> El {
    let e = el().key("scrim").pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0)).hit().focusable(false).a11y_hidden()
        .on_press(|s: &mut App| s.run(Command::CloseOverlays));
    match fill {
        Some(c) => e.fill(c),
        None => e,
    }
}

pub const MENUS: [(MenuId, &str); 15] = [(MenuId::File, "menu-file"), (MenuId::Edit, "menu-edit"), (MenuId::Clip, "menu-clip"), (MenuId::Track, "menu-track"), (MenuId::Navigate, "menu-navigate"), (MenuId::Range, "menu-range"), (MenuId::Notes, "menu-notes"), (MenuId::Launcher, "menu-launcher"), (MenuId::Record, "menu-record"), (MenuId::Tools, "menu-tools"), (MenuId::View, "menu-view"), (MenuId::Transport, "menu-transport"), (MenuId::Engine, "menu-engine"), (MenuId::Window, "menu-window"), (MenuId::Help, "menu-help")];

fn menu_bar(s: &App, t: &Theme) -> El {
    let mut bar = row().center_y().w_full().h(MENU_H).px(8.0).gap(2.0).fill(t.bar).border_sides([0.0, 0.0, 1.0, 0.0], t.line)
        .child(row().key("brand").center_y().gap(6.0).mr(8.0).label("Zene Studio, Rune prototype").help("Zene Studio: Rune UI prototype (simulated playback)")
            .child(icon(&crate::brand::SONGBIRD, 18.0).color(t.accent))
            .child(label("Zene", T_STRONG, t.text)));
    // Fourteen menus and the panel buttons do not fit a narrow window (or a large interface size):
    // the menus scroll sideways in their strip (a focused menu is scrolled into view, as the dock's
    // tabs are) and the panel buttons are icons with their names as accessible names and tooltips.
    let mut strip = row().key("menu-strip").center_y().gap(2.0).scroll_x().shrink().min_w(0.0);
    for (m, key) in MENUS {
        let open = s.menu == Some(m);
        // A width from the title, not from measured text: eleven menus no longer drift across scales.
        let b = row().key(key).center().h(22.0).w((menu_title(m).chars().count() as f32 * 7.6 + 16.0).ceil()).radius(4.0).role("button").expanded(open).focusable(true).cursor(Cursor::Pointer)
            .hover(t.control_hover).child(label(menu_title(m), T_BODY, t.text));
        strip = strip.child(on_cmd(if open { b.fill(t.control) } else { b }, Command::OpenMenu(m)));
    }
    bar = bar.child(strip);
    // The project's file and its saved state in words (Q050-512): never colour alone.
    let title = s.file_title().unwrap_or_else(|| s.project.name.clone());
    bar = bar.child(row().grow(1.0).min_w(0.0).center().child(label(title.clone(), T_LABEL, t.text_dim).truncate().key("project-title").label(title)));
    let panel = |ic: &'static Icon, name: &str, on: bool, c: Command, what: &'static str| {
        let b = toggle(t, on, t.control).h(22.0).w(28.0).px(0.0).label(name)
            .child(icon(ic, 14.0).color(if on { t.text } else { t.text_faint }));
        let b = if on { b.border(1.0, t.text_dim) } else { b };
        hint(on_cmd(b, c), s, what)
    };
    bar.child(panel(&icons::PANEL_LEFT, "Browser", s.show_browser, Command::ToggleBrowser, "Show or hide the browser (B)"))
        .child(panel(&icons::SLIDERS_VERTICAL, "Mixer", s.show_dock && s.dock_tab == DockTab::Mixer, Command::ShowMixer, "Show the mixer in the dock (X)"))
        .child(panel(&icons::PIANO, "Piano Roll", s.show_dock && s.dock_tab == DockTab::PianoRoll, Command::ShowPianoRoll, "Show the piano roll in the dock (P)"))
        .child(panel(&icons::PANEL_RIGHT, "Inspector", s.show_inspector, Command::ToggleInspector, "Show or hide the inspector (I)"))
}

fn readout(t: &Theme, live: &rune::LiveText, placeholder: &str, w: f32, caption: &str) -> El {
    col().center().w(w).h(34.0).radius(5.0).fill(t.bg).border(1.0, t.line)
        .child(text(placeholder).live_text(live).font(T_READOUT).color(t.text))
        .child(label(caption, T_SMALL, t.text_faint))
}

fn transport(s: &App, t: &Theme) -> El {
    let playing = s.playing();
    let play = button(t).key("play").w(84.0).h(32.0).label(if playing { "Stop" } else { "Play" })
        .child(icon(if playing { &icons::SQUARE } else { &icons::PLAY }, 16.0).color(if playing { t.on_accent } else { t.text }))
        .child(label(if playing { "Stop" } else { "Play" }, T_STRONG, if playing { t.on_accent } else { t.text }));
    let play = if playing { play.fill(t.accent).hover(t.accent) } else { play };
    let rule = s.engine.tempo_rule();
    let tempo = row().center_y().gap(4.0)
        .child(on_cmd(icon_button(t, &icons::MINUS, "Tempo down 1 BPM").key("tempo-down").w(TARGET).h(TARGET), Command::NudgeTempo(-1.0)))
        .child(col().center().w(64.0).h(34.0).gap(1.0)
            .child(entry(t, "tempo", "Tempo, beats per minute", 64.0, &s.tempo_edit, |s| &mut s.tempo_edit, submit_tempo))
            .child(label(if rule.whole { "whole bpm" } else { "bpm" }, T_SMALL, t.text_faint)))
        .child(on_cmd(icon_button(t, &icons::PLUS, "Tempo up 1 BPM").key("tempo-up").w(TARGET).h(TARGET), Command::NudgeTempo(1.0)));
    let tempo_help = if rule.whole {
        "Tempo in WHOLE beats per minute: the engine stores whole BPM only. Type a value and press Enter; - and + step by 1"
    } else {
        "Tempo in beats per minute (0.1 steps). Type a value and press Enter; - and + step by 1"
    };
    // Loop and metronome: the state is written out, not left to colour.
    let (loop_text, loop_on) = match s.project.loop_region {
        Some(l) if l.enabled => ("Loop on".to_string(), true),
        Some(_) => ("Loop off".to_string(), false),
        None => ("No loop".to_string(), false),
    };
    let looper = hint(on_cmd(toggle(t, loop_on, t.accent).key("loop").h(30.0).w(80.0).label(loop_text.clone()).disabled(s.project.loop_region.is_none())
        .child(icon(&icons::REPEAT, 15.0).color(if loop_on { t.on_accent } else { t.text_faint }))
        .child(label(loop_text, T_LABEL, if loop_on { t.on_accent } else { t.text_dim })), Command::ToggleLoop),
        s, if s.project.loop_region.is_some() { "Loop on or off (L). Drag the ruler's top strip to set the region; type it in the inspector" } else { crate::command::NO_LOOP });
    let metro = s.engine.snapshot().metronome;
    let metro_text = match metro { Some(true) => "Click on", Some(false) => "Click off", None => "Click ?" };
    let metro_btn = hint(on_cmd(toggle(t, metro == Some(true), t.accent).key("metronome").h(30.0).w(84.0).label(metro_text)
        .child(icon(&icons::METRONOME, 15.0).color(if metro == Some(true) { t.on_accent } else { t.text_faint }))
        .child(label(metro_text, T_LABEL, if metro == Some(true) { t.on_accent } else { t.text_dim })), Command::ToggleMetronome),
        s, if metro.is_some() { "Metronome click on or off (K)" } else { "Metronome on or off (K). The engine reports the click's state only when it is switched, so it shows ? until then" });
    // Snap: the state is written out ("Snap 1/4" or "Snap off"), not left to colour.
    let snap_text = if s.snap_on { format!("Snap {}", s.snap.label()) } else { "Snap off".to_string() };
    let snap = row().center_y().gap(2.0)
        .child(hint(on_cmd(toggle(t, s.snap_on, t.control).key("snap").h(30.0).w(104.0).label(snap_text.clone())
            .child(icon(&icons::MAGNET, 15.0).color(if s.snap_on { t.accent } else { t.text_faint }))
            .child(label(snap_text, T_LABEL, if s.snap_on { t.text } else { t.text_faint })), Command::ToggleSnap),
            s, "Snap to grid (G). Hold Alt while dragging to bypass it once"))
        .child(hint(on_cmd(button(t).key("snap-menu").w(22.0).h(30.0).px(0.0).label("Grid size").expanded(s.menu == Some(MenuId::Snap))
            .child(icon(&icons::CHEVRON_DOWN, 14.0).color(t.text_dim)), Command::OpenMenu(MenuId::Snap)), s, "Choose the grid size"));
    let undo_name = history_name(s, false);
    let redo_name = history_name(s, true);
    let hist = |ic: &'static Icon, name: String, live: bool, c: Command, key: &str| {
        let b = icon_button(t, ic, &name).key(key).h(30.0).disabled(!live);
        if live { on_cmd(b, c) } else { b.opacity(0.4) }
    };
    // The controls scroll sideways in their strip when the window (or a large interface size) is
    // narrower than they are; a focused control is scrolled into view. The search stays at the right.
    let strip = row().key("transport-strip").center_y().h_full().gap(8.0).scroll_x().shrink().min_w(0.0)
        .child(crate::w10_ui::header_buttons(s, t))
        .child(hint(on_cmd(icon_button(t, &icons::SKIP_BACK, "Return to start").key("rewind").h(32.0), Command::Rewind), s, "Return to bar 1 (Home)"))
        .child(hint(on_cmd(play, Command::TogglePlay), s, if s.engine.link_status().is_some() { "Play or stop the engine's transport (Space). The engine decides the audio device" } else { "Play or stop simulated playback (Space). No audio is produced" }))
        .children(crate::record_ui::record_button(s, &t))
        .child(readout(t, &s.live.position, "000.0.000", 104.0, "bar . beat . tick"))
        .child(readout(t, &s.live.clock, "00:00.0", 76.0, "min : sec"))
        .children(crate::w10_ui::rec_left(s, t))
        .child(hint(tempo, s, tempo_help))
        .child(col().center().w(40.0).h(34.0).child(label(crate::arrange_lane::metre(s), T_READOUT, t.text_dim)).child(label("time", T_SMALL, t.text_faint)))
        .child(looper)
        .child(metro_btn)
        .child(snap)
        .child(row().gap(4.0)
            .child(hist(&icons::UNDO_2, undo_name, available(s, &Command::Undo), Command::Undo, "undo"))
            .child(hist(&icons::REDO_2, redo_name, available(s, &Command::Redo), Command::Redo, "redo")));
    row().center_y().w_full().h(TRANSPORT_H).px(10.0).gap(8.0).fill(t.bar).border_sides([0.0, 0.0, 1.0, 0.0], t.line)
        .child(strip)
        .child(el().grow(1.0))
        .child(hint(on_cmd(button(t).key("search-commands").min_w(36.0).h(30.0).border(1.0, t.line).fill(t.bg).shrink()
            .child(icon(&icons::SEARCH, 14.0).color(t.text_dim))
            .child(label("Search commands", T_LABEL, t.text_dim).truncate().shrink())
            .child(label(palette_chord(), T_NUM_SMALL, t.text_faint)).shortcut_hint(palette_chord()), Command::OpenPalette), s, "Find any command by name and see where it lives, with its menu and shortcut"))
}

/// The command palette's shortcut as this platform writes it (Ctrl+K, or Cmd+K on macOS).
pub fn palette_chord() -> String {
    crate::command::action("help.commands").and_then(|a| a.chord).map_or(String::new(), |c| c.label())
}

fn status(s: &App, t: &Theme) -> El {
    row().key("status-bar").center_y().w_full().h(STATUS_H).px(10.0).gap(10.0).fill(t.bar).border_sides([1.0, 0.0, 0.0, 0.0], t.line)
        .child(icon(&icons::INFO, 13.0).color(t.text_faint))
        .child(text(IDLE_HINT).live_text(&s.live.hint).font(T_LABEL).color(t.text_dim).w(560.0).h(16.0).shrink().min_w(0.0))
        .child(row().grow(1.0).min_w(0.0).justify_end().child(label(s.status.clone(), T_LABEL, t.text).key("status").truncate()))
        .child(crate::indicators::view(s, t))
        .children(crate::w10_ui::task_indicator(s, t))
        .child(engine_chip(s, t))
}

/// The engine chip at the right of the status bar: the simulation's label, or the engine link's
/// status (its full sentence is the tooltip and the accessible description).
fn engine_chip(s: &App, t: &Theme) -> El {
    let chip = row().key("engine-status").center_y().gap(5.0).h(18.0).px(6.0).radius(4.0).border(1.0, t.line);
    match s.engine.link_status() {
        None => chip.help(s.engine.describe()).child(icon(&icons::VOLUME_X, 13.0).color(t.text_dim)).child(label(s.engine.label(), T_SMALL, t.text_dim)),
        Some(st) => {
            let (ic, color): (&'static Icon, rune::Color) = match st.severity() {
                zene_link::status::Severity::Ok => (&icons::PLUG, t.text_dim),
                zene_link::status::Severity::Busy => (&icons::TIMER, t.solo),
                zene_link::status::Severity::Problem => (&icons::CABLE, t.mute),
            };
            let chip = if st.severity() == zene_link::status::Severity::Problem { chip.border(1.0, t.mute) } else { chip };
            let help = match s.engine.link_detail() {
                Some(d) => format!("{} {d}.", st.sentence()),
                None => st.sentence(),
            };
            chip.help(help.clone()).label(help).child(icon(ic, 13.0).color(color)).child(label(st.label(), T_SMALL, color))
        }
    }
}

/// The Undo or Redo button's name: the engine's next step when an engine keeps the history.
fn history_name(s: &App, redo: bool) -> String {
    let what = if redo { "Redo" } else { "Undo" };
    match s.engine.history() {
        Some(h) => match (redo, &h.undo_blocked) {
            (false, Some(why)) => why.clone(),
            _ => match if redo { (&h.redo_label, h.can_redo) } else { (&h.undo_label, h.can_undo) } {
                (Some(l), true) => format!("{what}: {l}"),
                (None, true) => format!("{what}: the engine's last step"),
                _ => format!("Nothing to {} in the engine", what.to_lowercase()),
            },
        },
        None => match if redo { s.redo.last() } else { s.undo.last() } {
            Some(u) => format!("{what}: {}", u.1),
            None => format!("Nothing to {}", what.to_lowercase()),
        },
    }
}

/// The question before closing with unsaved changes in an engine this window started.
fn exit_dialog(s: &App, t: &Theme, p: &ExitPrompt) -> El {
    let what = match (&p.file, p.known) {
        (Some(f), true) => format!("The project {} has changes that are not saved.", f.display()),
        (None, true) => "This project has never been saved and has changes.".to_string(),
        (_, false) => "The engine could not be asked whether the project has unsaved changes, so Zene assumes it has.".to_string(),
    };
    let after = "The engine keeps no autosave: Discard loses these changes for good.";
    let choice = |key: &str, name: &str, c: Command, primary: bool| {
        let b = button(t).key(key).h(32.0).px(14.0).label(name);
        let b = if primary { b.fill(t.accent).child(label(name, T_STRONG, t.on_accent)) } else { b.border(1.0, t.line).child(label(name, T_STRONG, t.text)) };
        on_cmd(b, c)
    };
    let mut buttons = row().gap(8.0).justify_end().w_full();
    if p.file.is_some() || !p.known {
        buttons = buttons.child(choice("exit-save", "Save and close", Command::ExitSave, true));
    }
    buttons = buttons.child(choice("exit-discard", "Discard changes and close", Command::ExitDiscard, false))
        .child(choice("exit-cancel", "Cancel", Command::ExitCancel, p.file.is_none() && p.known));
    let mut body = col().w(520.0).padding(16.0).gap(10.0).radius(9.0).fill(t.panel).border(1.0, t.line)
        .shadow(10.0, 30.0, rune::Color::BLACK.alpha(0.4)).role("dialog").label("Unsaved changes")
        .modal(false, |s: &mut App| s.run(Command::ExitCancel))
        .child(row().center_y().gap(8.0).child(icon(&icons::SAVE, 18.0).color(t.accent)).child(label("Close Zene with unsaved changes?", T_STRONG, t.text)))
        .child(text(what).font(T_BODY).color(t.text).w_full().wrap())
        .child(text(after).font(T_BODY).color(t.text_dim).w_full().wrap());
    if p.file.is_none() && p.known {
        // Never saved: Save As names the file here (Q050-512).
        let input = text_input(&s.exit_path, T_BODY).key("exit-path").single_line().grow(1.0).color(t.text).caret(t.accent, t.accent.alpha(0.3)).label("Save as path")
            .placeholder("Full path of the file to save to, e.g. ~/Music/song.mmpz", t.text_faint)
            .on_edit(|s: &mut App| &mut s.exit_path)
            .on_submit(|s: &mut App, _tx: &mut Tx| s.exit_save_as());
        body = body.child(text("Save As needs a file name: type where to save it, then Save As and close.").font(T_SMALL).color(t.text_dim).w_full().wrap())
            .child(row().center_y().h(32.0).px(8.0).radius(5.0).fill(t.bg).border(1.0, t.line).focus_within_ring(2.0, 0.0, t.accent).child(input));
        buttons = row().gap(8.0).justify_end().w_full()
            .child(choice("exit-cancel", "Cancel", Command::ExitCancel, false))
            .child(choice("exit-discard", "Discard changes and close", Command::ExitDiscard, false))
            .child(on_do(button(t).key("exit-save-as").h(32.0).px(14.0).label("Save As and close").fill(t.accent).child(label("Save As and close", T_STRONG, t.on_accent)), |s| s.exit_save_as()));
    }
    if let Some(problem) = &p.problem {
        body = body.child(text(problem.clone()).font(T_BODY).color(t.mute).w_full().wrap().key("exit-problem"));
    }
    row().key("exit-dialog").pin(Some(0.0), Some(140.0), Some(0.0), None).justify_center().child(body.child(buttons))
}

// ---- menus -----------------------------------------------------------------------------

/// Whether a command's state is on, for the ones that are toggles.
fn checked(s: &App, c: &Command) -> Option<bool> {
    Some(match c {
        Command::ToggleSnap => s.snap_on,
        Command::ToggleLoop => s.project.loop_region.is_some_and(|l| l.enabled),
        Command::ToggleMetronome => s.engine.snapshot().metronome == Some(true),
        Command::SetSnap(g) => s.snap == *g,
        Command::ToggleBrowser => s.show_browser,
        Command::ToggleInspector => s.show_inspector,
        Command::ShowMixer => s.show_dock && s.dock_tab == DockTab::Mixer,
        Command::W10(c) => return crate::w10::checked(s, c),
        Command::Roll(crate::roll_tools::RollCmd::Tool(x)) => s.rollx.tool == *x,
        Command::ShowPianoRoll => s.show_dock && s.dock_tab == DockTab::PianoRoll,
        Command::Tools(crate::tools_ui::TCmd::Show(p)) => s.w4_panel() == Some(*p),
        Command::Tools(crate::tools_ui::TCmd::Lane(l)) => s.tools.lane == *l,
        Command::SetDensity(d) => s.density == *d,
        _ => return None,
    })
}

fn available(s: &App, c: &Command) -> bool {
    let files = s.engine.file_info();
    match c {
        Command::Undo => s.engine.history().map_or(!s.undo.is_empty(), |h| h.can_undo && h.undo_blocked.is_none()),
        Command::Redo => s.engine.history().map_or(!s.redo.is_empty(), |h| h.can_redo),
        Command::NewProject | Command::OpenProject | Command::SaveAs => files.is_some(),
        // W5: the File question's own controls, live only while it asks for a path.
        Command::Proj(crate::proj::ProjCmd::Version(_)) => matches!(s.file_dialog.as_ref().map(|d| &d.kind), Some(crate::project_file::DialogKind::SaveAs { .. })),
        Command::Proj(crate::proj::ProjCmd::Menu("menu.dialog_browse")) => matches!(s.file_dialog.as_ref().map(|d| &d.kind), Some(crate::project_file::DialogKind::Open | crate::project_file::DialogKind::SaveAs { .. })),
        Command::SaveProject => files.as_ref().is_some_and(|f| f.busy.is_none()),
        Command::RevertToSaved => files.as_ref().is_some_and(|f| f.file.is_some() && f.modified && f.busy.is_none()),
        Command::ResetDemo => files.is_none(),
        Command::DuplicateSelection | Command::DeleteSelection | Command::NudgeSelection(_) => s.notes_active() || !s.sel.clips().is_empty(),
        Command::SplitAtPlayhead | Command::ToggleClipMute => !s.sel.clips().is_empty(),
        Command::Transpose(_) | Command::NudgeVelocity(_) | Command::CopyNotes | Command::CutNotes | Command::Quantize | Command::AuditionNote => s.notes_active(),
        Command::PasteNotes => s.notes_active() && !s.note_clipboard.is_empty(),
        Command::InsertNote => s.pr_clip.is_some(),
        Command::NudgeFine(_) | Command::ResizeSelection(_) => s.notes_active() || !s.sel.clips().is_empty(),
        Command::ToggleMute | Command::ToggleSolo => s.focus_track().is_some(),
        Command::AddSelectedItem => s.browse_sel.is_some(),
        Command::ToggleLoop => s.project.loop_region.is_some(),
        Command::EngineReconnect => matches!(s.engine.link_status(), Some(zene_link::Status::Disconnected { .. } | zene_link::Status::Reconnecting { .. })),
        Command::EngineRestart => matches!(s.engine.link_status(), Some(zene_link::Status::EngineExited { restarting: false, .. } | zene_link::Status::StartFailed { .. })),
        _ => true,
    }
}

fn action_title(s: &App, a: &Action) -> String {
    if let Some(h) = s.engine.history() {
        return match &a.command {
            Command::Undo if h.undo_blocked.is_some() => "Undo (stops at the last save)".to_string(),
            Command::Undo => h.undo_label.as_ref().filter(|_| h.can_undo).map_or(a.title.to_string(), |l| format!("Undo {l}")),
            Command::Redo => h.redo_label.as_ref().filter(|_| h.can_redo).map_or(a.title.to_string(), |l| format!("Redo {l}")),
            _ => a.title.to_string(),
        };
    }
    match (&a.command, s.undo.last(), s.redo.last()) {
        (Command::Undo, Some(u), _) => format!("Undo {}", u.1),
        (Command::Redo, _, Some(r)) => format!("Redo {}", r.1),
        _ => a.title.to_string(),
    }
}

fn menu_row(s: &App, t: &Theme, a: &'static Action) -> El {
    let live = available(s, &a.command);
    let tick = match checked(s, &a.command) {
        Some(true) => icon(&icons::CHECK, 13.0).color(t.text),
        _ => el().size(13.0, 13.0),
    };
    let c = if live { t.text } else { t.text_faint };
    let role = match (&a.command, checked(s, &a.command)) {
        (Command::SetSnap(_) | Command::SetDensity(_), Some(_)) => "menuitemradio",
        (_, Some(_)) => "menuitemcheckbox",
        _ => "menuitem",
    };
    let mut r = row().key(format!("mi-{}", a.id)).center_y().gap(8.0).h(26.0).px(8.0).radius(4.0).role(role).disabled(!live)
        .child(tick).child(label(action_title(s, a), T_BODY, c).grow(1.0));
    if let Some(ch) = s.prefs.keys().chord(a) {
        r = r.child(label(ch.label(), T_NUM_SMALL, t.text_faint)).shortcut_hint(ch.label());
    }
    if let Some(on) = checked(s, &a.command) {
        r = r.checked(on);
    }
    if !live {
        return r;
    }
    let cmd = a.command.clone();
    hint(r.hover(t.control_hover).focusable(true).cursor(Cursor::Pointer), s, a.help).on_press_tx(move |s: &mut App, tx: &mut Tx| {
        s.menu = None;
        s.run(cmd.clone());
        tx.blur();
    })
}

fn dropdown(s: &App, t: &Theme, m: MenuId, cx: &Cx<App>) -> El {
    let key = MENUS.iter().find(|(id, _)| *id == m).map_or("snap-menu", |(_, k)| *k);
    let at = cx.layout(key).unwrap_or([60.0, 0.0, 40.0, MENU_H]);
    let mw = if m == MenuId::Snap { 190.0 } else { 300.0 };
    // Under its button, but never past the window's right edge (the menus scroll in their strip).
    let right = cx.layout("app-root").map_or(1000.0, |r| (r[2] - mw - 4.0).max(0.0));
    let mut list = col().key("menu").absolute(at[0].min(right), at[1] + at[3] + 3.0).w(mw).padding(4.0).radius(7.0)
        .fill(t.panel).border(1.0, t.line).shadow(6.0, 18.0, rune::Color::BLACK.alpha(0.35)).role("menu").label(menu_title(m))
        .modal(true, |s: &mut App| s.menu = None).focus_return(key).focus_group();
    // A menu longer than the window below the bar scrolls inside it (integration, wave 2): it never
    // runs past the bottom at a large interface size.
    if let Some(root) = cx.layout("app-root") {
        let room = (root[3] - (at[1] + at[3] + 3.0) - 8.0).max(80.0);
        list = list.max_h(room).scroll(rune::ScrollSpec { stick_bottom: false });
    }
    for a in ACTIONS.iter().filter(|a| a.menu == m) {
        if a.divider {
            list = list.child(el().h(1.0).my(4.0).fill(t.line));
        }
        list = list.child(menu_row(s, t, a));
    }
    if m == MenuId::Edit {
        if let Some(h) = s.engine.history() {
            // The engine's bound and what it dropped, said plainly (docs/UNDO-BOUNDS.md: 100 steps).
            let mut info = col().key("history-info").px(8.0).py(4.0).gap(2.0).child(label(h.summary(), T_SMALL, t.text_dim).w(284.0).wrap());
            if let Some(why) = &h.undo_blocked {
                info = info.child(label(why.clone(), T_SMALL, t.text_dim).w(284.0).wrap());
            }
            list = list.child(info);
        }
        list = list.child(label("GRID SIZE", T_SECTION, t.text_faint).px(8.0).pt(6.0).pb(2.0));
        for a in ACTIONS.iter().filter(|a| a.menu == MenuId::Snap) {
            list = list.child(menu_row(s, t, a));
        }
    }
    list
}

// ---- command palette -------------------------------------------------------------------

pub fn palette_matches(query: &str) -> Vec<&'static Action> {
    let words: Vec<String> = query.split_whitespace().map(|w| w.to_lowercase()).collect();
    ACTIONS.iter().filter(|a| {
        let hay = format!("{} {} {} {}", a.title, menu_title(a.menu), a.id, a.help).to_lowercase();
        words.iter().all(|w| hay.contains(w))
    }).collect()
}

/// Rows the palette shows: up to nine, the menu actions first, then engine commands (W1).
pub const PALETTE_ROWS: usize = 9;

/// The engine commands the palette shows after `actions` menu actions.
fn palette_engine_rows(s: &App, query: &str, actions: usize) -> Vec<String> {
    crate::surface_ui::palette_engine(s, query, PALETTE_ROWS.saturating_sub(actions.min(PALETTE_ROWS)))
}

pub fn palette_key(s: &mut App, ev: &KeyEvent, _tx: &mut Tx) -> bool {
    let Some(p) = &s.palette else { return false };
    let found = palette_matches(&p.query.text);
    let engine = palette_engine_rows(s, &p.query.text, found.len());
    let total = found.len().min(PALETTE_ROWS) + engine.len();
    let Some(p) = &mut s.palette else { return false };
    match ev.key {
        Key::Down if total > 0 => p.picked = (p.picked + 1) % total,
        Key::Up if total > 0 => p.picked = (p.picked + total - 1) % total,
        Key::Escape => s.palette = None,
        Key::Enter => {
            let i = p.picked.min(total.saturating_sub(1));
            let pick = match found.get(i).filter(|_| i < PALETTE_ROWS) {
                Some(a) => Some(a.command.clone()),
                None => engine.get(i - found.len().min(PALETTE_ROWS)).map(|id| Command::Surface(crate::surface_ui::SurfaceCmd::Pick(id.clone()))),
            };
            s.palette = None;
            if let Some(c) = pick {
                s.run(c);
            }
        }
        _ => return false,
    }
    true
}

fn palette(s: &App, t: &Theme, p: &Palette) -> El {
    let found = palette_matches(&p.query.text);
    let engine = palette_engine_rows(s, &p.query.text, found.len());
    let total = found.len().min(PALETTE_ROWS) + engine.len();
    let picked = p.picked.min(total.saturating_sub(1));
    let field = text_input(&p.query, T_BODY).key("palette-query").single_line().grow(1.0).color(t.text).label("Search commands").autofocus()
        .placeholder("Type a command name, e.g. \"mute\" or \"zoom\"", t.text_faint)
        .caret(t.accent, t.accent.alpha(0.3))
        .on_edit(|s: &mut App| match s.palette {
            Some(ref mut p) => &mut p.query,
            None => &mut s.scratch,
        })
        .on_input_change(|s: &mut App, _tx: &mut Tx| {
            if let Some(p) = &mut s.palette {
                p.picked = 0;
            }
        })
        .on_input_key(palette_key);
    let field = match found.get(picked).filter(|_| picked < PALETTE_ROWS) {
        Some(a) => field.active_descendant(format!("pal-{}", a.id)),
        None => match engine.get(picked.wrapping_sub(found.len().min(PALETTE_ROWS))) {
            Some(id) => field.active_descendant(format!("pal-cmd-{id}")),
            None => field,
        },
    };
    let mut list = col().key("palette-list").role("listbox").label("Matching commands").gap(1.0);
    for (i, a) in found.iter().take(9).enumerate() {
        let on = i == picked;
        let live = available(s, &a.command);
        let cmd = a.command.clone();
        let mut r = row().key(format!("pal-{}", a.id)).role("option").focus_selected(on).disabled(!live).label(format!("{}, {} > {}{}", action_title(s, a), menu_title(a.menu), a.title, s.prefs.keys().chord(a).map_or(String::new(), |c| format!(", {}", c.label())))).center_y().gap(10.0).h(34.0).px(10.0).radius(5.0).cursor(Cursor::Pointer)
            .child(col().grow(1.0).min_w(0.0)
                .child(label(action_title(s, a), T_STRONG, if live { t.text } else { t.text_faint }))
                .child(label(format!("{} > {}", menu_title(a.menu), a.title), T_SMALL, t.text_faint)));
        if let Some(ch) = s.prefs.keys().chord(a) {
            r = r.child(row().center().h(20.0).px(6.0).radius(4.0).border(1.0, t.line).child(label(ch.label(), T_NUM_SMALL, t.text_dim)));
        }
        r = if on { r.fill(t.control).border(1.0, t.accent) } else { r.hover(t.control_hover) };
        list = list.child(r.on_press(move |s: &mut App| {
            s.palette = None;
            s.run(cmd.clone());
        }));
    }
    let shown = found.len().min(PALETTE_ROWS);
    for (j, id) in engine.iter().enumerate() {
        list = list.child(crate::surface_ui::palette_row(s, t, id, shown + j == picked));
    }
    if found.is_empty() && engine.is_empty() {
        list = list.child(label("No command matches. Try a shorter word.", T_BODY, t.text_dim).padding(10.0));
    }
    if let Some(note) = crate::surface_ui::palette_note(s) {
        list = list.child(label(note, T_SMALL, t.text_faint).px(10.0).key("palette-engine-note"));
    }
    // Bounded by the window (integration, wave 2): in a short window or at a large interface size the
    // list of matches scrolls inside the palette instead of spilling past the bottom.
    col().key("palette").pin(Some(0.0), Some(96.0f32.min(24.0 + 72.0 * (s.prefs.rune.text_size <= 1.1) as i32 as f32)), Some(0.0), Some(16.0)).center_y().child(
        col().w(520.0).shrink().min_h(0.0).padding(8.0).gap(6.0).radius(9.0).fill(t.panel).border(1.0, t.line).shadow(10.0, 30.0, rune::Color::BLACK.alpha(0.4)).role("dialog").label("Search commands")
            .modal(true, |s: &mut App| s.palette = None)
            .child(row().center_y().gap(8.0).h(36.0).px(10.0).radius(6.0).fill(t.bg).border(1.0, t.line)
                .child(icon(&icons::SEARCH, 15.0).color(t.text_dim)).child(field))
            .child(list.shrink().min_h(0.0).scroll(rune::ScrollSpec { stick_bottom: false }))
            .child(label("Up/Down to choose, Enter to run, Esc to close. Each row shows the command's menu and key.", T_SMALL, t.text_faint).px(4.0)),
    )
}

// ---- drag ghost ------------------------------------------------------------------------

fn drag_ghost(s: &App, t: &Theme, d: &ItemDrag) -> El {
    if d.lib {
        return crate::browser_engine::drag_ghost(s, t, d);
    }
    let it = &demo::LIBRARY[d.item];
    let midi = it.kind == demo::ItemKind::Midi;
    let (ic, msg, ok): (&'static Icon, String, bool) = match d.target {
        Some(DropTarget { track: Some(id), tick, .. }) => (&icons::CORNER_DOWN_LEFT, format!("Drop on {} at {}", s.project.track(id).map_or("track", |t| t.name.as_str()), bar_beat(tick)), true),
        Some(DropTarget { track: None, tick, .. }) => (&icons::PLUS, format!("Drop for a new track at {}", bar_beat(tick)), true),
        None if d.x >= s.lanes_rect[0] && d.y >= s.lanes_rect[1] => (&icons::X, if midi { "MIDI goes on instrument tracks".into() } else { "Audio goes on audio tracks".into() }, false),
        None => (&icons::ARROW_RIGHT, "Drag onto a track".into(), false),
    };
    col().key("drag-ghost").absolute(d.x + 14.0, d.y + 12.0).inert().padding(7.0).gap(3.0).radius(6.0)
        .fill(t.panel).border(1.0, if ok { t.accent } else { t.line }).shadow(4.0, 12.0, rune::Color::BLACK.alpha(0.35))
        .child(label(it.name, T_STRONG, t.text))
        .child(row().center_y().gap(5.0).child(icon(ic, 12.0).color(if ok { t.accent } else { t.text_dim })).child(label(msg, T_SMALL, t.text_dim)))
}

/// Length in bars, for lists ("4 bars", "1 beat").
pub fn item_len(beats: usize) -> String {
    length_text(beats as i64 * TPB)
}
