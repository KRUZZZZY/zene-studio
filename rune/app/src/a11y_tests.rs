//! Accessibility of the first-session journey (Q050-516), headless: Rune's accessibility tree
//! (roles, names, states, shortcuts, landmarks), keyboard reachability (Tab reaches every control
//! with a visible focus, menus and dialogs are modal with no trap and give focus back), command
//! discoverability (every action has a menu row showing its shortcut and a palette entry),
//! scaling at the minimum window size and contrast of text and focus indicators from the theme
//! tokens. The demo-mode tests run on every platform; the journey on the in-process fake engine
//! (`unix` below) needs the unix-socket link (Windows is Q050-524).
//!
//! These are deterministic checks of what the toolkit exposes. They are NOT a screen-reader
//! session: no Orca, NVDA or VoiceOver was used (see rune/ADOPTION-PACKET.md).

use rune::{Env, Key, KeyEvent, Mods, Runtime};
use serde_json::Value;

use crate::command::{ACTIONS, Command, PRIMARY};
use crate::state::*;
use crate::theme::{contrast, theme};
use crate::ui;

const MIN: (f32, f32) = (1100.0, 640.0);

fn frames(rt: &mut Runtime<App>, n: usize) {
    for _ in 0..n {
        rt.frame(1.0 / 60.0);
    }
}

/// The demo app as the window runs it, with macOS's default keyboard setting (Keyboard
/// navigation off), which is the strictest: Tab reaches buttons only because the app opts in
/// (`tab_visits_controls`, set in `main`).
pub fn demo(size: (f32, f32), scale: f32) -> Runtime<App> {
    let mut rt = Runtime::new(App::new(), ui::view, size, Env { system_dark: true, scale });
    rt.on_key = Some(crate::on_key);
    rt.poll = Some(crate::poll);
    rt.set_full_keyboard_access(false);
    rt.set_tab_visits_controls(true);
    frames(&mut rt, 4);
    rt
}

/// Show the dock with this panel (ShowMixer on a showing mixer would hide the dock).
fn dock(rt: &mut Runtime<App>, tab: DockTab) {
    rt.update(move |s, _| {
        s.show_dock = true;
        s.dock_tab = tab;
    });
    frames(rt, 3);
}

fn press(rt: &mut Runtime<App>, k: Key, mods: Mods) {
    rt.key(KeyEvent { key: k, mods });
    frames(rt, 3);
}

/// The platform's primary modifier (Cmd on macOS, Ctrl elsewhere), never both.
fn primary(rt: &mut Runtime<App>, c: char, shift: bool) {
    let mac = cfg!(target_os = "macos");
    press(rt, Key::Command(c), Mods { cmd: true, ctrl: !mac, logo: mac, shift, ..Mods::default() });
}

pub fn focused(rt: &Runtime<App>) -> Option<String> {
    rt.elements().into_iter().find(|e| e.focused).and_then(|e| e.key)
}

pub fn tree_nodes(rt: &Runtime<App>) -> Vec<Value> {
    fn walk(v: &Value, out: &mut Vec<Value>) {
        if v.get("role").is_some() {
            let mut me = v.clone();
            if let Some(o) = me.as_object_mut() {
                o.remove("children");
            }
            out.push(me);
        }
        if let Some(a) = v.get("children").and_then(Value::as_array) {
            for c in a {
                walk(c, out);
            }
        }
    }
    let mut out = Vec::new();
    walk(&rt.accessibility_json(), &mut out);
    out
}

fn has(v: &Value, field: &str, what: &str) -> bool {
    v[field].as_array().is_some_and(|a| a.iter().any(|x| x == what))
}

/// Every node a person can act on has a role that says what it is, a name, and the state its
/// role carries: toggles their checked state, tabs and options their selection, sliders a value.
pub fn violations(rt: &Runtime<App>, stage: &str) -> Vec<String> {
    let mut out = Vec::new();
    for n in tree_nodes(rt) {
        let role = n["role"].as_str().unwrap_or("");
        let name = n["name"].as_str().unwrap_or("").trim().to_string();
        let acts = ["click", "focus", "increment", "decrement", "set-value"];
        let interactive = acts.iter().any(|a| has(&n, "actions", a));
        let say = |why: &str| format!("{stage}: {why}: role {role}, key {}, name {name:?}", n["key"]);
        if interactive && name.is_empty() {
            out.push(say("no accessible name"));
        }
        if interactive && ["group", "label", "generic-container", "unknown"].contains(&role) {
            out.push(say("acts but its role says nothing"));
        }
        let states = |s: &[&str]| s.iter().any(|x| has(&n, "states", x));
        if ["menu-item-check-box", "menu-item-radio", "check-box", "radio-button"].contains(&role) && !states(&["checked", "unchecked"]) {
            out.push(say("no checked state"));
        }
        if role == "slider" && n.get("range").is_none() && n.get("value").is_none() {
            out.push(say("a slider with no value"));
        }
    }
    out
}

