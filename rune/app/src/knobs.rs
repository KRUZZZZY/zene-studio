//! W17: knobs drawn from an engine's own rows, for the command pairs that publish them alike:
//! a track's own parameters (`track.param_list` / `track.param_set`, `track_window.rs`) and a song
//! controller's (`songcontroller.list` / `songcontroller.param_set`, `ctl_rack.rs`); and for a device of a
//! rack's parallel chain (`rack.get_state` / `plugin.param_set`, `cards_ui.rs`). A row is
//! `{param, display_name, type: float|int|bool, value, min, max, step, default?, automated?, choices?, file?}`;
//! nothing about any one parameter is written here but that three of them are keys of the keyboard. An LFO's
//! shapes and multipliers are named by the engine's `choices` alone: an engine that sends none has a number there.
//!
//! - A **float or int** is a knob: drag up or down (Shift: fine), arrows (Shift: one engine step),
//!   Enter or its number to type a value, double-click, Delete or Reset for the row's `default`.
//! - A **bool** is a switch. A row with **`choices`** (its value is the index) is a radio group; more
//!   than [`FEW`] of them open as a list from the chosen one's name. An LFO's wave has a **`file`** too, the user
//!   wave's: it is chosen beside "User wave" (`songcontroller.wave_set`, `track.lfo_wave_set`), file and shape one step.
//! - **One turn, one undo step.** A drag sends its values while it moves, as a mixer fader does (one request
//!   in flight, the newest value next), and is heard. The engine merges a run on one knob into one step while
//!   the values come less than 400 ms apart; a knob held still for longer opens a second engine step (a value
//!   sent again changes nothing and keeps no run open, measured), so the turn is one step of the UI's own
//!   history, and one Undo takes all of it back. Escape puts back the value it had.
//! - **What is drawn is the engine's value.** The one exception is the time between an edit and the
//!   read that answers it: the value sent is drawn (and is what the next arrow counts from) until the
//!   engine's own is back. A refused value goes back to the engine's with the reason said.

