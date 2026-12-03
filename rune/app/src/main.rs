//! Zene Studio: an independent Rune UI prototype. Deterministic demo data, simulated playback
//! (no audio is produced anywhere), and one command layer behind every button, key and script.
//!
//! `zene-rune` opens the window. `zene-rune --snap out.png --size 1366x768` renders it headless;
//! `--scene NAME` picks a prepared state (`--list-scenes`). `--commands FILE` runs a command
//! script (one command a line, see `command::parse`) before the first frame.

mod arrange_cmd;
mod arrange_lane;
mod arrange_model;
mod arrange_view;
mod auto_lanes;
mod auto_lane_view;
mod metre;
mod tempo_lane;
mod arrange_extra;
mod crossfade;
mod nav_tools;
mod mixer_extra;
mod instrument_ui;
// W9 (wave 3): devices and racks.
mod rack_ui;
mod xy_pad;
mod patcher_ui;
mod cards_ui;
mod drum_ui;
mod synth_ui;
mod clipfx_ui;
mod devices_w9;
mod w15_fields;
mod mixer_opts;
mod w15_more;
mod card_more;
mod track_ui;
mod layer_ui;
// W13 (wave 4): the Arrangement panel's Folder, Track, Pattern, Clip, Video and View views.
mod arr13;
mod arr13_clip;
mod arr13_folder;
mod arr13_pattern;
mod arr13_track;
mod arr13_video;
mod arr13_view;
mod art;
mod brand;
mod browser;
mod browser_engine;
mod command;
mod demo;
mod desk;
mod pick;
mod proj;
mod proj_run;
mod proj_run2;
mod proj_ui;
mod proj_ui2;
mod proj_ui3;
// W11 (wave 3): project tools, mastering, metering, hardware I/O and surround.
mod ptools;
mod export_more;
mod export_ui2;
mod ptools_lists;
mod ptools_run;
mod ptools_run2;
mod ptools_ui;
mod ptools_ui2;
mod desk_edit;
mod desk_ui;
mod devices_ui;
mod dock;
mod engine;
mod export;
mod export_ui;
mod icons;
mod inspector;
mod library;
mod mixer;
mod mixer_model;
mod fx_panel;
mod plugin_panel;
mod plugins;
mod file_ui;
mod project_file;
mod model;
mod record_model;
mod record_ui;
mod roll;
mod roll_edit;
// The play head is driven by the engine link (unix sockets only until Q050-524).
#[cfg_attr(not(unix), allow(dead_code))]
mod playhead;
mod shell_ui;
mod step_rules;
mod state;
mod surface;
mod surface_model;
mod surface_ui;
mod theme;
mod timeline;
// W4: engine views and edits beyond the store (note tools, steps, harmony, tuning, launcher).
mod tools;
mod tool_form;
mod tool_table;
mod tools_ui;
mod tools_panels;
mod launcher;
mod steps;
mod harmony;
mod note_tools;
mod roll_extras;
// W6: preferences, devices, Rune's key map, appearance, layouts, accessibility, help.
mod access;
mod appearance;
mod indicators;
mod keymap;
mod prefs;
mod prefs_cmd;
mod prefs_engine_ui;
mod prefs_ui;
mod ctl_lane;
mod step_input;
// W14 (wave 4): the piano roll's tools, single-note audition and key markers.
mod key_marks;
mod roll_tools;
mod roll_tools_ui;
mod w14_tools;
mod follow_ui;
mod perform;
// W10: the shell (manual, help, views, floating panels, clock, track manager, indicators).
mod manual;
mod w10;
mod w10_ui;
mod w10_help;
mod w10_lib;
mod w10_lib_ui;
mod w10_more;
// W16 (wave 4): the reusable table, the item lists, the shell's wave-4 panels.
mod table;
mod item_list;
mod item_list_lane;
mod item_list_more;
mod notes;
mod w16;
mod w16_ui;
mod lib_tree;
mod look;
mod ws;
mod ws_layouts;
mod ws_scripts;
mod ws_launch;
mod ws_engine;
#[cfg(all(test, unix))]
mod ws_tests;
#[cfg(all(test, unix))]
mod lib_tree_tests;
#[cfg(all(test, unix))]
mod ws_more_tests;
#[cfg(all(test, unix))]
mod real_ws_tests;
#[cfg(all(test, unix))]
mod real_lib_tree_tests;
#[cfg(all(test, unix))]
mod real_ws_more_tests;
#[cfg(test)]
mod w16_tests;
#[cfg(all(test, unix))]
mod w16_file_tests;
#[cfg(all(test, unix))]
mod w16_more_tests;
#[cfg(all(test, unix))]
mod real_w16_tests;
#[cfg(all(test, unix))]
mod real_w16_file_tests;
#[cfg(test)]
mod w10_tests;
#[cfg(test)]
mod w10_lib_tests;
#[cfg(all(test, unix))]
mod real_w10_tests;
#[cfg(all(test, unix))]
mod real_w10_lib_tests;
mod ui;
#[cfg(unix)]
mod zene;
#[cfg(unix)]
mod zene_arrange;
#[cfg(unix)]
mod zene_audition;
#[cfg(unix)]
mod zene_desk;
#[cfg(unix)]
mod zene_proj;
#[cfg(unix)]
mod zene_file;
#[cfg(unix)]
mod zene_history;
#[cfg(unix)]
mod zene_journal;
#[cfg(unix)]
mod zene_library;
#[cfg(unix)]
mod zene_plugins;
#[cfg(unix)]
mod zene_recovery;
#[cfg(unix)]
mod zene_record;
#[cfg(unix)]
mod zene_surface;
#[cfg(unix)]
mod zene_sync;
#[cfg(unix)]
mod zene_telemetry;
#[cfg(unix)]
mod zene_tools;
#[cfg(unix)]
mod zene_transport;
#[cfg(unix)]
mod zene_view;
#[cfg(unix)]
mod zene_wave;
// W12 (wave 3): the Studio tab, its actions, the accessibility check and the announcements.
mod audit;
mod speech;
mod studio;
mod studio_artic;
mod studio_theme;
mod studio_plan;
mod studio_ui;
mod studio_ui2;
#[cfg(all(test, unix))]
mod studio_tests;
#[cfg(all(test, unix))]
mod studio_more_tests;
#[cfg(all(test, unix))]
mod real_studio_tests;

