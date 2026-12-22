//! The views of the shell lane (wave 3, W10): the Manual, Clock and Track Manager dock tabs, the
//! floating panel layer, the What's This? layer, the tool menu at the pointer, the header's project
//! buttons, the time readouts and the status bar's task indicator. State and commands: `w10.rs`.

use rune::{Cursor, Drag, El, Phase, Tx, col, el, row, text, text_input};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk_ui::{btn, chip, note};
use crate::manual::{Block, Manual};
use crate::state::*;
use crate::theme::*;
use crate::ui::{button, label, on_cmd, section};
use crate::w10::{Tab, W10Cmd};

fn w(c: W10Cmd) -> Command {
    Command::W10(c)
}

fn act(cmd: &str, args: Value, label: &str) -> Command {
    w(W10Cmd::Act { cmd: cmd.into(), args, label: label.into() })
}

fn pane(t: &Theme, key: &str, title: &str, width: Option<f32>) -> El {
    let c = col().key(key.to_string()).h_full().min_h(0.0).padding(8.0).gap(4.0).fill(t.panel).scroll(rune::ScrollSpec { stick_bottom: false }).child(section(t, title));
    match width {
        Some(x) => c.w(x),
        None => c.grow(1.0).min_w(0.0),
    }
}

pub fn panel_view(s: &App, t: &Theme, tab: Tab) -> El {
    match tab {
        Tab::Manual => manual_view(s, t),
        Tab::Clock => clock_view(s, t),
        Tab::Tracks => tracks_view(s, t),
        Tab::Library => crate::w10_lib_ui::view(s, t),
    }
}

pub fn side_text(s: &App, tab: Tab) -> String {
    match tab {
        Tab::Manual => Manual::shipped().section(&s.w10.section).map_or("The manual".into(), |x| format!("Manual: {}", x.title)),
        Tab::Clock => format!("{} view", s.w10.view.word()),
        Tab::Library => crate::w10_lib_ui::side_text(s),
        Tab::Tracks => s.engine.desk().and_then(|d| d.get("track.overview", &json!({}))).map_or("Reading the tracks ...".into(), |v| format!("{} track(s)", v["count"].as_i64().unwrap_or(0))),
    }
}

// ---- the manual -------------------------------------------------------------------------------

fn block_el(s: &App, t: &Theme, i: usize, b: &Block) -> El {
    let words = b.plain();
    let mut c = col().key(format!("manual-block-{i}")).role("article").label(words.clone()).gap(3.0).w_full();
    let mut body = text(words).font(if b.tip { T_LABEL } else { T_BODY }).color(t.text).w_full().wrap();
    if s.w10.block == Some(i) {
        body = body.color(t.accent);
    }
    c = c.child(body);
    let (links, cmds) = (b.links(), b.commands());
    if !links.is_empty() || !cmds.is_empty() {
        let mut r = row().gap(4.0).flex_wrap();
        for (j, (text, href)) in links.into_iter().enumerate() {
            let what = if href.starts_with('#') { format!("Go to {text}") } else { format!("Open {text} in the browser") };
            r = r.child(btn(t, format!("manual-link-{i}-{j}"), &text, what, w(W10Cmd::Manual(href))));
        }
        for id in cmds {
            let open = Command::Surface(crate::surface_ui::SurfaceCmd::Pick(id.clone()));
            r = r.child(btn(t, format!("manual-cmd-{id}"), &id, format!("Open the form of the engine command {id}"), open));
        }
        c = c.child(r);
    }
    if b.tip { c.padding(6.0).border_sides([0.0, 0.0, 0.0, 3.0], t.accent) } else { c }
}

fn context_card(t: &Theme, h: &crate::w10::ContextHelp) -> El {
    let mut c = col().key("manual-context").role("note").label(format!("Help for {}", h.name)).gap(2.0).padding(6.0).w_full().radius(4.0).border(1.0, t.accent)
        .child(label(h.name.clone(), T_STRONG, t.text))
        .child(text(h.help.clone()).font(T_BODY).color(t.text).w_full().wrap());
    if let Some(r) = &h.runs {
        c = c.child(label(format!("Runs: {r}"), T_SMALL, t.text_dim));
    }
    if let Some(k) = &h.shortcut {
        c = c.child(label(format!("Shortcut: {k}"), T_SMALL, t.text_dim));
    }
    c
}

