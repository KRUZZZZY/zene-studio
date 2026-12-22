/*
 * ControlDeferredTest.cpp - deferred command replies (Q050-518)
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

// The rules of include/ControlDeferred.h, on the registry with four commands made for the purpose:
//
//   - ControlRegistry::invoke() answers a deferring command with its FINAL result (the blocking
//     wait), so every in-process caller sees what it always saw;
//   - control::invokeDeferred() returns before the work is done and delivers the result later, and
//     the registry serves another command in between - the point of the unit;
//   - a mutating command and a nested call are finished inside the dispatch, never left pending;
//   - the late result is held to the command's resultSchema like any other.
//
// "The work" here is a job the test finishes by hand, so nothing sleeps and nothing races.

#include "ControlDeferred.h"
#include "ControlExportPresetSupport.h"
#include "ControlRegistry.h"

#include <QJsonArray>
#include <QtTest>

using namespace lmms;

namespace
{

//! A unit of slow work the test completes itself.
struct Job
{
	control::Deferred::Finish finish;
	int waits = 0;
	int whenDones = 0;
	ControlResult result = ControlResult::success(QJsonObject{{QStringLiteral("value"), 7}});

	std::shared_ptr<control::Deferred> deferred()
	{
		auto out = std::make_shared<control::Deferred>();
		out->wait = [this] { ++waits; return result; };
		out->whenDone = [this](control::Deferred::Finish f) { ++whenDones; finish = std::move(f); };
		return out;
	}

	void complete()
	{
		const control::Deferred::Finish f = std::move(finish);
		finish = nullptr;
		f(result);
	}
};

QJsonObject valueSchema()
{
	return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
		{QStringLiteral("properties"), QJsonObject{{QStringLiteral("value"),
			QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")}}}}}};
}

ControlCommand command(const QString& verb, bool mutating, std::function<ControlResult(const QJsonObject&)> handler)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("test.") + verb;
	cmd.group = QStringLiteral("test");
	cmd.verb = verb;
	cmd.description = QStringLiteral("a ControlDeferredTest command");
	cmd.requiresEngine = false;
	cmd.mutating = mutating;
	cmd.argsSchema = QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}};
	cmd.resultSchema = valueSchema();
	cmd.handler = std::move(handler);
	return cmd;
}

} // namespace

class ControlDeferredTest : public QObject
{
	Q_OBJECT

private:
	ControlRegistry& m_registry = *ControlRegistry::instance();
	Job m_job;

private slots:
	void initTestCase()
	{
		m_registry.registerCommand(command(QStringLiteral("slow"), false,
			[this](const QJsonObject&) { return control::deferReply(m_job.deferred()); }));
		m_registry.registerCommand(command(QStringLiteral("slow_edit"), true,
			[this](const QJsonObject&) { return control::deferReply(m_job.deferred()); }));
		m_registry.registerCommand(command(QStringLiteral("fast"), false,
			[](const QJsonObject&) { return ControlResult::success(QJsonObject{{QStringLiteral("value"), 1}}); }));
		m_registry.registerCommand(command(QStringLiteral("wrapper"), false,
			[this](const QJsonObject&) { return m_registry.invoke(QStringLiteral("test.slow"), QJsonObject()); }));
	}

	void init()
	{
		m_job = Job();
	}

	//! Lua, a menu, another command, a test: the answer is the final one, at once.
	void invokeBlocksAndReturnsTheFinalResult()
	{
		const ControlResult result = m_registry.invoke(QStringLiteral("test.slow"), QJsonObject());
		QVERIFY(result.ok);
		QCOMPARE(result.result.value(QStringLiteral("value")).toInt(), 7);
		QCOMPARE(m_job.waits, 1);
		QCOMPARE(m_job.whenDones, 0);
		QCOMPARE(control::deferredInFlight(), 0);
	}

	//! The server's dispatcher: nothing is delivered until the work finishes, and the registry
	//! answers another command meanwhile.
	void invokeDeferredDeliversLaterAndServesOthersMeanwhile()
	{
		int delivered = 0;
		ControlResult late;
		control::invokeDeferred(&m_registry, QStringLiteral("test.slow"), QJsonObject(),
			[&](const ControlResult& result) { ++delivered; late = result; });
		QCOMPARE(delivered, 0);
		QCOMPARE(m_job.waits, 0);
		QCOMPARE(m_job.whenDones, 1);
		QCOMPARE(control::deferredInFlight(), 1);

		int fast = 0;
		control::invokeDeferred(&m_registry, QStringLiteral("test.fast"), QJsonObject(),
			[&](const ControlResult& result) { fast += result.result.value(QStringLiteral("value")).toInt(); });
		QCOMPARE(fast, 1);       // an ordinary command is delivered before invokeDeferred returns
		QCOMPARE(delivered, 0);  // ... and the slow one is still pending

		m_job.complete();
		QCOMPARE(delivered, 1);
		QVERIFY(late.ok);
		QCOMPARE(late.result.value(QStringLiteral("value")).toInt(), 7);
		QCOMPARE(control::deferredInFlight(), 0);
	}

	//! A late failure keeps its kind and message: error codes are unchanged for existing clients.
	void aLateFailureIsDeliveredTyped()
	{
		m_job.result = ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("the render failed (exit 1)"));
		ControlResult late;
		control::invokeDeferred(&m_registry, QStringLiteral("test.slow"), QJsonObject(),
			[&](const ControlResult& result) { late = result; });
		m_job.complete();
		QVERIFY(!late.ok);
		QCOMPARE(late.errorKind, ControlErrorKind::Refused);
		QCOMPARE(late.errorMessage, QStringLiteral("the render failed (exit 1)"));
	}

	//! A mutating command's step, record and event are written from its result, around its handler.
	void aMutatingCommandIsFinishedInsideTheDispatch()
	{
		int delivered = 0;
		ControlResult result;
		control::invokeDeferred(&m_registry, QStringLiteral("test.slow_edit"), QJsonObject(),
			[&](const ControlResult& r) { ++delivered; result = r; });
		QCOMPARE(delivered, 1);
		QCOMPARE(m_job.waits, 1);
		QCOMPARE(m_job.whenDones, 0);
		QCOMPARE(result.result.value(QStringLiteral("value")).toInt(), 7);
		QCOMPARE(control::deferredInFlight(), 0);
	}

	//! A wrapper needs its child's answer to go on, so the child is finished at once - and the
	//! wrapper's own reply is then an ordinary one.
	void aNestedCallIsFinishedInsideTheDispatch()
	{
		int delivered = 0;
		ControlResult result;
		control::invokeDeferred(&m_registry, QStringLiteral("test.wrapper"), QJsonObject(),
			[&](const ControlResult& r) { ++delivered; result = r; });
		QCOMPARE(delivered, 1);
		QCOMPARE(m_job.waits, 1);
		QCOMPARE(m_job.whenDones, 0);
		QCOMPARE(result.result.value(QStringLiteral("value")).toInt(), 7);
	}

	//! A call that never reaches its handler (bad arguments) defers nothing and leaves nothing behind
	//! for the next call to pick up.
	void aRefusedCallLeavesNoPendingReply()
	{
		int delivered = 0;
		control::invokeDeferred(&m_registry, QStringLiteral("test.no_such_command"), QJsonObject(),
			[&](const ControlResult& r) { delivered += static_cast<int>(!r.ok); });
		QCOMPARE(delivered, 1);

		int fast = 0;
		control::invokeDeferred(&m_registry, QStringLiteral("test.fast"), QJsonObject(),
			[&](const ControlResult& r) { fast += static_cast<int>(r.ok); });
		QCOMPARE(fast, 1);
		QCOMPARE(control::deferredInFlight(), 0);
	}

	//! The render child (render.render, the render queue) and the mastering child are started with the instance's
	//! own --config: without it a child in a build tree adopts the development config and writes its session
	//! markers into the user's real working directory, out of a sandboxed instance (found by Q050-513).
	void aChildInheritsTheInstancesConfig()
	{
		using lmms::controlInheritedConfigArguments;
		const QStringList expected{QStringLiteral("-c"), QStringLiteral("/tmp/sandbox/cfg.xml")};
		QCOMPARE(controlInheritedConfigArguments({QStringLiteral("zene"), QStringLiteral("--engine"),
			QStringLiteral("--config"), QStringLiteral("/tmp/sandbox/cfg.xml"), QStringLiteral("song.mmpz")}), expected);
		QCOMPARE(controlInheritedConfigArguments({QStringLiteral("zene"), QStringLiteral("-c"),
			QStringLiteral("/tmp/sandbox/cfg.xml")}), expected);
		QCOMPARE(controlInheritedConfigArguments({QStringLiteral("zene"), QStringLiteral("--engine")}), QStringList());
		// A dangling flag names no file: nothing is inherited rather than an empty path.
		QCOMPARE(controlInheritedConfigArguments({QStringLiteral("zene"), QStringLiteral("--config")}), QStringList());
	}
};

QTEST_GUILESS_MAIN(ControlDeferredTest)
#include "ControlDeferredTest.moc"
