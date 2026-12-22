//! The engine's content library as the browser shows it (Q050-509): items in the engine's own terms
//! (a file's path, a plug-in's name), what kind each is, and the facts the engine reports about it.
//! Platform-independent data; `zene_library` fills it from a real engine. The demo keeps its own
//! made-up library (`demo::LIBRARY`); nothing here is ever demo data.

/// What an item is, as far as the engine distinguishes it: `browser.query`'s `kind` (audio, midi,
/// preset, project) and `plugin.list`'s instruments. The engine does not tell loops from one-shots,
/// so neither does the browser.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum LibKind {
    Instrument,
    Preset,
    Audio,
    Midi,
    Project,
    Other,
}

impl LibKind {
    /// The chips, in order, with the `browser.query` kind each asks for (`None`: `plugin.list`).
    pub const CHIPS: [LibKind; 4] = [LibKind::Instrument, LibKind::Audio, LibKind::Midi, LibKind::Preset];

    pub fn from_engine(kind: &str) -> LibKind {
        match kind {
            "audio" | "sample" => LibKind::Audio,
            "midi" => LibKind::Midi,
            "preset" => LibKind::Preset,
            "project" => LibKind::Project,
            _ => LibKind::Other,
        }
    }
    /// The `kind` argument of `browser.query` for this chip.
    pub fn query_kind(self) -> Option<&'static str> {
        match self {
            LibKind::Audio => Some("audio"),
            LibKind::Midi => Some("midi"),
            LibKind::Preset => Some("preset"),
            LibKind::Project => Some("project"),
            LibKind::Instrument | LibKind::Other => None,
        }
    }
    pub fn label(self) -> &'static str {
        match self {
            LibKind::Instrument => "Instrument",
            LibKind::Preset => "Preset",
            LibKind::Audio => "Audio",
            LibKind::Midi => "MIDI",
            LibKind::Project => "Project",
            LibKind::Other => "Other",
        }
    }
    pub fn chip(self) -> &'static str {
        match self {
            LibKind::Instrument => "Instruments",
            LibKind::Preset => "Presets",
            LibKind::Audio => "Audio",
            LibKind::Midi => "MIDI",
            LibKind::Project => "Projects",
            LibKind::Other => "Other",
        }
    }
    /// What goes on the timeline from it, and onto which lanes.
    pub fn lane(self) -> Option<crate::model::TrackKind> {
        match self {
            LibKind::Audio => Some(crate::model::TrackKind::Audio),
            LibKind::Midi | LibKind::Instrument | LibKind::Preset => Some(crate::model::TrackKind::Instrument),
            LibKind::Project | LibKind::Other => None,
        }
    }
}

#[derive(Clone, Debug, PartialEq)]
pub struct LibItem {
    /// Stable within a library: the path, or `plugin:<name>` for an instrument.
    pub key: String,
    pub name: String,
    pub kind: LibKind,
    pub path: Option<String>,
    /// The plug-in name `track.add {instrument}` takes.
    pub plugin: Option<String>,
    pub duration_s: Option<f64>,
    /// The file's size, when the engine reports it (it does not report a length without probing).
    pub size_bytes: Option<u64>,
    pub tempo: Option<f64>,
    pub key_name: Option<String>,
    pub tags: Vec<String>,
    /// Why it cannot be used, as the engine said (an unreadable file, a plug-in that does not load).
    pub problem: Option<String>,
}

impl LibItem {
    /// One line of facts: kind, length, tempo, key, as far as the engine reported them.
    pub fn meta(&self) -> String {
        let mut m = self.kind.label().to_string();
        if let Some(d) = self.duration_s.filter(|d| *d > 0.0) {
            m.push_str(&format!(" · {}", duration_text(d)));
        } else if let Some(b) = self.size_bytes {
            m.push_str(&format!(" · {}", if b < 1024 * 1024 { format!("{:.1} KB", b as f64 / 1024.0) } else { format!("{:.1} MB", b as f64 / 1048576.0) }));
        }
        if let Some(t) = self.tempo {
            m.push_str(&format!(" · {t:.0} bpm"));
        }
        if let Some(k) = &self.key_name {
            m.push_str(&format!(" · {k}"));
        }
        m
    }
    /// What adding it does, for refusals and the drop ghost.
    pub fn accepts(&self, lane: Option<crate::model::TrackKind>) -> Result<(), String> {
        if let Some(p) = &self.problem {
            return Err(format!("{} cannot be added: {p}", self.name));
        }
        match (self.kind, lane) {
            (LibKind::Project | LibKind::Other, _) => Err(format!("{} is a {}: open it from the File menu; it does not go on a track", self.name, self.kind.label().to_lowercase())),
            (_, None) => Ok(()),
            (LibKind::Instrument | LibKind::Preset, Some(_)) => Err(format!("{} makes a new instrument track: drop it below the last track (an existing track's instrument is not replaced here)", self.name)),
            (k, Some(l)) if Some(l) == k.lane() => Ok(()),
            (k, Some(l)) => Err(format!("{} clip cannot go on {} track: {} goes on {} tracks", article(k.label()), lane_name(l), self.name, lane_name(k.lane().unwrap_or(l)))),
        }
    }
}

