/*
 * MidiClip.cpp - implementation of class MidiClip, which holds notes
 *
 * Copyright (c) 2004-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 * Copyright (c) 2005-2007 Danny McRae <khjklujn/at/yahoo.com>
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
 *
 */

#include "MidiClip.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <limits>
#include <QDomElement>

#include "GuiApplication.h"
#include "ClipLinks.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClipView.h"
#include "PatternStore.h"
#include "PianoRoll.h"
#include "ProjectJournal.h"



namespace lmms
{

namespace
{

// The largest step count whose product with ticksPerBar still fits in int (tick_t):
// that product is what beatClipLength and TimePos::stepPosition used to evaluate in
// int. The loader accepts half of it (leaving room for one cloneSteps doubling, see
// loadSettings), and the growth slots below stop at this bound instead of crossing
// it. beatClipLength additionally computes in qint64, so a ticksPerBar change after
// load cannot overflow the length calculation either.
qint64 stepsProductLimit()
{
	const qint64 ticksPerBar = TimePos::ticksPerBar();
	return ticksPerBar > 0 ? std::numeric_limits<int>::max() / ticksPerBar : qint64{1};
}

} // namespace

std::uint64_t MidiClip::nextPlaybackSerial()
{
	static std::atomic<std::uint64_t> s_next{1};
	return s_next.fetch_add(1, std::memory_order_relaxed);
}




MidiClip::MidiClip( InstrumentTrack * _instrument_track ) :
	Clip( _instrument_track ),
	m_instrumentTrack( _instrument_track ),
	m_clipType( Type::BeatClip ),
	m_steps( TimePos::stepsPerBar() )
{
	if (_instrument_track->trackContainer()	== Engine::patternStore())
	{
		resizeToFirstTrack();
	}
	init();
}




MidiClip::MidiClip( const MidiClip& other ) :
	Clip(other),
	m_instrumentTrack( other.m_instrumentTrack ),
	m_clipType( other.m_clipType ),
	m_steps( other.m_steps ),
	m_controllers( other.m_controllers )
{
	for (const auto& note : other.m_notes)
	{
		m_notes.push_back(note->clone());
	}

	init();
}


MidiClip::~MidiClip()
{
	emit destroyedMidiClip( this );

	for (const auto& note : m_notes)
	{
		delete note;
	}

	m_notes.clear();
}




void MidiClip::resizeToFirstTrack()
{
	// Resize this track to be the same as existing tracks in the pattern
	const TrackContainer::TrackList & tracks =
		m_instrumentTrack->trackContainer()->tracks();
	for (const auto& track : tracks)
	{
		if (track->type() == Track::Type::Instrument)
		{
			if (track != m_instrumentTrack)
			{
				const auto& instrumentTrackClips = m_instrumentTrack->getClips();
				const auto currentClipIt = std::find(instrumentTrackClips.begin(), instrumentTrackClips.end(), this);
				unsigned int currentClip = currentClipIt != instrumentTrackClips.end() ?
					std::distance(instrumentTrackClips.begin(), currentClipIt) : -1;
				m_steps = static_cast<MidiClip*>(track->getClip(currentClip))->m_steps;
			}
			break;
		}
	}
}




void MidiClip::init()
{
	connect(Engine::getSong(), &Song::timeSignatureChanged, this, &MidiClip::changeTimeSignature);
	if (getTrack()->trackContainer() != Engine::patternStore())
	{
		saveJournallingState(false);
		updateLength();
		restoreJournallingState();
	}
}




void MidiClip::updateLength()
{
	// If the clip hasn't already been manually resized, automatically resize it.
	if (getAutoResize())
	{
		if (m_instrumentTrack->trackContainer()->type() == TrackContainer::Type::Pattern)
		{
			changeLength(beatClipLength());
			updatePatternTrack();
			return;
		}
		tick_t max_length = TimePos::ticksPerBar();

		for (const auto& note : m_notes)
		{
			if (note->length() > 0)
			{
				max_length = std::max<tick_t>(max_length, note->endPos());
			}
		}
		changeLength( TimePos( max_length ).nextFullBar() *
							TimePos::ticksPerBar() );
		setStartTimeOffset(TimePos(0));
		updatePatternTrack();
	}
}




TimePos MidiClip::beatClipLength() const
{
	tick_t max_length = TimePos::ticksPerBar();

	for (const auto& note : m_notes)
	{
		if (note->type() == Note::Type::Step)
		{
			max_length = std::max<tick_t>(max_length, note->pos() + 1);
		}
	}

	if (m_steps > 0 && m_steps != TimePos::stepsPerBar())
	{
		// Checked arithmetic (cluster new-p10-245): the product was evaluated in int,
		// so a step count past INT_MAX / ticksPerBar - reachable by repeated
		// cloneSteps growth, or by a ticksPerBar change after load - overflowed into
		// a wrong or negative length. Compute wide and clamp to the largest length
		// whose rounding up to a whole bar (nextFullBar below) still fits in tick_t.
		// A non-positive count keeps the note-derived length above, as the loader's
		// fallback to the default would give.
		const qint64 ticksPerBar = TimePos::ticksPerBar();
		const qint64 computed = static_cast<qint64>(m_steps) * ticksPerBar
			/ std::max(1, TimePos::stepsPerBar());
		const qint64 upper = ticksPerBar > 0
			? std::numeric_limits<int>::max() - (ticksPerBar - 1)
			: static_cast<qint64>(std::numeric_limits<int>::max());
		max_length = static_cast<tick_t>(std::clamp(computed, qint64{0}, upper));
	}

	return TimePos{max_length}.nextFullBar() * TimePos::ticksPerBar();
}




void MidiClip::notesChanged()
{
	emit dataChanged();
	if (linkId() > 0) { ClipLinks::mirrorContent(this); }
}


Note * MidiClip::addNote( const Note & _new_note, const bool _quant_pos )
{
	auto new_note = _new_note.clone();
	// Headless (no GUI) there is no piano roll to take a quantisation from, so
	// the note keeps its own position - the Song.cpp getGUI() guard idiom.
	if (_quant_pos && gui::getGUI() != nullptr && gui::getGUI()->pianoRoll())
	{
		new_note->quantizePos(gui::getGUI()->pianoRoll()->quantization());
	}

	instrumentTrack()->lock();
	m_notes.insert(std::upper_bound(m_notes.begin(), m_notes.end(), new_note, Note::lessThan), new_note);
	instrumentTrack()->unlock();

	checkType();
	updateLength();

	notesChanged();

	return new_note;
}




NoteVector::const_iterator MidiClip::removeNote(NoteVector::const_iterator it)
{
	instrumentTrack()->lock();
	delete *it;
	auto new_it = m_notes.erase(it);
	instrumentTrack()->unlock();

	checkType();
	updateLength();

	notesChanged();
	return new_it;
}

NoteVector::const_iterator MidiClip::removeNote(Note* note)
{
	instrumentTrack()->lock();

	auto it = std::find(m_notes.begin(), m_notes.end(), note);
	if (it != m_notes.end())
	{
		delete *it;
		it = m_notes.erase(it);
	}

	instrumentTrack()->unlock();

	checkType();
	updateLength();

	notesChanged();
	return it;
}


// Returns a pointer to the note at specified step, or nullptr if note doesn't exist
Note * MidiClip::noteAtStep(int step)
{
	for (const auto& note : m_notes)
	{
		if (note->pos() == TimePos::stepPosition(step)
			&& note->type() == Note::Type::Step)
		{
			return note;
		}
	}
	return nullptr;
}



void MidiClip::rearrangeAllNotes()
{
	// sort notes by start time
	std::sort(m_notes.begin(), m_notes.end(), Note::lessThan);
}



void MidiClip::clearNotes()
{
	instrumentTrack()->lock();
	for (const auto& note : m_notes)
	{
		delete note;
	}
	m_notes.clear();
	instrumentTrack()->unlock();

	checkType();
	updateLength();
	notesChanged();
}




Note * MidiClip::addStepNote( int step )
{
	Note stepNote = Note(TimePos(DefaultTicksPerBar / 16), TimePos::stepPosition(step));
	stepNote.setType(Note::Type::Step);

	return addNote(stepNote, false);
}




void MidiClip::setStep( int step, bool enabled )
{
	if( enabled )
	{
		if ( !noteAtStep( step ) )
		{
			addStepNote( step );
		}
		return;
	}

	while( Note * note = noteAtStep( step ) )
	{
		removeNote( note );
	}
}



namespace
{

/*! One undo step for a note edit: \p clip TOGETHER with every linked peer the
 *  mirror is about to rewrite, captured before the first write.
 *
 *  notesChanged() mirrors the new note list onto the peers
 *  (ClipLinks::mirrorContent), and that call takes a checkpoint of its own for
 *  the members it writes - a second step. One edit then cost two Ctrl+Z presses,
 *  and the first left the edited clip ahead of its peers. docs/LINKED-CLIPS.md
 *  states the contract: "one edit is one undo step ... checkpoint the source and
 *  every member written as one step."
 *
 *  Returns the previous step serial and eviction floor for foldNoteEditStep(),
 *  or a negative serial when there is nothing to record into. Hold eviction
 *  until the captures are merged, including when the undo limit is one step.
 */
QPair<qint64, quint64> checkpointLinkedNoteEdit(MidiClip* clip)
{
	ProjectJournal* journal = Engine::projectJournal();
	if (journal == nullptr || !journal->isJournalling()) { return {-1, 0}; }

	QVector<JournallingObject*> touched;
	touched.append(clip);
	for (MidiClip* peer : ClipLinks::contentMembersOf(clip)) { touched.append(peer); }

	const qint64 mark = static_cast<qint64>(journal->topStepSerial());
	const quint64 previousFloor = journal->holdEvictionAfter(static_cast<quint64>(mark));
	journal->addJournalCheckPoint(touched);
	return {mark, previousFloor};
}

//! Folds the step(s) the mirror pushed after checkpointLinkedNoteEdit() into the
//! step that call opened, so the whole edit is one undo step.
void foldNoteEditStep(QPair<qint64, quint64> step)
{
	ProjectJournal* journal = Engine::projectJournal();
	if (step.first < 0 || journal == nullptr) { return; }
	journal->mergeCheckpointsSince(static_cast<quint64>(step.first));
	journal->releaseEvictionHold(step.second);
}

} // namespace



void MidiClip::reverseNotes(const NoteVector& notes)
{
	if (notes.empty()) { return; }

	const auto step = checkpointLinkedNoteEdit(this);

	// Find the very first start position and the very last end position of all the notes.
	TimePos firstPos = (*std::min_element(notes.begin(), notes.end(), [](const Note* n1, const Note* n2){ return Note::lessThan(n1, n2); }))->pos();
	TimePos lastPos = (*std::max_element(notes.begin(), notes.end(), [](const Note* n1, const Note* n2){ return n1->endPos() < n2->endPos(); }))->endPos();

	for (auto note : notes)
	{
		TimePos newStart = lastPos - (note->pos() - firstPos) - note->length();
		note->setPos(newStart);
	}

	rearrangeAllNotes();
	notesChanged();
	foldNoteEditStep(step);
}



void MidiClip::splitNotes(const NoteVector& notes, TimePos pos)
{
	if (notes.empty()) { return; }

	const auto step = checkpointLinkedNoteEdit(this);

	for (const auto& note : notes)
	{
		int leftLength = pos.getTicks() - note->pos();
		int rightLength = note->length() - leftLength;

		// Split out of bounds
		if (leftLength <= 0 || rightLength <= 0)
		{
			continue;
		}

		// Reduce note length
		note->setLength(leftLength);

		// Add new note with the remaining length
		Note newNote = Note(*note);
		newNote.setLength(rightLength);
		newNote.setPos(note->pos() + leftLength);

		// The pitch curve is cut with the note: each half plays the part of it that falls inside it.
		note->splitDetuning(leftLength, newNote);

		addNote(newNote, false);
	}
	notesChanged();
	foldNoteEditStep(step);
}

void MidiClip::splitNotesAlongLine(const NoteVector notes, TimePos pos1, int key1, TimePos pos2, int key2, bool deleteShortEnds)
{
	if (notes.empty()) { return; }

	// Don't split if the line is horitzontal
	if (key1 == key2) { return; }

	const auto step = checkpointLinkedNoteEdit(this);

	const auto slope = 1.f * (pos2 - pos1) / (key2 - key1);
	const auto& [minKey, maxKey] = std::minmax(key1, key2);

	for (const auto& note : notes)
	{
		// Skip if the key is <= to minKey, since the line is drawn from the top of minKey to the top of maxKey, but only passes through maxKey - minKey - 1 total keys.
		if (note->key() <= minKey || note->key() > maxKey) { continue; }

		// Subtracting 0.5 to get the line's intercept at the "center" of the key, not the top.
		const TimePos keyIntercept = slope * (note->key() - 0.5 - key1) + pos1;
		if (note->pos() < keyIntercept && note->endPos() > keyIntercept)
		{
			auto newNote1 = Note{*note};
			newNote1.setLength(keyIntercept - note->pos());

			auto newNote2 = Note{*note};
			newNote2.setPos(keyIntercept);
			newNote2.setLength(note->endPos() - keyIntercept);

			// The pitch curve is cut with the note: each half plays the part of it that falls inside it.
			newNote1.splitDetuning(keyIntercept - note->pos(), newNote2);

			// Select the short ends
			if (newNote1.length() < newNote2.length()) { newNote1.setSelected(true); }
			else { newNote2.setSelected(true); }

			if (deleteShortEnds)
			{
				addNote(newNote1.length() >= newNote2.length() ? newNote1 : newNote2, false);
			}
			else
			{
				addNote(newNote1, false);
				addNote(newNote2, false);
			}

			removeNote(note);
		}
	}
	notesChanged();
	foldNoteEditStep(step);
}



void MidiClip::setType( Type _new_clip_type )
{
	if( _new_clip_type == Type::BeatClip ||
				_new_clip_type == Type::MelodyClip )
	{
		m_clipType = _new_clip_type;
	}
}




void MidiClip::checkType()
{
	// If all notes are StepNotes, we have a BeatClip
	const auto beatClip = std::all_of(m_notes.begin(), m_notes.end(), [](auto note) { return note->type() == Note::Type::Step; });

	setType(beatClip ? Type::BeatClip : Type::MelodyClip);
}


void MidiClip::exportToXML(QDomDocument& doc, QDomElement& midiClipElement, bool onlySelectedNotes)
{
	midiClipElement.setAttribute("type", static_cast<int>(m_clipType));
	midiClipElement.setAttribute("name", name());
	midiClipElement.setAttribute("autoresize", QString::number(getAutoResize()));
	midiClipElement.setAttribute("off", startTimeOffset());
	
	if (const auto& c = color())
	{
		midiClipElement.setAttribute("color", c->name());
	}
	// as the target of copied/dragged MIDI clip is always an existing
	// MIDI clip, we must not store actual position, instead we store -1
	// which tells loadSettings() not to mess around with position
	if (midiClipElement.parentNode().nodeName() == "clipboard" ||
			midiClipElement.parentNode().nodeName() == "dnddata")
	{
		midiClipElement.setAttribute("pos", -1);
	}
	else
	{
		midiClipElement.setAttribute("pos", startPosition());
	}
	midiClipElement.setAttribute("muted", isMuted());
	midiClipElement.setAttribute("steps", m_steps);
	midiClipElement.setAttribute("len", length());

	// The non-default attributes (take lane, link group, fades/gain): additive.
	saveClipEdits(midiClipElement);

	// now save settings of all notes
	for (auto& note : m_notes)
	{
		if (!onlySelectedNotes || note->selected())
		{
			note->saveState(doc, midiClipElement);
		}
	}
	// 0.5.0 L07: the controller lanes, a metadata child (skipped by every build's note loop).
	if (!onlySelectedNotes) { m_controllers.save(doc, midiClipElement); }
}

void MidiClip::setControllerPoints(ControllerKind kind, int controller, std::vector<ControllerPoint> points)
{
	instrumentTrack()->lock();
	m_controllers.setPoints(kind, controller, std::move(points));
	instrumentTrack()->unlock();
	emit dataChanged();
	// The lanes are shared content, like the notes notesChanged() mirrors: a lane
	// edit on one member must reach the group. Mirroring is a no-op while a mirror
	// is in flight or suspended (a load pass, a trim/split building a clone).
	if (linkId() > 0) { ClipLinks::mirrorContent(this); }
}

void MidiClip::replaceControllerLanes(const MidiClipControllers& controllers)
{
	instrumentTrack()->lock();
	m_controllers.syncFrom(controllers);
	instrumentTrack()->unlock();
	emit dataChanged();
}


void MidiClip::saveSettings( QDomDocument & _doc, QDomElement & _this )
{
	exportToXML(_doc, _this);
}




void MidiClip::loadSettings( const QDomElement & _this )
{
	// A load pass must not propagate (row 6): members are re-created in turn.
	ClipLinks::MirroringSuspension noMirroring;

	m_clipType = static_cast<Type>( _this.attribute( "type"
								).toInt() );
	setName( _this.attribute( "name" ) );

	if (_this.hasAttribute("color"))
	{
		setColor(QColor{_this.attribute("color")});
	}

	if( _this.attribute( "pos" ).toInt() >= 0 )
	{
		movePosition( _this.attribute( "pos" ).toInt() );
	}
	if (static_cast<bool>(_this.attribute("muted").toInt()) != isMuted())
	{
		toggleMute();
	}

	clearNotes();

	QDomNode node = _this.firstChild();
	while( !node.isNull() )
	{
		if( node.isElement() &&
			!node.toElement().attribute( "metadata" ).toInt() )
		{
			auto n = new Note;
			n->restoreState( node.toElement() );
			m_notes.push_back( n );
		}
		node = node.nextSibling();
        }

	// Luna cluster 3261: a malformed `steps` used to load verbatim whenever it was not exactly 0, and
	// the beat step-menu and the length arithmetic multiply it in `int`. A pattern spans any number of
	// bars (addSteps and cloneSteps grow it past one bar), so the limit is the largest count whose
	// length arithmetic and one doubling by cloneSteps still fit in int, not one bar's tick count.
	// Anything outside [1, limit] falls back to the default, as 0 always did.
	const qint64 steps = _this.attribute( "steps" ).toLongLong();
	const qint64 maxSteps = std::numeric_limits<int>::max() / (2 * static_cast<qint64>(TimePos::ticksPerBar()));
	m_steps = (steps >= 1 && steps <= maxSteps) ? static_cast<int>(steps) : TimePos::stepsPerBar();

	checkType();

	int len = _this.attribute("len").toInt();
	if (len <= 0)
	{
		// TODO: Handle with an upgrade method
		updateLength();
	}
	else
	{
		changeLength(len);
	}
	
	setAutoResize(_this.attribute("autoresize", "1").toInt());
	setStartTimeOffset(_this.attribute("off").toInt());

	// The non-default attributes, read back on the reset-on-absence rule: this is
	// what rebuilds a link group from the members' own elements (row 6).
	loadClipEdits(_this);

	// 0.5.0 L07: the controller lanes (none when the element is absent), swapped in under the lock.
	MidiClipControllers controllers;
	controllers.load(_this);
	instrumentTrack()->lock();
	std::swap(m_controllers, controllers);
	instrumentTrack()->unlock();

	emit dataChanged();
}




MidiClip *  MidiClip::previousMidiClip() const
{
	return adjacentMidiClipByOffset(-1);
}




MidiClip *  MidiClip::nextMidiClip() const
{
	return adjacentMidiClipByOffset(1);
}




MidiClip * MidiClip::adjacentMidiClipByOffset(int offset) const
{
	auto& clips = m_instrumentTrack->getClips();
	int clipNum = m_instrumentTrack->getClipNum(this) + offset;
	if (clipNum < 0 || static_cast<size_t>(clipNum) >= clips.size()) { return nullptr; }
	return dynamic_cast<MidiClip*>(clips[clipNum]);
}




void MidiClip::clear()
{
	const auto step = checkpointLinkedNoteEdit(this);
	clearNotes();
	foldNoteEditStep(step);
}




void MidiClip::addSteps()
{
	// Stop at the same bound the loader's arithmetic relies on (see
	// stepsProductLimit): growing past it in int overflowed m_steps itself.
	qint64 next = static_cast<qint64>(m_steps) + TimePos::stepsPerBar();
	if (next < TimePos::stepsPerBar()) { next = TimePos::stepsPerBar(); }
	next = std::min(next, stepsProductLimit());
	m_steps = static_cast<int>(next);
	updateLength();
	emit dataChanged();
}

namespace
{

/*! cluster new-p17-94: the tick a clone's second half starts at - the step position of the first
 *  step note cloneSteps() adds, one step per step. Wide arithmetic: cloneSteps() doubles m_steps
 *  without a bound (the loader's cap allows one doubling), so this product leaves int long before
 *  m_steps does. */
long long secondHalfStart(int steps)
{
	return static_cast<long long>(steps) * TimePos::ticksPerBar() / TimePos::stepsPerBar();
}

/*! Whether this lane can be repeated into [offset, 2*offset) at all: it must carry points, every
 *  one of them inside the first half, and every tick the repeat writes must fit a ControllerPoint -
 *  checked here, in wide arithmetic, before anything is narrowed. A lane that already carries a
 *  point at or past the second half's start is left exactly as it is: the first half's held or
 *  interpolated tail runs toward that point, and every way of writing the repeat writes between
 *  them, which would change values the first half already plays. */
bool laneIsRepeatable(const ControllerLane& lane, long long offset)
{
	if (lane.points.empty()) { return false; }
	if (lane.points.back().tick >= offset) { return false; }
	return offset + lane.points.back().tick <= std::numeric_limits<tick_t>::max();
}

/*! Whether the repeat needs a point holding the first half's last value just before the second half.
 *  Without it the first half's tail would slope toward the repeat's first value instead of holding,
 *  which is the "tick 144 played 50 where it used to play 100" defect. A stepped lane (program
 *  change) holds between its points, and a curve that starts and ends on one value slopes nowhere. */
bool needsTailPin(const ControllerLane& lane, long long offset)
{
	return lane.kind != ControllerKind::ProgramChange
		&& lane.points.front().value != lane.points.back().value
		&& lane.points.back().tick + 1 < offset;
}

/*! The lane's points as the clip plays them after a clone: the first half untouched, then the curve
 *  again from @a offset. The tail pin keeps every value the first half played, the boundary step
 *  opens the repeat on the value the first half holds at tick 0 (a curve whose first point is later
 *  is held before it), and the shifted copies carry the rest of the curve. */
std::vector<ControllerPoint> repeatedPoints(const ControllerLane& lane, long long offset)
{
	std::vector<ControllerPoint> points = lane.points;
	if (needsTailPin(lane, offset)) { points.push_back({static_cast<tick_t>(offset - 1), lane.points.back().value}); }
	if (lane.points.front().tick > 0) { points.push_back({static_cast<tick_t>(offset), lane.points.front().value}); }
	for (const ControllerPoint& point : lane.points)
	{
		points.push_back({static_cast<tick_t>(offset + point.tick), point.value});
	}
	return points;
}

/*! cloneSteps(): every lane the clip carries, repeated one half further along. A lane the repeat
 *  cannot place is left alone rather than written partly. The set is built first and written after,
 *  because setControllerPoints replaces a lane's points. */
void repeatControllerCurves(MidiClip* clip, long long offset)
{
	std::vector<ControllerLane> repeated;
	for (const ControllerLane& lane : clip->controllers().lanes())
	{
		if (!laneIsRepeatable(lane, offset)) { continue; }
		ControllerLane copy;
		copy.kind = lane.kind;
		copy.controller = lane.controller;
		copy.points = repeatedPoints(lane, offset);
		repeated.push_back(std::move(copy));
	}
	for (const ControllerLane& lane : repeated)
	{
		clip->setControllerPoints(lane.kind, lane.controller, lane.points);
	}
}

} // namespace

void MidiClip::cloneSteps()
{
	// Doubling past stepsProductLimit would cross the int product bound (and a
	// second doubling past the loader bound already did: cluster new-p10-245).
	// At or past half the bound there is nothing honest to clone into, so stop
	// rather than overflow m_steps or the length arithmetic.
	if (m_steps <= 0 || static_cast<qint64>(m_steps) > stepsProductLimit() / 2) { return; }
	int oldLength = m_steps;
	m_steps *= 2; // cloning doubles the track
	for(int i = 0; i < oldLength; ++i )
	{
		Note *toCopy = noteAtStep( i );
		// The target half is empty by construction; a note already there (only a
		// malformed load, with a step count below its highest step note) is left
		// alone rather than duplicated or clobbered.
		if( toCopy && !noteAtStep( oldLength + i ) )
		{
			// Clone the whole note, not a cherry-picked subset of its fields:
			// settings added after that subset was written (the step's chance,
			// its velocity jitter, its ratchet, ...) were silently reset to
			// their defaults on every clone.
			Note copy = *toCopy;
			copy.forgetTiming(); // a clone at a new position has no pre-quantise timing of its own
			copy.setSelected( false );
			copy.setIsPlaying( false );
			copy.setPos( TimePos::stepPosition( oldLength + i ) );
			addNote( copy, false );
		}
	}
	// The clip's curves double with it: a lane that was not repeated held its last value in the new
	// half while the notes above played the first half over again.
	repeatControllerCurves(this, secondHalfStart(oldLength));
	updateLength();
	notesChanged();
}




void MidiClip::removeSteps()
{
	int n = TimePos::stepsPerBar();
	if( n < m_steps )
	{
		for( int i = m_steps - n; i < m_steps; ++i )
		{
			setStep( i, false );
		}
		m_steps -= n;
		updateLength();
		notesChanged();
	}
}




gui::ClipView * MidiClip::createView( gui::TrackView * _tv )
{
	return new gui::MidiClipView( this, _tv );
}




void MidiClip::updatePatternTrack()
{
	if (getTrack()->trackContainer() == Engine::patternStore())
	{
		Engine::patternStore()->updatePatternTrack(this);
	}

	if (gui::getGUI() != nullptr
		&& gui::getGUI()->pianoRoll()
		&& gui::getGUI()->pianoRoll()->currentMidiClip() == this)
	{
		gui::getGUI()->pianoRoll()->update();
	}
}




bool MidiClip::empty()
{
	for (const auto& note : m_notes)
	{
		if (note->length() != 0)
		{
			return false;
		}
	}
	return true;
}




void MidiClip::changeTimeSignature()
{
	TimePos last_pos = TimePos::ticksPerBar() - 1;
	for (const auto& note : m_notes)
	{
		if (note->length() < 0 && note->pos() > last_pos)
		{
			last_pos = note->pos() + TimePos::ticksPerBar() / TimePos::stepsPerBar();
		}
	}
	last_pos = last_pos.nextFullBar() * TimePos::ticksPerBar();
	m_steps = std::max<tick_t>(TimePos::stepsPerBar(),
				last_pos.getBar() * TimePos::stepsPerBar());
	updateLength();
}


} // namespace lmms
