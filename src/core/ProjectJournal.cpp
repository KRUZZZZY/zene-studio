/*
 * ProjectJournal.cpp - implementation of ProjectJournal
 *
 * Copyright (c) 2006-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include <algorithm>
#include <cstdlib>
#include <utility>

#include <QDomElement>
#include <QObject>
#include <QVector>
#include <QSet>

#include "ProjectJournal.h"
#include "Engine.h"
#include "JournallingObject.h"
#include "lmms_math.h"
#include "Song.h"
#include "AutomationClip.h"
#include "ConnectionRestoreScope.h"

namespace lmms
{

//! Avoid clashes between loaded IDs (have the bit cleared)
//! and newly created IDs (have the bit set)
static const int EO_ID_MSB = 1 << 23;

//! The DEFAULT count cap. It is no longer a compile-time constant of the
//! mechanism: it is the value maxUndoStates() starts at, and a client changes
//! the live cap with control.set_undo_depth (SPEC A16's "undo depth" obligation,
//! task #623). Kept as MAX_UNDO_STATES because the transaction record's count cap
//! is defined as "the same depth as the undo stack", and one name for one
//! concept is worth more than a rename here.
const int ProjectJournal::MAX_UNDO_STATES = 100;

ProjectJournal::ProjectJournal() :
	m_joIDs(),
	m_undoCheckPoints(),
	m_redoCheckPoints(),
	m_journalling( false )
{
}




namespace
{

//! cluster new-p14-238: sets \a on in \a state (a DataFile) and the top object's
//! own journalling flag, so a capture serialises with the journal-only payload
//! (s_capturingState) and turns journalling ON for the object being captured.
//! An armed sample clip has journalling off (that is what stops its take's
//! changes journaling), and JournallingObject::saveState() answers a null
//! element for such an object - so a track captured for the redo side would
//! omit the armed clip entirely, and the redo's restore would delete it
//! instead of re-arming it. Forcing the top object does not reach the clips a
//! track serialises below it; Clip::saveState() forces those, each with its
//! own flag put back. The object's own flag is restored untouched on the way
//! out: capture serialises, it does not re-enable the object it read.
class CaptureScope
{
public:
	explicit CaptureScope( JournallingObject * jo ) :
		m_jo( jo ),
		m_wasJournalling( jo->isJournalling() ),
		m_wasCapturing( ProjectJournal::capturingState() )
	{
		ProjectJournal::setCapturingState( true );
		m_jo->setJournalling( true );
	}
	~CaptureScope()
	{
		m_jo->setJournalling( m_wasJournalling );
		ProjectJournal::setCapturingState( m_wasCapturing );
	}
	CaptureScope( const CaptureScope& ) = delete;
	CaptureScope& operator=( const CaptureScope& ) = delete;

private:
	JournallingObject * m_jo;
	bool m_wasJournalling;
	bool m_wasCapturing;
};

} // namespace

//! Captures \a jo's current state, which becomes the redo half of a step.
void ProjectJournal::captureState( JournallingObject * jo, SavedObject * into ) const
{
	DataFile currentState( DataFile::Type::JournalData );
	const CaptureScope scope( jo );
	jo->saveState( currentState, currentState.content() );
	*into = SavedObject( jo->id(), currentState, serialisedBytes( currentState ) );
}

//! Restores one object from its saved XML, with journalling off so the restore
//! itself does not push a new checkpoint. The AutomationClip id fix-up is the
//! historical step that follows a restore that carried automation clips.
void ProjectJournal::restoreState( SavedObject & saved )
{
	JournallingObject * jo = m_joIDs.value( saved.joID, nullptr );
	if( jo == nullptr ) { return; }

	const bool previous = isJournalling();
	setJournalling( false );
	{
		const UndoRestoreScope restoring;
		jo->restoreState( saved.data.content().firstChildElement() );
	}
	setJournalling( previous );
	Engine::getSong()->setModified();

	// Loading automationclip connections correctly. elementsByTagName on
	// the JournalData content element searches only its DESCENDANTS, and
	// the restored object element <em>is</em> a descendant of that content
	// element (a checkpoint's content holds the clip element itself), so
	// a bare clip checkpoint matches here too. The restored element is
	// checked explicitly as well, so a checkpoint whose root is the clip
	// resolves even if the content wrapper's shape ever changes.
	const QDomElement restored = saved.data.content().firstChildElement();
	const bool carriesClip = restored.tagName() == "automationclip"
		|| !saved.data.content().elementsByTagName( "automationclip" ).isEmpty();
	if( carriesClip )
	{
		AutomationClip::resolveAllIDs();
	}
}

namespace
{

//! Whether @a inner is @a outer or lives inside it (its QObject parents): a Track owns its clips and its models,
//! so reloading the track's capture rewrites theirs.
bool isWithin( const JournallingObject * inner, const JournallingObject * outer )
{
	const auto * outerObject = dynamic_cast<const QObject *>( outer );
	const auto * object = dynamic_cast<const QObject *>( inner );
	for( ; object != nullptr && outerObject != nullptr; object = object->parent() )
	{
		if( object == outerObject ) { return true; }
	}
	return false;
}

//! The index of the newest capture after @a i whose object contains capture @a i's object, or @a i when none.
//! A capture whose object is gone (a clip a later step deleted) is treated as contained by every later capture:
//! one of them may re-create it, and restoring a dead object is otherwise a no-op.
int newestContainerAfter( const QVector<JournallingObject *> & live, int i )
{
	int newest = i;
	for( int j = i + 1; j < live.size(); ++j )
	{
		if( live[i] == nullptr || ( live[j] != nullptr && isWithin( live[i], live[j] ) ) ) { newest = j; }
	}
	return newest;
}

/*! Q050-520: the order a step's captures are restored in. Captures of one step are taken in push order, and a
 *  container's capture holds the state of everything inside it AT ITS OWN TIME. Two cases follow:
 *   - the container was captured FIRST (a command that checkpoints its track, then lets each model journal its
 *     own change: device.external_set): its capture already holds every later-captured member's pre-state, so
 *     push order restores the container and then members whose values are already right - nothing observable
 *     happens twice (the old order, kept: ExternalMidiDeviceTest counts the program changes the gear is sent);
 *   - the container was captured LATER than a member (a coalesced clip.move run: the clip at the first move,
 *     the track at the move whose overlap rule trimmed a neighbour): reloading the container puts the member
 *     back at the container's LATER state, so the member is restored AFTER it - which is what undoing the
 *     merged steps one by one would do (the defect ClipMoveUndoTest reproduces).
 *  So: push order, but a capture moves to just after the newest later capture that contains it; among captures
 *  moved behind the same container, the newer goes first (a parent captured between a child and the container
 *  is restored before the child). Returns indices into @a live. */
