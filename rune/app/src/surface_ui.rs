//! The generic command surface in the UI (W1): every engine command, found through the command
//! palette and the dock's Commands panel (a group browser with a filter), with a form generated from
//! its argument schema (`surface_model`), checked before it is sent, its reply shown structured and
//! a refusal shown with the engine's own reason. Commands a dedicated Rune path owns (undo, redo,
//! project files, quit, play/stop) are handed to that path (`surface::dedicated`), so the two never
//! disagree; every other command goes to the engine side (`zene_surface`), which never blocks a frame.

use rune::{Cursor, El, Key, KeyEvent, TextEdit, Tx, col, row, text, text_input};
use serde_json::Value;

use crate::command::Command;
use crate::state::*;
use crate::surface::*;
use crate::surface_model::*;
use crate::theme::*;
use crate::ui::{button, label, on_cmd, section};

/// The UI side of the command surface and the shell panels.
#[derive(Default)]
pub struct SurfaceUi {
    /// The group the browser shows (`None`: the filter's matches across every group).
    pub group: Option<String>,
    pub filter: TextEdit,
    /// The command whose form is shown, its fields, what is typed in each, and each field's refusal.
    pub cmd: Option<String>,
    pub fields: Vec<Field>,
    pub texts: Vec<TextEdit>,
    pub errors: Vec<Option<String>>,
    /// Why the form was not sent, or which Rune path took it.
    pub problem: Option<String>,
    pub note: Option<String>,
    /// The last run sent from the form.
    pub run: Option<u64>,
    /// A command to open once the catalogue has been read (picked before it was), and what was asked
    /// after it (field entries, Send, another panel: a script, or quick hands), replayed in order then.
    pub pending: Option<String>,
    pub queued: Vec<SurfaceCmd>,
    /// Shell panels (`shell_ui.rs`): the workflow name to record, a removal awaiting confirmation,
    /// the undo panel's selected record row and its limit fields.
    pub wf_name: TextEdit,
    pub wf_confirm: Option<String>,
    pub undo_row: Option<usize>,
    pub limit_steps: TextEdit,
    pub limit_ms: TextEdit,
}

#[derive(Clone, Debug, PartialEq)]
pub enum SurfaceCmd {
    /// Show a shell panel in the dock (asks for the catalogue when it is the Commands panel).
    Show(DockTab),
    Group(Option<String>),
    /// Type into the filter (scripts).
    Filter(String),
    /// Open the form of a command.
    Pick(String),
    /// Type into a field of the open form (scripts): (argument name, text).
    Set(String, String),
    Send,
    /// Engine runs from the shell panels (tasks, workflows, undo history): command, arguments, a name.
    Action(String, Value, String),
    /// `control.history_jump` by this many steps (negative: back).
    Jump(i64),
    /// Workflow removal: ask first, then confirm or cancel.
    WfRemove(String),
    WfConfirm(bool),
    /// Record a workflow under the name typed in the Workflows panel; stop recording.
    WfRecord,
    WfStop,
    /// The undo panel's record row (selection).
    UndoRow(usize),
    /// The undo panel's limits, from their fields: steps kept, merge window (ms).
    Limits,
}

impl App {
    pub fn run_surface(&mut self, c: SurfaceCmd) {
        if self.surface_ui.pending.is_some() && !matches!(c, SurfaceCmd::Pick(_)) {
            self.surface_ui.queued.push(c);
            return;
        }
        match c {
            SurfaceCmd::Show(tab) => {
                self.show_dock = true;
                self.dock_tab = tab;
                if tab == DockTab::Commands {
                    self.ask_catalog();
                }
            }
            SurfaceCmd::Group(g) => {
                self.surface_ui.group = g;
                self.ask_catalog();
            }
            SurfaceCmd::Filter(f) => {
                self.surface_ui.filter = TextEdit::new(f);
                self.surface_ui.group = None;
                self.ask_catalog();
            }
            SurfaceCmd::Pick(id) => self.pick_command(&id),
            SurfaceCmd::Set(name, value) => match self.surface_ui.fields.iter().position(|f| f.name == name) {
                Some(i) => self.surface_ui.texts[i] = TextEdit::new(value),
                None => self.status = format!("The open form has no argument '{name}'"),
            },
            SurfaceCmd::Send => self.send_form(),
            SurfaceCmd::Action(cmd, args, name) => self.surface_run(cmd, args, Purpose::Action(name)),
            SurfaceCmd::Jump(steps) => self.surface_run("control.history_jump".into(), serde_json::json!({"steps": steps}), Purpose::Jump),
            c => self.run_shell(c),
        }
    }

