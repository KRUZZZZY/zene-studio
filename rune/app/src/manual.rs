//! The product manual (`data/manual/index.html`, the page the Qt app shows in Help > Manual), read
//! into sections for Rune's Manual panel (wave 3, W10). The engine cannot serve it to a front end:
//! `app.help` requires a display and its own window (measured on `0.4.0-alpha.8829`: serve mode
//! answers `requires`), so Rune carries the same file, compiled in from the product tree at build
//! time: the manual a build shows is the one of its own commit, on every platform, with or without
//! an engine.
//!
//! The page is simple HTML written by the project (headings `h1`-`h3` with ids, paragraphs, list
//! items, `b`/`i`/`em`/`strong`, `code`, links, a few entities). [`parse`] keeps exactly that: a
//! section per heading, a block per paragraph or list item (with its own id when it has one, the
//! targets of links like `#neutral-track`), and inline spans (plain, strong, code, link). Anything
//! else (`style`, `head`, `nav`) is skipped.

/// The manual as the product ships it.
pub const MANUAL_HTML: &str = include_str!("../../../data/manual/index.html");

#[derive(Clone, Debug, PartialEq)]
pub enum Span {
    Text(String),
    Strong(String),
    /// A `<code>` span: a command id (`track.add`), a key, a value.
    Code(String),
    /// A link: its text and target (`#id` inside the manual, or an `https://` page).
    Link(String, String),
}

impl Span {
    pub fn text(&self) -> &str {
        match self {
            Span::Text(t) | Span::Strong(t) | Span::Code(t) | Span::Link(t, _) => t,
        }
    }
}

#[derive(Clone, Debug, PartialEq)]
pub struct Block {
    /// A list item's number (1, 2, ... in an ordered list), 0 for a bullet, `None` for a paragraph.
    pub item: Option<u32>,
    /// The block's own anchor (`<p id="...">`).
    pub anchor: Option<String>,
    /// A tip (`class="tip"`).
    pub tip: bool,
    pub spans: Vec<Span>,
}

impl Block {
    /// The block's words, as a screen reader reads them.
    pub fn plain(&self) -> String {
        let body: String = self.spans.iter().map(Span::text).collect();
        let body = squash(&body);
        match self.item {
            Some(0) => format!("- {body}"),
            Some(n) => format!("{n}. {body}"),
            None => body,
        }
    }
    /// The command ids this block names in `code` spans (`group.verb`, as the engine names them).
    pub fn commands(&self) -> Vec<String> {
        let mut out: Vec<String> = Vec::new();
        for s in &self.spans {
            if let Span::Code(c) = s {
                let id = c.split_whitespace().next().unwrap_or("");
                if is_command_id(id) && !out.iter().any(|o| o == id) {
                    out.push(id.to_string());
                }
            }
        }
        out
    }
    pub fn links(&self) -> Vec<(String, String)> {
        self.spans.iter().filter_map(|s| match s {
            Span::Link(t, h) => Some((squash(t), h.clone())),
            _ => None,
        }).collect()
    }
}

#[derive(Clone, Debug, PartialEq)]
pub struct Section {
    /// The heading's id (`quickstart`, `task-first-beat`); `intro` for the text under the title.
    pub id: String,
    pub title: String,
    /// 1 the title, 2 a section, 3 a guide inside a section (the quick start's six).
    pub level: u8,
    /// The level-2 section this one belongs to (its own id for a level-2 section).
    pub parent: String,
    pub blocks: Vec<Block>,
}

pub struct Manual {
    pub sections: Vec<Section>,
}

/// `group.verb` (lower case, digits, `_`; one or two dots): the shape of an engine command id.
pub fn is_command_id(s: &str) -> bool {
    let parts: Vec<&str> = s.split('.').collect();
    (2..=3).contains(&parts.len()) && parts.iter().all(|p| !p.is_empty() && p.chars().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == '_'))
        && parts[0].chars().next().is_some_and(|c| c.is_ascii_lowercase())
}

fn squash(s: &str) -> String {
    s.split_whitespace().collect::<Vec<_>>().join(" ")
}

fn entity(name: &str) -> Option<&'static str> {
    Some(match name {
        "gt" => ">",
        "lt" => "<",
        "amp" => "&",
        "quot" => "\"",
        "apos" | "#39" => "'",
        "nbsp" => " ",
        "times" => "x",
        "mdash" => "-",
        "ndash" => "-",
        "hellip" => "...",
        _ => return None,
    })
}

fn decode(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    let mut rest = s;
    while let Some(i) = rest.find('&') {
        out.push_str(&rest[..i]);
        let tail = &rest[i..];
        match tail.find(';').filter(|j| *j <= 8).and_then(|j| entity(&tail[1..j]).map(|e| (e, j))) {
            Some((e, j)) => {
                out.push_str(e);
                rest = &tail[j + 1..];
            }
            None => {
                out.push('&');
                rest = &tail[1..];
            }
        }
    }
    out.push_str(rest);
    out
}

