//! W20 on the real engine without a window (gated on `ZENE_ENGINE_BIN`): this window attached as its
//! front end, the key map and the layouts it keeps, the previews. Every caller is another connection.

use std::time::{Duration, Instant};

use rune::{Key, Mods};
use serde_json::{Value, json};
use zene_link::LinkError;

use crate::command::{Command, action};
use crate::front::HANDLES;
use crate::keymap::parse_chord;
use crate::prefs_cmd::PrefsCmd;
use crate::real_w8_rig::{Rig, T};
use crate::state::DockTab;
use crate::w16::W16Cmd;
use crate::ws::WsCmd;

fn until(r: &mut Rig, what: &str, f: impl Fn(&mut Rig) -> bool) {
    let t0 = Instant::now();
    while !f(r) {
        assert!(t0.elapsed() < T, "{what}");
        r.frame();
    }
}
/// Another client's call, waiting on its own thread while this window goes on drawing.
fn ask(r: &mut Rig, cmd: &str, args: Value) -> Result<Value, (String, String)> {
    let (c, name) = (r.c2.clone(), cmd.to_string());
    let t = std::thread::spawn(move || c.call(&name, args, T));
    while !t.is_finished() {
        r.frame();
    }
    let a = t.join().unwrap();
    r.settle();
    a.map_err(|e| match e {
        LinkError::Remote { kind, message, .. } => (kind, message),
        e => ("link".into(), e.to_string()),
    })
}
fn ok(r: &mut Rig, cmd: &str, args: Value) -> Value {
    ask(r, cmd, args.clone()).unwrap_or_else(|e| panic!("{cmd} {args}: {e:?}"))
}
fn attached(name: &str) -> Option<Rig> {
    let mut r = Rig::start(name)?;
    until(&mut r, "attached, with the key map read", |r| r.rt.state.prefs.engine_keys.is_some());
    Some(r)
}
fn chord(r: &Rig, id: &str) -> Option<String> {
    r.rt.state.prefs.keys().chord_of(id).map(|c| c.label())
}
fn label(t: &str) -> Option<String> {
    parse_chord(t).ok().map(|c| c.label())
}