// ---- discoverability ------------------------------------------------------------------------

#[test]
fn every_action_lives_in_a_menu_with_its_shortcut_shown_and_in_the_palette() {
    let mut rt = demo((1366.0, 768.0), 1.0);
    let menus = [MenuId::File, MenuId::Edit, MenuId::Clip, MenuId::Track, MenuId::Navigate, MenuId::Range, MenuId::Notes, MenuId::Launcher, MenuId::Record, MenuId::Tools, MenuId::View, MenuId::Transport, MenuId::Engine, MenuId::Window, MenuId::Help];
    let mut seen = std::collections::BTreeSet::new();
    for m in menus {
        rt.update(move |s, _| s.run(Command::OpenMenu(m)));
        frames(&mut rt, 3);
        let nodes = tree_nodes(&rt);
        for a in ACTIONS.iter().filter(|a| a.menu == m || (m == MenuId::Edit && a.menu == MenuId::Snap)) {
            let key = format!("mi-{}", a.id);
            let node = nodes.iter().find(|n| n["key"] == key.as_str()).unwrap_or_else(|| panic!("{} has no row in the {m:?} menu", a.id));
            assert!(node["role"].as_str().is_some_and(|r| r.starts_with("menu-item")), "{key}: {node}");
            if let Some(ch) = a.chord {
                assert_eq!(node["shortcut"].as_str(), Some(ch.label().as_str()), "{key} tells assistive technology its shortcut");
                let shown = rt.elements().into_iter().any(|e| e.text.as_deref() == Some(ch.label().as_str()));
                assert!(shown, "{key}'s shortcut {} is written in the menu", ch.label());
            }
            seen.insert(a.id);
        }
        press(&mut rt, Key::Escape, Mods::default());
        assert_eq!(rt.state.menu, None, "Escape closes the {m:?} menu");
    }
    assert_eq!(seen.len(), ACTIONS.len(), "every action has a menu row");
    for a in ACTIONS {
        assert!(ui::palette_matches(a.title).iter().any(|x| x.id == a.id), "the palette finds {} by its title", a.id);
        if let Some(ch) = a.chord.filter(|c| c.primary) {
            assert!(ch.label().starts_with(PRIMARY), "{}: {}", a.id, ch.label());
        }
    }
    let expect = if cfg!(target_os = "macos") { "Cmd+K" } else { "Ctrl+K" };
    assert_eq!(ui::palette_chord(), expect, "shortcuts are written as this platform names its primary key");
}

// ---- keyboard reachability ------------------------------------------------------------------

/// Tab from nothing focused: the keys visited until focus comes back to the first one.
fn tab_cycle(rt: &mut Runtime<App>, shift: bool, limit: usize) -> Vec<String> {
    let mut order: Vec<String> = Vec::new();
    for _ in 0..limit {
        press(rt, Key::Tab, Mods { shift, ..Mods::default() });
        let e = rt.elements().into_iter().find(|e| e.focused).expect("Tab always focuses something");
        assert!(e.focus_visible, "keyboard focus on {:?} is drawn (focus-visible)", e.key);
        let v = e.visible;
        assert!(v[2] > 1.0 && v[3] > 1.0, "the focused {:?} is on screen: {v:?}", e.key);
        let k = e.key.clone().unwrap_or_else(|| e.label.clone().unwrap_or_else(|| e.path.clone()));
        if order.first() == Some(&k) {
            return order;
        }
        order.push(k);
    }
    panic!("Tab did not come back to where it started within {limit} presses: {order:?}");
}

/// The focusable controls on screen now, by key (the dock's tabs other than the open one excepted).
fn shown_focusable(rt: &Runtime<App>) -> Vec<String> {
    rt.elements().into_iter().filter(|e| e.focusable && !e.exiting && e.visible[2] > 0.0 && e.visible[3] > 0.0)
        .filter_map(|e| e.key).filter(|k| !k.starts_with("tab-")).collect()
}