fn attr(tag: &str, name: &str) -> Option<String> {
    let pat = format!("{name}=\"");
    let i = tag.find(&pat)? + pat.len();
    let j = tag[i..].find('"')?;
    Some(tag[i..i + j].to_string())
}

/// The inline style a span is being collected in.
#[derive(Clone, Copy, PartialEq)]
enum Inline {
    Plain,
    Strong,
    Code,
}

#[derive(Default)]
struct Builder {
    sections: Vec<Section>,
    block: Option<Block>,
    heading: Option<(u8, String, String)>,
    inline: Vec<Inline>,
    link: Option<(String, String)>,
    ol: Vec<u32>,
    skip: u32,
}

impl Builder {
    fn push_text(&mut self, raw: &str) {
        if self.skip > 0 {
            return;
        }
        let t = decode(raw);
        if let Some((_, _, title)) = &mut self.heading {
            title.push_str(&t);
            return;
        }
        if let Some((text, _)) = &mut self.link {
            text.push_str(&t);
            return;
        }
        let Some(b) = &mut self.block else { return };
        let style = self.inline.last().copied().unwrap_or(Inline::Plain);
        match (b.spans.last_mut(), style) {
            (Some(Span::Text(s)), Inline::Plain) | (Some(Span::Strong(s)), Inline::Strong) | (Some(Span::Code(s)), Inline::Code) => s.push_str(&t),
            (_, Inline::Plain) => b.spans.push(Span::Text(t)),
            (_, Inline::Strong) => b.spans.push(Span::Strong(t)),
            (_, Inline::Code) => b.spans.push(Span::Code(t)),
        }
    }
    fn end_block(&mut self) {
        if let Some(b) = self.block.take() {
            if !b.plain().trim().is_empty() || b.anchor.is_some() {
                if self.sections.is_empty() {
                    self.sections.push(Section { id: "intro".into(), title: "Zene Studio".into(), level: 1, parent: "intro".into(), blocks: Vec::new() });
                }
                if let Some(s) = self.sections.last_mut() {
                    s.blocks.push(b);
                }
            }
        }
    }
    fn open(&mut self, name: &str, tag: &str) {
        match name {
            "style" | "head" | "nav" | "title" | "script" => self.skip += 1,
            "h1" | "h2" | "h3" => {
                self.end_block();
                let level = name[1..].parse().unwrap_or(2);
                self.heading = Some((level, attr(tag, "id").unwrap_or_else(|| if level == 1 { "intro".into() } else { String::new() }), String::new()));
            }
            "p" => {
                self.end_block();
                self.block = Some(Block { item: None, anchor: attr(tag, "id"), tip: attr(tag, "class").is_some_and(|c| c.split_whitespace().any(|w| w == "tip")), spans: Vec::new() });
            }
            "ol" => self.ol.push(0),
            "ul" => self.ol.push(u32::MAX),
            "li" => {
                self.end_block();
                let item = match self.ol.last_mut() {
                    Some(n) if *n != u32::MAX => {
                        *n += 1;
                        *n
                    }
                    _ => 0,
                };
                self.block = Some(Block { item: Some(item), anchor: attr(tag, "id"), tip: false, spans: Vec::new() });
            }
            "b" | "strong" => self.inline.push(Inline::Strong),
            "code" => self.inline.push(Inline::Code),
            "i" | "em" => self.inline.push(Inline::Plain),
            "a" => self.link = Some((String::new(), attr(tag, "href").unwrap_or_default())),
            "br" => self.push_text(" "),
            _ => {}
        }
    }
    fn close(&mut self, name: &str) {
        match name {
            "style" | "head" | "nav" | "title" | "script" => self.skip = self.skip.saturating_sub(1),
            "h1" | "h2" | "h3" => {
                if let Some((level, id, title)) = self.heading.take() {
                    let parent = if level <= 2 { id.clone() } else { self.sections.iter().rev().find(|s| s.level <= 2).map_or(id.clone(), |s| s.id.clone()) };
                    self.sections.push(Section { id, title: squash(&title), level, parent, blocks: Vec::new() });
                }
            }
            "p" | "li" => self.end_block(),
            "ol" | "ul" => {
                self.end_block();
                self.ol.pop();
            }
            "b" | "strong" | "code" | "i" | "em" => {
                self.inline.pop();
            }
            "a" => {
                if let (Some((text, href)), Some(b)) = (self.link.take(), self.block.as_mut()) {
                    b.spans.push(Span::Link(text, href));
                }
            }
            _ => {}
        }
    }
}