pub fn manual_view(s: &App, t: &Theme) -> El {
    let m = Manual::shipped();
    let open = if s.w10.section.is_empty() { "intro" } else { s.w10.section.as_str() };
    let find = text_input(&s.w10.find, T_BODY).key("manual-find").single_line().grow(1.0).color(t.text).caret(t.accent, t.accent.alpha(0.3)).label("Find in the manual")
        .placeholder("Find in the manual (Enter: next, Shift+Enter: previous)", t.text_faint).on_edit(|s: &mut App| &mut s.w10.find)
        .on_input_key(|s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| {
            if ev.key == rune::Key::Enter {
                s.run(w(W10Cmd::Find(ev.mods.shift)));
                return true;
            }
            false
        });
    let mut list = pane(t, "manual-sections", "Manual", Some(230.0))
        .child(row().h(26.0).px(6.0).radius(4.0).fill(t.bg).border(1.0, t.line).focus_within_ring(2.0, 0.0, t.accent).child(find));
    let mut items = col().key("manual-toc").role("listbox").label("Manual sections").gap(1.0).focus_group();
    for sec in &m.sections {
        let on = sec.id == open || (sec.level == 2 && sec.id == m.section(open).map_or("", |x| x.parent.as_str()) && sec.id != open);
        let indent = if sec.level == 3 { 16.0 } else { 4.0 };
        let b = row().key(format!("manual-sec-{}", sec.id)).role("option").focusable(true).focus_selected(sec.id == open).checked(sec.id == open).cursor(Cursor::Pointer)
            .label(sec.title.clone()).h(22.0).pl(indent).pr(4.0).radius(4.0).center_y()
            .child(label(sec.title.clone(), if sec.level <= 2 { T_LABEL } else { T_SMALL }, if on { t.text } else { t.text_dim }).truncate());
        items = items.child(on_cmd(if sec.id == open { b.fill(t.control) } else { b.hover(t.control_hover) }, w(W10Cmd::Manual(sec.id.clone()))));
    }
    list = list.child(items);
    let mut body = pane(t, "manual-body", m.section(open).map_or("Manual", |x| x.title.as_str()), None);
    if let Some(h) = &s.w10.context {
        body = body.child(context_card(t, h));
    }
    if let Some(sec) = m.section(open) {
        for (i, b) in sec.blocks.iter().enumerate() {
            body = body.child(block_el(s, t, i, b));
        }
        let guides: Vec<_> = m.sections.iter().filter(|x| x.level == 3 && x.parent == sec.id).collect();
        if !guides.is_empty() {
            let mut r = row().gap(4.0).flex_wrap();
            for g in guides {
                r = r.child(btn(t, format!("manual-guide-{}", g.id), &g.title, format!("Open the guide {}", g.title), w(W10Cmd::Manual(g.id.clone()))));
            }
            body = body.child(r);
        }
    }
    row().key("manual-panel").role("region").label("Manual").grow(1.0).min_h(0.0).w_full().gap(1.0).fill(t.line).child(list).child(body)
}

// ---- the large clock --------------------------------------------------------------------------

const T_CLOCK: rune::TextStyle = rune::TextStyle::new(64.0, 600.0).features("'tnum' 1");
const T_CLOCK2: rune::TextStyle = rune::TextStyle::new(28.0, 500.0).features("'tnum' 1");

pub fn clock_view(s: &App, t: &Theme) -> El {
    col().key("clock-panel").role("region").label("Large clock").grow(1.0).min_h(0.0).w_full().center().gap(4.0).fill(t.panel)
        .child(text("1.1.000").live_text(&s.live.position).font(T_CLOCK).color(t.text).key("clock-position"))
        .child(text("0:00.00").live_text(&s.live.clock).font(T_CLOCK2).color(t.text_dim).key("clock-time"))
        .child(label("bar . beat . tick (or the engine's time format) and min : sec", T_SMALL, t.text_faint))
}

