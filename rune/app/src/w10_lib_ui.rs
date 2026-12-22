//! The Library panel's view (wave 3, W10): sources and places, the folder or result list, the picked
//! file's tags, category and Send to... actions, collections and the index, and the plug-in browser
//! (favourites, folders, hidden entries). State, reads and commands: `w10_lib.rs`.

use rune::{Cursor, El, Tx, col, row, text_input};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk_ui::{btn, chip, column, note};
use crate::state::*;
use crate::theme::*;
use crate::ui::{label, on_cmd, section};
use crate::w10::W10Cmd;
use crate::w10_lib::{LibCmd, Listing, Src, current, folder_of, folder_split, listing, places};

fn lib(c: LibCmd) -> Command {
    Command::W10(W10Cmd::Lib(c))
}

fn act(cmd: &str, args: Value, label: &str) -> Command {
    Command::W10(W10Cmd::Act { cmd: cmd.into(), args, label: label.into() })
}

fn field(t: &Theme, key: &'static str, name: &'static str, e: &rune::TextEdit, f: fn(&mut App) -> &mut rune::TextEdit, submit: LibCmd) -> El {
    let input = text_input(e, T_BODY).key(key).single_line().grow(1.0).color(t.text).caret(t.accent, t.accent.alpha(0.3)).label(name).placeholder(name, t.text_faint).on_edit(f)
        .on_submit(move |s: &mut App, _tx: &mut Tx| s.run(lib(submit.clone())));
    row().h(26.0).w_full().px(6.0).radius(4.0).fill(t.bg).border(1.0, t.line).focus_within_ring(2.0, 0.0, t.accent).child(input)
}

/// A list row: pressing (or Enter, Space) runs `c`.
fn item(t: &Theme, key: String, words: String, name: String, on: bool, c: Command) -> El {
    let r = row().key(key).role("option").focusable(true).focus_selected(on).checked(on).cursor(Cursor::Pointer).label(name).min_h(TARGET).px(6.0).radius(4.0).center_y()
        .child(label(words, T_BODY, t.text).truncate().grow(1.0).min_w(0.0));
    on_cmd(if on { r.fill(t.control) } else { r.hover(t.control_hover) }, c)
}

fn sources(s: &App, t: &Theme) -> El {
    let l = &s.w10.lib;
    let mut list = col().key("lib-sources").role("listbox").label("Browser sources").gap(1.0).focus_group();
    for src in Src::ALL {
        list = list.child(item(t, format!("lib-src-{}", src.title().to_lowercase().replace(' ', "-")), src.title().into(), format!("Source: {}", src.title()), l.src == src, lib(LibCmd::Source(src))));
    }
    let mut c = column(t, "lib-left", "Library", Some(210.0)).child(list);
    if l.src.roots().is_some() {
        c = c.child(row().gap(4.0).flex_wrap()
            .child(chip(t, "lib-user".into(), "User content", "Show the user's own content".into(), l.user, lib(LibCmd::Flag("user".into()))))
            .child(chip(t, "lib-factory".into(), "Factory content", "Show the content shipped with the program".into(), l.factory, lib(LibCmd::Flag("factory".into())))));
        for (id, name, path) in places(s) {
            c = c.child(btn(t, format!("lib-place-{id}"), &name, format!("Open {name}: {path}"), lib(LibCmd::Open { command: "browser.query".into(), args: json!({"path": path}), label: name.clone() })));
        }
    }
    if l.src == Src::Folder {
        c = c.child(field(t, "lib-folder", "Folder (absolute path)", &l.folder, |s| &mut s.w10.lib.folder, LibCmd::Folder))
            .child(btn(t, "lib-folder-open".into(), "Open folder", "List the typed folder".into(), lib(LibCmd::Folder)));
    }
    c.child(section(t, "Collections")).children(collections(s, t)).child(crate::lib_tree::save_clip(s, t))
}