/// The manual's sections, in the page's order.
pub fn parse(html: &str) -> Manual {
    let body = html.find("<body").map_or(html, |i| &html[i..]);
    let mut b = Builder::default();
    let mut rest = body;
    while let Some(i) = rest.find('<') {
        b.push_text(&rest[..i]);
        let Some(j) = rest[i..].find('>') else { break };
        let tag = &rest[i + 1..i + j];
        rest = &rest[i + j + 1..];
        if tag.starts_with('!') {
            continue;
        }
        let closing = tag.starts_with('/');
        let name: String = tag.trim_start_matches('/').chars().take_while(|c| c.is_ascii_alphanumeric()).collect::<String>().to_ascii_lowercase();
        if closing {
            b.close(&name);
        } else {
            b.open(&name, tag);
        }
    }
    b.end_block();
    Manual { sections: b.sections }
}

impl Manual {
    pub fn shipped() -> &'static Manual {
        use std::sync::OnceLock;
        static M: OnceLock<Manual> = OnceLock::new();
        M.get_or_init(|| parse(MANUAL_HTML))
    }
    pub fn section(&self, id: &str) -> Option<&Section> {
        self.sections.iter().find(|s| s.id == id)
    }
    /// The section a manual link goes to (`#arrange`), or the one holding a block anchor
    /// (`#neutral-track`) with that block's index.
    pub fn target(&self, href: &str) -> Option<(&Section, Option<usize>)> {
        let id = href.strip_prefix('#')?;
        if let Some(s) = self.section(id) {
            return Some((s, None));
        }
        self.sections.iter().find_map(|s| s.blocks.iter().position(|b| b.anchor.as_deref() == Some(id)).map(|i| (s, Some(i))))
    }
    /// Every block whose words hold `query` (any case): (section id, block index), in page order.
    pub fn find(&self, query: &str) -> Vec<(String, usize)> {
        let q = query.trim().to_lowercase();
        if q.is_empty() {
            return Vec::new();
        }
        let mut out = Vec::new();
        for s in &self.sections {
            if s.title.to_lowercase().contains(&q) && s.blocks.is_empty() {
                out.push((s.id.clone(), 0));
            }
            for (i, b) in s.blocks.iter().enumerate() {
                if b.plain().to_lowercase().contains(&q) {
                    out.push((s.id.clone(), i));
                }
            }
        }
        out
    }
    /// The quick start guides: the level-3 sections under `quickstart`.
    #[cfg_attr(not(test), allow(dead_code))]
    pub fn quick_start(&self) -> Vec<&Section> {
        self.sections.iter().filter(|s| s.level == 3 && s.parent == "quickstart").collect()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_shipped_manual_reads_into_its_sections_guides_links_and_commands() {
        let m = Manual::shipped();
        let ids: Vec<&str> = m.sections.iter().filter(|s| s.level == 2).map(|s| s.id.as_str()).collect();
        assert_eq!(ids, ["quickstart", "window", "arrange", "notes", "mix", "devices", "record", "launch", "workflows", "projects", "agents", "customise", "access"]);
        assert_eq!(m.quick_start().len(), 6, "six quick start guides");
        assert_eq!(m.quick_start()[0].title, "Make a first beat");
        let first = &m.quick_start()[0];
        assert!(first.blocks.iter().any(|b| b.item == Some(1)), "an ordered list keeps its numbers");
        assert!(first.blocks.iter().flat_map(|b| b.commands()).any(|c| c == "track.add"), "code spans name commands");
        assert!(m.section("intro").is_some_and(|s| !s.blocks.is_empty()), "the text under the title");
        assert!(m.target("#neutral-track").is_some_and(|(s, i)| s.id == "arrange" || i.is_some()), "a block anchor is found");
        let access = m.section("access").unwrap();
        assert!(access.blocks.iter().flat_map(|b| b.links()).any(|(_, h)| h.contains("accessibility-report")), "the accessibility feedback route");
        assert!(!m.find("loop").is_empty());
        assert!(m.find("   ").is_empty());
        assert!(m.sections.iter().all(|s| s.blocks.iter().all(|b| !b.plain().contains("&gt;"))), "entities decoded");
    }

    #[test]
    fn the_parser_keeps_blocks_spans_and_anchors() {
        let m = parse("<body><h1>T</h1><p class=\"tip\">a &gt; <b>b</b> <code>x.y_z</code> <a href=\"#s\">go</a></p><h2 id=\"s\">S</h2><ul><li>one</li></ul><ol><li>first</li><li id=\"k\">second</li></ol></body>");
        assert_eq!(m.sections.len(), 2);
        let b = &m.sections[0].blocks[0];
        assert!(b.tip);
        assert_eq!(b.plain(), "a > b x.y_z go");
        assert_eq!(b.commands(), ["x.y_z"]);
        assert_eq!(b.links(), [("go".to_string(), "#s".to_string())]);
        let s = &m.sections[1];
        assert_eq!(s.blocks.iter().map(|b| b.item).collect::<Vec<_>>(), [Some(0), Some(1), Some(2)]);
        assert_eq!(m.target("#k").map(|(s, i)| (s.id.clone(), i)), Some(("s".to_string(), Some(2))));
        assert!(!is_command_id("Ctrl+K") && !is_command_id("1.0") && is_command_id("browser.tag.add"));
    }
}
