//! The Studio tab (wave 3, W12): the engine's live and outward-facing workflows the Qt app keeps in
//! Edit > Live Code, Edit > Collaborate, the arranger's Sync toggle, Edit > MIDI Clock, Edit > MPE
//! Input, Project tools > Customise (Mackie Control, OSC), the Launcher menu's controller bindings, and
//! the automation ramp and per-sample switches; and Help > Accessibility Check for Rune's own tree.
//! Views are `studio_ui.rs` (live code, collaborate, sync and clock) and `studio_ui2.rs` (controllers
//! and OSC, ramps and tuning, the accessibility check, plug-in folders), `studio_artic.rs` (the
//! articulation map) and `studio_theme.rs` (Preferences > Colours).
//!
//! **Reads** go through the desk link (one read mechanism, `zene_desk.rs`): the shown view names them
//! (`wants`), nothing is read while the tab is hidden, and every answered act or `project_changed`
//! makes them stale. **Acts** are engine commands sent as runs of the command surface
//! (`SurfaceAsk::Run`): one connection each, never waited for, named in the journal from the
//! catalogue's `mutating` flag and the one `step_rules` list (so Undo names and unwinds them one engine
//! step at a time), the reply kept for the view's result line (an invite to copy, a spoken level, a
//! schedule's source). Refusals are shown in the engine's words; typed values are checked against the
//! engine's schema before anything is sent, never clamped.
//!
//! **Nothing here reaches beyond this machine on its own.** Hosting a session asks first (as the Qt
//! app's prompt does) and only then sends `consent: true`; Link, the MIDI clock, the control surface
//! and OSC act only when pressed; the OSC address starts as 127.0.0.1.

use rune::TextEdit;
use serde_json::{Value, json};

use crate::command::Command;
use crate::state::*;
use crate::surface::{Purpose, RunState, SurfaceAsk};

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum View {
    #[default]
    Live,
    Collab,
    Sync,
    Control,
    Ramps,
    Access,
    /// The selected instrument track's articulation map (`studio_artic.rs`).
    Artic,
}

/// (view, script name, title).
pub const VIEWS: &[(View, &str, &str)] = &[
    (View::Live, "live", "Live Code"),
    (View::Collab, "collab", "Collaborate"),
    (View::Sync, "sync", "Sync and MIDI Clock"),
    (View::Control, "control", "Controllers and OSC"),
    (View::Ramps, "ramps", "Ramps and Tuning"),
    (View::Access, "access", "Accessibility Check"),
    (View::Artic, "artic", "Articulations"),
];

pub const NO_ENGINE: &str = "Live code, collaboration, sync, controllers and OSC are the engine's: the demo's simulation has none (start with --engine-bin)";

/// What the UI keeps for the Studio tab: its view, typing, choices, the Lua being written and the
/// newest run of each section. Everything else is the engine's answer.
#[derive(Default)]
pub struct StudioUi {
    pub view: View,
    pub editing: Option<String>,
    pub edit: TextEdit,
    pub texts: Vec<(String, String)>,
    pub choices: Vec<(String, String)>,
    /// The live-code editor's Lua.
    pub source: TextEdit,
    /// The schedule whose source is being read into the editor.
    pub loading: Option<String>,
    /// The newest run of each section: (section, run seq).
    pub runs: Vec<(String, u64)>,
    /// The Host question is open (hosting opens a network port: asked first).
    pub ask_host: bool,
    /// The newest accessibility check of Rune's own tree.
    pub audit: Option<crate::audit::Report>,
    /// A check was asked for: the next drawn frame runs it (`audit::on_frame`).
    pub audit_asked: bool,
    /// What the announcements last saw (`speech.rs`).
    pub seen: crate::speech::Seen,
    /// The user's own theme colours, from the engine's newest `theme.get` (`studio_theme.rs`).
    pub colours: Vec<(String, rune::Color)>,
}

impl StudioUi {
    pub fn text(&self, key: &str) -> &str {
        self.texts.iter().find(|t| t.0 == key).map_or("", |t| t.1.as_str())
    }
    pub fn set_text(&mut self, key: &str, v: &str) {
        self.texts.retain(|t| t.0 != key);
        self.texts.push((key.to_string(), v.to_string()));
    }
    pub fn choice(&self, slot: &str) -> Option<&str> {
        self.choices.iter().find(|c| c.0 == slot).map(|c| c.1.as_str())
    }
    pub fn choose(&mut self, slot: &str, v: &str) {
        self.choices.retain(|c| c.0 != slot);
        self.choices.push((slot.to_string(), v.to_string()));
    }
    pub fn run_of(&self, sec: &str) -> Option<u64> {
        self.runs.iter().find(|r| r.0 == sec).map(|r| r.1)
    }
}

