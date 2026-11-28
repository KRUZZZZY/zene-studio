//! UI edits to engine edits (Q050-507): the difference between the UI's model and the model the
//! engine link last showed it (`shadow`) becomes `zene_link::store::Change`s, sent without waiting
//! and shown at once as overlays by the store.
//!
//! An edit that cannot go out yet is deferred, not dropped: its object's engine id is not known
//! (the track or clip it belongs to was just created and the engine has not answered), or too many
//! edits are unanswered (backpressure). The new shadow then keeps the old version of that object,
//! so the same difference is offered again next frame.
//!
//! What the control surface cannot express is recorded as a gap and left to the next projection,
//! which shows the engine's state (an honest revert): track colour, fractional tempo.
//!
//! Structural clip edits go out once, at the end of a gesture, as the engine's own commands: a
//! move (`clip.move`, with `track` for another track of the same type: the clip keeps its id), a
//! resize, a head cut (`clip.trim`), a delete. The engine applies its overlap rule as the user set
//! it (`arrangement.modes`) and answers what that did to the neighbours; the UI never trims them
//! itself (Q050-509 removed the Phase 0 emulation that forced the overlap mode to `free` and sent
//! the UI's own trims). Split, duplicate and file import are the engine's commands too
//! (`engine::Intent`), sent by `zene` rather than derived from a model difference.
//!
//! Note edits (Q050-510) commit once at a gesture's end too, by default: the engine journals every
//! `note.edit` as a step of its own (it declares no coalescing for it; measured: 30 streamed calls,
//! 30 undo steps, and its journal keeps 100), so a streamed 600-frame drag would be 600 undo steps
//! and would push the user's earlier history out of the journal. The contract (§2.3.2) says a drag
//! commits once. `ZENE_STREAM_NOTES=1` streams them for measurement: at most one `note.edit` per
//! clip in flight, the newest values replacing what waited (the difference is taken again each
//! frame), so a fast drag cannot build a queue.

use zene_link::Connection;
use zene_link::store::{Change, NoteData, NoteEdit, ProjectStore};

use crate::model::*;
use crate::zene_view::*;

pub struct Sync<'a> {
    pub store: &'a mut ProjectStore,
    pub conn: &'a Connection,
    pub maps: &'a ViewMaps,
    pub gaps: &'a mut Vec<String>,
    /// Every request sent, with its edit (for the UI's history steps).
    pub sent_log: &'a mut Vec<(u64, Change)>,
    pub sent: usize,
    pub deferred: usize,
    /// A gesture is in progress and notes stream (`ZENE_STREAM_NOTES=1`): at most one `note.edit`
    /// per clip in flight.
    pub stream_gate: bool,
    /// A gesture streams faders and pans: at most one request in flight per control; a newer value
    /// waits (the shadow keeps the old one, so the newest is offered next frame) instead of queuing.
    pub coalesce: bool,
}

