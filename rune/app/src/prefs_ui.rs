//! The Preferences window (wave 2, W6): a modal dialog over the window (focus kept inside it,
//! Escape closes it and focus goes back to where it was), a sidebar of pages and the page. The
//! engine-backed pages are `prefs_engine_ui.rs`; Rune's own (shortcuts, appearance, layouts,
//! accessibility) are here.

use rune::{El, Key, KeyEvent, Tx, col, el, row, text, text_input};

use crate::command::{ACTIONS, Command, menu_title};
use crate::desk_ui::{btn, chip, note};
use crate::prefs::*;
use crate::prefs_cmd::PrefsCmd;
use crate::state::App;
use crate::theme::*;
use crate::ui::{label, section};

pub fn cmd(c: PrefsCmd) -> Command {
    Command::Prefs(c)
}

/// A one-line text field bound to one of the window's fields; Enter runs `submit`.
pub fn field(t: &Theme, key: &str, name: &str, edit: &rune::TextEdit, w: Option<f32>, which: fn(&mut App) -> &mut rune::TextEdit, submit: Option<PrefsCmd>) -> El {
    let input = text_input(edit, T_BODY).key(key.to_string()).single_line().grow(1.0).color(t.text).caret(t.accent, t.accent.alpha(0.3)).label(name.to_string())
        .on_edit(which)
        .on_submit(move |s: &mut App, _tx: &mut Tx| {
            if let Some(c) = &submit {
                s.run(cmd(c.clone()));
            }
        })
        .on_input_key(|s: &mut App, ev: &KeyEvent, _tx: &mut Tx| {
            if ev.key == Key::Escape {
                crate::prefs_cmd::escape(s);
                return true;
            }
            false
        });
    let r = row().center_y().h(30.0).px(8.0).radius(5.0).fill(t.bg).border(1.0, t.line).focus_within_ring(2.0, 0.0, t.accent).child(input);
    match w {
        Some(w) => r.w(w),
        None => r.grow(1.0),
    }
}

pub fn line(t: &Theme, name: &str, body: El) -> El {
    row().center_y().gap(8.0).w_full().child(label(name, T_LABEL, t.text_dim).w(150.0)).child(body)
}

pub fn group(t: &Theme, key: &str, title: &str) -> El {
    col().key(key.to_string()).role("group").label(title.to_string()).w_full().gap(6.0).padding(10.0).radius(6.0).border(1.0, t.line).child(section(t, title))
}

/// The window over everything else, while it is open.
pub fn layer(root: El, s: &App, t: &Theme) -> El {
    let Some(page) = s.prefs.open else { return root };
    root.child(el().key("prefs-scrim").pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0)).hit().fill(t.scrim)).child(dialog(s, t, page))
}

fn sidebar(t: &Theme, page: Page) -> El {
    let mut c = col().key("prefs-pages").role("radiogroup").label("Preferences pages").w(190.0).h_full().gap(4.0).padding(8.0).fill(t.bar);
    for (p, id, title) in PAGES {
        c = c.child(chip(t, format!("chip-prefs-{id}"), title, format!("{title} page"), *p == page, cmd(PrefsCmd::Open(*p))).w_full());
    }
    c
}

fn dialog(s: &App, t: &Theme, page: Page) -> El {
    let body = match page {
        Page::Shortcuts => shortcuts(s, t),
        Page::Appearance => appearance(s, t),
        Page::Layouts => layouts(s, t),
        Page::Access => access(s, t),
        p => crate::prefs_engine_ui::page(s, t, p),
    };
    let head = row().center_y().gap(8.0).w_full()
        .child(label(format!("Preferences: {}", page.title()), T_STRONG, t.text).grow(1.0))
        .child(btn(t, "prefs-close".into(), "Close", "Close Preferences (Escape)".into(), cmd(PrefsCmd::Close)));
    let said = text(s.prefs.said.clone()).font(T_SMALL).color(t.text_dim).w_full().wrap().key("prefs-said");
    col().key("prefs-dialog").pin(Some(40.0), Some(28.0), Some(40.0), Some(28.0)).padding(14.0).gap(8.0).radius(9.0).fill(t.panel).border(1.0, t.line)
        .shadow(10.0, 30.0, rune::Color::BLACK.alpha(0.4)).role("dialog").label("Preferences")
        .modal(false, crate::prefs_cmd::escape)
        .child(head).child(said)
        .child(row().grow(1.0).min_h(0.0).w_full().gap(10.0).child(sidebar(t, page))
            .child(col().key(format!("prefs-page-{}", page.id())).role("region").label(page.title()).grow(1.0).min_w(0.0).h_full().gap(10.0).scroll(rune::ScrollSpec { stick_bottom: false }).child(body)))
}

