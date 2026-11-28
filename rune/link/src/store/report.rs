//! What a structural clip edit changed, as the engine reports it (Q050-520, `docs/CLIP-CHANGE-REPORT.md`
//! in the engine tree): replies and `project_changed` events of `clip.move/resize/trim/split/...`,
//! `range.*`, `arrangement.nudge` and `control.undo/redo/history_jump` carry
//!
//! ```json
//! "changes": {"created": [..], "removed": [..], "modified": [..],
//!             "states": {"clip-31": ["trk-9", 3292, 92, 96]}, "tracks": {"created": [], "removed": []}}
//! ```
//!
//! `states` maps every created and modified clip to `[track, position, length, start_offset]`, so the
//! store applies the edit without rereading the track: drop `removed`, upsert `states`. An event line
//! too long for the engine's bound first drops `states` (`states_omitted`: the ids remain, so the
//! store rereads exactly those clips' tracks) and then the whole report (`changes_omitted`: counts
//! only). A reply is never cut.

use std::collections::BTreeMap;

use serde_json::Value;

use super::model::{EClip, EProject};

/// One clip's four facts as `states` gives them.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ClipFacts {
    pub track: String,
    pub start: i64,
    pub length: i64,
    pub offset: i64,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Report {
    pub created: Vec<String>,
    pub removed: Vec<String>,
    pub modified: Vec<String>,
    /// Ordered, so applying is deterministic.
    pub states: BTreeMap<String, ClipFacts>,
    /// `states` was dropped to fit an event line: the ids are all there is.
    pub states_omitted: bool,
    pub tracks_created: Vec<String>,
    pub tracks_removed: Vec<String>,
}

/// What reading `v["changes"]` found.
#[derive(Clone, Debug, PartialEq)]
pub enum Found {
    /// No `changes` field at all (a command outside the declared set, or an engine before Q050-520).
    Absent,
    /// The report was replaced by counts (`changes_omitted`): only a reread can say what changed.
    Omitted,
    Report(Report),
}

fn ids(v: &Value) -> Vec<String> {
    v.as_array().into_iter().flatten().filter_map(|x| x.as_str().map(String::from)).collect()
}

/// Read the `changes` report of a reply or an event.
pub fn parse(v: &Value) -> Found {
    let c = &v["changes"];
    if v["changes_omitted"] == true || c["changes_omitted"] == true || (c.is_object() && c.get("counts").is_some() && c.get("created").is_none()) {
        return Found::Omitted;
    }
    if !c.is_object() {
        return Found::Absent;
    }
    let mut r = Report { created: ids(&c["created"]), removed: ids(&c["removed"]), modified: ids(&c["modified"]), ..Default::default() };
    r.states_omitted = c["states_omitted"] == true || v["states_omitted"] == true;
    if let Some(m) = c["states"].as_object() {
        for (id, s) in m {
            let a = s.as_array();
            let field = |i: usize| a.and_then(|a| a.get(i));
            let (Some(track), Some(start), Some(length)) = (field(0).and_then(Value::as_str), field(1).and_then(Value::as_i64), field(2).and_then(Value::as_i64)) else {
                // A state of a shape this client does not know: treat the report as ids only.
                r.states_omitted = true;
                continue;
            };
            r.states.insert(id.clone(), ClipFacts { track: track.to_string(), start, length, offset: field(3).and_then(Value::as_i64).unwrap_or(0) });
        }
    }
    // Every created or modified clip must have a state, or the report cannot be applied alone.
    if r.created.iter().chain(&r.modified).any(|id| !r.states.contains_key(id)) {
        r.states_omitted = true;
    }
    if let Some(t) = c.get("tracks") {
        r.tracks_created = ids(&t["created"]);
        r.tracks_removed = ids(&t["removed"]);
    }
    Found::Report(r)
}

impl Report {
    /// Nothing was created, removed or modified.
    pub fn is_empty(&self) -> bool {
        self.created.is_empty() && self.removed.is_empty() && self.modified.is_empty() && self.tracks_created.is_empty() && self.tracks_removed.is_empty()
    }
    /// Every clip id the report names.
    pub fn named(&self) -> impl Iterator<Item = &String> {
        self.created.iter().chain(&self.removed).chain(&self.modified)
    }
    /// The tracks whose clips it touched (from the states, and from `p` for removed clips).
    pub fn tracks(&self, p: &EProject) -> Vec<String> {
        let mut out: Vec<String> = self.states.values().map(|s| s.track.clone()).collect();
        for id in self.named() {
            if let Some(c) = p.clip(id) {
                out.push(c.track.clone());
            }
        }
        out.sort();
        out.dedup();
        out
    }
}

/// What applying a report left for the store to read: never the tracks' clip lists, only the
/// facts `states` does not carry.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Applied {
    /// Clips the store had not known: their name, kind, mute and source come from `clip.get_state`.
    pub unknown: Vec<String>,
    /// MIDI clips whose notes may have changed (created, or cut by a split or a trim).
    pub notes: Vec<String>,
}

/// The clip kind a track of `kind` holds (`clip.list`'s names).
pub fn clip_kind_for(track_kind: &str) -> &'static str {
    match track_kind {
        "sample" => "audio",
        "instrument" => "midi",
        _ => "other",
    }
}

