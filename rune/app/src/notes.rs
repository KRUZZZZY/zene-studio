//! The project notes (wave 4, W16; Qt `src/gui/ProjectNotes.cpp`, File > Project Notes): the free
//! text a project carries, read with `project.notes_get` and written with `project.notes_set`
//! (one engine undo step, saved with the project). The editor is plain text: the engine keeps the
//! notes as HTML, and notes that carry formatting (written in the Qt window: bold, colours, fonts,
//! lists) are shown without it and say so; saving them from here replaces the formatting with
//! plain text, so that Save asks first. Nothing is kept here but what is being typed and the HTML
//! the editor was last filled from.
//!
//! Two rules come from the engine: an unchanged text is never sent (0.4.0-alpha.8838 left its
//! journal refusing the next undo after one; the engine built from 9366e3f4af records nothing),
//! and a text over the engine's limit of 524,288 stored bytes is refused here with the reason
//! (a text just under it whose HTML form is over gets the engine's own refusal, shown as it is).

use rune::{El, TextEdit, col, row, text_input};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk_ui::{btn, note};
use crate::state::*;
use crate::theme::*;
use crate::ui::label;
use crate::w16::{Tab, W16Cmd};

/// The longest notes sent. The engine keeps at most 524,288 bytes of notes in the form it stores (the HTML:
/// measured on the engine built from 9366e3f4af, where 524,281 typed bytes in one paragraph are kept and
/// 524,288 refused; before it the bound was the 1 MiB request line). The command's schema publishes no limit, so
/// the number is here. Text over it is refused before sending; text just under it whose stored form is over
/// is refused by the engine, in its words.
pub const MAX_BYTES: usize = 524_288;

#[derive(Default)]
pub struct NotesUi {
    pub text: TextEdit,
    /// The engine's HTML the editor was last filled from (`None`: not filled yet).
    pub loaded: Option<String>,
    /// The text the editor was last filled with or saved as: typing away from it is unsaved work.
    pub shown: String,
    /// Save was pressed on notes with formatting: the question is on show.
    pub asking: bool,
    /// What the panel last said (a refusal made here, or what was sent).
    pub said: String,
}

fn escape(t: &str) -> String {
    t.replace('&', "&amp;").replace('<', "&lt;").replace('>', "&gt;").replace('"', "&quot;")
}

/// Plain text as the engine stores it (measured): one escaped paragraph, `<br/>` a line break.
pub fn text_html(t: &str) -> String {
    if t.is_empty() { String::new() } else { format!("<p>{}</p>", escape(t).replace('\n', "<br/>")) }
}

/// Whether the HTML carries more than paragraphs and line breaks: formatting a plain save drops.
pub fn formatted(html: &str) -> bool {
    let mut rest = html;
    while let Some(i) = rest.find('<') {
        let end = rest[i..].find('>').map_or(rest.len(), |j| i + j + 1);
        if !matches!(&rest[i..end], "<p>" | "</p>" | "<br/>" | "<br>") {
            return true;
        }
        rest = &rest[end..];
    }
    false
}

/// The engine's notes as last read: `Err` says why there are none to show.
pub fn engine_notes(s: &App) -> Result<&Value, String> {
    let d = s.engine.desk().ok_or("Project notes need an engine (start with --engine-bin): the demo project carries none")?;
    d.get("project.notes_get", &json!({})).ok_or_else(|| d.failure("project.notes_get", &json!({})).map_or("Reading the project's notes...".to_string(), |f| format!("The engine refused to read the notes: {f}")))
}

/// Whether the typed text differs from what the engine holds.
pub fn dirty(s: &App) -> bool {
    engine_notes(s).is_ok_and(|v| s.w16.notes.loaded.is_some() && text_html(&s.w16.notes.text.text) != v["html"].as_str().unwrap_or("") && s.w16.notes.text.text != v["text"].as_str().unwrap_or(""))
}

/// The desk read the panel needs while it shows.
pub fn wants(s: &App) -> Vec<(String, Value)> {
    let on = s.show_dock && s.dock_tab == DockTab::W16(Tab::Notes);
    on.then(|| ("project.notes_get".to_string(), json!({}))).into_iter().collect()
}

/// Fill the editor from the engine when its notes changed (a load, an undo, another client) and
/// nothing unsaved is typed; `true` when the editor changed.
pub fn poll(s: &mut App) -> bool {
    let Ok(v) = engine_notes(s) else { return false };
    let (html, text) = (v["html"].as_str().unwrap_or("").to_string(), v["text"].as_str().unwrap_or("").to_string());
    let n = &s.w16.notes;
    let unsaved = n.loaded.is_some() && n.text.text != n.shown;
    if n.loaded.as_deref() == Some(html.as_str()) || unsaved {
        return false;
    }
    let focused = s.w16.notes.text.focused;
    s.w16.notes.text = TextEdit::new(&text);
    s.w16.notes.text.focused = focused;
    s.w16.notes.loaded = Some(html);
    s.w16.notes.shown = text;
    s.w16.notes.asking = false;
    true
}

/// The text of stored HTML as the engine reads it back, for the HTML this editor writes (one
/// paragraph): the round trip the tests check.
#[cfg(test)]
pub fn plain(html: &str) -> String {
    let t = html.strip_prefix("<p>").and_then(|h| h.strip_suffix("</p>")).unwrap_or(html);
    t.replace("<br/>", "\n").replace("&lt;", "<").replace("&gt;", ">").replace("&quot;", "\"").replace("&amp;", "&").trim_end().to_string()
}

