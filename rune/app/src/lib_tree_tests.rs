//! The Library's folder tree, waveform, preview output and Save to Library (W16) against the
//! in-process fake engine. The real-engine walk is `real_lib_tree_tests.rs`.

use rune::{Key, Mods};
use serde_json::{Value, json};
use zene_link::fake::library::LibEntry;

use crate::arrange_tests::on_engine::{Rig, arrangement};
use crate::command::Command;
use crate::lib_tree::TreeCmd;
use crate::w10::W10Cmd;
use crate::w10_lib::{LibCmd, Src};
use crate::w16::W16Cmd;

fn at(root: &str, rel: &str, secs: f64) -> LibEntry {
    let name = rel.rsplit('/').next().unwrap().trim_end_matches(".wav").to_string();
    LibEntry { path: format!("/fake/{root}/{rel}"), ..LibEntry::audio(root, &name, secs) }
}

fn go(r: &mut Rig) {
    r.settle();
    r.frames(3);
    r.settle();
}

/// The Library on the factory samples: Drums/{Kick, Deep/Sub}, Bass/Riff, Tone, Chords (MIDI); a 9 s take of the user's.
fn rig() -> Rig {
    let mut r = Rig::new(arrangement());
    r.fe.set_library(vec![at("factory-samples", "Drums/Kick.wav", 0.5), at("factory-samples", "Drums/Deep/Sub.wav", 0.6), at("factory-samples", "Bass/Riff.wav", 4.0), at("factory-samples", "Tone.wav", 1.0),
        at("user-samples", "Take.wav", 9.0), LibEntry::midi("factory-samples", "Chords", vec![(0, 24, 60)])]);
    r.settle();
    r.run(crate::command::action("window.library").unwrap().command.clone());
    r.settle();
    lib(&mut r, LibCmd::Source(Src::Samples));
    lib(&mut r, LibCmd::Open { command: "browser.query".into(), args: json!({"path": "/fake/factory-samples"}), label: "Factory samples".into() });
    r
}

fn lib(r: &mut Rig, c: LibCmd) {
    r.run(Command::W10(W10Cmd::Lib(c)));
    go(r);
}
fn tree(r: &mut Rig, c: TreeCmd) {
    r.run(Command::W16(W16Cmd::Tree(c)));
    go(r);
}
fn press(r: &mut Rig, key: &str) {
    let k = key.to_string();
    r.rt.update(move |_, tx| tx.scroll_into_view(k));
    r.frames(3);
    r.click(key, false);
    go(r);
}
fn key(r: &mut Rig, k: Key, shift: bool) {
    r.key(k, Mods { shift, ..Mods::default() });
    go(r);
}
fn rows(r: &Rig) -> Vec<String> {
    r.rt.elements().iter().filter(|e| !e.exiting && e.key.as_deref().is_some_and(|k| k.starts_with("lt-"))).filter_map(|e| e.label.clone()).collect()
}
fn name_of(r: &Rig, key: &str) -> String {
    r.rt.elements().into_iter().find(|e| !e.exiting && e.key.as_deref() == Some(key)).unwrap_or_else(|| panic!("no element {key}")).label.unwrap_or_default()
}
fn sent(r: &Rig, cmd: &str) -> Vec<Value> {
    r.fe.requests().iter().filter(|q| q["cmd"] == cmd).map(|q| q["args"].clone()).collect()
}
fn sel(r: &Rig) -> String {
    r.rt.state.w16.tree.sel.clone().unwrap_or_default().trim_start_matches("/fake/factory-samples/").to_string()
}