    fn ask_catalog(&mut self) {
        if let Err(e) = self.engine.surface_ask(SurfaceAsk::Catalog) {
            self.status = e;
        }
    }

    pub(crate) fn pick_command(&mut self, id: &str) {
        self.ask_catalog();
        self.show_dock = true;
        self.dock_tab = DockTab::Commands;
        let state = self.engine.surface().map(|v| &v.catalog);
        let Some(spec) = self.engine.surface().and_then(|v| v.catalog()).and_then(|c| c.get(id)).cloned() else {
            if matches!(state, Some(CatalogState::NotAsked | CatalogState::Reading)) {
                self.surface_ui.pending = Some(id.to_string());
                self.surface_ui.queued.clear();
                self.status = format!("{id}: reading the engine's command list; its form opens when it is read");
            } else {
                self.status = format!("{id}: the engine has no such command (or its list could not be read)");
            }
            return;
        };
        self.surface_ui.pending = None;
        let ui = &mut self.surface_ui;
        ui.fields = form(&spec);
        ui.texts = ui.fields.iter().map(|_| TextEdit::new("")).collect();
        ui.errors = vec![None; ui.fields.len()];
        ui.problem = None;
        ui.note = None;
        ui.run = None;
        ui.group = Some(spec.group.clone());
        ui.cmd = Some(spec.id.clone());
        self.status = format!("{}: {} argument(s)", spec.title(), ui.fields.len());
    }

    /// Run a command for a panel or the form: one path, never waited for.
    pub fn surface_run(&mut self, cmd: String, args: Value, purpose: Purpose) {
        if let Some(c) = dedicated(&cmd, &args) {
            self.surface_ui.note = Some(format!("{} goes through Rune's own path for it (the same as its menu item), so its state and history stay one.", title_of(&cmd)));
            self.run(c);
            return;
        }
        let form = purpose == Purpose::Form;
        match self.engine.surface_ask(SurfaceAsk::Run { cmd: cmd.clone(), args, purpose }) {
            Ok(seq) => {
                if form {
                    self.surface_ui.run = Some(seq);
                }
                self.status = format!("{} sent to the engine (nothing waits for its answer)", title_of(&cmd));
            }
            Err(e) => {
                if form {
                    self.surface_ui.problem = Some(e.clone());
                }
                self.status = e;
            }
        }
    }

    fn send_form(&mut self) {
        let Some(cmd) = self.surface_ui.cmd.clone() else {
            self.status = "Pick a command first (the Commands panel or the palette)".into();
            return;
        };
        let ui = &mut self.surface_ui;
        let texts: Vec<String> = ui.texts.iter().map(|t| t.text.clone()).collect();
        ui.errors = vec![None; ui.fields.len()];
        ui.note = None;
        match build_args(&ui.fields, &texts) {
            Err(errs) => {
                let first = errs[0].1.clone();
                ui.problem = Some(format!("Not sent: {} argument(s) refused before sending. {first}", errs.len()));
                for (i, e) in errs {
                    ui.errors[i] = Some(e);
                }
                self.status = format!("Not sent: {first}");
            }
            Ok(args) => {
                ui.problem = None;
                let purpose = if cmd == "control.history_jump" { Purpose::Jump } else { Purpose::Form };
                self.surface_run(cmd, args, purpose);
            }
        }
    }
}