use rune::{Cursor, Drag, El, Phase, Tx, canvas, el, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::{DeskCmd, DeskView};
use crate::desk_ui::{act, btn, chip};
use crate::state::*;
use crate::theme::*;
use crate::ui::label;

/// Choices shown side by side; a longer list is opened.
pub const FEW: usize = 9;

/// A knob being turned, and the newest value sent, by [`Owner::key`].
#[derive(Default)]
pub struct KnobUi {
    /// (key, value when the drag began, value now).
    pub drag: Option<(String, f64, f64)>,
    /// Whether the drag has sent a value.
    streamed: bool,
    sent: Option<(String, f64)>,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    Float,
    Int,
    Bool,
}

#[derive(Clone, Debug, PartialEq)]
pub struct Row {
    pub param: String,
    pub name: String,
    pub kind: Kind,
    pub value: f64,
    pub min: f64,
    pub max: f64,
    pub step: f64,
    pub default: Option<f64>,
    pub automated: bool,
    pub choices: Vec<String>,
    /// An LFO's wave knob: the file of its user wave, empty for none.
    pub file: Option<String>,
}

/// "Range import" of `tuning.range_import`: for the rows the engine gives no display name.
fn last_word(param: &str) -> String {
    let w = param.rsplit('.').next().unwrap_or(param).replace('_', " ");
    let mut c = w.chars();
    c.next().map(|f| f.to_uppercase().collect::<String>() + c.as_str()).unwrap_or_default()
}

impl Row {
    pub fn parse(v: &Value) -> Option<Row> {
        let param = v["param"].as_str()?.to_string();
        Some(Row {
            name: v["display_name"].as_str().filter(|n| !n.is_empty()).map_or_else(|| last_word(&param), String::from),
            kind: match v["type"].as_str() { Some("bool") => Kind::Bool, Some("int") => Kind::Int, _ => Kind::Float },
            value: v["value"].as_f64()?,
            min: v["min"].as_f64().unwrap_or(0.0),
            max: v["max"].as_f64().unwrap_or(1.0),
            step: v["step"].as_f64().unwrap_or(0.0),
            default: v["default"].as_f64(),
            automated: v["automated"] == true,
            choices: v["choices"].as_array().map_or_else(Vec::new, |c| c.iter().map(|c| c.as_str().map_or(c.to_string(), String::from)).collect()),
            file: v["file"].as_str().map(String::from),
            param,
        })
    }

    /// The parameters that are keys of the keyboard: shown and typed as notes too.
    fn is_key(&self) -> bool {
        matches!(self.param.as_str(), "basenote" | "firstkey" | "lastkey")
    }

    /// A value as this row shows it: the choice's name, On / Off, or the number at the step's precision.
    pub fn text(&self, v: f64) -> String {
        if let Some(c) = self.choices.get(v.round().max(0.0) as usize) {
            return c.clone();
        }
        if self.kind == Kind::Bool {
            return if v >= 0.5 { "On" } else { "Off" }.into();
        }
        if self.is_key() {
            return crate::rack_ui::note_name(v as i64);
        }
        if v == -1.0 && self.param.starts_with("midi.") {
            return "Off".into();
        }
        let digits = if self.kind == Kind::Int || self.step >= 1.0 { 0 } else if self.step <= 0.0 { 3 } else { (-self.step.log10() - 1e-6).ceil().clamp(0.0, 4.0) as usize };
        let s = format!("{v:.digits$}");
        if s.trim_start_matches(['-', '0', '.']).is_empty() { s.trim_start_matches('-').to_string() } else { s }
    }

    /// `v` moved by `n` arrow steps: an engine step for a whole number or with `fine`, else about a
    /// hundredth of the range in whole engine steps. Kept inside the range.
    pub fn stepped(&self, v: f64, n: f64, fine: bool) -> f64 {
        let hundredth = (self.max - self.min) / 100.0;
        let by = match self.kind {
            Kind::Float if self.step <= 0.0 => hundredth,
            Kind::Float if !fine => (hundredth / self.step).round().max(1.0) * self.step,
            Kind::Float => self.step,
            _ => 1.0,
        };
        self.tidy(v + n * by)
    }

    /// Free of the 32-bit noise of the engine's own steps, whole for a whole-number knob, in range.
    fn tidy(&self, v: f64) -> f64 {
        let v = if self.kind == Kind::Float { (v * 1e5).round() / 1e5 } else { v.round() };
        v.clamp(self.min, self.max)
    }

    fn at_default(&self, v: f64) -> bool {
        self.default.is_none_or(|d| (d - v).abs() < 1e-6)
    }
}

/// The rows of a `params` list.
pub fn rows(v: &Value) -> Vec<Row> {
    v["params"].as_array().into_iter().flatten().filter_map(Row::parse).collect()
}

/// Whose knob it is: what the one command is, and the read that shows it.
#[derive(Clone, Debug, PartialEq)]
pub enum Owner {
    /// A track (`trk-<n>`; the Pattern Editor's own too) and its name.
    Track(String, String),
    /// A song controller by its place in the list, and its name.
    Controller(i64, String),
    /// A device of a rack's parallel chain or of a Pattern Editor track: its channel or track, its id and its name.
    Device(String, String, String),
}

/// A device's own parameters as rows (`rack.get_state`'s `device_list`: `{index, name, type: number|boolean, ..}`).
pub fn device_rows(dev: &Value) -> Vec<Row> {
    let row = |p: &Value| Row::parse(&json!({"param": p["index"].to_string(), "display_name": p["name"], "type": if p["type"] == "boolean" { "bool" } else { "float" },
        "value": p["value"], "min": p["min"], "max": p["max"], "step": p["step"]}));
    dev["parameters"].as_array().into_iter().flatten().filter(|p| p["read_only"] != true).filter_map(row).collect()
}

/// A device by its target's read: any chain of a channel's rack, or a track's instrument (`inst`) or effect.
pub fn device_of<'a>(d: &'a DeskView, target: &str, id: &str) -> Option<&'a Value> {
    if target.starts_with("ch-") {
        return rack_device(d.get("rack.get_state", &json!({"channel": target}))?, id).map(|x| x.1);
    }
    let chain = &d.get("dsp.get_state", &json!({"target": target}))?["chains"][0];
    if id == "inst" { chain.get("instrument") } else { chain["devices"].as_array()?.iter().find(|x| x["id"] == id) }
}

/// A device of any chain of a rack, and its chain's number.
pub fn rack_device<'a>(rack: &'a Value, id: &str) -> Option<(i64, &'a Value)> {
    rack["chains"].as_array()?.iter().find_map(|k| Some((k["chain"].as_i64()?, k["device_list"].as_array()?.iter().find(|x| x["id"] == id)?)))
}