#[cfg(test)]
mod tests;
#[cfg(all(test, unix))]
mod engine_tests;
#[cfg(test)]
mod roll_tests;
#[cfg(all(test, unix))]
mod real_roll_tests;
#[cfg(test)]
mod link_tests;
#[cfg(test)]
mod sync_tests;
#[cfg(test)]
mod arrange_tests;
#[cfg(test)]
mod browser_tests;
#[cfg(test)]
mod wave_tests;
#[cfg(test)]
mod perf_tests;
#[cfg(test)]
mod transport_tests;
#[cfg(test)]
mod mixer_tests;
#[cfg(test)]
mod file_tests;
#[cfg(test)]
mod export_tests;
#[cfg(all(test, unix))]
mod real_sync_tests;
#[cfg(all(test, unix))]
mod real_transport_tests;
#[cfg(all(test, unix))]
mod real_arrange_tests;
#[cfg(all(test, unix))]
mod real_mixer_tests;
#[cfg(all(test, unix))]
mod real_file_tests;
#[cfg(test)]
mod record_tests;
#[cfg(all(test, unix))]
mod real_record_tests;
#[cfg(all(test, unix))]
mod real_export_tests;
#[cfg(test)]
mod plugin_tests;
#[cfg(all(test, unix))]
mod real_plugin_tests;
#[cfg(test)]
mod a11y_tests;
#[cfg(test)]
mod surface_tests;
#[cfg(all(test, unix))]
mod real_surface_tests;
#[cfg(test)]
mod desk_tests;
#[cfg(all(test, unix))]
mod real_desk_tests;
#[cfg(test)]
mod tools_tests;
#[cfg(all(test, unix))]
mod real_tools_tests;
#[cfg(all(test, unix))]
mod real_journey_tests;
#[cfg(all(test, unix))]
mod arrange_w2_tests;
#[cfg(all(test, unix))]
mod real_arrange_w2_tests;
#[cfg(test)]
mod proj_tests;
#[cfg(test)]
mod ptools_tests;
#[cfg(all(test, unix))]
mod real_ptools_tests;
#[cfg(all(test, unix))]
mod real_ptools_lists_tests;
#[cfg(test)]
mod fit_tests;
#[cfg(all(test, unix))]
mod real_proj_tests;
#[cfg(test)]
mod prefs_tests;
#[cfg(all(test, unix))]
mod real_prefs_tests;
// W7: recording, takes and audio editing.
mod audio_view;
mod rec_extras;
mod takes_view;
mod w7;
mod w7_ui;
mod wave_edit;
#[cfg(all(test, unix))]
mod w7_tests;
#[cfg(all(test, unix))]
mod real_w7_tests;
#[cfg(all(test, unix))]
mod real_w7b_tests;
#[cfg(all(test, unix))]
mod auto_lane_tests;
#[cfg(all(test, unix))]
mod ctl_lane_tests;
#[cfg(all(test, unix))]
mod launcher_w8_tests;
#[cfg(all(test, unix))]
mod arrange_w8_tests;
#[cfg(all(test, unix))]
mod mixer_w8_tests;
#[cfg(all(test, unix))]
mod real_w8_rig;
#[cfg(all(test, unix))]
mod real_auto_lane_tests;
#[cfg(all(test, unix))]
mod real_ctl_lane_tests;
#[cfg(all(test, unix))]
mod real_launcher_w8_tests;
#[cfg(all(test, unix))]
mod real_arrange_w8_tests;
#[cfg(all(test, unix))]
mod real_mixer_w8_tests;
#[cfg(all(test, unix))]
mod devices_w9_tests;
#[cfg(all(test, unix))]
mod real_devices_w9_tests;
#[cfg(all(test, unix))]
mod arr13_tests;
#[cfg(all(test, unix))]
mod real_arr13_tests;
#[cfg(all(test, unix))]
mod w15_tests;
#[cfg(all(test, unix))]
mod w15_mix_tests;
#[cfg(all(test, unix))]
mod w15_a11y_tests;
#[cfg(all(test, unix))]
mod real_w15_tests;
#[cfg(all(test, unix))]
mod real_w15_mix_tests;
#[cfg(all(test, unix))]
mod real_w15_sf2_tests;
#[cfg(test)]
mod roll_tools_tests;
#[cfg(all(test, unix))]
mod real_roll_tools_tests;
#[cfg(all(test, unix))]
mod w14_tools_tests;
#[cfg(all(test, unix))]
mod real_w14_tools_tests;
#[cfg(all(test, unix))]
mod a11y_canvas_tests;

use std::time::Duration;

use rune::{AppSpec, Key, KeyEvent, Tx, Waker};

use command::Command;
use model::Clip;
use state::*;

fn arg(args: &[String], name: &str) -> Option<String> {
    args.iter().position(|a| a == name).and_then(|i| args.get(i + 1)).cloned()
}

