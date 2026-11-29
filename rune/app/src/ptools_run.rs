//! What each Tools panel action does (wave 3, W11; `ptools.rs` has the rules): checked here, then one
//! engine command on the command surface's runner, a form opened filled in, or a question first.

use serde_json::{Value, json};

use crate::ptools::*;
use crate::ptools_lists::{self as lists, ListSpec};
use crate::state::*;
use crate::surface::{Purpose, SurfaceAsk, dedicated};
use crate::surface_ui::SurfaceCmd;

/// A value as the generic form's field text (strings bare, the rest as JSON).
fn as_text(v: &Value) -> String {
    match v {
        Value::String(s) => s.clone(),
        v => v.to_string(),
    }
}

impl App {
    pub fn run_ptools(&mut self, c: PtCmd) {
        if self.engine.surface().is_none() && !matches!(c, PtCmd::Show(_)) {
            self.status = NO_TOOLS.into();
            return;
        }
        match c {
            PtCmd::Show(v) => {
                self.show_dock = true;
                self.dock_tab = DockTab::Tools;
                if v.is_some() {
                    self.ptools.view = v;
                }
            }
            PtCmd::List(id) => {
                self.run_ptools(PtCmd::Show(Some(PtView::Lists)));
                if self.ptools.list != Some(id) {
                    self.ptools.list = Some(id);
                    self.ptools.row = None;
                    self.ptools.find.clear();
                }
            }
            PtCmd::Row(i) => self.ptools.row = Some(i),
            PtCmd::Find(f) => {
                self.ptools.find = f;
                self.ptools.row = None;
            }
            PtCmd::Act(i) => self.row_act(i),
            PtCmd::Extra(i) => self.list_extra(i),
            PtCmd::Confirm(yes) => {
                if let Some(q) = self.ptools.confirm.take() {
                    if yes {
                        self.pt_send(q.cmd, q.args, q.label, q.show);
                    } else {
                        self.status = format!("{}: nothing was done", q.label);
                    }
                }
            }
            PtCmd::Choice(i, v) => self.choose(i, &v),
            PtCmd::Entry(i) => self.entry(i),
            c => self.run_ptools2(c),
        }
    }

    /// The project's saved file, as the lists' `$file`.
    fn pt_file(&self) -> Option<String> {
        self.engine.file_info().and_then(|i| i.file).map(|f| f.display().to_string())
    }

    /// Run `cmd` for this panel: on the runner (its own connection, never waited for), named in the
    /// journal when it makes an undo step; a command a Rune path owns goes through that path.
    pub fn pt_send(&mut self, cmd: String, args: Value, label: String, show: bool) {
        if dedicated(&cmd, &args).is_some() {
            self.surface_run(cmd, args, Purpose::Action(label));
            return;
        }
        match self.engine.surface_ask(SurfaceAsk::Run { cmd: cmd.clone(), args, purpose: Purpose::Action(label.clone()) }) {
            Ok(seq) => {
                self.ptools.ran(seq, label.clone(), show);
                self.status = format!("{label}: sent to the engine (nothing waits for its answer)");
            }
            Err(e) => self.status = e,
        }
    }

    /// Open `cmd`'s form with `args` filled in (the Qt menu's "..." entries open the command's form).
    fn pt_form(&mut self, cmd: &str, args: &Value) {
        self.run_surface(SurfaceCmd::Pick(cmd.to_string()));
        if let Some(o) = args.as_object() {
            for (k, v) in o {
                if !v.is_null() {
                    self.run_surface(SurfaceCmd::Set(k.clone(), as_text(v)));
                }
            }
        }
        self.status = format!("{}: its form is open in the Commands panel, filled in; Send runs it", crate::surface_model::title_of(cmd));
    }

    fn list_now(&self) -> Option<(&'static ListSpec, Vec<Value>)> {
        let l = self.ptools.list.and_then(lists::find)?;
        let args = lists::list_args(l, self.pt_file().as_deref(), &self.ptools.find);
        let v = self.engine.proj()?.get(l.list, &args)?;
        let rows = lists::rows(l, v);
        let cols = lists::columns(l, &rows);
        let find = if l.filter_arg.is_some() { "" } else { self.ptools.find.as_str() };
        Some((l, rows.into_iter().filter(|r| lists::matches(r, &cols, find)).collect()))
    }