// ---- the track manager ------------------------------------------------------------------------

fn track_row(s: &App, t: &Theme, x: &Value) -> El {
    let id = x["id"].as_str().unwrap_or("").to_string();
    let name = x["name"].as_str().unwrap_or("?").to_string();
    let b = |k: &str, v: bool| if v { k.to_string() } else { String::new() };
    let words = format!("{name} - {} - channel {} - {}% CPU{}{}{}", x["type"].as_str().unwrap_or(""), x["channel"].as_str().or(x["channel"].as_i64().map(|_| "")).unwrap_or("-"),
        x["cpu_percent"].as_f64().map_or("-".into(), |c| format!("{c:.1}")), b(", muted", x["muted"] == true), b(", soloed", x["soloed"] == true), b(", hidden", x["visible"] == false));
    let picked = s.w10.row.as_deref() == Some(id.as_str());
    let tr = |k: &str| json!({"track": id.clone(), k: true});
    let flip = |k: &str, cur: bool| { let mut a = tr(k); a[k] = json!(!cur); a };
    let r = row().key(format!("tm-row-{id}")).role("listitem").label(words.clone()).gap(4.0).center_y().w_full().min_h(26.0).px(4.0).radius(4.0)
        .child(on_cmd(button(t).key(format!("tm-pick-{id}")).label(format!("Pick {name}")).grow(1.0).min_w(0.0).child(label(words, T_BODY, t.text).truncate()), w(W10Cmd::Row(id.clone()))))
        .child(btn(t, format!("tm-mute-{id}"), if x["muted"] == true { "Unmute" } else { "Mute" }, format!("Mute or unmute {name}"), act("track.set_mute", flip("muted", x["muted"] == true), "Mute (track manager)")))
        .child(btn(t, format!("tm-solo-{id}"), if x["soloed"] == true { "Unsolo" } else { "Solo" }, format!("Solo or unsolo {name}"), act("track.set_solo", flip("solo", x["soloed"] == true), "Solo (track manager)")))
        .child(btn(t, format!("tm-vis-{id}"), if x["visible"] == false { "Show" } else { "Hide" }, format!("Hide or show {name}"), act("track.set_visible", flip("visible", x["visible"] != false), "Hide or show (track manager)")))
        .child(btn(t, format!("tm-remove-{id}"), "Remove", format!("Remove {name} (Undo brings it back)"), act("track.remove", json!({"track": id}), "Remove track (track manager)")));
    if picked { r.fill(t.control) } else { r }
}