/// Bind the UI to a real engine instead of the demo project and the simulation:
///
/// - `--engine SOCKET` (or `ZENE_CONTROL_SOCKET`): attach to a running engine; closing the window
///   never stops it.
/// - `--engine-bin PATH` (or `ZENE_ENGINE_BIN`): start `PATH --engine` and supervise it, with
///   `--project FILE` to open, `--engine-config XML` for its settings, `--engine-sandbox` for a
///   silent throwaway world (its own HOME and a Dummy audio device: no sound, the user's settings
///   untouched) and `--engine-log-dir DIR` for the protocol log and the engine's output.
///
/// Whatever happens, the window opens; the engine chip and the status line say what happened.
#[cfg(unix)]
fn engine_session(args: &[String]) -> Option<zene_link::Session> {
    use zene_link::{EngineSpec, SessionOptions};
    let socket = arg(args, "--engine");
    let bin = arg(args, "--engine-bin");
    Some(if let Some(path) = socket.clone().or_else(|| bin.is_none().then(|| std::env::var("ZENE_CONTROL_SOCKET").ok()).flatten()) {
        zene_link::Session::attach(&path, SessionOptions::default())
    } else {
        let bin = bin.or_else(|| std::env::var("ZENE_ENGINE_BIN").ok())?;
        let mut spec = EngineSpec { project: arg(args, "--project").map(Into::into), config: arg(args, "--engine-config").map(Into::into), ..EngineSpec::new(bin) };
        let log_dir = arg(args, "--engine-log-dir").map(std::path::PathBuf::from);
        let editors = args.iter().any(|a| a == "--engine-editors");
        if args.iter().any(|a| a == "--engine-sandbox") {
            let root = log_dir.clone().unwrap_or_else(std::env::temp_dir).join(format!("zene-rune-sandbox-{}", std::process::id()));
            match zene_link::runtime::Sandbox::create(&root) {
                Ok(sb) => {
                    spec.config = Some(sb.config.clone());
                    spec.env = sb.env.clone();
                    spec.cwd = Some(sb.root.clone());
                }
                Err(e) => eprintln!("zene-rune: --engine-sandbox {}: {e}", root.display()),
            }
        }
        // `--engine-editors` (Q050-515): plug-in editor windows (`zene --engine --editors`, on the X11
        // or XWayland display this process has).
        if editors {
            zene_link::editors::ask_for_editors(&mut spec);
        }
        // A headless run (`--snap`, a script, a trace) is a throwaway: its engine is always stopped
        // when the run ends, on success and on every error path, edited project or not.
        zene_link::Session::supervise(spec, SessionOptions { log_dir, disposable: rune::is_headless(), ..Default::default() })
    })
}

#[cfg(unix)]
fn engine_app(args: &[String]) -> Option<App> {
    use engine::Engine;
    let mut engine = zene::ZeneEngine::start(engine_session(args)?);
    // Recovery copies (Q050-512): `--recovery-dir`, else ZENE_RUNE_RECOVERY_DIR, else inside the
    // sandbox for --engine-sandbox, else the user's state folder ($XDG_STATE_HOME/zene-rune/recovery).
    let recovery = arg(args, "--recovery-dir").map(std::path::PathBuf::from)
        .or_else(|| std::env::var_os("ZENE_RUNE_RECOVERY_DIR").map(std::path::PathBuf::from))
        .or_else(|| args.iter().any(|a| a == "--engine-sandbox").then(|| arg(args, "--engine-log-dir").map(std::path::PathBuf::from).unwrap_or_else(std::env::temp_dir).join(format!("zene-rune-sandbox-{}", std::process::id())).join("recovery")))
        .or_else(|| std::env::var_os("XDG_STATE_HOME").map(std::path::PathBuf::from).or_else(|| std::env::var_os("HOME").map(|h| std::path::PathBuf::from(h).join(".local/state"))).map(|d| d.join("zene-rune/recovery")));
    engine.files.recovery.configure(recovery);
    let model = engine.take_reload().unwrap_or_else(zene::empty_project);
    let sentence = engine.session.status().sentence();
    let notices = engine.take_notices();
    let mut app = App::with(model, Box::new(engine));
    app.zoom_fit();
    app.link_seen = app.engine.link_status().cloned();
    app.status = notices.last().cloned().unwrap_or(sentence);
    Some(app)
}

/// `--render-check OUT.wav [--render-range START:END | --render-range loop]` with `--engine-bin` or
/// `--engine`: no window. Asks the engine for an OFFLINE render (`render.render`) of the range (engine
/// ticks; `loop` is the arrangement loop; default the whole project), measures the WAV (peak, RMS,
/// duration, non-silent 100 ms windows) and prints it as JSON. This is the developer's evidence that
/// what the transport plays is not silence; it never plays anything and is never an audible check.
/// Exit 0 when rendered and measured, 1 otherwise.
#[cfg(unix)]
fn render_check_cli(args: &[String]) -> Option<i32> {
    let out = arg(args, "--render-check")?;
    let mut s = engine_session(args).or_else(|| {
        eprintln!("zene-rune: --render-check needs --engine SOCKET or --engine-bin PATH");
        None
    })?;
    if let Err(st) = s.wait_ready(zene::STARTUP_WAIT) {
        eprintln!("zene-rune: --render-check: {}", st.sentence());
        return Some(1);
    }
    let range = match arg(args, "--render-range").as_deref() {
        None => None,
        Some("loop") => s.connection().and_then(|c| c.call("transport.loop_get", serde_json::json!({}), std::time::Duration::from_secs(10)).ok()).and_then(|v| v["start_ticks"].as_i64().zip(v["end_ticks"].as_i64())),
        Some(r) => r.split_once(':').and_then(|(a, b)| a.parse().ok().zip(b.parse().ok())),
    };
    let code = match zene_link::render::render_check(&s.socket_path(), std::path::Path::new(&out), range, std::time::Duration::from_secs(600)) {
        Ok(rc) => {
            println!("{}", serde_json::to_string_pretty(&rc.to_json()).unwrap_or_default());
            0
        }
        Err(e) => {
            eprintln!("zene-rune: --render-check: {e}");
            1
        }
    };
    let _ = s.stop_if_clean();
    Some(code)
}

