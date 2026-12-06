/*
 * TimelineTest.cpp
 *
 * Copyright (c) 2025 Keratin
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
 *
 */


#include <QDomDocument>
#include <QDomElement>
#include <QtTest>
#include <QTemporaryDir>

#include "AudioEngine.h"
#include "Timeline.h"

#include "Engine.h"
#include "Metronome.h"
#include "Song.h"

class TimelineTest : public QObject
{
	Q_OBJECT
public:
	bool positionChangedReceived;
	bool positionJumpedReceived;
	void resetReceived()
	{
		positionChangedReceived = false;
		positionJumpedReceived = false;
	}

private slots:
	void onPositionChanged() { positionChangedReceived = true; }
	void onPositionJumped() { positionJumpedReceived = true; }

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

	void JumpedTests()
	{
		using namespace lmms;

		Timeline timeline = Timeline();
		connect(&timeline, &Timeline::positionChanged, this, &TimelineTest::onPositionChanged);
		connect(&timeline, &Timeline::positionJumped, this, &TimelineTest::onPositionJumped);

		// By default, setting the ticks is treated as a forceful jump
		resetReceived();
		timeline.setTicks(10);
		QCOMPARE(timeline.ticks(), 10);
		QVERIFY(positionChangedReceived);
		QVERIFY(positionJumpedReceived);

		// However, using incrementTicks will not emit positionJumped.
		resetReceived();
		timeline.incrementTicks(10);
		QCOMPARE(timeline.ticks(), 20);
		QVERIFY(positionChangedReceived);
		QVERIFY(!positionJumpedReceived);
	}

	void ElapsedTimeTests()
	{
		using namespace lmms;

		Timeline timeline = Timeline();
		connect(&timeline, &Timeline::positionChanged, this, &TimelineTest::onPositionChanged);
		connect(&timeline, &Timeline::positionJumped, this, &TimelineTest::onPositionJumped);

		// Forecefully setting the ticks to 0 should reset the elapsed time
		timeline.setTicks(0);
		QCOMPARE(timeline.getElapsedSeconds(), 0);

		// Setting the ticks to a nonzero value should reset the elapsed time to that tick's time based on the current tempo
		Engine::getSong()->setTempo(240);
		double secondsPerTick = 60.0f / Engine::getSong()->getTempo() * 4 / DefaultTicksPerBar;
		timeline.setTicks(10);
		double initialElapsedSeconds = timeline.getElapsedSeconds();
		QCOMPARE(static_cast<int>(timeline.getElapsedSeconds() * 1000), static_cast<int>(10 * secondsPerTick * 1000)); // Rouding to milliseconds to prevent double comparison issues

		// Changing the tempo and then non-forcefully incrementing the ticks will increase the elapsed time based on the new tempo
		Engine::getSong()->setTempo(60);
		secondsPerTick = 60.0f / Engine::getSong()->getTempo() * 4 / DefaultTicksPerBar;
		timeline.incrementTicks(5);
		QCOMPARE(static_cast<int>(timeline.getElapsedSeconds() * 1000), static_cast<int>((initialElapsedSeconds + 5 * secondsPerTick) * 1000));

		// Forcefully setting the ticks (such as dragging the playhead with the mouse) will reset the elapsed time based on the global position and current tempo
		Engine::getSong()->setTempo(180);
		secondsPerTick = 60.0f / Engine::getSong()->getTempo() * 4 / DefaultTicksPerBar;
		timeline.setTicks(25);
		QCOMPARE(static_cast<int>(timeline.getElapsedSeconds() * 1000), static_cast<int>(25 * secondsPerTick * 1000));
	}

	// Metronome::processTick divides by beatsPerBar and takes a modulo by ticksPerBar / beatsPerBar. Both come from the
	// song's time-signature model, which clamps every write to 1..32, so neither reaches those operations as zero.
	void MetronomeTickMathTests()
	{
		using namespace lmms;
		Song* const song = Engine::getSong();
		MeterModel& meter = song->getTimeSigModel();

		meter.setNumerator(0);
		QCOMPARE(meter.getNumerator(), 1);
		meter.setNumerator(1000);
		QCOMPARE(meter.getNumerator(), 32);
		meter.setDenominator(0);
		QCOMPARE(meter.getDenominator(), 1);
		meter.setDenominator(1000);
		QCOMPARE(meter.getDenominator(), 32);

		// Every signature the model can hold: ticksPerBeat stays at least one tick and processTick walks the whole bar
		// without trapping. The metronome stays inactive, so no click is built and the audio path is not run here.
		Metronome metronome;
		for (int numerator = 1; numerator <= 32; ++numerator)
		{
			for (int denominator = 1; denominator <= 32; ++denominator)
			{
				meter.setNumerator(numerator);
				meter.setDenominator(denominator);

				const int ticksPerBar = song->ticksPerBar();
				const int beatsPerBar = meter.getNumerator();
				QVERIFY(beatsPerBar >= 1);
				QVERIFY(ticksPerBar >= beatsPerBar);
				QVERIFY(ticksPerBar / beatsPerBar >= 1);

				for (int tick = 0; tick < ticksPerBar; ++tick)
				{
					metronome.processTick(tick, ticksPerBar, beatsPerBar, 0);
				}
			}
		}

		meter.setNumerator(4);
		meter.setDenominator(4);
	}