#[test]
fn tab_reaches_every_control_with_visible_focus_and_no_trap() {
    for tab in [DockTab::Mixer, DockTab::PianoRoll, DockTab::Record, DockTab::Routing, DockTab::Devices] {
        let mut rt = demo((1366.0, 768.0), 1.0);
        dock(&mut rt, tab);
        let forward = tab_cycle(&mut rt, false, 600);
        // Every control that can take focus and is shown is in the cycle (the dock's tabs are one
        // stop, the open tab: the others are reached by arrows, the_dock_tabs_are_one_stop_moved_by_arrows).
        let reachable = shown_focusable(&rt);
        let missed: Vec<&String> = reachable.iter().filter(|k| !forward.contains(k)).collect();
        assert!(missed.is_empty(), "{tab:?}: Tab never reaches {missed:?}");
        let mut rt2 = demo((1366.0, 768.0), 1.0);
        dock(&mut rt2, tab);
        let back = tab_cycle(&mut rt2, true, 600);
        // The arrangement shows only the track rows on screen and scrolls them in as focus reaches
        // them, so the two directions can meet a row or two more or less; neither misses a control.
        let missed_back: Vec<String> = shown_focusable(&rt2).into_iter().filter(|k| !back.contains(k)).collect();
        assert!(missed_back.is_empty(), "{tab:?}: Shift+Tab never reaches {missed_back:?}");
        for k in ["menu-file", "play", "tempo", "loop", "browser-search", "search-commands"] {
            assert!(forward.iter().any(|x| x == k), "{tab:?}: {k} is a Tab stop");
        }
        // The dock's tabs are one stop (a tablist): the open tab; arrows move between them.
        let tabs: Vec<&String> = forward.iter().filter(|x| x.starts_with("tab-")).collect();
        assert_eq!(tabs.len(), 1, "{tab:?}: {tabs:?}");
    }
}

#[test]
fn the_dock_tabs_are_one_stop_moved_by_arrows() {
    let mut rt = demo((1366.0, 768.0), 1.0);
    dock(&mut rt, DockTab::Mixer);
    rt.update(|_, tx| tx.focus("tab-mixer", true));
    frames(&mut rt, 2);
    press(&mut rt, Key::Right, Mods::default());
    assert_eq!(focused(&rt).as_deref(), Some("tab-piano-roll"), "Right moves along the tabs");
    assert!(rt.state.show_dock && rt.state.dock_tab == DockTab::PianoRoll, "and opens the tab it reaches");
    press(&mut rt, Key::Left, Mods::default());
    assert!(rt.state.show_dock && rt.state.dock_tab == DockTab::Mixer && rt.state.project == crate::demo::project(), "Left goes back; nothing was nudged");
}

#[test]
fn landmarks_let_f6_jump_between_the_regions() {
    let mut rt = demo((1366.0, 768.0), 1.0);
    let marks: Vec<String> = tree_nodes(&rt).into_iter().filter(|n| n["role"] == "region").filter_map(|n| n["name"].as_str().map(String::from)).collect();
    for m in ["Browser", "Arrangement", "Inspector", "Mixer"] {
        assert!(marks.iter().any(|x| x == m), "{m} is a named region: {marks:?}");
    }
    let mut regions = Vec::new();
    for _ in 0..marks.len() {
        press(&mut rt, Key::Function(6), Mods::default());
        regions.push(focused(&rt).expect("F6 focuses the region's first control"));
    }
    regions.dedup();
    assert!(regions.len() >= 4, "F6 visits a control in each region: {regions:?}");
}

#[test]
fn menus_open_from_the_keyboard_move_by_arrows_and_give_focus_back() {
    let mut rt = demo((1366.0, 768.0), 1.0);
    rt.update(|_, tx| tx.focus("menu-view", true));
    frames(&mut rt, 2);
    press(&mut rt, Key::Text(" ".into()), Mods::default());
    assert_eq!(rt.state.menu, Some(MenuId::View), "Space opens the focused menu");
    let first = focused(&rt).unwrap_or_default();
    assert!(first.starts_with("mi-view."), "focus moved into the menu: {first}");
    press(&mut rt, Key::Down, Mods::default());
    let second = focused(&rt).unwrap_or_default();
    assert!(second.starts_with("mi-view.") && second != first, "Down moves to the next item: {first} -> {second}");
    assert!(rt.state.show_browser && rt.state.show_inspector && !rt.state.playing(), "arrow keys in a menu fire no project shortcut");
    for _ in 0..20 {
        if focused(&rt).as_deref() == Some("mi-view.inspector") {
            break;
        }
        press(&mut rt, Key::Down, Mods::default());
    }
    assert_eq!(focused(&rt).as_deref(), Some("mi-view.inspector"));
    press(&mut rt, Key::Text(" ".into()), Mods::default());
    assert!(!rt.state.show_inspector && rt.state.menu.is_none(), "Space ran the item and closed the menu");
    rt.update(|_, tx| tx.focus("menu-edit", true));
    frames(&mut rt, 2);
    press(&mut rt, Key::Text(" ".into()), Mods::default());
    assert_eq!(rt.state.menu, Some(MenuId::Edit));
    press(&mut rt, Key::Tab, Mods::default());
    assert!(focused(&rt).is_some_and(|k| k.starts_with("mi-")), "Tab stays inside the open menu (modal), never behind it");
    press(&mut rt, Key::Escape, Mods::default());
    assert_eq!(rt.state.menu, None);
    assert_eq!(focused(&rt).as_deref(), Some("menu-edit"), "focus returns to the menu's button");
}