/// Engine commands the palette offers for a query (after the menu actions), at most `cap`.
pub fn palette_engine(s: &App, query: &str, cap: usize) -> Vec<String> {
    s.engine.surface().and_then(|v| v.catalog()).map(|c| c.search(query).into_iter().take(cap).map(|c| c.id.clone()).collect()).unwrap_or_default()
}

/// The palette's line about the engine's commands while they are not listed (`None`: listed or no engine).
pub fn palette_note(s: &App) -> Option<String> {
    match &s.engine.surface()?.catalog {
        CatalogState::Ready(c) => Some(format!("Engine commands ({} in {} groups) follow the menu actions; Enter opens a command's form.", c.commands.len(), c.groups.len())),
        CatalogState::Failed(e) => Some(format!("The engine's command list could not be read: {e}")),
        _ => Some("Reading the engine's command list ...".into()),
    }
}

/// One engine command's palette row.
pub fn palette_row(s: &App, t: &Theme, id: &str, on: bool) -> El {
    let spec = s.engine.surface().and_then(|v| v.catalog()).and_then(|c| c.get(id));
    let (title, sum) = spec.map_or((title_of(id), String::new()), |c| (c.title(), c.summary()));
    let pick = id.to_string();
    let r = row().key(format!("pal-cmd-{id}")).role("option").focus_selected(on).label(format!("{title}, engine command {id}: {sum}")).center_y().gap(10.0).h(34.0).px(10.0).radius(5.0).cursor(Cursor::Pointer)
        .child(col().grow(1.0).min_w(0.0)
            .child(label(title, T_STRONG, t.text))
            .child(label(format!("Engine > {id}  {sum}"), T_SMALL, t.text_faint).truncate()));
    let r = if on { r.fill(t.control).border(1.0, t.accent) } else { r.hover(t.control_hover) };
    r.on_press(move |s: &mut App| {
        s.palette = None;
        s.run(Command::Surface(SurfaceCmd::Pick(pick.clone())));
    })
}

fn cmd(c: SurfaceCmd) -> Command {
    Command::Surface(c)
}

/// The dock's Commands panel: groups, the commands of one group (or the filter's matches), the form.
pub fn view(s: &App, t: &Theme) -> El {
    let body = row().key("commands-panel").role("region").label("Engine commands").grow(1.0).min_h(0.0).w_full().gap(1.0).fill(t.line);
    let Some(v) = s.engine.surface() else {
        return body.child(col().grow(1.0).h_full().padding(14.0).fill(t.panel).child(label("The engine's commands are not available in the demo: there is no engine (start with --engine-bin).", T_BODY, t.text_dim).wrap()));
    };
    let Some(cat) = v.catalog() else {
        let words = match &v.catalog {
            CatalogState::Failed(e) => format!("The engine's command list could not be read: {e}"),
            _ => "Reading the engine's command list (control.commands_list) ...".into(),
        };
        return body.child(col().grow(1.0).h_full().padding(14.0).fill(t.panel).child(label(words, T_BODY, t.text_dim).wrap().key("commands-loading")));
    };
    body.child(groups_column(s, t, cat)).child(commands_column(s, t, cat)).child(form_column(s, t, v, cat))
}

fn column(t: &Theme, key: &str, title: &str, w: Option<f32>) -> El {
    let c = col().key(key.to_string()).h_full().min_h(0.0).padding(8.0).gap(4.0).fill(t.panel).scroll(rune::ScrollSpec { stick_bottom: false }).child(section(t, title));
    match w {
        Some(w) => c.w(w),
        None => c.grow(1.0).min_w(0.0),
    }
}

fn item(t: &Theme, key: String, name: String, on: bool, c: SurfaceCmd) -> El {
    let b = row().key(key).center_y().h(24.0).px(6.0).radius(4.0).role("option").focus_selected(on).checked(on).focusable(true).cursor(Cursor::Pointer).label(name.clone())
        .child(label(name, if on { T_STRONG } else { T_BODY }, t.text).truncate());
    on_cmd(if on { b.fill(t.control) } else { b.hover(t.control_hover) }, cmd(c))
}

