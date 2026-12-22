//! W13: the Video view, the arranger's video lane (Qt `VideoLane.cpp`) drawn as a strip along the
//! song: each clip of the project's video track a block from its first frame's tick to its end,
//! named by its file with its length, frame rate and size. A drag moves a clip (one
//! `video.set_offset` at the drag's end, to a sixteenth), Left/Right move it a beat (Shift: a bar),
//! Delete removes it (`video.clip_remove`); a typed position moves it; a typed path adds a clip at
//! the play head (`video.clip_add`) or replaces the track (`video.attach`); Detach All. Each clip shows
//! pictures of its video along it (W20: `video.frame`, `previews.rs`).

use rune::{Cursor, Drag, El, Key, Phase, Tx, el, row};
use serde_json::{Value, json};

use crate::arr13::{BEAT, answer, beats, say};
use crate::desk::DeskView;
use crate::desk_ui::{act, btn, column, note, value};
use crate::state::*;
use crate::theme::*;
use crate::ui::{entry, label, on_do};

const W: f32 = 440.0;
const LANE_H: f32 = 54.0;

fn move_to(id: &str, offset: i64) -> crate::command::Command {
    if offset < 0 { say("A video clip cannot start before the song's start") } else { act("video.set_offset", json!({"clip": id, "offset": offset}), "Move Video Clip") }
}

fn on_key(s: &mut App, id: &str, offset: i64, ev: &rune::KeyEvent) -> bool {
    if ev.mods.ctrl || ev.mods.cmd || ev.mods.alt || ev.mods.logo {
        return false;
    }
    let step = if ev.mods.shift { 4 * BEAT } else { BEAT };
    let c = match ev.key {
        Key::Left => move_to(id, offset - step),
        Key::Right => move_to(id, offset + step),
        Key::Delete | Key::Backspace => act("video.clip_remove", json!({"clip": id}), "Remove Video Clip"),
        _ => return false,
    };
    s.run(c);
    true
}

fn on_drag(s: &mut App, id: &str, offset: i64, total: i64, d: &mut Drag, tx: &mut Tx) {
    match d.phase {
        Phase::Up => {
            let dx = s.desk.w13.video_drag.take().map_or(0.0, |w| w.1);
            let delta = ((dx as f64 * total as f64 / W as f64) / 12.0).round() as i64 * 12;
            if !d.cancelled() && delta != 0 {
                s.run(move_to(id, (offset + delta).max(0)));
            }
        }
        _ => s.desk.w13.video_drag = Some((id.to_string(), d.dx)),
    }
    tx.instant();
}

fn file_name(c: &Value) -> String {
    let p = c["path"].as_str().unwrap_or("");
    p.rsplit(['/', '\\']).next().unwrap_or(p).to_string()
}

/// The ticks the lane shows.
fn span(clips: &[Value]) -> i64 {
    clips.iter().filter_map(|c| c["end"].as_i64()).max().unwrap_or(0).max(16 * BEAT) * 5 / 4
}

/// How wide a clip is drawn.
pub fn clip_w(clips: &[Value], c: &Value) -> f32 {
    let ticks = c["end"].as_i64().unwrap_or(0) - c["offset"].as_i64().unwrap_or(0);
    (ticks as f32 * W / span(clips) as f32).max(8.0)
}

