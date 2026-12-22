//! The Workspace dock tab (wave 4, W16, second part): the interface preferences the engine keeps,
//! each a view of this one tab. Appearance (`look.rs`: Qt's Help > Appearance and Customise > Theme),
//! Layouts and Key Maps (`ws_layouts.rs`: Qt's Window Layouts menu and the shipped keyboard maps).
//! Scripts (`ws_scripts.rs`), the launcher's extras (`ws_launch.rs`), Other Projects and Sync
//! (`ws_engine.rs`).
//! Every control is one engine command; what the engine refuses without its own window is sent all
//! the same and its refusal shown in its words, never faked here.

use rune::{El, Key, KeyEvent, TextEdit, Tx, col, row, text_input};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk_ui::note;
use crate::state::*;
use crate::theme::*;
use crate::ui::label;
use crate::w16::{Tab, W16Cmd};

/// The view chooser's slot in the desk's choices, and the views.
pub const SLOT: &str = "ws-view";
pub const VIEWS: &[(&str, &str)] = &[("look", "Appearance"), ("layouts", "Layouts"), ("keys", "Key Maps"), ("scripts", "Scripts"), ("launcher", "Launcher"), ("projects", "Other Projects"), ("sync", "Sync")];

#[derive(Clone, Debug, PartialEq)]
pub enum WsCmd {
    /// Show the tab on a view.
    Open(&'static str),
    /// One field of `window.appearance` (`palette`, `workspace`, `accessible`, `scale`, `density`).
    Look(&'static str, Value),
    /// The typed zoom, in per cent.
    Zoom,
    /// `window.layout_save` under the typed name (`true`: replace the layout of the given name).
    LayoutSave(Option<String>),
    LayoutApply(String),
    LayoutRemove(String),
    /// `window.layout_project_save`, `_apply` or `_clear`.
    ProjectLayout(&'static str),
    /// `shortcuts.preset_apply`.
    Preset(String),
    /// The scope a plug-in key is bound in.
    Scope(String),
    /// `shortcuts.bind_plugin` with the typed device and keys.
    BindPlugin,
    /// `controller.script_start` from the typed fields; `controller.script_stop` by name.
    ScriptStart,
    ScriptStop(String),
}

#[derive(Default)]
pub struct WsUi {
    pub zoom: TextEdit,
    pub layout_name: TextEdit,
    pub device: TextEdit,
    pub keys: TextEdit,
    pub scope: String,
    pub script_name: TextEdit,
    pub script_path: TextEdit,
    pub script_in: TextEdit,
    pub script_out: TextEdit,
    /// A refusal made here (a value outside what the engine takes), shown until the next act.
    pub said: String,
}

pub fn view_id(s: &App) -> &str {
    s.desk.choice(SLOT).filter(|v| VIEWS.iter().any(|x| x.0 == *v)).unwrap_or("look")
}

pub fn shown(s: &App, view: &str) -> bool {
    s.show_dock && s.dock_tab == DockTab::W16(Tab::Workspace) && view_id(s) == view
}

/// The desk reads the shown view needs; the launcher follows the touch workspace too.
pub fn wants(s: &App) -> Vec<(String, Value)> {
    let r = |c: &str| (c.to_string(), json!({}));
    let mut w = Vec::new();
    if shown(s, "look") || (s.show_dock && s.dock_tab == DockTab::W4(crate::tools_ui::Panel::Launcher)) {
        w.push(r("window.appearance"));
    }
    if shown(s, "layouts") {
        w.push(r("window.layout_list"));
    }
    if shown(s, "scripts") {
        w.push(r("controller.script_state"));
    }
    if shown(s, "keys") {
        w.push(r("shortcuts.preset_list"));
    }
    w
}

/// Send one engine command of this tab, named for the history and the result line.
pub fn send(s: &mut App, cmd: &str, args: Value, label: String) {
    s.w16.ws.said.clear();
    if let Err(why) = s.engine.desk_act(cmd, &args, &label) {
        s.w16.ws.said = why.clone();
        s.status = why;
    }
}

impl App {
    pub fn run_ws(&mut self, c: WsCmd) {
        match c {
            WsCmd::Open(view) => {
                // The tab on another view only changes its view; on this view it closes (as a tab pressed again).
                let other = shown(self, view_id(self)) && view_id(self) != view;
                self.desk.choose(SLOT, view);
                if !other {
                    self.w10_show(DockTab::W16(Tab::Workspace));
                }
            }
            WsCmd::Look(..) | WsCmd::Zoom => crate::look::run(self, c),
            WsCmd::ScriptStart | WsCmd::ScriptStop(_) => crate::ws_scripts::run(self, c),
            c => crate::ws_layouts::run(self, c),
        }
    }
}

/// A one-line text field of this tab; Enter runs `submit`, Escape leaves it.
pub fn field(t: &Theme, key: &str, name: &str, hint: &str, edit: &TextEdit, w: f32, which: fn(&mut App) -> &mut TextEdit, submit: WsCmd) -> El {
    let input = text_input(edit, T_READOUT).key(key.to_string()).single_line().grow(1.0).color(t.text).caret(t.accent, t.accent.alpha(0.3)).label(name.to_string()).placeholder(hint.to_string(), t.text_faint)
        .on_edit(which)
        .on_submit(move |s: &mut App, _tx: &mut Tx| s.run(Command::W16(W16Cmd::Ws(submit.clone()))))
        .on_input_key(move |s: &mut App, ev: &KeyEvent, tx: &mut Tx| {
            if ev.key == Key::Escape {
                which(s).focused = false;
                tx.blur();
                return true;
            }
            false
        });
    row().key(format!("{key}-box")).w(w).h(TARGET).px(6.0).center_y().radius(4.0).fill(t.bg).border(1.0, t.line).focus_within_ring(2.0, 0.0, t.accent).child(input)
}

pub fn group(t: &Theme, key: &str, title: &str) -> El {
    col().key(key.to_string()).role("group").label(title.to_string()).w_full().gap(6.0).padding(8.0).radius(6.0).border(1.0, t.line).child(crate::ui::section(t, title))
}

/// The result line: a refusal made here, else the newest act of this view (by its label's prefix).
pub fn result(s: &App, t: &Theme, key: &str, prefix: &str) -> El {
    let last = s.engine.desk().and_then(|d| d.last.clone()).filter(|l| l.0.starts_with(prefix));
    let text = if !s.w16.ws.said.is_empty() {
        s.w16.ws.said.clone()
    } else {
        match last {
            Some((l, Some(why))) => format!("{l}: the engine refused it: {why}"),
            Some((l, None)) => format!("{l}: done"),
            None => String::new(),
        }
    };
    // The line is the node's name too: a screen reader reads the result, not the word "Result".
    row().key(key.to_string()).role("status").label(if text.is_empty() { "No result yet".to_string() } else { text.clone() }).w_full().min_h(TARGET).center_y().child(label(text, T_SMALL, t.text).wrap())
}

pub fn side_text(s: &App) -> String {
    match view_id(s) {
        "layouts" => "The engine's layout library and the project's own layout".into(),
        "keys" => "The shipped keyboard maps and a key for a plug-in".into(),
        "scripts" => "Lua control-surface scripts: start, state, stop".into(),
        "launcher" => "Sub-scenes, the scene playlist, cell gestures and recording state".into(),
        "projects" => "Switch to another project; tracks between projects".into(),
        "sync" => "The link audio stream, the Link quantum and this engine's facts".into(),
        _ => crate::look::side_text(s),
    }
}

pub fn view(s: &App, t: &Theme) -> El {
    let Some(d) = s.engine.desk() else {
        return col().key("ws-panel").role("region").label("Workspace").grow(1.0).padding(8.0).child(note(t, "The workspace preferences are the engine's (start with --engine-bin). Rune's own theme, size, layouts and keys are in Preferences."));
    };
    let on = view_id(s);
    let body = match on {
        "layouts" => crate::ws_layouts::layouts(s, t, d),
        "keys" => crate::ws_layouts::keys(s, t, d),
        "scripts" => crate::ws_scripts::view(s, t, d),
        "launcher" => crate::ws_launch::view(s, t, d),
        "projects" => crate::ws_engine::projects(s, t, d),
        "sync" => crate::ws_engine::sync(s, t, d),
        _ => crate::look::view(s, t, d),
    };
    row().key("ws-panel").role("region").label("Workspace").grow(1.0).min_h(0.0).w_full().fill(t.panel)
        .child(crate::desk_ui::views(t, SLOT, on, VIEWS))
        .child(col().key("ws-body").grow(1.0).min_w(0.0).h_full().min_h(0.0).padding(8.0).gap(8.0).scroll(rune::ScrollSpec { stick_bottom: false }).child(body))
}

/// Script lines: `ws.open VIEW`, `ws.look FIELD VALUE`, `ws.layout_remove NAME`, `ws.layout_apply NAME`,
/// `ws.project_layout save|apply|clear`, `ws.preset ID`.
pub fn parse(id: &str, rest: &str) -> Option<Result<Command, String>> {
    let fixed = |list: &[&'static str], what: &str| list.iter().find(|x| **x == rest).copied().ok_or(format!("{id}: no {what} '{rest}'"));
    let c = match id {
        "ws.open" => fixed(&VIEWS.iter().map(|v| v.0).collect::<Vec<_>>(), "view").map(WsCmd::Open),
        "ws.look" => rest.split_once(' ').ok_or(format!("{id}: a field and a value")).and_then(|(f, v)| {
            let field = crate::look::FIELDS.iter().find(|x| **x == f).copied().ok_or(format!("{id}: no field '{f}'"))?;
            Ok(WsCmd::Look(field, serde_json::from_str(v).unwrap_or_else(|_| json!(v))))
        }),
        "ws.layout_remove" => Ok(WsCmd::LayoutRemove(rest.to_string())),
        "ws.layout_apply" => Ok(WsCmd::LayoutApply(rest.to_string())),
        "ws.project_layout" => fixed(&["save", "apply", "clear"], "action").map(WsCmd::ProjectLayout),
        "ws.preset" => Ok(WsCmd::Preset(rest.to_string())),
        "ws.script_stop" => Ok(WsCmd::ScriptStop(rest.to_string())),
        _ => return None,
    };
    Some(c.map(|c| Command::W16(W16Cmd::Ws(c))))
}
