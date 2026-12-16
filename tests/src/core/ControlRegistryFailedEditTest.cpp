/*
 * ControlRegistryFailedEditTest.cpp - a mutating command that fails leaves no edit and no undo step behind
 *                                    (cluster 4039).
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

#include <QJsonDocument>

#include <stdexcept>

#include "AutomatableModel.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "ProjectInfo.h"
#include "ProjectJournal.h"
#include "Song.h"

using namespace lmms;

class ControlRegistryFailedEditTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
		m_savedMaxUndoStates = Engine::projectJournal()->maxUndoStates();
		m_savedMaxUndoBytes = Engine::projectJournal()->maxUndoBytes();
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void cleanup()
	{
		ControlRegistry::setReady(true);
		// Cluster 4039 round 2: the cap tests restore the journal bounds even when an assertion failed.
		Engine::projectJournal()->setMaxUndoStates(m_savedMaxUndoStates);
		Engine::projectJournal()->setMaxUndoBytes(m_savedMaxUndoBytes);
	}

private:
	int m_savedMaxUndoStates = 0;
	qint64 m_savedMaxUndoBytes = 0;
	bool m_capFlag = false;  //!< set by the cap tests' handlers; a member so journal actions never dangle
	bool m_capTempoPushed = false;

	//! Cluster 4039 round 2: a mutating command that FIRST writes the song tempo (old + 10, a journalled
	//! write) and THEN sets m_capFlag and pushes a flag action: two checkpoints in one call.
	//! It fails (Refused) when `fails`, else succeeds with a __transaction object.
	ControlCommand capEditCommand(const QString& id, bool fails)
	{
		return mutatingCommand(id, [this, fails](const QJsonObject&) -> ControlResult {
			IntModel& tempo = Engine::getSong()->tempoModel();
			const quint64 before = Engine::projectJournal()->topStepSerial();
			tempo.setValue(tempo.value() + 10);
			m_capTempoPushed = Engine::projectJournal()->topStepSerial() != before;
			m_capFlag = true;
			pushFlagAction(&m_capFlag);
			if (fails)
			{
				return ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("test: failed after two writes"));
			}
			QJsonObject transaction{{QStringLiteral("before"), QJsonObject{{QStringLiteral("value"), 1}}},
				{QStringLiteral("inverse"), QJsonObject{{QStringLiteral("op"), QStringLiteral("test.undo_flag")}}},
				{QStringLiteral("reversible"), true}, {QStringLiteral("mechanism"), QStringLiteral("test")}};
			return ControlResult::success(QJsonObject{{QStringLiteral("__transaction"), transaction}});
		});
	}

	//! Runs the failing two-write command and checks the whole call was rolled back.
	void checkFailedEditRolledBackWhole(const QString& id)
	{
		ControlRegistry* registry = ControlRegistry::instance();
		ProjectJournal* journal = Engine::projectJournal();
		IntModel& tempo = Engine::getSong()->tempoModel();
		QVERIFY(journal->isJournalling());
		const int oldValue = tempo.value();
		m_capFlag = false;
		m_capTempoPushed = false;
		const ControlCommand failing = capEditCommand(id, true);
		registry->registerCommand(failing);
		registry->clearTransactions();
		const quint64 serialBefore = journal->topStepSerial();

		const ControlResult result = registry->invoke(failing.id);

		const int valueAfter = tempo.value();
		const quint64 serialAfter = journal->topStepSerial();
		const bool redoAfter = journal->canRedo();
		const int transactionsAfter = registry->transactions().size();
		tempo.setValue(oldValue);  // leave the song as found if the rollback did not
		QVERIFY2(m_capTempoPushed, "the tempo write pushed no undo step: the test setup is wrong");
		QVERIFY(!result.ok);
		QVERIFY2(valueAfter == oldValue, qPrintable(QStringLiteral("tempo is %1 after the failed call, was %2")
			.arg(valueAfter).arg(oldValue)));
		QVERIFY2(!m_capFlag, "the failed call's flag action was left in the project");
		QVERIFY2(serialAfter <= serialBefore, "a step of the failed call survives");
		QVERIFY2(!redoAfter, "a failed call left a redo entry");
		QCOMPARE(transactionsAfter, 0);
	}

	//! Pushes one journal action that sets *flag false on undo and true on redo.
	static void pushFlagAction(bool* flag)
	{
		Engine::projectJournal()->addJournalAction([flag] { *flag = false; }, [flag] { *flag = true; });
	}

	static ControlCommand mutatingCommand(const QString& id, std::function<ControlResult(const QJsonObject&)> handler)
	{
		ControlCommand command;
		command.id = id;
		command.group = QStringLiteral("test");
		command.verb = id.mid(QStringLiteral("test.").size());
		command.mutating = true;
		command.handler = std::move(handler);
		return command;
	}

	//! A succeeding mutating command: sets the flag, pushes a flag action and describes its inverse.
	static ControlCommand succeedingCommand(const QString& id, bool* flag)
	{
		return mutatingCommand(id, [flag](const QJsonObject&) {
			*flag = true;
			pushFlagAction(flag);
			QJsonObject transaction{{QStringLiteral("before"), QJsonObject{{QStringLiteral("value"), 1}}},
				{QStringLiteral("inverse"), QJsonObject{{QStringLiteral("op"), QStringLiteral("test.undo_flag")}}},
				{QStringLiteral("reversible"), true}, {QStringLiteral("mechanism"), QStringLiteral("test")}};
			return ControlResult::success(QJsonObject{{QStringLiteral("__transaction"), transaction}});
		});
	}

	//! A mutating command that pushes a flag action (flag starts true) and then fails.
	static ControlCommand failingCommand(const QString& id, bool* flag, bool throws = false)
	{
		return mutatingCommand(id, [flag, throws](const QJsonObject&) -> ControlResult {
			*flag = true;
			pushFlagAction(flag);
			if (throws) { throw std::runtime_error("expected handler failure after a write"); }
			return ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("test: failed after a write"));
		});
	}

	static QString lastCommand(const QJsonArray& transactions)
	{
		return transactions.last().toObject().value(QStringLiteral("command")).toString();
	}

private slots:
	//! Cluster 4039: a mutating handler that pushed an action and then returned failure leaves
	//! neither its change nor its undo step: the action's undo ran, the journal is as it was.
	void failedActionEditIsRolledBack()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		ProjectJournal* journal = Engine::projectJournal();
		bool flag = false;
		const ControlCommand failing = failingCommand(QStringLiteral("test.failed_edit_action"), &flag);
		registry->registerCommand(failing);
		registry->clearTransactions();
		const quint64 serialBefore = journal->topStepSerial();
		const int depthBefore = journal->undoDepth();

		const ControlResult result = registry->invoke(failing.id);

		QVERIFY(!result.ok);
		QVERIFY2(!flag, "the failed call's change was left in the project");
		QCOMPARE(journal->topStepSerial(), serialBefore);
		QCOMPARE(journal->undoDepth(), depthBefore);
		QVERIFY2(!journal->canRedo(), "a failed call left a redo entry");
		QCOMPARE(registry->transactions().size(), 0);
	}

	//! Cluster 4039: the same with a real journalled model write (the song tempo): a handler
	//! writes a new value and fails, and the old value is back with the journal untouched.
	void failedModelWriteIsRolledBack()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		ProjectJournal* journal = Engine::projectJournal();
		IntModel& tempo = Engine::getSong()->tempoModel();
		QVERIFY(journal->isJournalling());
		const int oldValue = tempo.value();
		const int newValue = oldValue + 10;
		bool pushed = false;
		const ControlCommand failing = mutatingCommand(QStringLiteral("test.failed_edit_model"),
			[&](const QJsonObject&) -> ControlResult {
				const quint64 before = Engine::projectJournal()->topStepSerial();
				tempo.setValue(newValue);
				pushed = Engine::projectJournal()->topStepSerial() != before;
				return ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("test: failed after a model write"));
			});
		registry->registerCommand(failing);
		registry->clearTransactions();
		const quint64 serialBefore = journal->topStepSerial();
		const int depthBefore = journal->undoDepth();

		const ControlResult result = registry->invoke(failing.id);

		QVERIFY2(pushed, "the model write pushed no undo step: the test setup is wrong");
		QVERIFY(!result.ok);
		QCOMPARE(tempo.value(), oldValue);
		QCOMPARE(journal->topStepSerial(), serialBefore);
		QCOMPARE(journal->undoDepth(), depthBefore);
		QVERIFY2(!journal->canRedo(), "a failed call left a redo entry");
		QCOMPARE(registry->transactions().size(), 0);
		tempo.setValue(oldValue);  // leave the song as found if the rollback did not
	}

	//! Cluster 4039: a handler that throws after a write is rolled back like one that returns failure.
	void throwingHandlerAfterWriteIsRolledBack()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		ProjectJournal* journal = Engine::projectJournal();
		bool flag = false;
		const ControlCommand throwing = failingCommand(QStringLiteral("test.failed_edit_throw"), &flag, true);
		registry->registerCommand(throwing);
		registry->clearTransactions();
		const quint64 serialBefore = journal->topStepSerial();
		const int depthBefore = journal->undoDepth();

		ControlResult result;
		bool escaped = false;
		try { result = registry->invoke(throwing.id); }
		catch (const std::exception&) { escaped = true; }

		QVERIFY(!escaped);
		QVERIFY(!result.ok);
		QVERIFY2(!flag, "the throwing call's change was left in the project");
		QCOMPARE(journal->topStepSerial(), serialBefore);
		QCOMPARE(journal->undoDepth(), depthBefore);
		QVERIFY2(!journal->canRedo(), "a failed call left a redo entry");
		QCOMPARE(registry->transactions().size(), 0);
	}

	//! Cluster 4039: the step BELOW a failed call (an earlier successful command) is untouched and
	//! is still the step control.undo / journal undo takes back.
	void earlierStepSurvivesFailedEdit()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		ProjectJournal* journal = Engine::projectJournal();
		bool flagA = false;
		bool flagB = false;
		const ControlCommand good = succeedingCommand(QStringLiteral("test.failed_edit_earlier_ok"), &flagA);
		const ControlCommand failing = failingCommand(QStringLiteral("test.failed_edit_earlier_fail"), &flagB);
		registry->registerCommand(good);
		registry->registerCommand(failing);
		registry->clearTransactions();

		QVERIFY(registry->invoke(good.id).ok);
		const quint64 s1 = journal->topStepSerial();
		const int depth1 = journal->undoDepth();
		const int n = registry->transactions().size();
		QVERIFY(flagA);

		const ControlResult result = registry->invoke(failing.id);

		QVERIFY(!result.ok);
		QVERIFY(flagA);
		QVERIFY2(!flagB, "the failed call's change was left in the project");
		QCOMPARE(journal->topStepSerial(), s1);
		QCOMPARE(journal->undoDepth(), depth1);
		QCOMPARE(registry->transactions().size(), n);
		QVERIFY2(!journal->canRedo(), "a failed call left a redo entry");
		journal->undo();
		QVERIFY2(!flagA, "the earlier command's step was not the top step");
	}

	//! Cluster 4039: an outer mutating command keeps its step when a command it runs fails: the
	//! inner failure is rolled back, the outer one stays ONE step with ONE record.
	void nestedFailedEditIsRolledBackOuterKept()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		ProjectJournal* journal = Engine::projectJournal();
		bool flagOuter = false;
		bool flagInner = false;
		const ControlCommand inner = failingCommand(QStringLiteral("test.failed_edit_inner"), &flagInner);
		ControlCommand outer = succeedingCommand(QStringLiteral("test.failed_edit_outer"), &flagOuter);
		const auto outerHandler = outer.handler;
		outer.handler = [outerHandler, inner](const QJsonObject& args) {
			const ControlResult innerResult = ControlRegistry::instance()->invoke(inner.id);
			Q_UNUSED(innerResult);
			return outerHandler(args);
		};
		registry->registerCommand(inner);
		registry->registerCommand(outer);
		registry->clearTransactions();
		const int depthBefore = journal->undoDepth();

		const ControlResult result = registry->invoke(outer.id);

		QVERIFY2(result.ok, qPrintable(result.errorMessage));
		QVERIFY2(!flagInner, "the failed inner call's change was left in the project");
		QVERIFY(flagOuter);
		QCOMPARE(journal->undoDepth(), depthBefore + 1);
		const QJsonArray transactions = registry->transactions();
		QCOMPARE(transactions.size(), 1);
		QCOMPARE(lastCommand(transactions), outer.id);
		// The outer step is intact: undoing it runs the outer action's undo.
		journal->undo();
		QVERIFY(!flagOuter);
	}

	//! Cluster 4039 (control case, holds before and after the fix): a succeeding mutating command
	//! keeps its step and records exactly one transaction.
	void succeededEditKeepsItsStep()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		ProjectJournal* journal = Engine::projectJournal();
		bool flag = false;
		const ControlCommand good = succeedingCommand(QStringLiteral("test.failed_edit_control_ok"), &flag);
		registry->registerCommand(good);
		registry->clearTransactions();
		const int depthBefore = journal->undoDepth();
		const quint64 serialBefore = journal->topStepSerial();

		const ControlResult result = registry->invoke(good.id);

		QVERIFY2(result.ok, qPrintable(result.errorMessage));
		QCOMPARE(journal->undoDepth(), depthBefore + 1);
		QVERIFY(journal->topStepSerial() != serialBefore);
		const QJsonArray transactions = registry->transactions();
		QCOMPARE(transactions.size(), 1);
		QCOMPARE(lastCommand(transactions), good.id);
		QVERIFY(flag);
		journal->undo();
		QVERIFY(!flag);
	}

	//! Cluster 4039 round 2: with the undo count capped at 1 a failing handler that pushes two
	//! checkpoints must still be rolled back whole (the first checkpoint is not evicted early).
	void failedEditUnderCountCapIsRolledBackWhole()
	{
		QVERIFY(Engine::projectJournal()->setMaxUndoStates(1));
		checkFailedEditRolledBackWhole(QStringLiteral("test.failed_edit_cap_count"));
	}

	//! Cluster 4039 round 2: the same under a 1-byte undo budget (the newest step is always kept).
	void failedEditUnderByteBudgetIsRolledBackWhole()
	{
		QVERIFY(Engine::projectJournal()->setMaxUndoBytes(1));
		checkFailedEditRolledBackWhole(QStringLiteral("test.failed_edit_cap_bytes"));
	}

	//! Cluster new-p20-30: a mutating outer with a COMMAND inverse, running a mutating child that
	//! changes the project (a journal step) but returns NO descriptor: the change is folded into
	//! the outer step, so the outer record must not claim reversibility - control.undo would
	//! dispatch only the outer inverse and leave the child's change in place.
	void foldedUndescribedNestedChangeIsNotClaimedReversible()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		registry->clearTransactions();
		bool touched = true;
		const ControlCommand inner = mutatingCommand(QStringLiteral("test.fold_undescribed_inner"),
			[&touched](const QJsonObject&) {
				pushFlagAction(&touched);
				return ControlResult::success();
			});
		const ControlCommand outer = mutatingCommand(QStringLiteral("test.fold_undescribed_outer"),
			[inner](const QJsonObject& args) {
				if (!ControlRegistry::instance()->invoke(inner.id, args).ok)
					return ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("refused"));
				QJsonObject inverse{{QStringLiteral("applies"), QStringLiteral("command")}, {QStringLiteral("op"), inner.id}};
				QJsonObject transaction{{QStringLiteral("before"), QJsonObject()}, {QStringLiteral("inverse"), inverse},
					{QStringLiteral("reversible"), true}, {QStringLiteral("mechanism"), QStringLiteral("outer")}};
				return ControlResult::success(QJsonObject{{QStringLiteral("__transaction"), transaction}});
			});
		registry->registerCommand(inner);
		registry->registerCommand(outer);
		QVERIFY(registry->invoke(outer.id).ok);
		QVERIFY(touched);
		const QJsonArray transactions = registry->transactions();
		QCOMPARE(transactions.size(), 1);
		const QJsonObject record = transactions.last().toObject();
		QCOMPARE(record.value(QStringLiteral("command")).toString(), outer.id);
		QVERIFY2(!record.value(QStringLiteral("reversible")).toBool(),
			"the outer inverse does not undo the undescribed nested change");
		QVERIFY2(record.value(QStringLiteral("mechanism")).toString().contains(QStringLiteral("ran inside itself")),
			qPrintable(record.value(QStringLiteral("mechanism")).toString()));
		const ControlResult undo = registry->invoke(QStringLiteral("control.undo"));
		QVERIFY(!undo.ok);
		QCOMPARE(controlErrorKindName(undo.errorKind), QStringLiteral("irreversible"));
	}

	//! Cluster 4039 round 2: with the undo count capped at 1 a SUCCEEDING two-checkpoint command is
	//! still one honest undo step: undo restores both the tempo and the flag.
	void succeededEditUnderCountCapUndoesWhole()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		ProjectJournal* journal = Engine::projectJournal();
		IntModel& tempo = Engine::getSong()->tempoModel();
		QVERIFY(journal->setMaxUndoStates(1));
		const int oldValue = tempo.value();
		m_capFlag = false;
		m_capTempoPushed = false;
		const ControlCommand good = capEditCommand(QStringLiteral("test.failed_edit_cap_ok"), false);
		registry->registerCommand(good);
		registry->clearTransactions();

		const ControlResult result = registry->invoke(good.id);

		QVERIFY2(result.ok, qPrintable(result.errorMessage));
		QVERIFY2(m_capTempoPushed, "the tempo write pushed no undo step: the test setup is wrong");
		QVERIFY(m_capFlag);
		journal->undo();
		const int valueAfter = tempo.value();
		const bool flagAfter = m_capFlag;
		tempo.setValue(oldValue);  // leave the song as found if the undo did not
		m_capFlag = false;
		QVERIFY2(valueAfter == oldValue, qPrintable(QStringLiteral("tempo is %1 after undo, was %2")
			.arg(valueAfter).arg(oldValue)));
		QVERIFY2(!flagAfter, "undo did not take back the flag action");
	}

	//! new-p14-68: two payload-less true-inverse children (project.settings / project.metadata) under one
	//! wrapper must aggregate as reversible (the recordTransactionOf fallback), and control.undo must run.
	void aggregateOfPayloadLessTrueInverseChildrenStaysReversible()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		registry->clearTransactions();
		QVERIFY(registry->invoke(QStringLiteral("control.set_undo_coalescing"),
			{{QStringLiteral("window_ms"), 0}}).ok);
		ControlCommand wrapper;
		wrapper.id = QStringLiteral("test.payloaddless_wrapper");
		wrapper.group = QStringLiteral("test");
		wrapper.verb = QStringLiteral("payloaddless_wrapper");
		wrapper.mutating = false;
		Song* song = Engine::getSong();
		const int tempoBefore = song->tempoModel().value();
		const QString titleBefore = ProjectInfo::instance().field(QStringLiteral("title"));
		wrapper.handler = [](const QJsonObject&) {
			const bool first = ControlRegistry::instance()->invoke(QStringLiteral("project.settings"),
				{{QStringLiteral("tempo"), 97}}).ok;
			const bool second = ControlRegistry::instance()->invoke(QStringLiteral("project.metadata"),
				{{QStringLiteral("title"), QStringLiteral("WrapperTitle68")}}).ok;
			return first && second ? ControlResult::success()
				: ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("a child refused"));
		};
		registry->registerCommand(wrapper);
		const int depthBefore = journal->undoDepth();
		QVERIFY(registry->invoke(wrapper.id).ok);
		QCOMPARE(journal->undoDepth() - depthBefore, 1);
		QCOMPARE(registry->transactions().size(), 1);
		const QJsonObject record = registry->transactions().last().toObject();
		QCOMPARE(record.value(QStringLiteral("command")).toString(), wrapper.id);
		QVERIFY2(record.value(QStringLiteral("reversible")).toBool(),
			qPrintable(record.value(QStringLiteral("mechanism")).toString()));
		QCOMPARE(record.value(QStringLiteral("class")).toString(), QStringLiteral("true_inverse"));
		QVERIFY(registry->invoke(QStringLiteral("control.undo")).ok);
		QCOMPARE(song->tempoModel().value(), tempoBefore);
		QCOMPARE(ProjectInfo::instance().field(QStringLiteral("title")), titleBefore);
	}
};

QTEST_GUILESS_MAIN(ControlRegistryFailedEditTest)
#include "ControlRegistryFailedEditTest.moc"
