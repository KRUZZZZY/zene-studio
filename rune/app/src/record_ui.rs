//! Recording in the UI (Q050-514): the Record button in the transport bar, the arm button on an
//! audio track's header, and the dock's Record panel: the input device and what it captures, each
//! audio track's arm, monitoring, input level and backup file, the pass in progress, the takes it
//! made and the interrupted recordings the engine found. Every state shown is the engine's
//! (`record_model::RecordView`); state is written out, never left to colour alone.

use rune::{El, col, el, row};

use crate::command::Command;
use crate::model::*;
use crate::record_model::*;
use crate::state::*;
use crate::theme::*;
use crate::ui::{button, label, letter_toggle, on_cmd, section, toggle};

impl App {
    /// Carry out a recording operation (the one path for the button, the key, the panel and scripts).
    pub fn record_op(&mut self, op: RecordOp) {
        if let RecordOp::Record { .. } = op {
            // R or the button while recording: stop. The engine lands the take as it stops.
            if self.engine.recording().is_some_and(|r| r.recording()) {
                self.run(Command::Stop);
                self.status = "Stopping: the take lands in its clip when the engine has stopped".into();
                return;
            }
        }
        let op = match op {
            RecordOp::Record { .. } => RecordOp::Record { at: self.position() },
            o => o,
        };
        match self.engine.record_op(&self.project, &op) {
            Ok(msg) => {
                match op {
                    // The pass's clips, their arming and the fit: one step, undone whole.
                    RecordOp::Record { .. } => self.record_engine_step("Record Take"),
                    RecordOp::Keep(_) => self.record_engine_step("Keep Take as File"),
                    _ => {}
                }
                self.status = msg;
            }
            Err(e) => self.status = e,
        }
    }
}

/// The transport bar's Record button (engine only: the demo records nothing). Compact while idle
/// (a red dot, named "Record"); while a pass runs it says REC, and its name says what it does.
pub fn record_button(s: &App, t: &Theme) -> Option<El> {
    let rv = s.engine.recording()?;
    let (text, on) = match rv.phase {
        Phase::Recording { .. } => ("Recording", true),
        Phase::Preparing { .. } => ("Starting to record", true),
        Phase::Landing => ("Reading the takes", true),
        Phase::Idle => ("Record", false),
    };
    let help = match rv.phase {
        Phase::Recording { .. } => "Recording: press to stop (R, Space or Stop). The take lands in its clip when the engine stops".to_string(),
        _ if rv.armed.is_empty() => "Record (R): arm an audio track first (R on its header, or the Record panel)".to_string(),
        _ => match rv.input.as_ref().map(|i| i.verdict()) {
            Some(v) if !v.records() => format!("Record (R) is refused: {}", v.sentence()),
            _ => format!("Record (R) on {} armed track(s) from the play head", rv.armed.len()),
        },
    };
    let dot = el().size(10.0, 10.0).radius(5.0).fill(if on { t.on_accent } else { t.mute });
    let b = toggle(t, on, t.mute).key("record").h(30.0).label(text).help(help.clone()).description(help).child(dot);
    let b = if on { b.w(64.0).child(label("REC", T_LABEL, t.on_accent)) } else { b.w(32.0).px(0.0) };
    Some(on_cmd(b, Command::Record(RecordOp::Record { at: 0 })))
}

/// The arm button on an audio track's header (engine only; the demo records nothing).
pub fn arm_toggle(s: &App, t: &Theme, tr: &Track) -> Option<El> {
    let rv = s.engine.recording()?;
    if tr.kind != TrackKind::Audio {
        return None;
    }
    let armed = rv.armed_track(tr.id).is_some();
    let name = if armed { format!("Disarm {} (armed for recording)", tr.name) } else { format!("Arm {} for recording", tr.name) };
    Some(on_cmd(letter_toggle(t, "R", armed, t.mute, &name).label(name.clone()).description("").key(format!("arm-{}", tr.id)), Command::Record(RecordOp::Arm { track: tr.id, on: !armed })))
}

/// The dock tab's side line.
pub fn side_text(s: &App) -> String {
    match s.engine.recording() {
        None => NO_RECORDING.into(),
        Some(r) => match r.phase {
            Phase::Recording { at } => format!("RECORDING from {} on {} track(s)", engine_bar_beat(at), r.armed.len()),
            Phase::Preparing { .. } => "Starting a recording ...".into(),
            Phase::Landing => "Reading the takes ...".into(),
            Phase::Idle => format!("{} armed, {} take(s) this session{}", r.armed.len(), r.takes.len(), if r.offers.is_empty() { String::new() } else { format!(", {} interrupted recording(s) on disk", r.offers.len()) }),
        },
    }
}