#[cfg(not(unix))]
fn render_check_cli(args: &[String]) -> Option<i32> {
    arg(args, "--render-check").map(|_| {
        eprintln!("zene-rune: --render-check needs the unix-socket engine link; Windows is Q050-524");
        1
    })
}

#[cfg(not(unix))]
fn engine_app(args: &[String]) -> Option<App> {
    if let Some(path) = arg(args, "--engine").or_else(|| arg(args, "--engine-bin")) {
        eprintln!("zene-rune: {path}: the engine link on Windows needs the named-pipe transport (Q050-524); showing the demo");
    }
    None
}

fn init() -> App {
    let args = rune::extra_args();
    let mut app = engine_app(&args).unwrap_or_else(App::new);
    rune_settings(&mut app, &args);
    if let Some(path) = args.iter().position(|a| a == "--commands").and_then(|i| args.get(i + 1)) {
        match std::fs::read_to_string(path).map_err(|e| e.to_string()).and_then(|text| app.run_script(&text)) {
            Ok(n) => app.status = format!("Ran {n} commands from {path}"),
            Err(e) => {
                eprintln!("zene-rune: --commands {path}: {e}");
                app.status = format!("Command script failed: {e}");
            }
        }
    }
    // `--settle-ms N` (headless snapshots of an engine): follow the engine up to N ms before the
    // first frame, until nothing is in flight (the project, the library, the waveforms on screen).
    if let Some(ms) = arg(&args, "--settle-ms").and_then(|v| v.parse::<u64>().ok()) {
        settle(&mut app, std::time::Duration::from_millis(ms));
    }
    app.sync_live();
    app
}

/// Rune's own settings (W6): `--rune-settings PATH`, else inside the sandbox for `--engine-sandbox`
/// (a throwaway run never touches the user's file), else `$XDG_CONFIG_HOME/zene-rune/settings.json`.
fn rune_settings(app: &mut App, args: &[String]) {
    let sandbox = args.iter().any(|a| a == "--engine-sandbox").then(|| arg(args, "--engine-log-dir").map(std::path::PathBuf::from).unwrap_or_else(std::env::temp_dir).join(format!("zene-rune-sandbox-{}", std::process::id())).join("rune-settings.json"));
    let file = arg(args, "--rune-settings").map(std::path::PathBuf::from).or(sandbox).or_else(prefs::default_file);
    if let Some(f) = &file {
        match prefs::RuneSettings::load(f) {
            Ok((r, notes)) => {
                app.prefs.rune = r;
                if !notes.is_empty() {
                    app.status = format!("Rune's settings ({}): {}", f.display(), notes.join("; "));
                }
            }
            Err(e) => app.status = format!("Rune's settings were not read: {e}"),
        }
    }
    app.theme = match app.prefs.rune.theme {
        prefs::ThemeChoice::Light => Some(false),
        prefs::ThemeChoice::Dark | prefs::ThemeChoice::HighContrast => Some(true),
        prefs::ThemeChoice::System => None,
    };
    app.prefs.file = file;
    // Only the window a person runs opens links in the system browser. (`--snap` is Rune's own
    // flag, so it is never among `args`: ask Rune.)
    app.prefs.open_links = !rune::is_headless();
}

/// Follow the engine (bounded) until it is idle: for `--snap` on a real engine.
fn settle(app: &mut App, limit: std::time::Duration) {
    let t0 = std::time::Instant::now();
    let mut quiet = 0;
    while t0.elapsed() < limit && quiet < 5 {
        let now = t0.elapsed().as_secs_f64();
        let mut wants = crate::desk_ui::wants(app);
        wants.extend(crate::speech::desk_wants(app));
        wants.extend(crate::w10::wants(app));
        wants.extend(crate::w16::wants(app));
        app.engine.desk_want(&wants);
        let wants = crate::proj_ui::wants(app);
        app.engine.proj_want(&wants);
        // W5: the Project panel asks for the catalogue (its choices) and reopens after file acts.
        app.proj_follow();
        app.engine.advance(now, &app.project);
        app.follow_link();
        // A command picked before the catalogue was read opens (and its queued entries run) here too (W1).
        crate::shell_ui::sync_watch(app);
        crate::arrange_lane::follow(app);
        app.follow_tools();
        if app.lib_on() && app.search.text != app.lib_filter.text {
            app.run(Command::LibQuery);
        }
        if app.engine.real_waves() {
            let wants = visible_audio(app);
            app.engine.want_waves(&wants);
        }
        quiet = if app.engine.idle() { quiet + 1 } else { 0 };
        std::thread::sleep(std::time::Duration::from_millis(10));
    }
}

fn setup(s: &mut App, waker: Waker) {
    s.art.load(waker);
}

