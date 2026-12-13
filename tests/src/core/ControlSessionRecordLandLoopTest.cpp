/*
 * ControlSessionRecordLandLoopTest.cpp - a recorded launch spanning a transport loop wrap lands as one clip
 *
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

/*! WHY THIS FILE EXISTS, and why it is its own binary.
 *
 *  Cluster new-p17-34: while the song transport loops, its position goes
 *  backwards at the wrap, so a launch started before the loop boundary and
 *  stopped after it reads stop <= start as raw ticks - and the landing pass
 *  consumed it as an empty span, without a clip. Song::enforceLoop now keeps
 *  the distance each wrap covered, the scheduler stamps every recorded event
 *  with that running total, and the landing pass unfolds a stop by the
 *  distance between its stamp and its start's.
 *
 *  The pairing and the clips themselves are proven beside this file, in
 *  tests/src/core/ControlSessionRecordLandTest.cpp - which is over the
 *  fork's file-length ratchet, so its cases cannot grow. This is a separate
 *  binary, registered at the END of LMMS_TESTS in tests/CMakeLists.txt for
 *  the same mechanical reason as the Undo and Playback companions: its
 *  ctest number is three digits, where the LandTest binary's is padded and
 *  invisible to the negative-control harness.
 *
 *  THE PRODUCTION ORDER, not a hand-fed clock: every period is a real
 *  AudioEngine::renderNextPeriod(), so Song::processNextBuffer runs the
 *  scheduler period first and renders (and wraps) the song after it, and the
 *  next period's scheduler sees the wrapped position - exactly the order the
 *  audio thread runs. The loop is set through the timeline's own setters,
 *  and the expected lengths are computed from the song positions read
 *  between periods and the loop geometry, never from the product's own
 *  bookkeeping. Nothing here uses a name the fix adds, so the file compiles
 *  against the product without it and fails on its clip assertions. The
 *  render is count-driven (a period is 256 frames, a tick longer than a
 *  period): no wall clock, no sleeps.
 */

#include <QtTest>

#include <QJsonObject>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "SessionArrangementRecorder.h"
#include "SessionScheduler.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

Song* song() { return Engine::getSong(); }

SessionArrangementRecorder& recorder() { return song()->sessionScheduler().arrangementRecorder(); }

tick_t position() { return song()->getPlayPos(Song::PlayMode::Song).getTicks(); }

void renderPeriod() { Engine::audioEngine()->renderNextPeriod(); }

//! The song timeline's loop region, through its existing setters.
void setLoop(tick_t begin, tick_t end, bool enabled)
{
	Timeline& timeline = song()->getTimeline(Song::PlayMode::Song);
	timeline.setLoopPoints(TimePos(begin), TimePos(end));
	timeline.setLoopEnabled(enabled);
}

//! Renders periods until the song's position reaches @a target; false if it never does.
bool renderUntil(tick_t target)
{
	for (int period = 0; period < 4000; ++period)
	{
		if (position() >= target) { return true; }
		renderPeriod();
	}
	return false;
}

//! Renders periods until the transport wraps its loop once more. Returns the song position read before the
//! wrapping period (-1 if no wrap came).
tick_t renderToWrap()
{
	const auto wraps = song()->loopWraps();
	for (int period = 0; period < 4000; ++period)
	{
		const tick_t before = position();
		renderPeriod();
		if (song()->loopWraps() != wraps) { return before; }
	}
	return -1;
}

} // namespace

class ControlSessionRecordLandLoopTest : public QObject
{
	Q_OBJECT

	Track* m_first = nullptr;

	//! Starts the transport at @a startTick and launches cell (0,0): the launch lands at that tick.
	void launchAt(tick_t startTick)
	{
		song()->setPlayPos(startTick, Song::PlayMode::Song);
		song()->playSong();
		QCOMPARE(position(), startTick);
		QVERIFY(song()->sessionScheduler().requestLaunch(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));
		renderPeriod();
	}

	//! Stops the cell at the current position and returns the position the stop is recorded at.
	tick_t stopHere()
	{
		const tick_t at = position();
		const bool accepted = song()->sessionScheduler().requestStop(0, 0, LaunchMode::Trigger, LaunchQuantisation::None);
		renderPeriod();
		// A refused stop leaves no stop event, so the clip assertions fail; this value is then never used.
		return accepted ? at : tick_t{-1};
	}

