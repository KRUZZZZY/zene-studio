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
#include "ControlRegistry.h"
#include "Timeline.h"

#include "Engine.h"
#include "Metronome.h"
#include "Song.h"
#include "TempoMap.h"

namespace
{

using namespace lmms;

//! A tempo-only map event at \a tick (\a tempo), with no metre half.
TempoMapEvent tempoEvent(tick_t tick, int tempo)
{
	TempoMapEvent event;
	event.tick = tick;
	event.hasTempo = true;
	event.tempo = tempo;
	return event;
}

//! The elapsed seconds a timeline computes from ONE global frame/tick rate - the
//! arithmetic every project without an active tempo map still gets.
double singleRateSeconds(tick_t ticks)
{
	return ticks * Engine::framesPerTick() / Engine::audioEngine()->outputSampleRate();
}

//! An ACTIVE map: \a before bpm from tick 0, \a after bpm from \a changeTick on.
void installTempoChangeMap(Song* song, tick_t changeTick, int before, int after)
{
	song->tempoMap().edit([changeTick, before, after](TempoMap& map)
	{
		map.clear();
		map.addEvent(tempoEvent(0, before));
		map.addEvent(tempoEvent(changeTick, after));
		map.setActive(true);
		return true;
	});
}

//! "got X s, expected Y s" with both numbers at full precision.
QString secondsMismatch(const char* what, double actual, double expected)
{
	return QStringLiteral("%1: got %2 s, expected %3 s")
		.arg(QString::fromLatin1(what), QString::number(actual, 'g', 17),
			QString::number(expected, 'g', 17));
}

//! The publisher the pin probe below publishes through (TempoMapPublisher::setPinProbeForTest).
TempoMapPublisher* s_probePublisher = nullptr;

//! The pin probe: publishes an UNCHANGED map, so the live slot flips between a reader's
//! pin and its re-check and every attempt of withRealtimeMap() loses.
void publishUnchangedMap()
{
	s_probePublisher->edit([](TempoMap&) { return true; });
}

} // namespace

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

	// new-p9-476 (Luna BUG 8): setTicks() computed the elapsed time from ONE
	// frames-per-tick rate over the whole song, so a seek past a tempo-map change
	// reported a play time that integrated nothing: 48 s where the map's own
	// conversion says 32 s. It must come from the map's tick-to-seconds conversion.
	void SeekElapsedSecondsFollowTheTempoMap()
	{
		using namespace lmms;
		Song* const song = Engine::getSong();
		song->clearProject();
		song->setTempo(120);
		// 240 bpm from tick 0, 120 bpm from bar 16 (tick 3072).
		installTempoChangeMap(song, 3072, 240, 120);
		QVERIFY(song->tempoMap().map().active());

		Timeline timeline;

		// Inside the first segment: 1536 ticks at 240 bpm are 8 s (one rate says 16 s).
		timeline.setTicks(1536);
		const double insideFirstSegment = timeline.getElapsedSeconds();
		QVERIFY2(insideFirstSegment == 8.0,
			qPrintable(secondsMismatch("a seek inside the first segment", insideFirstSegment, 8.0)));
		QVERIFY2(singleRateSeconds(1536) != insideFirstSegment,
			"one rate over the whole song already says 8 s here, so the case proves nothing");

		// Past the change: 3072 ticks at 240 bpm (16 s) + 1536 ticks at 120 bpm (16 s).
		timeline.setTicks(4608);
		const double pastTheChange = timeline.getElapsedSeconds();
		QVERIFY2(pastTheChange == song->secondsAtTick(4608),
			qPrintable(secondsMismatch("a seek past the change", pastTheChange, song->secondsAtTick(4608))));
		QVERIFY2(pastTheChange == 32.0,
			qPrintable(secondsMismatch("a seek past the change", pastTheChange, 32.0)));
		QVERIFY2(singleRateSeconds(4608) != pastTheChange,
			"one rate over the whole song already says 32 s here, so the case proves nothing");

		song->tempoMap().edit([](TempoMap& map) { map.clear(); return true; });
	}

	// No collateral damage: a project with no map keeps the single global rate
	// bit for bit, and an authored but SWITCHED OFF map is the pre-map engine
	// (TempoMap's own out-of-range rule).
	void SeekElapsedSecondsWithoutAnActiveMapAreUnchanged()
	{
		using namespace lmms;
		Song* const song = Engine::getSong();
		song->clearProject();
		song->setTempo(120);

		Timeline timeline;
		timeline.setTicks(4608);
		const double withoutAMap = timeline.getElapsedSeconds();
		QVERIFY2(withoutAMap == singleRateSeconds(4608),
			qPrintable(secondsMismatch("a seek with no map", withoutAMap, singleRateSeconds(4608))));

		installTempoChangeMap(song, 3072, 240, 120);
		song->tempoMap().edit([](TempoMap& map) { map.setActive(false); return true; });
		QCOMPARE(song->tempoMap().map().size(), 2);
		QVERIFY(!song->tempoMap().map().active());

		timeline.setTicks(4608);
		const double inactiveMap = timeline.getElapsedSeconds();
		QVERIFY2(inactiveMap == singleRateSeconds(4608),
			qPrintable(secondsMismatch("a seek with an inactive map", inactiveMap, singleRateSeconds(4608))));

		song->tempoMap().edit([](TempoMap& map) { map.clear(); return true; });
	}

	// The reconfiguration path: a seek reads the map as it is NOW, and dropping the
	// map hands the single-rate arithmetic back.
	void SeekElapsedSecondsFollowAMapEdit()
	{
		using namespace lmms;
		Song* const song = Engine::getSong();
		song->clearProject();
		song->setTempo(120);
		installTempoChangeMap(song, 3072, 240, 120);

		Timeline timeline;
		timeline.setTicks(4608);
		const double authored = timeline.getElapsedSeconds();
		QVERIFY2(authored == 32.0, qPrintable(secondsMismatch("the authored map", authored, 32.0)));

		// Retime the first segment to 60 bpm: 3072 ticks at 60 bpm are 64 s, plus 16 s.
		song->tempoMap().edit([](TempoMap& map) { return map.addEvent(tempoEvent(0, 60)); });
		timeline.setTicks(4608);
		const double retimed = timeline.getElapsedSeconds();
		QVERIFY2(retimed == 80.0, qPrintable(secondsMismatch("a seek after the map was retimed", retimed, 80.0)));

		song->tempoMap().edit([](TempoMap& map) { map.clear(); return true; });
		timeline.setTicks(4608);
		const double cleared = timeline.getElapsedSeconds();
		QVERIFY2(cleared == singleRateSeconds(4608),
			qPrintable(secondsMismatch("a seek after the map was cleared", cleared, singleRateSeconds(4608))));
	}

	// new-p9-476 round 2: an ADVANCE has to integrate the map too. Song::process moves
	// the play head by one block's ticks at the rate it chose at the top of the block
	// (src/core/Song.cpp:505 then :600), so a tempo change crossed INSIDE one advance was
	// applied at the old rate and left the elapsed time off the map.
	void AdvanceElapsedSecondsCrossATempoChange()
	{
		using namespace lmms;
		Song* const song = Engine::getSong();
		song->clearProject();
		song->setTempo(120);
		// 120 bpm from tick 0 and 240 bpm from tick 1536: one advance of 200 ticks from
		// tick 1400 crosses the change.
		installTempoChangeMap(song, 1536, 120, 240);

		Timeline timeline;
		timeline.setTicks(1400);
		const double before = timeline.getElapsedSeconds();
		QVERIFY2(before == song->secondsAtTick(1400),
			qPrintable(secondsMismatch("the seek that starts the advance", before, song->secondsAtTick(1400))));

		timeline.incrementTicks(200);
		QCOMPARE(timeline.ticks(), tick_t{1600});
		const double crossed = timeline.getElapsedSeconds();
		QVERIFY2(crossed == song->secondsAtTick(1600),
			qPrintable(secondsMismatch("the advance that crossed the change", crossed, song->secondsAtTick(1600))));
		QVERIFY2(singleRateSeconds(1600) != crossed,
			"one rate already says the map's value here, so the crossing proves nothing");

		// The accumulation stays on the map across further advances (one per block).
		timeline.incrementTicks(100);
		timeline.incrementTicks(100);
		const double later = timeline.getElapsedSeconds();
		QVERIFY2(later == song->secondsAtTick(timeline.ticks()),
			qPrintable(secondsMismatch("an advance after the crossing", later, song->secondsAtTick(timeline.ticks()))));

		song->tempoMap().edit([](TempoMap& map) { map.clear(); return true; });
	}

	// new-p9-476 round 2: the bounded pin (include/TempoMap.h:355) can lose all three
	// attempts to a publication. The elapsed time must stay the MAP's - one bounded copy of
	// the published map answers instead - and never fall back to the single global rate,
	// which here is 48 s where the map says 32 s.
	void SeekElapsedSecondsSurviveAnExhaustedPin()
	{
		using namespace lmms;
		Song* const song = Engine::getSong();
		song->clearProject();
		song->setTempo(120);
		installTempoChangeMap(song, 3072, 240, 120);

		TempoMapPublisher& publisher = song->tempoMap();
		Timeline timeline;
		s_probePublisher = &publisher;
		publisher.setPinProbeForTest(&publishUnchangedMap);
		// Everything measured happens inside this window, so the probe is removed before
		// the first assertion can return - a failing case must not leak it into the suite.
		bool bodyRan = false;
		const bool pinned = publisher.withRealtimeMap([&](const TempoMap&) { bodyRan = true; });
		timeline.setTicks(4608);
		const double seeked = timeline.getElapsedSeconds();
		timeline.setTicks(0);
		timeline.incrementTicks(4608);
		const double advanced = timeline.getElapsedSeconds();
		publisher.setPinProbeForTest(nullptr);
		s_probePublisher = nullptr;

		QVERIFY2(!pinned, "the pin probe did not exhaust withRealtimeMap()");
		QVERIFY(!bodyRan);
		QVERIFY2(seeked == 32.0, qPrintable(secondsMismatch("a seek with every pin attempt lost", seeked, 32.0)));
		QVERIFY2(seeked == song->secondsAtTick(4608),
			qPrintable(secondsMismatch("a seek with every pin attempt lost", seeked, song->secondsAtTick(4608))));
		QVERIFY2(advanced == 32.0,
			qPrintable(secondsMismatch("an advance with every pin attempt lost", advanced, 32.0)));
		QVERIFY2(singleRateSeconds(4608) != seeked,
			"one rate already says the map's value here, so the case proves nothing");

		song->tempoMap().edit([](TempoMap& map) { map.clear(); return true; });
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

	// ---- the clear's recorded inverse (round 2 of BUGS new-p8-245) ---------
	// An A16 transaction has to be able to put back what it removed. The clear
	// recorded `transport.punch_clear` - the op it had just performed - for any
	// prior range whose end was not past zero, and the cleared timeline refuses
	// that call ("there is no punch region to clear"), so the record restored
	// nothing. The family's only writer, `transport.punch_set`, refuses a start
	// before the origin as well (parsePunchRange), so the loaded [-10, 0) can
	// only be put back by the Timeline checkpoint the journal holds - the op
	// `control.undo` names. These four slots drive the real command surface:
	// clear through the registry, read the record it left, then APPLY the op and
	// args the record names and check the state they leave.

	//! The finding's own range: loaded from a file, cleared, and the recorded
	//! inverse must restore the exact range and arm flag.
	void ClearingALoadedNegativePunchRangeRecordsAnInverseThatRestoresIt()
	{
		using namespace lmms;
		Song* const song = Engine::getSong();
		song->clearProject();
		Timeline& timeline = song->getTimeline(Song::PlayMode::Song);
		QDomDocument doc;
		timeline.restoreState(negativePunchTimelineElement(doc));
		QCOMPARE(timeline.punchBegin(), tick_t{-10});

		ControlRegistry* const registry = commandsReady();
		const ControlResult cleared =
			registry->invoke(QStringLiteral("transport.punch_clear"), QJsonObject{});
		QVERIFY2(cleared.ok, qPrintable(cleared.errorMessage));
		QCOMPARE(timeline.punchBegin(), tick_t{0});
		QCOMPARE(timeline.punchEnd(), tick_t{0});

		const ControlRegistry::Transaction* const record = registry->lastTransaction();
		QVERIFY2(record != nullptr, "the clear recorded no transaction");
		QCOMPARE(record->command, QStringLiteral("transport.punch_clear"));
		QVERIFY(record->reversible);
		const QJsonObject inverse = record->inverse;
		const QString inverseOp = inverse.value(QStringLiteral("op")).toString();
		QVERIFY2(inverseOp != QStringLiteral("transport.punch_clear"),
			"the clear recorded itself as its own inverse, which the cleared timeline refuses");

		// What a reader does with the record: the op it names, with its args.
		const ControlResult replayed = registry->invoke(inverseOp,
			inverse.value(QStringLiteral("args")).toObject());
		QVERIFY2(replayed.ok, qPrintable(replayed.errorMessage));
		QCOMPARE(timeline.punchBegin(), tick_t{-10});
		QCOMPARE(timeline.punchEnd(), tick_t{0});
		QVERIFY2(!timeline.punchEnabled(),
			"the recorded inverse restored the range but not the arm flag");
	}

	//! The second state `transport.punch_set` cannot express: an armed region of
	//! no ticks (a file carrying punchstate="1" with a zero range). Its clear has
	//! to restore the ARM FLAG too, which punch_clear cannot do either.
	void ClearingAnEmptyArmedRegionRestoresTheArmFlag()
	{
		using namespace lmms;
		Song* const song = Engine::getSong();
		song->clearProject();
		Timeline& timeline = song->getTimeline(Song::PlayMode::Song);
		timeline.setPunchRange(0, 0);
		timeline.setPunchEnabled(true);
		QVERIFY2(timeline.shouldPersistPunch(), "an armed region of no ticks is project state");

		ControlRegistry* const registry = commandsReady();
		QVERIFY2(registry->invoke(QStringLiteral("transport.punch_clear"), QJsonObject{}).ok,
			"punch_clear refused an armed region of no ticks");
		QVERIFY(!timeline.punchEnabled());

		const ControlRegistry::Transaction* const record = registry->lastTransaction();
		QVERIFY(record != nullptr);
		const QJsonObject inverse = record->inverse;
		const QString inverseOp = inverse.value(QStringLiteral("op")).toString();
		const ControlResult replayed = registry->invoke(inverseOp,
			inverse.value(QStringLiteral("args")).toObject());
		QVERIFY2(replayed.ok, qPrintable(replayed.errorMessage));
		QVERIFY2(timeline.punchEnabled(), "the cleared arm flag was not put back");
		QCOMPARE(timeline.punchBegin(), tick_t{0});
		QCOMPARE(timeline.punchEnd(), tick_t{0});
	}

	//! The ordinary case is unchanged: a region punch_set can express keeps its
	//! exact `transport.punch_set` inverse, with the range and the arm flag.
	void ClearingAnExpressiblePunchRangeRecordsPunchSetAsItsInverse()
	{
		using namespace lmms;
		Song* const song = Engine::getSong();
		song->clearProject();
		Timeline& timeline = song->getTimeline(Song::PlayMode::Song);
		ControlRegistry* const registry = commandsReady();
		QVERIFY2(registry->invoke(QStringLiteral("transport.punch_set"),
			{{QStringLiteral("start"), 96}, {QStringLiteral("end"), 192},
				{QStringLiteral("enabled"), true}}).ok,
			"punch_set refused the fixture range");
		QVERIFY2(registry->invoke(QStringLiteral("transport.punch_clear"), QJsonObject{}).ok,
			"punch_clear refused a region it had just been given");

		const ControlRegistry::Transaction* const record = registry->lastTransaction();
		QVERIFY(record != nullptr);
		const QJsonObject inverse = record->inverse;
		QCOMPARE(inverse.value(QStringLiteral("op")).toString(), QStringLiteral("transport.punch_set"));
		const QJsonObject args = inverse.value(QStringLiteral("args")).toObject();
		QCOMPARE(args.value(QStringLiteral("start")).toInt(), 96);
		QCOMPARE(args.value(QStringLiteral("end")).toInt(), 192);
		QCOMPARE(args.value(QStringLiteral("enabled")).toBool(), true);

		QVERIFY2(registry->invoke(QStringLiteral("transport.punch_set"), args).ok,
			"the recorded punch_set inverse did not apply");
		QCOMPARE(timeline.punchBegin(), tick_t{96});
		QCOMPARE(timeline.punchEnd(), tick_t{192});
		QVERIFY(timeline.punchArmed());
	}

	//! And the FIRST punch call still records `transport.punch_clear`: there was
	//! no region, and punch_set cannot express "none".
	void TheFirstPunchCallStillRecordsPunchClear()
	{
		using namespace lmms;
		Song* const song = Engine::getSong();
		song->clearProject();
		Timeline& timeline = song->getTimeline(Song::PlayMode::Song);
		ControlRegistry* const registry = commandsReady();
		QVERIFY2(registry->invoke(QStringLiteral("transport.punch_set"),
			{{QStringLiteral("start"), 0}, {QStringLiteral("end"), 192},
				{QStringLiteral("enabled"), true}}).ok,
			"punch_set refused the fixture range");

		const ControlRegistry::Transaction* const record = registry->lastTransaction();
		QVERIFY(record != nullptr);
		QCOMPARE(record->inverse.value(QStringLiteral("op")).toString(),
			QStringLiteral("transport.punch_clear"));
		QVERIFY2(registry->invoke(QStringLiteral("transport.punch_clear"), QJsonObject{}).ok,
			"the recorded punch_clear inverse did not apply");
		QCOMPARE(timeline.punchBegin(), tick_t{0});
		QCOMPARE(timeline.punchEnd(), tick_t{0});
		QVERIFY(!timeline.punchEnabled());
	}

private:
	//! The command registry with the readiness the application gives it once
	//! startup finished; a headless test never builds MainWindow, which sets it.
	static lmms::ControlRegistry* commandsReady()
	{
		lmms::ControlRegistry::setReady(true);
		return lmms::ControlRegistry::instance();
	}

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