	// BUGS new-p17-183 (BUG 15): the punch region is PROJECT state, so a project
	// replacement has to leave it empty - and the render thread's published copy
	// (AudioEngine::setPunchWindow) has to follow it, or the recording made in the
	// next project is still gated to the previous one's region. Neither side used
	// to be reset: clearProject() resets the session grid, the tempo map, the groove
	// pool and the chord track, but not this, and the only other writer of the
	// region is the <timeline> reader, which a project without the element never
	// reaches.
	void ProjectResetDropsThePunchRegion()
	{
		using namespace lmms;
		Song* const song = Engine::getSong();
		song->clearProject();
		Timeline& timeline = song->getTimeline(Song::PlayMode::Song);

		timeline.setPunchRange(0, 192);
		timeline.setPunchEnabled(true);
		QVERIFY(timeline.punchArmed());
		// The region must reach the engine's window first, or the reset below
		// would have nothing stale to drop.
		QVERIFY2(Engine::audioEngine()->punchCapturesTick(48),
			"an armed region must publish its window to the engine");

		// The no-template `project.new` path, and loadProject()'s first act.
		song->clearProject();

		QVERIFY2(!timeline.punchArmed(), "a project reset left the punch region armed");
		QCOMPARE(timeline.punchBegin(), tick_t{0});
		QCOMPARE(timeline.punchEnd(), tick_t{0});
		QVERIFY(!timeline.punchCapturesAt(48));
		QVERIFY2(!Engine::audioEngine()->punchCapturesTick(48),
			"the engine still holds the previous project's punch window");

		// The reset drops the region, it does not wedge the publish path: arming
		// again in the new project must still reach the engine.
		timeline.setPunchRange(384, 480);
		timeline.setPunchEnabled(true);
		QVERIFY(Engine::audioEngine()->punchCapturesTick(400));
		QVERIFY(!Engine::audioEngine()->punchCapturesTick(48));
		timeline.clearPunch();
	}

	// The finding's own scenario: punch armed, then a project opened whose file
	// carries no punch data (this build writes no <timeline> section at all with
	// no GUI, so the fixture is a project that never punched).
	void ProjectOpenWithoutPunchDataDropsIt()
	{
		using namespace lmms;
		Song* const song = Engine::getSong();
		song->clearProject();
		const QString path = m_dir.filePath(QStringLiteral("never-punched.mmp"));
		QVERIFY2(!path.isEmpty() && m_dir.isValid(), "no scratch directory for the project fixture");
		QVERIFY(song->saveProjectFile(path));

		Timeline& timeline = song->getTimeline(Song::PlayMode::Song);
		timeline.setPunchRange(0, 96);
		timeline.setPunchEnabled(true);
		QVERIFY(timeline.punchArmed());
		QVERIFY(Engine::audioEngine()->punchCapturesTick(24));

		song->loadProject(path);

		QVERIFY2(!timeline.punchArmed(),
			"opening a project that carries no punch data kept the previous region");
		QVERIFY(!timeline.punchCapturesAt(24));
		QVERIFY2(!Engine::audioEngine()->punchCapturesTick(24),
			"the opened project is still gated to the previous one's punch window");
	}