/// Before every frame: advance the engine and publish what it reports to the live values.
/// Returns true (re-run the view) only when something the view itself reads has changed.
pub fn poll(s: &mut App, now: f64, tx: &mut Tx) -> bool {
    s.engine.gesture(s.gesture.is_some());
    s.engine.advance(now, &s.project);
    let mut changed = s.follow_link();
    changed |= s.follow_tools();
    // The engine library follows the search text as it is typed (one query a frame at most; an
    // answer to an older text is dropped when it comes).
    if s.lib_on() && s.search.text != s.lib_filter.text {
        s.run(Command::LibQuery);
        changed = true;
    }
    // Real waveforms: the audio clips on screen and the detail their widths need.
    if s.engine.real_waves() {
        let wants = visible_audio(s);
        s.engine.want_waves(&wants);
        let v = s.engine.waves_version();
        if WAVES_SEEN.with(|w| w.replace(v)) != v {
            changed = true;
        }
    }
    // The inspector shows a single audio clip: its file, if the engine has not said it yet.
    if let [id] = s.sel.clips() {
        let id = *id;
        s.engine.need_clip_facts(id);
    }
    // The mixer scrolled: the strips near the new position are built.
    let mv = s.mixer_view.get();
    if MIXER_SEEN.with(|m| m.replace(mv)) != mv {
        changed = true;
    }
    // The engine's mixer facts or the held peaks changed: the strips that show them rebuild.
    let mixer_seen = (s.engine.mixer_view().map_or(0, |m| m.version), s.engine.snapshot().peaks.iter().map(|p| ((p.1 * 10.0).round() as i64, p.2)).collect::<Vec<_>>());
    if MIXER_FACTS.with(|m| m.replace(mixer_seen.clone())) != mixer_seen {
        changed = true;
    }
    // Plug-in editors and instrument parameters (Q050-515): rebuild on a change; while an editor is
    // open its device is reread at a bounded rate, so frames keep coming to take the answers.
    let plugins = s.engine.plugins().map_or((0, false), |p| (p.version, !p.open.is_empty()));
    if plugins.1 || s.plugins.drag.is_some() {
        tx.wake_after(Duration::from_millis(100));
    }
    // The desk panels on screen say which engine reads they need (W3); nothing is read for a hidden one.
    let mut wants = crate::desk_ui::wants(s);
    wants.extend(crate::speech::desk_wants(s));
    wants.extend(crate::w10::wants(s));
    wants.extend(crate::w16::wants(s));
    s.engine.desk_want(&wants);
    // W10: keep-on-top asked of the window, ended tasks said, the smooth-scroll follow.
    changed |= crate::w10::poll(s, tx);
    changed |= crate::w16::poll(s);
    // The Project panel's shown view says which reads it needs (W5); a requested system file dialog
    // is handed to Rune with this frame's Tx.
    let wants = crate::proj_ui::wants(s);
    s.engine.proj_want(&wants);
    crate::pick::deliver(s, tx);
    let lib_version = s.engine.library().map_or(0, |l| l.version);
    if LIB_SEEN.with(|v| v.replace(lib_version)) != lib_version {
        changed = true;
    }
    if s.quit_requested {
        tx.quit();
    }
    // The title says what is behind the window: the demo's simulation, or a real engine and its state.
    let title = window_title(s);
    TITLE.with(|t| {
        if *t.borrow() != title {
            tx.set_title(title.clone());
            *t.borrow_mut() = title;
        }
    });
    let playing = s.playing();
    changed |= playing != s.was_playing;
    for (id, peaks) in s.engine.take_model_patch() {
        if let Some(Clip { kind: model::ClipKind::Audio { peaks: p, .. }, .. }) = s.project.clip_mut(id) {
            *p = peaks;
            changed = true;
        }
    }
    s.was_playing = playing;
    if playing && !s.arr.auto.no_follow && !crate::w10::smooth_follow(s) {
        // Page the timeline when the playhead leaves it (W8: unless Follow Playback is off).
        let pos = s.engine.snapshot().position;
        let x = s.tick_to_x(pos);
        if x > s.lanes_width() - 12.0 || x < 0.0 {
            let before = s.scroll;
            s.set_scroll(pos - 24.0 / s.px_per_tick());
            changed |= s.scroll != before;
        }
    }
    changed |= s.sync_fields();
    // Keyboard focus on a track row (or its buttons) or a clip that the arrangement has scrolled
    // out of view: scroll it in, as Rune does for its own scroll views (the lanes scroll by hand).
    if let Some(k) = tx.focused().map(str::to_owned) {
        changed |= reveal_focused(s, &k);
    }
    s.sync_live();
    // W12: launcher changes, song transitions, peak crossings and a spoken level are queued to be said;
    // an accessibility check that ran after the last frame is shown.
    crate::speech::follow(s);
    changed |= crate::audit::take(s);
    if s.studio.audit_asked {
        tx.wake_after(Duration::from_millis(50));
    }
    // W6: full screen, links and announcements the window's commands asked for.
    changed |= crate::prefs::poll(s, tx);
    crate::access::frame();
    // S5 proposal: the readouts are live values the accessibility tree does not follow, so speak
    // what changed: the tempo, and where the playhead is when it stops or is moved while stopped.
    let pos = s.engine.snapshot().position;
    let tempo = s.project.tempo as f64;
    // Spoken as the announcement level allows, and logged (W6: `prefs::say`).
    A11Y_LAST.with(|last| {
        let (was_playing, was_pos, was_tempo) = last.get();
        if was_tempo.is_some_and(|t| t != tempo) {
            let words = format!("Tempo {} bpm", s.engine.tempo_rule().text(tempo as f32));
            crate::prefs::say(s, tx, words, false);
        } else if !playing && (was_playing || was_pos.is_some_and(|p| p != pos)) {
            let words = format!("Position {}, {}", s.live.position.get(), s.live.clock.get());
            crate::prefs::say(s, tx, words, false);
            changed = true;
        }
        last.set((playing, Some(pos), Some(tempo)));
    });
    // Replies that change no store model but are shown re-run the view, by one version each: the
    // recording state (Q050-514: input, levels, takes), the render question's settings reads and a
    // finished render (Q050-513: `Renderer::settings_seen`, `finished`), and the plug-in editors and
    // instruments' parameters (Q050-515). Without this such a view waited for an unrelated change.
    let shown = (
        s.engine.recording().map_or(0, |r| r.version),
        s.engine.renderer_ref().map_or((0, 0), |r| (r.finished, r.settings_seen)),
        plugins.0,
        // The command surface and the shell panels (W1): runs answered, reads, the catalogue.
        s.engine.surface().map_or(0, |v| v.version),
        s.engine.desk().map_or(0, |d| d.version),
        crate::arrange_lane::follow(s),
        s.engine.tools().map_or(0, |v| v.version),
        // W5: the Project panel's reads.
        s.engine.proj().map_or(0, |v| v.version),
    );
    if SHOWN_SEEN.with(|v| v.replace(shown)) != shown {
        changed = true;
    }
    // Runs in flight and panels following reads need frames to take their answers (W1).
    if crate::shell_ui::sync_watch(s) {
        tx.wake_after(Duration::from_millis(100));
    }
    // A render in the background: its card follows it (Q050-513).
    if let Some(r) = s.engine.renderer_ref() {
        if r.running() {
            tx.wake_after(Duration::from_millis(100));
            changed = true;
        }
    }
    if playing || !s.engine.snapshot().meters_idle() {
        tx.wake_after(Duration::from_millis(8));
    }
    // W5: the Project panel's reads awaited, or its polled render queue and stem jobs shown.
    // W11: the Tools panel's reads awaited, or its polled meter, mastering run and latency ping shown.
    if s.show_dock && s.dock_tab == DockTab::Tools {
        tx.wake_after(Duration::from_millis(if s.engine.idle() { 200 } else { 100 }));
    }
    if s.show_dock && s.dock_tab == DockTab::Project {
        let polled = matches!(s.proj.view(), proj::ProjView::Render);
        if polled || !s.engine.idle() {
            tx.wake_after(Duration::from_millis(if polled { 250 } else { 100 }));
        }
    }
    // W4: answers awaited, or a polled view shown (the launcher's cells, the tuner).
    if let Some(ms) = s.tools_wake_ms() {
        tx.wake_after(Duration::from_millis(ms));
    }
    if changed {
        tx.instant();
    }
    changed
}

