/*
 * ControlCommandsHistoryJump.cpp - control.history_jump: several undo or redo steps at once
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
 *
 */

/*! 0.5.0 W3 L13 (WF-102 undo history): going back to a point in the history in one go - the Undo History
 *  panel's double-click. It is control.undo (or control.redo) run 'steps' times, so every rule of those
 *  holds for each step: an irreversible command stops the walk, typed, where it stands, and a coalesced run
 *  is one step. It records nothing of its own. */

/*! gui-1202: 'steps' counts undo CALLS, and one of them can be spent on a process record - a command whose
 *  inverse is a command (script.set_memory_budget, control.set_undo_depth, project.set_undo_history). Its
 *  undo records the inverse run by contract (ControlCommandsControl.cpp undoByCommand), so the next
 *  control.undo reverses that run instead of going deeper and the project edit UNDERNEATH is never reached:
 *  measured, a track.add recorded before script.set_memory_budget stayed in the song while the panel's Undo
 *  to Here reported a completed undo (the sweep's "did not visibly revert the project").
 *
 *  'record' is the answer for a caller that walks ROWS, which is what control.transactions publishes and what
 *  the panel's list is: it names the row to reach, 0 being the newest. The walk then goes record by record -
 *  a record that names a journal step unwinds the stack down to and including that step (an editor edit with
 *  no record in between is unwound with it, as control.undo already does), and a process record dispatches
 *  its inverse once - so a process record above the target is passed instead of consuming the whole jump.
 *  'steps' keeps its meaning for every existing caller, including control.redo's walk. */

#include <cstdlib>
#include <optional>

#include "ControlHistoryWalk.h"
#include "ControlRegistry.h"
#include "ControlRegistryGroups.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "ProjectJournal.h"

namespace lmms
{

using namespace control;

namespace
{

constexpr int MaxJump = 1000;

//! Run @a step (control.undo or control.redo) up to @a count times, stopping at the first that did nothing
//! (its reply's @a done flag false) or failed; how many took, and the last reply.
int walk(const QString& step, const QString& done, int count, ControlResult* last)
{
	int taken = 0;
	while (taken < count)
	{
		*last = ControlRegistry::instance()->invoke(step);
		if (!last->ok || !last->result.value(done).toBool()) { break; }
		++taken;
	}
	return taken;
}

//! One undo on the record @a cursor places below the newest; how many records that call appended, or -1
//! when it took no step (the reply is in @a last). A command inverse's run records itself, hence the count.
int undoAt(ControlRegistry& registry, int cursor, ControlResult* last)
{
	const int before = registry.transactionCount();
	*last = control::undoRecordStep(registry, cursor);
	if (!last->ok || !last->result.value(QStringLiteral("undone")).toBool()) { return -1; }
	return registry.transactionCount() - before;
}

//! Undo the record @a cursor places below the newest: a record that names a journal step unwinds the retained
//! steps down to and including it (control.undo unwinds an editor edit that left no record of its own on the
//! way), a process record dispatches its inverse once. Returns the records it appended, or nullopt when it
//! took no step - @a last then says why, and the walk stops there, as one control.undo would.
std::optional<int> undoRecordAt(ControlRegistry& registry, ProjectJournal* journal, int cursor, ControlResult* last)
{
	const ControlRegistry::Transaction* record = registry.transactionBelow(cursor);
	if (record == nullptr) { return std::nullopt; }
	const quint64 step = record->step;
	if (step == 0) { return undoAt(registry, cursor, last); }  // a process record: its inverse, once
	int appended = 0;
	while (journal != nullptr && journal->canUndo() && journal->topStepSerial() >= step)
	{
		const int took = undoAt(registry, cursor, last);
		if (took < 0) { return std::nullopt; }
		appended += took;
	}
	return appended;
}

/*! Walk down to the record @a target places below the newest and stop there: the row the caller named and
 *  every step after it, which is what "undo to here" means. A process record on the way is undone, not
 *  counted against the rows still to reach, so the project edit underneath is reached instead of being left
 *  in place (gui-1202). Every rule of control.undo still holds for each step: an irreversible record stops
 *  the walk where it stands and 'stopped' says why.
 */
ControlResult jumpToRecord(ControlRegistry& registry, int target)
{
	ProjectJournal* journal = Engine::projectJournal();
	ControlResult last = ControlResult::success();
	int reached = 0;
	int cursor = 0;
	while (reached <= target)
	{
		const std::optional<int> appended = undoRecordAt(registry, journal, cursor, &last);
		if (!appended) { break; }
		cursor += 1 + *appended;  // past the record and past the run its own undo recorded, if any
		++reached;
	}
	if (reached == 0 && !last.ok) { return last; }
	QJsonObject out{{QStringLiteral("steps"), -reached}, {QStringLiteral("asked"), -(target + 1)},
		{QStringLiteral("record"), target}, {QStringLiteral("stopped"), last.ok ? QString() : last.errorMessage}};
	return ControlResult::success(out);
}

ControlResult historyJump(const QJsonObject& args)
{
	if (args.contains(QStringLiteral("record")))
	{
		return jumpToRecord(*ControlRegistry::instance(), args.value(QStringLiteral("record")).toInt());
	}
	if (!args.contains(QStringLiteral("steps")))
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("control.history_jump needs 'steps' (how many) or 'record' (the row to reach, 0 = newest)"));
	}
	const int steps = args.value(QStringLiteral("steps")).toInt();
	if (steps == 0) { return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("'steps' is negative to undo, positive to redo")); }
	const bool back = steps < 0;
	ControlResult last = ControlResult::success();
	const int taken = walk(back ? QStringLiteral("control.undo") : QStringLiteral("control.redo"),
		back ? QStringLiteral("undone") : QStringLiteral("redone"), std::abs(steps), &last);
	if (taken == 0 && !last.ok) { return last; }
	return ControlResult::success({{QStringLiteral("steps"), back ? -taken : taken}, {QStringLiteral("asked"), steps},
		{QStringLiteral("stopped"), last.ok ? QString() : last.errorMessage}});
}

} // namespace

void registerHistoryJumpCommand(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("control.history_jump");
	cmd.group = QStringLiteral("control");
	cmd.verb = QStringLiteral("history_jump");
	cmd.description = QStringLiteral("Walk the undo history several steps at once: 'steps' negative undoes that many, positive "
		"redoes them - control.undo / control.redo run in turn, so an irreversible command stops the walk where it stands "
		"('stopped' says why) and a coalesced run is one step. 'steps' in the reply is how far it went. 'record' names a "
		"ROW of control.transactions instead (0 = the newest, the order the Undo History panel lists): the walk goes down "
		"to that row, undoing a process record on the way (script.set_memory_budget, control.set_undo_depth) by its "
		"recorded inverse and passing it, so the project edit underneath is reached; the reply puts the rows walked in "
		"'steps' and the row in 'record'. An irreversible row still stops the walk, typed.");
	cmd.argsSchema = objectSchema({{QStringLiteral("steps"), integerProperty(-MaxJump, MaxJump)},
		{QStringLiteral("record"), integerProperty(0, MaxJump)}}, {});
	cmd.resultSchema = objectProperty();
	cmd.handler = historyJump;
	registry.registerCommand(cmd);
}

} // namespace lmms
