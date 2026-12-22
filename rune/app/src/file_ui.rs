//! The File commands' questions, drawn as modal dialogs (Q050-512): Open (a path field the app can
//! drive headless, with the engine's recent projects beside it), Save As, replacing an existing
//! file, unsaved changes before New/Open, Revert, and a recovery copy on offer. Open and Save As also
//! offer the system file dialog ("Browse...", Rune's `native-file-dialog` feature, W5); the typed
//! path stays: it works on every platform, from the keyboard and in every test.

use rune::{El, Key, KeyEvent, Tx, col, el, icon, row, text, text_input};

use crate::command::Command;
use crate::icons;
use crate::project_file::{DialogKind, FileDialog, FileOp};
use crate::state::*;
use crate::theme::*;
use crate::ui::{button, label, on_cmd};

fn field(t: &Theme, d: &FileDialog, name: &str) -> El {
    let input = text_input(&d.path, T_BODY).key("file-path").single_line().grow(1.0).min_w(0.0).color(t.text).caret(t.accent, t.accent.alpha(0.3)).label(name.to_string())
        .on_edit(|s: &mut App| match &mut s.file_dialog {
            Some(d) => &mut d.path,
            None => &mut s.scratch,
        })
        .on_submit(|s: &mut App, _tx: &mut Tx| s.run(Command::DialogOk))
        .on_input_key(|s: &mut App, ev: &KeyEvent, _tx: &mut Tx| {
            if ev.key == Key::Escape {
                s.run(Command::DialogCancel);
                return true;
            }
            false
        });
    row().center_y().h(32.0).w_full().min_w(0.0).px(8.0).radius(5.0).fill(t.bg).border(1.0, t.line).focus_within_ring(2.0, 0.0, t.accent).child(input)
}

fn choice(t: &Theme, key: &str, name: &str, c: Command, primary: bool) -> El {
    let b = button(t).key(key.to_string()).h(32.0).px(14.0).label(name.to_string());
    let b = if primary { b.fill(t.accent).child(label(name, T_STRONG, t.on_accent)) } else { b.border(1.0, t.line).child(label(name, T_STRONG, t.text)) };
    on_cmd(b, c)
}

fn op_words(op: &FileOp) -> String {
    match op {
        FileOp::New | FileOp::NewFrom(_) | FileOp::NewDocument(_) => "starting a new project".into(),
        FileOp::Switch(n) => format!("switching to the alternative {n}"),
        FileOp::SwitchProject { path: Some(p), .. } => format!("switching to {}", p.display()),
        FileOp::SwitchProject { .. } => "switching to the last project".into(),
        FileOp::Open(p) => format!("opening {}", p.display()),
        FileOp::Recover => "opening the recovery copy".into(),
        FileOp::Revert => "reverting".into(),
        FileOp::RestoreReopen(id) => format!("restoring revision {id}"),
        _ => "continuing".into(),
    }
}

/// The system file dialog for the question's path field (it fills the field and answers).
fn browse(t: &Theme) -> El {
    choice(t, "file-browse", "Browse...", Command::Proj(crate::proj::ProjCmd::Browse("@file".into())), false)
}

