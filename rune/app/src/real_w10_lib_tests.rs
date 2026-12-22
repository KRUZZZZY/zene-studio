//! W10's Library panel, plug-in browser, track roles and cross-hair on the real engine (gated on
//! `ZENE_ENGINE_BIN`; Dummy audio: the preview is silent). Every step is made through the UI and
//! compared with the engine read afresh on a second connection; the undo steps are measured.
//! Evidence: `$ZENE_ENGINE_EVIDENCE/real-w10-lib/`.

use std::path::Path;

use serde_json::{Value, json};

use crate::command::Command;
use crate::real_w8_rig::Rig;
use crate::state::DockTab;
use crate::w10::{Tab, W10Cmd};
use crate::w10_lib::{LibCmd, Src, current, listing};

fn desk(r: &Rig, cmd: &str, args: Value) -> Value {
    r.rt.state.engine.desk().and_then(|d| d.get(cmd, &args)).cloned().unwrap_or(Value::Null)
}

fn tone(path: &Path, hz: f64) {
    let data: Vec<u8> = (0..22050).flat_map(|i| (((i as f64 * hz * std::f64::consts::TAU / 44100.0).sin() * 8000.0) as i16).to_le_bytes()).collect();
    std::fs::write(path, zene_link::wav::pcm_bytes(&data, 1, 44100, 16)).unwrap();
}

fn lib(r: &mut Rig, c: LibCmd) {
    r.run(Command::W10(W10Cmd::Lib(c)));
}

fn has(r: &Rig, key: &str) -> bool {
    r.rt.elements().iter().any(|e| !e.exiting && e.key.as_deref() == Some(key))
}

