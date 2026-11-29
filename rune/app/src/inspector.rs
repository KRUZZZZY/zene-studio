//! The inspector: always the current selection, with fields that edit it. Every field goes
//! through the same undoable command as the equivalent drag.

use rune::{Cursor, El, Tx, col, el, icon, row, text_input};

use crate::command::Command;
use crate::icons;
use crate::model::*;
use crate::state::*;
use crate::theme::*;
use crate::ui::{button, entry, hint, icon_button, label, on_cmd, section, stepper, toggle};

pub const INSPECTOR_W: f32 = 248.0;

fn field(t: &Theme, name: &str, value: impl Into<String>) -> El {
    row().center_y().gap(4.0).h(22.0).child(label(name, T_LABEL, t.text_dim).w(62.0)).child(label(value, T_LABEL, t.text).truncate().grow(1.0).min_w(0.0))
}

fn name_field(s: &App, t: &Theme) -> El {
    let input = text_input(&s.name_edit, T_BODY).key("inspector-name").single_line().grow(1.0).color(t.text)
        .caret(t.accent, t.accent.alpha(0.3)).label("Name")
        .on_edit(|s: &mut App| &mut s.name_edit)
        .on_submit(|s: &mut App, tx: &mut Tx| {
            let name = s.name_edit.text.clone();
            s.run(Command::Rename(name));
            tx.blur();
        })
        .on_input_key(|s: &mut App, ev: &rune::KeyEvent, tx: &mut Tx| {
            if ev.key == rune::Key::Escape {
                s.sync_name_edit(true);
                tx.blur();
                return true;
            }
            false
        });
    row().center_y().gap(4.0).h(28.0)
        .child(label("Name", T_LABEL, t.text_dim).w(62.0))
        .child(row().center_y().grow(1.0).min_w(0.0).h(26.0).px(7.0).radius(4.0).fill(t.bg).border(1.0, t.line).focus_within_ring(2.0, 0.0, t.accent).child(input))
}

fn check(t: &Theme, name: &str, on: bool, color: rune::Color, c: Command, key: &str) -> El {
    on_cmd(toggle(t, on, color).key(key).grow(1.0).label(name)
        .child(icon(if on { &icons::CHECK } else { &icons::MINUS }, 12.0).color(if on { t.on_accent } else { t.text_faint }))
        .child(label(format!("{name}: {}", if on { "on" } else { "off" }), T_LABEL, if on { t.on_accent } else { t.text_dim })), c)
}

fn head(t: &Theme, ic: &'static rune::Icon, kind: &str, color: Option<rune::Color>) -> El {
    let mut r = row().center_y().gap(7.0);
    if let Some(c) = color {
        r = r.child(el().size(10.0, 10.0).radius(2.0).fill(c));
    }
    r.child(icon(ic, 14.0).color(t.text_dim)).child(label(kind, T_STRONG, t.text))
}

