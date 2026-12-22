//! The Library's folder tree, waveform, preview output and Save to Library (W16) on the real engine
//! (gated on `ZENE_ENGINE_BIN`; Dummy audio: previews are silent). Every step is made through the
//! UI and compared with the engine read afresh on a second connection; the undo steps are measured.
//! Evidence: `$ZENE_ENGINE_EVIDENCE/real-w16-tree/`.

use std::path::Path;

use rune::{Key, Mods};
use serde_json::{Value, json};

use crate::command::Command;
use crate::lib_tree::TreeCmd;
use crate::real_w8_rig::Rig;
use crate::w10::{Tab, W10Cmd};
use crate::w10_lib::{LibCmd, Src};
use crate::w16::W16Cmd;

fn tone(path: &Path, frames: usize) {
    let data: Vec<u8> = (0..frames).flat_map(|i| (((i as f64 * 0.03).sin() * 8000.0) as i16).to_le_bytes()).collect();
    std::fs::write(path, zene_link::wav::pcm_bytes(&data, 1, 44100, 16)).unwrap();
}
fn rows(r: &Rig) -> Vec<String> {
    r.rt.elements().iter().filter(|e| !e.exiting && e.key.as_deref().is_some_and(|k| k.starts_with("lt-"))).filter_map(|e| e.label.clone()).collect()
}
fn name_of(r: &Rig, key: &str) -> String {
    r.rt.elements().into_iter().find(|e| !e.exiting && e.key.as_deref() == Some(key)).unwrap_or_else(|| panic!("no element {key}")).label.unwrap_or_default()
}
fn has(r: &Rig, key: &str) -> bool {
    r.rt.elements().iter().any(|e| !e.exiting && e.key.as_deref() == Some(key))
}
fn key(r: &mut Rig, k: Key) {
    r.key(k, Mods::default());
    r.settle();
}

