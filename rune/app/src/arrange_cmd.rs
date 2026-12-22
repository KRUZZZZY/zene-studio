//! W2 commands: the Clip, Track and Navigate menus, their keys and script lines, carried out on the
//! selection through `Engine::arrange_op` (the engine does every edit; one undo step each) or as
//! view state the arranger keeps itself (tools, zoom history, the time range, the clipboard's range).

use rune::TextEdit;

use crate::arrange_model::{ArrOp, Range};
use crate::model::*;
use crate::state::*;

/// The arranger's pointer tool (interface state: the engine's `arrangement.set_tool` needs its own
/// window, so the tool is this UI's).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Tool {
    #[default]
    Select,
    Draw,
    Knife,
    Range,
    /// W8: play from the pressed point while held, the pressed track alone.
    Audition,
    /// W8: a dragged span fills the width; a click zooms in (Alt out).
    Zoom,
    /// W8: a range over empty lanes and a clip's upper half; a move by its lower half.
    Smart,
}

impl Tool {
    pub fn name(self) -> &'static str {
        match self {
            Tool::Select => "Select",
            Tool::Draw => "Draw",
            Tool::Knife => "Knife",
            Tool::Range => "Range",
            Tool::Audition => "Audition",
            Tool::Zoom => "Zoom",
            Tool::Smart => "Smart",
        }
    }
}

/// The arranger's view state and the arrangement panel's typed entries.
#[derive(Default)]
pub struct ArrangeUi {
    pub tool: Tool,
    /// The time range (UI ticks); `tracks` empty is every track.
    pub range: Option<Range>,
    /// The range a copy took (pasted at the play head).
    pub copied: Option<Range>,
    /// Zoom history: extents (points per beat, scroll) behind and ahead, and the last one left.
    pub zoom_back: Vec<(f32, f64)>,
    pub zoom_fwd: Vec<(f32, f64)>,
    pub zoom_prev: Option<(f32, f64)>,
    /// A rubber band or range being dragged in the lanes, `[x0, y0, x1, y1]` in lane points.
    pub band: Option<[f32; 4]>,
    /// The automation parameter shown in the panel (`<plugin>/<index>`).
    pub param: Option<String>,
    pub name_edit: TextEdit,
    pub tempo_edit: TextEdit,
    pub sig_edit: TextEdit,
    pub fade_in_edit: TextEdit,
    pub fade_out_edit: TextEdit,
    pub slip_edit: TextEdit,
    pub loop_edit: TextEdit,
    pub icon_edit: TextEdit,
    pub point_edit: TextEdit,
    /// Fade shape chosen for the next fade edit (the engine's names).
    pub shape: Option<String>,
    /// The clip drag in progress copies (Ctrl held when it began).
    pub copy_drag: bool,
    /// W8: the drawn automation lanes' drags, the Draw tool's shape, follow playback.
    pub auto: crate::auto_lane_view::AutoUi,
    /// W8: a tempo-lane point being dragged (its tick, where it goes, its bpm) and the SMF path.
    pub tempo_drag: Option<(i64, i64, i64)>,
    pub smf_edit: TextEdit,
    /// W8: the "More" column's entries and the crossfade editor (`arrange_extra.rs`, `crossfade.rs`).
    pub extra: crate::arrange_extra::ExtraUi,
    pub xfade: Option<crate::crossfade::XfadeUi>,
    /// W8: the navigator strip is shown.
    pub navigator: bool,
}

