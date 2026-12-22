//! W15 (wave 4): keyboard reachability of the wave-3 Devices views (W9's report left it untested)
//! and of the Console view with W15's "Mixer tools" column, each with content from the fake engine:
//! Tab reaches every focusable control that is shown, the focus is drawn and on screen, and the
//! cycle comes back to where it started (no trap), forward and backward.

use rune::{Key, Mods};

use crate::arrange_tests::on_engine::Rig;
use crate::command::Command;
use crate::desk::DeskCmd;
use crate::w15_tests::{rig, song};

/// Tab from where focus is: the keys visited until focus comes back to the first one.
fn tab_cycle(r: &mut Rig, shift: bool, what: &str) -> Vec<String> {
    let mut order: Vec<String> = Vec::new();
    for _ in 0..1500 {
        r.key(Key::Tab, Mods { shift, ..Mods::default() });
        let e = r.rt.elements().into_iter().find(|e| e.focused).unwrap_or_else(|| panic!("{what}: Tab focused nothing after {order:?}"));
        assert!(e.focus_visible, "{what}: keyboard focus on {:?} is drawn", e.key);
        assert!(e.visible[2] > 1.0 && e.visible[3] > 1.0, "{what}: the focused {:?} is on screen: {:?}", e.key, e.visible);
        let k = e.key.clone().unwrap_or_else(|| e.label.clone().unwrap_or_else(|| e.path.clone()));
        if order.first() == Some(&k) {
            return order;
        }
        order.push(k);
    }
    panic!("{what}: Tab did not come back to where it started: {order:?}");
}

fn shown_focusable(r: &Rig) -> Vec<String> {
    r.rt.elements().into_iter().filter(|e| e.focusable && !e.exiting && e.visible[2] > 0.0 && e.visible[3] > 0.0).filter_map(|e| e.key).filter(|k| !k.starts_with("tab-")).collect()
}

/// Both directions over the view `r` shows; the controls of the view itself (by key prefix) must be among them.
fn check(r: &mut Rig, what: &str) -> usize {
    r.settle();
    let forward = tab_cycle(r, false, what);
    let missed: Vec<String> = shown_focusable(r).into_iter().filter(|k| !forward.contains(k)).collect();
    assert!(missed.is_empty(), "{what}: Tab never reaches {missed:?}");
    let back = tab_cycle(r, true, what);
    let missed: Vec<String> = shown_focusable(r).into_iter().filter(|k| !back.contains(k)).collect();
    assert!(missed.is_empty(), "{what}: Shift+Tab never reaches {missed:?}");
    forward.len()
}

#[test]
fn tab_reaches_every_control_of_every_devices_view_and_of_the_console_view_with_no_trap() {
    for (view, title) in crate::devices_w9::VIEWS {
        let mut r = rig(view);
        if *view == "clipfx" {
            let clip = r.rt.state.project.clips.iter().find(|c| matches!(c.kind, crate::model::ClipKind::Audio { .. })).unwrap().id;
            r.rt.update(move |s, _| s.sel = crate::state::Selection::Clips(vec![clip]));
        }
        let n = check(&mut r, &format!("Devices > {title}"));
        assert!(n > 20, "Devices > {title}: only {n} Tab stops");
    }
    let mut r = Rig::new(song());
    r.settle();
    r.run(Command::SelectTrack(r.track("Bass").id));
    r.run(Command::Desk(DeskCmd::Show(false)));
    r.run(Command::Desk(DeskCmd::Choose { slot: "routing-view".into(), value: "console".into() }));
    r.settle();
    r.run(Command::Desk(DeskCmd::Act { cmd: "bus.create".into(), args: serde_json::json!({}), label: "New Bus".into() }));
    r.settle();
    let forward = tab_cycle(&mut r, false, "Console");
    for k in ["mt-bus-new", "mt-gang-db", "mt-xf-pos", "mt-oop-reset", "mx-view-filter-used"] {
        assert!(forward.iter().any(|x| x == k), "Console: {k} is a Tab stop: {forward:?}");
    }
    check(&mut r, "Console");
}
