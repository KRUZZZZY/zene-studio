//! W8: a launcher cell's or scene's Follow Action CHAIN, edited as rows (the Qt app's
//! `FollowActionEditor`): each row an action, its chance (weight 0..1), whether it fires after the
//! clip's own length or after a number of bars, and the scene a Jump goes to. The rows are a draft
//! until Apply writes the chain (`session.set_slot` / `session.set_scene` `follow_actions`: one
//! engine undo step); Arm makes the engine evaluate it now (`session.follow_set` /
//! `session.scene_follow_set`: not journalled). The chain shown is the engine's (`session.get_state`
//! slots and scenes). The action vocabulary is the engine's, which names it only in its refusal of an
//! unknown type (no schema enum): the list below is that sentence's, measured (W8 probe p7).

use rune::{El, col, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::state::*;
use crate::theme::*;
use crate::tools::{ToolAsk, ToolEdit, ToolKey};
use crate::tools_ui::TCmd;
use crate::ui::{button, label, on_do, toggle};

/// `session.set_slot`'s Follow Action vocabulary, in the engine's order (its refusal names it).
pub const ACTIONS: [&str; 10] = ["none", "stop", "play_again", "previous", "next", "first", "last", "any", "other", "jump"];

/// Whose chain the rows edit: a cell (column, scene) or a scene.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Target {
    Cell(usize, usize),
    Scene(usize),
}

#[derive(Clone, Debug, PartialEq)]
pub struct Entry {
    pub kind: String,
    pub chance: f64,
    pub linked: bool,
    pub bars: f64,
    pub jump: i64,
}

#[derive(Clone, Debug, Default)]
pub struct FollowUi {
    /// The rows being edited and whose chain they are (`None`: the engine's chain is shown).
    pub draft: Option<(Target, Vec<Entry>)>,
    /// The Launcher tab shows the Perform view (`perform.rs`).
    pub perform: bool,
    /// The scene the Perform view's keyboard has selected.
    pub perform_sel: usize,
}

fn entries(v: &Value) -> Vec<Entry> {
    v.as_array().into_iter().flatten().map(|e| Entry {
        kind: e["type"].as_str().unwrap_or("none").to_string(),
        chance: e["chance"].as_f64().unwrap_or(1.0),
        linked: e["linked"].as_bool().unwrap_or(true),
        bars: e["time_bars"].as_f64().unwrap_or(1.0),
        jump: e["jump_to"].as_i64().unwrap_or(0),
    }).collect()
}

/// The engine's chain of `t` from `session.get_state`.
pub fn engine_chain(v: &Value, t: Target) -> Vec<Entry> {
    match t {
        Target::Cell(c, sc) => v["slots"].as_array().and_then(|a| a.iter().find(|x| x["track"].as_u64() == Some(c as u64) && x["scene"].as_u64() == Some(sc as u64))).map_or(Vec::new(), |x| entries(&x["follow_actions"])),
        Target::Scene(sc) => v["scenes"].as_array().and_then(|a| a.iter().find(|x| x["scene"].as_u64() == Some(sc as u64))).map_or(Vec::new(), |x| entries(&x["follow_actions"])),
    }
}

fn shown(s: &App, v: &Value, t: Target) -> (Vec<Entry>, bool) {
    match &s.tools.follow.draft {
        Some((d, rows)) if *d == t => (rows.clone(), true),
        _ => (engine_chain(v, t), false),
    }
}

/// Change the draft of `t` (starting from the engine's chain).
fn edit(s: &mut App, t: Target, f: impl FnOnce(&mut Vec<Entry>)) {
    let v = s.engine.tools().and_then(|x| x.get(&ToolKey::Session).cloned()).unwrap_or_default();
    let mut rows = shown(s, &v, t).0;
    f(&mut rows);
    s.tools.follow.draft = Some((t, rows));
}

fn apply(s: &mut App, t: Target) {
    let Some((d, rows)) = s.tools.follow.draft.clone().filter(|d| d.0 == t) else { return s.status = "Nothing changed in this chain".into() };
    let _ = d;
    let chain: Vec<Value> = rows.iter().map(|e| json!({"type": e.kind, "chance": e.chance, "linked": e.linked, "time_bars": e.bars, "jump_to": e.jump})).collect();
    let (cmd, args) = match t {
        Target::Cell(c, sc) => ("session.set_slot", json!({"track": c, "scene": sc, "follow_actions": chain})),
        Target::Scene(sc) => ("session.set_scene", json!({"scene": sc, "follow_actions": chain})),
    };
    s.tools.follow.draft = None;
    s.run(Command::Tools(TCmd::Ask(ToolAsk::Edit(ToolEdit::new(cmd, args).refreshing(vec![ToolKey::Session, ToolKey::Follow])), Some("Follow Action Chain"))));
}

fn arm(s: &mut App, t: Target, on: bool) {
    let (cmd, args) = match t {
        Target::Cell(c, sc) => ("session.follow_set", json!({"track": c, "scene": sc, "enabled": on})),
        Target::Scene(sc) => ("session.scene_follow_set", json!({"scene": sc, "enabled": on})),
    };
    s.run(Command::Tools(TCmd::Ask(ToolAsk::Do { cmd, args, refresh: vec![ToolKey::Follow] }, None)));
}

fn small(t: &Theme, key: String, name: String, text: String, f: impl Fn(&mut App) + 'static) -> El {
    on_do(button(t).key(key).h(TARGET).px(6.0).label(name.clone()).help(name).child(label(text, T_SMALL, t.text)), f)
}