impl Owner {
    /// The knob's element key and typed-field key start with this; the track or controller, then the parameter.
    pub fn key(&self, param: &str) -> String {
        match self {
            Owner::Track(id, _) => format!("knob:{id}:{param}"),
            Owner::Controller(i, _) => format!("knob:ctl-{i}:{param}"),
            Owner::Device(ch, id, _) => format!("knob:{ch}/{id}:{param}"),
        }
    }
    pub fn name(&self) -> &str {
        match self { Owner::Track(_, n) | Owner::Controller(_, n) | Owner::Device(_, _, n) => n }
    }
    fn args(&self, param: &str, v: f64) -> (&'static str, Value, &'static str) {
        set_args(&match self { Owner::Track(id, _) => id.clone(), Owner::Controller(i, _) => format!("ctl-{i}"), Owner::Device(ch, id, _) => format!("{ch}/{id}") }, param, v)
    }
    fn set(&self, param: &str, v: f64) -> Command {
        let (cmd, args, label) = self.args(param, v);
        act(cmd, args, label)
    }
    /// The read whose answer shows this owner's knobs.
    fn read(&self) -> (&'static str, Value) {
        match self {
            Owner::Track(id, _) => ("track.param_list", json!({"track": id})),
            Owner::Controller(..) => ("songcontroller.list", json!({})),
            Owner::Device(ch, ..) if ch.starts_with("ch-") => ("rack.get_state", json!({"channel": ch})),
            Owner::Device(t, ..) => ("dsp.get_state", json!({"target": t})),
        }
    }
}

fn set_args(owner: &str, param: &str, v: f64) -> (&'static str, Value, &'static str) {
    // A whole number goes out as one, as the other panels send theirs.
    let v = if v.fract() == 0.0 { json!(v as i64) } else { json!(v) };
    if let Some((ch, id)) = owner.split_once('/') {
        return ("plugin.param_set", json!({"target": ch, "plugin": id, "index": param.parse::<i64>().unwrap_or(-1), "value": v}), "Device Parameter");
    }
    match owner.strip_prefix("ctl-") {
        Some(i) => ("songcontroller.param_set", json!({"index": i.parse::<i64>().unwrap_or(-1), "param": param, "value": v}), "Controller Knob"),
        None => ("track.param_set", json!({"track": owner, "param": param, "value": v}), "Track Knob"),
    }
}

/// The typed field of a knob: `knob:OWNER:PARAM:KIND:MIN:MAX`.
fn field(o: &Owner, r: &Row) -> String {
    let kind = if r.is_key() { "key" } else if r.kind == Kind::Float { "float" } else { "int" };
    format!("{}:{kind}:{}:{}", o.key(&r.param), r.min, r.max)
}

/// A submitted knob field: its one command, or why the text is refused (never clamped or rounded).
pub fn field_act(parts: &[&str], text: &str) -> Result<(&'static str, Value, &'static str), String> {
    let [_, owner, param, kind, lo, hi] = parts else { return Err("not a knob's field".into()) };
    let range = (lo.parse().unwrap_or(0.0), hi.parse().unwrap_or(0.0));
    let v = if *kind == "key" { f64::from(crate::roll_edit::parse_pitch(text)?) } else { crate::desk::parse_in(text, "the value", range.0, range.1)? };
    if *kind == "int" && v.fract() != 0.0 {
        return Err(format!("{text} is not a whole number: not sent"));
    }
    Ok(set_args(owner, param, v))
}

/// The value to draw and count from (the module comment's rule).
fn shown(s: &App, o: &Owner, r: &Row) -> f64 {
    let key = o.key(&r.param);
    if let Some(d) = s.desk.knob.drag.as_ref().filter(|d| d.0 == key) {
        return d.2;
    }
    let (cmd, args) = o.read();
    let waiting = s.engine.desk().is_some_and(|d| !d.settled(cmd, &args));
    s.desk.knob.sent.as_ref().filter(|x| waiting && x.0 == key).map_or(r.value, |x| x.1)
}

/// The command and the step's name when `cmd` is one of a knob's own acts: its values are one step a turn.
pub fn own_act(cmd: &str, label: &str) -> Option<(&'static str, &'static str)> {
    [("track.param_set", "Track Knob"), ("songcontroller.param_set", "Controller Knob"), ("plugin.param_set", "Device Parameter")].into_iter().find(|x| *x == (cmd, label))
}

