//! The Preferences pages that show the engine's settings and state (wave 2, W6): the Settings
//! catalogue, audio and MIDI devices, privacy and diagnostics, update checks, help and about. Every
//! value is the engine's answer to a read made only while its page is shown (`wants`); every button
//! is one engine command (refusals said in the engine's words). Nothing here opens a device or
//! sends anything off the machine: device choices are kept for the engine's next start, as the
//! engine answers, and an update check is only ever made by the engine when its user allowed it.

use rune::El;
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::DeskView;
use crate::desk_ui::{btn, chip, note};
use crate::prefs::*;
use crate::prefs_cmd::{HELP_URL, PrefsCmd};
use crate::prefs_ui::{cmd, field, group, line};
use crate::state::App;
use crate::theme::*;
use crate::ui::label;

/// Why these pages are empty without an engine.
pub const NO_ENGINE: &str = "These settings are the engine's: the demo's simulation has none (start with --engine-bin). Rune's own pages (keys, appearance, layouts, accessibility) work without one.";

fn act(c: &str, args: Value, label: &str) -> Command {
    cmd(PrefsCmd::Act { cmd: c.into(), args, label: label.into() })
}

fn search_args(s: &App) -> Value {
    json!({"text": s.prefs.search.text.trim()})
}

/// The engine reads the shown page needs (none while the window is closed).
pub fn wants(s: &App) -> Option<Vec<(String, Value)>> {
    let page = s.prefs.open?;
    let plain = |l: &[&str]| l.iter().map(|c| (c.to_string(), json!({}))).collect::<Vec<_>>();
    Some(match page {
        Page::Settings => vec![("settings.search".into(), search_args(s)), ("settings.preset_list".into(), json!({}))],
        Page::Audio => plain(&["audio.device_list", "audio.io_list", "midi.device_list", "midi.reconnect_status", "feedback.get_state"]),
        Page::Privacy => plain(&["crash.list_reports", "telemetry.status", "safestart.get_state"]),
        Page::Updates => plain(&["app.update_check_get"]),
        Page::Folders => {
            let mut w = plain(&["plugin.paths_get", "midi.device_list"]);
            w.push(("settings.get".into(), json!({"key": "import/loopwarp"})));
            w.extend(crate::studio_ui2::PATHS.iter().map(|p| ("settings.get".to_string(), json!({"key": p.0}))));
            w
        }
        Page::Colours => plain(&["theme.get"]),
        Page::Help => {
            let mut w = plain(&["app.version", "app.whats_new", "app.tours"]);
            if let Some(q) = &s.prefs.asked {
                w.push(("app.ask".into(), json!({"question": q})));
            }
            w
        }
        _ => Vec::new(),
    })
}

fn get<'a>(d: &'a DeskView, c: &str) -> Option<&'a Value> {
    d.get(c, &json!({}))
}

/// "Reading..." or the engine's refusal, for a read not answered.
fn pending(t: &Theme, d: &DeskView, c: &str, args: &Value) -> El {
    note(t, d.failure(c, args).map_or_else(|| format!("Reading {c}..."), |why| format!("{c}: the engine refused: {why}")))
}

fn st(v: &Value, k: &str) -> String {
    match &v[k] {
        Value::String(s) => s.clone(),
        Value::Null => String::new(),
        x => x.to_string(),
    }
}

fn yes(v: &Value, k: &str) -> bool {
    v[k].as_bool().unwrap_or(false)
}

pub fn page(s: &App, t: &Theme, p: Page) -> El {
    let Some(d) = s.engine.desk() else { return note(t, NO_ENGINE) };
    match p {
        Page::Settings => settings(s, t, d),
        Page::Audio => audio(t, d),
        Page::Privacy => privacy(t, d),
        Page::Updates => updates(t, d),
        Page::Folders => crate::studio_ui2::folders(s, t, d),
        Page::Colours => crate::studio_theme::page(s, t, d),
        _ => help(s, t, d),
    }
}