#[test]
fn the_palette_is_a_modal_with_a_named_field_and_selectable_options() {
    let mut rt = demo((1366.0, 768.0), 1.0);
    rt.update(|_, tx| tx.focus("search-commands", true));
    frames(&mut rt, 2);
    primary(&mut rt, 'k', false);
    assert!(rt.state.palette.is_some());
    assert_eq!(focused(&rt).as_deref(), Some("palette-query"), "the field has focus as the palette opens");
    for c in "zoom".chars() {
        press(&mut rt, Key::Text(c.to_string()), Mods::default());
    }
    let nodes = tree_nodes(&rt);
    let field = nodes.iter().find(|n| n["key"] == "palette-query").unwrap().clone();
    assert_eq!(field["name"], "Search commands");
    let options: Vec<&Value> = nodes.iter().filter(|n| n["role"] == "list-box-option").collect();
    assert!(!options.is_empty() && options.iter().filter(|o| has(o, "states", "selected")).count() == 1, "one option is selected: {options:?}");
    let sel = options.iter().find(|o| has(o, "states", "selected")).unwrap();
    assert_eq!(field["activeDescendant"], sel["key"], "the field points assistive technology at the selected option");
    assert!(sel["name"].as_str().unwrap_or("").contains("View > "), "an option says where the command lives: {sel}");
    press(&mut rt, Key::Down, Mods::default());
    let after = tree_nodes(&rt).into_iter().find(|n| n["role"] == "list-box-option" && has(n, "states", "selected")).unwrap();
    assert_ne!(after["key"], sel["key"], "Down selects the next option");
    press(&mut rt, Key::Tab, Mods::default());
    assert!(rt.state.palette.is_some() && focused(&rt).as_deref() == Some("palette-query"), "Tab cannot leave for the window behind");
    press(&mut rt, Key::Escape, Mods::default());
    assert!(rt.state.palette.is_none());
    assert_eq!(focused(&rt).as_deref(), Some("search-commands"), "focus returns to what opened it");
    assert!(violations(&rt, "after the palette").is_empty());
}

#[test]
fn the_demo_window_names_every_control_in_every_panel_and_overlay() {
    let mut rt = demo((1366.0, 768.0), 1.0);
    let mut all = violations(&rt, "start");
    let midi = rt.state.project.clips.iter().find(|c| c.is_midi()).map(|c| c.id).unwrap();
    let stages: Vec<(&str, Command)> = vec![
        ("mixer", Command::ShowMixer),
        ("piano roll", Command::OpenPianoRoll(midi)),
        ("record", Command::ShowRecord),
        ("routing", Command::Desk(crate::desk::DeskCmd::Show(false))),
        ("devices", Command::Desk(crate::desk::DeskCmd::Show(true))),
        ("palette", Command::OpenPalette),
        ("file menu", Command::OpenMenu(MenuId::File)),
        ("edit menu", Command::OpenMenu(MenuId::Edit)),
        ("view menu", Command::OpenMenu(MenuId::View)),
        ("snap menu", Command::OpenMenu(MenuId::Snap)),
        ("clip menu", Command::OpenMenu(MenuId::Clip)),
        ("track menu", Command::OpenMenu(MenuId::Track)),
        ("navigate menu", Command::OpenMenu(MenuId::Navigate)),
        ("range menu", Command::OpenMenu(MenuId::Range)),
        ("arrangement panel", Command::Arr(crate::arrange_cmd::ArrCmd::ShowPanel)),
        // W4: the launcher, step grid and harmony tabs (the demo has no engine: each says so) and the launcher menu.
        ("launcher", Command::Tools(crate::tools_ui::TCmd::Show(crate::tools_ui::Panel::Launcher))),
        ("steps", Command::Tools(crate::tools_ui::TCmd::Show(crate::tools_ui::Panel::Steps))),
        ("harmony", Command::Tools(crate::tools_ui::TCmd::Show(crate::tools_ui::Panel::Harmony))),
        ("launcher menu", Command::OpenMenu(MenuId::Launcher)),
        // W7: the take lanes, sample editor and audio tools tabs (the demo has no engine: each says so) and the Record menu.
        ("takes", Command::Tools(crate::tools_ui::TCmd::Show(crate::tools_ui::Panel::Takes))),
        ("sample", Command::Tools(crate::tools_ui::TCmd::Show(crate::tools_ui::Panel::Sample))),
        ("audio", Command::Tools(crate::tools_ui::TCmd::Show(crate::tools_ui::Panel::Audio))),
        ("capture", Command::Tools(crate::tools_ui::TCmd::Show(crate::tools_ui::Panel::Capture))),
        ("record menu", Command::OpenMenu(MenuId::Record)),
        ("record again", Command::ShowRecord),
    ];
    for (stage, c) in stages {
        rt.update(move |s, _| s.run(c));
        frames(&mut rt, 3);
        all.extend(violations(&rt, stage));
        rt.update(|s, _| s.run(Command::CloseOverlays));
        frames(&mut rt, 2);
    }
    let tabs: Vec<Value> = tree_nodes(&rt).into_iter().filter(|n| n["role"] == "tab").collect();
    assert_eq!(tabs.len(), 18, "Mixer, Piano Roll, Record, W3's Routing and Devices, W2's Arrangement, W4's Launcher, Steps and Harmony, W7's Takes, Sample, Audio and Rec Options, W10's Manual and Clock, W16's Lists, Notes and Workspace (W1's five and W10's Track Manager need an engine): {tabs:?}");
    assert_eq!(tabs.iter().filter(|t| has(t, "states", "selected")).count(), 1, "one dock tab is selected (not 'checked'): {tabs:?}");
    let checks: Vec<Value> = tree_nodes(&rt).into_iter().filter(|n| n["key"] == "loop" || n["key"] == "snap").collect();
    assert!(checks.len() == 2 && checks.iter().all(|n| has(n, "states", "checked") || has(n, "states", "unchecked")), "toggle buttons carry their state: {checks:?}");
    assert!(all.is_empty(), "{all:#?}");
}