QVector<int> restoreOrder( const QVector<JournallingObject *> & live )
{
	struct Slot { int after; bool moved; int index; };
	QVector<Slot> entries;
	for( int i = 0; i < live.size(); ++i )
	{
		const int after = newestContainerAfter( live, i );
		entries.append( { after, after != i, i } );
	}
	std::stable_sort( entries.begin(), entries.end(), []( const Slot & a, const Slot & b ) {
		if( a.after != b.after ) { return a.after < b.after; }
		if( a.moved != b.moved ) { return !a.moved; }
		return a.moved ? a.index > b.index : a.index < b.index;
	} );
	QVector<int> order;
	for( const Slot & slot : entries ) { order.append( slot.index ); }
	return order;
}

} // namespace

//! Restores every live object of \a step in one go (SPEC A16: one agent command
//! is one undoable step, however many objects it wrote).
bool ProjectJournal::restoreStep( CheckPoint & step, CheckPoint * redo )
{
	// Capture EVERY live object's current state before restoring ANY of them.
	// The step's objects can contain one another (a dragged clip and the track
	// that serialises it), and a restore reloads the container - Track::restoreState()
	// deletes and re-creates its clips. Capturing the track after the clip has
	// already been put back records the UNDONE position as the redo state, so
	// redo replays the move away again (or undoes it a second time). The states
	// are the post-state of the same step on both sides, so they are all taken
	// while that state is still the live one.
	bool restoredAny = false;
	for( SavedObject & saved : step.objects )
	{
		JournallingObject * jo = m_joIDs.value( saved.joID, nullptr );
		if( jo == nullptr ) { continue; }
		SavedObject current;
		captureState( jo, &current );
		redo->bytes += current.bytes;
		redo->objects.append( current );
		restoredAny = true;
	}
	if( !restoredAny ) { return false; }
	// Q050-520: the order across objects (restoreOrder above): push order, except that an object captured
	// BEFORE a later capture of an object that contains it is restored after that container.
	QVector<JournallingObject*> live;
	for( const SavedObject & saved : step.objects ) { live.append( m_joIDs.value( saved.joID, nullptr ) ); }
	for( const int i : restoreOrder( live ) ) { restoreState( step.objects[i] ); }
	return true;
}

