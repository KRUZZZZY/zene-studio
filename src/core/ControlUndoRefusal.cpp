/*
 * ControlUndoRefusal.cpp - the refusal rules control.undo answers with, and what control.undo_depth reports as
 *                          `can_undo` from the same rules (Q050-512); the file a project save really writes.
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

#include "ControlUndoRefusal.h"

#include <QFileInfo>
#include <QJsonObject>

#include "ControlReversibility.h"
#include "DataFile.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "UndoHistory.h"

namespace lmms
{

namespace
{

//! The message a refused undo carries: which command, why it has no inverse,
//! and what to do instead. A refusal that does not name the fallback is a dead
//! end for an agent, so the fallback is not optional here.
QString irreversibleUndoMessage(const ControlRegistry::Transaction& tx,
	const control::ReversibilityEntry* entry)
{
	QString message = QStringLiteral("cannot undo '%1' (class '%2'): ").arg(tx.command, tx.cls);
	message += (entry != nullptr && !entry->reason.isEmpty())
		? entry->reason
		: QStringLiteral("no inverse is recorded for it");
	if (!tx.mechanism.isEmpty()) { message += QStringLiteral(" [") + tx.mechanism + QLatin1Char(']'); }
	const QString fallback = entry == nullptr ? QString() : entry->fallback;
	message += fallback.isEmpty()
		? QStringLiteral("; there is no fallback: the change cannot be reversed")
		: QStringLiteral("; instead: ") + fallback;
	return message;
}

/*! E19: the refusal for a record whose inverse is the journal but whose call left NO
 *  step on it. Unwinding the journal then would take back an OLDER edit than the one
 *  asked about - an inverse that "depends entirely on a checkpoint existing" is
 *  one-way when none exists, and says so rather than pretending.
 */
QString unjournalledMessage(const ControlRegistry::Transaction& record)
{
	return QStringLiteral("cannot undo '%1': its inverse is an undo step on the project journal, but the "
		"call left none there (nothing it changed was checkpointed), so unwinding the journal now would "
		"take back an OLDER edit than the one asked for. Its before-state is in control.transactions; "
		"re-drive the previous values by hand").arg(record.command);
}

/*! WF-033 (docs/UNDO-HISTORY-PERSISTENCE.md): a project opened WITH its saved undo history. The open itself
 *  cannot be undone and its record says so, but the steps it loaded can - and while that record is still the
 *  newest, nothing recorded has been pushed above them, so the journal's newest step is one of them. */
bool undoesLoadedHistory(const ControlRegistry::Transaction& top)
{
	const quint64 loaded = UndoHistory::instance().loadedTopSerial();
	const ProjectJournal* journal = Engine::projectJournal();
	return loaded != 0 && top.step == loaded && journal != nullptr && journal->canUndo();
}

//! The typed refusal for a record whose step the stack's bound EVICTED (see undoLastCommand), or nullopt.
std::optional<ControlResult> evictedRefusal(const ControlRegistry::Transaction& top, const ProjectJournal* journal)
{
	// A step a redo pushed back keeps its ORIGIN serial (Q050-520), so a later eviction of older serials does not
	// make it look evicted while it is still retained.
	if (top.step == 0 || journal == nullptr || top.step > journal->newestEvictedSerial()
		|| journal->holdsOrigin(top.step))
	{
		return std::nullopt;
	}
	return ControlResult::failure(ControlErrorKind::Irreversible,
		QStringLiteral("cannot undo '%1': the undo step this record describes was EVICTED by the "
			"stack's bound (cap %2 steps / %3 bytes), so undoing now would take back a LATER edit "
			"than the one asked for. Read control.undo_depth's evicted/bounded fields to see the "
			"bound at work, raise the caps with control.set_undo_depth, or re-drive the edit")
			.arg(top.command)
			.arg(journal->maxUndoStates())
			.arg(journal->maxUndoBytes()));
}

} // namespace

namespace control
{

//! True when @a record's inverse is a registered COMMAND (a file revision, say), which control.undo dispatches instead
//! of unwinding the journal.
bool undoesByCommand(const ControlRegistry& registry, const ControlRegistry::Transaction& record)
{
	const QJsonObject inverse = record.inverse;
	return inverse.value(QStringLiteral("applies")).toString(QStringLiteral("journal")) == QLatin1String("command")
		&& registry.hasCommand(inverse.value(QStringLiteral("op")).toString());
}

/*! The typed refusal control.undo answers for @a top, the newest record, or nullopt when it will act on it. ONE
 *  definition for the command and for what control.undo_depth reports as `can_undo` (Q050-512: after a first save
 *  `can_undo` said true while control.undo refused `irreversible`). In this order, which is the contract:
 *   1. a record with no inverse - unless it is a project.open that loaded its saved undo history;
 *   2. a record whose step the bound evicted;
 *   3. a journal-inverse record whose call left no step on the journal. */
std::optional<ControlResult> undoRefusal(const ControlRegistry& registry, const ControlRegistry::Transaction& top,
	const ProjectJournal* journal)
{
	if (!top.reversible)
	{
		if (undoesLoadedHistory(top)) { return std::nullopt; }
		return ControlResult::failure(ControlErrorKind::Irreversible,
			irreversibleUndoMessage(top, control::ReversibilityTable::instance().lookup(top.command)));
	}
	if (std::optional<ControlResult> evicted = evictedRefusal(top, journal)) { return evicted; }
	if (undoesByCommand(registry, top)) { return std::nullopt; }
	// An asynchronous command may leave its journal step after it answered.
	const bool stepLater = top.inverse.value(QStringLiteral("applies")).toString() == QLatin1String("journal_later");
	if (top.step == 0 && journal != nullptr && !stepLater)
	{
		return ControlResult::failure(ControlErrorKind::Irreversible, unjournalledMessage(top));
	}
	return std::nullopt;
}

UndoAvailability controlUndoAvailability()
{
	UndoAvailability out;
	const ProjectJournal* journal = Engine::projectJournal();
	out.journalCanUndo = journal != nullptr && journal->canUndo();
	const ControlRegistry* registry = ControlRegistry::instance();
	const ControlRegistry::Transaction* top = registry != nullptr ? registry->lastTransaction() : nullptr;
	if (top == nullptr) { out.canUndo = out.journalCanUndo; return out; }
	if (std::optional<ControlResult> refused = undoRefusal(*registry, *top, journal))
	{
		out.refusedBy = top->command;
		out.refusal = refused->errorMessage;
		return out;
	}
	out.canUndo = (top->reversible && undoesByCommand(*registry, *top)) || out.journalCanUndo;
	return out;
}



QString projectPathWithExtension(const QString& path)
{
	return DataFile(DataFile::Type::SongProject).nameWithExtension(path);
}

bool isSessionProjectFile(const QString& path)
{
	const QString session = Engine::getSong()->projectFileName();
	return !session.isEmpty() && QFileInfo(path).absoluteFilePath() == QFileInfo(session).absoluteFilePath();
}

void noteProjectFileReplaced(const QString& path)
{
	if (isSessionProjectFile(path)) { Engine::getSong()->setModified(); }
}

} // namespace control

} // namespace lmms