// ---- scaling and contrast -------------------------------------------------------------------

/// At the minimum window size and at 100%, 150% and 200% display scaling, with each dock panel:
/// no focusable control overlaps another (other than its own row), the window's chrome is wholly
/// inside the window, and the layout (in points) is the same at every scale. This is display
/// scaling; the app has no text-size preference of its own (rune/ADOPTION-PACKET.md).
#[test]
fn scaling_keeps_controls_inside_the_minimum_window_without_overlap() {
    let chrome = ["menu-file", "menu-help", "play", "rewind", "tempo", "loop", "metronome", "snap", "snap-menu", "undo", "redo", "search-commands",
        "browser-search", "tab-mixer", "tab-piano-roll", "tab-record", "tab-routing", "tab-devices", "tab-arrange", "menu-clip", "menu-range", "menu-window", "dock-hide", "engine-status"];
    for tab in [DockTab::Mixer, DockTab::PianoRoll, DockTab::Record, DockTab::Routing, DockTab::Devices, DockTab::Arrange] {
        let mut at_one: Option<Vec<(String, [f32; 4])>> = None;
        for scale in [1.0f32, 1.5, 2.0] {
            let mut rt = demo(MIN, scale);
            dock(&mut rt, tab);
            let els = rt.elements();
            let f: Vec<(usize, &rune::ElementInfo)> = els.iter().enumerate().filter(|(_, e)| e.focusable && !e.exiting && e.visible[2] > 0.0).collect();
            let ancestor = |a: usize, mut b: usize| {
                while let Some(p) = els[b].parent {
                    if p == a {
                        return true;
                    }
                    b = p;
                }
                false
            };
            for (n, (i, a)) in f.iter().enumerate() {
                for (j, b) in &f[n + 1..] {
                    let (x, y) = (a.visible, b.visible);
                    let w = (x[0] + x[2]).min(y[0] + y[2]) - x[0].max(y[0]);
                    let h = (x[1] + x[3]).min(y[1] + y[3]) - x[1].max(y[1]);
                    assert!(w <= 0.5 || h <= 0.5 || ancestor(*i, *j) || ancestor(*j, *i), "{tab:?} at {scale}x: {:?} overlaps {:?} ({w}x{h})", a.key, b.key);
                }
            }
            let mut layout = Vec::new();
            for k in chrome {
                let r = rt.presented(k).unwrap_or_else(|| panic!("{k} missing at {scale}x")).0;
                assert!(r[0] >= -0.5 && r[1] >= -0.5 && r[0] + r[2] <= MIN.0 + 0.5 && r[1] + r[3] <= MIN.1 + 0.5, "{k} leaves the window at {scale}x: {r:?}");
                assert!(r[2] >= 8.0 && r[3] >= 8.0, "{k} is squeezed at {scale}x: {r:?}");
                layout.push((k.to_string(), r));
            }
            match &at_one {
                None => at_one = Some(layout),
                Some(base) => {
                    for ((k, a), (_, b)) in base.iter().zip(&layout) {
                        // Text is measured on the pixel grid, so a fractional scale may move an edge by a pixel or two.
                        assert!(a.iter().zip(b).all(|(p, q)| (p - q).abs() <= 2.0), "{k} moved between 1x and {scale}x: {a:?} vs {b:?}");
                    }
                }
            }
        }
    }
}