pub fn view(s: &App, t: &Theme) -> El {
    let mut p = col().key("inspector").role("region").label("Inspector").w(INSPECTOR_W).h_full().min_h(0.0).padding(10.0).gap(8.0).fill(t.panel).border_sides([0.0, 0.0, 0.0, 1.0], t.line).clip_rounded(0.0)
        // It scrolls: a strip's device chains and their parameters (Q050-511, Q050-515) can be taller
        // than the window, and nothing in it may be out of reach.
        .scroll(rune::ScrollSpec { stick_bottom: false })
        .child(section(t, "Inspector"));
    let grid = s.snap.ticks();
    match &s.sel {
        Selection::Clips(v) if v.len() == 1 => {
            let Some(c) = s.project.clip(v[0]) else { return p };
            let tr = s.project.track(c.track);
            let id = c.id;
            // The steppers land on the grid exactly as a keyboard nudge does (`App::grid_step`); the
            // typed start is taken as typed (a typed value is never snapped behind the user's back).
            let (prev, next) = (s.grid_step(c.start, -1), s.grid_step(c.start, 1));
            let (shorter, longer) = ((s.grid_step(c.end(), -1) - c.start).max(grid), s.grid_step(c.end(), 1) - c.start);
            let lane_b = |ic: &'static rune::Icon, what: &str, k: &str, dir: i32| on_cmd(icon_button(t, ic, what).key(k).w(TARGET).h(TARGET), Command::MoveClipLane(dir));
            p = p.child(head(t, if c.is_midi() { &icons::PIANO } else { &icons::AUDIO_LINES }, if c.is_midi() { "MIDI clip" } else { "Audio clip" }, tr.map(|x| t.track(x.color))))
                .child(name_field(s, t))
                .child(hint(row().center_y().gap(4.0).h(TARGET + 2.0)
                    .child(label("Track", T_LABEL, t.text_dim).w(62.0))
                    .child(label(tr.map_or("", |x| x.name.as_str()), T_LABEL, t.text).truncate().grow(1.0).min_w(0.0))
                    .child(lane_b(&icons::ARROW_UP, "Move to the track above of the same type (Shift+Up)", "clip-lane-up", -1))
                    .child(lane_b(&icons::ARROW_DOWN, "Move to the track below of the same type (Shift+Down)", "clip-lane-down", 1)), s, "The track the clip is on. The arrows move it to the nearest track of its type"))
                .child(hint(row().center_y().gap(4.0).h(TARGET + 2.0)
                    .child(label("Start at", T_LABEL, t.text_dim).w(62.0))
                    .child(entry(t, "clip-start", "Clip start, bar.beat.tick", 110.0, &s.clip_start_edit, |s| &mut s.clip_start_edit, submit_clip_start)), s, "Type where the clip starts (bar, bar.beat or bar.beat.tick) and press Enter"))
                .child(hint(stepper(t, "Start", bar_beat(c.start), Command::MoveClip { id, start: prev, track: c.track }, Command::MoveClip { id, start: next, track: c.track }), s, "Where the clip starts. The buttons move it to the previous or next grid line, as Left and Right do"))
                .child(hint(stepper(t, "Length", length_text(c.len), Command::ResizeClip { id, len: shorter }, Command::ResizeClip { id, len: longer }), s, "How long the clip is. The buttons move its end to the previous or next grid line"))
                .child(hint(stepper(t, "Gain", format!("{} dB", db_text(c.gain_db)), Command::SetClipGain(id, c.gain_db - 1.0), Command::SetClipGain(id, c.gain_db + 1.0)), s, "Clip gain, applied before the track fader. The overview and the simulated meter follow it"))
                .child(row().child(check(t, "Muted", c.muted, t.mute, Command::ToggleClipMute, "clip-mute")));
            if c.is_midi() {
                p = p.child(field(t, "Notes", format!("{}", c.notes().len())))
                    .child(on_cmd(button(t).key("open-piano-roll").border(1.0, t.line).child(icon(&icons::PIANO, 13.0).color(t.text)).child(label("Edit notes in Piano Roll", T_LABEL, t.text)), Command::OpenPianoRoll(id)));
            } else {
                p = p.child(field(t, "Source", s.engine.clip_source(id).unwrap_or_else(|| if s.engine.link_status().is_some() { "Held in the project (no file)".into() } else { "Synthesised demo overview".into() })));
            }
            p = p.child(note_section(s, t));
            p = p.child(el().grow(1.0)).child(row().gap(6.0)
                .child(on_cmd(button(t).grow(1.0).child(icon(&icons::COPY, 13.0).color(t.text)).child(label("Duplicate", T_LABEL, t.text)), Command::DuplicateSelection))
                .child(on_cmd(button(t).grow(1.0).child(icon(&icons::TRASH, 13.0).color(t.text)).child(label("Delete", T_LABEL, t.text)), Command::DeleteSelection)));
        }
        Selection::Clips(v) => {
            let clips: Vec<&Clip> = v.iter().filter_map(|id| s.project.clip(*id)).collect();
            let muted = clips.iter().all(|c| c.muted);
            let mixed = !muted && clips.iter().any(|c| c.muted);
            let kinds = (clips.iter().filter(|c| c.is_midi()).count(), clips.iter().filter(|c| !c.is_midi()).count());
            let what = match kinds { (0, n) => format!("{n} audio clips"), (n, 0) => format!("{n} MIDI clips"), (m, a) => format!("{m} MIDI and {a} audio clips") };
            p = p.child(head(t, &icons::LAYERS, &format!("{} clips selected", v.len()), None))
                .child(field(t, "Kinds", what))
                .child(field(t, "Muted", if mixed { "mixed".to_string() } else if muted { "all".into() } else { "none".into() }))
                .child(label("Drag any of them to move all (each keeps its offset). Arrow keys nudge by one grid step. One Undo undoes the whole move.", T_LABEL, t.text_dim).wrap())
                .child(row().child(check(t, "Muted", muted, t.mute, Command::ToggleClipMute, "clip-mute")))
                .child(row().gap(6.0)
                    .child(on_cmd(button(t).grow(1.0).child(label("Duplicate", T_LABEL, t.text)), Command::DuplicateSelection))
                    .child(on_cmd(button(t).grow(1.0).child(label("Delete", T_LABEL, t.text)), Command::DeleteSelection)));
        }
        Selection::Track(id) => {
            let Some(tr) = s.project.track(*id) else { return p };
            let id = tr.id;
            let kind = match tr.kind {
                TrackKind::Audio => "Audio track",
                TrackKind::Instrument => "Instrument track",
                TrackKind::Bus => "Bus",
                TrackKind::Master => "Master",
                TrackKind::Pattern => "Pattern track (shown read-only)",
                TrackKind::Automation => "Automation track (shown read-only)",
                TrackKind::Other => "Track of a type this UI cannot edit yet",
            };
            let out = tr.output.and_then(|b| s.project.track(b)).map_or("Master", |b| b.name.as_str());
            p = p.child(head(t, &icons::SLIDERS_VERTICAL, kind, Some(t.track(tr.color)))).child(name_field(s, t));
            if tr.kind == TrackKind::Instrument {
                p = p.child(field(t, "Sound", format!("{} (label only)", tr.source)));
            }
            if tr.strip {
                p = p
                    .child(hint(stepper(t, "Volume", crate::mixer::fader_text(tr.volume_db), Command::SetVolume(id, (tr.volume_db - 1.0).max(-60.0)), Command::SetVolume(id, (tr.volume_db + 1.0).min(6.0))), s, "Track volume. The same value as the mixer fader"))
                    .child(hint(row().center_y().gap(4.0).h(TARGET + 2.0)
                        .child(label("Type dB", T_LABEL, t.text_dim).w(62.0))
                        .child(entry(t, "volume-entry", &format!("{} volume in dB", tr.name), 80.0, &s.vol_edit, |s| &mut s.vol_edit, submit_volume))
                        .child(on_cmd(button(t).key("volume-reset").label(format!("Reset {} volume to 0 dB", tr.name)).child(label("0 dB", T_SMALL, t.text)), Command::SetVolume(id, 0.0))), s, "Type the volume in dB (-60..+6, -inf for silence) and press Enter. A value outside the range is refused, not clamped"))
                    .child(hint(stepper(t, "Pan", pan_text(tr.pan), Command::SetPan(id, (tr.pan - 0.1).max(-1.0)), Command::SetPan(id, (tr.pan + 0.1).min(1.0))), s, "Stereo position, from 100L to 100R"))
                    .child(hint(row().center_y().gap(4.0).h(TARGET + 2.0)
                        .child(label("Type pan", T_LABEL, t.text_dim).w(62.0))
                        .child(entry(t, "pan-entry", &format!("{} pan, C, 30L or 30R", tr.name), 80.0, &s.pan_edit, |s| &mut s.pan_edit, submit_pan))
                        .child(on_cmd(button(t).key("pan-reset").label(format!("Centre {} pan", tr.name)).child(label("C", T_SMALL, t.text)), Command::SetPan(id, 0.0))), s, "Type the pan (C, 30L, 30R or -100..100) and press Enter"));
            } else if tr.kind.is_editable_lane() {
                p = p.child(field(t, "Mixer", format!("no channel of its own (feeds {out})")));
                if s.engine.mixer_view().is_some() {
                    p = p.child(hint(on_cmd(button(t).key("own-channel").border(1.0, t.line).label(format!("Give {} a mixer channel of its own", tr.name)).child(icon(&icons::SLIDERS_VERTICAL, 13.0).color(t.text)).child(label("Give it its own channel", T_LABEL, t.text)), Command::OwnChannel(id)), s, "Adds a mixer channel and routes this track into it, so it gets a fader, pan, meter and inserts. Two engine steps, undone by one Undo"));
                }
            }
            if let Some(info) = s.engine.mixer_view().and_then(|m| m.strip(id)).cloned() {
                if tr.kind.is_editable_lane() {
                    let feeds = info.feeds.as_ref().map_or("?".to_string(), |f| f.1.clone());
                    p = p.child(hint(stepper(t, "Feeds", feeds, Command::RouteTrackStep(id, -1), Command::RouteTrackStep(id, 1)), s, "The mixer channel this track feeds. The buttons pick the previous or next channel (the master included). One undo step"));
                }
                if !info.sends.is_empty() {
                    let list = info.sends.iter().map(|x| format!("{} {:.0}%{}", x.to, x.amount * 100.0, if x.pre_fader { " pre" } else { "" })).collect::<Vec<_>>().join(", ");
                    p = p.child(field(t, "Sends to", list));
                }
                if tr.kind == TrackKind::Bus {
                    p = p.child(on_cmd(button(t).key("remove-channel").border(1.0, t.line).label(format!("Remove the channel {}", tr.name)).child(icon(&icons::TRASH, 13.0).color(t.text)).child(label("Remove this channel", T_LABEL, t.text)), Command::RemoveChannel(id)));
                }
            }
            p = p
                .child(row().gap(6.0).child(check(t, "Mute", tr.mute, t.mute, Command::SetMute(id, !tr.mute), "track-mute")).child(check(t, "Solo", tr.solo, t.solo, Command::SetSolo(id, !tr.solo), "track-solo")));
            if s.engine.mixer_view().and_then(|m| m.strip(id)).is_some_and(|i| i.by_solo) {
                p = p.child(label("Silenced now by another track's solo (its own mute is off)", T_SMALL, t.solo).wrap().key("by-solo-note"));
            }
            if tr.kind != TrackKind::Master {
                p = p.child(row().center_y().gap(4.0).h(22.0).child(label("Output", T_LABEL, t.text_dim).w(62.0)).child(icon(&icons::ARROW_RIGHT, 12.0).color(t.text_faint)).child(label(out, T_LABEL, t.text)));
            }
            let mut sw = row().gap(5.0).flex_wrap();
            for i in 0..8 {
                let on = tr.color == i;
                let mut b = row().key(format!("color-{i}")).size(TARGET, TARGET).radius(5.0).center().fill(t.track(i)).role("radio").checked(on).focusable(true).cursor(Cursor::Pointer)
                    .label(TRACK_COLOR_NAMES[i]).help(TRACK_COLOR_NAMES[i]);
                if on {
                    b = b.outline(2.0, 1.0, t.select).child(icon(&icons::CHECK, 13.0).color(t.on_accent_for(t.track(i))));
                }
                sw = sw.child(on_cmd(b, Command::SetTrackColor(id, i)));
            }
            p = p.child(row().center_y().justify_between().child(label("Colour", T_LABEL, t.text_dim)).child(label(TRACK_COLOR_NAMES[tr.color % 8], T_LABEL, t.text))).child(sw);
            let clips = s.project.clips.iter().filter(|c| c.track == id).count();
            if matches!(tr.kind, TrackKind::Audio | TrackKind::Instrument) {
                p = p.child(field(t, "Clips", format!("{clips}")));
            }
            p = p.child(el().h(1.0).my(2.0).fill(t.line)).child(crate::fx_panel::chains(s, t, id));
        }
        Selection::None => {
            p = p.child(head(t, &icons::FILE_MUSIC, "Project", None))
                .child(field(t, "Name", s.project.name.clone()))
                .child(hint(stepper(t, "Tempo", format!("{} bpm", s.engine.tempo_rule().text(s.project.tempo)), Command::NudgeTempo(-1.0), Command::NudgeTempo(1.0)), s, if s.engine.tempo_rule().whole { "Project tempo, whole BPM (the engine stores whole BPM only). Type it in the transport bar" } else { "Project tempo. Type it in the transport bar" }))
                .child(loop_section(s, t))
                .child(field(t, "Length", length_text(s.project.length)))
                .child(field(t, "Tracks", format!("{}", s.project.lanes().count())))
                .child(field(t, "Clips", format!("{}", s.project.clips.len())))
                .child(note_section(s, t))
                .child(el().h(4.0))
                .child(label("Select a clip or a track to see and edit its properties here.", T_LABEL, t.text_dim).wrap());
        }
    }
    p
}