impl App {
    pub fn run_notes(&mut self, c: W16Cmd) {
        let held = match engine_notes(self) {
            Ok(v) => v.clone(),
            Err(why) => return self.w16.notes.said = why,
        };
        match c {
            W16Cmd::NotesSave(sure) => {
                let text = self.w16.notes.text.text.clone();
                if text_html(&text) == held["html"] || text == held["text"].as_str().unwrap_or("") && !formatted(held["html"].as_str().unwrap_or("")) {
                    self.w16.notes.said = "Nothing to save: the notes are as the project holds them".into();
                } else if text == held["text"].as_str().unwrap_or("") {
                    self.w16.notes.said = "Nothing to save: the text is unchanged (its formatting is kept as it is)".into();
                } else if text.len() > MAX_BYTES {
                    self.w16.notes.said = format!("Not saved: the notes are {} bytes and the engine keeps at most {MAX_BYTES}", text.len());
                } else if formatted(held["html"].as_str().unwrap_or("")) && !sure {
                    self.w16.notes.asking = true;
                    self.w16.notes.said = "These notes carry formatting. Saving from this plain-text editor replaces it with plain text (one undo step). Save anyway?".into();
                } else {
                    self.w16.notes.asking = false;
                    self.w16.notes.loaded = Some(text_html(&text));
                    self.w16.notes.shown = text.clone();
                    self.w16.notes.said = if text.is_empty() { "Notes cleared (one undo step)".into() } else { "Notes saved in the project (one undo step); they are written to disk when the project is saved".into() };
                    self.run(Command::Surface(crate::surface_ui::SurfaceCmd::Action("project.notes_set".into(), json!({"text": text}), "Project Notes".into())));
                }
            }
            W16Cmd::NotesRevert => {
                let n = &mut self.w16.notes;
                n.text = TextEdit::new(held["text"].as_str().unwrap_or(""));
                n.loaded = held["html"].as_str().map(String::from);
                n.shown = n.text.text.clone();
                n.asking = false;
                n.said = "The editor shows the project's notes again".into();
            }
            _ => {}
        }
    }
}

fn w(c: W16Cmd) -> Command {
    Command::W16(c)
}

pub fn side_text(s: &App) -> String {
    match engine_notes(s) {
        Ok(v) if v["empty"] == true => "Project notes: none yet".into(),
        Ok(v) => format!("Project notes: {} characters{}", v["text"].as_str().map_or(0, |t| t.chars().count()), if dirty(s) { ", unsaved changes" } else { "" }),
        Err(why) => why,
    }
}

pub fn view(s: &App, t: &Theme) -> El {
    let n = &s.w16.notes;
    let panel = col().key("notes-panel").role("region").label("Project notes").grow(1.0).min_h(0.0).w_full().padding(8.0).gap(6.0).fill(t.panel);
    let v = match engine_notes(s) {
        Ok(v) => v,
        Err(why) => return panel.child(row().key("notes-none").child(note(t, why))),
    };
    let rich = formatted(v["html"].as_str().unwrap_or(""));
    let input = text_input(&n.text, T_READOUT).key("notes-text").color(t.text).caret(t.accent, t.accent.alpha(0.3)).label("Project notes").placeholder("Enter project notes here", t.text_faint)
        .on_edit(|s: &mut App| &mut s.w16.notes.text);
    let editor = col().key("notes-editor").w_full().grow(1.0).min_h(TARGET * 2.0).padding(6.0).radius(4.0).fill(t.bg).border(1.0, t.line).focus_within_ring(2.0, 0.0, t.accent).scroll(rune::ScrollSpec { stick_bottom: false }).child(input);
    let state = if dirty(s) { "Unsaved changes" } else if rich { "Formatted notes, shown as plain text" } else { "As the project holds them" };
    let mut foot = row().gap(6.0).center_y().child(row().key("notes-status").role("status").label("Notes status").grow(1.0).min_w(0.0).h(TARGET).center_y()
        .child(label(if n.said.is_empty() { state.to_string() } else { format!("{state}. {}", n.said) }, T_SMALL, t.text).truncate()));
    if n.asking {
        foot = foot.child(btn(t, "notes-save-sure".into(), "Save as Plain Text", "Replace the formatted notes with this plain text (one undo step)".into(), w(W16Cmd::NotesSave(true))));
    } else {
        foot = foot.child(btn(t, "notes-save".into(), "Save", "Write the notes into the project (one undo step)".into(), w(W16Cmd::NotesSave(false))));
    }
    foot = foot.child(btn(t, "notes-revert".into(), "Revert", "Show the project's notes again, dropping what was typed".into(), w(W16Cmd::NotesRevert)));
    panel.child(editor).child(foot)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn plain_text_is_written_as_the_engine_stores_it_and_formatting_is_told_apart() {
        assert_eq!(text_html("a & b \"q\" 'x' <t>\n\nthird\n"), "<p>a &amp; b &quot;q&quot; 'x' &lt;t&gt;<br/><br/>third<br/></p>", "the engine's own answer for this text");
        assert_eq!(text_html(""), "");
        assert_eq!(plain(&text_html("a & b\nc <d>")), "a & b\nc <d>");
        assert!(!formatted("<p>one<br/>two</p>") && !formatted("") && !formatted("plain no tags") && !formatted("<p>a</p><p>b</p>"));
        assert!(formatted("<p><b>Bold</b> plan</p>") && formatted("<ul><li>one</li></ul>") && formatted("<p style=\"color:#fff\">x</p>"));
    }
}