/// WCAG 2.x AA, computed from the theme tokens: text 4.5:1 on every surface it sits on, hover
/// included; focus ring and state colours (non-text, SC 1.4.11) 3:1 against what surrounds them.
/// These are the desktop analogue of the web criteria, not a conformance claim.
#[test]
fn text_focus_ring_and_state_colours_meet_contrast_in_both_themes() {
    for dark in [true, false] {
        let t = theme(dark);
        for (name, bg) in [("bg", t.bg), ("panel", t.panel), ("bar", t.bar), ("control", t.control), ("control_hover", t.control_hover)] {
            for (ink, c) in [("text", t.text), ("text_dim", t.text_dim)] {
                let r = contrast(c, bg);
                assert!(r >= 4.5, "{ink} on {name} is {r:.2}:1 (dark={dark})");
            }
            // The focus ring is drawn 1 point outside the control, on the surface around it.
            let r = contrast(t.accent, bg);
            assert!(r >= 3.0, "focus ring (accent) on {name} is {r:.2}:1 (dark={dark})");
        }
        for (name, c) in [("mute", t.mute), ("solo", t.solo), ("meter_hot", t.meter_hot), ("select", t.select)] {
            for (sname, s) in [("bg", t.bg), ("panel", t.panel)] {
                let r = contrast(c, s);
                assert!(r >= 3.0, "{name} on {sname} is {r:.2}:1 (dark={dark})");
            }
        }
    }
}

// ---- the journey on the (fake) engine -------------------------------------------------------

#[cfg(not(unix))]
#[test]
fn a11y_engine_journey_skipped_on_this_platform() {
    eprintln!("SKIPPED: the engine journey's accessibility checks need the unix-socket transport; Windows is Q050-524");
}

#[cfg(unix)]
mod unix {
    use rune::{Key, Mods};
    use zene_link::fake::project::FProject;

    use super::{focused, tree_nodes, violations};
    use crate::arrange_tests::unix::Rig;
    use crate::command::Command;
    use crate::state::*;

    fn rig(p: FProject) -> Rig {
        let mut r = Rig::new(p);
        r.rt.set_full_keyboard_access(false);
        r.rt.set_tab_visits_controls(true);
        r.settle();
        r
    }

    fn key(r: &mut Rig, k: Key) {
        r.key(k, Mods::default());
        r.settle();
    }

    fn typed(r: &mut Rig, s: &str) {
        for c in s.chars() {
            r.rt.key(rune::KeyEvent { key: Key::Text(c.to_string()), mods: Mods::default() });
        }
        r.frames(2);
    }

    /// Tab (at most `limit` times) until `want` has focus.
    fn tab_to(r: &mut Rig, want: impl Fn(&str) -> bool, what: &str, limit: usize) {
        for _ in 0..limit {
            if focused(&r.rt).as_deref().is_some_and(&want) {
                return;
            }
            r.key(Key::Tab, Mods::default());
        }
        panic!("Tab never reached {what} in {limit} presses; focus {:?}", focused(&r.rt));
    }

    fn empty_song() -> FProject {
        let mut p = FProject::with_tracks(&[], 120);
        p.modified = false;
        p
    }