    fn row_act(&mut self, i: usize) {
        let Some((l, rows)) = self.list_now() else { return self.status = "The list has not been read yet".into() };
        let Some(act) = l.actions.get(i).copied() else { return };
        let Some(row) = self.ptools.row.and_then(|r| rows.get(r)).cloned() else {
            return self.status = format!("{}: pick a row of the {} first", act.label.trim_end_matches("..."), l.title);
        };
        let args = lists::act_args(&act, &row, self.pt_file().as_deref());
        let label = format!("{}: {}", l.title, act.label.trim_end_matches("..."));
        if act.ask {
            return self.pt_form(act.cmd, &args);
        }
        if act.confirm {
            let name = lists::columns(l, std::slice::from_ref(&row)).first().map(|c| lists::cell(&row[c.as_str()])).unwrap_or_default();
            let caution = if act.cmd == "project.open" { " It replaces the open project, and its unsaved changes are lost." } else { " It cannot be taken back here." };
            self.ptools.confirm = Some(Ask { text: format!("{} \"{name}\"?{caution}", act.label.trim_end_matches("...")), cmd: act.cmd.into(), args, label, show: act.show });
            return;
        }
        self.pt_send(act.cmd.into(), args, label, act.show);
    }

    fn list_extra(&mut self, i: usize) {
        let Some(l) = self.ptools.list.and_then(lists::find) else { return };
        let Some(e) = l.extras.get(i).copied() else { return };
        let args = lists::args_of(e.fixed, self.pt_file().as_deref());
        let label = format!("{}: {}", l.title, e.label.trim_end_matches("..."));
        if e.ask {
            return self.pt_form(e.cmd, &args);
        }
        if e.confirm {
            self.ptools.confirm = Some(Ask { text: format!("{} ({})? It cannot be taken back.", e.label, l.title), cmd: e.cmd.into(), args, label, show: true });
            return;
        }
        // Reads under a list (scan progress, folders, organised plug-ins) are shown in the results.
        let show = !self.engine.surface().and_then(|v| v.catalog()).and_then(|c| c.get(e.cmd)).is_some_and(|s| s.mutating);
        self.pt_send(e.cmd.into(), args, label, show || e.cmd == "crash.upload_report");
    }

    /// The engine's values for a switch: its schema's enum, or on/off for a boolean.
    pub fn choice_values(&self, c: &Choice) -> Vec<String> {
        let cat = self.engine.surface().and_then(|v| v.catalog());
        let Some(spec) = cat.and_then(|k| k.get(c.cmd)) else { return Vec::new() };
        let Some((_, s)) = spec.args.props.iter().find(|p| p.0 == c.key) else { return Vec::new() };
        if !s.choices.is_empty() {
            return s.choices.iter().map(|v| v.as_str().map_or_else(|| v.to_string(), String::from)).collect();
        }
        if s.types.iter().any(|t| t == "boolean") { vec!["on".into(), "off".into()] } else { Vec::new() }
    }

    fn choose(&mut self, i: usize, v: &str) {
        let Some(c) = CHOICES.get(i) else { return };
        let values = self.choice_values(c);
        if !values.iter().any(|x| x == v) {
            return self.status = format!("{}: \"{v}\" is not one of the engine's values ({})", c.label, values.join(", "));
        }
        let value = match v {
            "on" => json!(true),
            "off" => json!(false),
            v => json!(v),
        };
        self.pt_send(c.cmd.into(), json!({c.key: value}), format!("{}: {v}", c.label), false);
    }

    fn entry(&mut self, i: usize) {
        let Some(e) = ENTRIES.get(i).copied() else { return };
        let mut args = lists::args_of(e.fixed, None);
        if matches!(e.cmd, "plugin.open_file" | "sample.generate") {
            let Some(t) = self.focus_track() else { return self.status = format!("{}: select a track first", e.label.trim_end_matches("...")) };
            args[if e.cmd == "sample.generate" { "track" } else { "target" }] = json!(format!("trk-{t}"));
        }
        if let Some((cmd, field)) = e.defaults {
            let cur = self.engine.proj().and_then(|p| p.get(cmd, &json!({}))).cloned().unwrap_or(Value::Null);
            let mut cur = if field.is_empty() { cur } else { cur[field].clone() };
            if let Some(o) = cur.as_object_mut() {
                o.remove("file");
                // Only what the command takes is filled in (a report carries more than its arguments).
                let takes: Vec<String> = self.engine.surface().and_then(|v| v.catalog()).and_then(|c| c.get(e.cmd)).map(|s| s.args.props.iter().map(|p| p.0.clone()).collect()).unwrap_or_default();
                o.retain(|k, _| takes.contains(k));
                for (k, v) in o.iter() {
                    args[k.as_str()] = v.clone();
                }
            }
        }
        if e.ask {
            return self.pt_form(e.cmd, &args);
        }
        self.pt_send(e.cmd.into(), args, e.label.trim_end_matches("...").into(), e.show);
    }
}