pub fn tracks_view(s: &App, t: &Theme) -> El {
    let Some(d) = s.engine.desk() else {
        return pane(t, "tm-panel", "Track manager", None).child(note(t, "No engine: the demo has no track manager (start with --engine-bin)."));
    };
    let ov = d.get("track.overview", &json!({}));
    let mut list = pane(t, "tm-list", "Track manager", None).role("list").label("Every track");
    match ov.and_then(|v| v["tracks"].as_array()) {
        Some(rows) => for x in rows {
            list = list.child(track_row(s, t, x));
        },
        None => list = list.child(note(t, d.failure("track.overview", &json!({})).map_or("Reading track.overview ...".into(), |e| format!("track.overview refused: {e}")))),
    }
    let mut side = pane(t, "tm-actions", "Picked track", Some(300.0));
    if let Some(id) = s.w10.row.clone() {
        let rename = text_input(&s.w10.rename, T_BODY).key("tm-rename").single_line().grow(1.0).color(t.text).caret(t.accent, t.accent.alpha(0.3)).label("New name")
            .on_edit(|s: &mut App| &mut s.w10.rename);
        let name = s.w10.rename.text.trim().to_string();
        side = side.child(label(id.clone(), T_SMALL, t.text_dim))
            .child(row().h(26.0).px(6.0).radius(4.0).fill(t.bg).border(1.0, t.line).focus_within_ring(2.0, 0.0, t.accent).child(rename))
            .child(btn(t, "tm-rename-go".into(), "Rename", "Rename the picked track".into(), act("track.rename", json!({"track": id.clone(), "name": name}), "Rename (track manager)")))
            .child(row().gap(4.0).child(btn(t, "tm-up".into(), "Move up", "Move the picked track up".into(), act("track.move", json!({"track": id.clone(), "offset": -1}), "Move track (track manager)")))
                .child(btn(t, "tm-down".into(), "Move down", "Move the picked track down".into(), act("track.move", json!({"track": id, "offset": 1}), "Move track (track manager)"))));
    } else {
        side = side.child(note(t, "Pick a track to rename or move it."));
    }
    side = side.child(btn(t, "tm-show-all".into(), "Show All", "Show every hidden track".into(), act("track.visibility_show_all", json!({}), "Show all tracks")))
        .child(btn(t, "tm-load".into(), "Channel Load", "Open CPU diagnostics: each channel's share of the audio period".into(), Command::Surface(crate::surface_ui::SurfaceCmd::Show(DockTab::Cpu))));
    if let Some((l, why)) = &d.last {
        side = side.child(note(t, match why { Some(e) => format!("{l} refused: {e}"), None => format!("Done: {l}") }));
    }
    let mut panel = row().key("tm-panel").role("region").label("Track manager").grow(1.0).min_h(0.0).w_full().gap(1.0).fill(t.line).child(list).child(side);
    // The picked row's role (instrument, neutral) in a column of its own.
    if let Some(x) = s.w10.row.as_ref().and_then(|id| ov.and_then(|v| v["tracks"].as_array()).into_iter().flatten().find(|x| x["id"] == id.as_str())) {
        panel = panel.child(crate::w10_more::role_part(s, t, pane(t, "tm-role", "Role", Some(240.0)), x));
    }
    panel
}

// ---- layers over the window -------------------------------------------------------------------

/// The floating panel, What's This? and the tool menu, over everything else.
pub fn layer(root: El, s: &App, t: &Theme) -> El {
    let mut root = root;
    if let Some((tab, x, y)) = s.w10.floating {
        let bar = row().key("float-bar").h(26.0).w_full().px(8.0).gap(6.0).center_y().fill(t.bar).cursor(Cursor::Grab)
            .child(label(crate::w10::tab_name(tab), T_STRONG, t.text).grow(1.0))
            .child(btn(t, "float-dock".into(), "Dock", "Put the panel back in the dock".into(), w(W10Cmd::Float)))
            .on_drag(|s: &mut App, d: &mut Drag, _tx: &mut Tx| {
                if d.phase == Phase::Move {
                    if let Some(f) = &mut s.w10.floating {
                        // Kept so the panel (pinned 16 points from the right, 40 from the bottom) fits the smallest window.
                        f.1 = (f.1 + d.dx).clamp(0.0, 400.0);
                        f.2 = (f.2 + d.dy).clamp(0.0, 250.0);
                    }
                }
            });
        root = root.child(col().key("float-panel").role("dialog").label(format!("{} (floating)", crate::w10::tab_name(tab))).pin(Some(x), Some(y), Some(16.0), Some(40.0)).radius(6.0).fill(t.panel).border(1.0, t.line)
            .child(bar).child(col().grow(1.0).min_h(0.0).w_full().scroll(rune::ScrollSpec { stick_bottom: false }).child(crate::dock::body(s, t, tab))));
    }
    if s.w10.tool_menu {
        root = root.child(tool_menu(s, t));
    }
    if let Some(m) = crate::w10_more::tools_menu(s, t) {
        root = root.child(m);
    }
    root = root.children(crate::bus_menu::layer(s, t));
    if s.w10.whats_this {
        root = root.child(el().key("whats-this").pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0)).hit().cursor(Cursor::Pointer).a11y_hidden()
            .on_drag(|_s: &mut App, d: &mut Drag, tx: &mut Tx| {
                if d.phase == Phase::Down {
                    for scope in SCOPES {
                        tx.element_at_in(*scope, d.x, d.y, |s: &mut App, p: Option<rune::Picked>, _tx: &mut Tx| {
                            if s.w10.whats_this {
                                if let Some(k) = p.and_then(|p| crate::w10::picked_key(s, p.key(), p.path())) {
                                    s.run(w(W10Cmd::WhatsThisAt(Some(k))));
                                }
                            }
                        });
                    }
                    tx.element_at(d.x, d.y, |s: &mut App, _p: Option<rune::Picked>, _tx: &mut Tx| {
                        if s.w10.whats_this {
                            s.run(w(W10Cmd::WhatsThisAt(None)));
                        }
                    });
                }
            }));
    }
    root
}