/// The dock's Record panel.
pub fn view(s: &App, t: &Theme) -> El {
    let body = row().key("record-panel").role("region").label("Recording").grow(1.0).min_h(0.0).w_full().gap(1.0).fill(t.line);
    let Some(rv) = s.engine.recording() else {
        return body.child(col().grow(1.0).h_full().padding(14.0).fill(t.panel).child(label(NO_RECORDING, T_BODY, t.text_dim).wrap()));
    };
    let clips: Vec<Option<i64>> = rv.takes.iter().map(|tk| s.project.clip(tk.ui_clip).map(|c| c.len)).collect();
    let ver = (rv.version, s.project.tracks.iter().map(crate::timeline::track_hash).fold(0u64, |a, h| a.wrapping_mul(31).wrapping_add(h)), s.theme, clips);
    // Rebuilt only when the engine's recording state, the tracks or the theme changed.
    body.child(rune::memo("record-columns".to_string(), ver, || row().grow(1.0).min_w(0.0).h_full().gap(1.0)
        .child(tracks_column(s, rv, t)).child(input_column(rv, t)).child(takes_column(s, rv, t))))
}

fn column(t: &Theme, key: &str, title: &str, w: Option<f32>) -> El {
    let c = col().key(key.to_string()).h_full().min_h(0.0).padding(10.0).gap(6.0).fill(t.panel).scroll(rune::ScrollSpec { stick_bottom: false }).child(section(t, title));
    match w {
        Some(w) => c.w(w),
        None => c.grow(1.0).min_w(0.0),
    }
}

fn input_column(rv: &RecordView, t: &Theme) -> El {
    let mut c = column(t, "record-input", "Input", Some(250.0));
    let Some(i) = &rv.input else {
        return c.child(label("Reading the engine's audio device ...", T_SMALL, t.text_faint));
    };
    let v = i.verdict();
    let (tag, color) = match &v {
        Verdict::Real(_) => ("INPUT OPEN", t.accent),
        Verdict::Fixture(_) => ("TEST FIXTURE", t.solo),
        Verdict::Nothing(_) => ("NO INPUT", t.mute),
    };
    c = c.child(row().center_y().gap(6.0)
            .child(label(format!("Device: {}", i.device), T_LABEL, t.text).truncate().grow(1.0).min_w(0.0).key("record-device"))
            .child(row().px(5.0).h(16.0).center().radius(3.0).border(1.0, color).child(label(tag, T_SMALL, color)).key("record-verdict-tag")))
        .child(label(v.sentence(), T_SMALL, t.text_dim).wrap().key("record-verdict").label(v.sentence().to_string()));
    if i.fallback && !i.failure.is_empty() {
        c = c.child(label(format!("{} did not start: {}", i.requested, i.failure), T_SMALL, t.mute).wrap());
    }
    let capture = if i.capture_open { format!("Capture open: {} ch at {} Hz", i.capture_channels, i.capture_rate) } else { "Capture: no device open".to_string() };
    let latency = if i.latency_frames > 0 { format!("; takes shifted back {} frames (round trip)", i.latency_frames) } else { String::new() };
    c = c.child(label(format!("{capture}. A take records {}{latency}.", i.pair_label()), T_SMALL, t.text_dim).wrap());
    if let Some(sec) = rv.remaining_s {
        c = c.child(label(format!("Disk space for {} of recording", fmt_remaining(sec)), T_SMALL, t.text_dim).key("record-remaining"));
    }
    // The device for the next start (the engine never switches a running one).
    c = c.child(label("Device at the next engine start:", T_SMALL, t.text_faint));
    let mut chips = row().gap(4.0).flex_wrap();
    for b in &i.backends {
        let next = rv.next_device.as_deref().unwrap_or(i.configured.as_str()) == b;
        let short = b.split(" (").next().unwrap_or(b).to_string();
        let name = format!("Use {b} from the next engine start");
        chips = chips.child(on_cmd(toggle(t, next, t.control).h(20.0).label(name.clone()).help(name).key(format!("record-dev-{}", short.to_lowercase().replace(' ', "-"))).child(label(short, T_SMALL, if next { t.text } else { t.text_dim })), Command::Record(RecordOp::Device(b.clone()))));
    }
    c = c.child(chips);
    if let Some(d) = &rv.next_device {
        c = c.child(label(format!("{d} applies from the engine's next start; Restart Engine reopens the last saved file."), T_SMALL, t.solo).wrap().key("record-next-device"));
    }
    let (l, r) = rv.next_pair.unwrap_or(i.pair);
    let n = i.recordable_channels.max(2);
    let pair = |dl: i64| ((l + dl).rem_euclid(n - 1), (l + dl).rem_euclid(n - 1) + 1);
    c.child(row().center_y().gap(4.0)
        .child(label(format!("Input pair {}/{}", l + 1, r + 1), T_SMALL, t.text_dim).grow(1.0))
        .child(on_cmd(button(t).h(20.0).key("record-pair-prev").label("Previous input pair (next start)").child(label("<", T_SMALL, t.text)), Command::Record(RecordOp::Pair(pair(-1).0, pair(-1).1))))
        .child(on_cmd(button(t).h(20.0).key("record-pair-next").label("Next input pair (next start)").child(label(">", T_SMALL, t.text)), Command::Record(RecordOp::Pair(pair(1).0, pair(1).1)))))
}

