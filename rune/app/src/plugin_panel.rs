//! The plug-in panel (Q050-515): a device's own editor window, opened from here, and the generic
//! parameter list every device has. Rules in `plugins.rs`; the engine side in `zene_plugins.rs`.
//!
//! Shown in the inspector under the selected strip's chains (`fx_panel.rs`): an instrument track's
//! instrument first, then each effect when its parameters are shown. Every control is a `Command`
//! (`Command::Plugin`, or the mixer's `SetParam` for a single step), so keys, scripts and the pointer
//! take one path.

use rune::{Cursor, Drag, El, Phase, Tx, col, el, icon, row};

use crate::command::Command;
use crate::icons;
use crate::mixer_model::{DeviceView, ParamView, param_text};
use crate::plugins::{PluginCmd, PluginsView, dragged, filtered, position, stepped};
use crate::state::*;
use crate::theme::*;
use crate::ui::{button, entry, icon_button, label, on_cmd, toggle};

/// The parameter slider's width (the drag's scale: its whole travel is the parameter's range).
pub const SLIDER_W: f32 = 150.0;
/// Past this many parameters the list shows a name filter.
const FILTER_FROM: usize = 8;

fn cmd(c: PluginCmd) -> Command {
    Command::Plugin(c)
}

/// What can be said about `target`/`plugin`'s own editor, and the buttons for it.
fn editor_controls(s: &App, t: &Theme, pv: Option<&PluginsView>, target: &str, d: &DeviceView) -> El {
    let (tg, id) = (target.to_string(), d.id.clone());
    let mut c = col().key(format!("editor-{target}-{}", d.id)).role("group").label(format!("{}'s own editor window", d.name)).gap(3.0);
    let Some(pv) = pv else {
        return c.child(label("Editor windows are the engine's: the demo has none", T_SMALL, t.text_faint).wrap());
    };
    if let Some(why) = pv.reason.as_ref().filter(|_| pv.available == Some(false)) {
        return c.child(label(why.clone(), T_SMALL, t.text_faint).wrap().key(format!("editor-off-{id}")));
    }
    let open = pv.editor(target, &d.id);
    let state = match (pv.pending(target, &d.id), open) {
        (Some(what), _) => format!("Editor: {what}..."),
        (None, Some(e)) if e.parented => "Editor open beside Rune (kept above Rune's window)".to_string(),
        (None, Some(e)) if e.on_top => "Editor open (kept on top of every window)".to_string(),
        (None, Some(_)) => "Editor open".to_string(),
        (None, None) => pv.note(target, &d.id).map_or("Editor closed".to_string(), |n| format!("Editor: {n}")),
    };
    c = c.child(label(state, T_SMALL, if open.is_some() { t.text } else { t.text_dim }).wrap().key(format!("editor-state-{id}")));
    let open_label = if open.is_some() { format!("Bring {}'s editor to the front", d.name) } else { format!("Open {}'s own editor window", d.name) };
    let mut r = row().gap(4.0).flex_wrap().child(on_cmd(button(t).key(format!("editor-open-{id}")).label(open_label.clone()).help(open_label).child(icon(&icons::MAXIMIZE, 12.0).color(t.text)).child(label(if open.is_some() { "Bring to front" } else { "Open editor" }, T_SMALL, t.text)), cmd(PluginCmd::OpenEditor { target: tg.clone(), plugin: id.clone() })));
    if open.is_some() {
        r = r.child(on_cmd(button(t).key(format!("editor-close-{id}")).label(format!("Close {}'s editor", d.name)).child(label("Close editor", T_SMALL, t.text)), cmd(PluginCmd::CloseEditor { target: tg, plugin: id })));
    }
    let _ = s;
    c.child(r)
}