namespace
{
ProjectJournal::ChangeListener s_changeListener;
}

void ProjectJournal::setChangeListener( ChangeListener listener )
{
	s_changeListener = std::move( listener );
}

void ProjectJournal::notifyChange( Change change )
{
	if( s_changeListener ) { s_changeListener( change ); }
}

/*! Runs one recorded operation of an undo or a redo with journalling off, as restoreState() restores an object.
 *  Replaying a step must never record a new one: a step pushed mid-replay empties the redo stack (the steps after
 *  the one being redone are lost) and lands above the step being replayed. Measured with clip.set_record (Q050-514):
 *  its redo arms the clip, and the arm journals a track checkpoint of its own - so the third of three redos answered
 *  `redone:false` and the take's clip was left armed. */
void ProjectJournal::replayAction( const std::function<void()> & action )
{
	const bool previous = isJournalling();
	setJournalling( false );
	action();
	setJournalling( previous );
}

void ProjectJournal::undo()
{
	const StackChangeNotice stackNotice( this );
	while( !m_undoCheckPoints.isEmpty() )
	{
		CheckPoint c = m_undoCheckPoints.pop();
		// The step has left the bounded undo stack; the redo side is not
		// budgeted (it can only hold what the undo stack held) so the bytes are
		// released here and taken back on redo().
		m_retainedBytes -= c.bytes;
		CheckPoint redo;
		// WF-033: the step's pre-state is the same state whichever way it is
		// traversed, so the redo record carries it and hands it back.
		redo.snapshot = c.snapshot;
		redo.snapshotBytes = c.snapshotBytes;
		redo.loaded = c.loaded;
		redo.origin = c.originSerial();  // Q050-520: the same change, whichever stack it is on
		redo.sessionOnly = c.sessionOnly;

		// Objects first: an action may FREE one of them (deleting a MixerChannel
		// frees its models, deleting a Track frees its clips), and a restore
		// after the free would be a restore of a dead journal id.
		bool did = restoreStep( c, &redo );
		bool redoable = true;
		// cluster new-p14-238: the actions replay with journalling suppressed
		// (isReplayingAction): an action that arms a clip journals its arm as a
		// track checkpoint, which mid-replay would clear the redo stack this
		// undo is filling and leave a stray undo step behind the one it took.
		++m_replayDepth;
		for( int i = c.actions.size() - 1; i >= 0; --i )
		{
			// Undo is LIFO, so the recorded operations run in reverse push order
			// and the redo record keeps them in push order.
			const std::function<void()> undoAction = c.actions.at( i ).first;
			const std::function<void()> redoAction = c.actions.at( i ).second;
			if( !undoAction ) { continue; }
			if( redoAction ) { redo.actions.prepend( qMakePair( undoAction, redoAction ) ); }
			else { redoable = false; }
			replayAction( undoAction );
			did = true;
		}
		--m_replayDepth;
		if( !did ) { continue; }
		if( redoable ) { m_redoCheckPoints.push( redo ); }
		else { m_redoCheckPoints.clear(); }
		if( !c.sessionOnly ) { Engine::getSong()->setModified(); }
		notifyChange( Change::Undo );
		break;
	}
}



