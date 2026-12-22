/*
 * ControlTransactions.cpp - the transaction record the control registry keeps
 *                          for each undo step (SPEC A16 deliverable 2), and the
 *                          COALESCING of that record with the run it belongs to.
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

/*
 * ONE RECORD PER UNDO STEP. The record is bounded TWO ways - a count cap and a
 * total byte cap - and evicted FIFO, so the newest record (the one control.undo
 * reads) is never the one dropped. The byte cap is applied to each record BEFORE it
 * is retained (boundRecord): its prose is counted, its before-state is truncated to
 * what remains, and a record that cannot be made to fit at all is refused rather
 * than stored over the cap (cluster 5020). A record whose journal step a bound has
 * evicted is REFUSED by control.undo rather than unwound, which is what the
 * `step` serial on the record is for; see ControlCommandsControl.cpp.
 *
 * The record's own accounting lives here, next to the coalescing that changes it,
 * rather than in ControlRegistry.cpp - which is at the file-length ratchet's
 * limit and answers a different question ("how does a command get dispatched?").
 * These are still ControlRegistry's own member functions.
 */

#include <QByteArray>
#include <QJsonDocument>

#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "Engine.h"
#include "ProjectJournal.h"

namespace lmms
{

// The record list and the undo stack are ONE history (cluster new-p8-80): a record may
// outlive its step - control.undo refuses that, typed, on the record's serial - but a
// record must never be evicted while its step is still undoable, because everything that
// names a step names it THROUGH a record (control.undo, control.history_jump and the Undo
// History panel's rows). The live policy follows the journal's current configurable
// bounds (recordCountCap/recordByteCap below) and only ever evicts records whose step has
// left journal retention; live-step records are reduced instead. The constants below are
// the no-journal fallback and the default journal budget.
static_assert(control::MaxTransactionBytes >= ProjectJournal::DefaultMaxUndoBytes,
	"the transaction record fallback byte cap must not be tighter than the default undo "
	"stack budget");

int control::serialisedRecordBytes(const ControlRegistry::Transaction& tx)
{
	// The two JSON halves plus the mechanism text plus the command id: exactly
	// what a record occupies on the wire, and exactly what MaxTransactionBytes
	// bounds. Called from the append path AND from a coalesced run's
	// re-measurement, so the two cannot drift.
	return QJsonDocument(tx.before).toJson(QJsonDocument::Compact).size()
		+ QJsonDocument(tx.inverse).toJson(QJsonDocument::Compact).size()
		+ static_cast<int>(tx.mechanism.toUtf8().size())
		+ static_cast<int>(tx.command.toUtf8().size());
}

namespace
{

//! How much of its mechanism text a bounded record keeps, beside the explanation.
//! A CONSTANT, so the allocator can reserve the prose before it places a payload:
//! the round-3 finding was prose appended after the measurement, which left the
//! record's own byte count stale and let a boundary record exceed the cap.
constexpr int kMechanismAllowance = 1024;
//! Room for the marker that replaces a payload that cannot be kept at all.
constexpr int kMarkerReserve = 128;

//! What every bounded record says, and all it says in fixed length: the numbers a
//! client needs are in the record's JSON markers, not in prose whose length would
//! then depend on them.
QString boundExplanation()
{
	return QStringLiteral("bounded: this record was larger than the whole byte cap, so what could not be "
		"retained is truncated or marked here - the journal step is what restores the state; ");
}

int compactBytes(const QJsonObject& object)
{
	return QJsonDocument(object).toJson(QJsonDocument::Compact).size();
}

//! The marker for a payload that could not be kept at all: what it weighed, and that
//! this record does not hold it.
QJsonObject notRetainedMarker(int requestedBytes, int capBytes)
{
	return QJsonObject{{QStringLiteral("cap_bytes"), capBytes},
		{QStringLiteral("requested_bytes"), requestedBytes},
		{QStringLiteral("state_not_retained"), true}};
}

/*! The before-state cut down to \a budget bytes: KEPT WHOLE when it fits, a prefix
 *  of its serialised text plus the count of bytes that did not when it does not, and
 *  the plain marker when not even the smallest prefix fits. The prefix is chosen by
 *  measuring the real serialiser, so escaping and the marker's own digits are in the
 *  count rather than estimated - the number in the record is the number it costs.
 */
QJsonObject beforeWithin(const QJsonObject& full, int budget, int capBytes)
{
	const QString text = QString::fromUtf8(QJsonDocument(full).toJson(QJsonDocument::Compact));
	const int requested = static_cast<int>(text.toUtf8().size());
	int lo = 0;
	int hi = text.size();
	QJsonObject best;
	while (lo <= hi)
	{
		const int mid = lo + (hi - lo) / 2;
		const QString kept = text.left(mid);
		const QJsonObject candidate{{QStringLiteral("requested_bytes"), requested},
			{QStringLiteral("retained_text"), kept},
			{QStringLiteral("state_truncated"), true},
			{QStringLiteral("truncated_bytes"), requested - static_cast<int>(kept.toUtf8().size())}};
		if (compactBytes(candidate) <= budget) { best = candidate; lo = mid + 1; }
		else { hi = mid - 1; }
	}
	return best.isEmpty() ? notRetainedMarker(requested, capBytes) : best;
}

//! The mechanism text as a bounded record carries it: the constant explanation, then
//! as much of the original as the allowance permits and, when it had to be cut, the
//! count of bytes that were not kept.
QString mechanismWithin(const QString& original, int* truncatedBytes)
{
	const QByteArray raw = original.toUtf8();
	if (raw.size() <= kMechanismAllowance) { return boundExplanation() + original; }
	const QString kept = QString::fromUtf8(raw.left(kMechanismAllowance));
	*truncatedBytes = raw.size() - static_cast<int>(kept.toUtf8().size());
	return boundExplanation() + kept
		+ QStringLiteral(" mechanism_truncated_bytes=%1;").arg(*truncatedBytes);
}

/*! Makes ONE record fit the byte cap, and says what it had to give up (cluster 5020).
 *
 *  One budget, allocated in one place: the command id and the prose are the fixed
 *  cost, the inverse is the way back and has first claim on what is left, the
 *  before-state - the informational half - takes what remains and is TRUNCATED to it
 *  rather than dropped, and the mechanism text is cut to the allowance. Nothing is
 *  placed before it is measured, and the record is re-measured at the end: the byte
 *  count it carries is the bytes it costs.
 *
 *  Returns false when the record cannot be made to fit at all - only a command id
 *  that is itself over the cap can do that - which is the caller's cue to REFUSE it
 *  rather than retain it over the cap.
 */
bool boundRecord(ControlRegistry::Transaction& tx, int budget, int capBytes)
{
	tx.bytes = control::serialisedRecordBytes(tx);
	if (tx.bytes <= budget) { return true; }

	const QJsonObject fullBefore = tx.before;
	const QJsonObject fullInverse = tx.inverse;
	const bool inverseWasTheWayBack =
		fullInverse.value(QStringLiteral("applies")).toString() == QLatin1String("command");
	int mechanismTruncated = 0;
	const QString explanation = boundExplanation();
	const QString mechanism = tx.mechanism.startsWith(explanation)
		? tx.mechanism : mechanismWithin(tx.mechanism, &mechanismTruncated);

	// The fixed cost, measured before anything is placed: the command id, the prose
	// (constant explanation plus at most the allowance) and a before-state marker's room.
	const int fixed = static_cast<int>(tx.command.toUtf8().size())
		+ static_cast<int>(mechanism.toUtf8().size()) + kMarkerReserve;

	// The inverse is the way back, so it is fitted first: whole when it fits, and the
	// marker only when it does not - and then the record stops claiming reversibility
	// when the inverse was what it claimed (an inverse that applies to the journal does
	// not, because the undo walks the journal either way).
	if (compactBytes(fullInverse) > budget - fixed)
	{
		tx.inverse = QJsonObject{{QStringLiteral("applies"), QStringLiteral("journal")},
			{QStringLiteral("requested_bytes"), compactBytes(fullInverse)},
			{QStringLiteral("state_not_retained"), true}};
		if (inverseWasTheWayBack) { tx.reversible = false; }
	}
	tx.mechanism = mechanism;

	// Then the before-state, to whatever remains.
	const int left = budget - fixed - compactBytes(tx.inverse);
	tx.before = compactBytes(fullBefore) <= left ? fullBefore : beforeWithin(fullBefore, left, capBytes);
	tx.bytes = control::serialisedRecordBytes(tx);
	if (tx.bytes <= budget) { return true; }

	// Post-condition: the budget is the RECORD's invariant, not the eviction loop's. If the
	// allocation above could not land inside it, every payload goes; if even that does
	// not fit, the caller decides whether the record must still be retained (a live step)
	// or may be refused.
	tx.mechanism = mechanismTruncated > 0
		? boundExplanation() + QStringLiteral("mechanism_truncated_bytes=%1;").arg(mechanismTruncated)
		: boundExplanation();
	tx.inverse = QJsonObject{{QStringLiteral("applies"), QStringLiteral("journal")},
		{QStringLiteral("requested_bytes"), compactBytes(fullInverse)},
		{QStringLiteral("state_not_retained"), true}};
	if (inverseWasTheWayBack) { tx.reversible = false; }
	tx.before = notRetainedMarker(compactBytes(fullBefore), capBytes);
	tx.bytes = control::serialisedRecordBytes(tx);
	return tx.bytes <= budget;
}

int recordCountCap(const ProjectJournal* journal)
{
	return journal != nullptr ? journal->maxUndoStates() : control::MaxTransactionRecords;
}

int recordByteCap(const ProjectJournal* journal)
{
	const qint64 bytes = journal != nullptr ? journal->maxUndoBytes()
		: static_cast<qint64>(control::MaxTransactionBytes);
	return static_cast<int>(qBound<qint64>(1, bytes, ProjectJournal::MaxUndoByteLimit));
}

bool isLiveStepRecord(const ControlRegistry::Transaction& tx, const ProjectJournal* journal)
{
	return journal != nullptr && tx.step != 0 && journal->isStepRetained(tx.step);
}

bool recordIsEvictable(const ControlRegistry::Transaction& tx, const ProjectJournal* journal)
{
	return !isLiveStepRecord(tx, journal);
}

//! Bounds the newest record to \a byteCap. A live-step record that cannot be made to
//! fit even at its minimal markers is retained anyway (its step must stay reachable);
//! a non-live record that cannot fit the hard metadata ceiling is refused and removed.
bool boundNewestRecord(QVector<ControlRegistry::Transaction>& list, int& recordedBytes,
	int byteCap, const ProjectJournal* journal, int& refused)
{
	if (list.isEmpty() || list.last().bytes <= byteCap) { return false; }
	ControlRegistry::Transaction& top = list.last();
	const int before = top.bytes;
	const bool live = isLiveStepRecord(top, journal);
	const bool fits = boundRecord(top, byteCap, byteCap);
	const int after = top.bytes;
	if (!fits && !live && after > control::MaxTransactionBytes)
	{
		recordedBytes -= before;
		list.removeLast();
		++refused;
		return true;
	}
	recordedBytes += after - before;
	return false;
}

//! FIFO eviction, but only records whose non-zero step has left journal retention
//! (or unanchored step-0 records) are evictable. The newest record is never dropped.
void evictExpiredRecords(QVector<ControlRegistry::Transaction>& list, int& recordedBytes,
	int countCap, int byteCap, const ProjectJournal* journal, int& evicted)
{
	while (list.size() > countCap || (recordedBytes > byteCap && list.size() > 1))
	{
		int index = -1;
		for (int i = 0; i + 1 < list.size(); ++i)
		{
			if (recordIsEvictable(list.at(i), journal)) { index = i; break; }
		}
		if (index < 0) { break; }
		recordedBytes -= list.at(index).bytes;
		list.remove(index);
		++evicted;
	}
}

//! Still over the byte policy after stale records are gone: reduce payloads of older
//! live-step records (before-state truncated first, inverse kept when it fits) instead
//! of dropping them; only if their minimal markers cannot absorb the excess reduce the
//! newest too, so the newest-record invariant keeps the record itself.
void shrinkRecordsToBudget(QVector<ControlRegistry::Transaction>& list, int& recordedBytes,
	int byteCap)
{
	for (int i = 0; i + 1 < list.size() && recordedBytes > byteCap; ++i)
	{
		ControlRegistry::Transaction& tx = list[i];
		const int before = tx.bytes;
		const int excess = recordedBytes - byteCap;
		boundRecord(tx, qMax(0, before - excess), byteCap);
		recordedBytes += tx.bytes - before;
	}
	if (recordedBytes > byteCap && !list.isEmpty())
	{
		ControlRegistry::Transaction& newest = list.last();
		const int before = newest.bytes;
		const int excess = recordedBytes - byteCap;
		boundRecord(newest, qMax(0, before - excess), byteCap);
		recordedBytes += newest.bytes - before;
	}
}

} // namespace

void ControlRegistry::trimTransactions()
{
	// The journal is authoritative for retention (cluster new-p8-80): the record
	// list follows its current step/byte caps, FIFO evicts only records whose
	// non-zero step has left journal retention (plus unanchored step-0 records)
	// and never drops the newest record. If live-step records still exceed the
	// available byte policy, their payloads are reduced instead of dropping the
	// records: the records are the only handle control.undo, control.history_jump
	// and the Undo History panel have on a retained step. Every eviction and
	// refusal is counted and reported honestly.
	const ProjectJournal* journal = Engine::projectJournal();
	const int countCap = recordCountCap(journal);
	const int byteCap = recordByteCap(journal);
	if (boundNewestRecord(m_transactions, m_recordedBytes, byteCap, journal, m_refused)) { return; }
	evictExpiredRecords(m_transactions, m_recordedBytes, countCap, byteCap, journal, m_evicted);
	shrinkRecordsToBudget(m_transactions, m_recordedBytes, byteCap);
}

void ControlRegistry::extendTopTransaction()
{
	if (m_transactions.isEmpty()) { return; }

	// ONE RECORD PER UNDO STEP, exactly as there is one journal step: a
	// coalesced run extends the record it started rather than appending a second
	// one, so a client never sees a record for a step that no longer exists
	// separately. Everything the record says stays true: `before` is still the
	// pre-gesture state and `inverse` still reverts it - that is what coalescing
	// means - so only the command count and the byte accounting change.
	Transaction& top = m_transactions.last();
	const int previousBytes = top.bytes;
	++top.commands;
	top.bytes = control::serialisedRecordBytes(top);
	m_recordedBytes += top.bytes - previousBytes;
	trimTransactions();
}


void ControlRegistry::recordTransaction(const Transaction& tx)
{
	// The record list follows the journal's live retention policy (trimTransactions):
	// the current count and byte budgets come from ProjectJournal, a record naming a
	// retained step is never evicted, and oversized live-step records have their
	// payloads reduced rather than dropped. The newest record is never dropped; a
	// record that cannot be made to fit the hard metadata ceiling is refused and counted.
	Transaction stamped = tx;
	stamped.bytes = control::serialisedRecordBytes(stamped);
	m_transactions.append(stamped);
	m_recordedBytes += stamped.bytes;
	trimTransactions();
}

void ControlRegistry::reconcileTransactions()
{
	if (s_instance != nullptr) { s_instance->trimTransactions(); }
}

void ControlRegistry::recordCompletedEdit(const QString& commandId, const QJsonObject& args,
	const QJsonObject& before, const QJsonObject& report, quint64 step)
{
	if (step == 0) { return; }
	ControlResult result = ControlResult::success(report);
	result.result.insert(QStringLiteral("__transaction"), control::transactionPayload(before,
		QStringLiteral("control.undo"), {}, true, QStringLiteral("the completed job's single ProjectJournal step")));
	recordTransactionOf(commandId, &result, false, step);
	notifyObserver(commandId, args, true, true);
}


bool ControlRegistry::adoptDeferredStep(const QString& commandId, quint64 step)
{
	if (step == 0) { return false; }
	// The NEWEST record that is still waiting for its step: an earlier run of the same
	// command that failed before completing keeps its own honest `step: 0` record, and a
	// later run's step must not be written into it.
	int found = -1;
	for (int i = m_transactions.size() - 1; i >= 0; --i)
	{
		const Transaction& candidate = m_transactions.at(i);
		if (candidate.command == commandId && candidate.step == 0
			&& candidate.inverse.value(QStringLiteral("applies")).toString() == QLatin1String("journal_later"))
		{
			found = i;
			break;
		}
	}
	if (found < 0) { return false; }

	Transaction adopted = m_transactions.at(found);
	adopted.step = step;
	// The step is ON the stack now, so the inverse is an ordinary journal inverse:
	// "journal_later" was this record's shape while it had no step to point at.
	QJsonObject inverse = adopted.inverse;
	inverse.insert(QStringLiteral("applies"), QStringLiteral("journal"));
	adopted.inverse = inverse;
	adopted.bytes = control::serialisedRecordBytes(adopted);
	m_recordedBytes += adopted.bytes - m_transactions.at(found).bytes;
	m_transactions.remove(found);
	// The step it describes is the journal's TOP, so the record IS the newest one:
	// control.undo resolves the top step through the newest record, and every consumer of
	// this list reads it newest-last (control.transactions, control.history_jump).
	m_transactions.append(adopted);
	trimTransactions();
	return true;
}


const ControlRegistry::Transaction* ControlRegistry::lastTransaction() const
{
	return m_transactions.isEmpty() ? nullptr : &m_transactions.last();
}


const ControlRegistry::Transaction* ControlRegistry::transactionBelow(int depth) const
{
	// A walk that names a row: 0 is the newest record, 1 the one before it. Past the
	// oldest (a stale row, or a walk longer than the history) there is nothing to undo.
	if (depth < 0 || depth >= m_transactions.size()) { return nullptr; }
	return &m_transactions.at(m_transactions.size() - 1 - depth);
}


QJsonArray ControlRegistry::transactions() const
{
	QJsonArray out;
	for (const Transaction& tx : m_transactions)
	{
		QJsonObject entry;
		entry.insert(QStringLiteral("command"), tx.command);
		entry.insert(QStringLiteral("class"), tx.cls);
		entry.insert(QStringLiteral("before"), tx.before);
		entry.insert(QStringLiteral("inverse"), tx.inverse);
		entry.insert(QStringLiteral("reversible"), tx.reversible);
		entry.insert(QStringLiteral("mechanism"), tx.mechanism);
		entry.insert(QStringLiteral("bytes"), tx.bytes);
		// How many COMMANDS this one undo step covers: 1 for a normal command,
		// more when a same-command-same-target run was coalesced into it.
		entry.insert(QStringLiteral("commands"), tx.commands);
		// WHICH undo step this record describes (0 when its inverse is a command
		// rather than a step). control.undo compares it against the stack's
		// oldest retained serial: a record whose step a bound has evicted is
		// refused, and this field is what that refusal is about.
		//
		// A serial is a 64-bit counter and a JSON number is a double - exact
		// only below 2^53 - so the serial also travels as exact decimal text,
		// for a reader that names the step (the Undo History panel's rows) and
		// must not name a rounded one. `step` stays for clients that read it.
		entry.insert(QStringLiteral("step"), static_cast<double>(tx.step));
		entry.insert(QStringLiteral("step_text"), QString::number(static_cast<qulonglong>(tx.step)));
		out.append(entry);
	}
	return out;
}


QJsonObject ControlRegistry::transactionsReport() const
{
	const ProjectJournal* journal = Engine::projectJournal();
	QJsonObject out;
	out.insert(QStringLiteral("transactions"), transactions());
	out.insert(QStringLiteral("count"), m_transactions.size());
	out.insert(QStringLiteral("retained_bytes"), m_recordedBytes);
	out.insert(QStringLiteral("cap_records"), recordCountCap(journal));
	out.insert(QStringLiteral("cap_bytes"), recordByteCap(journal));
	out.insert(QStringLiteral("evicted"), m_evicted);
	// `capped` says out loud that older records were dropped, so a client can
	// tell "this is the whole history" from "this is what the bound retains".
	out.insert(QStringLiteral("capped"), m_evicted > 0);
	// `refused` counts the records that could not be made to fit the byte cap at all and
	// were therefore not retained (cluster 5020): the cap is a cap, not a target.
	out.insert(QStringLiteral("refused"), m_refused);
	return out;
}


void ControlRegistry::clearTransactions()
{
	m_transactions.clear();
	m_recordedBytes = 0;
	m_evicted = 0;
	m_refused = 0;
}
namespace control
{

ControlRegistry::Transaction makeTransaction(const QString& command, QJsonObject before,
	QJsonObject inverse, bool reversible, const QString& mechanism)
{
	ControlRegistry::Transaction tx;
	tx.command = command;
	tx.before = std::move(before);
	tx.inverse = std::move(inverse);
	tx.reversible = reversible;
	tx.mechanism = mechanism;
	return tx;
}

} // namespace control

} // namespace lmms