/// The loop: on/off, and its start and end typed (bar.beat.tick) or stepped a bar at a time.
fn loop_section(s: &App, t: &Theme) -> El {
    let Some(l) = s.project.loop_region else {
        return label(crate::command::NO_LOOP, T_LABEL, t.text_dim).wrap();
    };
    let edge = |name: &str, key: &str, edit: &rune::TextEdit, field: fn(&mut App) -> &mut rune::TextEdit, submit: fn(&mut App, String) -> bool, dec: Command, inc: Command| {
        let b = |ic: &'static rune::Icon, what: String, k: String, c: Command| on_cmd(icon_button(t, ic, &what).key(k).w(TARGET).h(TARGET), c);
        row().center_y().gap(4.0).h(TARGET + 2.0)
            .child(label(name, T_LABEL, t.text_dim).w(62.0))
            .child(b(&icons::MINUS, format!("Loop {} one bar earlier", name.to_lowercase()), format!("{key}-down"), dec))
            .child(entry(t, key, &format!("Loop {}, bar.beat.tick", name.to_lowercase()), 86.0, edit, field, submit))
            .child(b(&icons::PLUS, format!("Loop {} one bar later", name.to_lowercase()), format!("{key}-up"), inc))
    };
    col().gap(4.0)
        .child(row().child(check(t, "Loop", l.enabled, t.accent, Command::ToggleLoop, "inspector-loop")))
        .child(hint(edge("Start", "loop-start", &s.loop_start_edit, |s| &mut s.loop_start_edit, submit_loop_start, Command::SetLoop { start: (l.start - BAR).max(0), end: l.end }, Command::SetLoop { start: l.start + BAR, end: l.end }), s, "Where the loop starts. Type bar, bar.beat or bar.beat.tick and press Enter"))
        .child(hint(edge("End", "loop-end", &s.loop_end_edit, |s| &mut s.loop_end_edit, submit_loop_end, Command::SetLoop { start: l.start, end: l.end - BAR }, Command::SetLoop { start: l.start, end: l.end + BAR }), s, "Where the loop ends (the loop plays up to this point). Type bar, bar.beat or bar.beat.tick and press Enter"))
}

