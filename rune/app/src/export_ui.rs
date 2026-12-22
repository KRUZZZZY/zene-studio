//! The render question and the render card (Q050-513; the model and its rules are `export.rs`).
//!
//! The question is a modal dialog only while it asks: format (the engine's list), what to render
//! (song, loop, typed bars), the engine's render preset and settings, the file, and, when the file
//! exists, a confirmation that names it. The card is not modal: it sits above the status bar while a
//! render runs and keeps the outcome until it is dismissed; nothing else waits for it.

use rune::{El, Key, KeyEvent, Tx, col, el, icon, row, text, text_input};

use crate::command::Command;
use crate::export::{ExportCmd, ExportDialog, RangeChoice, clock, describe};
use crate::icons;
use crate::state::*;
use crate::theme::*;
use crate::ui::{STATUS_H, button, label, on_cmd};
use zene_link::export::{Outcome, Phase};

fn cmd(c: ExportCmd) -> Command {
    Command::Export(c)
}

fn choice(t: &Theme, key: &str, name: &str, c: ExportCmd, primary: bool) -> El {
    let b = button(t).key(key.to_string()).h(32.0).px(14.0).label(name.to_string());
    let b = if primary { b.fill(t.accent).child(label(name, T_STRONG, t.on_accent)) } else { b.border(1.0, t.line).child(label(name, T_STRONG, t.text)) };
    on_cmd(b, cmd(c))
}

/// A row of mutually exclusive choices; the chosen one is filled and `checked`.
fn pick(t: &Theme, key: String, name: &str, on: bool, c: ExportCmd) -> El {
    let b = button(t).key(key).h(26.0).px(10.0).label(name.to_string()).checked(on);
    let b = if on { b.fill(t.accent).child(label(name, T_LABEL, t.on_accent)) } else { b.border(1.0, t.line).child(label(name, T_LABEL, t.text)) };
    on_cmd(b, cmd(c))
}

fn field(t: &Theme, key: &str, name: &str, edit: &rune::TextEdit, w: Option<f32>, which: fn(&mut ExportDialog) -> &mut rune::TextEdit) -> El {
    let input = text_input(edit, T_BODY).key(key.to_string()).single_line().grow(1.0).color(t.text).caret(t.accent, t.accent.alpha(0.3)).label(name.to_string())
        .on_edit(move |s: &mut App| match &mut s.export.dialog {
            Some(d) => {
                d.overwrite = None;
                which(d)
            }
            None => &mut s.scratch,
        })
        .on_submit(|s: &mut App, _tx: &mut Tx| s.run(cmd(ExportCmd::Start)))
        .on_input_key(|s: &mut App, ev: &KeyEvent, _tx: &mut Tx| {
            if ev.key == Key::Escape {
                s.run(cmd(ExportCmd::CloseDialog));
                return true;
            }
            false
        });
    let r = row().center_y().h(30.0).px(8.0).radius(5.0).fill(t.bg).border(1.0, t.line).focus_within_ring(2.0, 0.0, t.accent).child(input);
    match w {
        Some(w) => r.w(w),
        None => r.grow(1.0),
    }
}

fn line(t: &Theme, name: &str, body: El) -> El {
    row().center_y().gap(8.0).w_full().child(label(name, T_LABEL, t.text_dim).w(92.0)).child(body)
}

