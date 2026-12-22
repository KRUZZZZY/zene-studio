//! The Library's folder tree, waveform, preview output and Save to Library (wave 4, W16; Qt:
//! `FileBrowser.cpp`'s tree, `WaveformPreview.cpp`, the browser's "Play previews on" and the clip
//! menu's Save to Library).
//!
//! **Tree.** The Contents column of a folder shows either the list (one folder at a time, W10) or,
//! with the Tree chip, the folder as an expandable tree: every row a `treeitem` with its level and,
//! for a folder, whether it is open. Keys as the Qt tree: Up and Down move (moving onto a sound
//! previews it), Right opens a folder or steps into it, Left closes it or steps to its parent, Enter
//! sends the file to a new instrument track, Shift+Enter to a new sample track, Space previews.
//! The tree is the engine's listing of the folder (`browser.query`, which lists what is under it);
//! only which folders are open and the row the keys are on are kept here.
//!
//! **Waveform.** A picked audio file's peaks are the engine's `browser.peaks`; a file over 1 MiB is
//! analysed as a background task first (`browser.peaks_start`), as the Qt preview does.
//!
//! **Preview output** is `browser.preview_output` (read with no argument, set with a channel);
//! **Save to Library** is `browser.save_clip` for the one selected clip, refused by the engine when
//! the file exists (Replace sends `overwrite`).

use std::collections::BTreeSet;