impl App {
    /// A knob's whole edit (a key step, a typed value, a switch, a choice): one value, one step.
    pub fn knob_act(&mut self, cmd: &'static str, args: &Value, label: &'static str) {
        match self.engine.knob_stream(cmd, args.clone(), label, true) {
            Ok(()) => {
                self.record_engine_step(label);
                self.status = format!("{label}: sent");
            }
            Err(e) => self.status = e,
        }
    }

    /// The knob being turned has a new value: sent now or as soon as the last one is answered.
    fn knob_turn(&mut self, o: &Owner, r: &Row, v: f64) {
        let (cmd, args, label) = o.args(&r.param, v);
        match self.engine.knob_stream(cmd, args, label, false) {
            Ok(()) => self.desk.knob.streamed = true,
            Err(e) => self.status = e,
        }
    }

    /// The knob is let go (`back`: the drag was cancelled, its first value goes back).
    fn knob_let_go(&mut self, o: &Owner, r: &Row, back: bool) {
        let Some((key, from, now)) = self.desk.knob.drag.take() else { return };
        if !std::mem::take(&mut self.desk.knob.streamed) {
            return;
        }
        let v = if back { from } else { now };
        let (cmd, args, label) = o.args(&r.param, v);
        let sent = if back { self.engine.knob_stream(cmd, args, label, true) } else { self.engine.knob_end() };
        self.record_engine_step(label);
        self.desk.knob.sent = Some((key, v));
        self.status = match sent {
            Err(e) => e,
            Ok(()) if back => format!("{} is back at {}", r.name, r.text(v)),
            Ok(()) => format!("{} of {}: {} (one undo step)", r.name, o.name(), r.text(v)),
        };
    }
}

fn send(s: &mut App, o: &Owner, r: &Row, v: f64) {
    if (v - shown(s, o, r)).abs() < 1e-9 {
        s.status = if v <= r.min || v >= r.max { format!("{} is at the end of its range ({})", r.name, r.text(v)) } else { format!("{} is {} already", r.name, r.text(v)) };
        return;
    }
    s.desk.knob.sent = Some((o.key(&r.param), v));
    s.run(o.set(&r.param, v));
}

fn reset(s: &mut App, o: &Owner, r: &Row) {
    match r.default {
        Some(d) => send(s, o, r, d),
        None => s.status = format!("The engine names no default for {}", r.name),
    }
}

/// The row as the engine reports it now (a handler runs after the view that made it).
fn live(s: &App, o: &Owner, r: &Row) -> Row {
    let (cmd, args) = o.read();
    let now = s.engine.desk().and_then(|d| Some((d, d.get(cmd, &args)?))).and_then(|(d, v)| match o {
        Owner::Track(..) => rows(v).into_iter().find(|x| x.param == r.param),
        Owner::Controller(i, _) => rows(&v["controllers"][usize::try_from(*i).ok()?]).into_iter().find(|x| x.param == r.param),
        Owner::Device(t, id, _) => device_of(d, t, id).and_then(|x| device_rows(x).into_iter().find(|x| x.param == r.param)),
    });
    Row { choices: r.choices.clone(), ..now.unwrap_or_else(|| r.clone()) }
}

fn arc(a0: f32, a1: f32) -> Vec<[f32; 2]> {
    (0..=24).map(|k| { let a = a0 + (a1 - a0) * k as f32 / 24.0; [20.0 + 15.0 * a.cos(), 20.0 + 15.0 * a.sin()] }).collect()
}