/// One parameter: its name, a slider over its range (drag; arrows step by the engine's step), the
/// value (press it to type one), or a switch for a boolean. Read-only parameters only show.
fn param_row(s: &App, t: &Theme, target: &str, d: &DeviceView, p: &ParamView) -> El {
    let shown = s.plugins.drag.as_ref().filter(|g| g.target == target && g.plugin == d.id && g.index == p.index).map_or(p.value, |g| g.value);
    let pv = ParamView { value: shown, ..p.clone() };
    let text = param_text(&pv);
    let key = format!("{}-{}-{}", target, d.id, p.index);
    // Two lines: the name (whole, the inspector is narrow) and its value or switch; then the slider.
    let r = row().key(format!("param-{key}")).center_y().gap(4.0).h(20.0)
        .child(label(p.name.clone(), T_SMALL, t.text_dim).truncate().grow(1.0).min_w(0.0));
    if p.read_only {
        return r.child(label(format!("{text} (read-only)"), T_NUM_SMALL, t.text_faint).key(format!("param-value-{key}")).label(format!("{} of {}: {text}, read-only (the plug-in reports it)", p.name, d.name)));
    }
    let (tg, id, index) = (target.to_string(), d.id.clone(), p.index);
    if p.boolean {
        let on = shown >= 0.5;
        let b = toggle(t, on, t.accent).key(format!("param-switch-{key}")).w(40.0).px(0.0).label(format!("{} of {}", p.name, d.name)).help(format!("{}: {}. Press to switch (one undo step)", p.name, if on { "on" } else { "off" }))
            .child(label(if on { "On" } else { "Off" }, T_SMALL, if on { t.on_accent } else { t.text_dim }));
        return r.child(on_cmd(b, Command::SetParam { target: tg, plugin: id, index, value: if on { 0.0 } else { 1.0 } }));
    }
    let x = position(&pv, shown) * (SLIDER_W - 8.0);
    let (tg2, id2, pv2, pv3) = (tg.clone(), id.clone(), pv.clone(), pv.clone());
    let slider = el().key(format!("param-slider-{key}")).size(SLIDER_W, 14.0).cursor(Cursor::ResizeColumn)
        .role("slider").label(format!("{} of {}", p.name, d.name)).a11y_value(text.clone()).range_value(shown, p.min, p.max).range_step(if p.step > 0.0 { p.step } else { (p.max - p.min) / 100.0 }).focusable(true)
        .child(el().absolute(0.0, 5.0).size(SLIDER_W, 4.0).radius(2.0).fill(t.bg).border(1.0, t.line))
        .child(el().absolute(0.0, 5.0).size(x + 4.0, 4.0).radius(2.0).fill(t.accent.alpha(0.6)))
        .child(el().absolute(x, 2.0).size(8.0, 10.0).radius(2.0).fill(t.text_dim))
        .on_step(move |s: &mut App, steps: i32, _tx: &mut Tx| {
            // The engine's current value, one step at a time (one undo step each; quick presses merge).
            let cur = s.param_of(&tg2, &id2, index).unwrap_or_else(|| pv2.clone());
            s.run(Command::SetParam { target: tg2.clone(), plugin: id2.clone(), index, value: stepped(&cur, steps) });
        })
        .on_drag(move |s: &mut App, g: &mut Drag, tx: &mut Tx| {
            match g.phase {
                Phase::Down => s.run(cmd(PluginCmd::Drag { target: tg.clone(), plugin: id.clone(), index, value: pv3.value, begin: true })),
                Phase::Move => {
                    let from = s.plugins.drag.as_ref().map_or(pv3.value, |d| d.from);
                    let v = dragged(&pv3, from, g.dx, SLIDER_W, tx.mods().shift);
                    s.run(cmd(PluginCmd::Drag { target: tg.clone(), plugin: id.clone(), index, value: v, begin: false }));
                }
                Phase::Up => s.run(cmd(PluginCmd::DragEnd { cancel: g.cancelled() })),
            }
            tx.instant();
        });
    // Minus and plus: a single-pointer alternative to the drag, one engine step each.
    let (lo, hi) = (stepped(&pv, -1), stepped(&pv, 1));
    let mut controls = row().center_y().gap(4.0).h(22.0);
    controls = controls.child(on_cmd(icon_button(t, &icons::MINUS, &format!("Lower {} of {} (now {text})", p.name, d.name)).key(format!("fx-dec-{}-{}", d.id, p.index)).w(20.0).h(20.0), Command::SetParam { target: target.to_string(), plugin: d.id.clone(), index, value: lo }));
    controls = controls.child(slider);
    controls = controls.child(on_cmd(icon_button(t, &icons::PLUS, &format!("Raise {} of {} (now {text})", p.name, d.name)).key(format!("fx-inc-{}-{}", d.id, p.index)).w(20.0).h(20.0), Command::SetParam { target: target.to_string(), plugin: d.id.clone(), index, value: hi }));
    let editing = s.plugins.editing.as_ref().is_some_and(|e| e.0 == target && e.1 == d.id && e.2 == p.index);
    if editing {
        let e = entry(t, "param-entry", &format!("Type a value for {} ({} to {})", p.name, crate::plugins::num(p.min), crate::plugins::num(p.max)), 72.0, &s.plugins.edit, edit_field, submit_typed);
        return col().gap(1.0).child(r.child(e)).child(controls);
    }
    let value = row().key(format!("param-value-{key}")).w(72.0).h(20.0).px(4.0).radius(3.0).center_y().role("button").focusable(true).cursor(Cursor::Text).hover(t.control_hover)
        .label(format!("{} of {}: {text}. Press to type a value", p.name, d.name)).help(format!("{} to {}; step {}. Press to type a value", crate::plugins::num(p.min), crate::plugins::num(p.max), crate::plugins::num(p.step)))
        .child(label(text, T_NUM_SMALL, t.text).truncate());
    col().gap(1.0).child(r.child(on_cmd(value, cmd(PluginCmd::EditValue(Some((target.to_string(), d.id.clone(), p.index))))))).child(controls)
}