fn setting_row(s: &App, t: &Theme, x: &Value) -> El {
    let key = st(x, "key");
    let present = yes(x, "present");
    let value = st(x, "value");
    let shown = if present { if value.is_empty() { "(empty)".into() } else { value.clone() } } else { "not set: the default".into() };
    let at_start = key.starts_with("audioengine/");
    let mut r = rune::row().key(format!("prefs-setting-{key}")).role("listitem").label(format!("{}: {shown}", st(x, "title"))).center_y().gap(6.0).w_full()
        .child(rune::col().grow(1.0).min_w(0.0).gap(1.0).child(label(st(x, "title"), T_LABEL, t.text).wrap())
            .child(label(format!("{key}{}", if at_start { ". Read when the engine starts: takes effect at its next start" } else { "" }), T_SMALL, t.text_faint).wrap()));
    if s.prefs.editing.as_deref() == Some(key.as_str()) {
        r = r.child(crate::ui::entry(t, &format!("prefs-edit-{key}"), &format!("{} value", st(x, "title")), 180.0, &s.prefs.edit, |s| &mut s.prefs.edit, |s, _| {
            s.run(cmd(PrefsCmd::Submit));
            s.prefs.editing.is_none()
        }));
    } else {
        r = r.child(label(shown, T_NUM_SMALL, if present { t.text } else { t.text_dim }).w(150.0).truncate());
        if value == "0" || value == "1" {
            for (v, name) in [("1", "On"), ("0", "Off")] {
                r = r.child(chip(t, format!("chip-prefs-set-{key}-{v}"), name, format!("{}: {name}", st(x, "title")), value == v, act("settings.set", json!({"key": key, "value": v}), &format!("Setting {key}"))));
            }
        }
        r = r.child(btn(t, format!("prefs-set-{key}"), "Edit", format!("Type a value for {}", st(x, "title")), cmd(PrefsCmd::Edit(Some((key.clone(), value))))));
    }
    r
}

fn settings(s: &App, t: &Theme, d: &DeskView) -> El {
    let args = search_args(s);
    let found = d.get("settings.search", &args).or_else(|| d.reads.iter().rev().find(|r| r.0.starts_with("settings.search ")).map(|r| &r.1));
    let mut pages: Vec<String> = Vec::new();
    for x in found.and_then(|v| v["settings"].as_array()).into_iter().flatten() {
        let p = st(x, "page");
        if !pages.contains(&p) {
            pages.push(p);
        }
    }
    let on = s.prefs.settings_page.clone();
    let mut chips = rune::row().gap(4.0).role("radiogroup").label("Settings page").flex_wrap();
    chips = chips.child(chip(t, "chip-prefs-spage-all".into(), "All", "Every settings page".into(), on.is_none(), cmd(PrefsCmd::SettingsPage(None))));
    for p in &pages {
        chips = chips.child(chip(t, format!("chip-prefs-spage-{p}"), p, format!("Settings page {p}"), on.as_deref() == Some(p.as_str()), cmd(PrefsCmd::SettingsPage(Some(p.clone())))));
    }
    let mut list = rune::col().key("prefs-settings-list").role("list").label("Settings").w_full().gap(4.0);
    match found {
        None => list = list.child(pending(t, d, "settings.search", &args)),
        Some(v) => {
            let rows: Vec<&Value> = v["settings"].as_array().into_iter().flatten().filter(|x| on.as_deref().is_none_or(|p| st(x, "page") == p)).collect();
            if rows.is_empty() {
                list = list.child(note(t, "No setting matches."));
            }
            for x in rows {
                list = list.child(setting_row(s, t, x));
            }
        }
    }
    let mut presets = rune::col().key("prefs-presets").role("list").label("Settings presets").w_full().gap(2.0);
    match get(d, "settings.preset_list") {
        None => presets = presets.child(pending(t, d, "settings.preset_list", &json!({}))),
        Some(v) => {
            let names: Vec<String> = v["presets"].as_array().into_iter().flatten().map(|p| p.as_str().map(String::from).unwrap_or_else(|| st(p, "name"))).collect();
            if names.is_empty() {
                presets = presets.child(note(t, "No presets saved."));
            }
            for n in names {
                presets = presets.child(rune::row().key(format!("prefs-preset-{n}")).role("listitem").label(format!("Preset {n}")).gap(6.0).center_y()
                    .child(label(n.clone(), T_LABEL, t.text).grow(1.0))
                    .child(btn(t, format!("prefs-preset-apply-{n}"), "Apply", format!("Apply settings preset {n}"), act("settings.preset_apply", json!({"name": n}), "Apply Settings Preset")))
                    .child(btn(t, format!("prefs-preset-remove-{n}"), "Remove", format!("Remove settings preset {n}"), act("settings.preset_remove", json!({"name": n}), "Remove Settings Preset"))));
            }
        }
    }
    rune::col().w_full().gap(10.0)
        .child(group(t, "prefs-settings", "The engine's settings")
            .child(line(t, "Search", field(t, "prefs-search", "Search the settings", &s.prefs.search, None, |s| &mut s.prefs.search, None)))
            .child(chips)
            .child(note(t, "Each change is saved in the engine's configuration and is one undo step (Edit > Undo puts it back). Booleans are 1 and 0."))
            .child(list))
        .child(group(t, "prefs-settings-presets", "Presets and backup")
            .child(line(t, "Preset name", rune::row().gap(6.0).grow(1.0).child(field(t, "prefs-preset-name", "Preset name", &s.prefs.name, None, |s| &mut s.prefs.name, Some(PrefsCmd::PresetSave)))
                .child(btn(t, "prefs-preset-save".into(), "Save Preset", "Save the current settings as a preset".into(), cmd(PrefsCmd::PresetSave)))))
            .child(presets)
            .child(line(t, "Backup file", rune::row().gap(6.0).grow(1.0).child(field(t, "prefs-settings-path", "Backup file path", &s.prefs.path, None, |s| &mut s.prefs.path, None))
                .child(btn(t, "prefs-settings-export".into(), "Export", "Write the settings to the backup file".into(), cmd(PrefsCmd::SettingsExport)))
                .child(btn(t, "prefs-settings-import".into(), "Import", "Read the settings back from the backup file".into(), cmd(PrefsCmd::SettingsImport)))))
            .child(note(t, "A preset or a backup carries the catalogue's settings only: never a folder path or a device name.")))
}