#[test]
fn real_engine_w20_the_window_answers_the_engines_interface_commands() {
    let Some(mut r) = attached("w20-attach") else { return };
    let s = r.call("interface.get_state", json!({}));
    assert_eq!((&s["attached"], &s["name"], s["handles"].as_array().map(Vec::len)), (&json!(true), &json!("Rune"), Some(HANDLES.len())));
    r.call("track.add", json!({"type": "instrument", "name": "Lead"}));
    r.settle();
    let t = r.rt.state.project.tracks.iter().find(|t| t.name == "Lead").unwrap().id;
    let clip = r.call("clip.add", json!({"track": format!("trk-{t}"), "position": 192, "length": 192, "name": "riff"}))["id"].as_str().unwrap().to_string();
    r.settle();
    let d0 = r.depth();
    let mut slowest = Duration::ZERO;
    // Every command it claims, with arguments it accepts; what it did is read from the window.
    let calls = [
        ("window.get_state", json!({})), ("window.set_view", json!({"view": "mix"})), ("window.set_view", json!({"view": "arrange"})), ("window.toggle", json!({"editor": "mixer"})),
        ("window.select", json!({"track": format!("trk-{t}")})), ("window.focus_panel", json!({"panel": "mixer"})), ("window.pin", json!({"panel": "inspector"})),
        ("window.fullscreen", json!({"enabled": true})), ("window.fullscreen", json!({"enabled": false})), ("window.stay_on_top", json!({"enabled": true})),
        ("window.command_palette", json!({})), ("window.settings", json!({})), ("window.shortcuts", json!({})), ("window.ask", json!({})), ("app.about", json!({})),
        ("window.start_hub", json!({})), ("window.undo_history", json!({})), ("window.tempo_map", json!({})), ("window.modulators", json!({})), ("window.livecode", json!({})),
        ("collab.show_panel", json!({})), ("window.large_clock", json!({})), ("window.tuner", json!({})), ("window.tool_menu", json!({})), ("task.show", json!({"shown": true})),
        ("app.help", json!({})), ("arrangement.set_tool", json!({"tool": "select"})), ("arrangement.zoom", json!({"pixels_per_bar": 200})), ("arrangement.zoom", json!({"step": 1})),
        ("arrangement.zoom_back", json!({})), ("arrangement.zoom_forward", json!({})), ("arrangement.zoom_toggle", json!({})), ("arrangement.scroll", json!({"position": 192})),
    ];
    for (cmd, args) in &calls {
        let t0 = Instant::now();
        ok(&mut r, cmd, args.clone());
        slowest = slowest.max(t0.elapsed());
    }
    assert!(slowest < Duration::from_secs(4), "inside the engine's five seconds: {slowest:?}");
    assert_eq!((r.rt.state.dock_tab, r.rt.state.w10.pin_inspector, r.depth()), (DockTab::W10(crate::w10::Tab::Manual), true, d0), "shown, and no edit");
    let left: Vec<_> = HANDLES.iter().filter(|h| !calls.iter().any(|c| c.0 == **h) && !matches!(**h, "arrangement.nudge" | "plugin.selected_load" | "window.layout_apply" | "window.layout_project_apply" | "app.tour" | "window.phase_scope")).collect();
    assert!(left.is_empty(), "{left:?} not tried");
    // The two that edit: one step each, on the selected objects.
    ok(&mut r, "window.select", json!({"clip": clip}));
    ok(&mut r, "arrangement.nudge", json!({"direction": "right", "amount": 48}));
    let at = r.call("clip.list", json!({"track": format!("trk-{t}")}))["clips"].as_array().unwrap().iter().find(|c| c["clip"] == *clip).unwrap()["start"].clone();
    assert_eq!((at, r.depth()), (json!(240), d0 + 1));
    let devices = r.call("plugin.list", json!({"kind": "effect"}));
    let device = devices["devices"].as_array().unwrap().iter().find(|d| d["name"] == "amplifier").unwrap()["id"].clone();
    let ch = r.call("mixer.add_channel", json!({}))["channel"].clone();
    r.settle();
    ok(&mut r, "window.select", json!({"channel": ch}));
    let loaded = ok(&mut r, "plugin.selected_load", json!({"device": device}));
    assert!(loaded["plugin"].is_string() || loaded["id"].is_string(), "{loaded}");
    // A refusal reaches the caller with this window's reason.
    let e = ask(&mut r, "window.select", json!({"clip": "clip-99999"})).unwrap_err();
    assert!(e.0 == "not_found" && e.1.contains("clip-99999"), "{e:?}");
    // The window goes: the engine has no front end, and says so to the next caller.
    let c = r.c2.clone();
    r.rt.update(|s, _| s.run(Command::Prefs(PrefsCmd::Close)));
    r.link().front.detach();
    until(&mut r, "detached", |_| c.call("interface.get_state", json!({}), T).unwrap()["attached"] == false);
    let e = c.call("window.get_state", json!({}), T).unwrap_err();
    assert_eq!(e.remote_kind(), Some("requires"), "{e}");
    r.finish("w20-attach.mmpz", &json!({"slowest_ms": slowest.as_millis() as u64, "tried": calls.len()}));
}