#[test]
fn real_engine_library_tree_waveform_preview_output_and_save_clip_w16() {
    let Some(mut r) = Rig::start("real-w16-tree") else { return };
    let mut ev = serde_json::Map::new();
    let roots = r.call("browser.roots", json!({}));
    let samples = roots["roots"].as_array().unwrap().iter().find(|x| x["id"] == "samples").map(|x| x["path"].as_str().unwrap().to_string()).expect("the samples root");
    let dir = samples.trim_end_matches('/').to_string();
    assert!(dir.contains("real-w16-tree"), "inside the sandbox: {dir}");
    std::fs::create_dir_all(format!("{dir}/Drums/Deep")).unwrap();
    let (sub, kick, long) = (format!("{dir}/Drums/Deep/sub.wav"), format!("{dir}/Drums/kick.wav"), format!("{dir}/long.wav"));
    tone(Path::new(&sub), 22050);
    tone(Path::new(&kick), 11025);
    tone(Path::new(&long), 600_000);
    assert!(std::fs::metadata(&long).unwrap().len() > crate::lib_tree::BIG as u64);

    r.run(Command::W10(W10Cmd::Show(Tab::Library)));
    r.run(Command::W10(W10Cmd::Lib(LibCmd::Source(Src::Samples))));
    r.press("lib-place-samples");
    let d0 = r.depth();
    // The tree: the engine's listing of the place, folders opened in place with the keys.
    r.press("lib-tree");
    assert_eq!(rows(&r), ["Folder Drums, closed", "long.wav, audio"]);
    r.focus("lt-0");
    key(&mut r, Key::Right);
    assert_eq!(rows(&r), ["Folder Drums, open", "Folder Deep, closed", "kick.wav, audio", "long.wav, audio"]);
    key(&mut r, Key::Right);
    key(&mut r, Key::Right);
    key(&mut r, Key::Right);
    assert_eq!(rows(&r)[1..3], ["Folder Deep, open", "sub.wav, audio"]);
    assert_eq!(r.rt.state.w10.lib.picked.as_deref(), Some(sub.as_str()), "Right stepped onto the file: it is the picked file");
    // The waveform is the engine's peaks of the picked file.
    let args = json!({"path": sub, "buckets": crate::lib_tree::BUCKETS});
    let mine = r.rt.state.engine.desk().and_then(|d| d.get("browser.peaks", &args)).cloned().expect("the peaks were read");
    let theirs = r.call("browser.peaks", args);
    assert_eq!((mine["peaks"].clone(), mine["peaks"].as_array().map(Vec::len)), (theirs["peaks"].clone(), Some(256)));
    assert_eq!(name_of(&r, "lib-wave"), "Waveform: 0.50 s, 1 channel(s), 44100 Hz");
    assert!(r.call("task.list", json!({}))["tasks"].as_array().unwrap().iter().all(|t| t["kind"] != "browser_peak"), "a small file needs no task");
    // Down onto a sound previews it (silent on the Dummy device); Left goes to the parent, Left closes it.
    key(&mut r, Key::Down);
    assert_eq!(r.rt.state.w10.lib.picked.as_deref(), Some(kick.as_str()));
    r.press("lib-preview-stop");
    r.focus("lt-3");
    key(&mut r, Key::Left);
    key(&mut r, Key::Left);
    assert_eq!(rows(&r), ["Folder Drums, closed", "long.wav, audio"]);
    // A file over 1 MiB is analysed as an engine task first, then read.
    r.run(Command::W16(W16Cmd::Tree(TreeCmd::Sel(long.clone()))));
    r.settle();
    let tasks = r.call("task.list", json!({}));
    let task = tasks["tasks"].as_array().unwrap().iter().find(|t| t["kind"] == "browser_peak").cloned().expect("the engine ran a peak task");
    assert_eq!(task["title"], "Analyse long.wav");
    assert!(name_of(&r, "lib-wave").starts_with("Waveform: 13.61 s, 1 channel(s)"), "{}", name_of(&r, "lib-wave"));
    assert_eq!(r.depth(), d0, "walking the tree, the waveform and its task make no undo step");
    ev.insert("peak_task".into(), task);

    // Where previews play: the engine's answer, set to a second mixer channel.
    assert_eq!(r.call("browser.preview_output", json!({}))["channel"], "ch-1");
    r.call("mixer.add_channel", json!({}));
    let ch = r.call("mixer.get_state", json!({}))["channels"][1]["id"].as_str().expect("the new channel's id").to_string();
    r.settle();
    let d1 = r.depth();
    assert!(has(&r, "lib-output-ch-1") && has(&r, &format!("lib-output-{ch}")), "a chip a mixer channel, the master (where previews start) among them");
    r.press(&format!("lib-output-{ch}"));
    assert_eq!(r.call("browser.preview_output", json!({}))["channel"], json!(ch), "set in the engine");
    assert_eq!(r.depth(), d1, "session state: no undo step");
    r.run(Command::W16(W16Cmd::Tree(TreeCmd::Output("ch-777".into()))));
    assert!(r.rt.state.status.contains("no mixer channel ch-777"), "the engine's refusal: {}", r.rt.state.status);

    // Save to Library: the selected clip becomes a file of the user's library, one undo step; a second save is refused.
    let trk = r.call("track.add", json!({"type": "instrument", "name": "Keys"}))["id"].as_str().unwrap().to_string();
    let clip = r.call("clip.add", json!({"track": trk, "position": 0, "length": 192, "name": "riff"}))["id"].as_str().unwrap().to_string();
    r.call("note.add_many", json!({"clip": clip, "notes": [{"key": 60, "position": 0, "length": 24}]}));
    r.settle();
    let id: u64 = clip.trim_start_matches("clip-").parse().unwrap();
    r.rt.update(move |s, _| s.sel = crate::state::Selection::Clips(vec![id as crate::model::ClipId]));
    r.settle();
    let d2 = r.depth();
    r.press("lib-save-clip");
    let file = format!("{dir}/Clips/riff.mid");
    assert!(Path::new(&file).is_file(), "written into the library: {file}");
    assert_eq!(r.depth(), d2 + 1, "one undo step");
    r.press("lib-save-clip");
    assert!(r.rt.state.status.contains("exists; pass overwrite to replace it"), "the engine's refusal: {}", r.rt.state.status);
    assert_eq!(r.depth(), d2 + 1);
    r.press("lib-save-clip-replace");
    assert_eq!(r.depth(), d2 + 2);
    assert_eq!(r.reconcile(), Vec::<String>::new());
    ev.insert("saved".into(), json!({"file": file, "bytes": std::fs::metadata(&file).unwrap().len()}));
    ev.insert("preview_output".into(), r.call("browser.preview_output", json!({})));
    r.finish("w16-tree.mmpz", &Value::Object(ev));
}