fn submit_loop(s: &mut App, text: String, start: bool) -> bool {
    let Some(l) = s.project.loop_region else { return false };
    match parse_position(&text) {
        Ok(t) => {
            let (a, b) = if start { (t, l.end) } else { (l.start, t) };
            if b <= a {
                s.status = format!("The loop was not changed: its end ({}) must be after its start ({})", bar_beat(b), bar_beat(a));
                return false;
            }
            s.run(Command::SetLoop { start: a, end: b });
            true
        }
        Err(e) => {
            s.status = e;
            false
        }
    }
}

fn submit_volume(s: &mut App, text: String) -> bool {
    let Selection::Track(id) = s.sel else { return false };
    match crate::mixer::parse_db(&text) {
        Ok(db) => {
            s.run(Command::SetVolume(id, db));
            true
        }
        Err(e) => {
            s.status = e;
            false
        }
    }
}

fn submit_pan(s: &mut App, text: String) -> bool {
    let Selection::Track(id) = s.sel else { return false };
    match crate::mixer::parse_pan(&text) {
        Ok(v) => {
            s.run(Command::SetPan(id, v));
            true
        }
        Err(e) => {
            s.status = e;
            false
        }
    }
}

fn submit_clip_start(s: &mut App, text: String) -> bool {
    let Some(c) = s.sel.clips().first().and_then(|id| s.project.clip(*id)).cloned() else { return false };
    match parse_position(&text) {
        Ok(t) => {
            s.run(Command::MoveClip { id: c.id, start: t, track: c.track });
            true
        }
        Err(e) => {
            s.status = e;
            false
        }
    }
}