/// Apply `r` to `p`: drop `removed`, upsert `states`. `hint` names a created clip the caller can
/// describe (the half of a split, a copy, an imported file): `(kind, name)`. `content` says whether
/// the command could change what is inside a modified clip (a split or trim cuts notes; a move or a
/// resize does not).
pub fn apply(r: &Report, p: &mut EProject, hint: &dyn Fn(&str) -> Option<(String, String)>, content: bool) -> Applied {
    let mut out = Applied::default();
    for id in &r.removed {
        p.remove_clip(id);
    }
    for (id, s) in &r.states {
        let created = r.created.contains(id);
        match p.clip_mut(id) {
            Some(c) => {
                c.track = s.track.clone();
                c.start = s.start;
                c.length = s.length.max(1);
                if c.kind == "midi" && (created || content) {
                    out.notes.push(id.clone());
                }
            }
            None => {
                let track_kind = p.track(&s.track).map(|t| t.kind.clone()).unwrap_or_default();
                let (kind, name, known) = match hint(id) {
                    Some((k, n)) => (k, n, true),
                    None => (clip_kind_for(&track_kind).to_string(), String::new(), false),
                };
                if kind == "midi" {
                    out.notes.push(id.clone());
                }
                p.clips.push(EClip { id: id.clone(), track: s.track.clone(), start: s.start, length: s.length.max(1), kind, name });
                if !known {
                    out.unknown.push(id.clone());
                }
            }
        }
        p.clip_states.entry(id.clone()).or_default().offset = s.offset;
    }
    p.sort_clips();
    out
}

#[cfg(test)]
mod tests {
    use serde_json::json;

    use super::*;
    use crate::store::model::ETrack;

    fn proj() -> EProject {
        let mut p = EProject::default();
        p.tracks.push(ETrack { id: "trk-1".into(), name: "A".into(), kind: "sample".into(), channel: None, muted: false, soloed: false, instrument: String::new(), index: 0, ..Default::default() });
        p.tracks.push(ETrack { id: "trk-2".into(), name: "B".into(), kind: "sample".into(), channel: None, muted: false, soloed: false, instrument: String::new(), index: 1, ..Default::default() });
        for (id, s) in [("clip-3", 0), ("clip-4", 192), ("clip-5", 384)] {
            p.clips.push(EClip { id: id.into(), track: "trk-1".into(), start: s, length: 192, kind: "audio".into(), name: id.into() });
        }
        p
    }

    #[test]
    fn a_move_over_neighbours_is_applied_from_the_report_alone() {
        let mut p = proj();
        // clip-3 moved to 288 under trim: clip-4 trimmed at its tail, clip-5's head cut.
        let reply = json!({"clip": "clip-3", "position": 288, "changes": {"created": [], "removed": [], "modified": ["clip-3", "clip-4", "clip-5"],
            "states": {"clip-3": ["trk-1", 288, 192, 0], "clip-4": ["trk-1", 192, 96, 0], "clip-5": ["trk-1", 480, 96, 96]}}});
        let Found::Report(r) = parse(&reply) else { panic!() };
        assert!(!r.states_omitted);
        let a = apply(&r, &mut p, &|_| None, false);
        assert_eq!(a, Applied::default());
        let facts: Vec<(&str, i64, i64)> = p.clips.iter().map(|c| (c.id.as_str(), c.start, c.length)).collect();
        assert_eq!(facts, [("clip-4", 192, 96), ("clip-3", 288, 192), ("clip-5", 480, 96)]);
        assert_eq!(p.clip_states["clip-5"].offset, 96);
    }

    #[test]
    fn created_and_removed_clips_and_unknown_ids() {
        let mut p = proj();
        let ev = json!({"changes": {"created": ["clip-9"], "removed": ["clip-4"], "modified": [], "states": {"clip-9": ["trk-2", 0, 48, 0]}}});
        let Found::Report(r) = parse(&ev) else { panic!() };
        let a = apply(&r, &mut p, &|_| None, false);
        assert!(p.clip("clip-4").is_none());
        let c = p.clip("clip-9").unwrap();
        assert_eq!((c.track.as_str(), c.kind.as_str()), ("trk-2", "audio"), "the kind follows the track's type");
        assert_eq!(a.unknown, ["clip-9"], "its name and mute come from clip.get_state");
        let hinted = apply(&r, &mut proj(), &|id| (id == "clip-9").then(|| ("audio".to_string(), "kick".to_string())), false);
        assert!(hinted.unknown.is_empty());
    }

    #[test]
    fn omitted_states_and_omitted_reports_are_told_apart() {
        let ev = json!({"changes": {"created": [], "removed": [], "modified": ["clip-3"], "states_omitted": true}});
        let Found::Report(r) = parse(&ev) else { panic!() };
        assert!(r.states_omitted);
        assert_eq!(parse(&json!({"changes_omitted": true, "changes": {"counts": {"created": 1, "removed": 0, "modified": 400}}})), Found::Omitted);
        assert_eq!(parse(&json!({"clip": "clip-3"})), Found::Absent);
        // A created clip without a state cannot be applied alone either.
        let Found::Report(r) = parse(&json!({"changes": {"created": ["clip-9"], "removed": [], "modified": [], "states": {}}})) else { panic!() };
        assert!(r.states_omitted);
    }
}