use rune::shape::LineCap;
use rune::{Cursor, El, Key, KeyEvent, Shape, Tx, canvas, col, el, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk_ui::{btn, chip, note};
use crate::state::*;
use crate::theme::*;
use crate::ui::{label, on_cmd};
use crate::w10::{Tab, W10Cmd};
use crate::w10_lib::{LibCmd, current, folder_of, folder_split, listing};
use crate::w16::W16Cmd;

/// Files over this are analysed as a task before their peaks are read (`WaveformPreview.cpp`).
pub const BIG: i64 = 1024 * 1024;
pub const BUCKETS: i64 = 256;
const MAX_ROWS: usize = 600;
const WAVE_H: f32 = 56.0;
const WAVE_W: f32 = 256.0;

#[derive(Clone, Debug, PartialEq)]
pub enum TreeCmd {
    /// Tree or list in the Contents column.
    Toggle,
    /// Open or close a folder (and put the keys on it).
    Fold(String),
    /// Put the keys on a row; a file is picked too.
    Sel(String),
    /// Up (`-1`) and Down (`1`): onto a sound previews it.
    Move(i32),
    /// Right: open the folder, or step to its first row.
    In,
    /// Left: close the folder, or step to its parent.
    Out,
    /// Space: preview the row's sound.
    Preview,
    /// `browser.preview_output`.
    Output(String),
    /// `browser.save_clip` of the selected clip (`true`: replace the file).
    SaveClip(bool),
}

#[derive(Default)]
pub struct TreeUi {
    pub on: bool,
    pub open: BTreeSet<String>,
    pub sel: Option<String>,
    /// The files `browser.peaks_start` was sent for.
    pub started: BTreeSet<String>,
}

#[derive(Clone, Debug, PartialEq)]
pub struct Row {
    pub path: String,
    pub name: String,
    pub depth: u32,
    pub dir: bool,
    pub open: bool,
    pub audio: bool,
    pub meta: String,
}

fn t(c: TreeCmd) -> Command {
    Command::W16(W16Cmd::Tree(c))
}

fn act(cmd: &str, args: Value, label: &str) -> Command {
    Command::W10(W10Cmd::Act { cmd: cmd.into(), args, label: label.into() })
}

fn walk(dir: &str, depth: u32, items: &[Value], open: &BTreeSet<String>, out: &mut Vec<Row>) {
    let (dirs, files) = folder_split(dir, items);
    for d in dirs {
        let path = format!("{}/{d}", dir.trim_end_matches('/'));
        let is_open = open.contains(&path);
        out.push(Row { path: path.clone(), name: d, depth, dir: true, open: is_open, audio: false, meta: "folder".into() });
        if is_open && out.len() < MAX_ROWS {
            walk(&path, depth + 1, items, open, out);
        }
    }
    for f in files {
        if out.len() >= MAX_ROWS {
            return;
        }
        let kind = f["kind"].as_str().unwrap_or("file");
        out.push(Row { path: f["path"].as_str().unwrap_or("").into(), name: f["name"].as_str().unwrap_or("?").into(), depth, dir: false, open: false, audio: kind == "audio", meta: kind.into() });
    }
}

/// The tree's visible rows, top to bottom, of a folder's listing.
pub fn rows_of(dir: &str, items: &[Value], open: &BTreeSet<String>) -> Vec<Row> {
    let mut out = Vec::new();
    walk(dir, 1, items, open, &mut out);
    out
}

fn rows(s: &App) -> Vec<Row> {
    match (folder_of(&current(s)), listing(s)) {
        (Some(d), Some(l)) => rows_of(&d, &l.items, &s.w16.tree.open),
        _ => Vec::new(),
    }
}

fn lib_shown(s: &App) -> bool {
    let tab = DockTab::W10(Tab::Library);
    (s.show_dock && s.dock_tab == tab) || s.w10.floating.is_some_and(|f| f.0 == tab)
}

/// The picked file as the listing has it, when it is audio: (path, size in bytes).
fn picked_audio(s: &App) -> Option<(String, i64)> {
    let p = s.w10.lib.picked.as_ref()?;
    let l = listing(s)?;
    let it = l.items.iter().find(|x| x["path"] == p.as_str() && x["kind"] == "audio")?;
    Some((p.clone(), it["size_bytes"].as_i64().unwrap_or(0)))
}

fn peak_args(path: &str) -> Value {
    json!({"path": path, "buckets": BUCKETS})
}

/// The reads the Library needs from here while it shows: the preview output and the picked sound's peaks.
pub fn wants(s: &App) -> Vec<(String, Value)> {
    if !lib_shown(s) || s.engine.desk().is_none() {
        return Vec::new();
    }
    let mut w = vec![("browser.preview_output".to_string(), json!({}))];
    if let Some((p, size)) = picked_audio(s) {
        if size <= BIG || s.w16.tree.started.contains(&p) {
            w.push(("browser.peaks".to_string(), peak_args(&p)));
        }
    }
    w
}

/// Once a frame: a picked sound over 1 MiB is analysed as a task before its peaks are read.
pub fn poll(s: &mut App) -> bool {
    if !lib_shown(s) || s.engine.desk().is_none() {
        return false;
    }
    match picked_audio(s) {
        Some((p, size)) if size > BIG && !s.w16.tree.started.contains(&p) => {
            s.w16.tree.started.insert(p.clone());
            s.run(act("browser.peaks_start", json!({"path": p}), "Analyse waveform"));
            true
        }
        _ => false,
    }
}

impl App {
    fn tree_to(&mut self, r: &Row, preview: bool) {
        self.w16.tree.sel = Some(r.path.clone());
        if !r.dir {
            self.run(Command::W10(W10Cmd::Lib(LibCmd::Pick(r.path.clone()))));
        }
        if preview && r.audio {
            self.run(act("browser.preview", json!({"path": r.path}), "Preview"));
        }
    }

    pub fn run_tree(&mut self, c: TreeCmd) {
        let rows = rows(self);
        let known = self.w16.tree.sel.as_ref().and_then(|p| rows.iter().position(|r| r.path == *p));
        // Before any row was chosen the keys are on the first row (the one the focus lands on).
        let at = known.or((!rows.is_empty()).then_some(0));
        match c {
            TreeCmd::Toggle => self.w16.tree.on = !self.w16.tree.on,
            TreeCmd::Fold(p) => {
                if !self.w16.tree.open.remove(&p) {
                    self.w16.tree.open.insert(p.clone());
                }
                self.w16.tree.sel = Some(p);
            }
            TreeCmd::Sel(p) => {
                if let Some(r) = rows.iter().find(|r| r.path == p) {
                    self.tree_to(&r.clone(), false);
                }
            }
            TreeCmd::Move(d) => {
                let to = match known {
                    Some(i) => (i as i64 + d as i64).clamp(0, rows.len() as i64 - 1) as usize,
                    None => 0,
                };
                if let Some(r) = rows.get(to).filter(|_| known != Some(to)) {
                    self.tree_to(&r.clone(), true);
                }
            }
            TreeCmd::In => match at.map(|i| (i, rows[i].clone())) {
                Some((_, r)) if r.dir && !r.open => {
                    self.w16.tree.open.insert(r.path.clone());
                    self.w16.tree.sel = Some(r.path);
                }
                Some((i, r)) if r.dir => {
                    if let Some(n) = rows.get(i + 1).filter(|n| n.depth > r.depth) {
                        self.tree_to(&n.clone(), false);
                    }
                }
                _ => {}
            },
            TreeCmd::Out => match at.map(|i| (i, rows[i].clone())) {
                Some((_, r)) if r.dir && r.open => {
                    self.w16.tree.open.remove(&r.path);
                    self.w16.tree.sel = Some(r.path);
                }
                Some((i, r)) => {
                    if let Some(p) = rows[..i].iter().rev().find(|p| p.dir && p.depth < r.depth) {
                        self.tree_to(&p.clone(), false);
                    }
                }
                None => {}
            },
            TreeCmd::Preview => {
                if let Some(r) = at.map(|i| rows[i].clone()).filter(|r| r.audio) {
                    self.run(act("browser.preview", json!({"path": r.path}), "Preview"));
                }
            }
            TreeCmd::Output(ch) => self.run(act("browser.preview_output", json!({"channel": ch}), "Preview output")),
            TreeCmd::SaveClip(over) => match &self.sel {
                Selection::Clips(v) if v.len() == 1 => match crate::w7::eclip(v[0]) {
                    Some(id) => {
                        let args = if over { json!({"clip": id, "overwrite": true}) } else { json!({"clip": id}) };
                        self.run(act("browser.save_clip", args, if over { "Save clip to library, replacing the file" } else { "Save clip to library" }));
                    }
                    None => self.status = "Not sent: the clip is not the engine's yet".into(),
                },
                _ => self.status = "Not sent: select one clip in the arrangement to save it to the library".into(),
            },
        }
    }
}

fn on_tree_key(s: &mut App, ev: &KeyEvent, _tx: &mut Tx) -> bool {
    let c = match &ev.key {
        Key::Up => TreeCmd::Move(-1),
        Key::Down => TreeCmd::Move(1),
        Key::Right => TreeCmd::In,
        Key::Left => TreeCmd::Out,
        Key::Text(x) if x == " " => TreeCmd::Preview,
        Key::Enter => {
            let Some(p) = s.w16.tree.sel.clone().filter(|p| s.w10.lib.picked.as_ref() == Some(p)) else { return false };
            let args = if ev.mods.shift { json!({"path": p, "as": "sample_track"}) } else { json!({"path": p}) };
            s.run(act("browser.load", args, if ev.mods.shift { "Send to new sample track" } else { "Send to new instrument track" }));
            return true;
        }
        _ => return false,
    };
    s.run(t(c));
    true
}

/// The Tree chip of the Contents bar.
pub fn chip_of(s: &App, th: &Theme) -> El {
    chip(th, "lib-tree".into(), "Tree", "Show the folder as an expandable tree (off: one folder at a time)".into(), s.w16.tree.on, t(TreeCmd::Toggle))
}

/// The folder's listing as a tree.
pub fn view(s: &App, th: &Theme, dir: &str, items: &[Value], title: &str) -> El {
    let rows = rows_of(dir, items, &s.w16.tree.open);
    let sel = s.w16.tree.sel.as_deref().filter(|p| rows.iter().any(|r| r.path == *p)).or(rows.first().map(|r| r.path.as_str())).map(String::from);
    let mut list = col().key("lib-treeview").role("tree").label(format!("Folder tree of {title}")).gap(1.0).w_full().focus_group();
    for (i, r) in rows.iter().enumerate() {
        let on = sel.as_deref() == Some(r.path.as_str());
        let mark = if !r.dir { "" } else if r.open { "v " } else { "> " };
        let name = if r.dir { format!("Folder {}, {}", r.name, if r.open { "open" } else { "closed" }) } else { format!("{}, {}", r.name, r.meta) };
        let mut e = row().key(format!("lt-{i}")).role("treeitem").level(r.depth).focusable(true).focus_selected(on).checked(on).cursor(Cursor::Pointer).label(name).min_h(TARGET).radius(4.0).center_y().on_key(on_tree_key)
            .child(el().w(6.0 + 14.0 * (r.depth - 1) as f32))
            .child(label(format!("{mark}{}{}", r.name, if r.dir { "/" } else { "" }), T_BODY, th.text).truncate().grow(1.0).min_w(0.0));
        if r.dir {
            e = e.expanded(r.open);
        }
        let c = if r.dir { TreeCmd::Fold(r.path.clone()) } else { TreeCmd::Sel(r.path.clone()) };
        list = list.child(on_cmd(if on { e.fill(th.control) } else { e.hover(th.control_hover) }, t(c)));
    }
    let said = if rows.is_empty() { "Nothing here.".to_string() } else { format!("{} row(s){}", rows.len(), if rows.len() >= MAX_ROWS { " (the first 600 shown: close a folder to see further)" } else { "" }) };
    list.child(note(th, said).key("lib-count"))
}

/// The picked sound's waveform (the engine's peaks), or why there is none yet.
pub fn wave(s: &App, th: &Theme, path: &str) -> El {
    let d = s.engine.desk();
    let a = peak_args(path);
    let got = d.and_then(|d| d.get("browser.peaks", &a));
    let words = match (got, d.and_then(|d| d.failure("browser.peaks", &a))) {
        (Some(v), _) => format!("Waveform: {:.2} s, {} channel(s), {} Hz", v["duration_seconds"].as_f64().unwrap_or(0.0), v["channels"], v["sample_rate"]),
        (None, Some(why)) => format!("No waveform: {why}"),
        (None, None) if s.w16.tree.started.contains(path) => "Analysing the file in the background ...".to_string(),
        (None, None) => "Reading the waveform ...".to_string(),
    };
    let mid = WAVE_H / 2.0;
    let mut sh = Shape::new().line([0.0, mid], [WAVE_W, mid], 1.0, LineCap::Butt, th.grid_beat);
    let peaks: Vec<&Value> = got.and_then(|v| v["peaks"].as_array()).into_iter().flatten().collect();
    let n = peaks.len().max(1) as f32;
    for (i, p) in peaks.iter().enumerate() {
        let x = (i as f32 + 0.5) * WAVE_W / n;
        let (lo, hi) = (p["min"].as_f64().unwrap_or(0.0) as f32, p["max"].as_f64().unwrap_or(0.0) as f32);
        sh = sh.line([x, mid - hi.clamp(-1.0, 1.0) * (mid - 2.0)], [x, mid - lo.clamp(-1.0, 1.0) * (mid - 2.0) + 0.5], (WAVE_W / n).max(1.0), LineCap::Butt, th.accent.alpha(0.85));
    }
    col().key("lib-wave").role("img").label(words.clone()).w_full().gap(2.0)
        .child(el().w(WAVE_W).h(WAVE_H).fill(th.bg).border(1.0, th.line).clip_rounded(3.0).child(canvas(sh).absolute(0.0, 0.0).size(WAVE_W, WAVE_H).inert()))
        .child(label(words, T_SMALL, th.text_dim).wrap())
}

/// Where previews play: one chip a mixer channel, the engine's answer lit.
pub fn output(s: &App, th: &Theme) -> El {
    let now = s.engine.desk().and_then(|d| d.get("browser.preview_output", &json!({}))).and_then(|v| v["channel"].as_str()).unwrap_or("").to_string();
    let mut r = row().key("lib-output").role("radiogroup").label("Play previews on").gap(4.0).center_y().flex_wrap().child(label("Play previews on", T_SMALL, th.text_dim));
    let channels = s.engine.mixer_view().map(|m| m.channels.clone()).unwrap_or_default();
    for (id, name) in &channels {
        r = r.child(chip(th, format!("lib-output-{id}"), name, format!("Play previews on {name}"), *id == now, t(TreeCmd::Output(id.clone()))));
    }
    if channels.is_empty() {
        r = r.child(note(th, if now.is_empty() { "reading ...".to_string() } else { now }));
    }
    r
}

/// Save the selected clip to the library.
pub fn save_clip(s: &App, th: &Theme) -> El {
    let one = matches!(&s.sel, Selection::Clips(v) if v.len() == 1);
    let mut c = col().key("lib-save").role("group").label("Save to Library").gap(4.0).w_full().child(crate::ui::section(th, "Save to Library"));
    if !one {
        return c.child(note(th, "Select one clip in the arrangement to save it into your library (Clips folder)."));
    }
    c = c.child(row().gap(4.0).flex_wrap()
        .child(btn(th, "lib-save-clip".into(), "Save Selected Clip", "Save the selected clip into your library's Clips folder (one undo step)".into(), t(TreeCmd::SaveClip(false))))
        .child(btn(th, "lib-save-clip-replace".into(), "Replace", "Save the selected clip, replacing the file of its name".into(), t(TreeCmd::SaveClip(true)))));
    c
}

/// Script lines: `tree.toggle`, `tree.fold PATH`, `tree.sel PATH`, `tree.output CHANNEL`, `tree.save_clip [replace]`.
pub fn parse(id: &str, rest: &str) -> Option<Result<Command, String>> {
    let c = match id {
        "tree.toggle" => TreeCmd::Toggle,
        "tree.fold" => TreeCmd::Fold(rest.to_string()),
        "tree.sel" => TreeCmd::Sel(rest.to_string()),
        "tree.output" => TreeCmd::Output(rest.to_string()),
        "tree.save_clip" => TreeCmd::SaveClip(rest == "replace"),
        _ => return None,
    };
    Some(Ok(t(c)))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_folders_listing_becomes_tree_rows_with_levels_and_only_open_folders_show_their_rows() {
        let items = vec![json!({"path": "/lib/Drums/kick.wav", "name": "kick.wav", "kind": "audio"}), json!({"path": "/lib/Drums/Deep/sub.wav", "name": "sub.wav", "kind": "audio"}), json!({"path": "/lib/tone.mid", "name": "tone.mid", "kind": "midi"})];
        let mut open = BTreeSet::new();
        let names = |r: &[Row]| r.iter().map(|x| format!("{}{}:{}", x.name, if x.dir { "/" } else { "" }, x.depth)).collect::<Vec<_>>();
        assert_eq!(names(&rows_of("/lib/", &items, &open)), ["Drums/:1", "tone.mid:1"]);
        open.insert("/lib/Drums".to_string());
        let r = rows_of("/lib", &items, &open);
        assert_eq!(names(&r), ["Drums/:1", "Deep/:2", "kick.wav:2", "tone.mid:1"]);
        assert!(r[0].open && !r[1].open && r[2].audio && !r[3].audio);
        open.insert("/lib/Drums/Deep".to_string());
        assert_eq!(names(&rows_of("/lib", &items, &open))[2], "sub.wav:3");
        assert_eq!(parse("tree.save_clip", "replace"), Some(Ok(t(TreeCmd::SaveClip(true)))));
        assert!(parse("lib.open", "").is_none());
    }
}