fn collections(s: &App, t: &Theme) -> Vec<El> {
    let Some(d) = s.engine.desk() else { return Vec::new() };
    let mut out = Vec::new();
    let v = d.get("browser.collections", &json!({}));
    for c in v.and_then(|v| v["collections"].as_array()).into_iter().flatten() {
        let name = c["name"].as_str().unwrap_or("").to_string();
        out.push(row().gap(4.0).center_y().w_full()
            .child(btn(t, format!("lib-col-{name}"), &name, format!("Show what the collection {name} finds now"), lib(LibCmd::Open { command: "browser.collection_run".into(), args: json!({"name": name}), label: name.clone() })).grow(1.0).min_w(0.0))
            .child(btn(t, format!("lib-col-remove-{name}"), "Remove", format!("Remove the collection {name}"), act("browser.collection_remove", json!({"name": name}), "Remove collection"))));
    }
    if v.is_some() && out.is_empty() {
        out.push(note(t, "No collections yet: a search is saved as one from the Search source."));
    }
    out
}

fn search_tools(s: &App, t: &Theme) -> El {
    let (l, d) = (&s.w10.lib, s.engine.desk());
    let mut c = col().key("lib-search-tools").gap(4.0).w_full()
        .child(row().gap(4.0).center_y().w_full().child(field(t, "lib-text", "Search the library", &l.text, |s| &mut s.w10.lib.text, LibCmd::Search).grow(1.0).min_w(0.0))
            .child(btn(t, "lib-search-go".into(), "Search", "Run the search".into(), lib(LibCmd::Search)))
            .child(chip(t, "lib-index".into(), "Index", "Search the library index (the whole library, as fresh as the last reindex)".into(), l.index, lib(LibCmd::Flag("index".into())))));
    let mut chips = row().gap(4.0).flex_wrap();
    for x in d.and_then(|d| d.get("browser.tags", &json!({}))).and_then(|v| v["tags"].as_array()).into_iter().flatten().take(12) {
        let tag = x["tag"].as_str().unwrap_or("");
        chips = chips.child(chip(t, format!("lib-tag-{tag}"), &format!("#{tag}"), format!("Only files tagged {tag}"), l.tags.iter().any(|y| y == tag), lib(LibCmd::Flag(format!("tag:{tag}")))));
    }
    for x in d.and_then(|d| d.get("browser.categories", &json!({}))).and_then(|v| v["categories"].as_array()).into_iter().flatten().take(12) {
        let cat = x["category"].as_str().unwrap_or("");
        chips = chips.child(chip(t, format!("lib-cat-{cat}"), cat, format!("Only the category {cat}"), l.cat.as_deref() == Some(cat), lib(LibCmd::Flag(format!("cat:{cat}")))));
    }
    c = c.child(chips);
    c.child(row().gap(4.0).center_y().w_full().child(field(t, "lib-collection", "Save this search as a collection named", &l.collection, |s| &mut s.w10.lib.collection, LibCmd::SaveCollection).grow(1.0).min_w(0.0))
        .child(btn(t, "lib-collection-save".into(), "Save collection", "Save the search (text, tags, category) as a smart collection".into(), lib(LibCmd::SaveCollection))))
}

fn meta(it: &Value) -> String {
    let mut m = it["kind"].as_str().unwrap_or("file").to_string();
    let tags: Vec<&str> = it["tags"].as_array().into_iter().flatten().filter_map(|x| x.as_str()).collect();
    if !tags.is_empty() {
        m.push_str(&format!(", tags {}", tags.join(" ")));
    }
    if let Some(c) = it["category"].as_str().filter(|c| !c.is_empty()) {
        m.push_str(&format!(", category {c}"));
    }
    if let Some(d) = it["distance"].as_f64() {
        m.push_str(&format!(", distance {d:.2}"));
    }
    m
}