    /// The first session with the keyboard alone (no pointer event, no direct state change): a new
    /// project, an instrument from the browser, a clip and a note in the piano roll, play and stop,
    /// the loop, the mixer and an effect, the Record panel through the palette, Save As, Render.
    /// Each step is checked against what the engine received.
    #[test]
    fn keyboard_only_first_session_journey_on_the_engine() {
        let mut r = rig(empty_song());
        r.ctrl('n', false);
        r.settle();
        assert_eq!(r.fe.count("project.new"), 1, "Ctrl+N started a new project");
        // The browser: Tab to its first row, Enter highlights it, Enter adds it.
        tab_to(&mut r, |k| k.starts_with("lib-"), "a library row", 80);
        let mut added = false;
        for _ in 0..12 {
            key(&mut r, Key::Enter);
            key(&mut r, Key::Enter);
            if r.rt.state.project.tracks.iter().any(|t| t.kind == crate::model::TrackKind::Instrument) {
                added = true;
                break;
            }
            key(&mut r, Key::Down);
        }
        assert!(added, "Enter added an instrument from the library; status {:?}", r.rt.state.status);
        // A MIDI clip and a note: the track row (Enter selects), the piano roll (P), its new-clip button, N.
        let inst = r.rt.state.project.tracks.iter().find(|t| t.kind == crate::model::TrackKind::Instrument).unwrap().id;
        tab_to(&mut r, |k| k == format!("track-{inst}"), "the instrument's track row", 120);
        key(&mut r, Key::Enter);
        assert_eq!(r.rt.state.sel, Selection::Track(inst), "Enter on a track row selects it");
        key(&mut r, Key::Text("p".into()));
        assert_eq!(r.rt.state.dock_tab, DockTab::PianoRoll);
        tab_to(&mut r, |k| k == "pr-new-clip", "the new-clip button", 200);
        key(&mut r, Key::Text(" ".into()));
        assert!(r.rt.state.pr_clip.is_some(), "Space on the button made and opened a clip; status {:?}", r.rt.state.status);
        let notes = r.fe.count("note.add") + r.fe.count("note.add_many");
        key(&mut r, Key::Escape);
        key(&mut r, Key::Text("n".into()));
        assert!(r.fe.count("note.add") + r.fe.count("note.add_many") > notes, "N added a note; status {:?}", r.rt.state.status);
        // Transport and loop.
        key(&mut r, Key::Text(" ".into()));
        assert!(r.fe.count("transport.play") >= 1, "Space played");
        key(&mut r, Key::Text(" ".into()));
        assert!(r.fe.count("transport.stop") >= 1, "Space stopped");
        key(&mut r, Key::Text("l".into()));
        assert!(r.fe.count("transport.loop_set") >= 1, "L switched the loop");
        // The mixer (X) and an effect from the inspector's chain, by Tab and Space.
        key(&mut r, Key::Text("x".into()));
        assert_eq!(r.rt.state.dock_tab, DockTab::Mixer);
        // The mixer strip's name selects its track (the inspector then shows its chains).
        tab_to(&mut r, |k| k == format!("strip-name-{inst}"), "the strip's name", 300);
        key(&mut r, Key::Text(" ".into()));
        assert_eq!(r.rt.state.sel, Selection::Track(inst), "Space on the strip's name selects the track");
        tab_to(&mut r, |k| k.starts_with("fx-add-"), "an effect chain's Add button", 300);
        key(&mut r, Key::Text(" ".into()));
        tab_to(&mut r, |k| k.starts_with("fx-pick-"), "an effect in the picker", 60);
        let loads = r.fe.count("plugin.load");
        key(&mut r, Key::Text(" ".into()));
        assert_eq!(r.fe.count("plugin.load"), loads + 1, "Space inserted the effect; status {:?}", r.rt.state.status);
        // The Record panel through the command palette.
        r.ctrl('k', false);
        typed(&mut r, "recording panel");
        key(&mut r, Key::Enter);
        assert_eq!(r.rt.state.dock_tab, DockTab::Record, "the palette ran View > Recording");
        // Save As: Ctrl+S on a project with no file asks for a path; type it, Enter.
        r.ctrl('s', false);
        r.settle();
        assert_eq!(focused(&r.rt).as_deref(), Some("file-path"), "the dialog's field has focus");
        let path = std::env::temp_dir().join(format!("za11y-{}.mmpz", std::process::id()));
        typed(&mut r, &path.display().to_string());
        key(&mut r, Key::Enter);
        assert!(r.fe.requests().iter().any(|q| q["cmd"] == "project.save"), "Enter saved; status {:?}", r.rt.state.status);
        assert!(r.rt.state.file_dialog.is_none());
        // Render: the question opens with focus inside it; Escape closes it.
        r.ctrl('r', true);
        r.settle();
        assert!(r.rt.state.export.dialog.is_some());
        assert!(focused(&r.rt).is_some_and(|k| k.starts_with("render-")), "focus is in the render question: {:?}", focused(&r.rt));
        key(&mut r, Key::Escape);
        assert!(r.rt.state.export.dialog.is_none(), "Escape closed the render question");
        let _ = std::fs::remove_file(&path);
    }

