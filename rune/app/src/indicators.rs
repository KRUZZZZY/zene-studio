//! The status bar's indicators (wave 2, W6; W1 left them deferred): a take being recorded, and a
//! workflow being recorded. Each is a button that opens the panel it belongs to.
//!
//! - **REC**: the engine's recording pass, from the recording view (`record_model`), live.
//! - **Recording workflow**: from the engine's `workflow.status` (W1's read). It is read while the
//!   Workflows panel is shown and, once it says a recording is on, kept followed until it ends
//!   (`wants_workflow_status`), so the indicator goes out when any client stops the recording.

use rune::El;
use serde_json::Value;

use crate::command::Command;
use crate::desk_ui::btn;
use crate::state::{App, DockTab};
use crate::surface::ReadKind;
use crate::theme::Theme;

/// The workflow being recorded, as the engine last said: (name, steps so far).
pub fn workflow_recording(s: &App) -> Option<(String, i64)> {
    let st = s.engine.surface()?.read(ReadKind::WorkflowStatus)?;
    let rec = &st["recording"];
    (rec["on"] == Value::Bool(true)).then(|| (rec["name"].as_str().unwrap_or("").to_string(), rec["steps"].as_i64().unwrap_or(0)))
}

/// Keep following `workflow.status` while it says a recording is on (the indicator must go out).
pub fn wants_workflow_status(s: &App) -> bool {
    workflow_recording(s).is_some()
}

pub fn view(s: &App, t: &Theme) -> El {
    let mut r = rune::row().key("status-indicators").role("group").label("Indicators").gap(6.0).center_y();
    if s.engine.recording().is_some_and(|v| v.recording()) {
        let rec = crate::ui::button(t).key("status-rec").h(18.0).px(6.0).fill(t.mute).label("Recording a take: show the Record panel").help("Recording a take: show the Record panel")
            .child(crate::ui::label("REC", crate::theme::T_SMALL, t.on_accent_for(t.mute)));
        r = r.child(crate::ui::on_cmd(rec, Command::ShowRecord));
    }
    if let Some((name, steps)) = workflow_recording(s) {
        r = r.child(btn(t, "status-workflow-rec".into(), &format!("Recording workflow: {name}"), format!("Recording workflow \"{name}\", {steps} step(s): show the Workflows panel"), Command::Surface(crate::surface_ui::SurfaceCmd::Show(DockTab::Workflows))));
    }
    r
}