fn file_row(s: &App, t: &Theme, i: usize, it: &Value) -> El {
    let path = it["path"].as_str().unwrap_or("").to_string();
    let name = it["name"].as_str().unwrap_or("?");
    let on = s.w10.lib.picked.as_deref() == Some(path.as_str());
    let p = path.clone();
    item(t, format!("lf-{i}"), format!("{name}  -  {}", meta(it)), format!("{name}, {}", meta(it)), on, lib(LibCmd::Pick(path)))
        .on_key(move |s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| {
            // As the Qt browser: Enter sends the file to a new instrument track, Shift+Enter to a new sample track.
            if ev.key != rune::Key::Enter {
                return false;
            }
            let args = if ev.mods.shift { json!({"path": p, "as": "sample_track"}) } else { json!({"path": p}) };
            s.run(act("browser.load", args, if ev.mods.shift { "Send to new sample track" } else { "Send to new instrument track" }));
            true
        })
}

fn results(s: &App, t: &Theme, cur: &Option<(String, Value, String)>, l: &Option<Listing>) -> El {
    let h = s.engine.desk().and_then(|d| d.get("browser.history", &json!({})));
    let (pos, n) = (h.and_then(|h| h["position"].as_i64()).unwrap_or(-1), h.and_then(|h| h["entries"].as_array()).map_or(0, |e| e.len() as i64));
    let title = cur.as_ref().map_or("Nothing open".to_string(), |c| c.2.clone());
    let dir = folder_of(cur);
    let mut bar = row().gap(4.0).center_y().w_full()
        .child(btn(t, "lib-back".into(), "Back", format!("Back in the browser history ({} of {n})", pos + 1), lib(LibCmd::Go(-1))))
        .child(btn(t, "lib-forward".into(), "Forward", "Forward in the browser history".into(), lib(LibCmd::Go(1))));
    if dir.is_some() {
        bar = bar.child(btn(t, "lib-up".into(), "Up", "The folder this one is in".into(), lib(LibCmd::Up))).child(crate::lib_tree::chip_of(s, t));
    }
    bar = bar.child(label(title.clone(), T_STRONG, t.text).key("lib-title").truncate().grow(1.0).min_w(0.0));
    let mut c = column(t, "lib-results", "Contents", None).child(bar);
    if s.w10.lib.src == Src::Search {
        c = c.child(search_tools(s, t));
    }
    let mut list = col().key("lib-list").role("listbox").label(format!("Contents of {title}")).gap(1.0).w_full();
    match l {
        // W16: the folder as an expandable tree (`lib_tree.rs`).
        Some(l) if s.w16.tree.on && dir.is_some() && l.error.is_none() && !l.loading => return c.child(crate::lib_tree::view(s, t, dir.as_deref().unwrap_or(""), &l.items, &title)),
        None => list = list.child(note(t, "Pick a place on the left, or search: the list is the engine's.")),
        Some(l) => {
            let (dirs, files): (Vec<String>, Vec<&Value>) = match &dir {
                Some(d) => folder_split(d, &l.items),
                None => (Vec::new(), l.items.iter().collect()),
            };
            for name in &dirs {
                let path = format!("{}/{name}", dir.clone().unwrap_or_default());
                list = list.child(item(t, format!("lib-dir-{name}"), format!("{name}/"), format!("Folder {name}"), false, lib(LibCmd::Open { command: "browser.query".into(), args: json!({"path": path}), label: name.clone() })));
            }
            for (i, it) in files.iter().enumerate().take(400) {
                list = list.child(file_row(s, t, i, it));
            }
            let said = match (&l.error, l.loading) {
                (Some(e), _) => format!("The engine refused the list: {e}"),
                (None, true) => format!("Reading ... ({} of {} so far)", l.items.len(), l.matched),
                _ if dirs.is_empty() && files.is_empty() => "Nothing here.".to_string(),
                _ => format!("{} folder(s), {} file(s){}", dirs.len(), files.len(), if files.len() > 400 { " (the first 400 shown: open a folder or search to narrow)" } else { "" }),
            };
            list = list.child(note(t, said).key("lib-count"));
        }
    }
    c.child(list)
}

