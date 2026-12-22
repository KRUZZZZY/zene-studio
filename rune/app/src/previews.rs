//! W20: what the engine describes and this window draws itself.
//!
//! - **Guided tours** (`app.tours`, `app.tour_get`): the engine's steps, each on a card beside the control
//!   of this window it is about ([`target`]); a control this window has elsewhere is shown there, and one
//!   it does not have is named in words. Another client starts one with `app.tour`.
//! - **Thumbnails** along each clip of the video lane (`video.frame`): one question at a time, asked only
//!   while the lane shows, kept by the video file and the place in it, so moving a clip asks nothing.
//! - **The phase scope** of one mixer channel (`meter.scope`), read twenty times a second while it is open;
//!   closing it tells the engine to stop keeping the channel's frames.

use std::collections::HashMap;
use std::time::Duration;

use rune::{Align, El, Image, Key, Shape, Side, Tx, canvas, col, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::DeskCmd;
use crate::desk_ui::btn;
use crate::front::{Answer, Ask, Refusal, Then};
use crate::model::TrackKind;
use crate::state::*;
use crate::theme::*;
use crate::ui::label;

/// The scope is read this often while it is open.
const SCOPE_EVERY: Duration = Duration::from_millis(50);
const SCOPE: f32 = 200.0;
/// A thumbnail's width in the lane, and how wide it is asked for.
pub const THUMB_W: f32 = 64.0;
const THUMB_PX: i64 = 160;

#[derive(Clone, Debug, PartialEq)]
pub enum PvCmd {
    /// The list of tours.
    Tours,
    Tour(String),
    Step(i32),
    TourClose,
    /// The scope on this channel (`None`: the selected strip's, else the master's).
    Scope(Option<String>),
    ScopeClose,
}

/// What an answer is for.
#[derive(Clone, Debug, PartialEq)]
pub enum For {
    Tours,
    Tour,
    /// The channel asked for, and whether the scope opens on it with the answer.
    Scope(String, bool),
    Frame(Thumb),
}

/// One picture: the video file, the clip's length in ticks, which of how many along it.
#[derive(Clone, Debug, PartialEq, Eq, Hash)]
pub struct Thumb {
    path: String,
    ticks: i64,
    nth: u32,
    of: u32,
}

enum Picture {
    Ready(Image),
    /// Why there is none.
    None(String),
}

#[derive(Default)]
struct Tour {
    title: String,
    steps: Vec<Value>,
    at: usize,
}

#[derive(Default)]
pub struct Previews {
    tours: Option<Value>,
    tour: Option<Tour>,
    /// The focus goes to the card's first button once it shows.
    focus: Option<&'static str>,
    scope: Option<Value>,
    scope_channel: Option<String>,
    scope_asked: bool,
    scope_next: f64,
    frames: HashMap<Thumb, Picture>,
    frame_asked: Option<Thumb>,
    connection: u64,
}

fn name_of(s: &App, ch: &str) -> String {
    let strip = s.engine.mixer_view().and_then(|m| m.strips.iter().find(|(_, i)| i.channel.as_deref() == Some(ch)).map(|(t, _)| *t));
    strip.and_then(|t| s.project.track(t)).map_or(ch.to_string(), |t| t.name.clone())
}

fn master(s: &App) -> Option<String> {
    let m = s.engine.mixer_view()?;
    m.strips.iter().find(|(t, _)| s.project.track(**t).is_some_and(|t| t.kind == TrackKind::Master)).and_then(|(_, i)| i.channel.clone())
}

/// The channel a scope opens on: the one named, the open one's, the selected strip's, the master.
pub fn scope_channel(s: &App, named: Option<&str>) -> Option<String> {
    named.map(String::from).or_else(|| s.previews.scope_channel.clone()).or_else(|| crate::desk_ui::selected_channel(s).map(|c| c.1)).or_else(|| master(s))
}

pub fn scope_args(ch: &str) -> Value {
    json!({"channel": ch, "points": 256, "stride": 4})
}

fn ask(s: &mut App, cmd: &str, args: Value, what: For) {
    if let Err(why) = s.engine.front_ask(Ask { reply: None, cmd: cmd.into(), args, then: Then::Preview(what) }) {
        s.status = why;
    }
}

pub fn run(s: &mut App, c: PvCmd) {
    match c {
        PvCmd::Tours => {
            s.previews.tour = None;
            ask(s, "app.tours", json!({}), For::Tours);
        }
        PvCmd::Tour(name) => ask(s, "app.tour_get", json!({"name": name}), For::Tour),
        PvCmd::Step(by) => {
            let Some(t) = &mut s.previews.tour else { return };
            let to = t.at as i32 + by;
            if to >= t.steps.len() as i32 {
                return run(s, PvCmd::TourClose);
            }
            t.at = to.max(0) as usize;
            enter(s);
        }
        PvCmd::TourClose => {
            s.previews.tour = None;
            s.previews.tours = None;
        }
        PvCmd::Scope(ch) => {
            let named = ch.or_else(|| crate::desk_ui::selected_channel(s).map(|c| c.1));
            match scope_channel(s, named.as_deref()) {
                Some(ch) => ask(s, "meter.scope", scope_args(&ch), For::Scope(ch.clone(), true)),
                None => s.status = "There is no mixer channel to look at".into(),
            }
        }
        PvCmd::ScopeClose => {
            if s.previews.scope_channel.take().is_some() {
                s.previews.scope = None;
                ask(s, "meter.scope", json!({}), For::Scope(String::new(), false));
            }
        }
    }
}

/// An answer for this module; what it returns is the answer to the client that asked, if one did.
pub fn answered(s: &mut App, what: For, a: Answer) -> Answer {
    match what {
        For::Tours => {
            s.previews.tours = Some(a?);
            s.previews.focus = Some("tour-start-0");
            Ok(json!({}))
        }
        For::Tour => {
            let v = a?;
            let steps = v["steps"].as_array().cloned().unwrap_or_default();
            if steps.is_empty() {
                return Err(Refusal { kind: "refused".into(), message: "the tour has no steps".into() });
            }
            s.previews.tours = None;
            s.previews.tour = Some(Tour { title: v["title"].as_str().unwrap_or("").into(), steps, at: 0 });
            enter(s);
            Ok(json!({"name": v["name"], "steps": v["count"], "shown": true}))
        }
        For::Scope(ch, open) => {
            s.previews.scope_asked = false;
            match a {
                Ok(v) if open => {
                    s.previews.scope_channel = Some(ch.clone());
                    let r = json!({"channel": ch, "channel_name": name_of(s, &ch), "correlation": v["correlation"], "frames_seen": v["written"], "shown": true});
                    s.previews.scope = Some(v);
                    Ok(r)
                }
                Ok(v) => {
                    // An answer to a scope that was closed or pointed elsewhere since is dropped.
                    if s.previews.scope_channel.as_deref() == Some(ch.as_str()) {
                        s.previews.scope = Some(v.clone());
                    }
                    Ok(v)
                }
                Err(e) => {
                    // The channel went (or the engine did): the scope goes, with the reason.
                    if s.previews.scope_channel.as_deref() == Some(ch.as_str()) {
                        s.previews.scope_channel = None;
                        s.previews.scope = None;
                    }
                    Err(e)
                }
            }
        }
        For::Frame(k) => {
            s.previews.frame_asked = None;
            let p = match a {
                Ok(v) => match v["file"].as_str().filter(|f| !f.is_empty()) {
                    // Read now: the engine keeps only the last few files. Decoded off the frame.
                    Some(f) => match std::fs::read(f) {
                        Ok(b) => s.art.decode(b).map_or(Picture::None("no image decoder in this window".into()), Picture::Ready),
                        Err(e) => Picture::None(format!("the engine's picture could not be read: {e}")),
                    },
                    None => Picture::None("the engine has no picture there".into()),
                },
                Err(e) => Picture::None(e.message),
            };
            s.previews.frames.insert(k, p);
            Ok(json!({}))
        }
    }
}

// ---- the tour --------------------------------------------------------------------------------

/// This window's control for a step: its element, where the card goes, and what it is in words. The
/// panel it is in is shown first.
fn target(s: &App, step: &Value) -> (Option<&'static str>, Side, String) {
    let id = step["target"].as_str().unwrap_or("");
    let routing = |v: &str| s.desk.choice("routing-view").unwrap_or("channel") == v;
    match id {
        "header_play" => (Some("play"), Side::Bottom, "Play, in the transport bar".into()),
        "header_record" => (Some("record"), Side::Bottom, "Record, in the transport bar".into()),
        "newReturnBtn" if routing("channel") && crate::desk_ui::selected_channel(s).is_some() => (Some("send-return"), Side::Top, "New return..., in Routing > Channel".into()),
        "newReturnBtn" => (Some("routing-panel"), Side::Top, "Routing > Channel: New return... shows there once a strip is selected".into()),
        "vcaArea" => (Some("vca-new"), Side::Top, "New group..., in Routing > VCA groups".into()),
        _ => {
            let panel = id.strip_prefix("shellPanel_").or(step["panel"].as_str()).unwrap_or("");
            let side = match panel {
                "browser" => Side::Right,
                "inspector" => Side::Left,
                "arranger" => Side::Bottom,
                _ => Side::Top,
            };
            match crate::front::region_of(panel) {
                Some(k) => (Some(k), side, format!("The {} panel", crate::front::title_of(panel))),
                None => (None, side, format!("'{}' is a control of the Qt window; this window has no counterpart", if id.is_empty() { panel } else { id })),
            }
        }
    }
}

/// Show what the step is about, and say it.
fn enter(s: &mut App) {
    let Some(t) = &s.previews.tour else { return };
    let step = t.steps[t.at].clone();
    let text = |k: &str| step[k].as_str().unwrap_or("").to_string();
    match text("target").as_str() {
        x @ ("newReturnBtn" | "vcaArea") => {
            crate::front::show(s, "routing");
            s.run(Command::Desk(DeskCmd::Choose { slot: "routing-view".into(), value: if x == "vcaArea" { "groups" } else { "channel" }.into() }));
        }
        _ => {
            crate::front::show(s, &text("panel"));
        }
    }
    let said = format!("{}. {}", text("title"), text("text"));
    s.prefs.to_say.push((said, false));
    s.previews.focus = Some("tour-next");
}

/// The step shown: (its number from 1, how many, its element). For tests and `app.tour`'s callers.
pub fn tour_at(s: &App) -> Option<(usize, usize, Option<&'static str>)> {
    let t = s.previews.tour.as_ref()?;
    Some((t.at + 1, t.steps.len(), target(s, &t.steps[t.at]).0))
}

fn cmd(c: PvCmd) -> Command {
    Command::Preview(c)
}

fn card(t: &Theme, key: &str, name: &str, w: f32, close: PvCmd) -> El {
    col().key(key.to_string()).w(w).padding(12.0).gap(8.0).radius(9.0).fill(t.panel).border(1.0, t.line).role("dialog").label(name.to_string()).hit()
        .on_key(move |s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| {
            let esc = ev.key == Key::Escape;
            if esc {
                run(s, close.clone());
            }
            esc
        })
}

fn tour_card(s: &App, t: &Theme) -> Option<El> {
    if let Some(v) = &s.previews.tours {
        let mut c = card(t, "tour-card", "Guided tours", 320.0, PvCmd::TourClose).pin(Some(96.0), Some(24.0), None, None).child(label("Guided tours", T_STRONG, t.text));
        for (i, x) in v["tours"].as_array().into_iter().flatten().enumerate() {
            let title = x["title"].as_str().unwrap_or("").to_string();
            c = c.child(btn(t, format!("tour-start-{i}"), &title, format!("Start the tour {title}, {} steps", x["steps"]), cmd(PvCmd::Tour(x["name"].as_str().unwrap_or("").into()))));
        }
        return Some(c.child(btn(t, "tour-close".into(), "Close", "Close the guided tours".into(), cmd(PvCmd::TourClose))));
    }
    let tour = s.previews.tour.as_ref()?;
    let (step, n) = (&tour.steps[tour.at], tour.steps.len());
    let (key, side, at) = target(s, step);
    let text = |k: &str| step[k].as_str().unwrap_or("").to_string();
    let c = card(t, "tour-card", &format!("Tour {}: step {} of {n}", tour.title, tour.at + 1), 340.0, PvCmd::TourClose);
    let c = match key {
        Some(k) => c.anchored(k, side, Align::Start, 8.0),
        None => c.pin(Some(96.0), Some(24.0), None, None),
    };
    let last = tour.at + 1 == n;
    let mut keys = row().gap(6.0).w_full();
    if tour.at > 0 {
        keys = keys.child(btn(t, "tour-back".into(), "Back", "Back to the step before".into(), cmd(PvCmd::Step(-1))));
    }
    keys = keys.child(btn(t, "tour-next".into(), if last { "Done" } else { "Next" }, if last { "End the tour".into() } else { "Go to the next step".into() }, cmd(PvCmd::Step(1))));
    if !last {
        keys = keys.child(btn(t, "tour-close".into(), "Close", "Close the tour".into(), cmd(PvCmd::TourClose)));
    }
    Some(c.child(label(format!("{} - {} of {n}", tour.title, tour.at + 1), T_SMALL, t.text_dim))
        .child(label(text("title"), T_STRONG, t.text))
        .child(label(text("text"), T_BODY, t.text).wrap().w_full())
        .child(label(format!("Here: {at}"), T_SMALL, t.text_dim).wrap().w_full().key("tour-here"))
        .child(keys))
}

// ---- the phase scope ---------------------------------------------------------------------------

/// A frame's place: mono stands up the middle, the left channel alone leans left, out of phase lies flat.
pub fn place(l: f64, r: f64) -> [f32; 2] {
    let k = std::f64::consts::FRAC_1_SQRT_2;
    let half = SCOPE as f64 / 2.0;
    let x = ((r - l) * k).clamp(-1.0, 1.0);
    let y = ((l + r) * k).clamp(-1.0, 1.0);
    [(half + x * (half - 4.0)) as f32, (half - y * (half - 4.0)) as f32]
}

fn scope_words(v: &Value) -> String {
    let c = v["correlation"].as_f64().unwrap_or(0.0);
    if v["count"].as_i64().unwrap_or(0) == 0 {
        return "No frames yet: the channel is silent, muted or the engine is stopped".into();
    }
    format!("Correlation {c:+.2}: {}", if c > 0.6 { "close to mono" } else if c > 0.1 { "stereo" } else if c > -0.1 { "wide" } else { "out of phase" })
}

fn scope_card(s: &App, t: &Theme) -> Option<El> {
    let ch = s.previews.scope_channel.as_deref()?;
    let none = json!({});
    let v = s.previews.scope.as_ref().unwrap_or(&none);
    let (mid, end) = (SCOPE / 2.0, SCOPE);
    let mut sh = Shape::new().stroke(vec![[mid, 0.0], [mid, end]], 1.0, t.grid_beat).stroke(vec![[0.0, mid], [end, mid]], 1.0, t.grid_beat);
    let pts: Vec<[f32; 2]> = v["points"].as_array().into_iter().flatten().filter_map(|p| Some(place(p[0].as_f64()?, p[1].as_f64()?))).collect();
    if pts.len() > 1 {
        sh = sh.stroke(pts, 1.0, t.accent);
    }
    let words = scope_words(v);
    Some(card(t, "scope-card", &format!("Phase scope of {}", name_of(s, ch)), SCOPE + 24.0, PvCmd::ScopeClose).pin(None, Some(16.0), Some(40.0), None)
        .child(label(format!("Phase scope: {}", name_of(s, ch)), T_STRONG, t.text).truncate())
        .child(canvas(sh).key("scope-picture").size(SCOPE, SCOPE).fill(t.bg).role("img").label(words.clone()))
        .child(label(words, T_SMALL, t.text).wrap().w_full().key("scope-words"))
        .child(row().gap(6.0)
            .child(btn(t, "scope-selected".into(), "Selected strip", "Look at the selected strip's channel".into(), cmd(PvCmd::Scope(None))))
            .child(btn(t, "scope-close".into(), "Close", "Close the phase scope".into(), cmd(PvCmd::ScopeClose)))))
}

/// The tour's card and the scope, over the window.
pub fn layer(mut root: El, s: &App, t: &Theme) -> El {
    for c in [scope_card(s, t), tour_card(s, t)].into_iter().flatten() {
        root = root.child(c);
    }
    root
}

// ---- the video lane ------------------------------------------------------------------------------

/// The pictures of a clip `w` points wide: how many, and each one's name.
fn thumbs(c: &Value, w: f32) -> Vec<Thumb> {
    let of = ((w / THUMB_W).floor() as u32).max(1);
    let ticks = c["end"].as_i64().unwrap_or(0) - c["offset"].as_i64().unwrap_or(0);
    (0..of).map(|nth| Thumb { path: c["path"].as_str().unwrap_or("").into(), ticks, nth, of }).collect()
}

/// A video clip's pictures, side by side from its start.
pub fn strip(s: &App, c: &Value, w: f32, h: f32) -> El {
    let mut e = row().size(w, h).inert();
    for k in thumbs(c, w) {
        if let Some(Picture::Ready(i)) = s.previews.frames.get(&k) {
            e = e.child(rune::el().key(format!("v13-thumb-{}", k.nth)).absolute(k.nth as f32 * w / k.of as f32, 0.0).size(THUMB_W.min(w), h).pixels_fit(i.pixels(), rune::SurfaceFit::Fit));
        }
    }
    e
}

/// What the lane says of its pictures: how many there are, and why one is missing.
pub fn strip_words(s: &App, clips: &[Value], w: impl Fn(&Value) -> f32) -> String {
    let all: Vec<Thumb> = clips.iter().flat_map(|c| thumbs(c, w(c))).collect();
    let ready = all.iter().filter(|k| matches!(s.previews.frames.get(k), Some(Picture::Ready(_)))).count();
    let why = all.iter().find_map(|k| match s.previews.frames.get(k) { Some(Picture::None(w)) => Some(w.clone()), _ => None });
    match why {
        _ if all.is_empty() => String::new(),
        Some(why) => format!("{ready} of {} pictures; missing: {why}", all.len()),
        None => format!("{ready} of {} pictures", all.len()),
    }
}

/// (pictures decoded, pictures wanted) of the project's video lane.
#[cfg(test)]
pub fn lane_done(s: &App) -> Option<(usize, usize)> {
    let v = s.engine.desk()?.get("video.get_state", &json!({}))?;
    let clips = v["clips"].as_array()?;
    let all: Vec<Thumb> = clips.iter().flat_map(|c| thumbs(c, crate::arr13_video::clip_w(clips, c))).collect();
    Some((all.iter().filter(|k| matches!(s.previews.frames.get(k), Some(Picture::Ready(i)) if i.is_ready() && i.error().is_none())).count(), all.len()))
}

/// The next picture the lane is missing: one question at a time, the engine decodes each.
fn want_frame(s: &mut App) {
    if s.previews.frame_asked.is_some() || !crate::arr13::video_shows(s) {
        return;
    }
    let Some(v) = s.engine.desk().and_then(|d| d.get("video.get_state", &json!({}))).filter(|v| v["available"] != false).cloned() else { return };
    let clips = v["clips"].as_array().cloned().unwrap_or_default();
    let next = clips.iter().filter(|c| c["exists"] != false).find_map(|c| {
        let k = thumbs(c, crate::arr13_video::clip_w(&clips, c)).into_iter().find(|k| !s.previews.frames.contains_key(k))?;
        // The middle of the stretch the picture stands for.
        let at = c["offset"].as_i64().unwrap_or(0) + k.ticks * (2 * k.nth as i64 + 1) / (2 * k.of as i64);
        Some((k, at))
    });
    if let Some((k, at)) = next {
        s.previews.frame_asked = Some(k.clone());
        ask(s, "video.frame", json!({"ticks": at, "max_width": THUMB_PX}), For::Frame(k));
    }
}

/// Once a frame. `true`: the view changed.
pub fn poll(s: &mut App, now: f64, tx: &mut Tx) -> bool {
    let Some(connection) = s.engine.front_state().map(|f| f.connection) else { return false };
    if s.previews.connection != connection {
        // What was asked over the old connection is not coming.
        s.previews.connection = connection;
        (s.previews.scope_asked, s.previews.frame_asked) = (false, None);
    }
    want_frame(s);
    if let Some(ch) = s.previews.scope_channel.clone() {
        if !s.previews.scope_asked && now >= s.previews.scope_next {
            s.previews.scope_asked = true;
            s.previews.scope_next = now + SCOPE_EVERY.as_secs_f64();
            ask(s, "meter.scope", scope_args(&ch), For::Scope(ch.clone(), false));
        }
        tx.wake_after(SCOPE_EVERY);
    }
    match s.previews.focus.take() {
        Some(k) => {
            tx.focus(k, true);
            true
        }
        None => false,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_frame_stands_leans_and_lies_as_the_engine_describes_it() {
        let mid = SCOPE / 2.0;
        let mono = place(0.5, 0.5);
        assert!((mono[0] - mid).abs() < 0.01 && mono[1] < mid, "mono stands up the middle: {mono:?}");
        let flat = place(0.5, -0.5);
        assert!((flat[1] - mid).abs() < 0.01 && flat[0] < mid, "out of phase lies flat: {flat:?}");
        assert!(place(0.5, 0.0)[0] < mid && place(0.0, 0.5)[0] > mid, "the left channel alone leans left");
        for (l, r) in [(4.0, 4.0), (-4.0, 4.0), (0.0, -9.0)] {
            assert!(place(l, r).iter().all(|v| (0.0..=SCOPE).contains(v)), "a frame over full scale stays in the picture");
        }
    }

    #[test]
    fn a_clips_pictures_are_named_by_its_file_so_moving_it_asks_for_none() {
        let c = |off: i64| json!({"path": "/v/a.mp4", "offset": off, "end": off + 192});
        assert_eq!(thumbs(&c(0), 200.0), thumbs(&c(960), 200.0));
        assert_eq!(thumbs(&c(0), 200.0).len(), 3);
        assert_eq!(thumbs(&c(0), 10.0).len(), 1, "a narrow clip has one");
    }
}