void ProjectJournal::redo()
{
	const StackChangeNotice stackNotice( this );
	m_redoDecline.clear();
	while( !m_redoCheckPoints.isEmpty() )
	{
		CheckPoint c = m_redoCheckPoints.pop();
		CheckPoint undoState;
		undoState.snapshot = c.snapshot;
		undoState.snapshotBytes = c.snapshotBytes;
		undoState.loaded = c.loaded;
		undoState.origin = c.origin;  // Q050-520: set by undo(); the fresh serial below does not change it
		undoState.sessionOnly = c.sessionOnly;

		bool did = restoreStep( c, &undoState );
		// Redo replays the recorded operations in push order - the order the command ran them, so a
		// later one finds what an earlier one made (a chain before the devices put on it) - and the
		// undo record keeps that order for the next undo to run backwards. cluster new-p14-238: the
		// replay runs with journalling suppressed (isReplayingAction) - see undo().
		bool declined = false;
		++m_replayDepth;
		for( const auto & action : c.actions )
		{
			if( !action.second ) { continue; }
			undoState.actions.append( action );
			replayAction( action.second );
			if( !m_redoDecline.isEmpty() ) { declined = true; break; }
			did = true;
		}
		--m_replayDepth;
		if( declined )
		{
			// The declining action changed nothing, and it is the last action appended. The actions this step
			// replayed before it are taken back, in reverse, and the step goes back on the redo stack: a redo
			// that did nothing is not an applied step, so the undo stack gets no entry for it.
			undoState.actions.removeLast();
			++m_replayDepth;
			for( int i = undoState.actions.size() - 1; i >= 0; --i ) { replayAction( undoState.actions.at( i ).first ); }
			--m_replayDepth;
			m_redoCheckPoints.push( c );
			break;
		}
		if( !did ) { continue; }
		// A fresh serial: the step is a new entry on the stack, and a record
		// that still names the old one must not match it. The caps are re-applied
		// because a client may have LOWERED them while these steps sat on the
		// redo stack.
		undoState.serial = ++m_stepSerial;
		m_undoCheckPoints.push( undoState );
		m_retainedBytes += undoState.bytes;
		trimUndoStack();
		if( !c.sessionOnly ) { Engine::getSong()->setModified(); }
		notifyChange( Change::Redo );
		break;
	}
}

void ProjectJournal::declineRedo( const QString& reason )
{
	m_redoDecline = reason.isEmpty() ? QStringLiteral("the redo changed nothing") : reason;
}

QString ProjectJournal::takeRedoDecline()
{
	const QString reason = m_redoDecline;
	m_redoDecline.clear();
	return reason;
}

bool ProjectJournal::withdrawTopStep( quint64 serial )
{
	const StackChangeNotice stackNotice( this );
	if( m_undoCheckPoints.isEmpty() || m_undoCheckPoints.top().serial != serial ) { return false; }
	m_retainedBytes -= m_undoCheckPoints.top().bytes;
	m_undoCheckPoints.pop();
	return true;
}

void ProjectJournal::markTopStepSessionOnly()
{
	if( !m_undoCheckPoints.isEmpty() ) { m_undoCheckPoints.top().sessionOnly = true; }
}

bool ProjectJournal::canUndo() const
{
	return !m_undoCheckPoints.isEmpty();
}

bool ProjectJournal::canRedo() const
{
	return !m_redoCheckPoints.isEmpty();
}

void ProjectJournal::setStackObserver( std::function<void()> observer )
{
	m_stackObserver = std::move( observer );
}