/// Rune's key map: every action with its key, Change (press the new key), No Key, Default; a
/// clash asks Replace or Cancel; Reset All; export and import a key map file.
fn shortcuts(s: &App, t: &Theme) -> El {
    let k = s.prefs.keys();
    let mut top = group(t, "prefs-keys-tools", "Rune's key map")
        .child(note(t, if crate::keys_engine::on(s) { "The engine keeps these keys: each change is one undo step, and an agent or another program can make one too. A key already in use asks before it is taken." } else { "The keys are kept in Rune's settings file and work at once. A key already in use asks before it is taken." }))
        .child(line(t, "Find", field(t, "prefs-keys-filter", "Find an action or a key", &s.prefs.shortcuts, None, |s| &mut s.prefs.shortcuts, None)))
        .child(line(t, "Key map file", row().gap(6.0).grow(1.0).child(field(t, "prefs-keys-path", "Key map file path", &s.prefs.path, None, |s| &mut s.prefs.path, None))
            .child(btn(t, "prefs-keys-export".into(), "Export", "Export the key map to the file".into(), cmd(PrefsCmd::KeysExport)))
            .child(btn(t, "prefs-keys-import".into(), "Import", "Import a key map from the file (checked whole first)".into(), cmd(PrefsCmd::KeysImport)))
            .child(btn(t, "prefs-keys-reset-all".into(), "Reset All", "Put every key back to its default".into(), cmd(PrefsCmd::ResetKeys)))));
    if crate::keys_engine::on(s) && !s.prefs.rune.keys.overrides.is_empty() {
        top = top.child(row().key("prefs-keys-own").role("note").gap(6.0).center_y().w_full()
            .child(label(format!("{} key(s) changed earlier are still in Rune's settings file only.", s.prefs.rune.keys.overrides.len()), T_BODY, t.text).grow(1.0).wrap())
            .child(btn(t, "prefs-keys-move".into(), "Move Into the Engine", "Put the keys of Rune's settings file into the engine's key map (one undo step)".into(), cmd(PrefsCmd::KeysMove))));
    }
    if let Some(cl) = s.prefs.clash {
        let other = crate::command::action(cl.other).map_or(cl.other, |a| a.title);
        top = top.child(row().key("prefs-clash").role("alert").gap(6.0).center_y().w_full()
            .child(label(format!("{} is {other}'s key.", cl.chord.label()), T_BODY, t.text).grow(1.0))
            .child(btn(t, "prefs-clash-replace".into(), "Replace", format!("Give {} to this action; {other} is left without a key", cl.chord.label()), cmd(PrefsCmd::ClashReplace)))
            .child(btn(t, "prefs-clash-cancel".into(), "Cancel", "Keep both as they are".into(), cmd(PrefsCmd::ClashCancel))));
    }
    let q = s.prefs.shortcuts.text.trim().to_lowercase();
    let mut list = col().key("prefs-keys-list").role("list").label("Actions and their keys").w_full().gap(2.0);
    for a in ACTIONS {
        let chord = k.chord(a).map(|c| c.label());
        let hay = format!("{} {} {}", a.title, menu_title(a.menu), chord.clone().unwrap_or_default()).to_lowercase();
        if !q.is_empty() && !hay.contains(&q) {
            continue;
        }
        let unused = s.prefs.unused_keys.iter().find(|u| u.0 == a.id).map(|u| format!("{}: not a key this window can bind", u.1));
        let shown = if s.prefs.capture == Some(a.id) { "press a key...".to_string() } else { chord.clone().or(unused).unwrap_or_else(|| "no key".into()) };
        let changed = if k.is_changed(a.id) { " (changed)" } else { "" };
        list = list.child(row().key(format!("prefs-key-{}", a.id)).role("listitem").label(format!("{}, {}: {shown}{changed}", a.title, menu_title(a.menu))).center_y().gap(6.0).w_full().h(TARGET + 2.0)
            .child(label(format!("{} > {}", menu_title(a.menu), a.title), T_LABEL, t.text).grow(1.0).min_w(0.0).truncate())
            .child(label(format!("{shown}{changed}"), T_NUM_SMALL, if changed.is_empty() { t.text_dim } else { t.accent }).w(150.0))
            .child(btn(t, format!("prefs-key-change-{}", a.id), "Change", format!("Change the key of {}", a.title), cmd(PrefsCmd::Capture(a.id))))
            .child(btn(t, format!("prefs-key-none-{}", a.id), "No Key", format!("Leave {} without a key", a.title), cmd(PrefsCmd::Bind(a.id, None))))
            .child(btn(t, format!("prefs-key-default-{}", a.id), "Default", format!("Put {}'s key back to {}", a.title, a.chord.map_or("none".into(), |c| c.label())), cmd(PrefsCmd::ResetKey(a.id)))));
    }
    col().w_full().gap(10.0).child(top).child(list)
}