#[test]
fn real_engine_library_tags_collections_history_plugins_roles_and_crosshair_w10() {
    let Some(mut r) = Rig::start("real-w10-lib") else { return };
    let mut ev = serde_json::Map::new();
    // Two sounds in the sandbox's own samples folder (the user's content of this throwaway HOME).
    let roots = r.call("browser.roots", json!({}));
    let samples = roots["roots"].as_array().unwrap().iter().find(|x| x["id"] == "samples").map(|x| x["path"].as_str().unwrap().to_string()).expect("the samples root");
    let dir = samples.trim_end_matches('/').to_string();
    assert!(dir.contains("real-w10-lib"), "inside the sandbox: {dir}");
    std::fs::create_dir_all(format!("{dir}/Drums")).unwrap();
    let (a, b) = (format!("{dir}/tone-a.wav"), format!("{dir}/Drums/tone-b.wav"));
    tone(Path::new(&a), 220.0);
    tone(Path::new(&b), 440.0);

    // The Samples source, remembered for the Arrange view; its user place; folders and files.
    r.run(Command::W10(W10Cmd::Show(Tab::Library)));
    assert_eq!(r.rt.state.dock_tab, DockTab::W10(Tab::Library));
    lib(&mut r, LibCmd::Source(Src::Samples));
    assert_eq!(r.call("browser.sources", json!({}))["sources"]["arrange"], "Samples", "remembered by the engine");
    assert!(has(&r, "lib-place-samples") && has(&r, "lib-place-factory-samples"), "the engine's roots as places");
    r.press("lib-place-samples");
    let h = r.call("browser.history", json!({}));
    assert_eq!((h["position"].as_i64(), h["entries"][0]["args"]["path"].as_str()), (Some(0), Some(samples.as_str())), "recorded in the engine's history: {h}");
    assert!(has(&r, "lib-dir-Drums"), "the folder inside");
    let l = listing(&r.rt.state).unwrap();
    assert_eq!(l.items.len(), 2, "both files of the place, read recursively: {:?}", l.items);
    r.press("lib-dir-Drums");
    assert_eq!(current(&r.rt.state).map(|c| c.1["path"].clone()), Some(json!(format!("{dir}/Drums"))));
    assert_eq!(listing(&r.rt.state).unwrap().items.len(), 1);
    r.press("lib-back");
    assert_eq!(r.call("browser.history", json!({}))["position"], 0, "Back moved the engine's history");
    r.press("lib-back");
    assert!(r.rt.state.status.contains("the browser history has no entry there"), "the engine's refusal: {}", r.rt.state.status);
    let d0 = r.depth();

    // Tags and the category: the engine's store, its refusal, its undo.
    lib(&mut r, LibCmd::Pick(a.clone()));
    r.rt.update(|s, _| s.w10.lib.tag = rune::TextEdit::new("warm"));
    r.frame();
    r.press("lib-tag-add");
    assert_eq!(r.call("browser.query", json!({"tags": ["warm"], "root": "samples"}))["matched"], 1, "tagged in the engine");
    assert!(has(&r, "lib-untag-warm"), "shown from the engine's list");
    r.rt.update(|s, _| s.w10.lib.tag = rune::TextEdit::new("warm"));
    lib(&mut r, LibCmd::AddTag);
    assert!(r.rt.state.status.contains("already carries the tag"), "{}", r.rt.state.status);
    ev.insert("tag_step_depth_change".into(), json!(r.depth() - d0));
    r.run(Command::Undo);
    assert_eq!(r.call("browser.tags", json!({}))["distinct"], 0, "Undo removed the tag in the engine: {}", r.rt.state.status);
    r.rt.update(|s, _| s.w10.lib.tag = rune::TextEdit::new("warm"));
    lib(&mut r, LibCmd::AddTag);
    r.rt.update(|s, _| s.w10.lib.category = rune::TextEdit::new("tones"));
    r.frame();
    r.press("lib-category-set");
    assert_eq!(r.call("browser.categories", json!({}))["categories"][0]["category"], "tones");

    // A search by text, tag and category, saved as a collection and run again.
    lib(&mut r, LibCmd::Source(Src::Search));
    r.rt.update(|s, _| s.w10.lib.text = rune::TextEdit::new("tone"));
    r.frame();
    r.press("lib-tag-warm");
    r.press("lib-cat-tones");
    r.press("lib-search-go");
    let ui = listing(&r.rt.state).unwrap();
    let eng = r.call("browser.query", json!({"text": "tone", "tags": ["warm"], "category": "tones"}));
    assert_eq!((ui.items.len() as i64, ui.items[0]["path"].as_str()), (eng["matched"].as_i64().unwrap(), Some(a.as_str())), "the list equals the engine's query");
    r.rt.update(|s, _| s.w10.lib.collection = rune::TextEdit::new("Warm tones"));
    r.frame();
    let d1 = r.depth();
    r.press("lib-collection-save");
    let cols = r.call("browser.collections", json!({}));
    assert_eq!(cols["collections"][0], json!({"name": "Warm tones", "query": {"text": "tone", "tags": ["warm"], "category": "tones"}}), "{cols}");
    assert_eq!(r.depth(), d1 + 1, "one undo step");
    r.press("lib-col-Warm tones");
    assert_eq!(current(&r.rt.state).map(|c| c.0).as_deref(), Some("browser.collection_run"));
    assert_eq!(listing(&r.rt.state).unwrap().items.len(), 1);
    ev.insert("collections".into(), cols);

    // The index and similar sounds.
    lib(&mut r, LibCmd::Pick(a.clone()));
    r.press("lib-reindex");
    let t0 = std::time::Instant::now();
    loop {
        r.frame();
        let st = desk(&r, "browser.index_status", json!({}));
        if st["running"] == false && st["analysed"].as_i64().unwrap_or(0) >= 2 {
            break;
        }
        assert!(t0.elapsed() < crate::real_w8_rig::T, "the index was not built: {st}");
    }
    r.settle();
    r.press("lib-similar");
    let sim = listing(&r.rt.state).unwrap();
    // (The whole library was indexed, factory content too: the closest sounds are whatever measures closest.)
    let eng = r.call("browser.similar", json!({"path": a, "limit": 20}));
    assert!(!sim.items.is_empty() && sim.items.len() == eng["items"].as_array().map_or(0, Vec::len), "the engine's list: {} item(s)", sim.items.len());
    assert_eq!(sim.items[0]["path"], eng["items"][0]["path"], "closest first, as the engine orders them");
    assert!(sim.items.windows(2).all(|w| w[0]["distance"].as_f64() <= w[1]["distance"].as_f64()), "each with its distance, ascending");
    assert!(r.call("browser.index_query", json!({"text": "tone-b"}))["items"].as_array().is_some_and(|x| x.iter().any(|x| x["path"] == b.as_str())), "the sandbox's sounds are in the index");
    ev.insert("similar".into(), json!(sim.items.iter().map(|x| json!({"name": x["name"], "distance": x["distance"]})).collect::<Vec<_>>()));
    r.press("lib-back");

    // Send to: a new instrument track and a new sample track, one undo step each; the silent preview.
    lib(&mut r, LibCmd::Pick(a.clone()));
    let (n0, d2) = (r.call("track.list", json!({}))["count"].as_i64().unwrap(), r.depth());
    r.press("lib-send-instrument");
    r.press("lib-send-sample");
    let tl = r.call("track.list", json!({}));
    assert_eq!((tl["count"].as_i64().unwrap(), r.depth()), (n0 + 2, d2 + 2), "two tracks, two steps");
    let kinds: Vec<&str> = tl["tracks"].as_array().unwrap().iter().rev().take(2).filter_map(|t| t["type"].as_str()).collect();
    assert_eq!(kinds, ["sample", "instrument"]);
    r.press("lib-preview");
    assert!(!r.rt.state.status.contains("refused"), "previewed on the Dummy device: {}", r.rt.state.status);
    r.press("lib-preview-stop");
    r.press("lib-reveal");
    assert_eq!(r.rt.state.prefs.links_opened.last().map(String::as_str), Some(format!("file://{dir}").as_str()), "recorded; the tests open nothing");

    // The plug-in browser: favourite, folder, hidden, each kept by the engine; Send to new track.
    lib(&mut r, LibCmd::Source(Src::Devices));
    let list = desk(&r, "plugin.list", json!({"kind": "instrument"}));
    let kicker = list["devices"].as_array().unwrap().iter().find(|d| d["name"] == "kicker").map(|d| d["id"].as_str().unwrap().to_string()).expect("Kicker in the engine's instruments");
    assert_eq!(list["count"], r.call("plugin.list", json!({"kind": "instrument"}))["count"]);
    let d3 = r.depth();
    r.press(&format!("dv-fav-all-{kicker}"));
    assert!(has(&r, &format!("dv-fav-{kicker}")), "listed under Favourites");
    lib(&mut r, LibCmd::Device(kicker.clone()));
    r.rt.update(|s, _| s.w10.lib.dev_folder = rune::TextEdit::new("Drums"));
    r.frame();
    r.press("lib-dev-folder-set");
    let org = r.call("plugin.organisation", json!({}));
    assert_eq!(org["entries"][0], json!({"favourite": true, "folder": "Drums", "hidden": false, "key": "kicker", "name": "Kicker"}), "{org}");
    assert_eq!(r.depth(), d3 + 2, "two undo steps");
    assert!(has(&r, &format!("dv-f-Drums-{kicker}")), "its folder is a group");
    r.press(&format!("dv-hide-all-{kicker}"));
    assert!(!has(&r, &format!("dv-all-{kicker}")), "hidden entries are left out");
    r.run(Command::Undo);
    assert_eq!(r.call("plugin.organisation", json!({}))["entries"][0]["hidden"], false, "Undo is the engine's");
    r.press(&format!("dv-add-all-{kicker}"));
    let tl = r.call("track.list", json!({}));
    let added = tl["tracks"].as_array().unwrap().last().unwrap().clone();
    assert_eq!((added["type"].as_str(), added["name"].as_str()), (Some("instrument"), Some("Kicker")));
    ev.insert("organisation".into(), org);

    // Roles: an instrument row to a neutral row and back; a new neutral row given an instrument.
    r.run(Command::W10(W10Cmd::Show(Tab::Tracks)));
    let inst = added["id"].as_str().unwrap().to_string();
    r.run(Command::W10(W10Cmd::Row(inst.clone())));
    r.press("tm-role-neutral");
    let st = r.call("track.get_state", json!({"track": inst}));
    assert_eq!((st["type"].as_str(), st["kept_roles"][0]["instrument"].as_str()), (Some("neutral"), Some("kicker")), "{st}");
    r.rt.update(|s, _| s.w10.more.instrument = rune::TextEdit::new("triple"));
    r.frame();
    assert!(has(&r, "tm-assign-tripleoscillator"), "the filter finds the instrument");
    r.press("tm-assign-tripleoscillator");
    assert!(r.rt.state.status.contains("keeps its instrument role"), "{}", r.rt.state.status);
    r.press("tm-role-back");
    assert_eq!(r.call("track.get_state", json!({"track": inst}))["type"], "instrument");
    let row = r.call("track.add", json!({"type": "neutral", "name": "Row"}))["id"].as_str().unwrap().to_string();
    r.settle();
    r.run(Command::W10(W10Cmd::Row(row.clone())));
    r.press("tm-role-back");
    assert!(r.rt.state.status.contains("name the 'instrument' plug-in"), "{}", r.rt.state.status);
    r.rt.update(|s, _| s.w10.more.instrument = rune::TextEdit::new("kicker"));
    r.frame();
    r.press("tm-assign-kicker");
    assert_eq!(r.call("track.get_state", json!({"track": row}))["type"], "instrument", "the neutral row plays Kicker");

    // The cross-hair: the engine's preference, written with its value, read back, one step.
    let d4 = r.depth();
    r.run(crate::command::action("window.crosshair").unwrap().command.clone());
    assert_eq!(r.call("settings.get", json!({"key": "ui/crosshair"}))["value"], "{\"enabled\":true}");
    assert!(crate::w10_more::crosshair_on(&r.rt.state) && has(&r, "crosshair-v"));
    assert_eq!(r.depth(), d4 + 1);
    r.run(Command::Undo);
    assert!(!crate::w10_more::crosshair_on(&r.rt.state), "Undo is the engine's");
    // The Tools menu's Live Code and Collaboration open the Studio panel's views (W12; wave-3 integration).
    r.run(Command::W10(W10Cmd::More(crate::w10_more::MoreCmd::Tool(6))));
    assert_eq!((r.rt.state.dock_tab, r.rt.state.studio.view), (DockTab::Studio, crate::studio::View::Live));
    r.run(Command::W10(W10Cmd::More(crate::w10_more::MoreCmd::Tool(12))));
    assert_eq!((r.rt.state.dock_tab, r.rt.state.studio.view), (DockTab::Studio, crate::studio::View::Collab));
    ev.insert("history".into(), r.call("browser.history", json!({})));
    r.finish("w10-lib.mmpz", &Value::Object(ev));
}
