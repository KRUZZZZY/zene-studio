//! W17: the Devices panel's "Track" view: a track's own window (Qt `InstrumentTrackWindow.cpp`,
//! `SampleTrackWindow.cpp`) for the selected instrument or sample track, or for one of the Pattern
//! Editor's tracks opened from its view. Opened from the Track menu and the palette
//! (`track.window`), the icon in a track's header, and Open in the Pattern view.
//!
//! The first column is the track's (`track_ui::track_col`: name, mute, solo, channel, delay, file and
//! preset). The rest is built from `track.param_list` and knows no parameter: a dotted name belongs to
//! the page of its first part and, on it, to the group of its middle parts (`env.vol.lfo.speed`: page
//! `env`, group `vol.lfo`); undotted names are the Main page. So the pages are those this engine
//! publishes, and one that is not published is not drawn. The window's Effects page is the Chain view
//! and its Plugin page the Synth view.
//!
//! An instrument track has the Qt window's test keyboard: a press sounds a key while it is held
//! (`note.audition_start` / `_stop`: no edit, no undo step), with the keys outside first..last note
//! drawn dim and the base note marked, as the engine reports them. One Tab stop: arrows choose the
//! key, Page Up / Down the octave, Space or Enter sounds it for half a second.

use rune::{Drag, El, Phase, Tx, el, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::{DeskCmd, DeskView};
use crate::desk_ui::{btn, chip, column, note};
use crate::knobs::{Owner, Row, group, rows};
use crate::model::TrackKind;
use crate::state::*;
use crate::theme::*;
use crate::ui::label;

/// Keys drawn by the test keyboard (two octaves and a note).
const KEYS: i64 = 25;
const WHITE_W: f32 = 18.0;
const KEYS_H: f32 = 56.0;

pub struct WinUi {
    /// A Pattern Editor track shown instead of the selected track: (engine id, the selection when it was opened).
    pub pattern: Option<(String, Option<crate::model::TrackId>)>,
    /// The lowest key drawn, the chosen key, and the key held down.
    low: i64,
    key: i64,
    held: Option<(String, i64)>,
}

impl Default for WinUi {
    fn default() -> Self {
        WinUi { pattern: None, low: 48, key: 60, held: None }
    }
}

/// The track shown: its engine id and name, whether it is an instrument track, whether the Pattern Editor's.
pub struct Shown {
    pub id: String,
    pub name: String,
    pub instrument: bool,
    pub pattern: bool,
}

pub fn shown(s: &App) -> Option<Shown> {
    // A Pattern Editor track stays shown until another track is selected.
    if let Some((id, _)) = s.desk.win.pattern.as_ref().filter(|p| p.1 == s.focus_track()) {
        let row = pattern_row(s, id);
        let of = |k: &str| row.as_ref().and_then(|r| r[k].as_str().map(String::from));
        return Some(Shown { id: id.clone(), name: of("name").unwrap_or_else(|| id.clone()), instrument: of("type").as_deref() == Some("instrument"), pattern: true });
    }
    crate::track_ui::track(s).map(|(_, id, name, instrument)| Shown { id, name, instrument, pattern: false })
}

fn pattern_row(s: &App, id: &str) -> Option<Value> {
    let v = s.engine.desk()?.get("pattern.get_state", &json!({}))?;
    v["tracks"].as_array()?.iter().find(|r| r["track"] == id).cloned()
}

pub fn wants(s: &App) -> Vec<(String, Value)> {
    let Some(w) = shown(s) else { return Vec::new() };
    let mut v = vec![("track.param_list".to_string(), json!({"track": w.id})), ("controller.surface_state".to_string(), json!({}))];
    if w.pattern {
        v.push(("pattern.get_state".into(), json!({})));
        v.extend(crate::pattern_devices::wants(s, &w.id));
        v.extend(crate::card_more::wants(s));
    } else {
        v.extend(crate::track_ui::wants(s));
    }
    v
}

/// The page and the group on it of a parameter's name.
fn place(param: &str) -> (&str, &str) {
    match (param.split_once('.'), param.rsplit_once('.')) {
        (Some((page, _)), Some((head, _))) => (page, head[page.len()..].trim_start_matches('.')),
        _ => ("", ""),
    }
}

/// A page or group name in words: the engine's short names spelt out, any other as it is.
fn words(name: &str) -> String {
    let w: Vec<String> = name.split('.').map(|p| match p {
        "" => "Main".into(),
        "env" => "Envelopes and LFOs".into(),
        "vol" => "Volume".into(),
        "cut" => "Cutoff".into(),
        "res" => "Resonance".into(),
        "lfo" => "LFO".into(),
        "arp" => "Arpeggio".into(),
        "chord" => "Chord stacking".into(),
        "midi" => "MIDI".into(),
        "in" => "Input".into(),
        "out" => "Output".into(),
        p => { let mut c = p.chars(); c.next().map(|f| f.to_uppercase().collect::<String>() + c.as_str()).unwrap_or_default().replace('_', " ") }
    }).collect();
    w.join(" ")
}

/// A knob's name with its page and group, for a list of them all ("Volume LFO: LFO attack").
pub fn full_name(r: &Row) -> String {
    match place(&r.param) {
        ("", _) => r.name.clone(),
        (page, "") => format!("{}: {}", words(page), r.name),
        (_, group) => format!("{}: {}", words(group), r.name),
    }
}

/// A page's groups, each with its rows.
type Groups = Vec<(String, Vec<Row>)>;

/// The rows as pages of groups, each in the engine's order, Main first.
pub fn pages(rs: &[Row]) -> Vec<(String, Groups)> {
    let mut out: Vec<(String, Groups)> = Vec::new();
    for r in rs {
        let (p, g) = place(&r.param);
        let i = out.iter().position(|x| x.0 == p).unwrap_or_else(|| { out.push((p.into(), Vec::new())); out.len() - 1 });
        let gs = &mut out[i].1;
        match gs.iter_mut().find(|x| x.0 == g) {
            Some(x) => x.1.push(r.clone()),
            None => gs.push((g.into(), vec![r.clone()])),
        }
    }
    out.sort_by_key(|p| !p.0.is_empty());
    out
}

fn pattern_col(t: &Theme, w: &Shown, r: Option<&Value>, s: &App) -> El {
    let c = column(t, "win-pattern", &format!("Pattern Editor track: {}", w.name), Some(290.0));
    match r {
        Some(r) => c.child(crate::arr13_pattern::name_mute_solo(s, t, "win", r)),
        None => c.child(note(t, "The Pattern Editor has no such track any more.")),
    }
}

pub fn view(s: &App, t: &Theme, d: &DeskView) -> El {
    let r0 = row().grow(1.0).min_w(0.0).h_full().gap(1.0).scroll_x();
    let Some(w) = shown(s) else {
        return r0.child(column(t, "win-none", "Track window", None).child(note(t, "Select an instrument or sample track: its volume, panning, pitch and its other knobs show here.")));
    };
    let args = json!({"track": w.id});
    let first = if w.pattern { Some(pattern_col(t, &w, pattern_row(s, &w.id).as_ref(), s)) } else { crate::track_ui::track_col(s, t, d) };
    let main = rune::col().key("win").role("group").label(format!("Window of {}", w.name)).grow(1.0).min_w(420.0).h_full().min_h(0.0).padding(8.0).gap(6.0).fill(t.panel).scroll(rune::ScrollSpec { stick_bottom: false });
    let Some(v) = d.get("track.param_list", &args) else {
        return r0.children(first).child(main.child(note(t, d.failure("track.param_list", &args).map_or("Reading the track's knobs...".to_string(), |e| format!("The engine: {e}")))));
    };
    let rs = rows(v);
    let ps = pages(&rs);
    let cur = s.desk.choice("win-page").filter(|c| ps.iter().any(|p| p.0 == *c)).unwrap_or("").to_string();
    let mut tabs = row().w_full().gap(3.0).flex_wrap().key("win-pages").role("radiogroup").label("Page");
    for (p, _) in &ps {
        let title = words(p);
        tabs = tabs.child(chip(t, format!("win-page-{}", if p.is_empty() { "main" } else { p }), &title, format!("Page {title}"), *p == cur, Command::Desk(DeskCmd::Choose { slot: "win-page".into(), value: p.clone() })));
    }
    if !w.pattern {
        tabs = tabs.child(btn(t, "win-effects".into(), "Effects...", format!("{}'s effects as device cards (Chain view)", w.name), Command::Desk(DeskCmd::View("chain"))));
        if w.instrument {
            tabs = tabs.child(btn(t, "win-plugin".into(), "Plugin...", format!("{}'s instrument as knobs and switches (Synth view)", w.name), Command::Desk(DeskCmd::View("synth"))));
        }
    }
    tabs = tabs.child(btn(t, "win-controllers".into(), "Controllers...", format!("Let a song controller move a knob of {} (Control view)", w.name), Command::Desk(DeskCmd::View("control"))))
        .child(crate::learn::toggle(s, t, "win-learn".into()));
    let owner = Owner::Track(w.id.clone(), w.name.clone());
    let mut body = row().w_full().gap(8.0).flex_wrap().items_start();
    for (g, rs) in ps.iter().filter(|p| p.0 == cur).flat_map(|p| p.1.iter()) {
        let title = words(if g.is_empty() { &cur } else { g });
        body = body.child(rune::col().key(format!("win-group-{}-{g}", cur)).role("group").label(title.clone()).w(if rs.len() > 6 { 360.0 } else { 272.0 }).padding(6.0).gap(4.0).radius(6.0).border(1.0, t.line)
            .child(crate::ui::section(t, &title)).child(group(s, t, &owner, rs)));
    }
    if ps.is_empty() {
        body = body.child(note(t, "The engine publishes no knob of this track's own."));
    }
    let mut main = main.child(tabs).children(crate::learn::on(s).then(|| crate::learn::bar(t, d))).child(body);
    if w.pattern {
        main = main.child(crate::pattern_devices::devices(s, t, d, &w.id, &w.name, w.instrument));
    }
    if w.instrument {
        main = if w.pattern { main.child(note(t, "No test keyboard: the engine auditions notes on the song's own tracks only.")) } else { main.child(keyboard(s, t, &w, &rs)) };
        // The pages of the Qt window this engine does not publish: said, not drawn.
        let missing: Vec<String> = ["env", "filter", "chord", "arp", "midi", "tuning"].iter().filter(|p| !ps.iter().any(|x| x.0 == **p)).map(|p| words(p)).collect();
        if !missing.is_empty() {
            main = main.child(note(t, format!("This engine publishes no {} page of an instrument track: not shown.", missing.join(", "))));
        }
    }
    // An effect being inserted into this Pattern Editor track: the Chain view's list.
    let pick = s.desk.choice("insert").filter(|x| w.pattern && x.split(';').next() == Some(w.id.as_str())).map(|at| crate::cards_ui::picker(s, t, at));
    r0.children(first).child(main).children(pick)
}

// ---- the test keyboard ------------------------------------------------------------------------

fn black(k: i64) -> bool {
    matches!(k.rem_euclid(12), 1 | 3 | 6 | 8 | 10)
}

/// White keys below `k` from `low`.
fn whites(low: i64, k: i64) -> i64 {
    (low..k).filter(|k| !black(*k)).count() as i64
}

fn key_x(low: i64, k: i64) -> f32 {
    whites(low, k) as f32 * WHITE_W - if black(k) { WHITE_W * 0.3 } else { 0.0 }
}

/// The key under a point of the drawn keyboard.
fn key_at(low: i64, x: f32, y: f32) -> Option<i64> {
    let on = |k: &i64| { let x0 = key_x(low, *k); let w = if black(*k) { WHITE_W * 0.6 } else { WHITE_W }; (x0..x0 + w).contains(&x) };
    (low..low + KEYS).filter(|k| black(*k) && y < KEYS_H * 0.6).find(on).or_else(|| (low..low + KEYS).filter(|k| !black(*k)).find(on))
}

fn keyboard(s: &App, t: &Theme, w: &Shown, rs: &[Row]) -> El {
    let val = |p: &str, d: i64| rs.iter().find(|r| r.param == p).map_or(d, |r| r.value as i64);
    let (first, last, base) = (val("firstkey", 0), val("lastkey", 127), val("basenote", -1));
    let (low, cur) = (s.desk.win.low, s.desk.win.key);
    let held = s.desk.win.held.as_ref().filter(|h| h.0 == w.id).map(|h| h.1);
    let width = whites(low, low + KEYS) as f32 * WHITE_W;
    let name = crate::rack_ui::note_name;
    let mut k = el().key("win-keys").size(width, KEYS_H).role("slider").label(format!("Test keyboard of {}", w.name)).a11y_value(name(cur)).range_value(cur as f64, 0.0, 127.0).range_step(1.0)
        .focusable(true).focus_ring(2.0, 1.0, t.accent)
        .help(format!("Hold a key to hear it through {} (plays notes {} to {}). Arrows choose the key, Page Up and Page Down the octave, Space sounds it", w.name, name(first), name(last)));
    for (is_black, x) in (low..low + KEYS).map(|k| (black(k), k)).filter(|k| !k.0).chain((low..low + KEYS).map(|k| (black(k), k)).filter(|k| k.0)) {
        let c = if held == Some(x) { t.accent } else if is_black { t.bg } else { t.text };
        let mut e = el().absolute(key_x(low, x), 0.0).size(if is_black { WHITE_W * 0.6 } else { WHITE_W - 1.0 }, if is_black { KEYS_H * 0.6 } else { KEYS_H }).radius(2.0).fill(if (first..=last).contains(&x) { c } else { c.alpha(0.35) }).border(1.0, t.line).inert();
        if x == base {
            e = e.child(el().absolute(3.0, if is_black { KEYS_H * 0.6 - 8.0 } else { KEYS_H - 9.0 }).size(5.0, 5.0).radius(2.5).fill(t.solo));
        }
        if x == cur {
            e = e.outline(2.0, -2.0, t.accent);
        }
        k = k.child(e);
    }
    let (id1, id2) = (w.id.clone(), w.id.clone());
    let k = k.on_step(|s: &mut App, n: i32, _tx: &mut Tx| {
        // Page Up / Down come as ten steps: an octave here.
        let n = if n.abs() >= 10 { n.signum() * 12 } else { n };
        let u = &mut s.desk.win;
        u.key = (u.key + i64::from(n)).clamp(0, 127);
        while u.key < u.low { u.low -= 12; }
        while u.key >= u.low + KEYS { u.low += 12; }
        u.low = u.low.max(0);
        s.status = format!("{}: Space sounds it", crate::rack_ui::note_name(s.desk.win.key));
    })
    .on_key(move |s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| {
        if ev.key != rune::Key::Enter && !matches!(&ev.key, rune::Key::Text(c) if c == " ") { return false; }
        let key = s.desk.win.key;
        s.window_key(&id1, Some(key), true);
        true
    })
    .on_drag(move |s: &mut App, g: &mut Drag, tx: &mut Tx| {
        match g.phase {
            Phase::Up => s.window_key(&id2, None, false),
            _ => {
                let at = key_at(s.desk.win.low, g.x, g.y);
                if let Some(k) = at.filter(|k| s.desk.win.held.as_ref().map(|h| h.1) != Some(*k)) {
                    s.desk.win.key = k;
                    s.window_key(&id2, Some(k), false);
                }
            }
        }
        tx.instant();
    });
    let octave = |s: &mut App, by: i64| { let u = &mut s.desk.win; u.low = (u.low + by).clamp(0, 96); u.key = u.key.clamp(u.low, u.low + KEYS - 1); };
    row().gap(4.0).center_y().key("win-keyboard").role("group").label("Test keyboard")
        .child(crate::ui::on_do(crate::ui::button(t).key("win-oct-down").label("Keyboard an octave down").child(label("<", T_SMALL, t.text)), move |s| octave(s, -12)))
        .child(k)
        .child(crate::ui::on_do(crate::ui::button(t).key("win-oct-up").label("Keyboard an octave up").child(label(">", T_SMALL, t.text)), move |s| octave(s, 12)))
        .child(label(format!("{} to {}", name(low), name(low + KEYS - 1)), T_SMALL, t.text_faint))
}

impl App {
    /// Show the track window: a Pattern Editor track's, or the selected track's.
    pub fn open_track_window(&mut self, pattern: Option<String>) {
        if pattern.is_none() && crate::track_ui::track(self).is_none() {
            self.status = "Select an instrument or sample track first: its window shows its own knobs".into();
        }
        self.desk.win.pattern = pattern.map(|id| (id, self.focus_track()));
        self.run(Command::Desk(DeskCmd::View("track")));
    }

    /// Press `key` on the window's keyboard (the one held is released), or release it. `brief`: for half a second.
    fn window_key(&mut self, track: &str, key: Option<i64>, brief: bool) {
        let mut ask = |cmd: &'static str, args: Value| self.engine.tool(crate::tools::ToolAsk::Do { cmd, args, refresh: vec![] }).map(|_| ());
        let mut done = Ok(());
        if let Some((t, k)) = self.desk.win.held.take() {
            done = ask("note.audition_stop", json!({"track": t, "key": k}));
        }
        if let Some(k) = key {
            let mut a = json!({"track": track, "key": k});
            if brief { a["duration_ms"] = json!(500); }
            done = done.and(ask("note.audition_start", a));
            if done.is_ok() && !brief { self.desk.win.held = Some((track.to_string(), k)); }
        }
        match (done, key) {
            (Err(e), _) => self.status = format!("The key was not sent: {e}"),
            (Ok(()), Some(k)) => self.status = format!("Asked the engine to sound {} (its audio device; a silent device plays nothing)", crate::rack_ui::note_name(k)),
            _ => {}
        }
    }
}

/// The header's way in: the track's icon as a button, for a track that has a window.
pub fn header_icon(t: &Theme, id: crate::model::TrackId, kind: TrackKind, name: &str, icon: El) -> El {
    if !matches!(kind, TrackKind::Instrument | TrackKind::Audio) {
        return icon;
    }
    crate::ui::on_do(row().center().key(format!("track-win-{id}")).size(TARGET, TARGET).radius(4.0).hover(t.control_hover).cursor(rune::Cursor::Pointer).role("button").focusable(true)
        .label(format!("Open the window of {name}")).help("The track's window: its own volume, panning, pitch and other knobs").child(icon),
        move |s| { s.run(Command::SelectTrack(id)); s.run(Command::Desk(DeskCmd::TrackWindow(None))); })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rows_become_pages_by_their_dotted_names_and_the_keyboard_finds_its_keys() {
        let ps = ["vol", "env.vol.attack", "env.vol.lfo.speed", "env.cut.attack", "filter.cutoff", "midi.in.channel", "pan", "brand_new.x"].map(|p| json!({"param": p, "type": "float", "value": 0}));
        let v = json!({"params": ps});
        let p = pages(&rows(&v));
        let shape: Vec<(String, Vec<(String, usize)>)> = p.iter().map(|x| (x.0.clone(), x.1.iter().map(|g| (g.0.clone(), g.1.len())).collect())).collect();
        let g = |v: &[(&str, usize)]| v.iter().map(|x| (x.0.to_string(), x.1)).collect::<Vec<_>>();
        assert_eq!(shape, vec![("".into(), g(&[("", 2)])), ("env".into(), g(&[("vol", 1), ("vol.lfo", 1), ("cut", 1)])), ("filter".into(), g(&[("", 1)])), ("midi".into(), g(&[("in", 1)])), ("brand_new".into(), g(&[("", 1)]))]);
        assert_eq!((words("env"), words("vol.lfo"), words("brand_new")), ("Envelopes and LFOs".into(), "Volume LFO".into(), "Brand new".into()));
        for k in 48..48 + KEYS {
            assert_eq!(key_at(48, key_x(48, k) + 2.0, if black(k) { 5.0 } else { KEYS_H - 4.0 }), Some(k), "key {k}");
        }
        assert_eq!(key_at(48, -3.0, 5.0), None);
    }
}
