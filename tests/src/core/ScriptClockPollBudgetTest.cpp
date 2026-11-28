/*
 * ScriptClockPollBudgetTest.cpp - one livecode poll's bounded, fair hook work
 *
 * What this file proves: a single ScriptClock poll that crosses several bars
 * runs a bounded amount of synchronous Lua - it stops at its instruction
 * budget, the fires it cannot afford stay owed (pending_fires) instead of
 * being dropped, and a heavy schedule cannot starve the ones after it. It
 * drives the real clock and the real Lua engine through ScriptClock::pollOnce.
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

	//! One poll that crosses CrossCap bars used to run every schedule once per
	//! crossed boundary, synchronously, so schedules x CrossCap x budget of Lua
	//! ran on the timer thread in a single tick. Pinned: a poll still runs its
	//! first fire, never errors on a legal fire, does not run all 16 fires of 4
	//! heavy schedules, keeps the unaffordable ones owed (pending_fires), and still
	//! fires a single schedule whose one fire alone exceeds any per-poll cap.
	void onePollBoundsHookWorkAcrossSchedules();

	//! A schedule behind a heavy one is still delivered: the heavy fire spends the
	//! whole per-poll budget, and the light fire it displaced stays owed instead
	//! of being dropped.
	void aHeavyScheduleCannotStarveTheOnesAfterIt();
};

void ScriptClockPollBudgetTest::onePollBoundsHookWorkAcrossSchedules()
{
	Song* song = Engine::getSong();
	QVERIFY(song != nullptr);
	ScriptClock& clock = ScriptClock::instance();
	QString error;
	QCOMPARE(clock.scheduleCount(), 0);

	const int scheduleTotal = 4;
	QStringList ids;
	for (int index = 0; index < scheduleTotal; ++index)
	{
		const QString id = QStringLiteral("lc-t-poll-%1").arg(index);
		ids.append(id);
		error.clear();
		// About 4M Lua instructions per fire, legal under its own 8M budget.
		QVERIFY2(clock.setSchedule(id, QStringLiteral("for i = 1, 4000000 do end"),
			QStringLiteral("bar"), 8000000, &error), qPrintable(error));
	}

	// Anchor the grid; this poll fires nothing.
	song->playSong();
	clock.pollOnce();

	const auto runsAndErrors = [&clock](const QStringList& which, int& runs, int& errors, int& skips)
	{
		runs = 0;
		errors = 0;
		skips = 0;
		const QJsonObject state = clock.stateJson();
		for (const QString& id : which)
		{
			const QJsonObject one = entryFor(state, id);
			// `fires` counts every completed dispatch, the failed ones included.
			runs += one.value(QStringLiteral("fires")).toInt();
			errors += one.value(QStringLiteral("errors")).toInt();
			skips += one.value(QStringLiteral("poll_budget_skips")).toInt();
		}
	};
	const auto busySkips = [&clock]()
	{
		return clock.stateJson().value(QStringLiteral("counters")).toObject()
			.value(QStringLiteral("busy_skips")).toInt();
	};

	int runsBefore = 0;
	int errorsBefore = 0;
	int skipsBefore = 0;
	runsAndErrors(ids, runsBefore, errorsBefore, skipsBefore);
	const int busyBefore = busySkips();

	// Cross exactly CrossCap bars: demand is 4 schedules x 4 boundaries = 16 fires.
	song->setPlayPos(song->getPlayPos().getTicks() + song->ticksPerBar() * ScriptClockGrid::CrossCap);
	clock.pollOnce();

	int runsAfter = 0;
	int errorsAfter = 0;
	int skipsAfter = 0;
	runsAndErrors(ids, runsAfter, errorsAfter, skipsAfter);
	const int runs = runsAfter - runsBefore;
	const int errorsDelta = errorsAfter - errorsBefore;
	const int skips = skipsAfter - skipsBefore;
	const int busyDelta = busySkips() - busyBefore;
	int pending = 0;
	const QJsonObject pendingState = clock.stateJson();
	for (const QString& id : ids)
	{
		pending += entryFor(pendingState, id).value(QStringLiteral("pending_fires")).toInt();
	}

	// Clean up before asserting so a failure cannot leak schedules into later tests.
	song->stop();
	for (const QString& id : ids)
	{
		error.clear();
		QVERIFY2(clock.removeSchedule(id, &error), qPrintable(error));
	}

	const int demand = scheduleTotal * ScriptClockGrid::CrossCap;
	QVERIFY2(runs >= 1, "the first fire of a poll always runs");
	QCOMPARE(errorsDelta, 0);
	QVERIFY2(runs < demand,
		"one poll must not run every crossed boundary of every schedule synchronously");
	QVERIFY2(pending > 0, "the fires one poll cannot afford must stay owed, not vanish");
	QCOMPARE(runs + pending + skips + busyDelta, demand);
	QCOMPARE(skips, 0);

	// Guard: one schedule whose single fire exceeds any per-poll cap must still fire.
	QVERIFY2(clock.setSchedule(QStringLiteral("lc-t-poll-heavy"),
		QStringLiteral("for i = 1, 11000000 do end"), QStringLiteral("bar"), 20000000, &error),
		qPrintable(error));
	song->playSong();
	clock.pollOnce();

	// The schedule is new, so its counters are absolute.
	song->setPlayPos(song->getPlayPos().getTicks() + song->ticksPerBar());
	clock.pollOnce();

	const QJsonObject heavyEntry = entryFor(clock.stateJson(), QStringLiteral("lc-t-poll-heavy"));
	const int heavyFires = heavyEntry.value(QStringLiteral("fires")).toInt();
	const int heavyErrors = heavyEntry.value(QStringLiteral("errors")).toInt();

	song->stop();
	error.clear();
	QVERIFY2(clock.removeSchedule(QStringLiteral("lc-t-poll-heavy"), &error), qPrintable(error));

	QCOMPARE(heavyFires, 1);
	QCOMPARE(heavyErrors, 0);
}

// The heavy fire spends the whole per-poll budget on every crossing; before this
// fix the light schedule's fire was dropped on every poll, forever.
void ScriptClockPollBudgetTest::aHeavyScheduleCannotStarveTheOnesAfterIt()
{
	Song* song = Engine::getSong();
	QVERIFY(song != nullptr);
	ScriptClock& clock = ScriptClock::instance();
	QString error;
	QCOMPARE(clock.scheduleCount(), 0);

	QVERIFY2(clock.setSchedule(QStringLiteral("lc-t-starve-heavy"),
		QStringLiteral("for i = 1, 11000000 do end"), QStringLiteral("bar"), 20000000, &error),
		qPrintable(error));
	error.clear();
	QVERIFY2(clock.setSchedule(QStringLiteral("lc-t-starve-light"),
		QStringLiteral("return 1"), QStringLiteral("bar"), 0, &error), qPrintable(error));

	// Anchor the grid; this poll fires nothing.
	song->playSong();
	clock.pollOnce();

	constexpr int Bars = 3;
	for (int bar = 0; bar < Bars; ++bar)
	{
		song->setPlayPos(song->getPlayPos().getTicks() + song->ticksPerBar());
		clock.pollOnce();
	}

	const QJsonObject state = clock.stateJson();
	const QJsonObject heavy = entryFor(state, QStringLiteral("lc-t-starve-heavy"));
	const QJsonObject light = entryFor(state, QStringLiteral("lc-t-starve-light"));
	const int heavyFires = heavy.value(QStringLiteral("fires")).toInt();
	const int heavyErrors = heavy.value(QStringLiteral("errors")).toInt();
	const int heavyPending = heavy.value(QStringLiteral("pending_fires")).toInt();
	const int heavySkips = heavy.value(QStringLiteral("poll_budget_skips")).toInt();
	const int lightFires = light.value(QStringLiteral("fires")).toInt();
	const int lightErrors = light.value(QStringLiteral("errors")).toInt();
	const int lightPending = light.value(QStringLiteral("pending_fires")).toInt();
	const int lightSkips = light.value(QStringLiteral("poll_budget_skips")).toInt();

	// Clean up before asserting so a failure cannot leak schedules into later tests.
	song->stop();
	error.clear();
	QVERIFY2(clock.removeSchedule(QStringLiteral("lc-t-starve-heavy"), &error), qPrintable(error));
	error.clear();
	QVERIFY2(clock.removeSchedule(QStringLiteral("lc-t-starve-light"), &error), qPrintable(error));

	QCOMPARE(heavyErrors, 0);
	QCOMPARE(lightErrors, 0);
	QVERIFY2(lightFires >= Bars - 1,
		"a schedule behind a heavy one must still be delivered, not starved");
	QCOMPARE(lightFires + lightPending, Bars);
	QCOMPARE(heavyFires + heavyPending, Bars);
	QCOMPARE(lightSkips + heavySkips, 0);
}

QTEST_GUILESS_MAIN(ScriptClockPollBudgetTest)
#include "ScriptClockPollBudgetTest.moc"
