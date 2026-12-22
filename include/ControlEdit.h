/*
 * ControlEdit.h - shared helpers for the notes / clips / tracks command groups
 *                 of the agent control surface (SPEC-zene-studio.md A11-A16).
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 */

#ifndef LMMS_CONTROL_EDIT_H
#define LMMS_CONTROL_EDIT_H

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QVector>

#include "ControlVocabulary.h" // the shared schema + id vocabulary
#include "Track.h" // Track::Type, for trackTypeNameOf() and the ClipRef ids
#include "lmms_export.h"

namespace lmms
{

class Clip;
class MidiClip;
class Note;
class SampleClip;
class TrackContainer;
struct ControlResult;

namespace control
{

// The JSON-schema helpers and the id formatters (objectSchema,
// stringProperty, clipId, noteId, ...) live in ControlVocabulary.h - one
// definition for the whole surface. See that header's comment for why.

// ---------------------------------------------------------------------------
// Stable ids (AGENT-TOOLING.md #4, SPEC-stable-ids.md): trk-<n> / clip-<n> /
// note-<n>. The grammar is fixed; the id formatters live in ControlVocabulary.h.
//
// trk-<n>   THE STABLE TRACK ID. The number is assigned when the Track object is
//           created and it keeps it until the track is deleted, is written to the
//           project file as an `id` attribute on the track's own element, and is
//           resolved by matching Track::id() - never by position. So a cached
//           trk-7 still names the same track after a sibling is added or removed,
//           and a trk-<n> that names no live track is a typed not_found. The
//           project-scoped counter behind it is `next-id` on the project root
//           (see ProjectIds.h).
// clip-<n>  PERSISTENT (slice 2). The number is assigned when the Clip object is
//           created (Clip::id()), is written to the project file as an `id`
//           ATTRIBUTE on the clip's own element, and is resolved by matching
//           Clip::id() - never by arrangement ordinal any more. So a cached
//           clip-4 still names the same clip after a sibling clip is inserted,
//           deleted, split, reordered or undone, and after a save/open cycle.
//           Arrangement ORDER is still what arrangement.get_state reports the
//           clips in; it is no longer what the id means.
// note-<n>  PERSISTENT (slice 2). The number is assigned when the Note object is
//           created (Note::id()), is written to the project file as an `id`
//           ATTRIBUTE on the <note> element, and is resolved by matching
//           Note::id() - never by the note's index in the clip's list (the list
//           addNote() keeps sorted by position and rearrangeAllNotes() re-sorts).
//           The index is still an index for positional arguments; it is no
//           longer an address.
// ---------------------------------------------------------------------------
QString clipId(int id);
QString noteId(int id);
//! Wire name of a track type ("instrument", "pattern", ...).
QString trackTypeNameOf(Track::Type type);

//! One addressable clip: the clip itself, its track, and both ids.
struct ClipRef
{
	Clip* clip = nullptr;
	Track* track = nullptr;
	int trackIndex = -1;    //!< index of the owning track in the song
	int indexInTrack = -1;  //!< index of the clip in its track's clip vector
	//! clip-<id>: the clip's PERSISTENT id (Clip::id()), not its arrangement
	//! ordinal (slice 2). The two are different numbers and neither is derived
	//! from the other - `enumerateClips()` still returns the refs in arrangement
	//! order, and this field is what that clip's id IS.
	int id = -1;
};

//! Every clip of the song, in arrangement order (the enumeration clip-<n> uses).
QVector<ClipRef> enumerateClips();

//! Resolve "trk-<n>"; nullptr with \p error filled when it does not exist.
Track* resolveTrack(const QString& id, ControlResult* error);
//! resolveTrack, and when the song has no such track, the Pattern Editor's own tracks (the PatternStore) as well: the
//! ids pattern.get_state lists. For the commands that act on the track OBJECT alone (its mute, solo, name, state); a
//! command that moves, removes or restructures a track keeps resolveTrack, whose refusal names the Pattern Editor.
//! \p inPatternEditor, when given, says which container the track is in.
Track* resolveSongOrPatternTrack(const QString& id, ControlResult* error, bool* inPatternEditor = nullptr);
//! One of a track's own knobs, by the name track.param_list gives it; nullptr with @a error filled when there is none.
AutomatableModel* trackKnob(const QString& track, const QString& name, ControlResult* error);
//! The other way round: the name of \p track's own knob \p model; empty when it is none of them.
QString trackKnobName(Track* track, const AutomatableModel* model);
//! Resolve "clip-<n>"; false with \p error filled when it does not exist.
bool resolveClip(const QString& id, ClipRef* ref, ControlResult* error);
//! Resolve a clip that carries notes. Refused (typed) when the clip's track is
//! not an instrument track, i.e. when there is no MidiClip to edit.
MidiClip* resolveMidiClip(const QString& id, ClipRef* ref, ControlResult* error);
//! resolveMidiClip, and when the song has no such clip, the Pattern Editor's own tracks (the PatternStore) as well:
//! their clips are what a pattern plays, and pattern.get_state names them. For the commands that read or edit a
//! clip's NOTES only; \p ref->trackIndex is -1 for a PatternStore clip, whose track is not a song track.
MidiClip* resolveNoteClip(const QString& id, ClipRef* ref, ControlResult* error);
//! Resolve "note-<n>" inside \p clip; \p index receives the note's index.
Note* resolveNote(MidiClip* clip, const QString& id, int* index, ControlResult* error);

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
QJsonObject clipState(const ClipRef& ref);
QJsonObject noteState(const Note* note, int index);
//! The piano-roll view of one clip: the clip itself plus every note of it.
QJsonObject rollState(const ClipRef& ref);

// ---------------------------------------------------------------------------
// Selection. The GUI keeps its selection in views (QGraphicsItem state), which
// is not part of the project model and is not serialized, so the control surface
// keeps its own: it survives across commands, is reported by roll.get_state and
// arrangement.get_state, and never touches the document. UI-thread only, like
// every handler.
// ---------------------------------------------------------------------------
void selectClip(const QString& id);
QString selectedClipId();
//! Records the selected note identities, read from \a midiClip at \a indices
//! (out-of-range ones are dropped). The store holds note ids, not positions, so
//! a later removal or re-sort cannot make it name a different note.
void selectNotes(const QString& clip, const MidiClip& midiClip, const QVector<int>& indices);
bool noteSelected(const QString& clip, const MidiClip& midiClip, int index);
QVector<int> selectedNoteIndices(const QString& clip, const MidiClip& midiClip);

//! One track as the get_states report it (shared by arrangement.get_state and
//! the track commands' transaction snapshots).
LMMS_EXPORT QJsonObject trackEditState(Track* track, int index);

// ---------------------------------------------------------------------------
// Structural helpers (SPEC A16 deliverable 5)
//
// A created or deleted Track has no live object a journal checkpoint could
// restore, so its inverse is the OPERATION. These two helpers are that
// operation, and they are the product's own: removeTrack takes the view down
// first (TrackContainerView::deleteTrackView's order) and restoreTrackFromXml
// is the call TrackContainer::loadSettings makes.
// ---------------------------------------------------------------------------
//! Removes \a track the way the product does: the view first (deleting the
//! track directly leaves its TrackView pointing at freed memory, measured as a
//! SIGSEGV right after track.remove answered), then the track. A guiless
//! instance has no view and deletes the track.
LMMS_EXPORT void removeTrack(Track* track);

//! 0.5.0 L03 (WF-074): whether @a track's record route is armed (track.set_arm), for the header's arm button.
LMMS_EXPORT bool trackRecordArmed(const Track* track);
//! The input channel the route @a track armed records, or -1 when the track is not record-armed.
LMMS_EXPORT int trackRecordInputChannel(const Track* track);

//! Captures \a track's own serialized state as XML, for the inverse of
//! track.remove. False when the XML would exceed \a maxChars: a TRUNCATED
//! track is a corrupt track, so the caller must refuse rather than record a
//! snapshot it cannot restore.
LMMS_EXPORT bool captureTrackXml(const Track* track, QString* xml, int maxChars);

//! Recreates a track from XML captured by captureTrackXml, through the same
//! Track::create(element, container) the project loader uses. nullptr when the
//! XML does not parse or names no track element.
LMMS_EXPORT Track* restoreTrackFromXml(const QString& xml, TrackContainer* container);

//! Rune W2: a fade shape as a schema enum (the names fadeShapeName() writes), not only in description text.
LMMS_EXPORT QJsonObject fadeShapeProperty();

//! Rune W2: a clip's lock (its own and its track's) and its content loop, the fields clipState() and clip.list
//! report: locked, track_locked, loop_ticks, loop_start_frame, loop_frames, loop_offset_frames.
LMMS_EXPORT void insertClipLockAndLoop(QJsonObject* entry, const Clip* clip, const Track* track);

/*! Empty when \a clip's own journal state can put its SOURCE back - what a command
 *  that REPLACES that source needs from the Clip checkpoint it takes; otherwise the
 *  refusal sentence saying why it cannot.
 *
 *  A Clip checkpoint restores the clip by re-reading what SampleClip::saveSettings
 *  wrote: the `src` path of a file-backed clip, or the `data` Base64 of an embedded
 *  one. SampleBuffer::toBase64() answers an EMPTY string for frames past what the
 *  container can hold (Qt 5: INT_MAX / 4 * 3 bytes, near 1.6 GiB of stereo float;
 *  Qt 6: 3/16 of qsizetype), and SampleClip::loadSettings then builds an empty
 *  buffer - so the edit would restore silence while its transaction said reversible.
 *  A compressed file imported from the temporary folder becomes an EMBEDDED clip
 *  (its path would dangle), which is how a buffer that large reaches a clip at all.
 *  A file-backed clip's `src` carries no such bound and is never refused.
 *
 *  Callers check this BEFORE taking the checkpoint (SPEC A11: a refused call has
 *  written nothing), which is also what keeps the one-step rule honest. */
LMMS_EXPORT QString sourceCheckpointRefusal(const SampleClip& clip);

/*! TEST SEAM. While set, sourceCheckpointRefusal() reports that the source cannot be
 *  captured, exactly as it does for one past the container bound - a buffer no test
 *  build can allocate. A production path never sets it. */
LMMS_EXPORT void setSourceCheckpointCaptureFailsForTest(bool fails);

// ---------------------------------------------------------------------------
// SPEC A16 transactions
// ---------------------------------------------------------------------------
//! A clip's take-lane tag - defined in ControlCommandsComp.cpp, the value's one owner.
void assignTakeLane(Clip* clip, int lane);

//! The private "__transaction" payload a mutating handler returns; the registry
//! records it and strips it from the wire result.
QJsonObject transactionPayload(const QJsonObject& before, const QString& inverseOp,
	const QJsonObject& inverseArgs, bool reversible, const QString& mechanism);

//! Q050-521: clip.move's `track` - moves the clip in \p ref to \p destination (a DIFFERENT track) at
//! \p target, keeping its id and state; refused typed, writing nothing, for a track of another type
//! or a locked clip the overlap mode would trim. \p ref's clip is deleted: do not use it afterwards.
//! Defined in ControlCommandsClipState.cpp.
ControlResult moveClipToTrack(const ClipRef& ref, Track* destination, tick_t target);

//! Q050-521: the solo-aware mute fields every track report carries beside `muted`/`soloed`:
//! `muted_by_solo` and `muted_own` (include/ControlRuneLinkRules.h, soloReport). Defined in
//! ControlEditSupport.cpp.
LMMS_EXPORT void insertSoloFields(QJsonObject* entry, const Track* track);

} // namespace control

} // namespace lmms

#endif // LMMS_CONTROL_EDIT_H