pub fn dialog(s: &App, t: &Theme, d: &ExportDialog) -> El {
    let r = s.engine.renderer_ref();
    let formats = r.map(|r| r.formats()).unwrap_or_default();
    let mut fmts = row().gap(6.0).role("radiogroup").label("Format");
    for f in &formats {
        fmts = fmts.child(pick(t, format!("render-format-{f}"), &f.to_uppercase(), *f == d.format, ExportCmd::Format(f.clone())));
    }
    let from_engine = r.is_some_and(|r| r.info.formats_from_engine);
    let mut range = row().gap(6.0).flex_wrap().center_y().role("radiogroup").label("What to render")
        .child(pick(t, "render-range-song".into(), "Whole song", d.range == RangeChoice::Song, ExportCmd::Range(RangeChoice::Song)))
        .child(pick(t, "render-range-loop".into(), "Loop region", d.range == RangeChoice::Loop, ExportCmd::Range(RangeChoice::Loop)))
        .child(pick(t, "render-range-bars".into(), "Bars", d.range == RangeChoice::Bars, ExportCmd::Range(RangeChoice::Bars)))
        .child(pick(t, "render-range-exact".into(), "Song, no extra bar", d.range == RangeChoice::SongExact, ExportCmd::Range(RangeChoice::SongExact)));
    if let (RangeChoice::Span, Some((a, b))) = (d.range, d.span) {
        range = range.child(pick(t, "render-range-span".into(), &format!("Exact span {a}-{b} ticks"), true, ExportCmd::Span(a, b)));
    }
    if d.range == RangeChoice::Bars {
        range = range.child(field(t, "render-from", "From bar", &d.from_bar, Some(56.0), |d| &mut d.from_bar))
            .child(label("to", T_LABEL, t.text_dim))
            .child(field(t, "render-to", "To bar (included)", &d.to_bar, Some(56.0), |d| &mut d.to_bar));
    }
    // W19: how many times it plays, where the engine can repeat.
    if r.is_some_and(|r| r.info.repeats) {
        range = range.child(label("times", T_LABEL, t.text_dim)).child(field(t, "render-repeats", if d.range == RangeChoice::Song { "How many times the song's loop section plays" } else { "How many times the range plays" }, &d.repeats, Some(48.0), |d| &mut d.repeats));
    }
    let range_words = match crate::export::request(d, &s.project) {
        Ok(req) => req.expected.map_or(String::new(), |(secs, how)| format!("Expected length {secs:.2} s: {how}.")),
        Err(_) => String::new(),
    };
    let settings = r.and_then(|r| r.info.settings.clone());
    let mut presets = row().gap(6.0).role("radiogroup").label("Render preset");
    let active = settings.as_ref().and_then(|s| s.preset.clone());
    presets = presets.child(pick(t, "render-preset-default".into(), "Engine defaults", active.is_none(), ExportCmd::Preset(None)));
    for (i, p) in r.map(|r| r.info.presets.clone()).unwrap_or_default().iter().enumerate() {
        presets = presets.child(pick(t, format!("render-preset-{i}"), p, active.as_deref() == Some(p), ExportCmd::Preset(Some(p.clone()))));
    }
    let settings_words = match &settings {
        Some(st) => format!("{}. Sample rate and bit depth come from the engine's render preset; choosing one is an engine undo step and counts as a project change.", describe(st)),
        None => "Reading the engine's render settings...".into(),
    };
    let frame = col().w(620.0).padding(16.0).gap(10.0).radius(9.0).fill(t.panel).border(1.0, t.line)
        .shadow(10.0, 30.0, rune::Color::BLACK.alpha(0.4)).role("dialog").label("Render / Export")
        .modal(false, |s: &mut App| s.run(crate::command::Command::Export(ExportCmd::CloseDialog)));
    let mut body = col().w_full().gap(10.0)
        .child(row().center_y().gap(8.0).child(icon(&icons::FILE_MUSIC, 18.0).color(t.accent)).child(label("Render / Export", T_STRONG, t.text)))
        .child(text("The engine renders the project as it is now (saved or not), offline: nothing plays. The render runs in the background; editing and the transport go on.").font(T_SMALL).color(t.text_dim).w_full().wrap())
        .child(line(t, "Format", fmts))
        .child(text(if from_engine { "The formats this engine build can write." } else { "The engine's format list has not been read: these are the usual four; the engine refuses one it cannot write." }).font(T_SMALL).color(t.text_faint).w_full().wrap())
        .children(crate::export_ui2::encoder(t, d, r.and_then(|r| r.info.encoders.as_ref())).map(|e| line(t, if d.format == "flac" { "Compression" } else { "Bit rate" }, e)))
        .child(line(t, "Render", range))
        .child(text(range_words).font(T_SMALL).color(t.text_faint).w_full().wrap().key("render-expected"))
        .child(line(t, "Channels", crate::export_ui2::channels(t, d)))
        .child(text(crate::export_ui2::CHANNEL_WORDS).font(T_SMALL).color(t.text_faint).w_full().wrap())
        .child(line(t, "Preset", presets))
        .child(text(settings_words).font(T_SMALL).color(t.text_faint).w_full().wrap().key("render-settings"))
        .child(text(crate::export_more::not_offered(r.map(|r| &r.info))).font(T_SMALL).color(t.text_faint).w_full().wrap().key("render-not-offered"))
        .child(line(t, "File", field(t, "render-path", "File to render to", &d.path, None, |d| &mut d.path)))
        .child(text("A full path. The extension follows the format (added when there is none).").font(T_SMALL).color(t.text_faint).w_full().wrap());
    let mut buttons = row().gap(8.0).justify_end().w_full().child(choice(t, "render-close", "Cancel", ExportCmd::CloseDialog, false));
    match &d.overwrite {
        Some(p) => {
            body = body.child(text(format!("{} already exists. Rendering replaces it once the render has finished and been written whole; a failed or cancelled render leaves it as it is.", p.display())).font(T_BODY).color(t.solo).w_full().wrap().key("render-overwrite"));
            buttons = buttons.child(choice(t, "render-replace", "Replace and render", ExportCmd::ConfirmOverwrite, true));
        }
        None => buttons = buttons.child(choice(t, "render-start", "Render", ExportCmd::Start, true)),
    }
    if let Some(p) = &d.problem {
        body = body.child(text(p.clone()).font(T_BODY).color(t.mute).w_full().wrap().key("render-problem"));
    }
    // Centred in the window; in a short window (or at a large interface size) the question gives way
    // and its options scroll inside rather than spilling past the bottom (integration, wave 2). The
    // answer buttons are a footer outside the scrolling part, so they are on screen at every size (W11).
    col().key("render-dialog").pin(Some(0.0), Some(16.0), Some(0.0), Some(16.0)).justify_center().center_y()
        .child(frame.child(body.key("render-options").shrink().min_h(0.0).scroll(rune::ScrollSpec { stick_bottom: false })).child(buttons).shrink().min_h(0.0))
}

