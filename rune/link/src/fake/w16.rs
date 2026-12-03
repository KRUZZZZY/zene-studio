//! Wave 4, W16: the project notes (`project.notes_get`, `project.notes_set`), answering as the real
//! engine does (measured on a483cb4c29, `~/.cache/zene-tmp/rune-w16/probe/p4.out`, `p6.out`): the
//! notes are kept as HTML; `text` is stored as one escaped paragraph with `<br/>` for each line
//! break; the reply reads them back with `changed`; a set that changes nothing is no undo step
//! (`studio::noop`). Not mirrored: the real engine's journal refuses the next `control.undo` after
//! such a no-change set (an engine defect, `repro_notes.py`); the UI never sends one.

use serde_json::{Value, json};

use super::project::{FProject, Reply};

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FW16 {
    pub notes_html: String,
    /// The interface preferences the engine keeps (`w16_shell.rs`).
    pub shell: super::w16_shell::FShell,
    /// The browser's waveform analysis and preview output (`w16_browser.rs`).
    pub browser: super::w16_browser::FBrowser,
    /// Sub-scenes and the link audio stream (`w16_session.rs`).
    pub more: super::w16_session::FMore,
}

const ONE_OF: &str = "project.notes_set takes exactly one of 'html' (rich text, as project.notes_get reports it) and 'text' (plain text; an empty one clears the notes)";

fn escape(t: &str) -> String {
    t.replace('&', "&amp;").replace('<', "&lt;").replace('>', "&gt;").replace('"', "&quot;")
}

/// Plain text as the engine stores it: one escaped paragraph, a `<br/>` a line break; empty stays empty.
pub fn text_html(t: &str) -> String {
    if t.is_empty() { String::new() } else { format!("<p>{}</p>", escape(t).replace('\n', "<br/>")) }
}

/// The notes without markup: a line a paragraph, list item or line break.
pub fn html_text(h: &str) -> String {
    let mut out = String::new();
    let mut rest = h;
    while let Some(i) = rest.find('<') {
        out.push_str(&rest[..i]);
        let end = rest[i..].find('>').map_or(rest.len(), |j| i + j + 1);
        if matches!(&rest[i..end], "<br/>" | "<br>" | "</p>" | "</li>") {
            out.push('\n');
        }
        rest = &rest[end..];
    }
    out.push_str(rest);
    out.replace("&lt;", "<").replace("&gt;", ">").replace("&quot;", "\"").replace("&amp;", "&").trim_end().to_string()
}

fn notes_json(h: &str) -> Value {
    json!({"html": h, "text": html_text(h), "empty": h.is_empty()})
}

pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if let Some(r) = super::w16_shell::read(p, cmd, a).or_else(|| super::w16_browser::read(p, cmd, a)).or_else(|| super::w16_session::read(p, cmd, a)) {
        return Some(r);
    }
    (cmd == "project.notes_get").then(|| Ok(notes_json(&p.w16.notes_html)))
}

pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    if cmd != "project.notes_set" {
        // The shell's edits change no project content: `changed` is not theirs to give.
        return super::w16_shell::edit(p, cmd, a).or_else(|| super::w16_browser::edit(p, cmd, a)).or_else(|| super::w16_session::edit(p, cmd, a));
    }
    let new = match (a.get("html"), a.get("text")) {
        (Some(h), None) => h.as_str().map(String::from).ok_or(("invalid_args", "html: expected string".to_string())),
        (None, Some(t)) => t.as_str().map(text_html).ok_or(("invalid_args", "text: expected string".to_string())),
        _ => Err(("invalid_args", ONE_OF.to_string())),
    };
    // The engine's limit is on the stored form (measured on the engine built from 9366e3f4af: 524,288 bytes of
    // HTML are kept, one more refused, in these words).
    let new = new.and_then(|h| if h.len() > 524_288 { Err(("invalid_args", "project.notes_set: the notes are over 524288 bytes; nothing was written".to_string())) } else { Ok(h) });
    Some(new.map(|h| {
        let changed = h != p.w16.notes_html;
        p.w16.notes_html = h;
        let mut r = notes_json(&p.w16.notes_html);
        r["changed"] = json!(changed);
        r
    }))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn notes_are_stored_and_read_back_as_the_engine_does() {
        let mut p = FProject::with_tracks(&[], 120);
        assert_eq!(read(&p, "project.notes_get", &json!({})).unwrap().unwrap(), json!({"empty": true, "html": "", "text": ""}));
        let set = |p: &mut FProject, a: Value| edit(p, "project.notes_set", &a).unwrap();
        // The engine's answers, measured.
        assert_eq!(set(&mut p, json!({"text": "a & b \"q\" 'x' <t>\n\nthird\n"})).unwrap(),
            json!({"changed": true, "empty": false, "html": "<p>a &amp; b &quot;q&quot; 'x' &lt;t&gt;<br/><br/>third<br/></p>", "text": "a & b \"q\" 'x' <t>\n\nthird"}));
        assert_eq!(set(&mut p, json!({"html": "<p><b>Bold</b> &amp; plan</p><p>second<br/>line</p><ul><li>one</li></ul>"})).unwrap()["text"], "Bold & plan\nsecond\nline\none");
        assert_eq!(set(&mut p, json!({"html": "<p><b>Bold</b> &amp; plan</p><p>second<br/>line</p><ul><li>one</li></ul>"})).unwrap()["changed"], false);
        assert_eq!(set(&mut p, json!({"text": ""})).unwrap(), json!({"changed": true, "empty": true, "html": "", "text": ""}));
        // The limit is on the stored HTML (measured: 524,281 typed bytes are kept, 524,288 refused; nothing is written).
        assert_eq!(set(&mut p, json!({"text": "x".repeat(524_281)})).unwrap()["changed"], true);
        assert_eq!(set(&mut p, json!({"text": "x".repeat(524_288)})).unwrap_err().1, "project.notes_set: the notes are over 524288 bytes; nothing was written");
        assert_eq!(set(&mut p, json!({"html": "x".repeat(524_289)})).unwrap_err().0, "invalid_args");
        assert_eq!(set(&mut p, json!({"html": "x".repeat(524_288)})).unwrap()["changed"], true);
        assert_eq!(set(&mut p, json!({"text": ""})).unwrap()["changed"], true);
        assert_eq!(set(&mut p, json!({})).unwrap_err().0, "invalid_args");
        assert_eq!(set(&mut p, json!({"text": "a", "html": "b"})).unwrap_err().1, ONE_OF);
        assert_eq!(set(&mut p, json!({"text": 5})).unwrap_err().1, "text: expected string");
        assert!(read(&p, "project.settings", &json!({})).is_none() && edit(&mut p, "project.settings", &json!({})).is_none());
    }
}
