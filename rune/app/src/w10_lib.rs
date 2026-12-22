//! The Library panel (wave 3, W10): the Qt browser's sources (Devices, Search, Presets, Samples,
//! Projects, a typed folder), each place's folders, the browser history, smart collections, a file's
//! tags and category, the library index and similar sounds, the Send to... actions, and the plug-in
//! browser's favourites, hidden entries and folders. The view is `w10_lib_ui.rs`.
//!
//! **The engine is the source of truth.** What the panel lists is the engine's browser history entry
//! (`browser.history`: a list command and its arguments), run again as a plain read; opening a place
//! or a search is `browser.browse` (which records it), Back and Forward are `browser.history_go`.
//! Tags, categories, collections and the plug-in organisation are shown as the engine last answered
//! them and edited with its own commands, each refusal said in its words. Only what is being typed,
//! the picked row and the content filters are kept here. Preview is the engine's `browser.preview`
//! (session audio; silent on the Dummy device).

use rune::TextEdit;
use serde_json::{Value, json};

use crate::command::Command;
use crate::state::*;
use crate::w10::{Tab, W10Cmd};

/// A source of the browser, as the Qt browser titles them (`browser.remember_source` takes the title).
#[derive(Clone, Copy, Debug, PartialEq, Eq, Default)]
pub enum Src {
    Devices,
    #[default]
    Search,
    Presets,
    Samples,
    Projects,
    /// A folder typed by its absolute path (Qt's My Computer).
    Folder,
}

impl Src {
    pub const ALL: [Src; 6] = [Src::Devices, Src::Search, Src::Presets, Src::Samples, Src::Projects, Src::Folder];
    pub fn title(self) -> &'static str {
        match self {
            Src::Devices => "Devices",
            Src::Search => "Search",
            Src::Presets => "Presets",
            Src::Samples => "Samples",
            Src::Projects => "Projects",
            Src::Folder => "My Computer",
        }
    }
    /// The part of a root's id that names this source's content (`factory-samples`, `presets`).
    pub fn roots(self) -> Option<&'static str> {
        match self {
            Src::Presets => Some("presets"),
            Src::Samples => Some("samples"),
            Src::Projects => Some("projects"),
            _ => None,
        }
    }
}

#[derive(Clone, Debug, PartialEq)]
pub enum LibCmd {
    Source(Src),
    /// Show a list and remember it in the engine's browser history (`browser.browse`).
    Open { command: String, args: Value, label: String },
    /// Back (`-1`) or Forward (`1`) in the engine's browser history.
    Go(i64),
    /// Run the typed search (text, the lit tags, the category).
    Search,
    /// Open the typed absolute folder.
    Folder,
    /// The containing folder of the shown one.
    Up,
    Pick(String),
    Device(String),
    /// A filter chip of the panel: `user`, `factory`, `hidden`, `index`, `tag:NAME`, `cat:NAME`.
    Flag(String),
    AddTag,
    SetCategory,
    SaveCollection,
    /// Move the picked plug-in into the typed folder.
    DeviceFolder,
    /// Show the file's folder in the system file manager.
    Reveal(String),
}

pub struct LibUi {
    pub src: Src,
    pub text: TextEdit,
    pub folder: TextEdit,
    pub tag: TextEdit,
    pub category: TextEdit,
    pub collection: TextEdit,
    pub dev_filter: TextEdit,
    pub dev_folder: TextEdit,
    pub picked: Option<String>,
    pub device: Option<String>,
    pub user: bool,
    pub factory: bool,
    pub hidden: bool,
    pub index: bool,
    pub tags: Vec<String>,
    pub cat: Option<String>,
}

impl Default for LibUi {
    fn default() -> Self {
        let e = || TextEdit::new("");
        LibUi { src: Src::default(), text: e(), folder: e(), tag: e(), category: e(), collection: e(), dev_filter: e(), dev_folder: e(), picked: None, device: None, user: true, factory: true, hidden: false, index: false, tags: Vec::new(), cat: None }
    }
}

pub const PAGE: i64 = 500;
const MAX_PAGES: i64 = 10;

fn shown(s: &App) -> bool {
    let tab = DockTab::W10(Tab::Library);
    (s.show_dock && s.dock_tab == tab) || s.w10.floating.is_some_and(|f| f.0 == tab)
}