pub fn view(s: &App, t: &Theme, d: &FileDialog) -> El {
    let info = s.engine.file_info().unwrap_or_default();
    let (title, ic): (&str, &'static rune::Icon) = match &d.kind {
        DialogKind::Open => ("Open a project", &icons::FOLDER),
        DialogKind::SaveAs { .. } => ("Save the project as", &icons::SAVE),
        DialogKind::Overwrite { .. } => ("Replace an existing file?", &icons::SAVE),
        DialogKind::Unsaved { .. } => ("Save changes first?", &icons::SAVE),
        DialogKind::Revert => ("Revert to the saved file?", &icons::UNDO_2),
        DialogKind::Recovery(_) => ("A recovery copy exists", &icons::INFO),
    };
    let mut body = col().w(560.0).padding(16.0).gap(10.0).radius(9.0).fill(t.panel).border(1.0, t.line)
        .shadow(10.0, 30.0, rune::Color::BLACK.alpha(0.4)).role("dialog").label(title.to_string())
        .modal(false, |s: &mut App| s.run(Command::DialogCancel))
        .child(row().center_y().gap(8.0).child(icon(ic, 18.0).color(t.accent)).child(label(title, T_STRONG, t.text)));
    let say = |b: El, words: String| b.child(text(words).font(T_BODY).color(t.text).w_full().wrap());
    let mut buttons = row().gap(8.0).justify_end().w_full();
    match &d.kind {
        DialogKind::Open => {
            body = say(body, "Type the project file's full path (.mmpz or .mmp) and press Enter. The engine opens it; nothing is opened by Rune itself.".into())
                .child(row().gap(8.0).center_y().child(field(t, d, "Project file path").grow(1.0).min_w(0.0)).child(browse(t)));
            let recent = s.engine.recent();
            if recent.is_empty() {
                body = body.child(label("No recent projects: the engine lists none (it records none in serve mode).", T_SMALL, t.text_dim));
            } else {
                body = body.child(label("RECENT (the engine's list)", T_SECTION, t.text_faint));
                for (i, r) in recent.iter().take(8).enumerate() {
                    let words = if r.exists { r.path.display().to_string() } else { format!("{} (missing)", r.path.display()) };
                    let b = button(t).key(format!("recent-{i}")).h(26.0).w_full().label(words.clone()).child(label(words, T_LABEL, if r.exists { t.text } else { t.text_faint }).truncate());
                    body = body.child(on_cmd(b, Command::OpenRecent(i)));
                }
            }
            buttons = buttons.child(choice(t, "dialog-cancel", "Cancel", Command::DialogCancel, false)).child(choice(t, "dialog-ok", "Open", Command::DialogOk, true));
        }
        DialogKind::SaveAs { then } => {
            let after = then.as_ref().map(|op| format!(" Then Zene goes on {}.", op_words(op))).unwrap_or_default();
            let v2 = if s.proj.save_v2 { " It is written as the opt-in v2 container (the name must end in .mmpz)." } else { "" };
            body = say(body, format!("Type the file to save to. .mmpz is added when the name has no project extension; the file becomes this project's file.{v2}{after}"))
                .child(field(t, d, "Save as path"))
                .child(row().gap(8.0).center_y().flex_wrap()
                    .child(choice(t, "file-version-down", "- Version", Command::Proj(crate::proj::ProjCmd::Version(false)), false))
                    .child(choice(t, "file-version-up", "+ Version", Command::Proj(crate::proj::ProjCmd::Version(true)), false))
                    .child(browse(t)));
            buttons = buttons.child(choice(t, "dialog-cancel", "Cancel", Command::DialogCancel, false)).child(choice(t, "dialog-ok", "Save", Command::DialogOk, true));
        }
        DialogKind::Overwrite { path, .. } => {
            body = say(body, format!("{} already exists. Saving replaces it with this project; the engine keeps the replaced file as {}.rev0 (it keeps three revisions).", path.display(), path.display()));
            buttons = buttons.child(choice(t, "dialog-cancel", "Cancel", Command::DialogCancel, false)).child(choice(t, "dialog-ok", "Replace", Command::DialogOk, true));
        }
        DialogKind::Unsaved { next } => {
            let what = match &info.file {
                Some(f) => format!("{} has changes that are not saved.", f.display()),
                None if info.known => "This project has never been saved and has changes.".into(),
                None => "The engine could not be asked whether the project has unsaved changes, so Zene assumes it has.".into(),
            };
            body = say(body, format!("{what} Before {}: save them, discard them, or cancel. The engine keeps no autosave.", op_words(next)));
            let save = if info.file.is_some() && info.recovered_from.is_none() { "Save" } else { "Save As..." };
            buttons = buttons.child(choice(t, "dialog-cancel", "Cancel", Command::DialogCancel, false))
                .child(choice(t, "dialog-discard", "Don't Save", Command::DialogDiscard, false))
                .child(choice(t, "dialog-ok", save, Command::DialogOk, true));
        }
        DialogKind::Revert => {
            body = say(body, format!("Reopen {} as it was last saved? The unsaved changes are dropped. The engine keeps them as one undo step (Undo Open puts them back).", info.file.as_ref().map(|f| f.display().to_string()).unwrap_or_default()));
            buttons = buttons.child(choice(t, "dialog-cancel", "Cancel", Command::DialogCancel, false)).child(choice(t, "dialog-ok", "Revert", Command::DialogOk, true));
        }
        DialogKind::Recovery(o) => {
            let of = o.original.as_ref().map_or("an untitled project".to_string(), |f| f.display().to_string());
            body = say(body, format!("Rune kept a recovery copy of {of} {}. It holds the edits made after the last save, up to when it was written. Open it to look; Save then asks where to put it (the saved file is not touched until you choose).", o.when))
                .child(text(format!("Copy: {}", o.copy.display())).font(T_SMALL).color(t.text_dim).w_full().wrap());
            buttons = buttons.child(choice(t, "dialog-discard-recovery", "Delete the copy", Command::DiscardRecovery, false))
                .child(choice(t, "dialog-cancel", "Not now", Command::DialogCancel, false))
                .child(choice(t, "dialog-ok", "Open the copy", Command::DialogOk, true));
        }
    }
    if let Some(p) = &d.problem {
        body = body.child(text(p.clone()).font(T_BODY).color(t.mute).w_full().wrap().key("file-problem"));
    }
    // Centred in the window; in a short window (or at a large interface size) the question gives way
    // and scrolls inside rather than spilling past the bottom (integration, wave 2).
    col().key("file-dialog").pin(Some(0.0), Some(16.0), Some(0.0), Some(16.0)).justify_center().center_y()
        .child(body.child(buttons).shrink().min_h(0.0).scroll(rune::ScrollSpec { stick_bottom: false }))
}

/// The modal layer: a scrim that takes presses without closing anything, and the dialog.
pub fn layer(root: El, s: &App, t: &Theme) -> El {
    match &s.file_dialog {
        Some(d) => root.child(el().key("file-scrim").pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0)).hit().fill(t.scrim)).child(view(s, t, d)),
        None => root,
    }
}