#[derive(Clone, Debug, PartialEq)]
pub enum ArrCmd {
    Op(ArrOp),
    TrimStart,
    TrimEnd,
    Repeat,
    TimeScale(f64),
    Transpose(i64),
    ToggleLock,
    LoopClip,
    Polarity,
    Join,
    Consolidate,
    Crossfade,
    SplitAt(&'static str),
    QuantizeClips,
    Reverse,
    FadeIn(i64),
    FadeOut(i64),
    ClearFades,
    AddTrack(&'static str),
    RemoveTrack,
    MoveTrack(i64),
    NextColor,
    ClearColor,
    HideTrack,
    ShowAll,
    LockTrack,
    IntoFolder,
    OutOfFolder,
    Collapse,
    Pin,
    AddMarker,
    Marker(i32),
    SaveLocation,
    SectionFromRange,
    SaveSelection,
    RangeFromLoop,
    RangeFromSelection,
    ClearRange,
    RangeOp(&'static str),
    CopyClips,
    CutClips,
    PasteClips,
    ZoomBack,
    ZoomForward,
    ZoomToggle,
    ZoomLoop,
    ZoomSelection,
    FitTracks,
    Clip(i32),
    Transient(i32),
    Tool(Tool),
    CycleMode(&'static str),
    ToggleMode(&'static str),
    TempoHere,
    ShowPanel,
    Param(Option<String>),
    /// The shape the next fade edit takes (the engine's names).
    FadeShape(Option<String>),
    Link,
    Unlink,
    Formants(bool),
    RecordInto(bool),
    /// W8: fold or unfold a track's automation lanes (the selected track's when `None`).
    FoldLanes(Option<TrackId>),
    /// W8: the next automation mode of a lane (the selected one when `None`).
    LaneMode(Option<TrackId>),
    /// W8: the shape the Draw tool draws on automation lanes.
    DrawShape(Option<String>),
    /// W8: page the arranger with the play head while playing, or not.
    FollowPlayback,
    /// W8: flip the panel's lane over the range (or its points' span): vertically (true) or in time.
    FlipLane(bool),
    /// W8: thin the panel's lane (points within a hundredth of the range of the line through their neighbours).
    ThinLane,
    /// W8: the tempo map from / to a Standard MIDI File at the panel's typed path.
    SmfImport,
    SmfExport,
    /// W8: the arrangement extras (`arrange_extra.rs`) and the crossfade editor.
    Extra(crate::arrange_extra::XCmd),
    /// W13: the Arrangement panel's views (`arr13.rs`).
    W13(crate::arr13::Cmd),
    CrossfadeEditor,
    /// W8: the navigator strip, the engine's transient display, the range's bounce or render.
    Navigator,
    RangeOut(bool),
}

fn num<T: std::str::FromStr>(id: &str, s: Option<&str>) -> Result<T, String> {
    s.ok_or(format!("{id}: missing argument"))?.parse::<T>().map_err(|_| format!("{id}: not a number"))
}

/// Script lines (`arr.*` and the engine's own ids for what has no menu row).
pub fn parse(id: &str, rest: &str) -> Option<Result<ArrCmd, String>> {
    let a: Vec<&str> = rest.split_whitespace().collect();
    let n = |i: usize| num::<i64>(id, a.get(i).copied());
    let c = |i: usize| num::<u32>(id, a.get(i).copied());
    let text = || rest.trim().to_string();
    let r = (|| -> Result<ArrCmd, String> {
        Ok(match id {
            "arr.range" => ArrCmd::Op(ArrOp::Range { op: "noop".into(), range: Range { start: n(0)?, end: n(1)?, tracks: Vec::new() }, at: None }),
            "arr.tool" => ArrCmd::Tool(match rest.trim() { "draw" => Tool::Draw, "knife" => Tool::Knife, "range" => Tool::Range, "audition" => Tool::Audition, "zoom" => Tool::Zoom, "smart" => Tool::Smart, _ => Tool::Select }),
            "marker.add" => ArrCmd::Op(ArrOp::MarkerAdd { tick: n(0)?, name: a[1..].join(" ") }),
            "marker.remove" => ArrCmd::Op(ArrOp::MarkerRemove { id: text() }),
            "marker.jump" => ArrCmd::Op(ArrOp::MarkerJump { id: Some(text()), dir: None }),
            "section.add" => ArrCmd::Op(ArrOp::SectionAdd { start: n(0)?, end: n(1)?, name: a[2..].join(" ") }),
            "location.save" => ArrCmd::Op(ArrOp::LocationSave { name: a[1..].join(" "), tick: n(0)? }),
            "location.recall" => ArrCmd::Op(ArrOp::LocationRecall { name: text() }),
            "selection.apply" => ArrCmd::Op(ArrOp::SelectionApply { name: text() }),
            "clip.set_fade" => ArrCmd::Op(ArrOp::Fade { clip: c(0)?, fade_in: Some(n(1)?), fade_out: Some(n(2)?), in_shape: a.get(3).map(|x| x.to_string()), out_shape: a.get(3).map(|x| x.to_string()) }),
            "clip.slip" => ArrCmd::Op(ArrOp::Slip { clip: c(0)?, offset: n(1)? }),
            "clip.trim" => ArrCmd::Op(ArrOp::Trim { clip: c(0)?, start: n(1)?, end: None }),
            "clip.repeat" => ArrCmd::Op(ArrOp::Repeat { clip: c(0)?, count: n(1)? }),
            "clip.set_transpose" => ArrCmd::Op(ArrOp::Transpose { clip: c(0)?, semitones: n(1)? }),
            "track.add" => ArrCmd::Op(ArrOp::AddTrack { kind: text(), name: "Track".into() }),
            "track.set_color" => ArrCmd::Op(ArrOp::Color { track: c(0)?, color: a.get(1).unwrap_or(&"").to_string() }),
            "track.set_visible" => ArrCmd::Op(ArrOp::Visible { track: c(0)?, on: n(1)? != 0 }),
            "track.move" => ArrCmd::Op(ArrOp::MoveTrack { track: c(0)?, index: n(1)? }),
            "tempo_map.add" => ArrCmd::Op(ArrOp::TempoAdd { tick: n(0)?, bpm: Some(n(1)?), sig: None }),
            "time_sig.set" => ArrCmd::Op(ArrOp::TimeSig { num: n(0)?, den: n(1)? }),
            "automation.param" => ArrCmd::Param(Some(text())),
            "automation.add_point" => ArrCmd::Op(ArrOp::PointAdd { track: c(0)?, param: a.get(1).unwrap_or(&"").to_string(), tick: n(2)?, value: num(id, a.get(3).copied())? }),
            "automation.mode_set" => ArrCmd::Op(ArrOp::AutoMode { track: c(0)?, param: a.get(1).unwrap_or(&"").to_string(), mode: a.get(2).unwrap_or(&"").to_string() }),
            "automation.lane_add" => ArrCmd::Op(ArrOp::LaneAdd { track: c(0)?, param: a.get(1).unwrap_or(&"").to_string() }),
            _ => return Err(String::new()),
        })
    })();
    match r {
        Err(e) if e.is_empty() => None,
        r => Some(r),
    }
}

impl App {
    fn one_clip(&mut self) -> Option<Clip> {
        let c = self.sel.clips().first().and_then(|id| self.project.clip(*id)).cloned();
        if c.is_none() {
            self.status = "Select a clip first".into();
        }
        c
    }
    fn one_track(&mut self) -> Option<Track> {
        let t = self.focus_track().and_then(|id| self.project.track(id)).cloned();
        if t.is_none() {
            self.status = "Select a track first".into();
        }
        t
    }

    /// Send an op to the engine; record its undo step and say what happened.
    pub fn arr_op(&mut self, op: ArrOp) -> bool {
        match self.engine.arrange_op(&self.project, &op) {
            Ok((label, msg)) => {
                if let Some(l) = label {
                    self.record_engine_step(l);
                }
                self.status = msg;
                true
            }
            Err(e) => {
                self.status = format!("Nothing was sent: {e}");
                false
            }
        }
    }

    fn each_clip(&mut self, f: impl Fn(&Clip) -> Option<ArrOp>) {
        let clips: Vec<Clip> = self.sel.clips().iter().filter_map(|id| self.project.clip(*id)).cloned().collect();
        if clips.is_empty() {
            self.status = "Select a clip first".into();
        }
        for c in &clips {
            if let Some(op) = f(c) {
                if !self.arr_op(op) {
                    return;
                }
            }
        }
    }

    fn sel_range(&self) -> Option<Range> {
        let clips: Vec<&Clip> = self.sel.clips().iter().filter_map(|id| self.project.clip(*id)).collect();
        let (lo, hi) = clips.iter().fold((i64::MAX, 0), |(lo, hi), c| (lo.min(c.start), hi.max(c.end())));
        let mut tracks: Vec<TrackId> = Vec::new();
        for c in &clips {
            if !tracks.contains(&c.track) {
                tracks.push(c.track);
            }
        }
        (!clips.is_empty()).then_some(Range { start: lo, end: hi, tracks })
    }

    pub fn remember_zoom(&mut self) {
        let here = (self.ppb, self.scroll);
        self.arr.zoom_back.push(here);
        if self.arr.zoom_back.len() > 64 {
            self.arr.zoom_back.remove(0);
        }
        self.arr.zoom_fwd.clear();
        self.arr.zoom_prev = Some(here);
    }

    pub fn zoom_span(&mut self, start: i64, end: i64) {
        if end <= start {
            self.status = "Nothing to zoom to".into();
            return;
        }
        self.remember_zoom();
        self.ppb = (self.lanes_width() / ((end - start) as f32 / TPB as f32 * 1.05)).clamp(2.5, 160.0);
        self.set_scroll(start as f64);
    }

    fn cycle_mode(&mut self, key: &'static str) {
        let Some(v) = self.engine.arrange() else { return self.status = crate::arrange_model::NO_ENGINE.into() };
        let list = if key == "overlap" { v.enums.overlap.clone() } else { v.enums.ripple.clone() };
        let cur = v.modes[key].as_str().unwrap_or("").to_string();
        if list.is_empty() {
            self.status = "The engine's modes are still being read; try again in a moment".into();
            return;
        }
        let next = list.iter().position(|m| *m == cur).map_or(0, |i| (i + 1) % list.len());
        self.arr_op(ArrOp::Modes { key: key.into(), value: serde_json::json!(list[next]) });
    }

    fn folder_above(&self, t: &Track) -> Option<TrackId> {
        let i = self.project.tracks.iter().position(|x| x.id == t.id)?;
        self.project.tracks[..i].iter().rev().find(|x| self.engine_kind(x.id).is_some()).map(|x| x.id)
    }

    fn engine_kind(&self, id: TrackId) -> Option<String> {
        self.engine.arrange().and_then(|v| v.folders.contains_key(&format!("trk-{id}")).then(|| "folder".to_string()))
    }

    pub fn run_arrange(&mut self, c: ArrCmd) {
        use ArrCmd as A;
        let here = self.position();
        match c {
            A::Op(ArrOp::Range { op, range, .. }) if op == "noop" => self.arr.range = Some(range),
            A::Op(op) => {
                self.arr_op(op);
            }
            A::TrimStart => self.each_clip(|c| (c.start < here && here < c.end()).then_some(ArrOp::Trim { clip: c.id, start: here, end: None })),
            A::TrimEnd => self.each_clip(|c| (c.start < here && here < c.end()).then_some(ArrOp::Trim { clip: c.id, start: c.start, end: Some(here) })),
            A::Repeat => self.each_clip(|c| Some(ArrOp::Repeat { clip: c.id, count: 1 })),
            A::TimeScale(f) => self.each_clip(|c| Some(ArrOp::TimeScale { clip: c.id, factor: f })),
            A::Transpose(d) => {
                let facts = self.engine.arrange().map(|v| v.clips.clone()).unwrap_or_default();
                let tr: Vec<(ClipId, i64)> = self.sel.clips().iter().map(|id| (*id, facts.get(&format!("clip-{id}")).map_or(0, |f| f.transpose))).collect();
                for (id, t) in tr {
                    if !self.arr_op(ArrOp::Transpose { clip: id, semitones: (t + d).clamp(-48, 48) }) { break; }
                }
            }
            A::ToggleLock => {
                let facts = self.engine.arrange().map(|v| v.clips.clone()).unwrap_or_default();
                self.each_clip(|c| Some(ArrOp::LockClip { clip: c.id, on: !facts.get(&format!("clip-{}", c.id)).and_then(|f| f.locked).unwrap_or(false) }));
            }
            A::LoopClip => self.each_clip(|c| Some(ArrOp::Loop { clip: c.id, length: (c.len / 2).max(BAR / 4) })),
            A::Polarity => {
                let facts = self.engine.arrange().map(|v| v.clips.clone()).unwrap_or_default();
                self.each_clip(|c| matches!(c.kind, ClipKind::Audio { .. }).then(|| ArrOp::Polarity { clip: c.id, on: !facts.get(&format!("clip-{}", c.id)).is_some_and(|f| f.inverted) }));
            }
            A::Join => {
                let ids = self.sel.clips().to_vec();
                if ids.len() < 2 { self.status = "Select two or more MIDI clips on one track to join them".into() } else { self.arr_op(ArrOp::Join { clips: ids }); }
            }
            A::Consolidate => {
                if let Some(r) = self.sel_range() {
                    if let Some(c) = self.one_clip() {
                        self.arr_op(ArrOp::Consolidate { track: c.track, start: r.start, end: r.end });
                    }
                }
            }
            A::Crossfade => {
                let mut cs: Vec<Clip> = self.sel.clips().iter().filter_map(|id| self.project.clip(*id)).cloned().collect();
                cs.sort_by_key(|c| c.start);
                if cs.len() != 2 { self.status = "Select the two overlapping audio clips to crossfade".into() } else { self.arr_op(ArrOp::Crossfade { out: cs[0].id, inc: cs[1].id }); }
            }
            A::SplitAt(at) => {
                let known = self.engine.arrange().map(|v| v.enums.split_at.clone()).unwrap_or_default();
                if !known.is_empty() && !known.iter().any(|k| k == at) {
                    self.status = format!("This engine cannot split at {at} (it offers {})", known.join(", "));
                } else {
                    self.each_clip(|c| Some(ArrOp::SplitAt { clip: c.id, at: at.to_string() }));
                }
            }
            A::QuantizeClips => {
                let g = self.grid(false).max(crate::state::ENGINE_TICK);
                let ids = self.sel.clips().to_vec();
                if ids.is_empty() { self.status = "Select a clip first".into() } else { self.arr_op(ArrOp::Quantize { clips: ids, grid: g }); }
            }
            A::Reverse => self.each_clip(|c| matches!(c.kind, ClipKind::Audio { .. }).then(|| ArrOp::Reverse { clip: c.id })),
            A::FadeIn(t) => { let s = self.arr.shape.clone(); self.each_clip(|c| Some(ArrOp::Fade { clip: c.id, fade_in: Some(t.min(c.len)), fade_out: None, in_shape: s.clone(), out_shape: None })) }
            A::FadeOut(t) => { let s = self.arr.shape.clone(); self.each_clip(|c| Some(ArrOp::Fade { clip: c.id, fade_in: None, fade_out: Some(t.min(c.len)), in_shape: None, out_shape: s.clone() })) }
            A::ClearFades => self.each_clip(|c| Some(ArrOp::Fade { clip: c.id, fade_in: Some(0), fade_out: Some(0), in_shape: None, out_shape: None })),
            A::AddTrack(kind) => self.add_track(kind.to_string()),
            A::RemoveTrack => {
                if let Some(t) = self.one_track() {
                    if self.arr_op(ArrOp::RemoveTrack { track: t.id }) {
                        self.clear_selection();
                    }
                }
            }
            A::MoveTrack(d) => {
                if let Some(t) = self.one_track() {
                    let i = self.project.tracks.iter().filter(|x| x.kind.is_lane()).position(|x| x.id == t.id).unwrap_or(0) as i64;
                    let n = self.project.tracks.iter().filter(|x| x.kind.is_lane()).count() as i64;
                    if i + d < 0 || i + d >= n { self.status = "The track is already at that end".into() } else { self.arr_op(ArrOp::MoveTrack { track: t.id, index: i + d }); }
                }
            }
            A::NextColor => { if let Some(t) = self.one_track() { self.arr_op(ArrOp::Color { track: t.id, color: crate::arrange_model::TRACK_HEX[(t.color + 1) % 8].into() }); } }
            A::ClearColor => { if let Some(t) = self.one_track() { self.arr_op(ArrOp::Color { track: t.id, color: String::new() }); } }
            A::HideTrack => { if let Some(t) = self.one_track() { if self.arr_op(ArrOp::Visible { track: t.id, on: false }) { self.clear_selection(); } } }
            A::ShowAll => { self.arr_op(ArrOp::ShowAll); }
            A::LockTrack => {
                if let Some(t) = self.one_track() {
                    let on = !self.engine.arrange().and_then(|v| v.locked_tracks.get(&format!("trk-{}", t.id)).copied()).unwrap_or(false);
                    self.arr_op(ArrOp::LockTrack { track: t.id, on });
                }
            }
            A::IntoFolder => {
                if let Some(t) = self.one_track() {
                    match self.folder_above(&t) { Some(f) => { self.arr_op(ArrOp::Folder { track: t.id, folder: Some(f) }); } None => self.status = "There is no folder track above this track (Track > Add Folder Track makes one)".into() }
                }
            }
            A::OutOfFolder => { if let Some(t) = self.one_track() { self.arr_op(ArrOp::Folder { track: t.id, folder: None }); } }
            A::Collapse | A::Pin => {
                if let Some(t) = self.one_track() {
                    let key = format!("trk-{}", t.id);
                    match self.engine.arrange().and_then(|v| v.folders.get(&key).copied()) {
                        Some(collapsed) if c == A::Collapse => { self.arr_op(ArrOp::Collapse { folder: t.id, on: !collapsed }); }
                        Some(_) => { self.arr_op(ArrOp::Pin { folder: t.id, on: true }); }
                        None => self.status = "That is not a folder track".into(),
                    }
                }
            }
            A::AddMarker => { let n = self.arr.name_edit.text.trim().to_string(); self.arr_op(ArrOp::MarkerAdd { tick: here, name: n }); }
            // From the engine's own play position (the UI's may still be catching up with a jump).
            A::Marker(d) => { self.arr_op(ArrOp::MarkerJump { id: None, dir: Some(d) }); }
            A::SaveLocation => { let n = self.arr.name_edit.text.trim().to_string(); let n = if n.is_empty() { format!("Bar {}", here / BAR + 1) } else { n }; self.arr_op(ArrOp::LocationSave { name: n, tick: here }); }
            A::SectionFromRange => match self.arr.range.clone() {
                Some(r) => { let n = self.arr.name_edit.text.trim().to_string(); self.arr_op(ArrOp::SectionAdd { start: r.start, end: r.end, name: if n.is_empty() { "Section".into() } else { n } }); }
                None => self.status = "Set a range first (Range tool, or Navigate > Range from Loop)".into(),
            },
            A::SaveSelection => { let n = self.arr.name_edit.text.trim().to_string(); let n = if n.is_empty() { "Selection".into() } else { n }; let clips = self.sel.clips().to_vec(); self.arr_op(ArrOp::SelectionSave { name: n, clips }); }
            A::RangeFromLoop => match self.project.loop_region { Some(l) => { self.arr.range = Some(Range { start: l.start, end: l.end, tracks: Vec::new() }); self.status = "Range: the loop region, every track".into(); } None => self.status = "There is no loop region".into() },
            A::RangeFromSelection => match self.sel_range() { Some(r) => self.arr.range = Some(r), None => self.status = "Select clips first".into() },
            A::ClearRange => self.arr.range = None,
            A::RangeOp(op) => match self.arr.range.clone() {
                Some(r) if op == "consolidate" => self.consolidate_range(&r),
                Some(r) => { self.arr_op(ArrOp::Range { op: op.into(), range: r, at: Some(here) }); }
                None => self.status = "Set a range first (Range tool, or Navigate > Range from Loop)".into(),
            },
            A::CopyClips | A::CutClips => match self.sel_range() {
                Some(r) => {
                    if self.arr_op(ArrOp::Range { op: "copy".into(), range: r.clone(), at: None }) {
                        self.arr.copied = Some(r);
                        if c == A::CutClips { self.run(crate::command::Command::DeleteSelection); }
                        self.status = format!("{} the selected clips (the engine's clipboard: everything inside their span on their tracks)", if c == A::CutClips { "Cut" } else { "Copied" });
                    }
                }
                None => self.status = "Select clips first".into(),
            },
            A::PasteClips => match self.arr.copied.clone() {
                Some(r) => { self.arr_op(ArrOp::Range { op: "paste".into(), range: r, at: Some(here) }); }
                None => self.status = "Nothing copied yet".into(),
            },
            A::ZoomBack => match self.arr.zoom_back.pop() {
                Some(z) => { self.arr.zoom_fwd.push((self.ppb, self.scroll)); self.arr.zoom_prev = Some((self.ppb, self.scroll)); self.ppb = z.0; self.set_scroll(z.1); }
                None => self.status = "Nothing earlier in the zoom history".into(),
            },
            A::ZoomForward => match self.arr.zoom_fwd.pop() {
                Some(z) => { self.arr.zoom_back.push((self.ppb, self.scroll)); self.arr.zoom_prev = Some((self.ppb, self.scroll)); self.ppb = z.0; self.set_scroll(z.1); }
                None => self.status = "Nothing later in the zoom history".into(),
            },
            A::ZoomToggle => match self.arr.zoom_prev {
                Some(z) => { let now = (self.ppb, self.scroll); self.arr.zoom_back.push(now); self.arr.zoom_prev = Some(now); self.ppb = z.0; self.set_scroll(z.1); }
                None => self.status = "No earlier zoom to swap with yet".into(),
            },
            A::ZoomLoop => match self.project.loop_region { Some(l) => self.zoom_span(l.start, l.end), None => self.status = "There is no loop region".into() },
            A::ZoomSelection => match self.arr.range.clone().or_else(|| self.sel_range()) { Some(r) => self.zoom_span(r.start, r.end), None => self.status = "Select clips or a range first".into() },
            A::FitTracks => self.fit_tracks_exact(),
            A::Clip(d) => self.step_clip(d),
            A::Transient(d) => { self.arr_op(ArrOp::NextTransient { dir: d }); }
            A::Tool(t) => { self.arr.tool = t; self.status = format!("Tool: {}", t.name()); }
            A::CycleMode(k) => self.cycle_mode(k),
            A::ToggleMode(k) => {
                let on = self.engine.arrange().map(|v| v.modes[k].as_bool().unwrap_or(false));
                match on { Some(on) => { self.arr_op(ArrOp::Modes { key: k.into(), value: serde_json::json!(!on) }); } None => self.status = crate::arrange_model::NO_ENGINE.into() }
            }
            A::TempoHere => {
                let bpm = self.project.tempo.round() as i64;
                self.arr_op(ArrOp::TempoAdd { tick: here, bpm: Some(bpm), sig: None });
            }
            A::ShowPanel => { self.show_dock = true; self.dock_tab = DockTab::Arrange; }
            A::Param(p) => self.arr.param = p,
            A::Link => {
                let ids = self.sel.clips().to_vec();
                if ids.len() < 2 { self.status = "Select the clip to share (first) and the clips to link to it".into() } else { self.arr_op(ArrOp::Link { clip: ids[0], clips: ids[1..].to_vec() }); }
            }
            A::Unlink => self.each_clip(|c| Some(ArrOp::Unlink { clip: c.id })),
            A::Formants(k) => self.each_clip(|c| matches!(c.kind, ClipKind::Audio { .. }).then_some(ArrOp::Formants { clip: c.id, keep: k })),
            A::RecordInto(on) => self.each_clip(|c| matches!(c.kind, ClipKind::Audio { .. }).then_some(ArrOp::RecordInto { clip: c.id, on })),
            A::SmfImport | A::SmfExport => { self.smf(c == A::SmfImport); }
            A::Extra(x) => self.run_extra(x),
            A::W13(x) => self.run_w13(x),
            A::CrossfadeEditor => self.open_crossfade(),
            A::Navigator => { self.arr.navigator = !self.arr.navigator; self.status = format!("Navigator {}", if self.arr.navigator { "shown" } else { "hidden" }); }
            A::RangeOut(render) => self.range_out(render),
            A::FoldLanes(_) | A::LaneMode(_) | A::DrawShape(_) | A::FollowPlayback | A::FlipLane(_) | A::ThinLane => self.run_lanes(&c),
            A::FadeShape(sh) => {
                self.status = format!("Fade shape for the next fade: {}", sh.as_deref().unwrap_or("the clip's own"));
                self.arr.shape = sh;
            }
        }
    }

    fn add_track(&mut self, kind: String) {
        let types = self.engine.arrange().map(|v| v.enums.track_types.clone()).unwrap_or_default();
        if !types.is_empty() && !types.contains(&kind) {
            self.status = format!("This engine has no {kind} track (it offers {})", types.join(", "));
            return;
        }
        let name = match kind.as_str() { "sample" => "Audio", "instrument" => "Instrument", "folder" => "Folder", "automation" => "Automation", "pattern" => "Pattern", _ => "Track" };
        self.arr_op(ArrOp::AddTrack { kind, name: name.into() });
    }

    fn step_clip(&mut self, d: i32) {
        let cur = self.sel.clips().first().and_then(|id| self.project.clip(*id)).cloned();
        let track = cur.as_ref().map(|c| c.track).or(self.focus_track());
        let Some(track) = track else { return self.status = "Select a clip or a track first".into() };
        let mut on: Vec<&Clip> = self.project.clips.iter().filter(|c| c.track == track).collect();
        on.sort_by_key(|c| c.start);
        let i = cur.and_then(|c| on.iter().position(|x| x.id == c.id));
        let next = match (i, d > 0) {
            (Some(i), true) => on.get(i + 1),
            (Some(i), false) => i.checked_sub(1).and_then(|j| on.get(j)),
            (None, _) => on.first(),
        };
        match next.map(|c| c.id) {
            Some(id) => self.select_clip(id, false),
            None => self.status = format!("No clip {} on this track", if d > 0 { "after this one" } else { "before this one" }),
        }
    }
}
