/*
 * ProjectJournalStructural.cpp - the STRUCTURAL undo step: an inverse carried
 *                                by a measured document (Zene Studio, task #664,
 *                                feature row 75).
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
 */

/*
 * WHY THIS IS ITS OWN TRANSLATION UNIT
 *
 * The same reason ProjectJournalBounds.cpp is: ProjectJournal.cpp is
 * upstream-inherited code this fork declares in tests/upstream-modifications.txt,
 * and the fork's per-file length ratchet measures a file as a unit. A new step
 * KIND belongs beside the bound and the coalescing primitive - the mechanism's
 * own additions - rather than in the middle of the historical stack.
 *
 * WHAT THE KIND IS, AND WHY THE ACTION CHECKPOINT WAS NOT ENOUGH
 *
 * An action checkpoint (`addJournalAction`) records a pair of operations and
 * declares its serialised size to be zero, because nothing is serialised: the
 * operations are closures. That is right for a scalar (a settings value, a
 * transport flag) and wrong for a STRUCTURE. A structural inverse carries the
 * document it captured - a deleted track's own XML with its clips and their
 * notes, a removed device's state - and that document is not free. Measured on
 * this tree: a four-clip track snapshot is a few KB and the same headroom as a
 * full Song checkpoint is 16 MiB, so a hundred structural deletes would sit
 * under the count cap while the byte budget reported ZERO retained bytes and
 * evicted nothing. The declared budget would then be a number that never
 * applies to the steps most likely to be large.
 *
 * So the step KIND is the same recorded pair with the payload measured and
 * counted: eviction, `retainedBytes()` and the `bounded` flag a client reads
 * then treat a structural step exactly as they treat a captured object state.
 */

#include <climits>
#include <utility>

#include "ProjectJournal.h"
#include "Engine.h"
#include "Song.h"

namespace lmms
{

void ProjectJournal::addJournalStructure( std::function<void()> undoAction,
	std::function<void()> redoAction, qint64 payloadBytes )
{
	const StackChangeNotice stackNotice( this );
	// cluster new-p14-238: replay journalling suppressed, as in addJournalAction.
	if( !isJournalling() || !undoAction || isReplayingAction() ) { return; }

	m_redoCheckPoints.clear();

	CheckPoint step = actionCheckPoint( std::move( undoAction ), std::move( redoAction ) );
	// The document the closure holds, measured by its caller (one measurement,
	// taken where the document was written). Clamped rather than trusted: the
	// per-step field is an int, and a caller reporting more than that has
	// already been refused a capture upstream - counting a wrapped negative
	// would CREDIT the budget instead of charging it.
	step.bytes = payloadBytes < 0 ? 0
		: static_cast<int>( payloadBytes > static_cast<qint64>( INT_MAX ) ? INT_MAX : payloadBytes );
	// WF-033: pushed after its change, so only the pre-command capture fits.
	attachSnapshot( step, snapshotForActionStep() );
	step.serial = ++m_stepSerial;
	m_undoCheckPoints.push( step );
	m_retainedBytes += step.bytes;
	trimUndoStack();
	notifyChange( Change::Step );
}

int ProjectJournal::discardTopSteps( int count )
{
	const StackChangeNotice stackNotice( this );
	int dropped = 0;
	while( dropped < count && !m_undoCheckPoints.isEmpty() )
	{
		m_retainedBytes -= m_undoCheckPoints.last().bytes;
		m_undoCheckPoints.removeLast();
		++dropped;
	}
	return dropped;
}

bool ProjectJournal::rollBackTopStep()
{
	const StackChangeNotice stackNotice( this );
	if( m_undoCheckPoints.isEmpty() ) { return false; }
	CheckPoint step = m_undoCheckPoints.pop();
	m_retainedBytes -= step.bytes;
	// The same order undo() uses: objects first (an action may free one of them), then the recorded
	// operations in reverse push order. restoreStep() captures a redo record, which is dropped.
	CheckPoint discarded;
	restoreStep( step, &discarded );
	for( int i = step.actions.size() - 1; i >= 0; --i )
	{
		if( step.actions.at( i ).first ) { step.actions.at( i ).first(); }
	}
	Engine::getSong()->setModified();
	notifyChange( Change::Undo );
	return true;
}

int ProjectJournal::discardLoadedSteps()
{
	return detachLoadedSteps().steps.size();
}

ProjectJournal::LoadedSteps ProjectJournal::detachLoadedSteps()
{
	const StackChangeNotice stackNotice( this );
	LoadedSteps detached;
	// Newest first off the stack, prepended back: the detached run keeps push order, so reattaching it
	// below the newer steps leaves the stack exactly as the load left it.
	for( int i = m_undoCheckPoints.size() - 1; i >= 0; --i )
	{
		if( !m_undoCheckPoints.at( i ).loaded ) { continue; }
		m_retainedBytes -= m_undoCheckPoints.at( i ).bytes;
		detached.steps.prepend( m_undoCheckPoints.at( i ) );
		m_undoCheckPoints.remove( i );
	}
	return detached;
}

void ProjectJournal::reattachLoadedSteps( LoadedSteps && loaded )
{
	const StackChangeNotice stackNotice( this );
	for( int i = 0; i < loaded.steps.size(); ++i )
	{
		m_undoCheckPoints.insert( i, loaded.steps.at( i ) );
		m_retainedBytes += loaded.steps.at( i ).bytes;
	}
	loaded.steps.clear();
}

} // namespace lmms