fn submit_loop_start(s: &mut App, text: String) -> bool {
    submit_loop(s, text, true)
}

fn submit_loop_end(s: &mut App, text: String) -> bool {
    submit_loop(s, text, false)
}

/// The piano roll's selection: one note's exact values (typed, or stepped as the keys step them),
/// or a multi-selection's common values with mixed ones marked as mixed (Q050-510).
fn note_section(s: &App, t: &Theme) -> El {
    let mut e = col().gap(6.0);
    if !s.notes_active() {
        return e;
    }
    let Some((_, cstart, _)) = s.pr_geometry() else { return e };
    e = e.child(el().h(1.0).my(2.0).fill(t.line));
    let picked = s.selected_notes();
    // The steppers' boxes: the lead note's value (the one that snaps), or "mixed".
    let same = |f: &dyn Fn(&Note) -> i64| picked.iter().all(|n| f(n) == f(&picked[0]));
    let shown = |f: &dyn Fn(&Note) -> i64, txt: &dyn Fn(i64) -> String| if picked.is_empty() { String::new() } else if same(f) { txt(f(&picked[0])) } else { "mixed".into() };
    let vals = [
        shown(&|n| n.pitch as i64, &|p| pitch_name(p as u8)),
        shown(&|n| cstart + n.start, &bar_beat),
        shown(&|n| cstart + n.start + n.len, &bar_beat),
        shown(&|n| n.vel as i64, &|v| v.to_string()),
    ];
    let steps = |e: El| {
        e.child(hint(stepper(t, "Pitch", vals[0].clone(), Command::Transpose(-1), Command::Transpose(1)), s, "A semitone down or up (Down, Up; Shift for an octave)"))
            .child(hint(stepper(t, "Time", vals[1].clone(), Command::NudgeSelection(-1), Command::NudgeSelection(1)), s, "To the previous or next grid line (Left, Right; Shift for 1/48 beat)"))
            .child(hint(stepper(t, "End", vals[2].clone(), Command::ResizeSelection(-1), Command::ResizeSelection(1)), s, "The end to the previous or next grid line ([, ])"))
            .child(hint(stepper(t, "Vel", vals[3].clone(), Command::NudgeVelocity(-5), Command::NudgeVelocity(5)), s, "Velocity 5 softer or harder (1 to 127)"))
    };
    match picked.as_slice() {
        [] => {
            e = e.child(head(t, &icons::KEYBOARD_MUSIC, "No note selected", None))
                .child(label("Click a note, Tab to one and press Enter, or press N to add one at the playhead.", T_LABEL, t.text_dim).wrap());
        }
        [n] => {
            let typed = |name: &str, key: &str, what: &str, edit: &rune::TextEdit, field: fn(&mut App) -> &mut rune::TextEdit, submit: fn(&mut App, String) -> bool| {
                row().center_y().gap(4.0).h(TARGET + 2.0).child(label(name, T_LABEL, t.text_dim).w(62.0)).child(entry(t, key, what, 150.0, edit, field, submit))
            };
            e = e.child(head(t, &icons::KEYBOARD_MUSIC, &format!("Note {}", pitch_name(n.pitch)), None))
                .child(hint(typed("Pitch", "note-pitch", "Note pitch, a name such as C4 or a MIDI number", &s.note_pitch_edit, |s| &mut s.note_pitch_edit, submit_note_pitch), s, "Type a pitch (C4, F#3, 60) and press Enter"))
                .child(hint(typed("Start", "note-start", "Note start, bar.beat.tick", &s.note_start_edit, |s| &mut s.note_start_edit, submit_note_start), s, "Type where the note starts in the song (bar.beat.tick) and press Enter; it must be inside the clip"))
                .child(hint(typed("Length", "note-length", "Note length: 1/16, beats or bars", &s.note_len_edit, |s| &mut s.note_len_edit, submit_note_len), s, "Type a length (1/16, 1/8, 0.5 beats, 1 bar) and press Enter"))
                .child(hint(typed("Velocity", "note-velocity", "Note velocity, 1 to 127", &s.note_vel_edit, |s| &mut s.note_vel_edit, submit_note_vel), s, "Type how hard the note is played (1 to 127) and press Enter"));
            e = steps(e);
        }
        many => {
            let range = |v: Vec<i64>, f: &dyn Fn(i64) -> String| {
                let (lo, hi) = (v.iter().min().copied().unwrap_or(0), v.iter().max().copied().unwrap_or(0));
                if lo == hi { f(lo) } else { format!("mixed ({} to {})", f(lo), f(hi)) }
            };
            e = e.child(head(t, &icons::KEYBOARD_MUSIC, &format!("{} notes selected", many.len()), None))
                .child(field(t, "Pitch", range(many.iter().map(|n| n.pitch as i64).collect(), &|p| pitch_name(p as u8))))
                .child(field(t, "Start", range(many.iter().map(|n| cstart + n.start).collect(), &bar_beat)))
                .child(field(t, "Length", range(many.iter().map(|n| n.len).collect(), &length_text)))
                .child(field(t, "Velocity", range(many.iter().map(|n| n.vel as i64).collect(), &|v| v.to_string())));
            e = steps(e);
        }
    }
    e = e.child(row().gap(6.0)
        .child(on_cmd(button(t).key("note-quantize").grow(1.0).child(label("Quantise", T_LABEL, t.text)), Command::Quantize))
        .child(on_cmd(button(t).key("note-duplicate").grow(1.0).child(label("Duplicate", T_LABEL, t.text)), Command::DuplicateSelection))
        .child(on_cmd(button(t).key("note-delete").grow(1.0).child(label("Delete", T_LABEL, t.text)), Command::DeleteSelection)));
    // W4: note properties, the lane under the notes and the note tools.
    e.child(crate::note_tools::section_view(s, t))
}