fn appearance(s: &App, t: &Theme) -> El {
    let r = &s.prefs.rune;
    let mut themes = row().gap(6.0).role("radiogroup").label("Theme");
    for (c, id, name) in THEMES {
        themes = themes.child(chip(t, format!("chip-prefs-theme-{id}"), name, format!("Theme: {name}"), r.theme == *c, cmd(PrefsCmd::Theme(*c))));
    }
    let mut sizes = row().gap(6.0).role("radiogroup").label("Interface size");
    for z in TEXT_SIZES {
        let p = format!("{}%", (z * 100.0).round());
        sizes = sizes.child(chip(t, format!("chip-prefs-size-{}", (z * 100.0).round()), &p, format!("Interface size {p}"), (r.text_size - z).abs() < 1e-3, cmd(PrefsCmd::TextSize(*z))));
    }
    col().w_full().gap(10.0)
        .child(group(t, "prefs-theme", "Theme").child(themes)
            .child(note(t, "High contrast: white on black with a yellow accent; every text and control at 7:1 or more. Rune draws with it at once; the engine's own theme (its Qt window's colours) is not changed.")))
        .child(group(t, "prefs-size", "Interface size").child(sizes)
            .child(note(t, "Scales the whole window: text, controls and the gaps between them. Above 125% the smallest window shows less of each panel; the panels scroll.")))
        .child(group(t, "prefs-focus", "Keyboard focus").child(note(t, "Tab and Shift+Tab reach every control, buttons included; F6 moves between the regions; the focus ring is drawn in the accent colour.")))
}

