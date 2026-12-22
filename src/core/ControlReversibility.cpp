/*
 * ControlReversibility.cpp - the machinery of the SPEC A16 reversibility
 *                            contract: the table lookup and the shared
 *                            undo-step helper. The table itself is data and
 *                            lives in ControlReversibilityTable.cpp.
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

#include "ControlReversibility.h"

#include <atomic>
#include <utility>

#include "Engine.h"
#include "JournallingObject.h"
#include "ProjectJournal.h"

namespace lmms
{
namespace control
{

namespace
{

//! TEST SEAM state (setStructuralRefusalForTest): -1 disarmed; otherwise how many structural steps may still
//! record before the next one is refused. Checked in addStructuralUndoStep, fired once, then disarmed.
std::atomic<int> g_structuralStepsToAllowForTest{-1};

} // namespace

void setStructuralRefusalForTest(int allowSuccessfulSteps)
{
	g_structuralStepsToAllowForTest.store(allowSuccessfulSteps, std::memory_order_relaxed);
}

QString reversibilityClassName(ReversibilityClass cls)
{
	switch (cls)
	{
		case ReversibilityClass::NotMutating: return QStringLiteral("not_mutating");
		case ReversibilityClass::TrueInverse: return QStringLiteral("true_inverse");
		case ReversibilityClass::Snapshot: return QStringLiteral("snapshot");
		case ReversibilityClass::Irreversible: return QStringLiteral("irreversible");
	}
	return QString();
}

ReversibilityClass reversibilityClassFromName(const QString& name)
{
	if (name == QLatin1String("true_inverse")) { return ReversibilityClass::TrueInverse; }
	if (name == QLatin1String("snapshot")) { return ReversibilityClass::Snapshot; }
	if (name == QLatin1String("irreversible")) { return ReversibilityClass::Irreversible; }
	return ReversibilityClass::NotMutating;
}

ReversibilityTable& ReversibilityTable::instance()
{
	static ReversibilityTable table;
	return table;
}

namespace
{

//! Inserts one literal block of the contract table (see the constructor).
void insertRows(QHash<QString, ReversibilityEntry>* entries, const ReversibilityRow* rows,
	int rowCount)
{
	if (entries == nullptr || rows == nullptr) { return; }
	for (int i = 0; i < rowCount; ++i)
	{
		const ReversibilityRow& row = rows[i];
		ReversibilityEntry entry;
		entry.command = QString::fromUtf8(row.command);
		entry.cls = row.cls;
		entry.reason = QString::fromUtf8(row.reason);
		entry.mechanism = QString::fromUtf8(row.mechanism);
		entry.fallback = QString::fromUtf8(row.fallback);
		entry.reversible = row.reversible;
		// A null coalescing declaration is the common case: the command never
		// groups with its neighbour.
		if (row.coalesceTarget != nullptr)
		{
			entry.coalesceTarget = QString::fromUtf8(row.coalesceTarget);
		}
		entries->insert(entry.command, entry);
	}
}

} // namespace

ReversibilityTable::ReversibilityTable() :
	m_entries()
{
	// ONE table, assembled from its THREE literal blocks (see the header): the
	// rows whose inverse is a live checkpoint, the rows whose inverse is a
	// bounded recorded state, and the rows that have no inverse at all. Every
	// consumer still reads one contract.
	int rowCount = 0;
	const ReversibilityRow* rows = reversibilityRowTable(&rowCount);
	int snapshotCount = 0;
	const ReversibilityRow* snapshots = reversibilitySnapshotRowTable(&snapshotCount);
	int passiveCount = 0;
	const ReversibilityRow* passive = reversibilityPassiveRowTable(&passiveCount);
	int stemCount = 0;
	// The stem.* rows live in their own file (ControlReversibilityTableStems.cpp)
	// and are EMPTY when the feature is compiled out, so the join needs no guard
	// of its own and the release configuration's row count is untouched.
	const ReversibilityRow* stems = reversibilityStemRowTable(&stemCount);
	insertRows(&m_entries, rows, rowCount);
	insertRows(&m_entries, snapshots, snapshotCount);
	insertRows(&m_entries, passive, passiveCount);
	insertRows(&m_entries, stems, stemCount);
}

const ReversibilityEntry* ReversibilityTable::lookup(const QString& command) const
{
	const auto it = m_entries.constFind(command);
	return it == m_entries.constEnd() ? nullptr : &it.value();
}

QStringList ReversibilityTable::commandIds() const
{
	QStringList ids = m_entries.keys();
	ids.sort();
	return ids;
}

QVector<ReversibilityEntry> ReversibilityTable::entries() const
{
	QVector<ReversibilityEntry> out;
	for (const QString& id : commandIds())
	{
		out.append(*lookup(id));
	}
	return out;
}

// ---------------------------------------------------------------------------
// the shared undo-step helpers
// ---------------------------------------------------------------------------

void addUndoStep(std::function<void()> undo, std::function<void()> redo)
{
	ProjectJournal* journal = Engine::projectJournal();
	if (journal == nullptr || !undo) { return; }
	journal->addJournalAction(std::move(undo), std::move(redo));
}

void markLastUndoStepSessionOnly()
{
	if (ProjectJournal* journal = Engine::projectJournal()) { journal->markTopStepSessionOnly(); }
}

void addUndoStep(const QVector<JournallingObject*>& journallingObjects)
{
	ProjectJournal* journal = Engine::projectJournal();
	if (journal == nullptr) { return; }
	journal->addJournalCheckPoint(journallingObjects);
}

//! A structural step (task #664): the same recorded pair as addUndoStep()
//! above, with the document the closure carries MEASURED and counted against
//! the stack's byte budget - see the declaration for why that is the whole
//! difference.
//!
//! TRUE only when the step was really pushed. ProjectJournal::addJournalStructure()
//! refuses a step while the journal is not journalling, so the flag is asked
//! BEFORE the call: a step that was refused is not an inverse, and the caller
//! has to be able to say so (new-p14-81).
bool addStructuralUndoStep(std::function<void()> undo, std::function<void()> redo,
	qint64 payloadBytes)
{
	// TEST SEAM (setStructuralRefusalForTest): a one-shot refusal of a structural step, so a test can drive the
	// journalling-on refusal path (the step recorded, the NEXT structural step refused) that un-journalling
	// cannot reach — that refuses every step from the first. Checked before the journal, and disarmed by firing.
	const int allow = g_structuralStepsToAllowForTest.load(std::memory_order_relaxed);
	if (allow >= 0)
	{
		if (allow == 0)
		{
			g_structuralStepsToAllowForTest.store(-1, std::memory_order_relaxed);
			return false;
		}
		g_structuralStepsToAllowForTest.store(allow - 1, std::memory_order_relaxed);
	}
	ProjectJournal* journal = Engine::projectJournal();
	if (journal == nullptr || !undo || !journal->isJournalling()) { return false; }
	journal->addJournalStructure(std::move(undo), std::move(redo), payloadBytes);
	return true;
}

// The record the header declares, and the same discipline ControlStructuralSupport
// keeps for a device recreate: a journal action's closure is `void`, so a file
// operation that fails has no other way to reach control.undo. UI thread only -
// an undo is a control-thread operation, never an audio one.
namespace
{
QString g_actionRestoreFailure;
} // namespace

void recordActionRestoreFailure(const QString& reason) { g_actionRestoreFailure = reason; }

QString takeActionRestoreFailure()
{
	const QString reason = g_actionRestoreFailure;
	g_actionRestoreFailure.clear();
	return reason;
}

void clearActionRestoreFailure() { g_actionRestoreFailure.clear(); }

} // namespace control
} // namespace lmms