fn tracks_column(s: &App, rv: &RecordView, t: &Theme) -> El {
    let mut c = column(t, "record-tracks", "Audio tracks", None);
    c = c.child(phase_line(rv, t));
    let audio: Vec<&Track> = s.project.tracks.iter().filter(|x| x.kind == TrackKind::Audio).collect();
    if audio.is_empty() {
        return c.child(label("No audio track: an audio track is what records. Add an audio file from the browser to make one.", T_SMALL, t.text_faint).wrap());
    }
    for tr in audio {
        c = c.child(track_row(s, rv, t, tr));
    }
    c
}

fn phase_line(rv: &RecordView, t: &Theme) -> El {
    let (text, color) = match rv.phase {
        Phase::Recording { at } => (format!("RECORDING from {}: R, Space or Stop ends it", engine_bar_beat(at)), t.mute),
        Phase::Preparing { .. } => ("Starting: making and arming the take clips ...".into(), t.solo),
        Phase::Landing => ("Stopped: reading the takes from the engine ...".into(), t.solo),
        Phase::Idle if rv.armed.is_empty() => ("Nothing armed: press R on an audio track to arm it".into(), t.text_faint),
        Phase::Idle => (format!("{} armed. Record (R) starts a take at the play head", rv.armed.len()), t.text_dim),
    };
    label(text.clone(), T_LABEL, color).key("record-phase").label(text).role("status")
}

fn track_row(s: &App, rv: &RecordView, t: &Theme, tr: &Track) -> El {
    let id = tr.id;
    let armed = rv.armed_track(id);
    let eng = format!("trk-{id}");
    let mon = rv.monitor(&eng);
    let arm_name = if armed.is_some() { format!("Disarm {}", tr.name) } else { format!("Arm {} for recording", tr.name) };
    let arm = on_cmd(toggle(t, armed.is_some(), t.mute).h(22.0).w(74.0).key(format!("record-arm-{id}")).label(arm_name)
        .child(label(if armed.is_some() { "Armed" } else { "Arm" }, T_LABEL, if armed.is_some() { t.on_accent } else { t.text_dim })), Command::Record(RecordOp::Arm { track: id, on: armed.is_none() }));
    let mut monitors = row().gap(2.0).role("radiogroup").label(format!("{} monitoring", tr.name));
    for m in Monitor::ALL {
        let on = mon == Some(m);
        let name = format!("Monitor {}: {} ({})", tr.name, m.label(), m.sentence());
        monitors = monitors.child(on_cmd(toggle(t, on, t.accent).h(20.0).px(6.0).role("radio").label(name.clone()).help(name).key(format!("record-mon-{}-{id}", m.wire()))
            .child(label(m.label(), T_SMALL, if on { t.on_accent } else { t.text_dim })), Command::Record(RecordOp::Monitor { track: id, mode: m })));
    }
    let mon_text = mon.map_or("monitoring unknown".to_string(), |m| format!("monitor {}: {}", m.label(), m.sentence()));
    let mut r = col().gap(3.0).py(4.0).border_sides([0.0, 0.0, 1.0, 0.0], t.line).key(format!("record-row-{id}")).role("group").label(format!("{} recording", tr.name))
        .child(row().center_y().gap(6.0)
            .child(label(tr.name.clone(), T_STRONG, t.text).truncate().grow(1.0).min_w(0.0))
            .child(arm))
        .child(row().center_y().gap(6.0).child(label("Monitor", T_SMALL, t.text_faint)).child(monitors))
        .child(label(mon_text, T_SMALL, t.text_faint).truncate());
    if let Some(a) = armed {
        let level = if a.level_db <= -119.0 { "no signal".to_string() } else { format!("{:.1} dBFS{}", a.level_db, if a.clipped { ", CLIPPED" } else { "" }) };
        let frac = ((a.level_db + 60.0) / 60.0).clamp(0.0, 1.0);
        let meter = el().w(120.0).h(8.0).radius(2.0).fill(t.bg).border(1.0, t.line).role("meter").label(format!("{} input level", tr.name)).a11y_value(level.clone())
            .child(el().absolute(0.0, 0.0).h(8.0).w(120.0 * frac).fill(if a.clipped { t.meter_hot } else { t.meter }));
        let backup = std::path::Path::new(&a.file).file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
        let secs = a.frames as f64 / rv.input.as_ref().map(|i| i.capture_rate).filter(|r| *r > 0).unwrap_or(44_100) as f64;
        let mut line = format!("In {} -> backup {backup} ({} written)", a.input_channel + 1, fmt_secs(secs));
        if a.write_errors > 0 {
            line.push_str(&format!(", {} WRITE ERRORS", a.write_errors));
        }
        r = r.child(row().center_y().gap(6.0).child(meter).child(label(level, T_NUM_SMALL, t.text_dim).key(format!("record-level-{id}"))))
            .child(label(line, T_SMALL, if a.write_errors > 0 { t.mute } else { t.text_faint }).truncate().help(a.file.clone()).key(format!("record-backup-{id}")));
    }
    let _ = s;
    r
}