/// Scroll the arrangement so the focused track row or clip is on screen. True when it scrolled.
pub fn reveal_focused(s: &mut App, key: &str) -> bool {
    let id = |p: &str| key.strip_prefix(p).and_then(|r| r.parse::<u32>().ok());
    let (track, tick) = if let Some(c) = id("clip-").and_then(|c| s.project.clip(c)) {
        (c.track, Some(c.start))
    } else if let Some(t) = ["track-", "mute-", "solo-", "arm-"].iter().find_map(|p| id(p)) {
        (t, None)
    } else {
        return false;
    };
    let Some(i) = s.project.lanes().position(|t| t.id == track) else { return false };
    let (th, h, before) = (s.track_height(), s.lanes_rect[3], (s.scroll_y, s.scroll));
    let y = i as f32 * th;
    if y < s.scroll_y {
        s.scroll_y = y;
    } else if y + th > s.scroll_y + h && h > th {
        s.scroll_y = y + th - h;
    }
    if let Some(start) = tick {
        let x = s.tick_to_x(start as f64);
        if x < 0.0 || x > s.lanes_width() - 12.0 {
            s.set_scroll(start as f64 - 24.0 / s.px_per_tick());
        }
    }
    (s.scroll_y, s.scroll) != before
}

/// The window's title for the app's mode: never "simulated playback" with an engine attached.
pub fn window_title(s: &App) -> String {
    match s.engine.link_status() {
        None => "Zene Studio (Rune prototype, demo project, simulated playback, no audio)".to_string(),
        Some(st) if st.is_ready() => format!("{} - Zene Studio (Rune prototype, engine connected)", s.file_title().unwrap_or_else(|| s.project.name.clone())),
        Some(st) => format!("Zene Studio (Rune prototype, engine: {})", st.label()),
    }
}

/// (clip, buckets) for the audio clips the lanes show now.
fn visible_audio(s: &App) -> Vec<(model::ClipId, u32)> {
    let (w, h, th) = (s.lanes_width(), s.lanes_rect[3], s.track_height());
    let shown: std::collections::HashSet<model::TrackId> = s.project.lanes().enumerate()
        .filter(|(i, tr)| tr.kind == model::TrackKind::Audio && *i as f32 * th - s.scroll_y + th >= 0.0 && *i as f32 * th - s.scroll_y <= h)
        .map(|(_, tr)| tr.id).collect();
    let mut out = Vec::new();
    for c in s.project.clips.iter().filter(|c| !c.is_midi() && shown.contains(&c.track)) {
        let (x, cw) = (s.tick_to_x(c.start as f64), (c.len as f64 * s.px_per_tick()) as f32);
        if x + cw >= 0.0 && x <= w {
            out.push((c.id, model::wave_buckets(cw.max(4.0))));
        }
    }
    out
}