fn audio(t: &Theme, d: &DeskView) -> El {
    let mut dev = group(t, "prefs-audio-device", "Audio device");
    match get(d, "audio.device_list") {
        None => dev = dev.child(pending(t, d, "audio.device_list", &json!({}))),
        Some(v) => {
            dev = dev.child(note(t, format!("Running on: {}. Configured for the engine's next start: {}.{}", st(v, "current"), st(v, "configured"), if yes(v, "start_failed") { format!(" The device failed to start: {}", st(v, "failure_reason")) } else { String::new() })));
            let mut chips = rune::col().role("radiogroup").label("Audio device for the next start").gap(3.0);
            for x in v["devices"].as_array().into_iter().flatten() {
                let n = st(x, "name");
                chips = chips.child(chip(t, format!("chip-prefs-audio-{n}"), &n, format!("Use {n} from the engine's next start"), yes(x, "configured"), act("audio.device_set", json!({"device": n}), "Audio Device")));
            }
            dev = dev.child(chips).child(note(t, "The engine keeps the choice for its next start (it answers restart_required): the running device is not switched, and nothing is opened now. One undo step."));
        }
    }
    let mut io = group(t, "prefs-audio-io", "Inputs and outputs");
    match get(d, "audio.io_list") {
        None => io = io.child(pending(t, d, "audio.io_list", &json!({}))),
        Some(v) => {
            for side in ["inputs", "outputs"] {
                let names: Vec<String> = v[side]["channels"].as_array().into_iter().flatten().map(|c| format!("{}{}", st(c, "name"), if yes(c, "available") { "" } else { " (unavailable)" })).collect();
                io = io.child(line(t, if side == "inputs" { "Inputs" } else { "Outputs" }, label(format!("{} of {} granted: {}", st(&v[side], "granted"), st(&v[side], "requested"), names.join(", ")), T_SMALL, t.text).wrap()));
            }
            io = io.child(note(t, st(v, "note")));
        }
    }
    let mut midi = group(t, "prefs-midi", "MIDI");
    match get(d, "midi.device_list") {
        None => midi = midi.child(pending(t, d, "midi.device_list", &json!({}))),
        Some(v) => {
            let list = |k: &str| v[k].as_array().into_iter().flatten().filter_map(|x| x.as_str()).collect::<Vec<_>>().join(", ");
            midi = midi.child(line(t, "MIDI system", label(st(v, "client"), T_SMALL, t.text)))
                .child(line(t, "Inputs (readable)", label(list("readable"), T_SMALL, t.text).wrap()))
                .child(line(t, "Outputs (writable)", label(list("writable"), T_SMALL, t.text).wrap()))
                .child(note(t, "Listed only: Rune connects no MIDI port here."));
        }
    }
    if let Some(v) = get(d, "midi.reconnect_status") {
        let on = yes(v, "enabled");
        midi = midi.child(line(t, "Reconnect controllers", rune::row().gap(6.0).center_y()
            .child(chip(t, "chip-prefs-reconnect".into(), if on { "On" } else { "Off" }, format!("Reconnect MIDI controllers when they come back: {}", if on { "on" } else { "off" }), on, act("midi.reconnect_arm", json!({"enabled": !on}), "MIDI Reconnect")))
            .child(note(t, format!("{} remembered, {} lost, {} reconnected; kept in the configuration: {}", st(v, "assignment_count"), st(v, "lost_count"), st(v, "reconnects"), if yes(v, "persisted") { "yes" } else { "no" })))));
    }
    let mut fb = group(t, "prefs-feedback", "Feedback routing");
    if let Some(v) = get(d, "feedback.get_state") {
        let on = yes(v, "enabled");
        fb = fb.child(rune::row().gap(6.0).center_y()
            .child(chip(t, "chip-prefs-feedback".into(), if on { "On" } else { "Off" }, format!("Allow sends that close a loop: {}", if on { "on" } else { "off" }), on, act(if on { "feedback.disable" } else { "feedback.enable" }, json!({}), "Feedback Routing"))))
            .child(note(t, format!("{} {}", st(v, "warning"), st(v, "suspension"))));
    }
    rune::col().w_full().gap(10.0).child(dev).child(io).child(midi).child(fb)
}