fn layouts(s: &App, t: &Theme) -> El {
    let r = &s.prefs.rune;
    let mut saved = col().key("prefs-layouts-list").role("list").label("Saved layouts").w_full().gap(2.0);
    if r.layouts.is_empty() {
        saved = saved.child(note(t, "No layouts saved yet."));
    }
    for (n, l) in &r.layouts {
        let what = format!("browser {}, inspector {}, dock {} ({}), {} tracks", on_off(l.browser), on_off(l.inspector), on_off(l.dock), l.tab, l.density);
        saved = saved.child(row().key(format!("prefs-layout-{n}")).role("listitem").label(format!("{n}: {what}")).center_y().gap(6.0).w_full()
            .child(label(n.clone(), T_LABEL, t.text).w(160.0)).child(label(what, T_SMALL, t.text_dim).grow(1.0).min_w(0.0).truncate())
            .child(btn(t, format!("prefs-layout-apply-{n}"), "Apply", format!("Apply layout {n}"), cmd(PrefsCmd::LayoutApply(n.clone()))))
            .child(btn(t, format!("prefs-layout-remove-{n}"), "Remove", format!("Remove layout {n}"), cmd(PrefsCmd::LayoutRemove(n.clone())))));
    }
    let project = match s.layout_project() {
        Some(f) => format!("{f}: {}", if r.project_layouts.iter().any(|x| x.0 == f) { "a layout is kept" } else { "no layout kept" }),
        None => "This project has no file yet: save it to keep a layout with it.".into(),
    };
    col().w_full().gap(10.0)
        .child(group(t, "prefs-layout-save", "Save the window's layout")
            .child(line(t, "Name", row().gap(6.0).grow(1.0).child(field(t, "prefs-layout-name", "Layout name", &s.prefs.name, None, |s| &mut s.prefs.name, Some(PrefsCmd::LayoutSave)))
                .child(btn(t, "prefs-layout-save-btn".into(), "Save", "Save the panels shown now under the name".into(), cmd(PrefsCmd::LayoutSave)))))
            .child(note(t, "A layout is which panels show (browser, inspector, the dock and its tab) and the track height. These are kept in Rune's settings file, on this computer; Window > Window Layouts keeps them in the engine.")))
        .child(group(t, "prefs-layouts", "Saved layouts").child(saved))
        .child(group(t, "prefs-layout-project", "This project's layout").child(note(t, project))
            .child(row().gap(6.0)
                .child(btn(t, "prefs-layout-project-save".into(), "Keep for This Project", "Keep the current layout for this project's file".into(), cmd(PrefsCmd::ProjectLayoutSave)))
                .child(btn(t, "prefs-layout-project-apply".into(), "Apply", "Apply the layout kept for this project".into(), cmd(PrefsCmd::ProjectLayoutApply)))
                .child(btn(t, "prefs-layout-project-clear".into(), "Forget", "Forget the layout kept for this project".into(), cmd(PrefsCmd::ProjectLayoutClear)))))
        .child(group(t, "prefs-window", "Window").child(row().gap(6.0)
            .child(btn(t, "prefs-fullscreen".into(), if s.prefs.fullscreen { "Leave Full Screen" } else { "Full Screen" }, "Fill the screen with the window, or leave full screen".into(), cmd(PrefsCmd::FullScreen)))
            .child(btn(t, "prefs-panel-browser".into(), "Browser", format!("Show or hide the browser (shown: {})", on_off(s.show_browser)), Command::ToggleBrowser))
            .child(btn(t, "prefs-panel-inspector".into(), "Inspector", format!("Show or hide the inspector (shown: {})", on_off(s.show_inspector)), Command::ToggleInspector))
            .child(btn(t, "prefs-panel-dock".into(), "Dock", format!("Show or hide the dock (shown: {})", on_off(s.show_dock)), Command::ToggleDock))))
}

fn on_off(b: bool) -> &'static str {
    if b { "on" } else { "off" }
}

fn access(s: &App, t: &Theme) -> El {
    let r = &s.prefs.rune;
    let mut levels = row().gap(6.0).role("radiogroup").label("Announcements");
    for (a, id, name) in ANNOUNCE {
        levels = levels.child(chip(t, format!("chip-prefs-announce-{id}"), name, format!("Announcements: {name}"), s.prefs.announce() == *a, cmd(PrefsCmd::Announce(*a))));
    }
    let mut log = col().key("prefs-announce-log").role("log").label("Announcement log").w_full().gap(2.0);
    if s.prefs.log.is_empty() {
        log = log.child(note(t, "Nothing announced yet."));
    }
    for (i, (words, spoken)) in s.prefs.log.iter().enumerate().rev() {
        log = log.child(label(format!("{words}{}", if *spoken { "" } else { "  (not spoken: the level)" }), T_SMALL, if *spoken { t.text } else { t.text_faint }).key(format!("prefs-log-{i}")));
    }
    let say = crate::command::action("access.say_position").and_then(|a| r.keys.chord(a)).map_or(String::new(), |c| format!(" ({})", c.label()));
    col().w_full().gap(10.0)
        .child(group(t, "prefs-announce", "Announcements").child(levels)
            .child(note(t, "What Rune says through the screen reader: tempo changes and where the play head stops (All), only refusals and failures (Errors only), or nothing (Off). Rune keeps its own level: the engine has no read of its window's level.")))
        .child(group(t, "prefs-say", "Play position on demand").child(row().gap(6.0).center_y()
            .child(btn(t, "prefs-say-position".into(), "Say Position", format!("Say where the play head is now{say}"), cmd(PrefsCmd::SayPosition)))
            .child(note(t, format!("View > Say Play Position{say} says it from anywhere.")))))
        .child(group(t, "prefs-log", "Announcement log").child(log))
}