/// The list the engine's browser stands at: (command, arguments, label).
pub fn current(s: &App) -> Option<(String, Value, String)> {
    let h = s.engine.desk()?.get("browser.history", &json!({}))?;
    let e = h["entries"].get(usize::try_from(h["position"].as_i64()?).ok()?)?;
    let cmd = e["command"].as_str()?.to_string();
    let label = e["label"].as_str().map_or_else(|| cmd.clone(), String::from);
    Some((cmd, e["args"].clone(), label))
}

/// Page `k` of a list command's arguments (`browser.similar` is not paged).
fn page_args(cmd: &str, args: &Value, k: i64) -> Value {
    let mut a = if args.is_object() { args.clone() } else { json!({}) };
    if cmd != "browser.similar" {
        a["limit"] = json!(PAGE);
        a["offset"] = json!(PAGE * k);
    }
    a
}

/// What the current list holds, as far as the engine answered its pages.
#[derive(Default)]
pub struct Listing {
    pub items: Vec<Value>,
    pub matched: i64,
    pub loading: bool,
    pub error: Option<String>,
    pub pages: i64,
}

pub fn listing(s: &App) -> Option<Listing> {
    let (cmd, args, _) = current(s)?;
    let d = s.engine.desk()?;
    let mut l = Listing::default();
    for k in 0..MAX_PAGES {
        let a = page_args(&cmd, &args, k);
        let Some(v) = d.get(&cmd, &a) else {
            l.error = d.failure(&cmd, &a).map(String::from);
            l.loading = l.error.is_none();
            break;
        };
        l.pages = k + 1;
        l.items.extend(v["items"].as_array().into_iter().flatten().cloned());
        l.matched = v["matched"].as_i64().or(v["compared"].as_i64()).unwrap_or(l.items.len() as i64);
        if cmd == "browser.similar" || l.matched <= PAGE * (k + 1) {
            break;
        }
    }
    Some(l)
}

/// The engine reads the panel needs while it is shown (merged in `w10::wants`).
pub fn wants(s: &App) -> Vec<(String, Value)> {
    if !shown(s) {
        return Vec::new();
    }
    let r = |c: &str, a: Value| (c.to_string(), a);
    let mut w: Vec<(String, Value)> = ["browser.roots", "browser.history", "browser.collections", "browser.tags", "browser.categories", "browser.sources", "browser.index_status"].iter().map(|c| r(c, json!({}))).collect();
    if s.w10.lib.src == Src::Devices {
        w.push(r("plugin.list", json!({"kind": "instrument"})));
        w.push(r("plugin.organisation", json!({})));
    } else if let Some((cmd, args, _)) = current(s) {
        let pages = listing(s).map_or(0, |l| if l.error.is_some() { l.pages } else { l.pages + i64::from(l.loading) });
        for k in 0..pages.clamp(1, MAX_PAGES) {
            w.push(r(&cmd, page_args(&cmd, &args, k)));
        }
    }
    w
}

/// The folder the current list is of (a `browser.query` by `path` with no search text).
pub fn folder_of(cur: &Option<(String, Value, String)>) -> Option<String> {
    let (cmd, args, _) = cur.as_ref()?;
    let p = args["path"].as_str().filter(|p| !p.is_empty())?;
    (cmd == "browser.query" && args["text"].as_str().is_none_or(str::is_empty)).then(|| p.trim_end_matches('/').to_string())
}

/// The folders directly inside `dir` and the items directly in it, from a recursive listing.
pub fn folder_split<'a>(dir: &str, items: &'a [Value]) -> (Vec<String>, Vec<&'a Value>) {
    let prefix = format!("{}/", dir.trim_end_matches('/'));
    let mut dirs: Vec<String> = Vec::new();
    let mut files = Vec::new();
    for it in items {
        let Some(rest) = it["path"].as_str().and_then(|p| p.strip_prefix(prefix.as_str())) else { continue };
        match rest.split_once('/') {
            Some((d, _)) => {
                if dirs.last().map(String::as_str) != Some(d) && !dirs.iter().any(|x| x == d) {
                    dirs.push(d.to_string());
                }
            }
            None => files.push(it),
        }
    }
    (dirs, files)
}