void ProjectJournal::addJournalCheckPoint( JournallingObject *jo )
{
	const StackChangeNotice stackNotice( this );
	// cluster new-p14-238: a checkpoint requested while undo()/redo() replays a
	// recorded action is the replay's own journalling, not a new edit - taken,
	// it would clear the redo stack and sit behind the step being traversed.
	if( !isJournalling() || isReplayingAction() ) { return; }

	// WF-033: taken before the object's own capture - both are pre-change.
	const Snapshot before = snapshotForObjectStep();
	DataFile dataFile( DataFile::Type::JournalData );
	// cluster new-p14-238: taken through captureState(), so a checkpoint of an
	// object whose own journalling is off (an armed clip's track) still holds
	// that object, with the journal-only payload a restore needs.
	SavedObject captured;
	captureState( jo, &captured );
	dataFile = captured.data;

	const int bytes = serialisedBytes( dataFile );
	m_redoCheckPoints.clear();
	CheckPoint step( jo->id(), dataFile, bytes );
	attachSnapshot( step, before );
	step.serial = ++m_stepSerial;
	m_undoCheckPoints.push( step );
	m_retainedBytes += bytes;
	trimUndoStack();
	notifyChange( Change::Step );
}



void ProjectJournal::addJournalCheckPoint( const QVector<JournallingObject *> &objects )
{
	const StackChangeNotice stackNotice( this );
	// cluster new-p14-238: see the single-object form above.
	if( !isJournalling() || isReplayingAction() ) { return; }

	// One checkpoint, N objects: undo() pops it once and restores all of them,
	// which is what makes one agent command one Ctrl+Z (SPEC A16).
	CheckPoint step;
	int bytes = 0;
	for( JournallingObject * jo : objects )
	{
		if( jo == nullptr ) { continue; }
		SavedObject saved;
		captureState( jo, &saved );
		bytes += saved.bytes;
		step.objects.append( saved );
	}
	if( step.objects.isEmpty() ) { return; }
	step.bytes = bytes;
	attachSnapshot( step, snapshotForObjectStep() );

	m_redoCheckPoints.clear();
	step.serial = ++m_stepSerial;
	m_undoCheckPoints.push( step );
	m_retainedBytes += bytes;
	trimUndoStack();
	notifyChange( Change::Step );
}



void ProjectJournal::addJournalAction( std::function<void()> undoAction, std::function<void()> redoAction )
{
	const StackChangeNotice stackNotice( this );
	// cluster new-p14-238: see addJournalCheckPoint above.
	if( !isJournalling() || !undoAction || isReplayingAction() ) { return; }

	m_redoCheckPoints.clear();
	// An action-only step serialises nothing of its own (its bytes are 0): what
	// it can cost is bounded by the closure it carries, not by a serialised
	// state, and the closure is one recorded operation.
	CheckPoint step = actionCheckPoint( std::move( undoAction ), std::move( redoAction ) );
	attachSnapshot( step, snapshotForActionStep() );
	step.serial = ++m_stepSerial;
	m_undoCheckPoints.push( step );
	trimUndoStack();
	notifyChange( Change::Step );
}



jo_id_t ProjectJournal::allocID(JournallingObject* obj)
{
	jo_id_t id;
	for (jo_id_t tid = fastRand(); m_joIDs.contains(id = tid % EO_ID_MSB | EO_ID_MSB); tid++) {}
	m_joIDs[id] = obj;
	return id;
}


void ProjectJournal::reallocID( const jo_id_t _id, JournallingObject * _obj )
{
	//printf("realloc %d %d\n", _id, _obj );
//	if( m_joIDs.contains( _id ) )
	{
		m_joIDs[_id] = _obj;
	}
}




jo_id_t ProjectJournal::idToSave( jo_id_t id )
{
	return id & ~EO_ID_MSB;
}

jo_id_t ProjectJournal::idFromSave( jo_id_t id )
{
	return id | EO_ID_MSB;
}




