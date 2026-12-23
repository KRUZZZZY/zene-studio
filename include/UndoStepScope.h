/*
 * UndoStepScope.h - one undo step for a UI gesture that pushes several journal checkpoints
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of Zene Studio - https://lmms.io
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

#ifndef LMMS_UNDO_STEP_SCOPE_H
#define LMMS_UNDO_STEP_SCOPE_H

#include "Engine.h"
#include "ProjectJournal.h"

namespace lmms
{

/*! Cluster new-p14-175. Every checkpoint pushed while the scope is open is folded into ONE undo step when it
 *  closes (the earliest capture of each object wins), the way ControlRegistry::runHandler makes one control
 *  command one Ctrl+Z.
 *
 *  The window is named by SERIAL and held against eviction, not named by stack depth: a bounded journal evicts
 *  from the bottom at every push, so a depth taken before the work goes stale (a full history, a count cap of 1
 *  or a tiny byte budget would evict the gesture's own first checkpoint, or leave the merge window empty).
 *  While the hold is open no bound evicts a step pushed after the scope opened; the bounds apply to the settled
 *  stack when the outermost hold is released. Scopes nest: the inner one folds its own window, the outer one
 *  folds the whole gesture. UI thread only, like every journal call. */
class UndoStepScope
{
public:
	UndoStepScope() : m_journal(Engine::projectJournal())
	{
		if (m_journal != nullptr)
		{
			m_serialBefore = m_journal->topStepSerial();
			m_previousFloor = m_journal->holdEvictionAfter(m_serialBefore);
		}
	}

	~UndoStepScope()
	{
		if (m_journal != nullptr)
		{
			m_journal->mergeCheckpointsSince(m_serialBefore);
			m_journal->releaseEvictionHold(m_previousFloor);
		}
	}

	UndoStepScope(const UndoStepScope&) = delete;
	UndoStepScope& operator=(const UndoStepScope&) = delete;

private:
	ProjectJournal* m_journal;
	quint64 m_serialBefore = 0;
	quint64 m_previousFloor = 0;
};

} // namespace lmms

#endif // LMMS_UNDO_STEP_SCOPE_H