fn article(w: &str) -> String {
    if w.starts_with(['A', 'E', 'I', 'O', 'U', 'M']) { format!("An {w}") } else { format!("A {w}") }
}

fn lane_name(k: crate::model::TrackKind) -> &'static str {
    match k {
        crate::model::TrackKind::Audio => "audio",
        crate::model::TrackKind::Instrument => "instrument",
        _ => "this kind of",
    }
}

pub fn duration_text(secs: f64) -> String {
    if secs < 10.0 { format!("{secs:.1} s") } else if secs < 60.0 { format!("{secs:.0} s") } else { format!("{}:{:02}", (secs / 60.0) as u64, (secs % 60.0) as u64) }
}

/// The browser's filter: search text, one kind chip, one tag, one root.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct LibFilter {
    pub text: String,
    pub kind: Option<LibKind>,
    pub tag: Option<String>,
    pub root: Option<String>,
}

impl LibFilter {
    pub fn is_empty(&self) -> bool {
        self.text.trim().is_empty() && self.kind.is_none() && self.tag.is_none() && self.root.is_none()
    }
}

/// What the browser shows of the library, as the engine answered it.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct LibView {
    /// (id, name, exists) of `browser.roots`.
    pub roots: Vec<(String, String, bool)>,
    /// (tag, files carrying it) of `browser.tags`.
    pub tags: Vec<(String, u64)>,
    pub items: Vec<LibItem>,
    /// How many match in all (`matched`), when the engine said.
    pub matched: Option<usize>,
    /// A page is being read.
    pub loading: bool,
    /// More pages remain.
    pub more: bool,
    /// The last query's failure, as the engine said it.
    pub error: Option<String>,
    /// The file the engine is previewing (from its reply; nothing is audible with a Dummy device).
    pub previewing: Option<String>,
    /// Per item key: why its last use failed, as the engine said.
    pub failures: Vec<(String, String)>,
    /// Per audio path: its overview, min/max pairs (`sample.peaks` by path), or `None` while it is read.
    pub art: Vec<(String, Option<std::sync::Arc<[f32]>>)>,
    /// Bumped whenever any of this changed.
    pub version: u64,
}

impl LibView {
    pub fn failure(&self, key: &str) -> Option<&str> {
        self.failures.iter().find(|f| f.0 == key).map(|f| f.1.as_str())
    }
    pub fn art(&self, path: &str) -> Option<&std::sync::Arc<[f32]>> {
        self.art.iter().find(|a| a.0 == path).and_then(|a| a.1.as_ref())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::model::TrackKind;

    fn item(kind: LibKind) -> LibItem {
        LibItem { key: "k".into(), name: "Thing".into(), kind, path: None, plugin: None, duration_s: Some(2.0), size_bytes: None, tempo: Some(120.0), key_name: Some("A".into()), tags: Vec::new(), problem: None }
    }

    #[test]
    fn lanes_refuse_what_they_cannot_hold_with_a_reason() {
        assert!(item(LibKind::Audio).accepts(Some(TrackKind::Audio)).is_ok());
        assert!(item(LibKind::Audio).accepts(None).is_ok(), "empty space makes a new track");
        let e = item(LibKind::Midi).accepts(Some(TrackKind::Audio)).unwrap_err();
        assert!(e.contains("cannot go on audio track") && e.contains("instrument tracks"), "{e}");
        assert!(item(LibKind::Instrument).accepts(Some(TrackKind::Instrument)).is_err());
        assert!(item(LibKind::Project).accepts(None).is_err());
        let broken = LibItem { problem: Some("bad header".into()), ..item(LibKind::Audio) };
        assert!(broken.accepts(None).unwrap_err().contains("bad header"));
        assert_eq!(item(LibKind::Audio).meta(), "Audio · 2.0 s · 120 bpm · A");
    }
}