/// The roots of the shown source the content filters let through: (id, name, path).
pub fn places(s: &App) -> Vec<(String, String, String)> {
    let Some(part) = s.w10.lib.src.roots() else { return Vec::new() };
    let Some(v) = s.engine.desk().and_then(|d| d.get("browser.roots", &json!({}))) else { return Vec::new() };
    let mut out = Vec::new();
    for r in v["roots"].as_array().into_iter().flatten().filter(|r| r["exists"] != false) {
        let id = r["id"].as_str().unwrap_or("");
        let factory = id.starts_with("factory");
        if !id.ends_with(part) || (factory && !s.w10.lib.factory) || (!factory && !s.w10.lib.user) {
            continue;
        }
        let name = r["name"].as_str().map_or_else(|| format!("{} {part}", if factory { "Factory" } else { "My" }), String::from);
        out.push((id.to_string(), name, r["path"].as_str().unwrap_or("").to_string()));
    }
    out
}

fn open(command: &str, args: Value, label: impl Into<String>) -> LibCmd {
    LibCmd::Open { command: command.into(), args, label: label.into() }
}

impl App {
    fn lib_act(&mut self, cmd: &str, args: Value, label: &str) {
        self.run(Command::W10(W10Cmd::Act { cmd: cmd.into(), args, label: label.into() }));
    }

    fn lib_typed(&mut self, what: &str, text: &str) -> Option<String> {
        let t = text.trim();
        if t.is_empty() {
            self.status = format!("Type {what} first");
            return None;
        }
        Some(t.to_string())
    }

    pub fn run_lib(&mut self, c: LibCmd) {
        match c {
            LibCmd::Source(src) => {
                self.w10.lib.src = src;
                let view = self.w10.view.word().to_lowercase();
                // What picking a source does in the Qt browser: remembered for this view.
                if self.engine.desk().is_some() {
                    self.lib_act("browser.remember_source", json!({"context": view, "source": src.title()}), "Browser source");
                }
            }
            LibCmd::Open { command, args, label } => self.lib_act("browser.browse", json!({"command": command, "args": args, "label": label}), "Browse"),
            LibCmd::Go(step) => self.lib_act("browser.history_go", json!({"step": step}), if step < 0 { "Browser back" } else { "Browser forward" }),
            LibCmd::Search => {
                let l = &self.w10.lib;
                let text = l.text.text.trim().to_string();
                let mut a = json!({"text": text});
                if !l.tags.is_empty() {
                    a["tags"] = json!(l.tags);
                }
                if let Some(c) = &l.cat {
                    a["category"] = json!(c);
                }
                let cmd = if l.index { "browser.index_query" } else { "browser.query" };
                let label = if text.is_empty() { "Everything".to_string() } else { format!("Search: {text}") };
                self.run_lib(open(cmd, a, label));
            }
            LibCmd::Folder => {
                let Some(p) = self.lib_typed("a folder's absolute path", &self.w10.lib.folder.text.clone()) else { return };
                self.run_lib(open("browser.query", json!({"path": p}), p.clone()));
            }
            LibCmd::Up => {
                let Some(dir) = folder_of(&current(self)) else { return };
                // A place's own folder is the top of its tree (the Qt tree shows nothing above a root).
                let top = self.w10.lib.src != Src::Folder && places(self).iter().any(|p| p.2.trim_end_matches('/') == dir);
                match dir.rsplit_once('/') {
                    _ if top => self.status = "This is the top folder of the place".into(),
                    Some((up, _)) if !up.is_empty() => self.run_lib(open("browser.query", json!({"path": up}), up)),
                    _ => self.status = "This is the top folder".into(),
                }
            }
            LibCmd::Pick(path) => {
                self.w10.lib.picked = Some(path);
                self.w10.lib.tag = TextEdit::new("");
            }
            LibCmd::Device(id) => self.w10.lib.device = Some(id),
            LibCmd::Flag(f) => self.lib_flag(&f),
            LibCmd::AddTag => {
                let (Some(path), Some(tag)) = (self.w10.lib.picked.clone(), self.lib_typed("a tag", &self.w10.lib.tag.text.clone())) else { return };
                self.lib_act("browser.tag.add", json!({"path": path, "tag": tag}), "Add tag");
                self.w10.lib.tag = TextEdit::new("");
            }
            LibCmd::SetCategory => {
                let (Some(path), Some(c)) = (self.w10.lib.picked.clone(), self.lib_typed("a category", &self.w10.lib.category.text.clone())) else { return };
                self.lib_act("browser.category.set", json!({"path": path, "category": c}), "Set category");
            }
            LibCmd::SaveCollection => {
                let Some(name) = self.lib_typed("the collection's name", &self.w10.lib.collection.text.clone()) else { return };
                let l = &self.w10.lib;
                let mut a = json!({"name": name, "text": l.text.text.trim()});
                if !l.tags.is_empty() {
                    a["tags"] = json!(l.tags);
                }
                if let Some(c) = &l.cat {
                    a["category"] = json!(c);
                }
                self.lib_act("browser.collection_save", a, "Save collection");
            }
            LibCmd::DeviceFolder => {
                let Some(dev) = self.w10.lib.device.clone() else { return };
                let folder = self.w10.lib.dev_folder.text.trim().to_string();
                self.lib_act("plugin.organise", json!({"device": dev, "folder": folder}), if folder.is_empty() { "Take plug-in out of its folder" } else { "Move plug-in to folder" });
            }
            LibCmd::Reveal(path) => {
                let dir = path.rsplit_once('/').map_or(path.as_str(), |x| x.0);
                self.run(Command::Prefs(crate::prefs_cmd::PrefsCmd::Link(format!("file://{dir}"))));
            }
        }
    }