fn picked(s: &App, t: &Theme, l: &Option<Listing>) -> El {
    let mut c = column(t, "lib-picked", "Picked file", Some(280.0));
    let it = s.w10.lib.picked.as_ref().and_then(|p| l.as_ref().and_then(|l| l.items.iter().find(|x| x["path"] == p.as_str())));
    let Some(it) = it else { return index_part(s, t, c.child(note(t, "Pick a file to tag it, set its category or send it to a track."))) };
    let path = it["path"].as_str().unwrap_or("").to_string();
    let audio = it["kind"] == "audio";
    c = c.child(label(it["name"].as_str().unwrap_or("?").to_string(), T_STRONG, t.text).truncate()).child(label(path.clone(), T_SMALL, t.text_faint).key("lib-picked-path").truncate().w_full().help(path.clone()));
    if audio {
        c = c.child(crate::lib_tree::wave(s, t, &path));
    }
    let mut tags = row().gap(4.0).flex_wrap();
    for tag in it["tags"].as_array().into_iter().flatten().filter_map(|x| x.as_str()) {
        tags = tags.child(btn(t, format!("lib-untag-{tag}"), &format!("#{tag} x"), format!("Remove the tag {tag}"), act("browser.tag.remove", json!({"path": path, "tag": tag}), "Remove tag")));
    }
    c = c.child(tags)
        .child(row().gap(4.0).center_y().w_full().child(field(t, "lib-tag", "New tag", &s.w10.lib.tag, |s| &mut s.w10.lib.tag, LibCmd::AddTag).grow(1.0).min_w(0.0))
            .child(btn(t, "lib-tag-add".into(), "Add tag", "Tag the picked file".into(), lib(LibCmd::AddTag))))
        .child(label(format!("Category: {}", it["category"].as_str().filter(|c| !c.is_empty()).unwrap_or("none")), T_SMALL, t.text_dim).key("lib-category-now"))
        .child(row().gap(4.0).center_y().w_full().child(field(t, "lib-category", "Category", &s.w10.lib.category, |s| &mut s.w10.lib.category, LibCmd::SetCategory).grow(1.0).min_w(0.0))
            .child(btn(t, "lib-category-set".into(), "Set", "Set the picked file's category".into(), lib(LibCmd::SetCategory)))
            .child(btn(t, "lib-category-clear".into(), "Clear", "Remove the picked file's category".into(), act("browser.category.clear", json!({"path": path}), "Clear category"))))
        .child(section(t, "Send to"))
        .child(btn(t, "lib-send-instrument".into(), "New instrument track (Enter)", "Send to a new instrument track: a sample opens in AudioFileProcessor, a preset becomes the track's settings".into(), act("browser.load", json!({"path": path}), "Send to new instrument track")));
    if audio {
        c = c.child(btn(t, "lib-send-sample".into(), "New sample track (Shift+Enter)", "Send to a new sample track".into(), act("browser.load", json!({"path": path, "as": "sample_track"}), "Send to new sample track")));
    }
    if let Some(tr) = s.focus_track() {
        c = c.child(btn(t, "lib-send-active".into(), "Selected track's instrument", "Open the file in the instrument the selected track carries".into(), act("plugin.open_file", json!({"target": format!("trk-{tr}"), "path": path}), "Send to active instrument track")));
    }
    if audio {
        c = c.child(row().gap(4.0).flex_wrap()
            .child(btn(t, "lib-preview".into(), "Preview", "Play the file's first 30 seconds on the engine's device (silent on the Dummy device)".into(), act("browser.preview", json!({"path": path}), "Preview")))
            .child(btn(t, "lib-preview-stop".into(), "Stop", "Stop the preview".into(), act("browser.preview_stop", json!({}), "Stop preview")))
            .child(btn(t, "lib-similar".into(), "Find similar", "The indexed sounds most like this one".into(), lib(LibCmd::Open { command: "browser.similar".into(), args: json!({"path": path, "limit": 20}), label: format!("Similar to {}", it["name"].as_str().unwrap_or("?")) }))))
            .child(crate::lib_tree::output(s, t));
    }
    c = c.child(btn(t, "lib-reveal".into(), "Show in file manager", "Open the file's folder in the system file manager".into(), lib(LibCmd::Reveal(path))));
    index_part(s, t, c)
}

