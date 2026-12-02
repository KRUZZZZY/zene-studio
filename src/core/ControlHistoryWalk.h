/*
 * ControlHistoryWalk.h - one undo step, taken on a chosen transaction record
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

#ifndef LMMS_CONTROL_HISTORY_WALK_H
#define LMMS_CONTROL_HISTORY_WALK_H

namespace lmms
{

class ControlRegistry;
struct ControlResult;

namespace control
{

/*! One undo step, on the record \a skipNewestRecords places below the newest
 *  (0 is what control.undo's own handler takes: the newest record).
 *
 *  Why the depth exists, and why it is NOT a control.undo argument: control.undo
 *  follows the established contract that the inverse command it dispatches records
 *  its own transaction (tests/src/core/ControlRegistryNestingTest.cpp:
 *  undoThroughACommandInverseRecordsTheInverseRun), so a second control.undo
 *  reverses the inverse. A walk of several steps therefore cannot step over such a
 *  record by calling control.undo again - it has to say which record it means.
 *
 *  control.history_jump's record walk reads this: the Undo History panel's rows ARE
 *  the records (control.transactions), so the walk names a row and goes there,
 *  passing the process records above it instead of spending its whole count on one.
 *  control.undo itself always asks for depth 0, so its one-step behaviour and its
 *  reply are unchanged.
 */
ControlResult undoRecordStep(ControlRegistry& registry, int skipNewestRecords);

} // namespace control

} // namespace lmms

#endif // LMMS_CONTROL_HISTORY_WALK_H
