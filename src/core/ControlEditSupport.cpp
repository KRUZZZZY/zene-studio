/*
 * ControlEditSupport.cpp - shared helpers of the notes / clips / tracks command
 *                          groups (SPEC-zene-studio.md A11-A16).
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

#include "ControlEdit.h"

#include "ControlVocabulary.h"

#include <algorithm>
#include <atomic>
#include <cstddef>

#include <QDomDocument>
#include <QDomElement>

#include "Clip.h"
#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "ControlRuneLinkRules.h"
#include "DataFile.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "MidiClip.h"
#include "Note.h"
#include "NoteConditions.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "PatternStore.h"
#include "Song.h"
#include "SongEditor.h"
#include "TrackContainer.h"
#include "TrackFolder.h"
#include "TrackView.h"
#include "EditLocks.h"

namespace lmms
{

using namespace control;  // the shared vocabulary lives in ControlVocabulary.h

namespace control
{

// ---------------------------------------------------------------------------
// schemas
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// track types (the id formatters moved to ControlVocabulary.cpp, 2026-09-12)
// ---------------------------------------------------------------------------

QString trackTypeNameOf(Track::Type type)
{
	// A TABLE indexed by the enum, not a switch: the complexity ratchet counts every `case`, and a name
	// per type is data. The static_assert makes a new Track::Type fail the build until it has a name.
	static const char* const names[] = {"instrument", "pattern", "sample", "event", "video", "automation",
		"hidden_automation", "folder", "neutral"};
	static_assert(sizeof(names) / sizeof(names[0]) == static_cast<std::size_t>(Track::Type::Count),
		"every Track::Type needs a name");
	const int index = static_cast<int>(type);
	if (index < 0 || index >= static_cast<int>(Track::Type::Count)) { return QStringLiteral("unknown"); }
	return QString::fromLatin1(names[index]);
}

namespace
{

//! One entry of a track's clips, in the order clip-<n> enumerates them.
struct ClipOrder
{
	tick_t position = 0;
	int indexInTrack = 0;
};

QVector<ClipOrder> clipOrderOf(Track* track)
{
	QVector<ClipOrder> order;
	for (int c = 0; c < track->numOfClips(); ++c)
	{
		order.append(ClipOrder{track->getClip(c)->startPosition().getTicks(), c});
	}
	// Arrangement order: position first, the track's own order on a tie.
	std::stable_sort(order.begin(), order.end(),
		[](const ClipOrder& a, const ClipOrder& b) { return a.position < b.position; });
	return order;
}

} // namespace

QVector<ClipRef> enumerateClips()
{
	QVector<ClipRef> refs;
	const TrackContainer::TrackList& tracks = Engine::getSong()->tracks();
	for (int t = 0; t < static_cast<int>(tracks.size()); ++t)
	{
		Track* track = tracks[t];
		for (const ClipOrder& entry : clipOrderOf(track))
		{
			ClipRef ref;
			ref.clip = track->getClip(entry.indexInTrack);
			ref.track = track;
			ref.trackIndex = t;
			ref.indexInTrack = entry.indexInTrack;
			// The clip's PERSISTENT id, not its ordinal in this enumeration
			// (SPEC-stable-ids.md slice 2). The vector is still returned in
			// arrangement order - callers that want the order read it off the
			// sequence - but the id a caller is told is the clip's own.
			ref.id = ref.clip->id();
			refs.append(ref);
		}
	}
	return refs;
}

// ---------------------------------------------------------------------------
// resolution
// ---------------------------------------------------------------------------

namespace
{

//! The Pattern Editor's own track with the id \a wanted (the PatternStore's), or nullptr.
Track* patternEditorTrack(int wanted)
{
	const TrackContainer* store = Engine::patternStore();
	if (wanted < 0 || store == nullptr) { return nullptr; }
	for (Track* track : store->tracks())
	{
		if (track->id() == wanted) { return track; }
	}
	return nullptr;
}

} // namespace

Track* resolveTrack(const QString& id, ControlResult* error)
{
	const int wanted = idToIndex(id, QStringLiteral("trk-"));
	if (wanted < 0)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'%1' is not a track id of the form trk-<n>").arg(id));
		return nullptr;
	}
	// Resolve the OBJECT the id names. Since SPEC-stable-ids.md the number is the
	// track's creation-assigned id (Track::id()), not its position in the
	// container, so adding or removing a sibling cannot move it (the defect of
	// section 1.2(a)). There is deliberately NO positional fallback: every Track
	// carries an id from construction, so a fallback could only ever resolve a
	// stale position - exactly the silent mis-resolution this change removes.
	// A well-formed id naming no live track is the typed not_found below.
	Song* song = Engine::getSong();
	if (song == nullptr)
	{
		*error = ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("no track %1 (there is no song)").arg(id));
		return nullptr;
	}
	const TrackContainer::TrackList& tracks = song->tracks();
	for (Track* track : tracks)
	{
		if (track->id() == wanted) { return track; }
	}
	if (patternEditorTrack(wanted) != nullptr)
	{
		// Rune W3: the id is real, the track is not the song's. Say so, instead of "no track".
		*error = ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("%1 is a Pattern Editor track, not a song track: this command addresses the song's tracks "
				"(the song has %2). track.get_state, track.rename, track.set_mute and track.set_solo reach a Pattern "
				"Editor track; pattern.track_remove removes one").arg(id).arg(tracks.size()));
		return nullptr;
	}
	*error = ControlResult::failure(ControlErrorKind::NotFound,
		QStringLiteral("no track %1 (the song has %2)").arg(id).arg(tracks.size()));
	return nullptr;
}

Track* resolveSongOrPatternTrack(const QString& id, ControlResult* error, bool* inPatternEditor)
{
	if (inPatternEditor != nullptr) { *inPatternEditor = false; }
	if (Track* track = resolveTrack(id, error)) { return track; }
	// One id counter for every track of the project (SPEC-stable-ids.md R1): an id the song does not have cannot be
	// mistaken for one of the store's.
	Track* track = patternEditorTrack(idToIndex(id, QStringLiteral("trk-")));
	if (track == nullptr) { return nullptr; }
	if (inPatternEditor != nullptr) { *inPatternEditor = true; }
	*error = ControlResult();
	return track;
}

bool resolveClip(const QString& id, ClipRef* ref, ControlResult* error)
{
	const int wanted = idToIndex(id, QStringLiteral("clip-"));
	if (wanted < 0)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'%1' is not a clip id of the form clip-<n>").arg(id));
		return false;
	}
	// Resolve the OBJECT the id names. Since SPEC-stable-ids.md slice 2 the
	// number is the clip's creation-assigned id (Clip::id()), not its ordinal
	// in arrangement order, so adding, deleting, splitting, moving or undoing a
	// sibling clip cannot move it (the defect the undo lane measured: a deleted
	// track's clip came back as clip-0 where it had been clip-1). There is
	// deliberately NO positional fallback, for the reason resolveTrack() gives:
	// every clip carries an id from construction, so a fallback could only ever
	// resolve a stale position. A well-formed id naming no live clip is the
	// typed not_found below.
	const QVector<ClipRef> refs = enumerateClips();
	for (const ClipRef& candidate : refs)
	{
		if (candidate.id == wanted)
		{
			*ref = candidate;
			return true;
		}
	}
	*error = ControlResult::failure(ControlErrorKind::NotFound,
		QStringLiteral("no clip %1 (the song has %2)").arg(id).arg(refs.size()));
	return false;
}

MidiClip* resolveMidiClip(const QString& id, ClipRef* ref, ControlResult* error)
{
	if (!resolveClip(id, ref, error)) { return nullptr; }
	auto* midiClip = dynamic_cast<MidiClip*>(ref->clip);
	if (midiClip == nullptr)
	{
		// Honest refusal, not an empty success: only a MidiClip owns a note list.
		// A PatternClip (pattern track) or a SampleClip is a real clip with a real
		// id, but there is nothing in it for the piano roll to edit.
		*error = ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("%1 has no note list: it sits on a %2 track, and the piano roll "
				"edits MIDI clips (an instrument track's clip)").arg(id,
				trackTypeNameOf(ref->track->type())));
		return nullptr;
	}
	return midiClip;
}

MidiClip* resolveNoteClip(const QString& id, ClipRef* ref, ControlResult* error)
{
	if (MidiClip* clip = resolveMidiClip(id, ref, error)) { return clip; }
	const int wanted = idToIndex(id, QStringLiteral("clip-"));
	const TrackContainer* store = Engine::patternStore();
	if (wanted < 0 || store == nullptr) { return nullptr; }
	// One id counter for every clip of the project (SPEC-stable-ids.md R1): a clip the song did not have cannot be
	// mistaken for one of the store's.
	for (Track* track : store->tracks())
	{
		const auto& clips = track->getClips();
		for (int i = 0; i < static_cast<int>(clips.size()); ++i)
		{
			auto* midiClip = dynamic_cast<MidiClip*>(clips[i]);
			if (midiClip == nullptr || midiClip->id() != wanted) { continue; }
			*ref = ClipRef{midiClip, track, -1, i, wanted};
			*error = ControlResult();
			return midiClip;
		}
	}
	return nullptr;
}

Note* resolveNote(MidiClip* clip, const QString& id, int* index, ControlResult* error)
{
	const int wanted = idToIndex(id, QStringLiteral("note-"));
	if (wanted < 0)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'%1' is not a note id of the form note-<n>").arg(id));
		return nullptr;
	}
	// Resolve the OBJECT the id names (Note::id(), SPEC-stable-ids.md slice 2),
	// not the note's index in the clip's list. The list is kept sorted by
	// position and rearrangeAllNotes() re-sorts after an edit, so an index is
	// the least stable address in the document - which is why the note family
	// was deliberately last. `index` is still filled, because callers need the
	// POSITION for the selection helpers; it is no longer the address.
	const NoteVector& notes = clip->notes();
	for (int i = 0; i < static_cast<int>(notes.size()); ++i)
	{
		if (notes[i]->id() == wanted)
		{
			*index = i;
			return notes[i];
		}
	}
	*error = ControlResult::failure(ControlErrorKind::NotFound,
		QStringLiteral("no note %1 (the clip has %2)").arg(id).arg(notes.size()));
	return nullptr;
}

// ---------------------------------------------------------------------------
// selection
// ---------------------------------------------------------------------------

namespace
{

QString s_selectedClip;
QString s_noteSelectionClip;
//! Note::id() values, not note-list positions: an id travels with its note
//! through a removal or a re-sort, a position names whichever note slides into it.
QVector<int> s_selectedNoteIds;

} // namespace

void selectClip(const QString& id)
{
	s_selectedClip = id;
}

QString selectedClipId()
{
	return s_selectedClip;
}

void selectNotes(const QString& clip, const MidiClip& midiClip, const QVector<int>& indices)
{
	QVector<int> kept;
	for (int index : indices)
	{
		if (index >= 0 && index < static_cast<int>(midiClip.notes().size()))
		{
			kept.append(midiClip.notes()[index]->id());
		}
	}
	std::sort(kept.begin(), kept.end());
	kept.erase(std::unique(kept.begin(), kept.end()), kept.end());
	s_noteSelectionClip = clip;
	s_selectedNoteIds = kept;
}

bool noteSelected(const QString& clip, const MidiClip& midiClip, int index)
{
	return s_noteSelectionClip == clip && index >= 0
		&& index < static_cast<int>(midiClip.notes().size())
		&& s_selectedNoteIds.contains(midiClip.notes()[index]->id());
}

QVector<int> selectedNoteIndices(const QString& clip, const MidiClip& midiClip)
{
	QVector<int> indices;
	if (s_noteSelectionClip != clip) { return indices; }
	for (int index = 0; index < static_cast<int>(midiClip.notes().size()); ++index)
	{
		if (s_selectedNoteIds.contains(midiClip.notes()[index]->id())) { indices.append(index); }
	}
	return indices;
}

// ---------------------------------------------------------------------------
// state
// ---------------------------------------------------------------------------

QJsonObject clipState(const ClipRef& ref)
{
	QJsonObject entry;
	entry.insert(QStringLiteral("id"), clipId(ref.id));
	entry.insert(QStringLiteral("track"), trackIdOf(ref.track));
	entry.insert(QStringLiteral("index_in_track"), ref.indexInTrack);
	entry.insert(QStringLiteral("name"), ref.clip->name());
	entry.insert(QStringLiteral("position"), ref.clip->startPosition().getTicks());
	entry.insert(QStringLiteral("length"), ref.clip->length().getTicks());
	entry.insert(QStringLiteral("muted"), ref.clip->isMuted());
	entry.insert(QStringLiteral("auto_resize"), ref.clip->getAutoResize());
	// null rather than 0 for a clip that carries no notes at all: "no note list"
	// and "an empty note list" are different facts about the model.
	auto* midiClip = dynamic_cast<MidiClip*>(ref.clip);
	entry.insert(QStringLiteral("note_count"),
		midiClip == nullptr ? QJsonValue(QJsonValue::Null)
			: QJsonValue(static_cast<int>(midiClip->notes().size())));
	// Q050-106: an audio clip's source layout. null rather than 2 for a clip with no
	// audio, the note_count convention: "not a sample clip" and "a stereo sample clip"
	// are different facts. After sample.edit_range op 'mono' this reads 1 / "mono", and
	// one control.undo restores 2 / "stereo" with the original samples.
	auto* sampleClip = dynamic_cast<SampleClip*>(ref.clip);
	const int channels = sampleClip == nullptr ? 0 : sampleClip->sample().channels();
	entry.insert(QStringLiteral("channels"),
		sampleClip == nullptr ? QJsonValue(QJsonValue::Null) : QJsonValue(channels));
	entry.insert(QStringLiteral("layout"),
		sampleClip == nullptr ? QJsonValue(QJsonValue::Null)
			: QJsonValue(channels == 1 ? QStringLiteral("mono") : QStringLiteral("stereo")));
	entry.insert(QStringLiteral("selected"), selectedClipId() == clipId(ref.id));
	// The clip's fades and gain (the fade/crossfade/clip-gain wave). Reported
	// for EVERY clip, neutral or not, so an agent reading arrangement.get_state
	// or roll.get_state can see what clip.set_fade / clip.set_gain left behind
	// without a second call - and can compare two clips' fades before pairing
	// them with clip.crossfade.
	const auto& edits = ref.clip->clipEdits();
	entry.insert(QStringLiteral("gain_db"),
		static_cast<double>(gainLinearToDb(edits.gain)));
	entry.insert(QStringLiteral("fade_in"), edits.fadeInTicks);
	entry.insert(QStringLiteral("fade_out"), edits.fadeOutTicks);
	entry.insert(QStringLiteral("fade_in_shape"), fadeShapeName(edits.fadeInShape));
	entry.insert(QStringLiteral("fade_out_shape"), fadeShapeName(edits.fadeOutShape));
	// Q050-125: the clip's polarity, reported for every clip the way the gain is, so an agent reading
	// arrangement.get_state sees it without a second call.
	entry.insert(QStringLiteral("inverted"), edits.hasPolarity());
	return entry;
}

QJsonObject fadeShapeProperty()
{
	return enumProperty({QStringLiteral("linear"), QStringLiteral("exponential"), QStringLiteral("logarithmic"), QStringLiteral("s_curve"), QStringLiteral("equal_power")});
}

void insertClipLockAndLoop(QJsonObject* entry, const Clip* clip, const Track* track)
{
	// Rune W2: a read-back for the lock and the content loop, which only project.locks and clip.set_loop's own
	// reply reported. `locked` is the clip's own lock, `track_locked` its track's (either one blocks an edit).
	entry->insert(QStringLiteral("locked"), EditLocks::instance().clipLocked(clip->id()));
	entry->insert(QStringLiteral("track_locked"), track != nullptr && EditLocks::instance().trackLocked(track->id()));
	const ClipEdits& edits = clip->clipEdits();
	entry->insert(QStringLiteral("loop_ticks"), edits.loopTicks);  // a MIDI clip's content loop, 0: none
	// An audio clip's loop, in source frames (all 0: none) - clip.set_loop's start / frames / offset.
	entry->insert(QStringLiteral("loop_start_frame"), static_cast<double>(edits.audioLoopStart));
	entry->insert(QStringLiteral("loop_frames"), static_cast<double>(edits.audioLoopFrames));
	entry->insert(QStringLiteral("loop_offset_frames"), static_cast<double>(edits.audioLoopOffset));
	// Rune W13: the point inside the clip that lands on the grid when it is dragged (clip.set_snap_point), 0: its start.
	entry->insert(QStringLiteral("snap_ticks"), edits.snapTicks);
}

QJsonObject noteState(const Note* note, int index)
{
	QJsonObject entry;
	// The note's PERSISTENT id (SPEC-stable-ids.md slice 2), not its position
	// in the clip's list. `index` is still reported, because a caller doing
	// positional arithmetic (moving a note to the end of a bar, say) needs it -
	// it is simply no longer the note's address.
	entry.insert(QStringLiteral("id"), noteIdOf(note));
	entry.insert(QStringLiteral("index"), index);
	entry.insert(QStringLiteral("key"), note->key());
	entry.insert(QStringLiteral("position"), note->pos().getTicks());
	entry.insert(QStringLiteral("length"), note->length().getTicks());
	entry.insert(QStringLiteral("velocity"), static_cast<double>(note->getVolume()));
	// The engine's note volume is volume_t (0..200, DefaultVolume 100 - see
	// volume.h); the conventional MIDI reading of it is reported alongside.
	entry.insert(QStringLiteral("midi_velocity"), note->midiVelocity(127));
	entry.insert(QStringLiteral("pan"), static_cast<double>(note->getPanning()));
	entry.insert(QStringLiteral("slide"), note->slide());
	// Q050-242: the note's recurrence (ED-133), reported for EVERY note so the note editor's
	// properties box and an agent read back the pair note.edit's recur_length / recur_mask wrote,
	// and can compare it with the same pair after one control.undo. 0 / 0 is neutral (every pass);
	// a positive length with mask 0 plays on no pass; bit n of the mask selects pass n of the
	// pattern (pass % length, NoteConditions::recursOnPass).
	const NoteConditions& conditions = note->conditions();
	entry.insert(QStringLiteral("recur_length"), conditions.recurLength);
	entry.insert(QStringLiteral("recur_mask"), conditions.recurMask);
	return entry;
}

QJsonObject rollState(const ClipRef& ref)
{
	QJsonObject out = clipState(ref);
	out.insert(QStringLiteral("clip"), clipId(ref.id));
	QJsonArray notes;
	QJsonArray selected;
	auto* midiClip = dynamic_cast<MidiClip*>(ref.clip);
	if (midiClip != nullptr)
	{
		int index = 0;
		for (const Note* note : midiClip->notes())
		{
			QJsonObject entry = noteState(note, index);
			// The clip the note belongs to travels with the note, so a caller that
			// only kept a note id can still address it.
			entry.insert(QStringLiteral("clip"), clipId(ref.id));
			entry.insert(QStringLiteral("selected"), noteSelected(clipId(ref.id), *midiClip, index));
			notes.append(entry);
			++index;
		}
		// The selection is view state and is not serialized, so it has no id of
		// its own to store; it keeps the SELECTED NOTES' ids and maps them to the
		// clip's current positions here, for this response. A note that was
		// removed since no longer names anything and is simply not reported.
		const NoteVector& noteList = midiClip->notes();
		for (int selectedIndex : selectedNoteIndices(clipId(ref.id), *midiClip))
		{
			if (selectedIndex >= 0 && selectedIndex < static_cast<int>(noteList.size()))
			{
				selected.append(noteIdOf(noteList[selectedIndex]));
			}
		}
	}
	out.insert(QStringLiteral("notes"), notes);
	out.insert(QStringLiteral("note_count"), notes.size());
	out.insert(QStringLiteral("selected_notes"), selected);
	return out;
}

QJsonObject trackEditState(Track* track, int index)
{
	// The folder relation (owner items 3+20+21; docs/TRACK-FOLDER-DESIGN.md
	// section 8.3 decision 1): the parent's trk-<n> as a FIELD on a FLAT entry,
	// never a nested array - every existing consumer of the flat `tracks` array
	// (and of ClipRef::trackIndex) keeps working, and the parent is named by id,
	// which is how this surface already prefers to address things.
	const TrackFolder* folder = track->type() == Track::Type::Folder
		? static_cast<const TrackFolder*>(track) : nullptr;

	QJsonObject entry;
	entry.insert(QStringLiteral("id"), control::trackIdOf(track));
	entry.insert(QStringLiteral("index"), index);
	entry.insert(QStringLiteral("name"), track->name());
	entry.insert(QStringLiteral("type"), control::trackTypeNameOf(track->type()));
	entry.insert(QStringLiteral("muted"), track->isMuted());
	entry.insert(QStringLiteral("soloed"), track->isSolo());
	insertSoloFields(&entry, track);  // Q050-521: muted_by_solo, muted_own
	entry.insert(QStringLiteral("locked"), EditLocks::instance().trackLocked(track->id()));  // Rune W2
	entry.insert(QStringLiteral("clip_count"), track->numOfClips());
	entry.insert(QStringLiteral("folder"), track->parentFolder() != nullptr
		? control::trackIdOf(track->parentFolder()) : QString());
	entry.insert(QStringLiteral("visible"), track->isVisible());
	if (folder != nullptr)
	{
		// A folder's own state. `folder_mode` is empty for a track that is not a
		// folder, so a client can tell "not a folder" from "a folder in group
		// mode" (whose value is "group").
		entry.insert(QStringLiteral("folder_mode"), folder->isRouting()
			? QStringLiteral("routing") : QStringLiteral("group"));
		entry.insert(QStringLiteral("child_count"), folder->childCount());
		entry.insert(QStringLiteral("collapsed"), folder->isCollapsed());
		entry.insert(QStringLiteral("pinned"), folder->isPinned());
	}
	return entry;
}

void insertSoloFields(QJsonObject* entry, const Track* track)
{
	// Track::toggleSolo's own two facts: a solo is active when ANY track of the container is
	// soloed, and the solo leaves an automation track's mute alone unless the legacy behaviour is on.
	const TrackContainer::TrackList& tracks = track->trackContainer()->tracks();
	const bool soloActive = std::any_of(tracks.begin(), tracks.end(), [](const Track* t) { return t->isSolo(); });
	const bool legacy = ConfigManager::inst()->value("app", "sololegacybehavior", "0").toInt() != 0;
	const bool followsSolo = legacy || track->type() != Track::Type::Automation;
	const runelink::SoloReport report = runelink::soloReport(soloActive, track->isSolo(), followsSolo,
		track->isMuted(), track->isMutedBeforeSolo());
	entry->insert(QStringLiteral("muted_by_solo"), report.mutedBySolo);
	entry->insert(QStringLiteral("muted_own"), report.mutedOwn);
}

// ---------------------------------------------------------------------------
// SPEC A16 structural helpers
// ---------------------------------------------------------------------------

void removeTrack(Track* track)
{
	gui::SongEditor* editor = gui::getGUI() == nullptr || gui::getGUI()->songEditor() == nullptr
		? nullptr : gui::getGUI()->songEditor()->m_editor;
	if (editor == nullptr) { delete track; return; }
	for (gui::TrackView* view : editor->trackViews())
	{
		if (view->getTrack() == track) { editor->deleteTrackView(view); return; }
	}
	delete track;
}

namespace
{
//! The wrapper element of a captured track snapshot. Explicit, because
//! DataFile's own root is the project element: serializing into it and then
//! taking its first child yielded <head>, and the "restored" track was a
//! phantom built from the head element (measured).
const QString TrackSnapshotRoot = QStringLiteral("zene-track-snapshot");
} // namespace

bool captureTrackXml(const Track* track, QString* xml, int maxChars)
{
	QDomDocument document;
	QDomElement root = document.createElement(TrackSnapshotRoot);
	document.appendChild(root);

	// saveState is non-const on SerializingObject and the control surface only
	// ever calls this on a live track it is about to remove.
	Track* mutableTrack = const_cast<Track*>(track);
	mutableTrack->saveState(document, root);
	if (root.firstChildElement().isNull()) { return false; }

	QString captured;
	QTextStream stream(&captured);
	document.save(stream, 1);
	if (captured.isEmpty() || captured.size() > maxChars) { return false; }
	*xml = captured;
	return true;
}

Track* restoreTrackFromXml(const QString& xml, TrackContainer* container)
{
	if (container == nullptr || xml.isEmpty()) { return nullptr; }
	QDomDocument document;
	if (!document.setContent(xml)) { return nullptr; }
	const QDomElement root = document.documentElement();
	if (root.tagName() != TrackSnapshotRoot) { return nullptr; }
	const QDomElement element = root.firstChildElement();
	if (element.isNull()) { return nullptr; }
	return Track::create(element, container);
}

namespace
{

//! The test seam: set by setSourceCheckpointCaptureFailsForTest(), never by product code.
std::atomic<bool> g_sourceCaptureFails{false};

} // namespace

QString sourceCheckpointRefusal(const SampleClip& clip)
{
	// A file-backed clip is restored from `src`, a path: no size bound applies to it.
	if (!clip.sampleFile().isEmpty()) { return QString(); }
	const auto frames = static_cast<std::size_t>(clip.sample().sampleSize());
	// The SAME predicate toBase64() runs: when it answers nullopt, the `data`
	// attribute the checkpoint captures would be empty (SampleBuffer.cpp).
	if (!g_sourceCaptureFails.load() && SampleBuffer::base64SourceBytes(frames)) { return QString(); }
	const auto bytes = static_cast<qint64>(frames) * static_cast<qint64>(sizeof(SampleFrame));
	return QStringLiteral("%1's source is embedded in the clip and too large for the Clip checkpoint "
		"that would have to restore it: %2 frames (%3 MiB) are past what the clip's `data` attribute "
		"can carry, so its Base64 text is empty and one undo would restore a silent clip instead of "
		"this audio. Nothing was changed. Save the audio to a file and import it - a file-backed "
		"clip's `src` carries no such bound - then run the edit again")
		.arg(clipId(clip.id()))
		.arg(static_cast<qint64>(frames))
		.arg(QString::number(static_cast<double>(bytes) / (1024.0 * 1024.0), 'f', 1));
}

void setSourceCheckpointCaptureFailsForTest(bool fails) { g_sourceCaptureFails.store(fails); }

// ---------------------------------------------------------------------------
// SPEC A16 transactions
// ---------------------------------------------------------------------------

QJsonObject transactionPayload(const QJsonObject& before, const QString& inverseOp,
	const QJsonObject& inverseArgs, bool reversible, const QString& mechanism)
{
	QJsonObject inverse;
	inverse.insert(QStringLiteral("op"), inverseOp);
	inverse.insert(QStringLiteral("args"), inverseArgs);
	QJsonObject transaction;
	transaction.insert(QStringLiteral("before"), before);
	transaction.insert(QStringLiteral("inverse"), inverse);
	transaction.insert(QStringLiteral("reversible"), reversible);
	transaction.insert(QStringLiteral("mechanism"), mechanism);
	return transaction;
}

} // namespace control

} // namespace lmms
