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
 *  consumed it as an empty span, without a clip. The recorder now stamps
 *  each event with the loop distance travelled up to it, and the pairing
 *  unfolds the stop by the distance between the two events.
 *
 *  The pairing and the clips themselves are proven beside this file, in
 *  tests/src/core/ControlSessionRecordLandTest.cpp - which is over the
 *  fork's file-length ratchet, so its cases cannot grow. This is a separate
 *  binary, registered at the END of LMMS_TESTS in tests/CMakeLists.txt for
 *  the same mechanical reason as the Undo and Playback companions: its
 *  ctest number is three digits, where the LandTest binary's is padded and
 *  invisible to the negative-control harness.
 *
 *  The scheduler is driven by hand, as in ControlSessionRecordLandTest.cpp:
 *  the dummy render thread is stopped, so the injected clock is the only
 *  producer. Each period publishes the wrap count through the pre-existing
 *  MidiTakeCapture::publishPosition seam (the same publication
 *  Song::processNextBuffer makes every period) and sets the song timeline's
 *  loop through its existing setters, so this file compiles and runs
 *  against a product without the fix - where the span cases fail - exactly
 *  as the mechanical negative control needs. No wall clock, no sleeps.
 */

#include <QtTest>

#include <QJsonObject>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "MidiTakeCapture.h"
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

SessionArrangementRecorder& recorder() { return Engine::getSong()->sessionScheduler().arrangementRecorder(); }

//! The song timeline's loop region, through its existing setters.
void setLoop(tick_t begin, tick_t end, bool enabled)
{
	Timeline& timeline = Engine::getSong()->getTimeline(Song::PlayMode::Song);
	timeline.setLoopPoints(TimePos(begin), TimePos(end));
	timeline.setLoopEnabled(enabled);
}

//! One scheduler period at @a positionTicks in loop pass @a wraps, publishing the wrap count
//! first - the publication Song::processNextBuffer makes during the previous period's rendering.
void period(SessionScheduler& scheduler, SessionClockContext& ctx, tick_t positionTicks, std::uint64_t wraps)
{
	MidiTakeCapture::publishPosition(positionTicks, wraps);
	ctx.positionTicks = positionTicks;
	scheduler.processAudio(ctx, 16);
}

SessionClockContext runningClock()
{
	SessionClockContext ctx;
	ctx.ticksPerBar = 192;
	ctx.framesPerTick = 1.0f;
	ctx.transportRunning = true;
	return ctx;
}

} // namespace

class ControlSessionRecordLandLoopTest : public QObject
{
	Q_OBJECT