#[derive(Clone, Debug, PartialEq)]
pub enum StudioCmd {
    /// Show the tab (at a view).
    Show(Option<View>),
    /// One engine command with fixed arguments, from section `sec`.
    Run { sec: String, cmd: String, args: Value, label: String },
    /// An action whose arguments come from the typed fields (`plan`): (action, argument).
    Do(String, String),
    Edit(Option<(String, String)>),
    Submit(String),
    /// A typed value set directly (scripts and tests).
    Set(String, String),
    Choose(String, String),
    /// Hosting: `false` asks, `true` is the answer Yes.
    Host(bool),
    /// The answer No to the hosting question.
    HostNo,
    /// Run the accessibility check of Rune's own tree at the next frame.
    Audit,
    /// Say the selected channel's level (`meter.speak`) through Rune's announcements.
    SayLevel,
}

pub fn cmd(c: StudioCmd) -> Command {
    Command::Studio(c)
}

/// A button's engine command.
pub fn run(sec: &str, c: &str, args: Value, label: &str) -> Command {
    cmd(StudioCmd::Run { sec: sec.into(), cmd: c.into(), args, label: label.into() })
}

pub fn act(a: &str, arg: &str) -> Command {
    cmd(StudioCmd::Do(a.into(), arg.into()))
}

/// Script lines: `studio.show VIEW`, `studio.run CMD JSON`, `studio.do ACTION [ARG]`, `studio.set KEY TEXT`,
/// `studio.choose SLOT VALUE`, `studio.source LUA`, `studio.host`, `studio.audit`.
pub fn parse(id: &str, rest: &str) -> Result<Command, String> {
    let rest = rest.trim();
    let (first, tail) = rest.split_once(char::is_whitespace).unwrap_or((rest, ""));
    Ok(cmd(match id {
        "studio.show" => StudioCmd::Show(Some(VIEWS.iter().find(|v| v.1 == first).ok_or(format!("no Studio view '{first}'"))?.0)),
        "studio.run" => StudioCmd::Run { sec: first.split('.').next().unwrap_or("").into(), cmd: first.into(), args: serde_json::from_str(tail.trim()).map_err(|e| format!("studio.run {first}: {e}"))?, label: crate::desk::title(first) },
        "studio.do" => StudioCmd::Do(first.into(), tail.trim().into()),
        "studio.set" => StudioCmd::Set(first.into(), tail.trim().into()),
        "studio.choose" => StudioCmd::Choose(first.into(), tail.trim().into()),
        "studio.source" => StudioCmd::Set("lc.source".into(), rest.into()),
        "studio.host" => StudioCmd::Host(true),
        "studio.audit" => StudioCmd::Audit,
        _ => return Err(format!("unknown command: {id}")),
    }))
}

/// A typed integer checked against the engine's schema range for `cmd`'s `arg`; refused, never clamped.
pub fn int_arg(s: &App, text: &str, what: &str, c: &str, arg: &str) -> Result<i64, String> {
    let v: i64 = text.trim().parse().map_err(|_| format!("'{text}' is not a whole number for {what}"))?;
    let (lo, hi) = crate::proj::range(s.engine.surface().and_then(|v| v.catalog()), c, arg);
    if lo.is_some_and(|lo| (v as f64) < lo) || hi.is_some_and(|hi| (v as f64) > hi) {
        return Err(format!("{what} {v} is outside {}..{}: not sent", lo.unwrap_or(f64::MIN), hi.unwrap_or(f64::MAX)));
    }
    Ok(v)
}

/// The engine's enumeration for `cmd`'s argument (from the one catalogue; empty until it is read).
pub fn choices(s: &App, c: &str, arg: &str) -> Vec<String> {
    s.engine.desk().map(|d| d.choices(c, arg)).unwrap_or_default()
}

/// The reads the shown view needs (none while the tab is hidden).
pub fn wants(s: &App) -> Vec<(String, Value)> {
    if !s.show_dock || s.dock_tab != DockTab::Studio {
        return Vec::new();
    }
    let plain = |l: &[&str]| l.iter().map(|c| (c.to_string(), json!({}))).collect::<Vec<_>>();
    let mut w = match s.studio.view {
        View::Live => plain(&["livecode.get_state"]),
        View::Collab => plain(&["collab.get_state"]),
        View::Sync => plain(&["link.get_state", "clock.get_state", "midi.device_list"]),
        View::Control => plain(&["session.bindings", "session.command_bindings", "surface.mcu_ports", "surface.mcu_state", "osc.get_state", "device.mpe_get_state", "midi.reconnect_status"]),
        View::Ramps => {
            let mut w = plain(&["automation.switches", "modulator.get_state", "mts.get_state"]);
            w.push(("automation.ramp_get".into(), json!({"include_block_mode": true})));
            w
        }
        View::Access => Vec::new(),
        View::Artic => crate::studio_artic::wants(s),
    };
    if let Some(id) = &s.studio.loading {
        w.push(("livecode.get_source".into(), json!({"id": id})));
    }
    w
}

/// The newest run of section `sec`: its state, if it is still kept.
pub fn outcome<'a>(s: &'a App, sec: &str) -> Option<&'a crate::surface::Run> {
    let seq = s.studio.run_of(sec)?;
    s.engine.surface()?.runs.iter().find(|r| r.seq == seq)
}