#[test]
fn the_folder_is_an_expandable_tree_walked_with_the_qt_trees_keys() {
    let mut r = rig();
    assert!(r.rt.find("lt-0").is_none() && r.rt.find("lib-dir-Drums").is_some(), "the list (one folder at a time) is the start");
    press(&mut r, "lib-tree");
    assert_eq!(rows(&r), ["Folder Drums, closed", "Folder Bass, closed", "Tone, audio", "Chords, midi"]);
    assert!(r.rt.find("lib-dir-Drums").is_none());
    press(&mut r, "lt-0");
    assert_eq!(rows(&r), ["Folder Drums, open", "Folder Deep, closed", "Kick, audio", "Folder Bass, closed", "Tone, audio", "Chords, midi"], "a folder opens in place");
    assert_eq!(sel(&r), "Drums");
    // Right steps into the open folder, opens the next, steps in; a step by Left or Right previews nothing.
    r.rt.update(|_, tx| tx.focus("lt-0", true));
    r.frames(2);
    key(&mut r, Key::Right, false);
    assert_eq!(sel(&r), "Drums/Deep");
    key(&mut r, Key::Right, false);
    assert_eq!(rows(&r)[1..3], ["Folder Deep, open", "Sub, audio"]);
    key(&mut r, Key::Right, false);
    assert_eq!(sel(&r), "Drums/Deep/Sub.wav");
    assert_eq!(r.rt.state.w10.lib.picked.as_deref(), Some("/fake/factory-samples/Drums/Deep/Sub.wav"), "a file the keys are on is the picked file");
    assert!(sent(&r, "browser.preview").is_empty());
    // Down onto a sound previews it (as the Qt tree); onto a folder or a MIDI file it does not.
    key(&mut r, Key::Down, false);
    assert_eq!((sel(&r), sent(&r, "browser.preview")), ("Drums/Kick.wav".to_string(), vec![json!({"path": "/fake/factory-samples/Drums/Kick.wav"})]));
    key(&mut r, Key::Down, false);
    assert_eq!((sel(&r), sent(&r, "browser.preview").len()), ("Bass".to_string(), 1));
    key(&mut r, Key::Up, false);
    assert_eq!(sent(&r, "browser.preview").len(), 2, "back onto Kick");
    // Space previews; Enter sends to a new instrument track, Shift+Enter to a new sample track.
    key(&mut r, Key::Text(" ".into()), false);
    assert_eq!(sent(&r, "browser.preview").len(), 3);
    assert_eq!(r.fe.undo_depth(), 0, "walking and previewing make no undo step");
    key(&mut r, Key::Enter, false);
    assert_eq!(sent(&r, "browser.load"), [json!({"path": "/fake/factory-samples/Drums/Kick.wav"})]);
    key(&mut r, Key::Enter, true);
    assert_eq!(sent(&r, "browser.load")[1], json!({"path": "/fake/factory-samples/Drums/Kick.wav", "as": "sample_track"}));
    assert_eq!(r.fe.undo_depth(), 2);
    // Left: to the parent folder, then it closes; the rows under it are gone.
    key(&mut r, Key::Left, false);
    assert_eq!(sel(&r), "Drums");
    key(&mut r, Key::Left, false);
    assert_eq!(rows(&r), ["Folder Drums, closed", "Folder Bass, closed", "Tone, audio", "Chords, midi"]);
    key(&mut r, Key::Left, false);
    assert_eq!(sel(&r), "Drums", "the top row has no parent in the tree");
    let v = crate::a11y_tests::violations(&r.rt, "the Library's folder tree");
    assert!(v.is_empty(), "{v:#?}");
    press(&mut r, "lib-tree");
    assert!(r.rt.find("lib-dir-Drums").is_some() && r.rt.find("lt-0").is_none(), "and back to the list");
}

#[test]
fn a_picked_sound_shows_the_engines_peaks_and_a_large_one_is_analysed_as_a_task_first() {
    let mut r = rig();
    lib(&mut r, LibCmd::Pick("/fake/factory-samples/Tone.wav".into()));
    assert_eq!(sent(&r, "browser.peaks"), [json!({"path": "/fake/factory-samples/Tone.wav", "buckets": 256})]);
    assert!(sent(&r, "browser.peaks_start").is_empty(), "a small file is read at once");
    assert_eq!(name_of(&r, "lib-wave"), "Waveform: 1.00 s, 2 channel(s), 44100 Hz");
    lib(&mut r, LibCmd::Pick("/fake/factory-samples/Chords.mid".into()));
    assert!(r.rt.find("lib-wave").is_none(), "no waveform of a MIDI file");
    // 9 s of stereo 16-bit audio is over 1 MiB: analysed as a task, then read.
    lib(&mut r, LibCmd::Open { command: "browser.query".into(), args: json!({"path": "/fake/user-samples"}), label: "My samples".into() });
    lib(&mut r, LibCmd::Pick("/fake/user-samples/Take.wav".into()));
    go(&mut r);
    assert_eq!(sent(&r, "browser.peaks_start"), [json!({"path": "/fake/user-samples/Take.wav"})], "once");
    let q = r.fe.requests();
    let (start, read) = (q.iter().position(|x| x["cmd"] == "browser.peaks_start").unwrap(), q.iter().position(|x| x["cmd"] == "browser.peaks" && x["args"]["path"] == "/fake/user-samples/Take.wav").expect("the peaks are read"));
    assert!(start < read, "the task is started before the peaks are read");
    assert_eq!(name_of(&r, "lib-wave"), "Waveform: 9.00 s, 2 channel(s), 44100 Hz");
    assert_eq!(r.fe.undo_depth(), 0);
}

