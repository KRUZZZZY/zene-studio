//! W10, the shell on the real engine (gated on `ZENE_ENGINE_BIN`): a command the manual names opens
//! its form from the engine's catalogue; the time format, the `ui/*` keys, the track manager's acts,
//! the undo history's memory limit and saving, the task indicator and the record time left, each
//! compared with the engine read afresh on a second connection, and the undo steps measured.
//! Evidence: `$ZENE_ENGINE_EVIDENCE/real-w10/`.

use serde_json::{Value, json};

use crate::command::Command;
use crate::real_w8_rig::Rig;
use crate::state::DockTab;
use crate::w10::{Tab, W10Cmd};

fn desk(r: &Rig, cmd: &str, args: Value) -> Value {
    r.rt.state.engine.desk().and_then(|d| d.get(cmd, &args)).cloned().unwrap_or(Value::Null)
}

#[test]
fn real_engine_shell_manual_formats_keys_track_manager_undo_and_tasks_w10() {
    let Some(mut r) = Rig::start("real-w10") else { return };
    let mut ev = serde_json::Map::new();
    let bass = r.call("track.add", json!({"type": "instrument", "name": "Bass"}))["id"].as_str().unwrap().to_string();
    r.settle();
    // The manual names track.add: its button opens the engine's own form for it.
    r.run(Command::W10(W10Cmd::Manual("task-first-beat".into())));
    r.press("manual-cmd-track.add");
    for _ in 0..200 {
        if r.rt.state.surface_ui.cmd.is_some() {
            break;
        }
        r.frame();
    }
    assert_eq!(r.rt.state.surface_ui.cmd.as_deref(), Some("track.add"), "the form from the catalogue");
    // The time format: one engine step, read back, the readout in ticks, undone.
    let d0 = r.depth();
    r.run(Command::W10(W10Cmd::TimeFormat("ticks")));
    assert_eq!(r.call("transport.time_format", json!({}))["format"], "ticks");
    assert_eq!(desk(&r, "transport.time_format", json!({}))["format"], "ticks", "the UI's read equals the engine's");
    assert_eq!(r.depth(), d0 + 1, "one undo step");
    r.run(Command::Seek(crate::model::BAR));
    for _ in 0..10 {
        r.frame();
    }
    let shown = r.rt.state.live.position.get().to_string();
    assert_eq!(shown, r.call("transport.get_state", json!({}))["position_ticks"].as_i64().unwrap().to_string(), "the readout in the engine's ticks");
    ev.insert("position_in_ticks".into(), json!(shown));
    r.run(Command::Undo);
    r.run(Command::Undo);
    assert_eq!(r.call("transport.time_format", json!({}))["format"], "bars_beats", "Undo is the engine's");
    // ui/printnotelabels and ui/smoothscroll: written by the toggles, followed from the engine's answer.
    r.run(Command::W10(W10Cmd::UiKey(crate::w10::LABELS)));
    r.run(Command::W10(W10Cmd::UiKey(crate::w10::SMOOTH)));
    assert_eq!(r.call("settings.get", json!({"key": "ui/printnotelabels"}))["value"], "1");
    assert_eq!(r.call("settings.get", json!({"key": "ui/smoothscroll"}))["value"], "1");
    assert!(crate::w10::note_labels(&r.rt.state) && crate::w10::smooth_follow(&r.rt.state));
    // The track manager: the engine's overview, a mute and a rename, each one step.
    r.run(Command::W10(W10Cmd::Show(Tab::Tracks)));
    assert_eq!(r.rt.state.dock_tab, DockTab::W10(Tab::Tracks));
    let ui_count = desk(&r, "track.overview", json!({}))["count"].clone();
    assert_eq!(ui_count, r.call("track.overview", json!({}))["count"], "the overview equals the engine's");
    let d1 = r.depth();
    r.press(&format!("tm-mute-{bass}"));
    let muted = r.call("track.get_state", json!({"track": bass}))["muted"].clone();
    assert_eq!(muted, true, "muted in the engine");
    assert_eq!(r.depth(), d1 + 1);
    r.run(Command::W10(W10Cmd::Row(bass.clone())));
    r.rt.update(|s, _| s.w10.rename = rune::TextEdit::new("Sub"));
    r.frame();
    r.press("tm-rename-go");
    assert_eq!(r.call("track.get_state", json!({"track": bass}))["name"], "Sub");
    // The undo history: the memory limit and saving with the project.
    r.run(Command::Surface(crate::surface_ui::SurfaceCmd::Show(DockTab::History)));
    r.rt.update(|s, _| {
        s.w10.undo_mb = rune::TextEdit::new("32");
        s.w10.save_steps = rune::TextEdit::new("30");
    });
    r.run(Command::W10(W10Cmd::UndoKeep));
    let depth = r.call("control.undo_depth", json!({}));
    assert_eq!(depth["cap_bytes"].as_f64(), Some(32.0 * 1_048_576.0), "{depth}");
    assert_eq!(r.call("settings.get", json!({"key": "undohistory/steps"}))["value"], "30");
    r.run(Command::W10(W10Cmd::Act { cmd: "project.set_undo_history".into(), args: json!({"setting": "on"}), label: "Save undo history".into() }));
    let uh = r.call("project.undo_history", json!({}));
    assert_eq!(uh["setting"], "on");
    assert_eq!(desk(&r, "project.undo_history", json!({}))["setting"], "on", "read back");
    ev.insert("undo_history".into(), uh);
    // The task indicator and the record readout read what the engine reports.
    assert_eq!(desk(&r, "task.list", json!({}))["active"], r.call("task.list", json!({}))["active"]);
    let left = desk(&r, "record.remaining", json!({}));
    let left2 = r.call("record.remaining", json!({}));
    assert_eq!(left["directory"], left2["directory"], "{left} / {left2}");
    ev.insert("record_remaining".into(), left2);
    r.finish("w10.mmpz", &Value::Object(ev));
}