/// The window's parts a What's This? click is looked up in (the layer itself is not one of them).
const SCOPES: &[&str] = &["menu-strip", "transport-strip", "dock", "status-bar"];

fn tool_menu(s: &App, t: &Theme) -> El {
    use crate::arrange_cmd::{ArrCmd, Tool};
    let [mx, my] = crate::roll_tools_ui::menu_at(s);
    let mut m = col().key("tool-menu").role("menu").label("Tools").absolute(mx, my).w(200.0).padding(4.0).gap(1.0).radius(6.0).fill(t.panel).border(1.0, t.line)
        .child(section(t, "Arranger"));
    for tool in [Tool::Select, Tool::Draw, Tool::Knife, Tool::Range, Tool::Audition, Tool::Zoom, Tool::Smart] {
        let on = s.arr.tool == tool;
        let b = row().key(format!("tool-{}", tool.name().to_lowercase())).role("menuitemradio").checked(on).focusable(true).cursor(Cursor::Pointer).h(24.0).px(6.0).radius(4.0).center_y()
            .label(tool.name()).hover(t.control_hover).child(label(tool.name(), T_BODY, t.text));
        m = m.child(b.on_press(move |s: &mut App| {
            s.w10.tool_menu = false;
            s.run(Command::Arr(ArrCmd::Tool(tool)));
        }));
    }
    // W14: the note editor's tools, the menu's second section in the Qt app.
    crate::roll_tools_ui::menu_section(m, s, t)
}

// ---- header, readouts, status ----------------------------------------------------------------

/// The header's project buttons: New, Open (with the recent list), Save, Export.
pub fn header_buttons(s: &App, t: &Theme) -> El {
    let b = |key: &str, ic: &'static rune::Icon, name: &str, c: Command| on_cmd(crate::ui::icon_button(t, ic, name).key(key.to_string()).h(30.0), c);
    let _ = s;
    row().key("header-project").gap(2.0)
        .child(b("hdr-new", &crate::icons::FILE_PLUS, "New project", Command::NewProject))
        .child(b("hdr-open", &crate::icons::FOLDER, "Open project or a recent one", Command::OpenProject))
        .child(b("hdr-save", &crate::icons::SAVE, "Save project", Command::SaveProject))
        .child(b("hdr-export", &crate::icons::IMPORT, "Export (render) the project", Command::Export(crate::export::ExportCmd::Open)))
}

/// The record readout (remaining time on the take folder's volume) when an engine reports it.
pub fn rec_left(s: &App, t: &Theme) -> Option<El> {
    let d = s.engine.desk()?;
    let v = d.get("record.remaining", &json!({}));
    let words = crate::w10::remaining_text(v);
    let help = v.map_or("The engine has not said how much recording time is left".into(), |v| format!("{words} of recording left on {} ({} armed input(s)), at 24-bit per input", v["directory"].as_str().unwrap_or("?"), v["armed_routes"]));
    Some(col().key("rec-left").center().w(52.0).h(34.0).label(format!("Recording time left: {words}")).help(help).child(label(words, T_READOUT, t.text_dim)).child(label("rec left", T_SMALL, t.text_faint)))
}

/// The status bar's Tools button (every platform) and, with an engine, the TASKS button.
pub fn task_indicator(s: &App, t: &Theme) -> Option<El> {
    Some(row().gap(6.0).center_y().child(crate::w10_more::tools_button(s, t)).children(tasks_button(s, t)))
}