fn tkey(t: Target) -> String {
    match t {
        Target::Cell(c, sc) => format!("{c}-{sc}"),
        Target::Scene(sc) => format!("s{sc}"),
    }
}

/// One row: the action (press for the next), chance and bars steppers, After the clip, Jump to scene, remove.
fn entry_row(s: &App, t: &Theme, tg: Target, i: usize, e: &Entry) -> El {
    let k = format!("fa-{}-{i}", tkey(tg));
    let n = i + 1;
    let mut r = row().gap(3.0).center_y().flex_wrap().role("group").label(format!("Follow action row {n}: {}, chance {:.2}, {}", e.kind, e.chance, if e.linked { "after the clip".to_string() } else { format!("after {} bars", e.bars) }))
        .child(small(t, format!("{k}-type"), format!("Action, row {n}: {} (press for the next)", e.kind), e.kind.replace('_', " "), move |s| edit(s, tg, |r| { let x = &mut r[i]; let at = ACTIONS.iter().position(|a| *a == x.kind).map_or(0, |p| (p + 1) % ACTIONS.len()); x.kind = ACTIONS[at].into(); })))
        .child(small(t, format!("{k}-chance-down"), format!("Chance, row {n}, down 0.1"), "-".into(), move |s| edit(s, tg, |r| r[i].chance = ((r[i].chance - 0.1) * 10.0).round().max(0.0) / 10.0)))
        .child(label(format!("chance {:.1}", e.chance), T_SMALL, t.text))
        .child(small(t, format!("{k}-chance-up"), format!("Chance, row {n}, up 0.1"), "+".into(), move |s| edit(s, tg, |r| r[i].chance = ((r[i].chance + 0.1) * 10.0).round().min(10.0) / 10.0)))
        .child(on_do(toggle(t, e.linked, t.accent).key(format!("{k}-linked")).label(format!("After the clip, row {n}"))
            .child(label("after the clip", T_SMALL, if e.linked { t.on_accent } else { t.text_dim })), move |s| edit(s, tg, |r| r[i].linked = !r[i].linked)));
    if !e.linked {
        r = r.child(small(t, format!("{k}-bars-down"), format!("Bars, row {n}, down a quarter"), "-".into(), move |s| edit(s, tg, |r| r[i].bars = (r[i].bars - 0.25).max(0.25))))
            .child(label(format!("{} bars", e.bars), T_SMALL, t.text))
            .child(small(t, format!("{k}-bars-up"), format!("Bars, row {n}, up a quarter"), "+".into(), move |s| edit(s, tg, |r| r[i].bars = (r[i].bars + 0.25).min(256.0))));
    }
    if e.kind == "jump" {
        r = r.child(small(t, format!("{k}-jump-down"), format!("Jump to scene, row {n}, previous"), "-".into(), move |s| edit(s, tg, |r| r[i].jump = (r[i].jump - 1).max(0))))
            .child(label(format!("to scene {}", e.jump + 1), T_SMALL, t.text))
            .child(small(t, format!("{k}-jump-up"), format!("Jump to scene, row {n}, next"), "+".into(), move |s| edit(s, tg, |r| r[i].jump = (r[i].jump + 1).min(511))));
    }
    let _ = s;
    r.child(small(t, format!("{k}-remove"), format!("Remove row {n}"), "Remove".into(), move |s| edit(s, tg, |r| { r.remove(i); })))
}

/// The chain editor of `tg` (shown under the picked cell's editor).
pub fn chain(s: &App, t: &Theme, v: &Value, tg: Target) -> El {
    let (rows, draft) = shown(s, v, tg);
    let title = match tg {
        Target::Cell(c, sc) => format!("Follow action chain of column {} scene {}", c + 1, sc + 1),
        Target::Scene(sc) => format!("Follow action chain of scene {}", sc + 1),
    };
    let k = tkey(tg);
    let mut c = col().key(format!("fa-chain-{k}")).gap(3.0).role("group").label(title.clone())
        .child(label(format!("{title}{}", if draft { " (not applied yet)" } else { "" }), T_STRONG, t.text))
        .child(label("One row is picked at random, weighted by its chance; the first row's timing applies to the whole chain.", T_SMALL, t.text_dim).wrap());
    for (i, e) in rows.iter().enumerate() {
        c = c.child(entry_row(s, t, tg, i, e));
    }
    c.child(row().gap(4.0).flex_wrap()
        .child(small(t, format!("fa-{k}-add"), "Add a follow action row".into(), "Add row".into(), move |s| edit(s, tg, |r| r.push(Entry { kind: "next".into(), chance: 1.0, linked: true, bars: 1.0, jump: 0 }))))
        .child(small(t, format!("fa-{k}-apply"), "Apply the chain (one undo step)".into(), "Apply".into(), move |s| apply(s, tg)))
        .child(small(t, format!("fa-{k}-revert"), "Forget the changes".into(), "Revert".into(), move |s| s.tools.follow.draft = None))
        .child(small(t, format!("fa-{k}-arm"), "Arm the chain: the engine evaluates it while it plays".into(), "Arm".into(), move |s| arm(s, tg, true)))
        .child(small(t, format!("fa-{k}-disarm"), "Disarm the chain".into(), "Disarm".into(), move |s| arm(s, tg, false))))
}