fn index_part(s: &App, t: &Theme, c: El) -> El {
    let Some(d) = s.engine.desk() else { return c };
    let st = d.get("browser.index_status", &json!({}));
    let words = st.map_or("Reading the index ...".to_string(), |v| match (v["running"] == true, v["entries"].as_i64().unwrap_or(0)) {
        (true, _) => format!("Indexing: {} file(s) scanned", v["scanned"]),
        (false, 0) => "The library index is empty (Find similar and the Index search need it)".to_string(),
        (false, n) => format!("Index: {n} file(s), {} measured", v["analysed"]),
    });
    let mut c = c.child(section(t, "Index")).child(label(words, T_SMALL, t.text_dim).key("lib-index-status").wrap())
        .child(btn(t, "lib-reindex".into(), "Reindex", "Scan the library into its index in the background".into(), act("browser.reindex", json!({}), "Reindex the library")));
    if let Some((l, why)) = &d.last {
        c = c.child(note(t, match why { Some(e) => format!("{l} refused: {e}"), None => format!("Done: {l}") }).key("lib-last"));
    }
    c
}

// ---- the plug-in browser ----------------------------------------------------------------------

struct Dev<'a> {
    v: &'a Value,
    fav: bool,
    hidden: bool,
    folder: String,
}

fn devices<'a>(list: &'a Value, org: Option<&Value>) -> Vec<Dev<'a>> {
    let entries: Vec<&Value> = org.and_then(|o| o["entries"].as_array()).into_iter().flatten().collect();
    list["devices"].as_array().into_iter().flatten().map(|v| {
        let e = entries.iter().find(|e| e["key"] == v["name"] || (e["name"] == v["display_name"] && e["name"] != ""));
        Dev { v, fav: e.is_some_and(|e| e["favourite"] == true), hidden: e.is_some_and(|e| e["hidden"] == true), folder: e.and_then(|e| e["folder"].as_str()).unwrap_or("").to_string() }
    }).collect()
}

fn device_row(s: &App, t: &Theme, group: &str, d: &Dev) -> El {
    let id = d.v["id"].as_str().unwrap_or("").to_string();
    let name = d.v["display_name"].as_str().unwrap_or("?").to_string();
    let plug = d.v["name"].as_str().unwrap_or("").to_string();
    let loadable = d.v["loadable"] != false;
    let words = format!("{name}  -  {} {}{}{}", d.v["format"].as_str().unwrap_or(""), d.v["vendor"].as_str().filter(|v| !v.is_empty()).unwrap_or("vendor not reported"), if loadable { "" } else { ", cannot be loaded" }, if d.hidden { ", hidden" } else { "" });
    let on = s.w10.lib.device.as_deref() == Some(id.as_str());
    let org = |k: &str, v: bool| json!({"device": id.clone(), k: v});
    row().key(format!("dv-{group}-{id}")).role("listitem").label(words.clone()).gap(4.0).center_y().w_full().min_h(26.0)
        .child(on_cmd(crate::ui::button(t).key(format!("dv-pick-{group}-{id}")).label(format!("Pick {name}")).checked(on).grow(1.0).min_w(0.0).child(label(words, T_BODY, t.text).truncate()), lib(LibCmd::Device(id.clone()))))
        .child(chip(t, format!("dv-fav-{group}-{id}"), "Favourite", format!("{name}: listed under Favourites"), d.fav, act("plugin.organise", org("favourite", !d.fav), "Favourite plug-in")))
        .child(chip(t, format!("dv-hide-{group}-{id}"), "Hidden", format!("{name}: left out of the lists unless hidden entries are shown"), d.hidden, act("plugin.organise", org("hidden", !d.hidden), "Hide plug-in")))
        .child(btn(t, format!("dv-add-{group}-{id}"), "Add", format!("Send {name} to a new instrument track"), act("track.add", json!({"type": "instrument", "instrument": plug, "name": name}), "Send to new instrument track")))
}