fn groups_column(s: &App, t: &Theme, cat: &Catalog) -> El {
    let mut list = col().key("commands-groups").role("listbox").label("Command groups").gap(1.0);
    for (g, n) in &cat.groups {
        let on = s.surface_ui.group.as_deref() == Some(g);
        list = list.child(item(t, format!("cg-{g}"), format!("{g} ({n})"), on, SurfaceCmd::Group(Some(g.clone()))));
    }
    column(t, "commands-groups-col", &format!("{} groups", cat.groups.len()), Some(170.0)).child(list)
}

fn commands_column(s: &App, t: &Theme, cat: &Catalog) -> El {
    let filter = text_input(&s.surface_ui.filter, T_BODY).key("commands-filter").single_line().grow(1.0).color(t.text).caret(t.accent, t.accent.alpha(0.3)).label("Filter engine commands")
        .placeholder("Filter, e.g. \"tempo\"", t.text_faint)
        .on_edit(|s: &mut App| &mut s.surface_ui.filter)
        .on_input_change(|s: &mut App, _tx: &mut Tx| s.surface_ui.group = None);
    let picked: Vec<&CommandSpec> = match (&s.surface_ui.group, s.surface_ui.filter.text.trim()) {
        (Some(g), _) => cat.in_group(g).collect(),
        (None, q) if !q.is_empty() => cat.search(q),
        _ => Vec::new(),
    };
    let mut list = col().key("commands-list").role("listbox").label("Engine commands").gap(1.0);
    for c in picked.iter().take(200) {
        let on = s.surface_ui.cmd.as_deref() == Some(c.id.as_str());
        list = list.child(item(t, format!("cc-{}", c.id), c.id.clone(), on, SurfaceCmd::Pick(c.id.clone())));
    }
    if picked.is_empty() {
        list = list.child(label("Pick a group, or type in the filter.", T_SMALL, t.text_faint).wrap());
    }
    column(t, "commands-list-col", &format!("{} commands", cat.commands.len()), Some(250.0))
        .child(row().center_y().h(26.0).px(6.0).radius(4.0).fill(t.bg).border(1.0, t.line).focus_within_ring(2.0, 0.0, t.accent).child(filter))
        .child(list)
}

fn form_column(s: &App, t: &Theme, v: &SurfaceView, cat: &Catalog) -> El {
    let c = column(t, "commands-form", "Form", None);
    let Some(spec) = s.surface_ui.cmd.as_deref().and_then(|id| cat.get(id)) else {
        return c.child(label("Pick a command to see its form. Every engine command has one, generated from the engine's own description of its arguments.", T_SMALL, t.text_faint).wrap());
    };
    let say = |e: El, words: String, color: rune::Color, key: &str| e.child(text(words).font(T_SMALL).color(color).w_full().wrap().key(key.to_string()));
    let mut c = c.child(label(format!("{}  ({})", spec.title(), spec.id), T_STRONG, t.text).key("form-title"));
    c = say(c, spec.description.clone(), t.text_dim, "form-description");
    let effect = if spec.mutating { "Changes the project: one engine undo step; Undo names it." } else { "Reads or acts without an undo step." };
    c = say(c, effect.into(), t.text_faint, "form-effect");
    if !spec.requires.is_empty() {
        c = say(c, format!("The engine declares it needs {}.", spec.requires_words()), t.solo, "form-requires");
    }
    for (i, f) in s.surface_ui.fields.iter().enumerate() {
        c = c.child(field_view(s, t, i, f));
    }
    if s.surface_ui.fields.is_empty() {
        c = say(c, "It takes no arguments.".into(), t.text_faint, "form-noargs");
    }
    let send = on_cmd(button(t).key("form-send").h(28.0).px(14.0).label(format!("Send {}", spec.id)).fill(t.accent).child(label("Send", T_STRONG, t.on_accent)), cmd(SurfaceCmd::Send));
    c = c.child(row().gap(8.0).child(send));
    if let Some(p) = &s.surface_ui.problem {
        c = say(c, p.clone(), t.mute, "form-problem");
    }
    if let Some(n) = &s.surface_ui.note {
        c = say(c, n.clone(), t.text_dim, "form-note");
    }
    if let Some(run) = s.surface_ui.run.and_then(|r| v.run(r)) {
        c = c.child(outcome(t, run));
    }
    c
}

