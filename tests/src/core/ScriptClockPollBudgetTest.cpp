/*
 * ScriptClockPollBudgetTest.cpp - one livecode poll's bounded, fair hook work
 *
 * What this file proves: a ScriptClock poll never runs Lua. It queues the fires
 * it owes (pending_fires) and hands one to the script worker thread, returning
 * at once, so even a maximum-budget script cannot block the timer thread and
 * removing its schedule cancels the run. A poll that crosses CrossCap bars over
 * several schedules still delivers every crossing afterwards, and a heavy
 * schedule ahead of a light one cannot starve it (owed fires go in rotation).
 * It drives the real clock and the real Lua engine through ScriptClock::pollOnce.
 * The pure grid and registry rules live in ScriptClockTest.cpp.
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation; either version 2 of the
 * License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program (see COPYING); if not, write to the Free Software Foundation,
 * Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <QtTest>

#include <QJsonArray>
#include <QJsonObject>

#include "Engine.h"
#include "ScriptClock.h"
#include "ScriptEngine.h"
#include "Song.h"

using namespace lmms;

namespace
{

//! The schedule \a id in a livecode.get_state-shaped payload, or {} when the
//! payload does not carry it (the caller then fails on the empty object).
QJsonObject entryFor(const QJsonObject& state, const QString& id)
{
	const QJsonArray schedules = state.value(QStringLiteral("schedules")).toArray();
	for (const QJsonValue& value : schedules)
	{
		const QJsonObject one = value.toObject();
		if (one.value(QStringLiteral("id")).toString() == id) { return one; }
	}
	return QJsonObject();
}

//! One counter of schedule \a id (0 when the key is absent).
int field(ScriptClock& clock, const QString& id, const char* key)
{
	return entryFor(clock.stateJson(), id).value(QLatin1String(key)).toInt();
}

//! The sum of one counter over \a ids.
int sumField(ScriptClock& clock, const QStringList& ids, const char* key)
{
	int total = 0;
	for (const QString& id : ids) { total += field(clock, id, key); }
	return total;
}

//! Whether a hook fire is in progress (false when the key is absent).
bool inFlight(ScriptClock& clock)
{
	return clock.stateJson().value(QStringLiteral("in_flight")).toBool();
}

//! Waits until no fire is in progress and none is owed.
bool settle(ScriptClock& clock, const QStringList& ids)
{
	return QTest::qWaitFor([&]
	{
		return !inFlight(clock) && sumField(clock, ids, "pending_fires") == 0;
	}, 30000);
}

//! Moves the play head \a bars bars on and polls once after each bar.
void crossBars(Song* song, ScriptClock& clock, int bars)
{
	for (int bar = 0; bar < bars; ++bar)
	{
		song->setPlayPos(song->getPlayPos().getTicks() + song->ticksPerBar());
		clock.pollOnce();
	}
}

//! Arms a "bar" schedule per id with the same \a source and \a budget.
bool armAll(ScriptClock& clock, const QStringList& ids, const QString& source, int budget, QString& error)
{
	for (const QString& id : ids)
	{
		error.clear();
		if (!clock.setSchedule(id, source, QStringLiteral("bar"), budget, &error)) { return false; }
	}
	return true;
}

//! Removes every schedule in \a ids; false at the first refusal.
bool removeAll(ScriptClock& clock, const QStringList& ids, QString& error)
{
	bool allRemoved = true;
	for (const QString& id : ids)
	{
		error.clear();
		if (!clock.removeSchedule(id, &error)) { allRemoved = false; }
	}
	return allRemoved;
}

} // namespace

class ScriptClockPollBudgetTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		using namespace lmms;
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		using namespace lmms;
		Engine::destroy();
	}

	//! A single legal schedule at the maximum budget used to run inside
	//! pollOnce, blocking the timer thread for the whole budget. Pinned: the poll
	//! hands the fire to the worker and returns, and removing the schedule
	//! cancels the run in progress, leaving the engine free.
	void aHighBudgetFireDoesNotRunInsideThePoll();

	//! One poll crossing CrossCap bars with 4 schedules used to run
	//! schedules x CrossCap x budget of Lua synchronously; now the poll runs none
	//! and every crossing is still delivered afterwards.
	void onePollRunsNoLuaAndDeliversEveryCrossing();

	//! A heavy schedule ahead of a light one must not starve it: owed fires are
	//! delivered in rotation.
	void aHeavyScheduleCannotStarveTheOnesAfterIt();

	//! A schedule's own budget is scoped to its fire: it reads and changes only its copy and the engine
	//! budget is untouched afterwards; a schedule without a budget reads the engine's.
	void aScheduleBudgetIsScopedToItsFire();

	//! A Busy dispatch that dispatches nothing must not advance the schedule's
	//! last_fire_ticks: the skipped position is not a fire. The natural bug is
	//! to record last_fire_ticks when a fire is OFFERED (or when a Busy result
	//! comes back) rather than when a dispatch completes; this pins that a
	//! busy-skip leaves last_fire_ticks at its previous value (or -1).
	void aBusySkipDoesNotUpdateLastFireTicks();
};

void ScriptClockPollBudgetTest::aHighBudgetFireDoesNotRunInsideThePoll()
{
	Song* song = Engine::getSong();
	QVERIFY(song != nullptr);
	ScriptClock& clock = ScriptClock::instance();
	QString error;
	QCOMPARE(clock.scheduleCount(), 0);

	const QString id = QStringLiteral("lc-t-pb-big");
	QVERIFY2(armAll(clock, {id}, QStringLiteral("while true do end"), 0x7fffffff, error),
		qPrintable(error));

	// Anchor the grid; this poll fires nothing. The next one crosses a bar.
	song->playSong();
	clock.pollOnce();
	crossBars(song, clock, 1);

	const bool busy = inFlight(clock);
	const int firesNow = field(clock, id, "fires");

	song->stop();
	QVERIFY2(removeAll(clock, {id}, error), qPrintable(error));
	const bool settled = QTest::qWaitFor([&] { return !inFlight(clock); }, 30000);
	const QString cancelError = ScriptEngine::instance()->lastError();
	const bool engineFree = ScriptEngine::instance()->runString(QStringLiteral("return 1"))
		== ScriptEngine::RunResult::Ok;

	QVERIFY2(busy, "the poll must hand the fire to the worker and return, not run it");
	QCOMPARE(firesNow, 0);
	QVERIFY(settled);
	QVERIFY2(cancelError.contains(QLatin1String("cancelled")), qPrintable(cancelError));
	QVERIFY2(engineFree, "after the cancelled fire the engine must accept a new run");
}

void ScriptClockPollBudgetTest::onePollRunsNoLuaAndDeliversEveryCrossing()
{
	Song* song = Engine::getSong();
	QVERIFY(song != nullptr);
	ScriptClock& clock = ScriptClock::instance();
	QString error;
	QCOMPARE(clock.scheduleCount(), 0);

	QStringList ids;
	for (int index = 0; index < 4; ++index) { ids.append(QStringLiteral("lc-t-pb-%1").arg(index)); }
	// About 4M Lua instructions per fire, legal under its own 8M budget.
	QVERIFY2(armAll(clock, ids, QStringLiteral("for i = 1, 4000000 do end"), 8000000, error),
		qPrintable(error));

	// Anchor the grid; this poll fires nothing.
	song->playSong();
	clock.pollOnce();

	// ONE poll that crosses exactly CrossCap bars.
	song->setPlayPos(song->getPlayPos().getTicks() + song->ticksPerBar() * ScriptClockGrid::CrossCap);
	clock.pollOnce();

	const int firesNow = sumField(clock, ids, "fires");
	const bool busy = inFlight(clock);

	song->stop();
	const bool settled = settle(clock, ids);
	const int fires = sumField(clock, ids, "fires");
	const int errors = sumField(clock, ids, "errors");
	const int skips = sumField(clock, ids, "poll_budget_skips");
	const int pending = sumField(clock, ids, "pending_fires");
	QVERIFY2(removeAll(clock, ids, error), qPrintable(error));

	QCOMPARE(firesNow, 0);
	QVERIFY(busy);
	QVERIFY(settled);
	QCOMPARE(fires, 4 * ScriptClockGrid::CrossCap);
	QCOMPARE(errors, 0);
	QCOMPARE(skips, 0);
	QCOMPARE(pending, 0);
}

void ScriptClockPollBudgetTest::aHeavyScheduleCannotStarveTheOnesAfterIt()
{
	Song* song = Engine::getSong();
	QVERIFY(song != nullptr);
	ScriptClock& clock = ScriptClock::instance();
	QString error;
	QCOMPARE(clock.scheduleCount(), 0);

	const QString heavy = QStringLiteral("lc-t-pb-heavy");
	const QString light = QStringLiteral("lc-t-pb-light");
	QVERIFY2(armAll(clock, {heavy}, QStringLiteral("for i = 1, 11000000 do end"), 20000000, error),
		qPrintable(error));
	QVERIFY2(armAll(clock, {light}, QStringLiteral("return 1"), 0, error), qPrintable(error));

	// Anchor the grid; this poll fires nothing.
	song->playSong();
	clock.pollOnce();
	crossBars(song, clock, 3);

	song->stop();
	const QStringList both{heavy, light};
	const bool settled = settle(clock, both);
	const int heavyFires = field(clock, heavy, "fires");
	const int lightFires = field(clock, light, "fires");
	const int heavyErrors = field(clock, heavy, "errors");
	const int lightErrors = field(clock, light, "errors");
	const int heavySkips = field(clock, heavy, "poll_budget_skips");
	const int lightSkips = field(clock, light, "poll_budget_skips");
	QVERIFY2(removeAll(clock, both, error), qPrintable(error));

	QVERIFY(settled);
	QCOMPARE(heavyFires, 3);
	QCOMPARE(lightFires, 3);
	QCOMPARE(heavyErrors, 0);
	QCOMPARE(lightErrors, 0);
	QCOMPARE(heavySkips, 0);
	QCOMPARE(lightSkips, 0);
}

void ScriptClockPollBudgetTest::aScheduleBudgetIsScopedToItsFire()
{
	Song* song = Engine::getSong();
	QVERIFY(song != nullptr);
	ScriptClock& clock = ScriptClock::instance();
	QString error;
	QCOMPARE(clock.scheduleCount(), 0);
	ScriptEngine* engine = ScriptEngine::instance();
	const quint64 saved = engine->instructionBudget();
	engine->setInstructionBudget(5000000);

	const QString scoped = QStringLiteral("lc-t-pb-scoped");
	const QString plain = QStringLiteral("lc-t-pb-plain");
	QVERIFY2(armAll(clock, {scoped}, QStringLiteral(
		"local before = lmms.instructionBudget()\nlmms.setInstructionBudget(999)\n"
		"error('seen ' .. before .. ' ' .. lmms.instructionBudget())\n"), 4242, error), qPrintable(error));
	QVERIFY2(armAll(clock, {plain}, QStringLiteral("error('seen ' .. lmms.instructionBudget())"), 0, error),
		qPrintable(error));

	// Anchor the grid; this poll fires nothing. The next one crosses a bar.
	song->playSong();
	clock.pollOnce();
	crossBars(song, clock, 1);
	const QStringList both{scoped, plain};
	QTRY_COMPARE_WITH_TIMEOUT(sumField(clock, both, "errors"), 2, 30000);
	song->stop();
	const bool settled = settle(clock, both);

	const QString scopedError = entryFor(clock.stateJson(), scoped).value(QStringLiteral("last_error")).toString();
	const QString plainError = entryFor(clock.stateJson(), plain).value(QStringLiteral("last_error")).toString();
	const quint64 afterBudget = engine->instructionBudget();
	QVERIFY2(removeAll(clock, both, error), qPrintable(error));
	engine->setInstructionBudget(saved);

	QVERIFY(settled);
	QVERIFY2(scopedError.contains(QLatin1String("seen 4242 999")), qPrintable(scopedError));
	QVERIFY2(plainError.contains(QLatin1String("seen 5000000")), qPrintable(plainError));
	QCOMPARE(afterBudget, static_cast<quint64>(5000000));
}

void ScriptClockPollBudgetTest::aBusySkipDoesNotUpdateLastFireTicks()
{
	Song* song = Engine::getSong();
	QVERIFY(song != nullptr);
	ScriptClock& clock = ScriptClock::instance();
	QString error;
	QCOMPARE(clock.scheduleCount(), 0);
	ScriptEngine* engine = ScriptEngine::instance();

	const QString victim = QStringLiteral("lc-t-pb-busy-victim");
	QVERIFY2(armAll(clock, {victim}, QStringLiteral("return 1"), 0, error), qPrintable(error));

	// Another run holds the engine (the finding's "another run is active"):
	// a fire the clock offers now is refused Busy, dispatches nothing and
	// stays owed. startRun claims the engine, so the clock's own
	// m_inFlight is false and startFire genuinely takes its Busy branch -
	// unlike a clock fire already in flight, which short-circuits dispatch
	// before startFire is reached.
	QVERIFY2(engine->startRun(QStringLiteral("while true do end"),
		QStringLiteral("=(busy-test)"), 0x7fffffff,
		[](const ScriptEngine::AsyncRunResult&) {}),
		"the external run must hold the engine before the victim is offered");

	song->playSong();
	clock.pollOnce();              // anchor the grid; the play edge queues no bar
	const int busyBefore = clock.stateJson().value(QStringLiteral("counters"))
		.toObject().value(QStringLiteral("busy_skips")).toInt();

	crossBars(song, clock, 2);     // two boundaries offered while Busy

	const QJsonObject entry = entryFor(clock.stateJson(), victim);
	const int busyAfter = clock.stateJson().value(QStringLiteral("counters"))
		.toObject().value(QStringLiteral("busy_skips")).toInt();
	const qint64 lastFire = entry.value(QStringLiteral("last_fire_ticks"))
		.toVariant().toLongLong();

	song->stop();
	engine->cancelAsyncRun();
	engine->waitForAsyncRun();
	QVERIFY2(removeAll(clock, {victim}, error), qPrintable(error));
	const bool settled = QTest::qWaitFor([&] { return !engine->asyncRunActive(); }, 30000);

	QVERIFY2(busyAfter > busyBefore, "the Busy refusal must have been taken");
	QCOMPARE(entry.value(QStringLiteral("fires")).toInt(), 0);
	QCOMPARE(lastFire, static_cast<qint64>(-1));
	QCOMPARE(entry.value(QStringLiteral("pending_fires")).toInt(), 2);
	QVERIFY(settled);
}

QTEST_GUILESS_MAIN(ScriptClockPollBudgetTest)
#include "ScriptClockPollBudgetTest.moc"