impl Sync<'_> {
    fn gap(&mut self, what: &str) {
        if !self.gaps.iter().any(|g| g == what) {
            self.gaps.push(what.to_string());
        }
    }

    /// Send; false if it must wait (backpressure or a broken connection).
    fn send(&mut self, c: Change) -> bool {
        match self.store.send(self.conn, c.clone()) {
            Ok(id) => {
                self.sent += 1;
                self.sent_log.push((id, c));
                true
            }
            Err(_) => false,
        }
    }

    fn resolve(&self, ui: u32, mapped: Option<&str>) -> Option<String> {
        // A recreated or new object: the store knows its engine id once the engine named it.
        self.store.resolved(ui).map(String::from).or_else(|| mapped.map(String::from)).filter(|id| !id.starts_with('~'))
    }
    fn track_eid(&self, id: TrackId) -> Option<String> {
        self.resolve(id, self.maps.track(id))
    }
    fn clip_eid(&self, id: ClipId) -> Option<String> {
        self.resolve(id, self.maps.clip(id).map(|c| c.0))
    }
    fn note_eid(&self, id: NoteId) -> Option<String> {
        self.resolve(id, self.maps.note(id))
    }

    /// Send what differs between `shadow` and `ui`; returns the new shadow.
    pub fn run(&mut self, shadow: &Project, ui: &Project, hold_clips: bool, hold_notes: bool) -> Project {
        // While a gesture moves clips (or notes), their geometry (and notes) stay as the engine has
        // them: only what is heard during a drag (faders, pan, mute, solo, tempo) goes out (S2).
        let ui = if hold_clips || hold_notes { held(shadow, ui, hold_clips, hold_notes) } else { ui.clone() };
        let mut next = ui.clone();
        self.tempo(shadow, &ui, &mut next);
        self.loop_region(shadow, &ui, &mut next);
        self.tracks(shadow, &ui, &mut next);
        self.clips(shadow, &ui, &mut next);
        next
    }

    fn tempo(&mut self, shadow: &Project, ui: &Project, next: &mut Project) {
        if (ui.tempo - shadow.tempo).abs() <= 1e-3 {
            return;
        }
        // The command layer only makes whole BPM in engine mode (TempoRule::ENGINE); anything else
        // reaching here (a script) is recorded, and the engine's own refusal reverts it.
        if ui.tempo.fract().abs() > 1e-3 {
            self.gap("transport.set_tempo takes whole BPM; a fractional tempo reached the sync and was rounded");
        }
        if !self.send(Change::Tempo { bpm: ui.tempo.round() as i64 }) {
            next.tempo = shadow.tempo;
            self.deferred += 1;
        }
    }

    /// The loop: one `transport.loop_set` with all three fields; a gesture's frames are held, so a
    /// ruler drag commits once at its end.
    fn loop_region(&mut self, shadow: &Project, ui: &Project, next: &mut Project) {
        let Some(l) = ui.loop_region.filter(|_| ui.loop_region != shadow.loop_region) else { return };
        if shadow.loop_region.is_none() {
            self.gap("this engine reports no loop (no transport.loop_get); the loop cannot be set");
            next.loop_region = None;
            return;
        }
        if !self.send(Change::Loop { enabled: l.enabled, start: to_engine(l.start), end: to_engine(l.end) }) {
            next.loop_region = shadow.loop_region;
            self.deferred += 1;
        }
    }

    fn tracks(&mut self, shadow: &Project, ui: &Project, next: &mut Project) {
        for t in &ui.tracks {
            match shadow.track(t.id) {
                None if t.kind.is_editable_lane() => {
                    let kind = if t.kind == TrackKind::Instrument { "instrument" } else { "sample" };
                    let instrument = (t.kind == TrackKind::Instrument).then(|| "tripleoscillator".to_string());
                    if !self.send(Change::TrackAdd { local: t.id, kind: kind.into(), name: t.name.clone(), instrument }) {
                        next.tracks.retain(|x| x.id != t.id);
                        self.deferred += 1;
                    }
                }
                None => {}
                Some(o) if o != t => {
                    let t = &self.streamed(o, t);
                    if !self.track_fields(o, t) {
                        if let Some(x) = next.track_mut(t.id) {
                            *x = o.clone();
                        }
                        self.deferred += 1;
                    } else if let Some(x) = next.track_mut(t.id) {
                        *x = t.clone();
                    }
                }
                Some(_) => {}
            }
        }
        for o in shadow.tracks.iter().filter(|o| ui.track(o.id).is_none()) {
            if !o.kind.is_lane() {
                self.gap("removing a bus or the master from the UI is not supported; it stays");
                continue;
            }
            let sent = self.track_eid(o.id).is_some_and(|trk| self.send(Change::TrackRemove { track: trk }));
            if !sent {
                next.tracks.push(o.clone());
                self.deferred += 1;
            }
        }
    }

    /// `t` with a streamed volume or pan held back while that control's previous request is still
    /// unanswered (S2: faders stream; one request in flight per control, the newest value wins).
    fn streamed(&mut self, o: &Track, t: &Track) -> Track {
        let mut t = t.clone();
        let Some(ch) = self.maps.channel(t.id).filter(|_| self.coalesce) else { return t };
        if o.volume_db != t.volume_db && self.store.pending(|c| matches!(c, Change::ChannelVolume { channel, .. } if channel == ch)) {
            t.volume_db = o.volume_db;
            self.deferred += 1;
        }
        if o.pan != t.pan && self.store.pending(|c| matches!(c, Change::ChannelPan { channel, .. } if channel == ch)) {
            t.pan = o.pan;
            self.deferred += 1;
        }
        t
    }

    /// The changed fields of one track or strip; false if it must wait.
    fn track_fields(&mut self, o: &Track, t: &Track) -> bool {
        let lane = t.kind.is_lane();
        let trk = if lane { self.track_eid(t.id) } else { None };
        if lane && trk.is_none() {
            return false; // not named by the engine yet
        }
        let ch = self.maps.channel(t.id).map(String::from);
        let mut changes = Vec::new();
        if o.name != t.name {
            match (&trk, &ch) {
                (Some(trk), _) => changes.push(Change::TrackName { track: trk.clone(), name: t.name.clone() }),
                (None, Some(ch)) => changes.push(Change::ChannelName { channel: ch.clone(), name: t.name.clone() }),
                _ => {}
            }
        }
        if o.mute != t.mute {
            match (&trk, &ch) {
                (Some(trk), _) => changes.push(Change::TrackMute { track: trk.clone(), muted: t.mute }),
                (None, Some(ch)) => changes.push(Change::ChannelMute { channel: ch.clone(), muted: t.mute }),
                _ => {}
            }
        }
        if o.solo != t.solo {
            match (&trk, &ch) {
                (Some(trk), _) => changes.push(Change::TrackSolo { track: trk.clone(), soloed: t.solo }),
                (None, Some(ch)) => changes.push(Change::ChannelSolo { channel: ch.clone(), soloed: t.solo }),
                _ => {}
            }
        }
        if o.volume_db != t.volume_db || o.pan != t.pan {
            match &ch {
                Some(ch) => {
                    if o.volume_db != t.volume_db {
                        changes.push(Change::ChannelVolume { channel: ch.clone(), volume: db_to_gain(t.volume_db) });
                    }
                    if o.pan != t.pan {
                        changes.push(Change::ChannelPan { channel: ch.clone(), pan: t.pan as f64 });
                    }
                }
                None => self.gap("a track without a mixer channel of its own has no fader or pan; nothing was sent"),
            }
        }
        if o.color != t.color {
            self.gap("track colour is a palette index in the UI; not forwarded (track.set_color takes a colour value)");
        }
        changes.into_iter().all(|c| self.send(c))
    }

    fn clips(&mut self, shadow: &Project, ui: &Project, next: &mut Project) {
        // Removals first, so a recreated neighbour never collides with what it replaces.
        for o in shadow.clips.iter().filter(|o| ui.clip(o.id).is_none()) {
            let ok = match (self.clip_eid(o.id), self.track_eid(o.track)) {
                (Some(clip), Some(track)) => self.send(Change::ClipDelete { clip, track }),
                _ => false,
            };
            if !ok {
                next.clips.push(o.clone());
                self.deferred += 1;
            }
        }
        for c in &ui.clips {
            let ok = match shadow.clip(c.id) {
                None => self.add_clip(c),
                Some(o) if o != c => self.update_clip(o, c, next),
                Some(_) => true,
            };
            if !ok {
                match shadow.clip(c.id) {
                    Some(o) => {
                        if let Some(x) = next.clip_mut(c.id) {
                            *x = o.clone();
                        }
                    }
                    None => next.clips.retain(|x| x.id != c.id),
                }
                self.deferred += 1;
            }
        }
    }

    /// A new MIDI clip the UI made (an audio clip only ever comes from a file: `engine::Intent`).
    fn add_clip(&mut self, c: &Clip) -> bool {
        let Some(track) = self.track_eid(c.track) else { return false };
        let (start, length) = (to_engine(c.start), to_engine(c.len).max(1));
        match &c.kind {
            ClipKind::Midi { notes } => {
                let notes = notes.iter().map(|n| (n.id, note_data(n))).collect();
                self.send(Change::ClipAdd { local: c.id, track, start, length, name: c.name.clone(), notes, muted: c.muted })
            }
            ClipKind::Audio { .. } => {
                // Shown until the next projection takes it away: the engine has no such clip.
                let _ = length;
                self.gap("an audio clip can only be made from a file (the browser); a UI-made audio clip was not sent");
                true
            }
            ClipKind::Other { .. } => true,
        }
    }

    fn update_clip(&mut self, o: &Clip, c: &Clip, next: &mut Project) -> bool {
        let Some(cid) = self.clip_eid(c.id) else { return false };
        let Some(track) = self.track_eid(o.track) else { return false };
        // Another track of the same type: `clip.move {track}` (Q050-521) keeps the clip's id and all
        // its state; the engine refuses another type, and the refusal reverts the view.
        let to = if o.track != c.track {
            match self.track_eid(c.track) {
                Some(t) => Some(t),
                None => return false,
            }
        } else {
            None
        };
        let offset = |k: &ClipKind| if let ClipKind::Audio { offset, .. } = k { *offset } else { 0 };
        let mut changes = Vec::new();
        if offset(&o.kind) != offset(&c.kind) && o.end() == c.end() {
            // The head was cut (the overlap rule): start, length and source offset move together.
            changes.push(Change::ClipTrim { clip: cid.clone(), track: track.clone(), start: to_engine(c.start) });
        } else {
            if o.start != c.start || to.is_some() {
                changes.push(Change::ClipMove { clip: cid.clone(), track: track.clone(), to: to.clone(), start: to_engine(c.start) });
            }
            if o.len != c.len {
                changes.push(Change::ClipResize { clip: cid.clone(), track: track.clone(), length: to_engine(c.len).max(1) });
            }
        }
        if o.gain_db != c.gain_db {
            changes.push(Change::ClipGain { clip: cid.clone(), gain_db: c.gain_db as f64 });
        }
        if o.muted != c.muted {
            changes.push(Change::ClipMute { clip: cid.clone(), muted: c.muted });
        }
        if o.name != c.name {
            changes.push(Change::ClipRename { clip: cid.clone(), name: c.name.clone() });
        }
        if !changes.into_iter().all(|ch| self.send(ch)) {
            return false;
        }
        if let (ClipKind::Midi { notes: on }, ClipKind::Midi { notes: cn }) = (&o.kind, &c.kind) {
            if on != cn {
                let kept = self.notes(&cid, on, cn);
                if let Some(ClipKind::Midi { notes }) = next.clip_mut(c.id).map(|x| &mut x.kind) {
                    *notes = kept;
                }
            }
        }
        true
    }

    /// Note differences inside one clip. Returns the notes the new shadow should hold: the UI's,
    /// except notes whose change had to wait, which keep their old version.
    fn notes(&mut self, cid: &str, old: &[Note], new: &[Note]) -> Vec<Note> {
        if self.stream_gate && self.store.note_edit_pending(cid) {
            // Streaming: the clip's previous note.edit is unanswered; this frame's values wait and
            // the next frame's replace them.
            self.deferred += 1;
            return old.to_vec();
        }
        let mut keep: Vec<Note> = new.to_vec();
        let mut gone = Vec::new();
        for o in old.iter().filter(|o| !new.iter().any(|n| n.id == o.id)) {
            match self.note_eid(o.id) {
                Some(e) => gone.push(e),
                None => {
                    keep.push(*o);
                    self.deferred += 1;
                }
            }
        }
        let mut edits = Vec::new();
        for n in new {
            let Some(o) = old.iter().find(|o| o.id == n.id) else { continue };
            if o == n {
                continue;
            }
            let Some(nid) = self.note_eid(n.id) else {
                if let Some(k) = keep.iter_mut().find(|k| k.id == n.id) {
                    *k = *o;
                }
                self.deferred += 1;
                continue;
            };
            let mut e = NoteEdit { note: nid, ..Default::default() };
            if o.start != n.start { e.position = Some(to_engine(n.start)); }
            if o.len != n.len { e.length = Some(to_engine(n.len).max(1)); }
            if o.pitch != n.pitch { e.key = Some(n.pitch as i64); }
            if o.vel != n.vel { e.velocity = Some(vel_to_engine(n.vel)); }
            edits.push(e);
        }
        let added: Vec<(u32, NoteData)> = new.iter().filter(|n| !old.iter().any(|o| o.id == n.id)).map(|n| (n.id, note_data(n))).collect();
        let mut ok = true;
        if !gone.is_empty() {
            ok &= self.send(Change::NoteRemove { clip: cid.to_string(), notes: gone });
        }
        if !edits.is_empty() {
            // Changed notes travel as one note.edit: one command (and one undo step) per frame of a drag.
            ok &= self.send(Change::NoteEdit { clip: cid.to_string(), edits });
        }
        if !added.is_empty() {
            ok &= self.send(Change::NoteAdd { clip: cid.to_string(), notes: added });
        }
        if !ok {
            self.deferred += 1;
            return old.to_vec();
        }
        keep
    }
}

fn note_data(n: &Note) -> NoteData {
    NoteData { position: to_engine(n.start), length: to_engine(n.len).max(1), key: n.pitch as i64, velocity: vel_to_engine(n.vel) }
}

/// `ui` with what a gesture holds back as `shadow` has it: (`clips`) every clip whose geometry
/// changed or that appeared or went, and the loop; (`notes`) every MIDI clip's notes.
fn held(shadow: &Project, ui: &Project, clips: bool, notes: bool) -> Project {
    let mut p = ui.clone();
    if clips {
        p.loop_region = shadow.loop_region;
    }
    p.clips = shadow
        .clips
        .iter()
        .map(|sc| match ui.clip(sc.id) {
            Some(c) if !clips || (c.start == sc.start && c.len == sc.len && c.track == sc.track) => {
                let mut x = c.clone();
                if notes && c.is_midi() {
                    x.kind = sc.kind.clone();
                }
                x
            }
            _ => sc.clone(),
        })
        .collect();
    if !clips {
        // Clips the gesture made or removed go out as usual (only notes are held).
        p.clips.extend(ui.clips.iter().filter(|c| shadow.clip(c.id).is_none()).cloned());
        p.clips.retain(|c| ui.clip(c.id).is_some());
    }
    p
}