thread_local! {
    static MIXER_SEEN: std::cell::Cell<(f32, f32)> = const { std::cell::Cell::new((0.0, 0.0)) };
    static WAVES_SEEN: std::cell::Cell<u64> = const { std::cell::Cell::new(0) };
    static MIXER_FACTS: std::cell::RefCell<(u64, Vec<(i64, bool)>)> = const { std::cell::RefCell::new((0, Vec::new())) };
    static LIB_SEEN: std::cell::Cell<u64> = const { std::cell::Cell::new(0) };
    #[allow(clippy::type_complexity)]
    static SHOWN_SEEN: std::cell::Cell<(u64, (u64, u64), u64, u64, u64, u64, u64, u64)> = const { std::cell::Cell::new((0, (0, 0), 0, 0, 0, 0, 0, 0)) };
    static TITLE: std::cell::RefCell<String> = const { std::cell::RefCell::new(String::new()) };
    static A11Y_LAST: std::cell::Cell<(bool, Option<f64>, Option<f64>)> = const { std::cell::Cell::new((false, None, None)) };
}

/// Focused controls whose arrow keys move within their group (tabs, radio chips and choices,
/// menu items): there the arrows are the group's, never the Edit menu's nudge or transpose.
const ARROW_GROUPS: &[&str] = &["tab-", "chip-", "root-", "tag-", "record-mon-", "color-", "render-format-", "render-range-", "render-preset-", "mi-", "pal-"];

pub fn on_key(s: &mut App, ev: &KeyEvent, tx: &mut Tx) -> bool {
    // W6: the Space a Return was sent on as reached the app: no control took it; it never plays.
    if access::swallow_sent_space(ev) {
        return true;
    }
    // W6: Shift+arrows are a focused fader's or pan's fine steps (Rune hands them to the app).
    if s.prefs.open.is_none() && s.menu.is_none() && access::fine_step(s, tx.focused(), ev) {
        return true;
    }
    if matches!(ev.key, Key::Left | Key::Right | Key::Up | Key::Down) && tx.focused().is_some_and(|k| ARROW_GROUPS.iter().any(|p| k.starts_with(p))) {
        return false;
    }
    if s.palette.is_some() {
        return ui::palette_key(s, ev, tx);
    }
    // W16: a focused table's keys are its own (`table.rs`), never a project shortcut.
    if tx.focused().is_some_and(|k| k.starts_with("tbl-")) && table::owns(ev) {
        return false;
    }
    // W10: F1 (Help for This), Shift+F1 (What's This?), and Escape out of What's This? or the tool menu.
    if crate::w10::on_key(s, ev, tx) {
        return true;
    }
    // The Preferences window is modal (W6): its keys, never a project shortcut behind it.
    if s.prefs.open.is_some() {
        return prefs_cmd::on_key(s, ev, tx);
    }
    // A file question is modal: Escape cancels, Enter takes the default answer, nothing else edits.
    if s.file_dialog.is_some() {
        match ev.key {
            Key::Escape => s.run(Command::DialogCancel),
            Key::Enter => s.run(Command::DialogOk),
            // Focus moves inside the dialog (a Rune modal keeps it there).
            Key::Tab | Key::Left | Key::Right | Key::Up | Key::Down => return false,
            // W5: the question's own actions (Browse, version up/down) keep the key map's chords.
            _ => {
                if let Some(a) = s.prefs.rune.keys.action_for(ev).filter(|a| matches!(a.id, "file.dialog_browse" | "file.version_up" | "file.version_down")) {
                    s.run(a.command.clone());
                }
            }
        }
        return true;
    }
    // W8's crossfade editor is modal too (integration): Escape closes it, nothing behind it edits.
    if s.arr.xfade.is_some() {
        match ev.key {
            Key::Escape => s.arr.xfade = None,
            Key::Tab | Key::Left | Key::Right | Key::Up | Key::Down | Key::Enter => return false,
            _ => {}
        }
        return true;
    }
    // The render question is modal too (Q050-513).
    if s.export.dialog.is_some() {
        match ev.key {
            Key::Escape => s.run(Command::Export(export::ExportCmd::CloseDialog)),
            Key::Enter => s.run(Command::Export(export::ExportCmd::Start)),
            Key::Tab | Key::Left | Key::Right | Key::Up | Key::Down => return false,
            _ => {}
        }
        return true;
    }
    // W8: keyboard step input and Perform Mode take their keys while they are on, before W6's
    // Return-presses-focus (Perform's Enter launches the selected scene) and the key map (integration).
    if s.menu.is_none() && (s.step_key(ev) || s.perform_key(ev)) {
        return true;
    }
    // W6: Return presses the focused control (it goes on as Space), as on Windows and the web.
    if s.menu.is_none() && access::enter_presses(ev, tx) {
        return true;
    }
    if s.menu.is_some() {
        // An open menu is modal: Escape closes it; every other key is the menu's (arrows move
        // between its items, Space and Enter run the focused one), never a project shortcut.
        if ev.key == Key::Escape {
            s.run(Command::CloseOverlays);
            return true;
        }
        return false;
    }
    // Arrow keys in the browser list (on selected notes they are the Notes menu's commands).
    if s.notes_active() {
        // Up/Down and the other arrows are the Notes and Edit menus' keys: handled below.
    } else if let (true, Some(cur)) = (s.lib_on(), s.lib_sel.clone()) {
        // The engine library's list: Up/Down move the highlight; past the last item, the next page.
        let keys: Vec<String> = s.engine.library().map(|l| l.items.iter().map(|i| i.key.clone()).collect()).unwrap_or_default();
        let i = keys.iter().position(|k| *k == cur);
        let next = match (&ev.key, i) {
            (Key::Down, Some(i)) if i + 1 == keys.len() => {
                s.run(Command::LibMore);
                return true;
            }
            (Key::Down, Some(i)) => keys.get(i + 1).cloned(),
            (Key::Up, Some(i)) if i > 0 => keys.get(i - 1).cloned(),
            _ => None,
        };
        if let Some(n) = next {
            let idx = keys.iter().position(|k| *k == n).unwrap_or(0);
            s.lib_sel = Some(n);
            tx.scroll_into_view(format!("lib-{idx}"));
            return true;
        }
    } else if let Some(cur) = s.browse_sel {
        let found = browser::visible_items(s);
        let i = found.iter().position(|i| *i == cur);
        let next = match (&ev.key, i) {
            (Key::Down, Some(i)) => found.get(i + 1).copied(),
            (Key::Up, Some(i)) if i > 0 => found.get(i - 1).copied(),
            _ => None,
        };
        if let Some(n) = next {
            s.browse_sel = Some(n);
            tx.scroll_into_view(format!("item-{n}"));
            return true;
        }
    }
    if ev.key == Key::Escape && (s.browse_sel.is_some() || s.lib_sel.is_some()) && s.sel == Selection::None && s.sel_notes.is_empty() {
        s.browse_sel = None;
        s.lib_sel = None;
        return true;
    }
    // Rune's key map (W6): the defaults with the person's changes.
    if let Some(a) = s.prefs.rune.keys.action_for(ev) {
        s.menu = None;
        s.run(a.command.clone());
        return true;
    }
    false
}

