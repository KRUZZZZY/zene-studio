/*
 * TransactionRecordBudgetTest.cpp - cluster new-p8-80: transaction record
 *                                   retention follows the undo stack's live steps.
 *
 * The record list and the journal stack are one history. A record may outlive
 * its step (control.undo refuses that, typed, on the record's serial), but a
 * record must not be evicted while its step is still undoable: control.undo,
 * control.history_jump and the Undo History panel name a step THROUGH its
 * record. The record byte policy follows the journal's current configurable
 * limits; when live-step records exceed it, older records have their payloads
 * reduced (before-state first, preserving command, step, reversibility and the
 * journal inverse) instead of being dropped. The fixed 256 KiB and 16 MiB caps
 * used to evict records while all their steps remained on the stack.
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

	static void resetState()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		if (registry != nullptr) { registry->clearTransactions(); }
		ProjectJournal* j = journal();
		QVERIFY2(j != nullptr, "no project journal to reset");
		QVERIFY(j->setMaxUndoStates(ProjectJournal::MAX_UNDO_STATES));
		QVERIFY(j->setMaxUndoBytes(ProjectJournal::DefaultMaxUndoBytes));
		j->clearJournal();
		if (registry != nullptr) { registry->clearTransactions(); }
	}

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

	//! The transaction shape of ControlAutomationSupport.cpp:440: the point list is
	//! stored twice, once in `before.points` and once in `inverse.points_before`.
	static ControlRegistry::Transaction largeAutomationRecord(quint64 step, int payloadChars)
	{
		const QString points = QString(payloadChars, QLatin1Char('p'));
		ControlRegistry::Transaction tx;
		tx.command = QStringLiteral("automation.clear");
		tx.cls = QStringLiteral("true_inverse");
		tx.before = QJsonObject{{QStringLiteral("parameter"), QStringLiteral("param-1")},
			{QStringLiteral("point_count"), 1}, {QStringLiteral("points"), points}};
		tx.inverse = QJsonObject{{QStringLiteral("op"), QStringLiteral("reapply the recorded points")},
			{QStringLiteral("applies"), QStringLiteral("journal")},
			{QStringLiteral("points_before"), points}};
		tx.reversible = true;
		tx.mechanism = QStringLiteral("ProjectJournal (AutomationClip checkpoint)");
		tx.step = step;
		return tx;
	}

	static QJsonObject recordForStep(const QJsonObject& report, quint64 step)
	{
		for (const QJsonValue& value : report.value(QStringLiteral("transactions")).toArray())
		{
			const QJsonObject record = value.toObject();
			if (static_cast<quint64>(record.value(QStringLiteral("step")).toDouble()) == step)
			{
				return record;
			}
		}
		return QJsonObject();
	}

	static QVector<quint64> recordTempoSteps(int count, int firstBpm)
	{
		QVector<quint64> serials;
		for (int i = 0; i < count; ++i)
		{
			tempo(firstBpm + i);
			serials.append(journal()->topStepSerial());
		}
		return serials;
	}

	static void verifyRetainedRecord(const QJsonObject& report, quint64 step, const QString& command)
	{
		const QJsonObject record = recordForStep(report, step);
		QVERIFY2(!record.isEmpty(), qPrintable(QStringLiteral("no record retained for step %1").arg(step)));
		QCOMPARE(record.value(QStringLiteral("command")).toString(), command);
		QCOMPARE(static_cast<quint64>(record.value(QStringLiteral("step")).toDouble()), step);
		QCOMPARE(record.value(QStringLiteral("reversible")).toBool(), true);
		const QJsonObject inverse = record.value(QStringLiteral("inverse")).toObject();
		QVERIFY2(!inverse.isEmpty(), "the retained record lost its inverse descriptor");
		if (inverse.value(QStringLiteral("state_not_retained")).toBool())
		{
			QCOMPARE(inverse.value(QStringLiteral("applies")).toString(), QStringLiteral("journal"));
		}
	}

private slots:

	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		resetState();
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! CLUSTER new-p8-80: eight near-cap records (512 KiB) must all survive while
	//! their eight tempo steps are still on the undo stack.
	void largeBeforeStatesDoNotEvictRecordsAheadOfTheirSteps()
	{
		resetState();
		ControlRegistry* registry = ControlRegistry::instance();
		QVERIFY2(registry != nullptr, "no control registry to record into");

		const int steps = 8;
		const QVector<quint64> serials = recordTempoSteps(steps, 220);
		QVERIFY2(journal()->evictedSteps() == 0,
			"a step of this probe was evicted, so nothing below can be proved");
		QVERIFY2(journal()->oldestStepSerial() <= serials.first(),
			"the oldest step of this probe is not on the stack");

		registry->clearTransactions();  // only the records this test measures
		for (int i = 0; i < steps; ++i) { registry->recordTransaction(stateRecord(serials.at(i))); }

		const QJsonObject report = registry->transactionsReport();
		QCOMPARE(report.value(QStringLiteral("count")).toInt(), steps);
		QCOMPARE(report.value(QStringLiteral("evicted")).toInt(), 0);
		QCOMPARE(report.value(QStringLiteral("capped")).toBool(), false);
		QCOMPARE(report.value(QStringLiteral("cap_bytes")).toInt(), control::MaxTransactionBytes);
		QCOMPARE(report.value(QStringLiteral("cap_records")).toInt(), ProjectJournal::MAX_UNDO_STATES);
		QVERIFY2(report.value(QStringLiteral("retained_bytes")).toInt()
				<= control::MaxTransactionBytes,
			"the record list exceeded its own byte cap");
		const QJsonArray records = report.value(QStringLiteral("transactions")).toArray();
		QCOMPARE(records.size(), steps);
		for (const QJsonValue& value : records)
		{
			const int bytes = value.toObject().value(QStringLiteral("bytes")).toInt();
			QVERIFY2(bytes >= control::StructuralSnapshotLimit,
				qPrintable(QStringLiteral("a record of %1 bytes is not a near-cap before-state")
					.arg(bytes)));
		}
	}

	//! Large automation records (the point list stored twice) exceed the default
	//! 16 MiB record policy while their three tempo steps are all still undoable.
	//! Every record must remain, with older payloads truncated instead of evicted.
	void largeAutomationRecordsAreReducedNotEvicted()
	{
		resetState();
		ControlRegistry* registry = ControlRegistry::instance();
		QVERIFY2(registry != nullptr, "no control registry to record into");

		const int steps = 3;
		const QVector<quint64> serials = recordTempoSteps(steps, 240);
		QVERIFY(journal()->oldestStepSerial() <= serials.first());
		registry->clearTransactions();
		for (int i = 0; i < steps; ++i)
		{
			registry->recordTransaction(largeAutomationRecord(serials.at(i), 3 * 1024 * 1024));
		}

		const QJsonObject report = registry->transactionsReport();
		QCOMPARE(report.value(QStringLiteral("count")).toInt(), steps);
		QCOMPARE(report.value(QStringLiteral("evicted")).toInt(), 0);
		QCOMPARE(report.value(QStringLiteral("capped")).toBool(), false);
		QCOMPARE(report.value(QStringLiteral("cap_bytes")).toInt(), control::MaxTransactionBytes);
		QCOMPARE(report.value(QStringLiteral("cap_records")).toInt(), ProjectJournal::MAX_UNDO_STATES);
		QVERIFY2(report.value(QStringLiteral("retained_bytes")).toInt()
				<= control::MaxTransactionBytes,
			"the record list exceeded the journal byte policy");
		bool truncated = false;
		for (const quint64 step : serials)
		{
			verifyRetainedRecord(report, step, QStringLiteral("automation.clear"));
			const QJsonObject before = recordForStep(report, step)
				.value(QStringLiteral("before")).toObject();
			truncated = truncated || before.value(QStringLiteral("state_truncated")).toBool();
		}
		QVERIFY2(truncated, "older live-step records were evicted or left whole instead of truncated");
	}

	//! A client that raises the journal byte and step budgets raises the record
	//! policy with it: all large live-step records remain, even past the old
	//! fixed 16 MiB / 100-record limits.
	void raisedJournalBudgetCarriesTheRecordsWithIt()
	{
		resetState();
		const int raisedSteps = 200;
		const int raisedBytes = 64 * 1024 * 1024;
		const ControlResult raised = run(QStringLiteral("control.set_undo_depth"),
			QJsonObject{{QStringLiteral("steps"), raisedSteps}, {QStringLiteral("bytes"), raisedBytes}});
		QVERIFY2(raised.ok, qPrintable(raised.errorMessage));
		ControlRegistry* registry = ControlRegistry::instance();
		registry->clearTransactions();

		const int steps = 4;
		const QVector<quint64> serials = recordTempoSteps(steps, 260);
		registry->clearTransactions();
		for (int i = 0; i < steps; ++i)
		{
			registry->recordTransaction(largeAutomationRecord(serials.at(i), 3 * 1024 * 1024));
		}

		const QJsonObject report = registry->transactionsReport();
		QCOMPARE(report.value(QStringLiteral("cap_bytes")).toInt(), raisedBytes);
		QCOMPARE(report.value(QStringLiteral("cap_records")).toInt(), raisedSteps);
		QCOMPARE(report.value(QStringLiteral("count")).toInt(), steps);
		QCOMPARE(report.value(QStringLiteral("evicted")).toInt(), 0);
		QVERIFY2(report.value(QStringLiteral("retained_bytes")).toInt() <= raisedBytes,
			"the record list exceeded the raised journal byte policy");
		QVERIFY2(report.value(QStringLiteral("retained_bytes")).toInt() > control::MaxTransactionBytes,
			"the raised journal budget did not carry the record list past the old fixed cap");
		for (const quint64 step : serials)
		{
			verifyRetainedRecord(report, step, QStringLiteral("automation.clear"));
		}
	}

	//! Lowering either journal cap reconciles the record list at the setter:
	//! records whose steps left the journal are evicted, live-step records remain.
	void loweringJournalLimitsReconcilesRecords()
	{
		resetState();
		ControlRegistry* registry = ControlRegistry::instance();
		QVector<quint64> serials = recordTempoSteps(3, 300);
		registry->clearTransactions();
		for (const quint64 step : serials) { registry->recordTransaction(stateRecord(step)); }
		QCOMPARE(registry->transactionsReport().value(QStringLiteral("count")).toInt(), 3);

		QVERIFY(journal()->setMaxUndoStates(1));
		QCOMPARE(journal()->undoDepth(), 1);
		QCOMPARE(journal()->oldestStepSerial(), serials.at(2));
		const QJsonObject byCount = registry->transactionsReport();
		QCOMPARE(byCount.value(QStringLiteral("count")).toInt(), 1);
		QVERIFY2(byCount.value(QStringLiteral("evicted")).toInt() >= 2,
			"lowering the step cap did not reconcile stale records");
		verifyRetainedRecord(byCount, serials.at(2), QStringLiteral("transport.set_tempo"));
		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QCOMPARE(run(QStringLiteral("transport.get_state"))
			.result.value(QStringLiteral("tempo")).toInt(), 301);

		resetState();
		serials = recordTempoSteps(2, 320);
		registry->clearTransactions();
		for (const quint64 step : serials) { registry->recordTransaction(stateRecord(step)); }
		QVERIFY(journal()->setMaxUndoBytes(1));
		QCOMPARE(journal()->undoDepth(), 1);
		QCOMPARE(journal()->oldestStepSerial(), serials.at(1));
		const QJsonObject byBytes = registry->transactionsReport();
		QCOMPARE(byBytes.value(QStringLiteral("count")).toInt(), 1);
		QVERIFY2(byBytes.value(QStringLiteral("evicted")).toInt() >= 1,
			"lowering the byte budget did not reconcile stale records");
		const QJsonObject kept = recordForStep(byBytes, serials.at(1));
		QVERIFY2(!kept.isEmpty(), "the live step's record was dropped with the stale one");
		QCOMPARE(kept.value(QStringLiteral("command")).toString(), QStringLiteral("transport.set_tempo"));
		QCOMPARE(kept.value(QStringLiteral("reversible")).toBool(), true);
	}
};

QTEST_GUILESS_MAIN(TransactionRecordBudgetTest)
#include "TransactionRecordBudgetTest.moc"