fn privacy(t: &Theme, d: &DeskView) -> El {
    let mut crash = group(t, "prefs-crash", "Crash reports");
    match get(d, "crash.list_reports") {
        None => crash = crash.child(pending(t, d, "crash.list_reports", &json!({}))),
        Some(v) => {
            let armed = yes(v, "armed");
            crash = crash.child(rune::row().gap(6.0).center_y()
                .child(chip(t, "chip-prefs-crash".into(), if armed { "On" } else { "Off" }, format!("Write a crash report if the engine crashes: {}", if armed { "on" } else { "off" }), armed, act(if armed { "crash.disable" } else { "crash.enable" }, json!({}), "Crash Reporter")))
                .child(note(t, format!("Report file: {}", st(v, "report_path")))));
            let reports = v["reports"].as_array().cloned().unwrap_or_default();
            crash = crash.child(note(t, if reports.is_empty() { "No crash report is waiting.".to_string() } else { format!("{} report(s) waiting: {}", reports.len(), reports.iter().map(|r| r.as_str().map(String::from).unwrap_or_else(|| st(r, "path"))).collect::<Vec<_>>().join(", ")) }));
            if !reports.is_empty() || yes(v, "pending") {
                crash = crash.child(rune::row().gap(6.0)
                    .child(btn(t, "prefs-crash-ack".into(), "Keep (Seen)", "Mark the report as seen; it stays on disk to attach by hand".into(), act("crash.acknowledge_report", json!({}), "Acknowledge Crash Report")))
                    .child(btn(t, "prefs-crash-discard".into(), "Discard", "Delete the crash report".into(), act("crash.discard_report", json!({}), "Discard Crash Report"))));
            }
            crash = crash.child(note(t, st(&v["upload"], "note")));
        }
    }
    let mut tel = group(t, "prefs-telemetry", "Telemetry");
    if let Some(v) = get(d, "telemetry.status") {
        tel = tel.child(note(t, format!("Telemetry is {} and may send: {}. What a report would hold, exactly: {}. {}", if yes(v, "enabled") { "on" } else { "off" }, if yes(v, "may_send") { "yes" } else { "no" }, st(v, "payload_json"), st(v, "transport_endpoint_reason"))))
            .child(note(t, "Consent is given in the engine's own consent screen, which needs its window and a person (telemetry.consent): Rune shows what would be sent but cannot record consent."));
    }
    let mut safe = group(t, "prefs-safestart", "Safe start");
    if let Some(v) = get(d, "safestart.get_state") {
        let skip = yes(v, "skip_enabled");
        safe = safe.child(note(t, format!("{} The last run {}.", st(&v["offer"], "text"), if yes(v, "previous_run_exited_cleanly") { "ended cleanly" } else { "did not end cleanly" })))
            .child(rune::row().gap(6.0).center_y()
                .child(chip(t, "chip-prefs-safeskip".into(), if skip { "On" } else { "Off" }, format!("Skip third-party plug-ins after a crash: {}", if skip { "on" } else { "off" }), skip, act("safestart.set_skip", json!({"enabled": !skip}), "Safe Start Skip")))
                .child(btn(t, "prefs-safestart-ack".into(), "Start Normally", "Accept the offer of a normal start".into(), act("safestart.acknowledge", json!({}), "Safe Start: Normal")))
                .child(btn(t, "prefs-safestart-clear".into(), "Clear Marker", "Make the next start a normal one".into(), act("safestart.clear", json!({}), "Safe Start: Clear"))));
    }
    rune::col().w_full().gap(10.0).child(crash).child(tel).child(safe)
}