#[test]
fn real_engine_w20_the_key_map_is_the_engines_with_undo_presets_and_a_file() {
    let Some(mut r) = attached("w20-keys") else { return };
    let rows = r.call("shortcuts.list", json!({}));
    assert_eq!(rows["count"].as_u64(), Some(crate::command::ACTIONS.len() as u64), "the engine lists this window's actions");
    let own = action("clip.split").unwrap().chord.map(|c| c.label());
    assert_eq!(chord(&r, "clip.split"), own);
    let d0 = r.depth();
    let bind = |r: &mut Rig, id: &'static str, k: &str| {
        let c = parse_chord(k).unwrap();
        r.run(Command::Prefs(PrefsCmd::Bind(id, Some(c))));
    };
    bind(&mut r, "clip.split", "Primary+Shift+9");
    until(&mut r, "the new key is in the map", |r| chord(r, "clip.split") == label("Primary+Shift+9"));
    let row = |r: &Rig, id: &str| r.call("shortcuts.list", json!({}))["bindings"].as_array().unwrap().iter().find(|b| b["id"] == id).unwrap().clone();
    assert_eq!((&row(&r, "clip.split")["keys"], r.depth()), (&json!("Ctrl+Shift+9"), d0 + 1));
    // Taken over from the other action: one step; Undo brings both back.
    bind(&mut r, "transport.record", "Primary+Shift+9");
    assert!(r.rt.state.prefs.clash.is_some());
    r.run(Command::Prefs(PrefsCmd::ClashReplace));
    until(&mut r, "moved", |r| chord(r, "transport.record") == label("Primary+Shift+9") && chord(r, "clip.split").is_none());
    assert_eq!(r.depth(), d0 + 2);
    r.run(Command::Undo);
    until(&mut r, "undone", |r| chord(r, "clip.split") == label("Primary+Shift+9"));
    r.run(Command::Prefs(PrefsCmd::ResetKey("clip.split")));
    until(&mut r, "one key's default back", |r| chord(r, "clip.split") == own);
    // Another client's change is followed, and the key works at once.
    r.call("shortcuts.set", json!({"id": "file.save", "keys": "F9"}));
    until(&mut r, "another client's key", |r| chord(r, "file.save").as_deref() == Some("F9"));
    let asked = r.rt.state.file_dialog.is_some();
    r.key(Key::Function(9), Mods::default());
    assert!(!asked && r.rt.state.file_dialog.is_some(), "F9 is Save now: an unnamed project asks for a name");
    r.run(Command::DialogCancel);
    // A shipped map, by the engine's command names.
    r.call("shortcuts.preset_apply", json!({"preset": "accessibility"}));
    until(&mut r, "the shipped map", |r| chord(r, "transport.record") == label("Primary+R") && chord(r, "help.commands") == label("Primary+Shift+P"));
    let map = r.call("shortcuts.preset_apply", json!({"preset": "accessibility"}));
    assert_eq!(map["unknown"], json!([]), "every command of the map is an action here: {map}");
    // A file, and every key back.
    let file = r.ev.join("keys.json").display().to_string();
    let p = file.clone();
    r.rt.update(move |s, _| s.prefs.path = rune::TextEdit::new(&p));
    r.run(Command::Prefs(PrefsCmd::KeysExport));
    until(&mut r, "written", |r| r.rt.state.prefs.said.contains("was written"));
    r.run(Command::Prefs(PrefsCmd::ResetKeys));
    until(&mut r, "defaults", |r| chord(r, "clip.split") == own && chord(r, "transport.record") == action("transport.record").unwrap().chord.map(|c| c.label()));
    r.run(Command::Prefs(PrefsCmd::KeysImport));
    until(&mut r, "read back", |r| chord(r, "transport.record") == label("Primary+R"));
    // A refusal, in the engine's words.
    let p = r.ev.join("none.json").display().to_string();
    r.rt.update(move |s, _| s.prefs.path = rune::TextEdit::new(&p));
    r.run(Command::Prefs(PrefsCmd::KeysImport));
    until(&mut r, "the refusal is shown", |r| r.rt.state.prefs.said.contains("the engine refused it"));
    let said = r.rt.state.prefs.said.clone();
    r.finish("w20-keys.mmpz", &json!({"import_refusal": said, "preset": map}));
}