fn outcome(t: &Theme, run: &Run) -> El {
    let mut o = col().key("form-outcome").role("status").label(run.sentence()).gap(2.0).w_full().padding(6.0).radius(5.0).border(1.0, t.line)
        .child(label(run.sentence(), T_LABEL, if matches!(run.state, RunState::Failed { .. }) { t.mute } else { t.text }).wrap().key("form-outcome-line"));
    match &run.state {
        RunState::Done(v) => {
            for (i, l) in reply_lines(v, 40).into_iter().enumerate() {
                o = o.child(label(l, T_NUM_SMALL, t.text_dim).key(format!("form-reply-{i}")));
            }
        }
        RunState::Running => {
            o = o.child(label("A long job keeps only its own connection busy. If the engine lists it as a task, Background tasks shows it and can cancel it.", T_SMALL, t.text_faint).wrap());
        }
        _ => {}
    }
    o
}

fn field_view(s: &App, t: &Theme, i: usize, f: &Field) -> El {
    let head = format!("{}{}", f.name, if f.required { " (required)" } else { "" });
    let mut c = col().key(format!("form-field-{}", f.name)).gap(2.0).w_full().child(label(head, T_LABEL, t.text));
    c = match &f.kind {
        FieldKind::Bool => c.child(chips(s, t, i, f, &["true".to_string(), "false".to_string()])),
        FieldKind::Choice(opts) => c.child(chips(s, t, i, f, opts)),
        kind => {
            let mut c = c.child(input(s, t, i, f, matches!(kind, FieldKind::Json)));
            if let FieldKind::Id(k) = kind {
                c = c.child(id_chips(s, t, i, f, *k));
            }
            c
        }
    };
    c = c.child(text(f.rule()).font(T_SMALL).color(t.text_faint).w_full().wrap());
    if let Some(Some(e)) = s.surface_ui.errors.get(i) {
        c = c.child(text(e.clone()).font(T_SMALL).color(t.mute).w_full().wrap().key(format!("form-error-{}", f.name)));
    }
    c
}

fn input(s: &App, t: &Theme, i: usize, f: &Field, multi: bool) -> El {
    let Some(edit) = s.surface_ui.texts.get(i) else { return row() };
    let mut inp = text_input(edit, T_BODY).key(format!("form-{}", f.name)).grow(1.0).color(t.text).caret(t.accent, t.accent.alpha(0.3)).label(format!("{}: {}", f.name, f.rule()))
        .on_edit(move |s: &mut App| if i < s.surface_ui.texts.len() { &mut s.surface_ui.texts[i] } else { &mut s.scratch })
        .on_input_key(|s: &mut App, ev: &KeyEvent, tx: &mut Tx| {
            if ev.key == Key::Escape {
                tx.blur();
                return true;
            }
            let _ = s;
            false
        });
    if !multi {
        inp = inp.single_line().on_submit(|s: &mut App, _tx: &mut Tx| s.run(cmd(SurfaceCmd::Send)));
    }
    row().center_y().min_h(26.0).px(6.0).radius(4.0).fill(t.bg).border(1.0, t.line).focus_within_ring(2.0, 0.0, t.accent).w_full().child(inp)
}