fn edit_field(s: &mut App) -> &mut rune::TextEdit {
    &mut s.plugins.edit
}

fn filter_field(s: &mut App) -> &mut rune::TextEdit {
    &mut s.plugins.filter
}

fn submit_typed(s: &mut App, text: String) -> bool {
    let Some((target, plugin, index)) = s.plugins.editing.clone() else { return true };
    s.typed_param(&target, &plugin, index, &text)
}

fn submit_filter(s: &mut App, text: String) -> bool {
    s.run(cmd(PluginCmd::Filter(text)));
    true
}

/// The device's parameter list: every parameter the engine reports, in its own range and units.
pub fn params(s: &App, t: &Theme, target: &str, d: &DeviceView) -> El {
    let mut list = col().key(format!("fx-param-list-{}", d.id)).role("group").label(format!("Parameters of {}", d.name)).gap(2.0).pl(10.0);
    if d.params.is_empty() {
        return list.child(label("The engine reports no parameters for it yet", T_SMALL, t.text_faint));
    }
    if d.params.len() > FILTER_FROM {
        list = list.child(row().center_y().gap(4.0).child(icon(&icons::LIST_FILTER, 12.0).color(t.text_faint)).child(entry(t, "param-filter", &format!("Filter the parameters of {} by name", d.name), 150.0, &s.plugins.filter, filter_field, submit_filter)));
    }
    if s.engine.desk().is_some() {
        list = list.child(row().child(crate::learn::toggle(s, t, format!("learn-on-{}", d.id))));
        if let Some(d) = s.engine.desk().filter(|_| crate::learn::on(s)) {
            list = list.child(crate::learn::bar(t, d).key(format!("learn-bar-{target}")));
        }
    }
    let shown = filtered(&d.params, &s.plugins.filter.text);
    if shown.is_empty() {
        list = list.child(label(format!("No parameter of {} has \"{}\" in its name", d.name, s.plugins.filter.text.trim()), T_SMALL, t.text_faint).wrap());
    }
    // No scroll of its own: the inspector scrolls as a whole (a nested scroll hid rows from
    // scroll-into-view), and the filter shortens a long list.
    let mut rows = col().gap(2.0);
    for p in shown {
        rows = rows.child(param_row(s, t, target, d, p));
        if !p.read_only {
            let place = crate::learn::Place::device(target, &d.id, &p.index.to_string());
            rows = rows.children(crate::learn::buttons(s, t, &format!("{target}-{}-{}", d.id, p.index), &format!("{} of {}", p.name, d.name), &place));
        }
    }
    list.child(rows)
}

/// A device's open section: its parameters, then its own editor window (when it can have one).
pub fn body(s: &App, t: &Theme, target: &str, d: &DeviceView) -> El {
    col().gap(4.0).child(params(s, t, target, d)).child(editor_controls(s, t, s.engine.plugins(), target, d))
}

/// An instrument track's instrument: its name, a button to show its parameters and its editor.
pub fn instrument(s: &App, t: &Theme, target: &str, d: &DeviceView) -> El {
    let open = s.fx_open.as_ref().is_some_and(|o| o.0 == target && o.1 == d.id);
    let what = format!("{} parameters of the instrument {}", if open { "Hide the" } else { "Show the" }, d.name);
    let mut c = col().key(format!("instrument-{target}")).gap(2.0)
        .child(row().center_y().justify_between().h(22.0)
            .child(label(format!("Instrument: {}", d.name), T_LABEL, t.text_dim).truncate().grow(1.0).min_w(0.0))
            .child(on_cmd(button(t).key(format!("instrument-params-{target}")).w(TARGET + 4.0).px(0.0).label(what.clone()).help(what).child(icon(&icons::SLIDERS_HORIZONTAL, 14.0).color(t.text)), Command::ShowDevice(if open { None } else { Some((target.to_string(), d.id.clone())) }))));
    if open {
        c = c.child(body(s, t, target, d));
    }
    c
}