#[test]
fn previews_play_on_the_chosen_channel_and_the_selected_clip_is_saved_to_the_library() {
    let mut r = rig();
    lib(&mut r, LibCmd::Pick("/fake/factory-samples/Tone.wav".into()));
    assert_eq!(sent(&r, "browser.preview_output")[0], json!({}), "where previews play is read from the engine");
    assert!(name_of(&r, "lib-output-ch-0").starts_with("Play previews on Master"), "the master at the start");
    let ch = r.fe.project().channels.iter().filter(|c| !c.master).nth(1).expect("the arrangement has channels").id.clone();
    press(&mut r, &format!("lib-output-{ch}"));
    assert_eq!(sent(&r, "browser.preview_output").iter().filter(|a| **a != json!({})).collect::<Vec<_>>(), [&json!({"channel": ch})]);
    assert_eq!(r.fe.apply("browser.preview_output", json!({})).unwrap()["channel"], json!(ch));
    assert_eq!(r.fe.undo_depth(), 0, "session state: no undo step");
    // The engine's refusal of a channel it does not have is shown in its words.
    tree(&mut r, TreeCmd::Output("ch-77".into()));
    assert!(r.rt.state.status.contains("no mixer channel ch-77"), "{}", r.rt.state.status);
    // Save to Library: nothing without one selected clip; then the engine's step, and its refusal of a second save.
    assert!(r.rt.find("lib-save-clip").is_none());
    tree(&mut r, TreeCmd::SaveClip(false));
    assert!(r.rt.state.status.starts_with("Not sent: select one clip"), "{}", r.rt.state.status);
    let riff = r.fe.project().clips.iter().find(|c| c.name == "riff").unwrap().id.clone();
    let id: u64 = riff.trim_start_matches("clip-").parse().unwrap();
    r.rt.update(move |s, _| s.sel = crate::state::Selection::Clips(vec![id as crate::model::ClipId]));
    go(&mut r);
    press(&mut r, "lib-save-clip");
    assert_eq!(sent(&r, "browser.save_clip"), [json!({"clip": riff})]);
    assert_eq!(r.fe.undo_depth(), 1, "one undo step, as the engine");
    assert!(r.fe.project().library.iter().any(|e| e.path == "/fake/user-samples/Clips/riff.mid"));
    press(&mut r, "lib-save-clip");
    assert!(r.rt.state.status.contains("exists; pass overwrite to replace it"), "the engine's words: {}", r.rt.state.status);
    assert_eq!(r.fe.undo_depth(), 1);
    press(&mut r, "lib-save-clip-replace");
    assert_eq!(sent(&r, "browser.save_clip")[2], json!({"clip": riff, "overwrite": true}));
    assert_eq!(r.fe.undo_depth(), 2);
    let v = crate::a11y_tests::violations(&r.rt, "the Library with a picked sound");
    assert!(v.is_empty(), "{v:#?}");
}

#[test]
fn the_library_with_the_tree_and_a_waveform_fits_the_smallest_window() {
    let mut r = crate::ws_tests::small(arrangement());
    r.fe.set_library(vec![at("factory-samples", "Drums/Kick.wav", 0.5), at("factory-samples", "Tone.wav", 1.0)]);
    r.settle();
    r.run(crate::command::action("window.library").unwrap().command.clone());
    r.settle();
    lib(&mut r, LibCmd::Source(Src::Samples));
    lib(&mut r, LibCmd::Open { command: "browser.query".into(), args: json!({"path": "/fake/factory-samples"}), label: "Factory samples".into() });
    tree(&mut r, TreeCmd::Toggle);
    tree(&mut r, TreeCmd::Fold("/fake/factory-samples/Drums".into()));
    tree(&mut r, TreeCmd::Sel("/fake/factory-samples/Tone.wav".into()));
    assert!(r.rt.find("lib-wave").is_some() && r.rt.find("lt-2").is_some());
    crate::ws_tests::fits_and_is_named(&mut r, "the Library's tree and waveform");
}