    /// The accessibility tree at each step of the journey on the engine: every actionable node
    /// has a role, a name and its state; the dialogs are modal (the tree holds only them).
    #[test]
    fn the_journey_on_the_engine_exposes_roles_names_and_states() {
        let mut r = rig(crate::arrange_tests::unix::arrangement());
        let mut all = violations(&r.rt, "start");
        let keys = r.track("Keys").id;
        let clip = r.rt.state.project.clips.iter().find(|c| c.is_midi()).unwrap().id;
        let stages: Vec<(&str, Command)> = vec![
            ("library search", Command::LibSearch("kick".into())),
            ("track selected", Command::SelectTrack(keys)),
            ("piano roll", Command::OpenPianoRoll(clip)),
            ("mixer", Command::ShowMixer),
            ("record", Command::ShowRecord),
        ];
        for (stage, c) in stages {
            r.run(c);
            r.settle();
            all.extend(violations(&r.rt, stage));
        }
        for (stage, open, close) in [
            ("save as", Command::SaveAs, Command::DialogCancel),
            ("open", Command::OpenProject, Command::DialogCancel),
            ("render", Command::Export(crate::export::ExportCmd::Open), Command::Export(crate::export::ExportCmd::CloseDialog)),
        ] {
            r.run(open);
            r.settle();
            all.extend(violations(&r.rt, stage));
            let nodes = tree_nodes(&r.rt);
            assert_eq!(nodes.iter().filter(|n| n["role"] == "dialog").count(), 1, "{stage}: one dialog");
            assert!(nodes.iter().all(|n| n["key"] != "play"), "{stage}: behind a modal dialog the tree holds only the dialog");
            r.run(close);
            r.settle();
        }
        assert!(all.is_empty(), "{all:#?}");
    }
}


/// The menu bar at the minimum window, at 100% and at W6's 150% interface size in high contrast
/// (the view then lays out in a window 1/1.5 as many points across): no top-bar control is drawn
/// outside the window, and every menu is reached by focus and scrolled fully into it.
#[test]
fn the_menu_bar_fits_the_minimum_window_at_100_and_150_percent_in_high_contrast() {
    use crate::prefs::ThemeChoice;
    use crate::prefs_cmd::PrefsCmd;
    for z in [1.0f32, 1.5] {
        let mut rt = demo(MIN, 1.0);
        rt.update(move |s, _| {
            s.run(crate::command::Command::Prefs(PrefsCmd::Theme(ThemeChoice::HighContrast)));
            s.run(crate::command::Command::Prefs(PrefsCmd::TextSize(z)));
            s.run(crate::command::Command::Prefs(PrefsCmd::Close));
        });
        for _ in 0..4 {
            rt.frame(1.0 / 60.0);
        }
        assert!((rt.zoom() - z).abs() < 1e-4);
        let w = MIN.0 / z + 0.5;
        for e in rt.elements().iter().filter(|e| e.focusable && !e.exiting && e.visible[1] < 26.0 && e.visible[2] > 0.5) {
            let v = e.visible;
            assert!(v[0] >= -0.5 && v[0] + v[2] <= w, "at {z}x the top bar's {:?} ({:?}) is drawn outside the window: {v:?}", e.key, e.label);
        }
        // Tab walks the menus from the first; each one Tab reaches is scrolled fully into the window.
        rt.update(|_, tx| tx.focus("menu-file", true));
        for (i, (_, k)) in crate::ui::MENUS.iter().enumerate() {
            if i > 0 {
                rt.key(rune::KeyEvent { key: rune::Key::Tab, mods: rune::Mods::default() });
            }
            for _ in 0..3 {
                rt.frame(1.0 / 60.0);
            }
            assert_eq!(focused(&rt).as_deref(), Some(*k), "Tab reaches the menus in order at {z}x");
            let r = rt.presented(k).unwrap_or_else(|| panic!("{k} at {z}x")).0;
            assert!(r[0] >= -0.5 && r[0] + r[2] <= w, "{k} focused at {z}x is not scrolled into the window: {r:?}");
        }
        for name in ["Browser", "Mixer", "Piano Roll", "Inspector"] {
            assert!(rt.elements().iter().any(|e| e.label.as_deref() == Some(name) && e.visible[2] > 0.5), "the {name} button is on screen and named at {z}x");
        }
    }
}

/// A control pressed twice in quick succession (inside the double-click interval) runs twice: a
/// stepper, a toggle and a panel button never swallow the second press.
#[test]
fn a_control_pressed_twice_quickly_runs_twice() {
    let mut rt = demo((1366.0, 768.0), 1.0);
    let tempo = rt.state.project.tempo;
    let (x, y) = rt.find("tempo-up").expect("the tempo stepper");
    for _ in 0..2 {
        rt.pointer_move(x, y);
        rt.pointer_down(x, y);
        rt.frame(1.0 / 60.0);
        rt.pointer_up(x, y);
        rt.frame(1.0 / 60.0);
    }
    for _ in 0..3 {
        rt.frame(1.0 / 60.0);
    }
    assert_eq!(rt.state.project.tempo, tempo + 2.0, "two quick presses, two steps");
}