    fn lib_flag(&mut self, f: &str) {
        let l = &mut self.w10.lib;
        match f.split_once(':') {
            Some(("tag", t)) => {
                if l.tags.iter().any(|x| x == t) { l.tags.retain(|x| x != t) } else { l.tags.push(t.to_string()) }
            }
            Some(("cat", c)) => l.cat = if l.cat.as_deref() == Some(c) { None } else { Some(c.to_string()) },
            _ => match f {
                "user" => l.user = !l.user,
                "factory" => l.factory = !l.factory,
                "hidden" => l.hidden = !l.hidden,
                "index" => l.index = !l.index,
                _ => {}
            },
        }
    }
}

/// The view changed (Arrange / Mix / Edit): the browser shows the source remembered for it.
pub fn view_changed(s: &mut App) {
    let word = s.w10.view.word().to_lowercase();
    let title = s.engine.desk().and_then(|d| d.get("browser.sources", &json!({}))).and_then(|v| v["sources"][word.as_str()].as_str().map(String::from));
    if let Some(src) = title.and_then(|t| Src::ALL.into_iter().find(|x| x.title() == t)) {
        s.w10.lib.src = src;
    }
}

/// Script lines: `lib.source NAME`, `lib.open PATH`, `lib.search TEXT`, `lib.pick PATH`, `lib.go STEP`.
pub fn parse(id: &str, rest: &str) -> Option<Result<Command, String>> {
    let c = match id {
        "lib.source" => match Src::ALL.into_iter().find(|x| x.title().eq_ignore_ascii_case(rest)) {
            Some(x) => LibCmd::Source(x),
            None => return Some(Err(format!("lib.source: no source {rest}"))),
        },
        "lib.open" => open("browser.query", json!({"path": rest}), rest),
        "lib.search" => open("browser.query", json!({"text": rest}), format!("Search: {rest}")),
        "lib.pick" => LibCmd::Pick(rest.to_string()),
        "lib.go" => LibCmd::Go(rest.parse().unwrap_or(-1)),
        _ => return None,
    };
    Some(Ok(Command::W10(W10Cmd::Lib(c))))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_recursive_listing_splits_into_the_folders_and_files_of_one_folder() {
        let items = vec![json!({"path": "/lib/samples/Drums/kick.wav"}), json!({"path": "/lib/samples/Drums/Deep/sub.wav"}), json!({"path": "/lib/samples/tone.wav"}), json!({"path": "/lib/samples/Bass/a.wav"}), json!({"path": "/elsewhere/x.wav"})];
        let (dirs, files) = folder_split("/lib/samples/", &items);
        assert_eq!(dirs, ["Drums", "Bass"]);
        assert_eq!(files.len(), 1);
        assert_eq!(files[0]["path"], "/lib/samples/tone.wav");
        let (dirs, files) = folder_split("/lib/samples/Drums", &items);
        assert_eq!((dirs, files.len()), (vec!["Deep".to_string()], 1));
        let cur = Some(("browser.query".to_string(), json!({"path": "/lib/samples/"}), "x".to_string()));
        assert_eq!(folder_of(&cur).as_deref(), Some("/lib/samples"));
        assert_eq!(folder_of(&Some(("browser.query".into(), json!({"text": "kick"}), "x".into()))), None, "a search is a flat list");
        assert_eq!(page_args("browser.query", &json!({"text": "a"}), 2), json!({"text": "a", "limit": 500, "offset": 1000}));
        assert_eq!(page_args("browser.similar", &json!({"path": "/a"}), 0), json!({"path": "/a"}));
    }
}