	Song* m_song = nullptr;
	Track* m_first = nullptr;

private slots:
	void initTestCase()
	{
		Engine::init(true);
		// As in ControlSessionRecordLandTest.cpp: the dummy render thread would
		// reach the same scheduler, so the periods below are its only producer.
		Engine::audioEngine()->audioDev()->stopProcessing();
		ControlRegistry::setReady(true);
		m_song = Engine::getSong();
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! One song track, a 2x2 session grid with a MIDI cell on (0,0), and an armed, empty ring.
	void init()
	{
		m_song->clearProject();
		m_first = Track::create(Track::Type::Instrument, m_song);
		QVERIFY(Track::create(Track::Type::Pattern, m_song) != nullptr);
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
		// Rebaseline the published wrap count: the next case's first period absorbs
		// its own base count, so cases do not depend on execution order.
		MidiTakeCapture::publishPosition(0, 0);
	}

	//! Loop [768, 1536): launched at 1440 in one pass, stopped at 816 in the next.
	//! 96 ticks to the loop end, then 48 into the next pass: one clip, length 144.
	void aLaunchSpanningOneLoopWrapLandsAsOneClip()
	{
		setLoop(768, 1536, true);
		SessionScheduler& scheduler = m_song->sessionScheduler();
		SessionClockContext ctx = runningClock();
		QVERIFY(scheduler.requestLaunch(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));
		period(scheduler, ctx, 1440, 3);
		period(scheduler, ctx, 800, 4);
		QVERIFY(scheduler.requestStop(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));
		period(scheduler, ctx, 816, 4);

		const ControlResult landed = run(QStringLiteral("session.arrangement_record_land"));
		QVERIFY2(landed.ok, qPrintable(landed.errorMessage));
		QCOMPARE(landed.result.value(QStringLiteral("clips")).toInt(), 1);
		QCOMPARE(landed.result.value(QStringLiteral("collapsed")).toInt(), 0);
		QCOMPARE(m_first->getClips().size(), size_t{1});
		QCOMPARE(static_cast<int>(m_first->getClips().front()->startPosition().getTicks()), 1440);
		QCOMPARE(static_cast<int>(m_first->getClips().front()->length().getTicks()), 144);
	}

	//! The same launch held over TWO wraps, stopped at 1010 two passes on:
	//! (1536 - 1440) + 768 + (1010 - 768) = 1106 ticks, in the one clip.
	void aLaunchSpanningTwoLoopWrapsLandsWithItsFullLength()
	{
		setLoop(768, 1536, true);
		SessionScheduler& scheduler = m_song->sessionScheduler();
		SessionClockContext ctx = runningClock();
		QVERIFY(scheduler.requestLaunch(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));
		period(scheduler, ctx, 1440, 3);
		period(scheduler, ctx, 800, 4);
		period(scheduler, ctx, 1000, 5);
		QVERIFY(scheduler.requestStop(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));
		period(scheduler, ctx, 1010, 5);

		const ControlResult landed = run(QStringLiteral("session.arrangement_record_land"));
		QVERIFY2(landed.ok, qPrintable(landed.errorMessage));
		QCOMPARE(landed.result.value(QStringLiteral("clips")).toInt(), 1);
		QCOMPARE(m_first->getClips().size(), size_t{1});
		QCOMPARE(static_cast<int>(m_first->getClips().front()->startPosition().getTicks()), 1440);
		QCOMPARE(static_cast<int>(m_first->getClips().front()->length().getTicks()), 1106);
	}

	//! A launch and stop inside ONE later pass keep their wrapped ticks: the
	//! travelled-distance stamp anchors the pair in the loop, it does not
	//! shift later performances past the loop end.
	void aLaunchInsideALaterPassKeepsItsWrappedTicks()
	{
		setLoop(768, 1536, true);
		SessionScheduler& scheduler = m_song->sessionScheduler();
		SessionClockContext ctx = runningClock();
		QVERIFY(scheduler.requestLaunch(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));
		period(scheduler, ctx, 900, 7);
		QVERIFY(scheduler.requestStop(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));
		period(scheduler, ctx, 1092, 7);

		const ControlResult landed = run(QStringLiteral("session.arrangement_record_land"));
		QVERIFY2(landed.ok, qPrintable(landed.errorMessage));
		QCOMPARE(landed.result.value(QStringLiteral("clips")).toInt(), 1);
		QCOMPARE(m_first->getClips().size(), size_t{1});
		QCOMPARE(static_cast<int>(m_first->getClips().front()->startPosition().getTicks()), 900);
		QCOMPARE(static_cast<int>(m_first->getClips().front()->length().getTicks()), 192);
	}

	//! The loop end is extended (768 -> 960) DURING the launch, before the wrap:
	//! the distance across that wrap is the NEW length, so a stop at 100 after
	//! the wrap makes (960 - 700) + 100 = 360 ticks, not the old length's 168.
	void aLoopLengthenedDuringALaunchCountsTheNewLengthAtTheWrap()
	{
		setLoop(0, 768, true);
		SessionScheduler& scheduler = m_song->sessionScheduler();
		SessionClockContext ctx = runningClock();
		QVERIFY(scheduler.requestLaunch(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));
		period(scheduler, ctx, 700, 3);
		setLoop(0, 960, true);
		QVERIFY(scheduler.requestStop(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));
		period(scheduler, ctx, 100, 4);

		const ControlResult landed = run(QStringLiteral("session.arrangement_record_land"));
		QVERIFY2(landed.ok, qPrintable(landed.errorMessage));
		QCOMPARE(landed.result.value(QStringLiteral("clips")).toInt(), 1);
		QCOMPARE(m_first->getClips().size(), size_t{1});
		QCOMPARE(static_cast<int>(m_first->getClips().front()->startPosition().getTicks()), 700);
		QCOMPARE(static_cast<int>(m_first->getClips().front()->length().getTicks()), 360);
	}

	//! The loop is ENABLED only after the launch: the wrap that follows counts
	//! at the length in effect for it, the same 360 ticks as above.
	void aLoopEnabledDuringALaunchCountsTheWrapItAdds()
	{
		setLoop(0, 960, false);
		SessionScheduler& scheduler = m_song->sessionScheduler();
		SessionClockContext ctx = runningClock();
		QVERIFY(scheduler.requestLaunch(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));
		period(scheduler, ctx, 700, 3);
		setLoop(0, 960, true);
		QVERIFY(scheduler.requestStop(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));
		period(scheduler, ctx, 100, 4);

		const ControlResult landed = run(QStringLiteral("session.arrangement_record_land"));
		QVERIFY2(landed.ok, qPrintable(landed.errorMessage));
		QCOMPARE(landed.result.value(QStringLiteral("clips")).toInt(), 1);
		QCOMPARE(m_first->getClips().size(), size_t{1});
		QCOMPARE(static_cast<int>(m_first->getClips().front()->startPosition().getTicks()), 700);
		QCOMPARE(static_cast<int>(m_first->getClips().front()->length().getTicks()), 360);
	}

	//! A reset processed in the first period AFTER the wrap: its stop carries
	//! the previous period's tick (1500, pre-wrap), so its travelled distance
	//! must be the pre-wrap reading - no spurious loop length. Length 60.
	void aResetAtTheWrapKeepsItsStopConsistentWithItsTick()
	{
		setLoop(768, 1536, true);
		SessionScheduler& scheduler = m_song->sessionScheduler();
		SessionClockContext ctx = runningClock();
		QVERIFY(scheduler.requestLaunch(0, 0, LaunchMode::Trigger, LaunchQuantisation::None));
		period(scheduler, ctx, 1440, 3);
		period(scheduler, ctx, 1500, 3);
		// The wrap happens (published for the next period), then the reset lands.
		MidiTakeCapture::publishPosition(800, 4);
		scheduler.reset();
		ctx.positionTicks = 800;
		scheduler.processAudio(ctx, 16);

		const ControlResult landed = run(QStringLiteral("session.arrangement_record_land"));
		QVERIFY2(landed.ok, qPrintable(landed.errorMessage));
		QCOMPARE(landed.result.value(QStringLiteral("clips")).toInt(), 1);
		QCOMPARE(m_first->getClips().size(), size_t{1});
		QCOMPARE(static_cast<int>(m_first->getClips().front()->startPosition().getTicks()), 1440);
		QCOMPARE(static_cast<int>(m_first->getClips().front()->length().getTicks()), 60);
	}
};

QTEST_MAIN(ControlSessionRecordLandLoopTest)
#include "ControlSessionRecordLandLoopTest.moc"