fn knob(s: &App, t: &Theme, o: &Owner, r: &Row) -> El {
    let key = o.key(&r.param);
    let v = shown(s, o, r);
    let text = r.text(v);
    let frac = if r.max > r.min { ((v - r.min) / (r.max - r.min)).clamp(0.0, 1.0) as f32 } else { 0.0 };
    let (a0, a1) = (0.75 * std::f32::consts::PI, 2.25 * std::f32::consts::PI);
    // From the default's place, or the low end: a panning of 0 draws no arc.
    let from = r.default.filter(|_| r.min < 0.0).map_or(0.0, |d| ((d.clamp(r.min, r.max) - r.min) / (r.max - r.min).max(1e-9)) as f32);
    let (lo, hi) = (from.min(frac), from.max(frac));
    let turn = |x: f32| a0 + (a1 - a0) * x;
    let tip = turn(frac);
    let face = rune::Shape::new().stroke(arc(a0, a1), 3.0, t.line).stroke(arc(turn(lo), turn(hi)), 3.0, t.accent)
        .stroke(vec![[20.0 + 6.0 * tip.cos(), 20.0 + 6.0 * tip.sin()], [20.0 + 12.0 * tip.cos(), 20.0 + 12.0 * tip.sin()]], 2.0, t.text);
    let who = format!("{} of {}", r.name, o.name());
    let (o1, r1, o2, r2, o3, r3, o4, r4) = (o.clone(), r.clone(), o.clone(), r.clone(), o.clone(), r.clone(), o.clone(), r.clone());
    let fld = field(o, r);
    let start = if r.is_key() { r.text(v) } else { crate::plugins::num(v) };
    let k = el().key(key.clone()).size(40.0, 40.0).role("slider").label(who.clone()).a11y_value(text.clone())
        .range_value(v, r.min, r.max).range_step((r.stepped(r.min, 1.0, false) - r.min).abs()).focusable(true).focus_ring(2.0, 1.0, t.accent).cursor(Cursor::ResizeRow)
        .help(format!("{who}: {text} ({} to {}){}. Drag up or down (Shift: fine), arrows step (Shift: fine), Home and End go to the ends, Enter types a value{}", r.text(r.min), r.text(r.max), if r.automated { ", automated" } else { "" }, if r.default.is_some() { ", Delete or a double-click resets it" } else { "" }))
        .child(canvas(face).absolute(0.0, 0.0).size(40.0, 40.0).inert())
        .on_step(move |s: &mut App, n: i32, tx: &mut Tx| {
            let now = live(s, &o1, &r1);
            let v = now.stepped(shown(s, &o1, &now), f64::from(n), tx.mods().shift);
            send(s, &o1, &now, v);
        })
        .on_key(move |s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| match ev.key {
            rune::Key::Enter => {
                s.run(Command::Desk(DeskCmd::Edit(Some((fld.clone(), start.clone())))));
                true
            }
            // Taken here: Home is also a chord of the app's (Return to Start), which would go first.
            rune::Key::Home | rune::Key::End => {
                let now = live(s, &o4, &r4);
                send(s, &o4, &now, if ev.key == rune::Key::End { now.max } else { now.min });
                true
            }
            rune::Key::Delete | rune::Key::Backspace => {
                let now = live(s, &o2, &r2);
                reset(s, &o2, &now);
                true
            }
            _ => false,
        })
        .on_drag(move |s: &mut App, g: &mut Drag, tx: &mut Tx| {
            match g.phase {
                Phase::Down if g.clicks == 2 => {
                    let now = live(s, &o3, &r3);
                    reset(s, &o3, &now);
                }
                Phase::Down => {
                    let v = shown(s, &o3, &r3);
                    s.desk.knob.streamed = false;
                    s.desk.knob.drag = Some((key.clone(), v, v));
                }
                Phase::Move => {
                    if let Some(d) = s.desk.knob.drag.as_mut() {
                        let per = if tx.mods().shift { 600.0 } else { 150.0 };
                        let v = d.1 - f64::from(g.dy) / per * (r3.max - r3.min);
                        let on_step = if r3.step > 0.0 { r3.min + ((v - r3.min) / r3.step).round() * r3.step } else { v };
                        let v = r3.tidy(on_step);
                        if v != std::mem::replace(&mut d.2, v) {
                            s.knob_turn(&o3, &r3, v);
                        }
                    }
                }
                Phase::Up => s.knob_let_go(&o3, &r3, g.cancelled()),
            }
            tx.instant();
        });
    let num = crate::desk_ui::value(s, t, field(o, r), &who, text, if r.is_key() { r.text(v) } else { crate::plugins::num(v) }, 62.0);
    let mut c = rune::col().w(84.0).gap(1.0).items_center().child(k)
        .child(label(if r.automated { format!("{} (auto)", r.name) } else { r.name.clone() }, T_SMALL, t.text).truncate().max_w(82.0)).child(num);
    if !r.at_default(v) {
        c = c.child(reset_btn(t, o, r));
    }
    c
}