void ProjectJournal::mergeCheckpointsFrom( int depth )
{
	const StackChangeNotice stackNotice( this );
	if( depth < 0 || depth > m_undoCheckPoints.size() ) { return; }
	const int excess = m_undoCheckPoints.size() - depth;
	if( excess <= 1 ) { return; }
	// WF-033: a window holding steps a load put back is not one edit (see CheckPoint::loaded).
	for( int i = depth; i < m_undoCheckPoints.size(); ++i )
	{
		if( m_undoCheckPoints.at( i ).loaded ) { return; }
	}

	// For each OBJECT, the earliest capture wins: that is the state before the
	// command, and restoring a later capture would undo only part of it.
	CheckPoint merged;
	merged.sessionOnly = true;  // and-ed below: session-only only when every merged step is
	QSet<jo_id_t> seen;
	// The bytes of the window that are NOT captured object states: the document
	// a STRUCTURAL step carries in its closure and was charged when it was
	// pushed (addJournalStructure). A merge keeps every recorded operation, so
	// those documents stay retained and have to stay COUNTED - re-summing the
	// surviving captures alone would report a step smaller than what it holds.
	qint64 carriedDocuments = 0;
	for( int i = depth; i < m_undoCheckPoints.size(); ++i )
	{
		const CheckPoint & step = m_undoCheckPoints.at( i );
		qint64 captured = 0;
		for( const SavedObject & saved : step.objects )
		{
			captured += saved.bytes;
			if( seen.contains( saved.joID ) ) { continue; }
			seen.insert( saved.joID );
			merged.objects.append( saved );
		}
		// Every recorded operation is kept, in push order.
		merged.actions += step.actions;
		merged.sessionOnly = merged.sessionOnly && step.sessionOnly;
		carriedDocuments += step.bytes - captured;
	}
	if( merged.empty() ) { m_undoCheckPoints.remove( depth, excess ); return; }

	// The FIRST step of the window keeps its identity: a record that already
	// names it stays valid through the merge. The bytes are re-summed from the
	// surviving captures (a later capture of the same object is dropped, so the
	// step is smaller than the sum of what it replaces) plus the documents the
	// surviving operations still hold.
	merged.serial = m_undoCheckPoints.at( depth ).serial;
	merged.origin = m_undoCheckPoints.at( depth ).origin;
	// WF-033: the earliest step's pre-state is the state before the command.
	merged.snapshot = m_undoCheckPoints.at( depth ).snapshot;
	merged.snapshotBytes = m_undoCheckPoints.at( depth ).snapshotBytes;
	merged.bytes = 0;
	for( const SavedObject & saved : merged.objects ) { merged.bytes += saved.bytes; }
	merged.bytes += carriedDocuments;
	for( int i = depth; i < m_undoCheckPoints.size(); ++i )
	{
		m_retainedBytes -= m_undoCheckPoints.at( i ).bytes;
	}

	m_undoCheckPoints.remove( depth, excess );
	m_undoCheckPoints.push( merged );
	m_retainedBytes += merged.bytes;
}



void ProjectJournal::mergeCheckpointsSince( quint64 serial )
{
	// Serials rise from the bottom of the stack to the top, so the window is the
	// run of steps at the top whose serial is newer than the mark.
	int depth = m_undoCheckPoints.size();
	while( depth > 0 && m_undoCheckPoints.at( depth - 1 ).serial > serial ) { --depth; }
	mergeCheckpointsFrom( depth );
}

void ProjectJournal::clearJournal()
{
	const StackChangeNotice stackNotice( this );
	m_undoCheckPoints.clear();
	m_redoCheckPoints.clear();
	// A fresh document starts with a fresh accounting. m_stepSerial is NOT
	// rewound: serials must stay unique for the life of the journal, so a record
	// left over from the previous document can never match a new step.
	m_retainedBytes = 0;
	m_evicted = 0;
	m_newestEvictedSerial = m_stepSerial;  // every step of the previous document is gone for good
	m_coalesced = 0;
	notifyChange( Change::ProjectReplaced );

	for( JoIdMap::Iterator it = m_joIDs.begin(); it != m_joIDs.end(); )
	{
		if( it.value() == nullptr )
		{
			it = m_joIDs.erase( it );
		}
		else
		{
			++it;
		}
	}
}

void ProjectJournal::stopAllJournalling()
{
	for( JoIdMap::Iterator it = m_joIDs.begin(); it != m_joIDs.end(); ++it)
	{
		if( it.value() != nullptr )
		{
			it.value()->setJournalling(false);
		}
	}
	setJournalling(false);
}



} // namespace lmms