impl App {
    /// A parameter as the engine reports it now (the store's value): an effect's or an instrument's.
    pub fn param_of(&self, target: &str, plugin: &str, index: i64) -> Option<ParamView> {
        let d = if plugin == "inst" { self.engine.plugins()?.instrument(target)?.clone() } else { self.engine.mixer_view()?.device(target, plugin)?.clone() };
        d.params.into_iter().find(|p| p.index == index)
    }

    /// A typed value: checked, then one `plugin.param_set` (one undo step). Returns whether it was
    /// applied (a refusal keeps the text and says why).
    pub fn typed_param(&mut self, target: &str, plugin: &str, index: i64, text: &str) -> bool {
        let Some(p) = self.param_of(target, plugin, index) else {
            self.status = format!("No parameter {index} on {target}/{plugin} in the engine's list");
            return false;
        };
        match crate::plugins::parse_typed(&p, text) {
            Ok(v) => {
                self.run(Command::SetParam { target: target.into(), plugin: plugin.into(), index, value: v });
                self.plugins.editing = None;
                true
            }
            Err(e) => {
                self.status = e;
                false
            }
        }
    }

    pub fn run_plugin(&mut self, c: PluginCmd) {
        use crate::plugins::{Ask, ParamDrag};
        let say = |s: &mut App, r: Result<String, String>| match r {
            Ok(m) if !m.is_empty() => s.status = m,
            Ok(_) => {}
            Err(e) => s.status = e,
        };
        match c {
            PluginCmd::OpenEditor { target, plugin } => {
                let r = self.engine.plugin_ask(Ask::OpenEditor { target, plugin });
                say(self, r);
            }
            PluginCmd::CloseEditor { target, plugin } => {
                let r = self.engine.plugin_ask(Ask::CloseEditor { target, plugin });
                say(self, r);
            }
            PluginCmd::Refresh => {
                let r = self.engine.plugin_ask(Ask::Refresh);
                say(self, r);
            }
            PluginCmd::Filter(text) => self.plugins.filter = rune::TextEdit::new(&text),
            PluginCmd::EditValue(k) => {
                let text = k.as_ref().and_then(|(t, p, i)| self.param_of(t, p, *i)).map(|p| param_text(&p)).unwrap_or_default();
                self.plugins.edit = rune::TextEdit::new(&text);
                self.plugins.edit.focused = k.is_some();
                self.plugins.editing = k;
            }
            PluginCmd::Typed { target, plugin, index, text } => {
                self.typed_param(&target, &plugin, index, &text);
            }
            PluginCmd::Drag { target, plugin, index, value, begin } => {
                if begin {
                    let from = self.param_of(&target, &plugin, index).map_or(value, |p| p.value);
                    self.plugins.drag = Some(ParamDrag { target, plugin, index, from, value: from, sent: false });
                    return;
                }
                let Some(g) = self.plugins.drag.as_mut().filter(|g| g.target == target && g.plugin == plugin && g.index == index) else { return };
                if g.value == value {
                    return;
                }
                g.value = value;
                let ask = Ask::Stream { target, plugin, index, value };
                match self.engine.plugin_ask(ask) {
                    Ok(_) => {
                        if let Some(g) = self.plugins.drag.as_mut() {
                            g.sent = true;
                        }
                    }
                    Err(e) => self.status = format!("Not changed: {e}"),
                }
            }
            PluginCmd::DragEnd { cancel } => {
                let Some(g) = self.plugins.drag.take() else { return };
                if !g.sent {
                    return;
                }
                if cancel {
                    let _ = self.engine.plugin_ask(Ask::Stream { target: g.target.clone(), plugin: g.plugin.clone(), index: g.index, value: g.from });
                }
                let _ = self.engine.plugin_ask(Ask::EndStream);
                self.record_engine_step("Change parameter");
                let name = self.param_of(&g.target, &g.plugin, g.index).map_or(format!("parameter {}", g.index), |p| p.name);
                self.status = if cancel { format!("{name}: drag cancelled, the value from before it is back") } else { format!("{name} changed (one undo step)") };
            }
        }
    }
}