/// The status bar's TASKS button: the running count, a press opens Background Tasks.
fn tasks_button(s: &App, t: &Theme) -> Option<El> {
    let d = s.engine.desk()?;
    let v = d.get("task.list", &json!({}));
    let n = v.and_then(|v| v["active"].as_i64()).unwrap_or(0);
    let words = if n > 0 { format!("TASKS {n}") } else { "TASKS".into() };
    let b = button(t).key("task-indicator").h(18.0).px(6.0).label(format!("Background tasks: {n} running")).border(1.0, if n > 0 { t.accent } else { t.line })
        .child(label(words, T_SMALL, if n > 0 { t.text } else { t.text_dim }));
    Some(on_cmd(b, Command::Surface(crate::surface_ui::SurfaceCmd::Show(DockTab::Tasks))))
}

fn field(t: &Theme, key: &'static str, name: &'static str, e: &rune::TextEdit, f: fn(&mut App) -> &mut rune::TextEdit) -> El {
    row().center_y().gap(6.0).child(label(name, T_SMALL, t.text_dim).w(150.0)).child(row().w(90.0).h(24.0).px(6.0).radius(4.0).fill(t.bg).border(1.0, t.line).focus_within_ring(2.0, 0.0, t.accent)
        .child(text_input(e, T_BODY).key(key).single_line().grow(1.0).color(t.text).caret(t.accent, t.accent.alpha(0.3)).label(name).on_edit(f).on_submit(|s: &mut App, _tx: &mut Tx| s.run(w(W10Cmd::UndoKeep)))))
}

/// The undo panel's memory limit and the saved-history settings (W10, under W1's limits).
pub fn undo_extras(s: &App, t: &Theme, left: El) -> El {
    let Some(d) = s.engine.desk() else { return left };
    let get = |k: &str| d.get("settings.get", &json!({"key": k})).and_then(|v| v["value"].as_str()).filter(|v| !v.is_empty()).map(str::to_owned);
    let uh = d.get("project.undo_history", &json!({}));
    let setting = uh.and_then(|v| v["setting"].as_str()).unwrap_or("");
    let mut choice = row().gap(4.0).role("radiogroup").label("Save the undo history with this project");
    for (v, name) in [("default", "As the default"), ("on", "Yes"), ("off", "No")] {
        choice = choice.child(chip(t, format!("chip-undo-save-{v}"), name, format!("Save with this project: {name}"), setting == v, act("project.set_undo_history", json!({"setting": v}), "Save undo history with the project")));
    }
    let persist = get(crate::w10::UNDO_KEYS[0]).as_deref() == Some("1");
    let saved = uh.map_or("Reading project.undo_history ...".to_string(), |v| match v["enabled"].as_bool() {
        Some(true) => format!("Saved with the project: up to {} step(s){}", v["max_steps"], v["saveable_bytes"].as_f64().map_or(String::new(), |b| format!(", {:.1} KB compressed now", b / 1024.0))),
        _ => "Not saved with the project".to_string(),
    });
    left.child(section(t, "Memory and saving"))
        .child(field(t, "undo-mb", "Undo memory (MB)", &s.w10.undo_mb, |s| &mut s.w10.undo_mb))
        .child(row().gap(6.0).child(label("Save with project:", T_SMALL, t.text_dim)).child(choice))
        .child(chip(t, "chip-undo-persist".into(), "All projects", "Save the undo history with every project by default".into(), persist,
            act("settings.set", json!({"key": crate::w10::UNDO_KEYS[0], "value": if persist { "0" } else { "1" }}), "Save undo history by default")))
        .child(field(t, "undo-save-steps", "Saved steps", &s.w10.save_steps, |s| &mut s.w10.save_steps))
        .child(field(t, "undo-save-mb", "Saved size cap (MB)", &s.w10.save_mb, |s| &mut s.w10.save_mb))
        .child(label(format!("Now: saved steps {}, cap {} MB", get(crate::w10::UNDO_KEYS[1]).unwrap_or("20 (default)".into()), get(crate::w10::UNDO_KEYS[2]).unwrap_or("64 (default)".into())), T_SMALL, t.text_dim).key("undo-save-now"))
        .child(label(saved, T_SMALL, t.text_dim).key("undo-saved"))
        .child(btn(t, "undo-keep-apply".into(), "Apply", "Apply the memory limit and the saved-history numbers".into(), w(W10Cmd::UndoKeep)))
}
