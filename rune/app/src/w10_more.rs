//! More of the shell (wave 3, W10): the footer's Tools button (the Qt Tools menu: every tool that
//! opens in a window of its own), the arranger's cross-hair cursor (the engine's `view.crosshair`,
//! read back through `settings.get ui/crosshair`), the pointer the tool menu opens at, and the track
//! manager's role part (a neutral row's instrument, `track.set_role`).

use rune::{Cursor, El, Live, Tx, col, el, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk_ui::{btn, chip, note};
use crate::state::*;
use crate::theme::*;
use crate::ui::{button, label, on_cmd};
use crate::w10::{Tab, W10Cmd};

pub const CROSSHAIR: &str = "ui/crosshair";

#[derive(Clone, Debug, PartialEq)]
pub enum MoreCmd {
    /// Open or close the footer's Tools menu.
    ToolsMenu,
    /// A tool of the Tools menu (its index in [`TOOLS`]).
    Tool(usize),
    /// Show or hide the arranger's cross-hair cursor.
    Crosshair,
}

pub struct MoreUi {
    pub tools_menu: bool,
    /// The pointer over the arranger, in window points (`None`: not seen there yet).
    pub pointer: Option<[f32; 2]>,
    /// The cross-hair's vertical and horizontal guides (live offsets within the lanes).
    pub cross_v: Live<[f32; 2]>,
    pub cross_h: Live<[f32; 2]>,
    /// Demo (no engine): the cross-hair switch kept here.
    pub demo_cross: bool,
    /// The track manager's instrument filter for a neutral row.
    pub instrument: rune::TextEdit,
}

impl Default for MoreUi {
    fn default() -> Self {
        MoreUi { tools_menu: false, pointer: None, cross_v: Live::new([-10.0, 0.0]), cross_h: Live::new([0.0, -10.0]), demo_cross: false, instrument: rune::TextEdit::new("") }
    }
}

/// What a tool of the Tools menu opens in Rune.
#[derive(Clone, Copy)]
pub enum Opens {
    Panel(DockTab),
    Piano,
    Arrange,
    Devices,
    /// The engine has no command for it: the reason said.
    /// Kept for a tool whose command the engine does not have; no row uses it today.
    #[allow(dead_code)]
    Missing(&'static str),
    /// A view of the Studio panel (W12): with an engine, as the panel is.
    Studio(crate::studio::View),
}

/// The Qt Tools menu's entries, in its order (`ShellToolsMenu.cpp`), and where each lives in Rune.
pub const TOOLS: &[(&str, Opens, &str)] = &[
    ("Controller Rack", Opens::Devices, "MIDI controller mappings and modulators (Devices > Control)"),
    ("Project Notes", Opens::Panel(DockTab::W16(crate::w16::Tab::Notes)), "The project's notes (W16: project.notes_get and project.notes_set exist since the engine of 2026-12-02)"),
    ("Scales and Keymaps", Opens::Panel(DockTab::W4(crate::tools_ui::Panel::Harmony)), "Scales, keymaps and tuning (Harmony)"),
    ("Classic Piano Roll", Opens::Piano, "The piano roll"),
    ("Undo History", Opens::Panel(DockTab::History), "Every recorded command, undo to a row, limits"),
    ("Tempo Map", Opens::Arrange, "The tempo map (Arrangement panel)"),
    ("Live Code", Opens::Studio(crate::studio::View::Live), "Scheduled Lua scripts: the editor, the schedule and its counters (Studio > Live Code)"),
    ("Modulators", Opens::Devices, "Modulators (Devices > Control)"),
    ("Progression", Opens::Panel(DockTab::W4(crate::tools_ui::Panel::Harmony)), "Chord progressions (Harmony)"),
    ("Large Clock", Opens::Panel(DockTab::W10(Tab::Clock)), "The play position, large"),
    ("Tuner", Opens::Panel(DockTab::W4(crate::tools_ui::Panel::Harmony)), "The tuner (Harmony)"),
    ("Video", Opens::Panel(DockTab::W4(crate::tools_ui::Panel::Audio)), "The video window's commands (Audio panel)"),
    ("Collaboration", Opens::Studio(crate::studio::View::Collab), "Host or join a session, invites, peers and their roles (Studio > Collaborate)"),
];

/// Whether the arranger's cross-hair is on: the engine's `ui/crosshair` (the demo's own switch).
pub fn crosshair_on(s: &App) -> bool {
    match s.engine.desk() {
        Some(d) => d.get("settings.get", &json!({"key": CROSSHAIR})).and_then(|v| v["value"].as_str()).is_some_and(|v| v.contains("true")),
        None => s.w10.more.demo_cross,
    }
}

impl App {
    pub fn run_more(&mut self, c: MoreCmd) {
        match c {
            MoreCmd::ToolsMenu => {
                self.w10.more.tools_menu = !self.w10.more.tools_menu;
                self.menu = None;
            }
            MoreCmd::Tool(i) => {
                self.w10.more.tools_menu = false;
                let Some((name, opens, _)) = TOOLS.get(i) else { return };
                match *opens {
                    Opens::Panel(DockTab::W4(p)) => {
                        if self.w4_panel() != Some(p) {
                            self.run(Command::Tools(crate::tools_ui::TCmd::Show(p)));
                        }
                    }
                    Opens::Panel(tab) => {
                        self.dock_tab = tab;
                        self.show_dock = true;
                    }
                    Opens::Piano => {
                        self.dock_tab = DockTab::PianoRoll;
                        self.show_dock = true;
                    }
                    Opens::Arrange => {
                        self.dock_tab = DockTab::Arrange;
                        self.show_dock = true;
                    }
                    Opens::Devices => {
                        self.dock_tab = DockTab::Devices;
                        self.show_dock = true;
                    }
                    Opens::Missing(why) => {
                        self.status = format!("{name} is not available: {why}");
                        return;
                    }
                    Opens::Studio(view) => {
                        // The Studio tab is in the dock only with an engine (dock.rs).
                        if self.engine.surface().is_none() {
                            self.status = format!("{name} needs an engine (start with --engine-bin)");
                            return;
                        }
                        self.run(Command::Studio(crate::studio::StudioCmd::Show(Some(view))));
                    }
                }
                self.status = format!("Tools: {name}");
            }
            MoreCmd::Crosshair => {
                let on = !crosshair_on(self);
                if self.engine.desk().is_none() {
                    self.w10.more.demo_cross = on;
                    self.status = format!("Cross-hair cursor {}", if on { "on" } else { "off" });
                    return;
                }
                // Always with the value: the engine's command toggles when it is left out.
                self.run(Command::W10(W10Cmd::Act { cmd: "view.crosshair".into(), args: json!({"enabled": on}), label: "Cross-hair cursor".into() }));
            }
        }
    }
}

/// The footer's Tools button (every platform; the menu is [`tools_menu`]).
pub fn tools_button(s: &App, t: &Theme) -> El {
    let b = button(t).key("footer-tools").h(18.0).px(6.0).label("Tools").help("Every tool that opens in a panel of its own: the controller rack, scales and keymaps, the undo history, the tempo map and more")
        .expanded(s.w10.more.tools_menu).child(label("TOOLS", T_SMALL, t.text_dim));
    on_cmd(b, Command::W10(W10Cmd::More(MoreCmd::ToolsMenu)))
}

/// The Tools menu, above the footer's button.
pub fn tools_menu(s: &App, t: &Theme) -> Option<El> {
    if !s.w10.more.tools_menu {
        return None;
    }
    let mut m = col().key("tools-menu").role("menu").label("Tools").pin(None, None, Some(8.0), Some(crate::ui::STATUS_H + 2.0)).w(230.0).padding(4.0).gap(1.0).radius(6.0).fill(t.panel).border(1.0, t.line).focus_group();
    for (i, (name, opens, help)) in TOOLS.iter().enumerate() {
        let on = match *opens {
            Opens::Panel(tab) => s.show_dock && s.dock_tab == tab,
            Opens::Piano => s.show_dock && s.dock_tab == DockTab::PianoRoll,
            Opens::Studio(v) => s.show_dock && s.dock_tab == DockTab::Studio && s.studio.view == v,
            _ => false,
        };
        let dim = matches!(opens, Opens::Missing(_));
        let b = row().key(format!("tool-win-{i}")).role("menuitemcheckbox").checked(on).focusable(true).cursor(Cursor::Pointer).h(22.0).px(6.0).radius(4.0).center_y()
            .label(name.to_string()).help(help.to_string()).hover(t.control_hover).child(label(*name, T_BODY, if dim { t.text_dim } else { t.text }));
        m = m.child(on_cmd(b, Command::W10(W10Cmd::More(MoreCmd::Tool(i)))));
    }
    Some(m)
}

/// Where the tool menu opens: at the pointer last seen over the arranger, kept inside it.
pub fn menu_at(s: &App) -> [f32; 2] {
    let Some([x, y]) = s.w10.more.pointer else { return [260.0, 120.0] };
    let r = s.lanes_rect;
    [x.min(r[0] + r[2] - 204.0).max(0.0), y.min(r[1] + r[3] - 214.0).max(0.0)]
}

/// The arranger's lanes with the pointer followed (for the tool menu) and, when the engine's
/// cross-hair is on, a vertical and a horizontal guide through it. Live values: a pointer move never
/// re-runs the view.
pub fn lanes(e: El, s: &App, t: &Theme, w: f32, h: f32) -> El {
    let e = e.on_pointer_move_local(|s: &mut App, p: rune::PointerEvent, tx: &mut Tx| {
        s.w10.more.pointer = Some([p.window_x, p.window_y]);
        s.w10.more.cross_v.set([p.x, 0.0]);
        s.w10.more.cross_h.set([0.0, p.y]);
        tx.live_only();
    });
    if !crosshair_on(s) {
        return e;
    }
    e.child(el().key("crosshair-v").absolute(0.0, 0.0).size(1.0, h).fill(t.text.alpha(0.55)).live_offset(&s.w10.more.cross_v).inert())
        .child(el().key("crosshair-h").absolute(0.0, 0.0).size(w, 1.0).fill(t.text.alpha(0.55)).live_offset(&s.w10.more.cross_h).inert())
}

/// The track manager's role part for the picked row `x` (`track.overview`'s row): an instrument row
/// to a neutral row and back, or a neutral row given an instrument of the build.
pub fn role_part(s: &App, t: &Theme, side: El, x: &Value) -> El {
    let id = x["id"].as_str().unwrap_or("").to_string();
    let kind = x["type"].as_str().unwrap_or("");
    let act = |args: Value, label: &str| Command::W10(W10Cmd::Act { cmd: "track.set_role".into(), args, label: label.into() });
    let mut side = side.child(label(format!("This row is: {kind}"), T_SMALL, t.text_dim).key("tm-role-now"));
    match kind {
        "instrument" => side = side.child(btn(t, "tm-role-neutral".into(), "Make neutral row", "Switch the row to a neutral row; its instrument, settings and clips are kept with it".into(), act(json!({"track": id, "role": "neutral"}), "Make neutral row"))),
        "neutral" => {
            side = side.child(btn(t, "tm-role-back".into(), "Give back its instrument", "Switch the row to the instrument role it keeps".into(), act(json!({"track": id, "role": "instrument"}), "Give back instrument")))
                .child(row().h(26.0).w_full().px(6.0).radius(4.0).fill(t.bg).border(1.0, t.line).focus_within_ring(2.0, 0.0, t.accent)
                    .child(rune::text_input(&s.w10.more.instrument, T_BODY).key("tm-role-filter").single_line().grow(1.0).color(t.text).caret(t.accent, t.accent.alpha(0.3)).label("Find an instrument to assign")
                        .placeholder("Find an instrument to assign", t.text_faint).on_edit(|s: &mut App| &mut s.w10.more.instrument)));
            let want = s.w10.more.instrument.text.trim().to_lowercase();
            let list = s.engine.desk().and_then(|d| d.get("plugin.list", &json!({"kind": "instrument"})));
            let mut chips = row().gap(4.0).flex_wrap();
            for d in list.and_then(|v| v["devices"].as_array()).into_iter().flatten().filter(|d| d["loadable"] != false)
                .filter(|d| want.is_empty() || d["display_name"].as_str().is_some_and(|n| n.to_lowercase().contains(&want))).take(10) {
                let (plug, name) = (d["name"].as_str().unwrap_or(""), d["display_name"].as_str().unwrap_or("?"));
                chips = chips.child(chip(t, format!("tm-assign-{plug}"), name, format!("Assign the instrument {name} to this row"), false, act(json!({"track": id, "role": "instrument", "instrument": plug}), "Assign instrument")));
            }
            side = side.child(chips);
            if list.is_none() {
                side = side.child(note(t, "Reading the instruments ..."));
            }
        }
        _ => side = side.child(note(t, "Only instrument and neutral rows change role.")),
    }
    side
}