	//! Lands the ring and expects exactly one clip at @a start, @a length ticks long.
	void expectOneClip(tick_t start, tick_t length)
	{
		const ControlResult landed = run(QStringLiteral("session.arrangement_record_land"));
		QVERIFY2(landed.ok, qPrintable(landed.errorMessage));
		QCOMPARE(landed.result.value(QStringLiteral("clips")).toInt(), 1);
		QCOMPARE(landed.result.value(QStringLiteral("collapsed")).toInt(), 0);
		QCOMPARE(m_first->getClips().size(), size_t{1});
		QCOMPARE(static_cast<int>(m_first->getClips().front()->startPosition().getTicks()), static_cast<int>(start));
		QCOMPARE(static_cast<int>(m_first->getClips().front()->length().getTicks()), static_cast<int>(length));
	}

private slots:
	void initTestCase()
	{
		Engine::init(true);
		// As in ControlSessionRecordLandTest.cpp: the dummy render thread would
		// reach the same scheduler, so the periods below are its only producer.
		Engine::audioEngine()->audioDev()->stopProcessing();
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! One song track, a 2x2 session grid with a MIDI cell on (0,0), and an armed, empty ring.
	void init()
	{
		song()->stop();
		song()->clearProject();
		m_first = Track::create(Track::Type::Instrument, song());
		QVERIFY(Track::create(Track::Type::Pattern, song()) != nullptr);
		QVERIFY(run(QStringLiteral("session.set_grid"),
			{{QStringLiteral("tracks"), 2}, {QStringLiteral("scenes"), 2}}).ok);
		QVERIFY(run(QStringLiteral("session.set_slot"),
			{{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0},
				{QStringLiteral("type"), QStringLiteral("midi")}, {QStringLiteral("pattern"), 0}}).ok);
		SessionArrangementRecorder::Event ignored;
		while (recorder().pop(ignored)) {}
		recorder().setArmed(true);
	}

	void cleanup()
	{
		recorder().setArmed(false);
		song()->stop();
		setLoop(0, 192, false);
	}

	//! Loop [48, 96): launched at 90, stopped in the next pass. The wrap covers 96 - 48 = 48 ticks.
	void aLaunchSpanningOneLoopWrapLandsAsOneClip()
	{
		setLoop(48, 96, true);
		launchAt(90);
		QVERIFY(renderToWrap() >= 0);
		QVERIFY(renderUntil(60));
		const tick_t stopped = stopHere();
		QVERIFY(stopped < 90);  // the raw stop is below the start: the shape that used to read as empty
		expectOneClip(90, stopped + 48 - 90);
	}

	//! The same launch held over TWO wraps: the distance is two passes of the loop.
	void aLaunchSpanningTwoLoopWrapsLandsWithItsFullLength()
	{
		setLoop(48, 96, true);
		launchAt(90);
		QVERIFY(renderToWrap() >= 0);
		QVERIFY(renderToWrap() >= 0);
		QVERIFY(renderUntil(70));
		const tick_t stopped = stopHere();
		expectOneClip(90, stopped + 2 * 48 - 90);
	}

	//! A launch and stop inside ONE later pass keep their wrapped ticks: no wrap lies between them.
	void aLaunchInsideALaterPassKeepsItsWrappedTicks()
	{
		setLoop(48, 96, true);
		song()->setPlayPos(48, Song::PlayMode::Song);
		song()->playSong();
		QVERIFY(renderToWrap() >= 0);
		QVERIFY(renderUntil(54));
		const tick_t started = position();
		QVERIFY(song()->sessionScheduler().requestLaunch(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));
		renderPeriod();
		QVERIFY(renderUntil(started + 20));
		const tick_t stopped = stopHere();
		expectOneClip(started, stopped - started);
	}

	//! The loop end is extended (96 -> 120) DURING the launch, before the wrap: the wrap covers the NEW
	//! length (120 - 0), not the length the launch started under.
	void aLoopLengthenedDuringALaunchCountsTheNewLengthAtTheWrap()
	{
		setLoop(0, 96, true);
		launchAt(80);
		setLoop(0, 120, true);
		QVERIFY(renderToWrap() >= 0);
		QVERIFY(renderUntil(30));
		const tick_t stopped = stopHere();
		expectOneClip(80, stopped + 120 - 80);
	}

	//! The loop is edited between two wraps of ONE launch: the first wrap covers 96, the second 120.
	void eachWrapCountsTheLengthItActuallyCovered()
	{
		setLoop(0, 96, true);
		launchAt(80);
		QVERIFY(renderToWrap() >= 0);
		setLoop(0, 120, true);
		QVERIFY(renderToWrap() >= 0);
		QVERIFY(renderUntil(30));
		const tick_t stopped = stopHere();
		expectOneClip(80, stopped + 96 + 120 - 80);
	}

	//! The loop is ENABLED only after the launch, with the play head still inside it: the wrap that
	//! follows covers the loop's length.
	void aLoopEnabledDuringALaunchCountsTheWrapItAdds()
	{
		setLoop(0, 96, false);
		launchAt(80);
		QVERIFY(renderUntil(84));
		setLoop(0, 96, true);
		QVERIFY(renderToWrap() >= 0);
		QVERIFY(renderUntil(30));
		const tick_t stopped = stopHere();
		expectOneClip(80, stopped + 96 - 80);
	}

	//! A reset processed in the first period AFTER the wrap: its stop carries the tick the scheduler
	//! last saw (the wrapping period's start, before the wrap), so it must carry that period's loop
	//! distance too - no loop length is added to the clip.
	void aResetAtTheWrapKeepsItsStopConsistentWithItsTick()
	{
		setLoop(0, 96, true);
		launchAt(80);
		const tick_t wrapPeriodStart = renderToWrap();
		QVERIFY(wrapPeriodStart >= 80);
		song()->sessionScheduler().reset();
		renderPeriod();
		expectOneClip(80, wrapPeriodStart - 80);
	}
};

QTEST_MAIN(ControlSessionRecordLandLoopTest)
#include "ControlSessionRecordLandLoopTest.moc"