#[test]
fn real_engine_w20_layouts_are_runes_own_kind_and_the_projects_comes_with_it() {
    let Some(mut r) = attached("w20-layouts") else { return };
    fn ws(r: &mut Rig, c: WsCmd) {
        r.run(Command::W16(W16Cmd::Ws(c)));
    }
    r.call("window.layout_save", json!({"name": "Theirs", "kind": "other", "data": {"x": 1}}));
    r.run(action("window.layouts_engine").unwrap().command.clone());
    r.rt.update(|s, _| {
        s.show_browser = false;
        s.show_inspector = true;
        s.w16.ws.layout_name = rune::TextEdit::new("Narrow");
    });
    let d0 = r.depth();
    ws(&mut r, WsCmd::LayoutSave(None));
    until(&mut r, "saved", |r| r.call("window.layout_list", json!({}))["kinds"]["Narrow"] == "rune");
    assert_eq!(r.depth(), d0 + 1);
    r.rt.update(|s, _| s.show_browser = true);
    ws(&mut r, WsCmd::LayoutApply("Narrow".into()));
    until(&mut r, "applied by the user", |r| !r.rt.state.show_browser);
    r.rt.update(|s, _| s.show_browser = true);
    let v = ok(&mut r, "window.layout_apply", json!({"name": "Narrow"}));
    assert!(v["kind"] == "rune" && !r.rt.state.show_browser, "applied for another client: {v}");
    let e = ask(&mut r, "window.layout_apply", json!({"name": "Theirs"})).unwrap_err();
    assert!(e.0 == "refused" && e.1.contains("'other'"), "{e:?}");
    ws(&mut r, WsCmd::LayoutSave(Some("Theirs".into())));
    assert_eq!(r.call("window.layout_get", json!({"name": "Theirs"})), json!({"name": "Theirs", "kind": "other", "data": {"x": 1}}), "not written over: {}", r.rt.state.w16.ws.said);
    // The project's own, saved in its file: on screen when it opens, gone with it.
    ws(&mut r, WsCmd::ProjectLayout("save"));
    until(&mut r, "the project remembers it", |r| r.call("window.layout_list", json!({}))["project_layout_kind"] == "rune");
    let song = r.ev.join("w20-song.mmp").display().to_string();
    r.call("project.save", json!({"path": song}));
    r.call("project.new", json!({}));
    r.settle();
    r.rt.update(|s, _| s.show_browser = true);
    r.call("project.open", json!({"path": song}));
    until(&mut r, "the project's layout is on screen", |r| !r.rt.state.show_browser);
    r.call("project.new", json!({}));
    until(&mut r, "the user's own is back", |r| r.rt.state.show_browser);
    r.finish("w20-layouts.mmpz", &json!({"applied": v}));
}