fn devices_view(s: &App, t: &Theme) -> El {
    let l = &s.w10.lib;
    let mut c = column(t, "lib-results", "Instrument plug-ins", None)
        .child(row().gap(4.0).center_y().w_full().child(field(t, "lib-dev-filter", "Search instruments", &l.dev_filter, |s| &mut s.w10.lib.dev_filter, LibCmd::Flag(String::new())).grow(1.0).min_w(0.0))
            .child(chip(t, "lib-hidden".into(), "Show hidden", "List the hidden plug-ins too".into(), l.hidden, lib(LibCmd::Flag("hidden".into())))));
    let Some(d) = s.engine.desk() else { return c.child(note(t, "No engine: the demo has no plug-in catalogue (start with --engine-bin).")) };
    let args = json!({"kind": "instrument"});
    let Some(list) = d.get("plugin.list", &args) else {
        return c.child(note(t, d.failure("plugin.list", &args).map_or("Reading plugin.list ...".into(), |e| format!("plugin.list refused: {e}"))));
    };
    let want = l.dev_filter.text.trim().to_lowercase();
    let all: Vec<Dev> = devices(list, d.get("plugin.organisation", &json!({}))).into_iter().filter(|x| l.hidden || !x.hidden)
        .filter(|x| want.is_empty() || x.v["display_name"].as_str().is_some_and(|n| n.to_lowercase().contains(&want))).collect();
    let mut folders: Vec<&str> = all.iter().map(|x| x.folder.as_str()).filter(|f| !f.is_empty()).collect();
    folders.sort();
    folders.dedup();
    let group = |title: String, key: &str, rows: Vec<&Dev>| {
        let mut g = col().key(format!("dv-group-{key}")).role("list").label(title.clone()).gap(1.0).w_full().child(section(t, &title));
        for x in rows.into_iter().take(200) {
            g = g.child(device_row(s, t, key, x));
        }
        g
    };
    let favs: Vec<&Dev> = all.iter().filter(|x| x.fav).collect();
    c = c.child(if favs.is_empty() { col().child(section(t, "Favourites")).child(note(t, "No favourites yet: Favourite on a row lists it here.")) } else { group("Favourites".into(), "fav", favs) });
    for f in folders {
        c = c.child(group(format!("Folder: {f}"), &format!("f-{f}"), all.iter().filter(|x| x.folder == f).collect()));
    }
    c.child(group(format!("All instruments ({})", all.len()), "all", all.iter().collect()))
}

fn device_side(s: &App, t: &Theme) -> El {
    let c = column(t, "lib-picked", "Picked plug-in", Some(280.0));
    let c = match &s.w10.lib.device {
        Some(id) => c.child(label(id.clone(), T_SMALL, t.text_dim))
            .child(field(t, "lib-dev-folder", "Folder of your own (empty takes it out)", &s.w10.lib.dev_folder, |s| &mut s.w10.lib.dev_folder, LibCmd::DeviceFolder))
            .child(btn(t, "lib-dev-folder-set".into(), "Move to folder", "Put the picked plug-in in the typed folder (empty takes it out)".into(), lib(LibCmd::DeviceFolder))),
        None => c.child(note(t, "Pick a plug-in to put it in a folder of your own.")),
    };
    index_part(s, t, c)
}

pub fn view(s: &App, t: &Theme) -> El {
    let root = row().key("lib-panel").role("region").label("Library").grow(1.0).min_h(0.0).w_full().gap(1.0).fill(t.line).child(sources(s, t));
    if s.w10.lib.src == Src::Devices {
        return root.child(devices_view(s, t)).child(device_side(s, t));
    }
    if s.engine.desk().is_none() {
        return root.child(column(t, "lib-results", "Contents", None).child(note(t, "No engine: the demo's library is the browser on the left (start with --engine-bin for the engine's places, tags and collections).")));
    }
    let (cur, l) = (current(s), listing(s));
    root.child(results(s, t, &cur, &l)).child(picked(s, t, &l))
}

pub fn side_text(s: &App) -> String {
    match (s.w10.lib.src, current(s)) {
        (Src::Devices, _) => "Devices".into(),
        (src, Some(c)) => format!("{}: {}", src.title(), c.2),
        (src, None) => src.title().into(),
    }
}