	// BUGS new-p8-245 (BUG 1): the region is written only when
	// shouldPersistPunch() calls it worth writing, and loadSettings takes one
	// back off through clearPunch(), which asks the same question. That
	// predicate asked `> 0` of each endpoint, but tick_t is signed
	// (include/LmmsTypes.h:35) and Timeline::setPunchRange installs whatever
	// range it is handed, so a region that lies at or before the origin - which
	// a project file carrying punch0pos="-10" produces verbatim - counted as the
	// pristine default: the save dropped it and the reset skipped it, leaving a
	// region that neither round-trips nor can be cleared.
	void NegativePunchRangeIsPersisted()
	{
		using namespace lmms;
		QDomDocument doc;
		Timeline timeline;

		timeline.restoreState(negativePunchTimelineElement(doc));
		QCOMPARE(timeline.punchBegin(), tick_t{-10});
		QCOMPARE(timeline.punchEnd(), tick_t{0});
		QVERIFY(!timeline.punchEnabled());
		QVERIFY2(timeline.shouldPersistPunch(),
			"a region before the origin was treated as the never-punched default");

		QDomElement holder = doc.createElement(QStringLiteral("holder"));
		const QDomElement saved = timeline.saveState(doc, holder);
		QVERIFY2(saved.hasAttribute(QStringLiteral("punch0pos")),
			"the saved <timeline> element dropped a region the timeline still holds");
		QCOMPARE(saved.attribute(QStringLiteral("punch0pos")).toInt(), -10);
		QCOMPARE(saved.attribute(QStringLiteral("punch1pos")).toInt(), 0);
		QCOMPARE(saved.attribute(QStringLiteral("punchstate")).toInt(), 0);

		// A fresh timeline fed what the save wrote is this project's next load.
		QDomElement reload = emptyTimelineElement(doc);
		reload.setAttribute(QStringLiteral("punch0pos"), saved.attribute(QStringLiteral("punch0pos")));
		reload.setAttribute(QStringLiteral("punch1pos"), saved.attribute(QStringLiteral("punch1pos")));
		reload.setAttribute(QStringLiteral("punchstate"), saved.attribute(QStringLiteral("punchstate")));
		Timeline reloaded;
		reloaded.restoreState(reload);
		QCOMPARE(reloaded.punchBegin(), tick_t{-10});
		QCOMPARE(reloaded.punchEnd(), tick_t{0});
		QVERIFY(!reloaded.punchArmed());
	}

	// The other symptom the same predicate caused: loadSettings resets the
	// region BEFORE it reads the punch attributes, so a checkpoint taken before
	// the first punch call - a <timeline> element with no punch attribute at
	// all - is what takes a region back off. clearPunch() early-returned for a
	// region that lies at or before the origin, so the restore kept it.
	void RestoringACheckpointDropsANegativePunchRange()
	{
		using namespace lmms;
		QDomDocument doc;
		Timeline timeline;
		timeline.restoreState(negativePunchTimelineElement(doc));
		QCOMPARE(timeline.punchBegin(), tick_t{-10});

		timeline.restoreState(emptyTimelineElement(doc));

		QCOMPARE(timeline.punchBegin(), tick_t{0});
		QCOMPARE(timeline.punchEnd(), tick_t{0});
		QVERIFY2(!timeline.shouldPersistPunch(),
			"the region survived a restore that carried no punch data");
	}

	// The boundary the fix must not move: a timeline that has never punched
	// writes no punch attribute, which is what keeps such a project's saved
	// bytes identical to what they have always been.
	void PristineTimelineWritesNoPunchAttributes()
	{
		using namespace lmms;
		QDomDocument doc;
		Timeline timeline;
		QDomElement holder = doc.createElement(QStringLiteral("holder"));
		const QDomElement saved = timeline.saveState(doc, holder);
		QVERIFY(!timeline.shouldPersistPunch());
		QVERIFY(!saved.hasAttribute(QStringLiteral("punch0pos")));
		QVERIFY(!saved.hasAttribute(QStringLiteral("punch1pos")));
		QVERIFY(!saved.hasAttribute(QStringLiteral("punchstate")));
	}

private:
	//! The <timeline> element the finding's file carries: punch0pos="-10",
	//! punch1pos="0" and no punchstate at all (an unarmed region writes no flag).
	static QDomElement negativePunchTimelineElement(QDomDocument& doc)
	{
		QDomElement element = doc.createElement(QStringLiteral("timeline"));
		element.setAttribute(QStringLiteral("punch0pos"), -10);
		element.setAttribute(QStringLiteral("punch1pos"), 0);
		return element;
	}

	//! A <timeline> element with no punch attribute: a project that never
	//! punched, and the checkpoint a punch call restores.
	static QDomElement emptyTimelineElement(QDomDocument& doc)
	{
		return doc.createElement(QStringLiteral("timeline"));
	}

	QTemporaryDir m_dir;
};

QTEST_GUILESS_MAIN(TimelineTest)
#include "TimelineTest.moc"