fn reset_btn(t: &Theme, o: &Owner, r: &Row) -> El {
    let d = r.default.unwrap_or_default();
    let (o1, r1) = (o.clone(), r.clone());
    crate::ui::on_do(crate::ui::button(t).key(format!("{}-reset", o.key(&r.param))).h(TARGET).label(format!("Reset {} of {} to {}", r.name, o.name(), r.text(d))).help(format!("Back to {}", r.text(d))).child(label("Reset", T_SMALL, t.text_dim)),
        move |s| { let now = live(s, &o1, &r1); reset(s, &o1, &now) })
}

fn selector(s: &App, t: &Theme, o: &Owner, r: &Row) -> El {
    let key = o.key(&r.param);
    let cur = shown(s, o, r).round() as usize;
    let who = format!("{} of {}", r.name, o.name());
    let open = s.desk.choice("knob-list") == Some(key.as_str());
    let mut c = rune::col().w_full().gap(2.0);
    let mut head = row().gap(4.0).center_y().flex_wrap().child(label(r.name.clone(), T_SMALL, t.text_dim).w(84.0));
    let few = r.choices.len() <= FEW;
    if !few {
        head = head.child(chip(t, key.clone(), &r.text(cur as f64), format!("{who}: {}. Press to {} the {} choices", r.text(cur as f64), if open { "close" } else { "list" }, r.choices.len()), open,
            Command::Desk(DeskCmd::Choose { slot: "knob-list".into(), value: if open { String::new() } else { key.clone() } })));
    }
    if !r.at_default(cur as f64) {
        head = head.child(reset_btn(t, o, r));
    }
    c = c.child(head);
    if few || open {
        let mut g = row().w_full().gap(2.0).flex_wrap().key(format!("{key}-choices")).role("radiogroup").label(who.clone());
        for (i, name) in r.choices.iter().enumerate() {
            g = g.child(chip(t, format!("{key}-{i}"), name, format!("{}: {name}", r.name), i == cur, if i == cur { Command::Desk(DeskCmd::Say(format!("{} is {name} already", r.name))) } else { o.set(&r.param, i as f64) }));
        }
        c = c.child(g);
    }
    match wave_file(s, t, o, r) {
        Some(w) => c.child(w),
        None => c,
    }
}

/// The user wave of an LFO: its file, and the chosen audio file loaded as another. Shown once "User wave" is the shape.
fn wave_file(s: &App, t: &Theme, o: &Owner, r: &Row) -> Option<El> {
    let file = r.file.as_deref()?;
    let on = r.choices.get(r.value.round().max(0.0) as usize).is_some_and(|c| c == "User wave");
    if !on && file.is_empty() {
        return None;
    }
    let (cmd, args) = match o {
        Owner::Track(id, _) => ("track.lfo_wave_set", json!({"track": id, "param": r.param})),
        Owner::Controller(i, _) => ("songcontroller.wave_set", json!({"index": i})),
        Owner::Device(..) => return None,
    };
    let with = |f: &str| { let mut a = args.clone(); a["file"] = json!(f); a };
    let (key, chosen, who) = (o.key(&r.param), crate::drum_ui::chosen(s), format!("{} of {}", r.name, o.name()));
    let name = if file.is_empty() { "none" } else { file.rsplit(['/', '\\']).next().unwrap_or(file) };
    let load = if chosen.is_empty() { Command::Desk(DeskCmd::Say("Choose an audio file first".into())) } else { act(cmd, with(&chosen), "User Wave") };
    let mut acts = row().gap(3.0).flex_wrap().child(btn(t, format!("{key}-load"), "Load the chosen file", format!("Load the chosen audio file as the user wave, {who}"), load));
    if !file.is_empty() {
        acts = acts.child(btn(t, format!("{key}-none"), "Remove wave", format!("Take the user wave {name} off, {who}"), act(cmd, with(""), "User Wave")));
    }
    Some(rune::col().gap(3.0).child(label(format!("User wave: {name}"), T_SMALL, t.text).key(format!("{key}-file"))).child(crate::drum_ui::file_row(s, t, &format!("{key}-pick"))).child(acts))
}

/// One row as its control.
pub fn control(s: &App, t: &Theme, o: &Owner, r: &Row) -> El {
    if r.kind == Kind::Bool {
        let on = shown(s, o, r) >= 0.5;
        return chip(t, o.key(&r.param), &format!("{} {}", r.name, if on { "on" } else { "off" }), format!("{} of {}", r.name, o.name()), on, o.set(&r.param, if on { 0.0 } else { 1.0 }));
    }
    if !r.choices.is_empty() { selector(s, t, o, r) } else { knob(s, t, o, r) }
}