/// The render card: the running render or the last outcome. `None` when there is nothing to show.
pub fn card(s: &App, t: &Theme) -> Option<El> {
    if !s.export.card {
        return None;
    }
    let r = s.engine.renderer_ref()?;
    let mut c = col().key("render-card").w(380.0).padding(12.0).gap(6.0).radius(8.0).fill(t.panel).border(1.0, t.line)
        .shadow(6.0, 18.0, rune::Color::BLACK.alpha(0.35)).role("status").label("Render");
    let say = |c: El, words: String, color: rune::Color, key: &str| c.child(text(words).font(T_SMALL).color(color).w_full().wrap().key(key.to_string()));
    if let Some(j) = &r.job {
        let phase = j.phase();
        let (what, ic) = match (&phase, &j.task) {
            (Phase::Starting, _) => ("Sending to the engine".to_string(), &icons::TIMER),
            (Phase::Rendering, Some(task)) if task.state == "running" => (format!("Rendering: the engine's task {} is running", task.id), &icons::TIMER),
            (Phase::Rendering, Some(task)) => (format!("Rendering: the engine's task {} is {}", task.id, task.state), &icons::TIMER),
            (Phase::Rendering, None) => ("Rendering: sent, waiting for the engine's task list".to_string(), &icons::TIMER),
            (Phase::Checking, _) => ("Checking the file the engine wrote".to_string(), &icons::SEARCH),
            (Phase::Finished(_), _) => ("Finishing".to_string(), &icons::TIMER),
        };
        let elapsed = j.sent_for().map_or("0.0 s".into(), clock);
        let progress = match j.task.as_ref().and_then(|t| t.progress) {
            Some(p) => format!("{:.0}% (the engine's measure)", p * 100.0),
            None => "the engine reports no percentage for a render".into(),
        };
        c = c.child(row().center_y().gap(8.0).child(icon(ic, 15.0).color(t.solo)).child(label(j.req.task_title(), T_STRONG, t.text).truncate()));
        c = say(c, format!("{what}. {elapsed} so far; {progress}."), t.text, "render-phase");
        c = say(c, format!("To {}", j.req.out.display()), t.text_dim, "render-target");
        let cancelling = j.cancel_wanted;
        let b = button(t).key("render-cancel").h(28.0).px(12.0).label("Cancel render").border(1.0, t.line).child(label(if cancelling { "Cancelling..." } else { "Cancel render" }, T_LABEL, t.text));
        c = c.child(row().justify_end().w_full().child(on_cmd(b, cmd(ExportCmd::Cancel))));
        return Some(c);
    }
    let f = r.last.as_ref()?;
    let title = f.req.task_title();
    let (head, ic, color) = match &f.outcome {
        Outcome::Done(rep) if rep.silent() == Some(true) => ("Rendered, but silent", &icons::INFO, t.solo),
        Outcome::Done(_) => ("Rendered and checked", &icons::CHECK, t.accent),
        Outcome::Failed(_) => ("Render failed", &icons::X, t.mute),
        Outcome::Cancelled(_) => ("Render cancelled", &icons::X, t.text_dim),
        Outcome::CheckFailed(..) => ("Render not usable", &icons::X, t.mute),
    };
    c = c.child(row().center_y().gap(8.0).child(icon(ic, 15.0).color(color)).child(label(format!("{head}: {title}"), T_STRONG, t.text).truncate().key("render-outcome")));
    match &f.outcome {
        Outcome::Done(rep) => {
            let dur = rep.duration_s.map_or("length not read for MP3".to_string(), |d| format!("{d:.3} s"));
            let expect = rep.expected.as_ref().map_or(String::new(), |(e, how)| format!(" (expected {e:.3} s: {how})"));
            c = say(c, format!("{}, {} Hz, {} channels, {}-bit, {} bytes. Length {dur}{expect}.", rep.format.to_uppercase(), rep.sample_rate.unwrap_or(0), rep.channels.unwrap_or(0), rep.bit_depth.clone().unwrap_or_default(), rep.bytes), t.text, "render-facts");
            let sound = match &rep.audio {
                Some(a) if a.is_silent() => "Silent: no 100 ms window above -60 dBFS. Check that tracks are not muted and the range has notes.".to_string(),
                Some(a) => format!("Sound in {} of {} 100 ms windows, peak {:.1} dBFS, RMS {:.1} dBFS (measured from the file; offline, nothing was played).", a.non_silent_windows, a.windows, a.peak_dbfs(), a.rms_dbfs()),
                None => "Audio not measured: Rune reads WAV samples only. Render as WAV to measure the sound.".to_string(),
            };
            c = say(c, sound, if rep.silent() == Some(true) { t.solo } else { t.text_dim }, "render-sound");
            c = say(c, format!("{} (SHA-256 {}... equals the engine's)", rep.path.display(), &rep.sha256[..rep.sha256.len().min(12)]), t.text_dim, "render-path");
        }
        Outcome::Failed(why) | Outcome::Cancelled(why) => c = say(c, why.clone(), t.text, "render-why"),
        Outcome::CheckFailed(why, _) => c = say(c, format!("{why}. The file is not used as this render's output."), t.text, "render-why"),
    }
    if let Some(ms) = f.reply_ms {
        c = say(c, format!("The engine answered after {}.", clock(std::time::Duration::from_secs_f64(ms / 1000.0))), t.text_faint, "render-took");
    }
    let b = button(t).key("render-dismiss").h(26.0).px(10.0).label("Dismiss").border(1.0, t.line).child(label("Dismiss", T_LABEL, t.text));
    c = c.child(row().justify_end().gap(8.0).w_full().child(on_cmd(b, cmd(ExportCmd::HideCard))));
    Some(c)
}

/// The export layers: the card (not modal), then the question (modal: a scrim takes presses).
pub fn layer(root: El, s: &App, t: &Theme) -> El {
    let mut root = root;
    if let Some(c) = card(s, t) {
        root = root.child(row().key("render-card-pin").pin(None, None, Some(12.0), Some(STATUS_H + 8.0)).child(c));
    }
    match &s.export.dialog {
        Some(d) => root.child(el().key("render-scrim").pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0)).hit().fill(t.scrim)).child(dialog(s, t, d)),
        None => root,
    }
}
