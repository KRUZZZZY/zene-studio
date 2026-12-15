/*
 * TransactionRecordBudgetTest.cpp - cluster new-p8-80: the transaction record
 *                                   list's byte budget is the undo stack's own.
 *
 * The record list and the journal stack are one history. A record may outlive
 * its step (control.undo refuses that, typed, on the record's serial), but a
 * record must not be evicted while its step is still undoable: control.undo,
 * control.history_jump and the Undo History panel name a step THROUGH its
 * record. The record cap used to be 256 KiB while the stack was held to 16 MiB,
 * so eight 64 KiB records (a device/track snapshot is capped at 64 KiB each)
 * evicted five records while all eight steps remained on the stack.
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

#include <QtTest>

#include <QJsonArray>
#include <QJsonObject>
#include <QVector>

#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "ControlStructuralSupport.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "ReversibilityTestSupport.h"

using namespace lmms;
using namespace revtest;

class TransactionRecordBudgetTest : public QObject
{
	Q_OBJECT

private:
	static ProjectJournal* journal() { return Engine::projectJournal(); }

	static void tempo(int bpm)
	{
		const ControlResult set = run(QStringLiteral("transport.set_tempo"),
			QJsonObject{{QStringLiteral("bpm"), bpm}});
		QVERIFY2(set.ok, qPrintable(set.errorMessage));
	}

	//! One transaction shaped like a device-state record: `before` carries a state
	//! document AT the per-command cap (ControlCommandsPlugin.cpp:52, the same figure
	//! as control::StructuralSnapshotLimit), so the record measures ~64 KiB, and
	//! `step` names the journal step it describes.
	static ControlRegistry::Transaction stateRecord(quint64 step)
	{
		ControlRegistry::Transaction tx;
		tx.command = QStringLiteral("transport.set_tempo");
		tx.before = QJsonObject{
			{QStringLiteral("state_xml"), QString(control::StructuralSnapshotLimit, QLatin1Char('x'))},
			{QStringLiteral("state_truncated"), false}};
		tx.inverse = QJsonObject{{QStringLiteral("op"), QStringLiteral("control.undo")},
			{QStringLiteral("applies"), QStringLiteral("journal")}};
		tx.reversible = true;
		tx.mechanism = QStringLiteral("the completed job's single ProjectJournal step");
		tx.step = step;
		return tx;
	}

private slots:

	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! CLUSTER new-p8-80: the record list's byte budget is the STACK's own budget.
	//! Eight near-cap records (512 KiB) must all survive while their eight tempo
	//! steps are still on the undo stack.
	void largeBeforeStatesDoNotEvictRecordsAheadOfTheirSteps()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		QVERIFY2(registry != nullptr, "no control registry to record into");

		const int steps = 8;
		const int evictedBefore = journal()->evictedSteps();
		QVector<quint64> serials;
		for (int i = 0; i < steps; ++i)
		{
			tempo(220 + i);
			serials.append(journal()->topStepSerial());
		}
		// The premise: every step this probe made is still on the stack, so no record
		// below may be evicted on the ground that its step has gone.
		QVERIFY2(journal()->evictedSteps() == evictedBefore,
			"a step of this probe was evicted, so nothing below can be proved");
		QVERIFY2(journal()->oldestStepSerial() <= serials.first(),
			"the oldest step of this probe is not on the stack");

		registry->clearTransactions();  // only the records this test measures
		for (int i = 0; i < steps; ++i) { registry->recordTransaction(stateRecord(serials.at(i))); }

		// Read through the stream an agent sees, not the internals.
		const QJsonObject report = registry->transactionsReport();
		QCOMPARE(report.value(QStringLiteral("count")).toInt(), steps);
		QCOMPARE(report.value(QStringLiteral("evicted")).toInt(), 0);
		QCOMPARE(report.value(QStringLiteral("capped")).toBool(), false);
		QCOMPARE(report.value(QStringLiteral("cap_bytes")).toInt(), control::MaxTransactionBytes);
		QVERIFY2(report.value(QStringLiteral("retained_bytes")).toInt()
				<= control::MaxTransactionBytes,
			"the record list exceeded its own byte cap");
		// … and they really are near-cap records: each carries a state document at the
		// per-command snap-shot size, so this is the size the cap bounds in the field.
		const QJsonArray records = report.value(QStringLiteral("transactions")).toArray();
		QCOMPARE(records.size(), steps);
		for (const QJsonValue& value : records)
		{
			const int bytes = value.toObject().value(QStringLiteral("bytes")).toInt();
			QVERIFY2(bytes >= control::StructuralSnapshotLimit,
				qPrintable(QStringLiteral("a record of %1 bytes is not a near-cap before-state")
					.arg(bytes)));
		}

		// WHICH bound made the difference: the two budgets are ONE number. A record list
		// held to less than the stack's own byte budget evicts records while the steps
		// they describe are undoable, which is what the assertion above caught.
		QVERIFY2(control::MaxTransactionBytes >= ProjectJournal::DefaultMaxUndoBytes,
			qPrintable(QStringLiteral("the record list's byte cap (%1) is tighter than the undo "
				"stack's budget (%2), so a record is evicted while its step is still undoable")
				.arg(control::MaxTransactionBytes)
				.arg(static_cast<qint64>(ProjectJournal::DefaultMaxUndoBytes))));
	}
};

QTEST_GUILESS_MAIN(TransactionRecordBudgetTest)
#include "TransactionRecordBudgetTest.moc"