fn updates(t: &Theme, d: &DeskView) -> El {
    let mut g = group(t, "prefs-updates", "Check for updates");
    match get(d, "app.update_check_get") {
        None => g = g.child(pending(t, d, "app.update_check_get", &json!({}))),
        Some(v) => {
            let (on, pre) = (yes(v, "enabled"), yes(v, "prereleases"));
            let r = &v["result"];
            g = g.child(rune::row().gap(6.0).center_y()
                .child(chip(t, "chip-prefs-update-on".into(), if on { "Allowed" } else { "Not allowed" }, format!("Allow Zene to check for a newer version: {}", if on { "allowed" } else { "not allowed" }), on, act("app.update_check_set", json!({"enabled": !on}), "Update Checks")))
                .child(chip(t, "chip-prefs-update-pre".into(), "Pre-releases", format!("Count pre-releases: {}", if pre { "yes" } else { "no" }), pre, act("app.update_check_set", json!({"prereleases": !pre}), "Update Pre-releases")))
                .child(btn(t, "prefs-update-run".into(), "Check Now", "Ask the release feed now (only when checks are allowed)".into(), act("app.update_check_run", json!({}), "Check for Updates"))))
                .child(note(t, format!("Running {}. Last check: {}. Result: {}{}{}", st(v, "current_version"), if st(v, "last_check").is_empty() { "never".into() } else { st(v, "last_check") }, st(r, "state"), if st(r, "version").is_empty() { String::new() } else { format!(" ({})", st(r, "version")) }, if st(r, "reason").is_empty() { String::new() } else { format!(": {}", st(r, "reason")) })))
                .child(note(t, format!("A check sends one request to {} naming only {}. Nothing is downloaded or installed.", st(v, "feed"), st(v, "user_agent"))));
            // W12: a newer release's title and notes, as the Qt app's Update Available window shows them.
            if !st(r, "title").is_empty() || !st(r, "notes").is_empty() {
                let words = format!("{}{}", st(r, "title"), if st(r, "notes").is_empty() { String::new() } else { format!(": {}", st(r, "notes")) });
                g = g.child(label(words.clone(), T_SMALL, t.text).wrap().key("prefs-update-notes").role("status").label(words));
            }
            if !st(r, "url").is_empty() {
                g = g.child(btn(t, "prefs-update-page".into(), "Open Download Page", format!("Open {} in the browser", st(r, "url")), cmd(PrefsCmd::Link(st(r, "url")))));
            }
        }
    }
    g
}

