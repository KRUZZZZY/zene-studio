/*
 * ControlRegistryObserverTest.cpp - the command observer is a best-effort recorder: its exceptions
 *                                  must not change a committed control reply (ED-056).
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

#include <QByteArray>

#include <memory>
#include <stdexcept>

#include "ControlRegistry.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "UndoHistory.h"

using namespace lmms;

class ControlRegistryObserverTest : public QObject
{
	Q_OBJECT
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

	void cleanup()
	{
		ControlRegistry::setReady(true);
	}

	//! A mutating test command whose handler describes \a op as its inverse; with \a flag it also
	//! pushes one journal action that sets *flag false on undo and true on redo.
	static ControlCommand describedCommand(const QString& id, bool mutating, const QString& op, bool* flag = nullptr)
	{
		ControlCommand command;
		command.id = id;
		command.group = QStringLiteral("test");
		command.verb = id.mid(QStringLiteral("test.").size());
		command.mutating = mutating;
		command.handler = [op, flag](const QJsonObject&) {
			if (flag != nullptr)
			{
				Engine::projectJournal()->addJournalAction([flag] { *flag = false; }, [flag] { *flag = true; });
			}
			QJsonObject transaction{{QStringLiteral("before"), QJsonObject{{QStringLiteral("value"), 1}}},
				{QStringLiteral("inverse"), QJsonObject{{QStringLiteral("op"), op}}},
				{QStringLiteral("reversible"), true}, {QStringLiteral("mechanism"), QStringLiteral("test")}};
			return ControlResult::success(QJsonObject{{QStringLiteral("__transaction"), transaction}});
		};
		return command;
	}

	//! An observer that throws after it has heard a successful top-level edit must not change the
	//! reply to that edit: the edit is committed and its one record is kept. The record is written
	//! before the notification, so a "refused" reply would invite a retry of an edit that already happened.
	void observerExceptionDoesNotChangeACommittedReply()
	{
		// Clears the observer on scope exit, so a failed QVERIFY cannot leak the throwing observer into later slots.
		struct ClearObserverOnExit
		{
			~ClearObserverOnExit() { ControlRegistry::instance()->setCommandObserver({}); }
		};
		ControlRegistry* registry = ControlRegistry::instance();
		registry->clearTransactions();
		auto edited = std::make_shared<bool>(false);
		ControlCommand command = describedCommand(QStringLiteral("test.observer_throw"), true,
			QStringLiteral("test.observer_throw"));
		const auto base = command.handler;
		command.handler = [edited, base](const QJsonObject& args) {
			*edited = true;
			return base(args);
		};
		registry->registerCommand(command);

		bool heard = false;
		registry->setCommandObserver([&heard](const QString&, const QJsonObject&) {
			heard = true;
			throw std::runtime_error("expected observer failure");
		});
		ClearObserverOnExit clearObserver;
		ControlResult answer;
		bool escaped = false;
		try
		{
			answer = registry->invoke(command.id);
		}
		catch (const std::exception&)
		{
			escaped = true;
		}

		QVERIFY2(!escaped, "an observer's exception must not escape the control surface");
		QVERIFY(heard);
		QVERIFY2(answer.ok, "a committed edit must still be answered ok");
		QVERIFY(*edited);
		const QJsonArray transactions = registry->transactions();
		QCOMPARE(transactions.size(), 1);
		QCOMPARE(transactions.last().toObject().value(QStringLiteral("command")).toString(), command.id);

		// Reconfiguration: a replaced observer hears the next edit, and the registry still works.
		QStringList observed;
		registry->setCommandObserver([&observed](const QString& id, const QJsonObject&) {
			observed.append(id);
		});
		const ControlCommand next = describedCommand(QStringLiteral("test.observer_throw_next"), true,
			QStringLiteral("test.observer_throw_next"));
		registry->registerCommand(next);
		const ControlResult nextAnswer = registry->invoke(next.id);
		registry->setCommandObserver({});

		QVERIFY(nextAnswer.ok);
		QCOMPARE(observed, QStringList{next.id});
	}

	//! The async sibling: a completed job's edit is recorded by recordCompletedEdit, which then notifies
	//! the observer. A throwing observer must not escape from there, and the record already written stays.
	void observerExceptionDoesNotChangeACompletedAsyncEdit()
	{
		// Clears the observer on scope exit, so a failed QVERIFY cannot leak the throwing observer into later slots.
		struct ClearObserverOnExit
		{
			~ClearObserverOnExit() { ControlRegistry::instance()->setCommandObserver({}); }
		};
		ControlRegistry* registry = ControlRegistry::instance();
		registry->clearTransactions();
		bool heard = false;
		registry->setCommandObserver([&heard](const QString&, const QJsonObject&) {
			heard = true;
			throw std::runtime_error("expected observer failure");
		});
		ClearObserverOnExit clearObserver;
		const QJsonObject args{{QStringLiteral("track"), 1}};
		const QJsonObject before{{QStringLiteral("value"), 1}};
		bool escaped = false;
		try
		{
			registry->recordCompletedEdit(QStringLiteral("freeze.tracks"), args, before, QJsonObject{}, 1);
		}
		catch (const std::exception&)
		{
			escaped = true;
		}

		QVERIFY2(!escaped, "an observer's exception must not escape from a completed async edit");
		QVERIFY(heard);
		const QJsonArray transactions = registry->transactions();
		QCOMPARE(transactions.size(), 1);
		QCOMPARE(transactions.last().toObject().value(QStringLiteral("command")).toString(),
			QStringLiteral("freeze.tracks"));
	}

private:
	//! A snapshot policy that records what it sees inside the bracket's capture and can be made to
	//! throw there. Restores the real UndoHistory policy on destruction, on every exit.
	struct ScopedSnapshotPolicy final : public ProjectJournal::SnapshotPolicy
	{
		//! Runs inside capture(): the re-entry a plug-in saveState could make, without a plug-in.
		std::function<void()> onCapture;
		bool throwing = false;
		int depth = -1;
		int captures = 0;

		explicit ScopedSnapshotPolicy(ProjectJournal* journal) { journal->setSnapshotPolicy(this); }
		~ScopedSnapshotPolicy() override
		{
			if (auto* now = Engine::projectJournal()) { UndoHistory::instance().attach(now); }
		}
		bool capturing() const override { return true; }
		int keepSteps() const override { return 20; }
		qint64 keepBytes() const override { return 1 << 24; }
		ProjectJournal::Snapshot capture() override
		{
			depth = ControlRegistry::runningHandlers();
			++captures;
			if (onCapture) { onCapture(); }
			if (throwing) { throw std::runtime_error("expected capture failure"); }
			return std::make_shared<const QByteArray>(QByteArray("snapshot"));
		}
	};

	//! Register a described mutating command, run it, and restore the real snapshot policy and the
	//! observer on exit. One helper so the two bracket-window cases share the wiring.
	struct BracketWindow
	{
		ControlRegistry* registry = nullptr;
		ProjectJournal* journal = nullptr;
		std::unique_ptr<ScopedSnapshotPolicy> policy;
		QStringList observed;

		BracketWindow()
		{
			registry = ControlRegistry::instance();
			journal = Engine::projectJournal();
			policy = std::make_unique<ScopedSnapshotPolicy>(journal);
			registry->setCommandObserver([this](const QString& id, const QJsonObject&) { observed.append(id); });
		}
		~BracketWindow()
		{
			registry->setCommandObserver({});
			policy.reset();
		}
		ControlResult invokeMutating(const QString& id)
		{
			registry->registerCommand(describedCommand(id, true, id));
			return registry->invoke(id);
		}
	};

private slots:
	//! cluster new-p23-55: EditBracket must run INSIDE DepthGuard. beginEdit() captures a
	//! whole-project snapshot before the handler runs; anything that runs during that capture
	//! (a plug-in's saveState is the re-entry-prone work in production) must see this handler
	//! as running, or a command dispatched from there is treated as top-level: the collab tap
	//! intercepts it, and the macro observer records it as its own edit instead of part of the
	//! outer step.
	void beginEditCaptureRunsAtRunningDepth()
	{
		BracketWindow window;
		window.registry->clearTransactions();
		const ControlCommand inner = describedCommand(QStringLiteral("test.edit_depth_inner"), true,
			QStringLiteral("test.edit_depth_inner"));
		window.registry->registerCommand(inner);
		ControlResult nested;
		window.policy->onCapture = [this, &window, &inner, &nested] {
			nested = window.registry->invoke(inner.id);
		};

		const ControlResult outer = window.invokeMutating(QStringLiteral("test.edit_depth_outer"));

		QVERIFY(outer.ok);
		QVERIFY(nested.ok);
		QCOMPARE(window.policy->captures, 1);
		QCOMPARE(window.policy->depth, 1);
		QCOMPARE(window.observed, QStringList{QStringLiteral("test.edit_depth_outer")});
		const QJsonArray transactions = window.registry->transactions();
		QCOMPARE(transactions.size(), 1);
		QCOMPARE(transactions.last().toObject().value(QStringLiteral("command")).toString(),
			QStringLiteral("test.edit_depth_outer"));
	}

	//! cluster new-p23-55: a capture that throws unwinds past the straight-line depth
	//! increments. The guard must already hold them, or the leaked mutating count makes the
	//! next top-level edit look nested and its own record is never written. The throw is
	//! contained at dispatch, so the outer edit answers with a typed refusal.
	void throwingCaptureRestoresDispatchDepth()
	{
		BracketWindow window;
		window.policy->throwing = true;
		window.registry->clearTransactions();

		const ControlResult thrown = window.invokeMutating(QStringLiteral("test.throw_capture_outer"));
		window.policy->throwing = false;
		window.registry->clearTransactions();
		window.observed.clear();
		const ControlResult afterThrow = window.invokeMutating(QStringLiteral("test.throw_capture_after"));

		QVERIFY(!thrown.ok);
		QCOMPARE(controlErrorKindName(thrown.errorKind), QStringLiteral("refused"));
		QVERIFY2(afterThrow.ok, qPrintable(afterThrow.errorMessage));
		QCOMPARE(window.observed, QStringList{QStringLiteral("test.throw_capture_after")});
		const QJsonArray transactions = window.registry->transactions();
		QCOMPARE(transactions.size(), 1);
		QCOMPARE(transactions.last().toObject().value(QStringLiteral("command")).toString(),
			QStringLiteral("test.throw_capture_after"));
	}
};

QTEST_GUILESS_MAIN(ControlRegistryObserverTest)
#include "ControlRegistryObserverTest.moc"