fn takes_column(s: &App, rv: &RecordView, t: &Theme) -> El {
    // Interrupted recordings first: they are the ones that can still be lost by being overlooked.
    let title = if rv.offers.is_empty() { "Takes" } else { "Interrupted recordings" };
    let mut c = column(t, "record-takes", title, Some(270.0));
    if !rv.offers.is_empty() {
        c = c.child(label("Captures that did not stop cleanly (the engine or the machine stopped mid-take). Place puts one on a new track; Keep file only stops the offer. The file is never deleted.", T_SMALL, t.text_faint).wrap());
        for (i, o) in rv.offers.iter().enumerate() {
            c = c.child(col().gap(3.0).py(3.0).border_sides([0.0, 0.0, 1.0, 0.0], t.line).key(format!("record-offer-{i}")).role("group").label(o.summary())
                .child(label(o.summary(), T_SMALL, t.text).wrap())
                .child(row().gap(6.0)
                    .child(on_cmd(button(t).h(22.0).key(format!("record-place-{i}")).label(format!("Place {} on a new track", o.take)).child(label("Place on new track", T_SMALL, t.text)), Command::Record(RecordOp::Place(o.take.clone()))))
                    .child(on_cmd(button(t).h(22.0).key(format!("record-dismiss-{i}")).label(format!("Keep {} on disk and stop offering it", o.take)).child(label("Keep file only", T_SMALL, t.text)), Command::Record(RecordOp::Dismiss(o.take.clone()))))));
        }
        c = c.child(section(t, "Takes").mt(6.0));
    }
    if rv.takes.is_empty() {
        c = c.child(label("No take recorded in this session.", T_SMALL, t.text_faint));
    }
    for (i, tk) in rv.takes.iter().enumerate().rev() {
        let color = match tk.state {
            TakeState::Landed => t.text,
            TakeState::Silent | TakeState::Empty => t.solo,
            TakeState::Gone(_) => t.mute,
        };
        let mut detail = match &tk.file {
            Some(f) => format!("kept as {f}"),
            None => format!("clip {} (in the project)", tk.clip),
        };
        if let Some((a, b)) = tk.fitted {
            detail.push_str(&format!(", fitted from {a} to {b} ticks"));
        }
        if let Some(b) = &tk.backup {
            detail.push_str(&format!("; backup {b}"));
        }
        let mut e = col().gap(2.0).py(3.0).border_sides([0.0, 0.0, 1.0, 0.0], t.line).key(format!("record-take-{i}")).role("listitem").label(tk.summary())
            .child(label(tk.summary(), T_SMALL, color).wrap())
            .child(label(detail.clone(), T_SMALL, t.text_faint).truncate().help(detail));
        // The clip as the engine has it now (an undo, a redo or an edit may have changed it).
        let len = s.project.clip(tk.ui_clip).map(|c| c.len * 48 / TPB);
        let hidden = len.and_then(|l| tk.hidden(l));
        if tk.memory_only {
            e = e.child(label("Held in memory only: a save would NOT keep this take (the engine leaves a redone recording out of the project file). Keep as file writes it to a WAV and keeps it in the project.", T_SMALL, t.mute).wrap().key(format!("record-memory-{i}")));
        }
        if let Some(h) = &hidden {
            e = e.child(label(h.clone(), T_SMALL, t.solo).wrap().key(format!("record-hidden-{i}")));
        }
        if tk.memory_only || hidden.is_some() {
            e = e.child(on_cmd(button(t).h(22.0).key(format!("record-keep-{i}")).label(format!("Keep {}'s take as a file", tk.track_name)).child(label("Keep as file", T_SMALL, t.text)), Command::Record(RecordOp::Keep(i))));
        }
        c = c.child(e);
    }
    c
}