fn help(s: &App, t: &Theme, d: &DeskView) -> El {
    let mut about = group(t, "prefs-about", "About");
    match get(d, "app.version") {
        Some(v) => about = about.child(note(t, format!("{} {} (control protocol {}), with Rune front end {}. Free software under the GNU General Public License, version 2 or later; derived from LMMS.", st(v, "product"), st(v, "version"), st(v, "proto"), env!("CARGO_PKG_VERSION")))),
        None => about = about.child(pending(t, d, "app.version", &json!({}))),
    }
    about = about.child(rune::row().gap(6.0)
        .child(btn(t, "prefs-online-help".into(), "Online Help", format!("Open {HELP_URL} in the browser"), cmd(PrefsCmd::Link(HELP_URL.into()))))
        .child(btn(t, "prefs-help-keys".into(), "Keyboard Shortcuts", "Show every key (Preferences > Keyboard Shortcuts)".into(), cmd(PrefsCmd::Open(Page::Shortcuts))))
        .child(btn(t, "prefs-help-commands".into(), "Command Reference", "Every engine command with its description (Window > Engine Commands)".into(), cmd(PrefsCmd::Then(Box::new(Command::Surface(crate::surface_ui::SurfaceCmd::Show(crate::state::DockTab::Commands))))))));
    let mut ask = group(t, "prefs-ask", "Ask").child(line(t, "Question", rune::row().gap(6.0).grow(1.0).child(field(t, "prefs-ask-field", "Ask a question", &s.prefs.ask, None, |s| &mut s.prefs.ask, Some(PrefsCmd::Ask)))
        .child(btn(t, "prefs-ask-go".into(), "Ask", "Search the manual and the commands (offline)".into(), cmd(PrefsCmd::Ask)))));
    if let Some(q) = &s.prefs.asked {
        let args = json!({"question": q});
        match d.get("app.ask", &args) {
            None => ask = ask.child(pending(t, d, "app.ask", &args)),
            Some(v) => {
                let answers = v["answers"].as_array().cloned().unwrap_or_default();
                if answers.is_empty() {
                    ask = ask.child(note(t, "No answer found."));
                }
                for (i, a) in answers.iter().enumerate() {
                    let mut r = rune::col().key(format!("prefs-answer-{i}")).role("article").label(st(a, "title")).gap(2.0).w_full()
                        .child(label(format!("{} ({})", st(a, "title"), st(a, "kind")), T_LABEL, t.text)).child(note(t, st(a, "text")));
                    if st(a, "kind") == "command" {
                        r = r.child(rune::row().child(btn(t, format!("prefs-answer-open-{i}"), "Open Command", format!("Open {}'s form", st(a, "id")), cmd(PrefsCmd::Then(Box::new(Command::Surface(crate::surface_ui::SurfaceCmd::Pick(st(a, "id")))))))));
                    }
                    ask = ask.child(r);
                }
            }
        }
    }
    let mut news = group(t, "prefs-whats-new", "What's new");
    for rel in get(d, "app.whats_new").and_then(|v| v["all"].as_array()).into_iter().flatten() {
        news = news.child(label(st(rel, "title"), T_LABEL, t.text));
        for it in rel["items"].as_array().into_iter().flatten().filter_map(|x| x.as_str()) {
            news = news.child(note(t, format!("- {it}")));
        }
    }
    let mut tours = group(t, "prefs-tours", "Guided tours");
    for x in get(d, "app.tours").and_then(|v| v["tours"].as_array()).into_iter().flatten() {
        tours = tours.child(note(t, format!("{} ({} steps)", st(x, "title"), st(x, "steps"))));
    }
    tours = tours.child(note(t, "The tours run over the engine's Qt window: app.tour needs a display, and no command reads a tour's steps, so Rune lists them but cannot play them."));
    rune::col().w_full().gap(10.0).child(about).child(ask).child(news).child(tours)
}