thread_local! {
    /// The running app's handle, for reopening the window when closing it needs a question first.
    static HANDLE: std::cell::RefCell<Option<rune::AppHandle<App>>> = const { std::cell::RefCell::new(None) };
}

/// The window's close button (or Cmd-Q, or the window manager): close at once when nothing can be
/// lost; otherwise bring the window back with the save / discard / cancel question. Rune cannot
/// veto a close, so the window keeps running hidden (`keep_running`) and is shown again.
fn on_close(s: &mut App, tx: &mut Tx) {
    if !s.quit_requested && s.exit_prompt.is_none() {
        s.run(Command::Quit);
    }
    if s.quit_requested || rune::quitting() {
        tx.quit();
    } else {
        HANDLE.with(|h| {
            if let Some(h) = h.borrow().as_ref() {
                h.open();
            }
        });
    }
}

fn main() {
    let raw: Vec<String> = std::env::args().collect();
    if let Some(code) = render_check_cli(&raw) {
        std::process::exit(code);
    }
    let app = rune::App::new(AppSpec::<App> {
        min_size: Some((1100.0, 640.0)),
        setup: Some(setup),
        poll: Some(poll),
        on_key: Some(on_key),
        scenes: SCENES,
        ..AppSpec::new("Zene Studio (Rune prototype)", (1366.0, 768.0), init, ui::view)
    })
    .keep_running()
    // Tab and Shift-Tab reach every control, buttons included, on every platform: macOS's default
    // (Keyboard navigation off) would skip buttons, and keyboard-only use of the DAW needs them (Q050-516).
    .tab_visits_controls(true)
    .on_close(on_close)
    // Rune's window's native id, for placing plug-in editors beside it (Q050-515).
    .on_window(|h| {
        plugins::note_window(h);
        w10::note_window(h);
    })
    // W12: Help > Accessibility Check walks the tree the window presented.
    .on_frame_drawn(audit::on_frame);
    plugins::set_native_window(plugins::NativeWindow { expected: true, ..Default::default() });
    HANDLE.with(|h| *h.borrow_mut() = Some(app.handle()));
    app.run();
}

/// Prepared states for snapshots and checks. Each goes through the command layer.
const SCENES: &[(&str, fn(&mut App))] = &[
    ("clip", |s| {
        let id = s.project.clips.iter().find(|c| c.name == "Verse 1 (take 3)").map(|c| c.id).unwrap_or(0);
        s.run(Command::SelectClip(id, false));
        s.browse_sel = Some(2);
    }),
    ("piano", |s| {
        let id = s.project.clips.iter().find(|c| c.is_midi() && c.name == "Keys verse").map(|c| c.id).unwrap_or(0);
        s.run(Command::SelectClip(id, false));
        s.run(Command::OpenPianoRoll(id));
        let first = s.pr_notes().iter().min_by_key(|n| n.start).map(|n| n.id);
        s.sel_notes = first.into_iter().collect();
    }),
    ("track", |s| {
        s.run(Command::SelectTrack(demo::T_KEYS));
        s.run(Command::SetSolo(demo::T_KEYS, true));
        s.run(Command::SetMute(demo::T_FX, true));
    }),
    ("playing", |s| {
        s.run(Command::Seek(13 * model::BAR));
        s.run(Command::Play);
    }),
    ("menu", |s| s.run(Command::OpenMenu(MenuId::Edit))),
    ("palette", |s| {
        s.run(Command::OpenPalette);
        if let Some(p) = &mut s.palette {
            p.query = rune::TextEdit::new("mute");
            p.query.focused = true;
        }
    }),
    ("search", |s| {
        s.search = rune::TextEdit::new("bass");
        s.browse_sel = Some(13);
    }),
    ("light", |s| {
        s.theme = Some(false);
        s.run(Command::SelectClip(105, false));
    }),
    ("compact", |s| {
        s.run(Command::ToggleBrowser);
        s.run(Command::ToggleInspector);
        s.run(Command::SetDensity(Density::Compact));
    }),
];