fn chips(s: &App, t: &Theme, i: usize, f: &Field, opts: &[String]) -> El {
    let cur = s.surface_ui.texts.get(i).map_or(String::new(), |e| e.text.clone());
    let mut r = row().gap(4.0).flex_wrap().role("radiogroup").label(f.name.clone());
    let mut all: Vec<(String, String)> = Vec::new();
    if !f.required {
        all.push((String::new(), "not given".into()));
    }
    all.extend(opts.iter().map(|o| (o.clone(), match o.as_str() { "true" => "on".to_string(), "false" => "off".to_string(), x => x.to_string() })));
    for (value, name) in all {
        let on = cur == value;
        let key = format!("chip-form-{}-{}", f.name, if value.is_empty() { "unset" } else { value.as_str() });
        let b = button(t).key(key).h(24.0).px(8.0).label(format!("{}: {name}", f.name)).checked(on);
        let b = if on { b.fill(t.accent).child(label(name, T_LABEL, t.on_accent)) } else { b.border(1.0, t.line).child(label(name, T_LABEL, t.text)) };
        let (fname, v) = (f.name.clone(), value.clone());
        r = r.child(on_cmd(b, cmd(SurfaceCmd::Set(fname, v))));
    }
    r
}

fn id_chips(s: &App, t: &Theme, i: usize, f: &Field, k: IdKind) -> El {
    let ids = s.engine.surface().map(|v| v.ids.as_slice()).unwrap_or_default();
    let typed = s.surface_ui.texts.get(i).map_or("", |e| e.text.as_str()).to_lowercase();
    let mut r = row().gap(4.0).flex_wrap().role("group").label(format!("{} from the project", id_words(k)));
    for (kind, id, name) in ids.iter().filter(|x| x.0 == k || (k == IdKind::Target && matches!(x.0, IdKind::Track | IdKind::Channel))).filter(|x| typed.is_empty() || x.1.to_lowercase().contains(&typed) || x.2.to_lowercase().contains(&typed)).take(24) {
        let _ = kind;
        let b = button(t).key(format!("pick-{}-{id}", f.name)).h(22.0).px(6.0).label(format!("{name} ({id})")).border(1.0, t.line).child(label(format!("{name} ({id})"), T_SMALL, t.text));
        r = r.child(on_cmd(b, cmd(SurfaceCmd::Set(f.name.clone(), id.clone()))));
    }
    r
}

/// A script line `surface.<verb> ...`: `surface.show commands|tasks|history|workflows|cpu`,
/// `surface.filter TEXT`, `surface.pick ID`, `surface.set NAME TEXT`, `surface.send`, `surface.jump N`.
pub fn parse(id: &str, rest: &str) -> Result<SurfaceCmd, String> {
    let rest = rest.trim();
    Ok(match id {
        "surface.show" => SurfaceCmd::Show(match rest {
            "commands" => DockTab::Commands,
            "tasks" => DockTab::Tasks,
            "history" => DockTab::History,
            "workflows" => DockTab::Workflows,
            "cpu" => DockTab::Cpu,
            x => return Err(format!("surface.show: no panel '{x}'")),
        }),
        "surface.filter" => SurfaceCmd::Filter(rest.into()),
        "surface.pick" => SurfaceCmd::Pick(rest.into()),
        "surface.set" => {
            let (n, v) = rest.split_once(char::is_whitespace).unwrap_or((rest, ""));
            SurfaceCmd::Set(n.into(), v.trim().into())
        }
        "surface.send" => SurfaceCmd::Send,
        "surface.jump" => SurfaceCmd::Jump(rest.parse().map_err(|e| format!("surface.jump: {e}"))?),
        _ => return Err(format!("unknown command: {id}")),
    })
}

/// Once a frame: a command picked before the catalogue was read opens now that it is.
pub fn open_pending(s: &mut App) {
    if s.surface_ui.pending.is_some() && s.engine.surface().is_some_and(|v| v.catalog().is_some()) {
        if let Some(id) = s.surface_ui.pending.take() {
            s.pick_command(&id);
            for c in std::mem::take(&mut s.surface_ui.queued) {
                s.run_surface(c);
            }
        }
    }
}