#[test]
fn real_engine_w20_tours_the_phase_scope_and_the_video_lanes_pictures() {
    use crate::previews::{PvCmd, tour_at};
    let Some(mut r) = attached("w20-previews") else { return };
    r.call("track.add", json!({"type": "instrument", "name": "Lead"}));
    r.settle();
    let t = r.rt.state.project.tracks.iter().find(|t| t.name == "Lead").unwrap().id;
    r.run(Command::SelectTrack(t));
    // Every step of every tour the engine has is beside a control of this window.
    let tours = r.call("app.tours", json!({}));
    let mut steps = 0;
    for x in tours["tours"].as_array().unwrap() {
        ok(&mut r, "app.tour", json!({"name": x["name"]}));
        while let Some((at, _, key)) = tour_at(&r.rt.state) {
            let key = key.unwrap_or_else(|| panic!("{} step {at} has no control here", x["name"]));
            until(&mut r, "the step's control is on screen", |r| r.rt.find(key).is_some());
            steps += 1;
            r.run(Command::Preview(PvCmd::Step(1)));
        }
    }
    assert_eq!(steps, tours["tours"].as_array().unwrap().iter().map(|t| t["steps"].as_i64().unwrap()).sum::<i64>());
    let e = ask(&mut r, "app.tour", json!({"name": "nope"})).unwrap_err();
    assert_eq!(e, ("not_found".to_string(), "there is no tour 'nope'".to_string()));
    // The scope of the track's channel, with a note sounding (the Dummy device: no sound).
    let clip = r.call("clip.add", json!({"track": format!("trk-{t}"), "position": 0, "length": 768, "name": "riff"}))["id"].clone();
    r.call("note.add", json!({"clip": clip, "key": 57, "position": 0, "length": 768}));
    r.settle();
    let v = ok(&mut r, "window.phase_scope", json!({}));
    r.call("transport.play", json!({}));
    let picture = |r: &Rig| r.rt.elements().into_iter().find(|e| e.key.as_deref() == Some("scope-picture")).and_then(|e| e.label).unwrap_or_default();
    until(&mut r, "frames of the playing channel", |r| picture(r).starts_with("Correlation"));
    let words = picture(&r);
    r.call("transport.stop", json!({}));
    r.settle();
    r.run(Command::Preview(PvCmd::ScopeClose));
    assert!(r.rt.find("scope-card").is_none());
    let e = ask(&mut r, "window.phase_scope", json!({"channel": "ch-999"})).unwrap_err();
    assert_eq!(e.0, "not_found", "{e:?}");
    // Pictures of a real video (needs ffmpeg; said when it is missing).
    let file = r.ev.join("clip.mp4");
    let made = std::process::Command::new("ffmpeg").args(["-y", "-loglevel", "error", "-f", "lavfi", "-i", "testsrc=duration=8:size=64x48:rate=25", "-pix_fmt", "yuv420p"]).arg(&file).status().is_ok_and(|s| s.success());
    let mut pictures = json!("ffmpeg could not make a test video: NOT RUN");
    if made && r.call("video.get_state", json!({}))["available"] == true {
        let clip = r.call("video.clip_add", json!({"path": file.display().to_string(), "offset": 0}))["clip"]["id"].clone();
        r.run(Command::Desk(crate::desk::DeskCmd::Choose { slot: crate::arr13::SLOT.into(), value: "video".into() }));
        r.rt.update(|s, _| {
            s.dock_tab = DockTab::Arrange;
            s.show_dock = true;
        });
        until(&mut r, "every picture of the clip", |r| crate::previews::lane_done(&r.rt.state).is_some_and(|d| d.0 > 1 && d.0 == d.1));
        assert!(r.rt.find("v13-thumb-0").is_some() && r.rt.find("v13-thumb-1").is_some());
        let d = r.depth();
        r.call("video.set_offset", json!({"clip": clip, "offset": 192}));
        r.settle();
        assert_eq!((r.depth(), crate::previews::lane_done(&r.rt.state).map(|d| d.0 == d.1)), (d + 1, Some(true)), "moved with its pictures");
        pictures = json!(crate::previews::lane_done(&r.rt.state));
    }
    r.finish("w20-previews.mmpz", &json!({"tour_steps": steps, "scope": v, "scope_words": words, "pictures": pictures}));
}

#[test]
fn real_engine_w20_the_announcement_level_is_the_engines() {
    use crate::prefs::Announce;
    let Some(mut r) = attached("w20-announce") else { return };
    until(&mut r, "read", |r| r.rt.state.prefs.engine_announce == Some(Announce::All));
    let d = r.depth();
    r.run(Command::Prefs(PrefsCmd::Announce(Announce::Errors)));
    until(&mut r, "the engine keeps it", |r| r.rt.state.prefs.engine_announce == Some(Announce::Errors));
    assert_eq!((r.call("view.announcements", json!({}))["level"].clone(), r.depth()), (json!("errors"), d + 1));
    r.call("view.announcements", json!({"level": "off"}));
    until(&mut r, "another client's level", |r| r.rt.state.prefs.announce() == Announce::Off);
    r.run(Command::Undo);
    until(&mut r, "undo", |r| r.rt.state.prefs.announce() == Announce::Errors);
    r.finish("w20-announce.mmpz", &json!({}));
}