fn one_note(s: &App) -> Option<NoteId> {
    match s.sel_notes[..] {
        [id] => Some(id),
        _ => None,
    }
}

/// Run a typed note value through `parse`; a refusal keeps the text and says why.
fn submit_note<T>(s: &mut App, text: &str, parse: impl Fn(&str) -> Result<T, String>, edit: impl Fn(NoteId, T) -> Command) -> bool {
    let Some(id) = one_note(s) else { return false };
    match parse(text) {
        Ok(v) => {
            s.run(edit(id, v));
            true
        }
        Err(e) => {
            s.status = e;
            false
        }
    }
}

fn submit_note_pitch(s: &mut App, text: String) -> bool {
    submit_note(s, &text, crate::roll_edit::parse_pitch, |note, p| Command::EditNote { note, start: None, len: None, pitch: Some(p), vel: None })
}

fn submit_note_start(s: &mut App, text: String) -> bool {
    submit_note(s, &text, parse_position, |note, t| Command::EditNote { note, start: Some(t), len: None, pitch: None, vel: None })
}

fn submit_note_len(s: &mut App, text: String) -> bool {
    submit_note(s, &text, crate::roll_edit::parse_length, |note, l| Command::EditNote { note, start: None, len: Some(l), pitch: None, vel: None })
}

fn submit_note_vel(s: &mut App, text: String) -> bool {
    let parse = |t: &str| match t.trim().parse::<i64>() {
        Ok(v) if (1..=127).contains(&v) => Ok(v as u8),
        Ok(v) => Err(format!("Velocity {v} was not applied: velocity is 1 to 127")),
        Err(_) => Err(format!("\"{}\" is not a velocity: type a whole number 1 to 127", t.trim())),
    };
    submit_note(s, &text, parse, |note, v| Command::EditNote { note, start: None, len: None, pitch: None, vel: Some(v) })
}