/// Rows laid out: the switches, the knobs, then the selectors.
pub fn group(s: &App, t: &Theme, o: &Owner, rs: &[Row]) -> El {
    // W19: in MIDI learn each has its button (`learn.rs`).
    let learn = |r: &Row| crate::learn::buttons(s, t, &o.key(&r.param), &format!("{} of {}", r.name, o.name()), &crate::learn::place_of(o, &r.param));
    let (mut sw, mut kn, mut se) = (row().w_full().gap(3.0).flex_wrap(), row().w_full().gap(4.0).flex_wrap(), rune::col().w_full().gap(4.0));
    for r in rs {
        let mut c = control(s, t, o, r);
        if let Some(l) = learn(r) {
            c = rune::col().gap(2.0).child(c).child(l);
        }
        match r {
            r if r.kind == Kind::Bool => sw = sw.child(c),
            r if !r.choices.is_empty() => se = se.child(c),
            _ => kn = kn.child(c),
        }
    }
    rune::col().w_full().gap(6.0).child(sw).child(kn).child(se)
}

/// Whether the engine has the command (from its catalogue; false until that is read).
pub fn has(d: &DeskView, cmd: &str) -> bool {
    d.commands.iter().any(|c| c == cmd)
}

/// A button for a command the engine may not have: without it the reason is said, nothing is sent.
pub fn btn_if(t: &Theme, d: &DeskView, cmd: &str, key: String, text: &str, name: String, c: Command) -> Option<El> {
    has(d, cmd).then(|| btn(t, key, text, name, c))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn r(param: &str, kind: &str, v: f64, lo: f64, hi: f64, step: f64) -> Row {
        Row::parse(&json!({"param": param, "display_name": "X", "type": kind, "value": v, "min": lo, "max": hi, "step": step, "default": v})).unwrap()
    }

    #[test]
    fn knob_rows_step_show_and_take_typed_values_by_the_engines_own_metadata() {
        // The engine's 32-bit steps, as it sends them.
        let vol = r("vol", "float", 100.0, 0.0, 200.0, 0.10000000149011612);
        assert_eq!((vol.stepped(100.0, 1.0, false), vol.stepped(100.0, 1.0, true), vol.stepped(199.0, 5.0, false)), (102.0, 100.1, 200.0));
        assert_eq!((vol.text(55.04), vol.text(-0.01)), ("55.0".to_string(), "0.0".to_string()));
        let speed = r("speed", "float", 2.0, 0.009999999776482582, 20.0, 9.999999747378752e-05);
        assert_eq!((speed.text(2.0), speed.stepped(0.01, -1.0, false)), ("2.0000".to_string(), speed.min)); // never below the engine's own minimum
        let range = r("pitchrange", "int", 1.0, 1.0, 60.0, 1.0);
        assert_eq!((range.stepped(1.0, 3.0, false), range.text(4.0)), (4.0, "4".to_string()));
        assert_eq!(r("basenote", "int", 69.0, 0.0, 127.0, 1.0).text(69.0), "A4");
        // Typed: one command, or refused with the reason.
        let typed = |o: &Owner, row: &Row, text: &str| { let k = field(o, row); field_act(&k.split(':').collect::<Vec<_>>(), text) };
        let (lead, lfo) = (Owner::Track("trk-9".into(), "Lead".into()), Owner::Controller(2, "LFO".into()));
        assert_eq!(typed(&lead, &vol, "55.5").unwrap(), ("track.param_set", json!({"track": "trk-9", "param": "vol", "value": 55.5}), "Track Knob"));
        assert_eq!(typed(&lfo, &speed, "4").unwrap(), ("songcontroller.param_set", json!({"index": 2, "param": "speed", "value": 4}), "Controller Knob"));
        assert_eq!(typed(&lead, &r("env.vol.lfo.attack", "float", 0.0, 0.0, 2.0, 0.001), "1.5").unwrap().1["param"], "env.vol.lfo.attack");
        assert_eq!(typed(&lead, &r("basenote", "int", 69.0, 0.0, 127.0, 1.0), "C4").unwrap().1["value"], 60);
        assert!(typed(&lead, &vol, "201").unwrap_err().contains("outside 0..200"));
        assert!(typed(&lead, &range, "2.5").unwrap_err().contains("not a whole number"));
        assert!(typed(&lead, &vol, "loud").unwrap_err().contains("not a number"));
    }
}