/// Once a frame: a schedule's source that arrived goes into the editor; a spoken level is announced.
pub fn follow(s: &mut App) -> Option<String> {
    if let Some(id) = s.studio.loading.clone() {
        let args = json!({"id": id});
        let got = s.engine.desk().and_then(|d| d.get("livecode.get_source", &args).map(|v| Ok(v.clone())).or_else(|| d.failure("livecode.get_source", &args).map(|f| Err(f.to_string()))));
        match got {
            Some(Ok(v)) => {
                s.studio.source = TextEdit::new(v["source"].as_str().unwrap_or(""));
                s.studio.set_text("lc.id", &id);
                s.studio.set_text("lc.budget", &v["budget"].as_i64().unwrap_or(0).to_string());
                s.studio.choose("lc.hook", v["hook"].as_str().unwrap_or("bar"));
                s.studio.loading = None;
                s.status = format!("Loaded the source of '{id}' into the editor");
            }
            Some(Err(why)) => {
                s.studio.loading = None;
                s.status = format!("Load Source: the engine refused: {why}");
            }
            None => {}
        }
    }
    let r = outcome(s, "speak")?;
    let RunState::Done(v) = &r.state else { return None };
    let words = v["spoken"].as_str()?.to_string();
    let seq = r.seq;
    s.studio.runs.retain(|x| !(x.0 == "speak" && x.1 == seq));
    Some(words)
}

impl App {
    fn studio_send(&mut self, sec: &str, c: &str, args: Value, label: &str) {
        match self.engine.surface_ask(SurfaceAsk::Run { cmd: c.into(), args, purpose: Purpose::Action(label.into()) }) {
            Ok(seq) => {
                self.studio.runs.retain(|r| r.0 != sec);
                self.studio.runs.push((sec.to_string(), seq));
                self.status = format!("{label}: sent to the engine");
            }
            Err(e) => self.status = e,
        }
    }

    pub fn run_studio(&mut self, c: StudioCmd) {
        if self.engine.desk().is_none() && !matches!(c, StudioCmd::Show(_) | StudioCmd::Audit | StudioCmd::Set(..) | StudioCmd::Edit(_)) {
            self.status = NO_ENGINE.into();
            return;
        }
        match c {
            StudioCmd::Show(v) => {
                if let Some(v) = v {
                    self.studio.view = v;
                    self.show_dock = true;
                    self.dock_tab = DockTab::Studio;
                } else {
                    self.show_tab(DockTab::Studio);
                }
            }
            StudioCmd::Run { sec, cmd, args, label } => self.studio_send(&sec, &cmd, args, &label),
            StudioCmd::Do(a, arg) => match crate::studio_plan::plan(self, &a, &arg) {
                Ok(Some((sec, c, args, label))) => self.studio_send(&sec, c, args, &label),
                Ok(None) => {}
                Err(e) => self.status = e,
            },
            StudioCmd::Edit(None) => self.studio.editing = None,
            StudioCmd::Edit(Some((key, text))) => {
                self.studio.edit = TextEdit::new(&text);
                self.studio.edit.focused = true;
                self.studio.editing = Some(key);
            }
            StudioCmd::Submit(key) => {
                if self.studio.editing.as_deref() == Some(key.as_str()) {
                    self.studio.editing = None;
                    let text = self.studio.edit.text.clone();
                    self.studio.set_text(&key, &text);
                    // A typed table cell is its own action: Enter sends it (articulations, theme colours).
                    let cell = [("ar.", "ar.name", "ar.cell"), ("th.", "th.file", "th.set")].into_iter().find(|c| key.starts_with(c.0) && key != c.1);
                    if let Some((_, _, action)) = cell {
                        self.run_studio(StudioCmd::Do(action.into(), key));
                    }
                }
            }
            StudioCmd::Set(key, text) if key == "lc.source" => self.studio.source = TextEdit::new(&text),
            StudioCmd::Set(key, text) => self.studio.set_text(&key, &text),
            StudioCmd::Choose(slot, v) => self.studio.choose(&slot, &v),
            StudioCmd::Host(false) => self.studio.ask_host = true,
            StudioCmd::HostNo => {
                self.studio.ask_host = false;
                self.status = "Not hosting: nothing was opened".into();
            }
            StudioCmd::Host(true) => {
                self.studio.ask_host = false;
                match crate::studio_plan::plan(self, "collab.host", "") {
                    Ok(Some((sec, c, args, label))) => self.studio_send(&sec, c, args, &label),
                    Ok(None) => {}
                    Err(e) => self.status = e,
                }
            }
            StudioCmd::Audit => {
                self.studio.audit_asked = true;
                self.studio.view = View::Access;
                self.show_dock = true;
                self.dock_tab = DockTab::Studio;
            }
            StudioCmd::SayLevel => match crate::desk_ui::selected_channel(self) {
                Some((_, ch, _)) => self.studio_send("speak", "meter.speak", json!({"channel": ch}), "Say Level"),
                None => self.status = "Say Level: select a track or mixer strip first (its channel's level is spoken)".into(),
            },
        }
    }
}