fn lane(s: &App, t: &Theme, clips: &[Value]) -> El {
    let total = span(clips);
    let px = |tick: i64| tick as f32 * W / total as f32;
    let mut e = el().key("v13-lane").size(W, LANE_H).fill(t.control).border(1.0, t.line).role("group").label(format!("Video lane: {} clips, {} beats shown", clips.len(), beats(total)));
    for (i, c) in clips.iter().enumerate() {
        let (id, a, b) = (c["id"].as_str().unwrap_or("").to_string(), c["offset"].as_i64().unwrap_or(0), c["end"].as_i64().unwrap_or(0));
        let off = s.desk.w13.video_drag.as_ref().filter(|d| d.0 == id).map_or(0.0, |d| d.1);
        let name = format!("Video clip {}: {}, beats {} to {}, {:.1} s at {} fps, {}x{}{}{}", i + 1, file_name(c), beats(a), beats(b), c["duration"].as_f64().unwrap_or(0.0), c["fps"], c["width"], c["height"],
            if c["has_audio"] == true { ", with sound" } else { "" }, if c["exists"] == false { ", file missing" } else { "" });
        let (ik, id2) = (id.clone(), id.clone());
        e = e.child(el().key(format!("v13-clip-{i}")).absolute(px(a) + off, 3.0).size(clip_w(clips, c), LANE_H - 6.0).radius(3.0).fill(if c["exists"] == false { t.control_hover } else { t.accent }).border(1.0, t.line)
            .role("button").label(name.clone()).help(format!("{name}. Drag or Left/Right move it; Delete removes it")).focusable(true).focus_ring(2.0, 1.0, t.text).cursor(Cursor::Pointer)
            .child(crate::previews::strip(s, c, clip_w(clips, c), LANE_H - 20.0).absolute(0.0, 14.0))
            .child(label(file_name(c), T_SMALL, t.on_accent).truncate().inert())
            .on_key(move |s: &mut App, ev: &rune::KeyEvent, _tx: &mut Tx| on_key(s, &ik, a, ev))
            .on_drag(move |s: &mut App, d: &mut Drag, tx: &mut Tx| on_drag(s, &id2, a, total, d, tx)));
    }
    e
}

fn add(s: &mut App, cmd: &'static str) {
    let p = s.desk.w13.video_path.text.trim().to_string();
    if p.is_empty() {
        return s.status = "Type the video file's path first: nothing was sent".into();
    }
    let at = s.position() / 10;
    s.run(act(cmd, json!({"path": p, "offset": at}), if cmd == "video.attach" { "Attach Video" } else { "Add Video Clip" }));
}

pub fn view(s: &App, t: &Theme, d: &DeskView, r0: El) -> El {
    let v = match answer(d, t, "video.get_state", &json!({}), "v13-wait", "the video track") {
        Ok(v) => v,
        Err(e) => return r0.child(e),
    };
    let clips = v["clips"].as_array().cloned().unwrap_or_default();
    let mut c = column(t, "v13-video", &format!("Video lane ({} clips)", clips.len()), Some(W + 20.0));
    if v["available"] == false {
        c = c.child(note(t, "This engine was built without video support."));
    }
    c = c.child(lane(s, t, &clips));
    let pictures = crate::previews::strip_words(s, &clips, |x| clip_w(&clips, x));
    if !pictures.is_empty() {
        c = c.child(note(t, pictures).key("v13-pictures"));
    }
    for (i, x) in clips.iter().enumerate() {
        let id = x["id"].as_str().unwrap_or("").to_string();
        c = c.child(row().gap(4.0).center_y().role("listitem").label(format!("Video clip {}: {}", i + 1, file_name(x)))
            .child(label(file_name(x), T_SMALL, t.text).grow(1.0).truncate()).child(label("at beat", T_SMALL, t.text_dim))
            .child(value(s, t, format!("v13-offset:{id}"), "Position of the clip's first frame, in beats", beats(x["offset"].as_i64().unwrap_or(0)), beats(x["offset"].as_i64().unwrap_or(0)), 56.0))
            .child(btn(t, format!("v13-rm-{i}"), "Remove", format!("Remove {} from the video track (the file stays)", file_name(x)), act("video.clip_remove", json!({"clip": id}), "Remove Video Clip"))));
    }
    let side = column(t, "v13-add", "Add video", Some(300.0))
        .child(entry(t, "v13-path", "Video file path", 270.0, &s.desk.w13.video_path, |s| &mut s.desk.w13.video_path, |s, _| { add(s, "video.clip_add"); true }))
        .child(row().gap(3.0).flex_wrap()
            .child(on_do(crate::ui::button(t).key("v13-add-clip").label("Add clip at play head").help("Add the file to the video track with its first frame at the play head").child(label("Add at play head", T_SMALL, t.text)), |s: &mut App| add(s, "video.clip_add")))
            .child(on_do(crate::ui::button(t).key("v13-attach").label("Attach, replacing the video track").help("Replace the whole video track with this one file at the play head").child(label("Attach (replace)", T_SMALL, t.text)), |s: &mut App| add(s, "video.attach")))
            .child(btn(t, "v13-detach".into(), "Detach all", "Take every video clip off the project (the files stay)".into(), if clips.is_empty() { say("The project has no video clip") } else { act("video.detach", json!({}), "Detach All Video") })))
        .child(note(t, "Extract audio and render frames are in the Audio panel."));
    r0.child(c).child(side)
}
