/*
 * TempoMapTest.cpp - the tempo map: its shape, its arithmetic, its effect on the
 *                    transport, and the byte-identity of the empty-map path.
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

// The claims, each measured rather than argued (docs/TEMPO-MAP.md):
//
//  1. A map changes the tempo at the RIGHT TICK: on and after an event the
//     event's value, before the first event the GLOBAL value, and the tempo and
//     the metre are independent step functions over the one event list.
//  2. The ticks <-> time conversion is EXACT at and around every event:
//     `secondsAtTick` is continuous at an event (the time already elapsed when
//     the event is reached cannot depend on the tempo chosen AT it), the rate
//     changes immediately after it, and `tickAtSeconds` inverts it exactly on
//     the tick grid.
//  3. The EMPTY (and the INACTIVE) map is the pre-change arithmetic VERBATIM,
//     bit for bit, against the engine's own expression.
//  4. The map reaches the TIMING PATH: with it active the transport really
//     retimes - `Engine::framesPerTick()`, which every tick/frame conversion in
//     this engine reads, is the map's own answer - and with it off nothing at
//     all changes.
//
// Claim 5 - a project with NO map loads and re-saves BYTE-IDENTICALLY, and a map
// round-trips through the project file - is the other half of the proof and
// lives in tests/src/core/TempoMapPersistenceTest.cpp, so both files stay inside
// the 500-line new-file cap.

#include <QtTest>

#include <QDomDocument>

#include <array>
#include <atomic>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <future>
#include <limits>
#include <memory>
#include <mutex>
#include <thread>

#include "PortableSync.h"

#include "AudioEngine.h"
#include "Engine.h"
#include "MusicalTime.h"
#include "Song.h"
#include "TempoMap.h"
#include "TimePos.h"

using namespace lmms;

namespace lmms
{
void setTempoMapMemoBoundaryHookForTest(void (*hook)(Song*)) noexcept;
}

namespace
{

constexpr int kMappedTempo = 90;
constexpr int kSecondTempo = 180;

//! The engine's own pre-change expression, transcribed from
//! Engine::updateFramesPerTick() so the "verbatim" claim has something to be
//! compared against that is not the code under test's own helper.
float legacyFramesPerTick(sample_rate_t sampleRate, int bpm)
{
	return sampleRate * 60.0f * 4 / DefaultTicksPerBar / bpm;
}

sample_rate_t engineSampleRate()
{
	return Engine::audioEngine()->outputSampleRate();
}

float s_tempoMapBoundaryFramesPerTick = 0.0f;

void processAtTempoMapBoundary(Song* song)
{
	song->processNextBuffer();
	s_tempoMapBoundaryFramesPerTick = Engine::framesPerTick();
}

//! The global tempo model's value, READ from the live song rather than assumed:
//! it is the map's out-of-range answer, and every comparison against it has to
//! be against the engine's own state.
int kGlobalTempo()
{
	return static_cast<int>(Engine::getSong()->getTempo());
}


//! The three-event map every test below works from: a tempo at tick 0, a metre
//! at 384, a tempo at 768 - so events that carry only one half sit between
//! events that carry the other, and the two step functions have to be skips.
TempoMap threeEventMap()
{
	TempoMap map;
	TempoMapEvent first;
	first.tick = 0;
	first.hasTempo = true;
	first.tempo = kMappedTempo;
	TempoMapEvent middle;
	middle.tick = 384;
	middle.hasTimeSignature = true;
	middle.numerator = 3;
	middle.denominator = 4;
	TempoMapEvent last;
	last.tick = 768;
	last.hasTempo = true;
	last.tempo = kSecondTempo;
	const bool built = map.addEvent(first) && map.addEvent(middle) && map.addEvent(last);
	Q_ASSERT(built);
	(void)built;
	map.setActive(true);
	return map;
}

/*! Play \a blocks audio periods and answer the ticks the play head moved.
 *
 *  The map's effect on the timing path IS the frame/tick rate the transport
 *  advances at, so this measures the behaviour rather than a proxy for it. The
 *  engine scalar is reset to the engine's own expression first, so each run
 *  starts from a known state instead of from the previous run's.
 */
tick_t advancePlayhead(Song* song, int blocks)
{
	Engine::updateFramesPerTick();
	song->stop();
	song->setPlayPos(0);
	song->playSong();
	for (int i = 0; i < blocks; ++i) { song->processNextBuffer(); }
	const tick_t advanced = song->getPlayPos().getTicks();
	song->stop();
	return advanced;
}


//! What the publisher's reader-side test seam reports back: how many copy
//!  attempts a reader made, and whether it is out of snapshot() yet. The seam
//!  is a plain function pointer (the publisher's realtime rule), so the state
//!  it reports into has to live here.
struct SnapshotProbeState
{
	std::mutex mutex;
	std::condition_variable changed;
	int attempts = 0;
	bool returned = false;
};
SnapshotProbeState* s_snapshotProbeState = nullptr;

//! The reader-side probe: one call per copy attempt of snapshot().
void countSnapshotAttempt()
{
	const std::lock_guard<std::mutex> lock(s_snapshotProbeState->mutex);
	++s_snapshotProbeState->attempts;
	s_snapshotProbeState->changed.notify_all();
}


} // namespace


class TempoMapTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase()
	{
		Engine::init(true);
		// The dummy device thread would otherwise drive processNextBuffer()
		// behind this test's back; the transport is driven synchronously here.
		Engine::audioEngine()->audioDev()->stopProcessing();
	}

	void cleanupTestCase()
	{
		Engine::getSong()->stop();
		Engine::destroy();
	}

	//! A render period can start as soon as setTempo() releases the model guard.
	//! Force that exact boundary: the global scalar has been updated, so the map
	//! memo must already be invalidated before the follower runs.
	void globalTempoChangeInvalidatesMemoBeforeRenderResumes()
	{
		Song* song = Engine::getSong();
		struct RestoreSongState
		{
			Song* song;
			int tempo;
			~RestoreSongState()
			{
				setTempoMapMemoBoundaryHookForTest(nullptr);
				song->stop();
				song->tempoMap().edit([](TempoMap& map) { map.clear(); return true; });
				song->setTempo(tempo);
			}
		} restore{song, song->getTempo()};
		song->stop();
		const int originalTempo = restore.tempo;
		const int mappedTempo = originalTempo == MaxTempo ? originalTempo - 1 : originalTempo + 1;
		const int changedGlobalTempo = originalTempo == MinTempo ? MaxTempo : MinTempo;
		const sample_rate_t rate = engineSampleRate();

		QVERIFY(song->tempoMap().edit([](TempoMap& map) { map.clear(); return true; }));
		TempoMapEvent event;
		event.tick = 0;
		event.hasTempo = true;
		event.tempo = mappedTempo;
		QVERIFY(song->tempoMap().edit([&event](TempoMap& map) { return map.addEvent(event); }));
		QVERIFY(song->tempoMap().edit([](TempoMap& map) { map.setActive(true); return true; }));

		song->playSong();
		song->processNextBuffer();
		QCOMPARE(Engine::framesPerTick(), legacyFramesPerTick(rate, mappedTempo));

		s_tempoMapBoundaryFramesPerTick = 0.0f;
		setTempoMapMemoBoundaryHookForTest(&processAtTempoMapBoundary);
		song->setTempo(changedGlobalTempo);
		setTempoMapMemoBoundaryHookForTest(nullptr);
		QCOMPARE(s_tempoMapBoundaryFramesPerTick, legacyFramesPerTick(rate, mappedTempo));

	}

	//! (1) The tempo at a tick is the last event at or before it, and the GLOBAL
	//! value before the first one - per property, so the metre event between the
	//! two tempo events does not disturb the tempo, and the reverse also holds.
	void theTempoChangesAtTheRightTick()
	{
		const TempoMap map = threeEventMap();
		QCOMPARE(map.tempoAtTick(0, kGlobalTempo()), kMappedTempo);
		QCOMPARE(map.tempoAtTick(383, kGlobalTempo()), kMappedTempo);
		QCOMPARE(map.tempoAtTick(384, kGlobalTempo()), kMappedTempo);
		QCOMPARE(map.tempoAtTick(767, kGlobalTempo()), kMappedTempo);
		QCOMPARE(map.tempoAtTick(768, kGlobalTempo()), kSecondTempo);
		// Past the last event the last event holds: 100 bars later it is still 180.
		QCOMPARE(map.tempoAtTick(100 * DefaultTicksPerBar, kGlobalTempo()), kSecondTempo);

		const TempoMapTimeSignature global{ 4, 4 };
		QCOMPARE(map.timeSignatureAtTick(0, global), global);
		QCOMPARE(map.timeSignatureAtTick(383, global), global);
		const TempoMapTimeSignature threeFour{ 3, 4 };
		QCOMPARE(map.timeSignatureAtTick(384, global), threeFour);
		QCOMPARE(map.timeSignatureAtTick(768, global), threeFour);
		QCOMPARE(map.timeSignatureAtTick(100000, global), threeFour);

		// BEFORE the first event the GLOBAL value is in force, which is what
		// stops an event at bar 16 from retiming bars 1-15.
		TempoMap late;
		TempoMapEvent event;
		event.tick = 4 * DefaultTicksPerBar;
		event.hasTempo = true;
		event.tempo = 200;
		QVERIFY(late.addEvent(event));
		late.setActive(true);
		QCOMPARE(late.tempoAtTick(0, kGlobalTempo()), kGlobalTempo());
		QCOMPARE(late.tempoAtTick(4 * DefaultTicksPerBar - 1, kGlobalTempo()), kGlobalTempo());
		QCOMPARE(late.tempoAtTick(4 * DefaultTicksPerBar, kGlobalTempo()), 200);
	}

	//! (1b) An INACTIVE map is never consulted, whatever it holds; the same map
	//! switched on is. This is what makes "the map is off" and "there is no map"
	//! the same state for every reader.
	void anInactiveMapAnswersTheGlobalValueEverywhere()
	{
		TempoMap map = threeEventMap();
		QCOMPARE(map.tempoAtTick(768, kGlobalTempo()), kSecondTempo);
		map.setActive(false);
		for (const tick_t tick : { 0, 383, 384, 768, 100000 })
		{
			QCOMPARE(map.tempoAtTick(tick, kGlobalTempo()), kGlobalTempo());
		}
		const TempoMapTimeSignature global{ 4, 4 };
		QCOMPARE(map.timeSignatureAtTick(768, global), global);
		// The events survive the switch: they are still project state.
		QCOMPARE(map.size(), 3);
		QVERIFY(map.shouldPersist());
	}

	//! (3) THE BYTE-IDENTITY PATH, arithmetic half: an empty or inactive map
	//! evaluates the engine's own expressions, bit for bit.
	void theEmptyMapIsThePreChangeArithmeticVerbatim()
	{
		const TempoMap empty;
		TempoMap inactive;
		QVERIFY(inactive.set(threeEventMap().all()));
		QVERIFY(!inactive.active());
		QCOMPARE(inactive.size(), 3);

		const sample_rate_t rate = engineSampleRate();
		for (const tick_t tick : { 0, 1, 191, 192, 767, 768, 100000 })
		{
			for (const int bpm : { static_cast<int>(MinTempo), 100, 140, static_cast<int>(MaxTempo) })
			{
				// framesPerTickAtTick: the engine's expression, verbatim.
				const float expected = legacyFramesPerTick(rate, bpm);
				QVERIFY2(empty.framesPerTickAtTick(tick, rate, bpm) == expected,
					qPrintable(QStringLiteral("the empty map's frames-per-tick at %1 is not the "
						"engine's own expression").arg(tick)));
				QVERIFY2(inactive.framesPerTickAtTick(tick, rate, bpm) == expected,
					qPrintable(QStringLiteral("an INACTIVE map changed the frames-per-tick at %1")
						.arg(tick)));

				// secondsAtTick: TimePos's own conversion, verbatim.
				const double seconds =
					TimePos::ticksToMilliseconds(tick, static_cast<bpm_t>(bpm)) / 1000.0;
				QVERIFY2(empty.secondsAtTick(tick, bpm) == seconds,
					qPrintable(QStringLiteral("the empty map's ticks-to-seconds at %1 is not "
						"TimePos's conversion").arg(tick)));
				QVERIFY2(inactive.secondsAtTick(tick, bpm) == seconds,
					qPrintable(QStringLiteral("an INACTIVE map changed ticks-to-seconds at %1")
						.arg(tick)));
			}
		}
		// The same object answers differently with the map on, so the equality
		// above is a property of the OFF state and not a vacuous one.
		inactive.setActive(true);
		QCOMPARE(inactive.tempoAtTick(768, kGlobalTempo()), kSecondTempo);
		QVERIFY(inactive.secondsAtTick(768, kGlobalTempo())
			!= TimePos::ticksToMilliseconds(768, static_cast<bpm_t>(kGlobalTempo())) / 1000.0);
	}

	//! (2) The conversion is exact AT and AROUND each event: continuous at it,
	//! a different rate immediately after it, and exactly invertible.
	void theTickToTimeConversionIsExactAtEveryEvent()
	{
		const TempoMap map = threeEventMap();
		const double perTickAfterFirst = 1.25 / kMappedTempo;
		const double perTickAfterLast = 1.25 / kSecondTempo;

		// CONTINUITY at the events: the time already elapsed when tick T is
		// reached cannot depend on the tempo chosen AT T.
		QCOMPARE(map.secondsAtTick(0, kGlobalTempo()), 0.0);
		QCOMPARE(map.secondsAtTick(767, kGlobalTempo()), 767 * perTickAfterFirst);
		QCOMPARE(map.secondsAtTick(768, kGlobalTempo()), 768 * perTickAfterFirst);
		QCOMPARE(map.secondsAtTick(769, kGlobalTempo()),
			768 * perTickAfterFirst + perTickAfterLast);

		// ...and the RATE changes immediately after the event, which is what
		// makes this a tempo change and not a rounding difference.
		const double beforeStep =
			map.secondsAtTick(768, kGlobalTempo()) - map.secondsAtTick(767, kGlobalTempo());
		const double afterStep =
			map.secondsAtTick(769, kGlobalTempo()) - map.secondsAtTick(768, kGlobalTempo());
		QVERIFY2(std::fabs(beforeStep - perTickAfterFirst) < 1e-12,
			"the step before the event is not the old tempo");
		QVERIFY2(std::fabs(afterStep - perTickAfterLast) < 1e-12,
			"the step after the event is not the new tempo");

		// EXACTNESS of the inverse on the tick grid, at and around every event.
		const sample_rate_t rate = engineSampleRate();
		for (const tick_t tick : { 0, 1, 191, 383, 384, 385, 767, 768, 769, 1000, 100000 })
		{
			const double seconds = map.secondsAtTick(tick, kGlobalTempo());
			QCOMPARE(map.tickAtSeconds(seconds, kGlobalTempo()), tick);
			if (tick > 0)
			{
				// The largest tick whose elapsed time is still <= the last
				// instant before `tick` is the one before it - the property the
				// inverse is defined by, checked from both sides of each event.
				QCOMPARE(map.tickAtSeconds(seconds - 1e-9, kGlobalTempo()), tick - 1);
			}
			QCOMPARE(map.tickAtSeconds(map.secondsAtTick(tick + 1, kGlobalTempo()), kGlobalTempo()),
				tick + 1);

			// Frames: the same conversion scaled by the sample rate, and the
			// frame -> tick inverse lands on the tick it came from. The frame
			// count is rounded UP because a fractional frame is not addressable
			// (one tick is 55+ frames at any tempo this engine allows, so a whole
			// frame can never reach the next tick).
			const double frames = map.framesAtTick(tick, rate, kGlobalTempo());
			QCOMPARE(frames, seconds * static_cast<double>(rate));
			QCOMPARE(map.tickAtFrame(static_cast<f_cnt_t>(std::ceil(frames)), rate, kGlobalTempo()),
				tick);
		}
	}

	//! BUG 5409: a non-finite or past-the-end duration reached the inverse's
	//! `static_cast<tick_t>` and its `estimate + 1`, and both are undefined
	//! outside the tick type's range. A duration that is not a number is refused
	//! (0, the answer the non-positive branch gives) and one past the last tick
	//! saturates to it, so every answer is a tick and no arithmetic leaves the
	//! range on the way there.
	void aNonFiniteOrHugeDurationCannotOverflowTheInverse()
	{
		const tick_t lastTick = std::numeric_limits<tick_t>::max();
		const TempoMap map = threeEventMap();
		const TempoMap empty;

		// NON-FINITE: no tick's elapsed time compares <= NaN, and no tick is an
		// infinite distance away, so this is the same refusal a negative duration
		// gets - which itself must not change.
		QCOMPARE(map.tickAtSeconds(-1.0, kGlobalTempo()), 0);
		QCOMPARE(map.tickAtSeconds(std::numeric_limits<double>::quiet_NaN(), kGlobalTempo()), 0);
		QCOMPARE(map.tickAtSeconds(-std::numeric_limits<double>::infinity(), kGlobalTempo()), 0);
		QCOMPARE(map.tickAtSeconds(std::numeric_limits<double>::infinity(), kGlobalTempo()), 0);
		QCOMPARE(empty.tickAtSeconds(std::numeric_limits<double>::quiet_NaN(), kGlobalTempo()), 0);

		// PAST THE END: the largest tick whose elapsed time is <= the duration is
		// the last tick the type can address, not a wrapped negative one. The
		// event map and the global-tempo (empty) map take different branches of
		// the same closed form, and a frames count of f_cnt_t's maximum is the
		// sibling entry point a caller really can hand 4.2e14 seconds through.
		QCOMPARE(map.tickAtSeconds(1e12, kGlobalTempo()), lastTick);
		QCOMPARE(empty.tickAtSeconds(1e12, kGlobalTempo()), lastTick);
		QCOMPARE(map.tickAtFrame(std::numeric_limits<f_cnt_t>::max(), engineSampleRate(), kGlobalTempo()),
			lastTick);

		// THE TOP EXACTLY: this is the second symptom the finding names - the
		// inverse of the last tick's own elapsed time formed `estimate + 1` at the
		// last tick, where that addition overflows.
		const double atLastTick = map.secondsAtTick(lastTick, kGlobalTempo());
		QVERIFY2(atLastTick > map.secondsAtTick(768, kGlobalTempo()),
			"the last tick is not past the map's last event");
		QCOMPARE(map.tickAtSeconds(atLastTick, kGlobalTempo()), lastTick);
		QCOMPARE(map.tickAtSeconds(atLastTick + 1.0, kGlobalTempo()), lastTick);

		// NO COLLATERAL DAMAGE: an ordinary duration still inverts exactly, so the
		// refusal and the saturation changed nothing inside the range.
		QCOMPARE(map.tickAtSeconds(map.secondsAtTick(768, kGlobalTempo()), kGlobalTempo()), 768);
		QCOMPARE(empty.tickAtSeconds(empty.secondsAtTick(1000, kGlobalTempo()), kGlobalTempo()), 1000);

		// THE CALLER THAT INVERTS A TYPED TIME: now that the inverse is total, a
		// typed time past the timeline would come back as the saturated last tick
		// and read as a legal - enormous - length. It is refused, as a time before
		// the origin already was; an ordinary typed time still parses.
		tick_t length = 0;
		QVERIFY(!musicaltime::lengthFromText(QStringLiteral("999999999s"), &length, 0,
			musicaltime::Format::Time));
		QVERIFY(musicaltime::lengthFromText(QStringLiteral("0:08.250"), &length, 0,
			musicaltime::Format::Time));
		QVERIFY(length > 0);
	}

	//! (4) The map REACHES THE TIMING PATH. `Engine::framesPerTick()` is the
	//! scalar every tick/frame conversion in the engine reads, so asserting it
	//! against the map's own answer asserts that the follower ran - and the play
	//! head moving twice as far in the same wall time is the behavioural half.
	void theMapRetimesThePlayheadAndAnInactiveOneDoesNot()
	{
		Song* song = Engine::getSong();
		const sample_rate_t rate = engineSampleRate();
		const int global = song->getTempo();
		const float unmappedRate = legacyFramesPerTick(rate, global);

		song->stop();
		const tick_t unmappedTicks = advancePlayhead(song, 64);
		QVERIFY2(unmappedTicks > 0, "the transport did not advance at all");
		QVERIFY2(Engine::framesPerTick() == unmappedRate,
			"the unmapped frame/tick rate is not the engine's own expression");

		// The same event, the map switched OFF: nothing about the transport may
		// change. This is the byte-identity claim on the timing path.
		TempoMapEvent event;
		event.tick = 0;
		event.hasTempo = true;
		event.tempo = global * 2;
		QVERIFY(song->tempoMap().edit([&event](TempoMap& map) { return map.addEvent(event); }));
		QVERIFY(!song->tempoMap().map().active());
		QCOMPARE(song->tempoAtTick(0), global);
		QCOMPARE(advancePlayhead(song, 64), unmappedTicks);
		QVERIFY2(Engine::framesPerTick() == unmappedRate,
			"an INACTIVE map moved the engine's timing scalar");

		// Switched ON, the timeline obeys it: twice the tempo is twice the ticks
		// in the same number of frames, within a block of quantisation.
		QVERIFY(song->tempoMap().edit([](TempoMap& map) { map.setActive(true); return true; }));
		QCOMPARE(song->tempoAtTick(0), global * 2);
		const tick_t mappedTicks = advancePlayhead(song, 64);
		QVERIFY2(Engine::framesPerTick()
				== song->tempoMap().map().framesPerTickAtTick(0, rate, global),
			"the engine's timing scalar is not the map's own answer at the play head");
		QVERIFY2(mappedTicks + 2 >= unmappedTicks * 2 && mappedTicks <= unmappedTicks * 2 + 2,
			qPrintable(QStringLiteral("64 blocks advanced %1 ticks unmapped and %2 mapped; "
				"twice the tempo must move the play head about twice as far")
				.arg(unmappedTicks).arg(mappedTicks)));

		// And clearing the map puts the transport back exactly where it was.
		QVERIFY(song->tempoMap().edit([](TempoMap& map) { map.clear(); return true; }));
		QCOMPARE(advancePlayhead(song, 64), unmappedTicks);
		QVERIFY2(Engine::framesPerTick() == unmappedRate,
			"clearing the map did not restore the engine's timing scalar");
	}

	//! (4b) A map that WAS retiming the transport hands the ENGINE'S OWN RATE
	//! back when it is cleared or switched off (Luna 5385). The frame/tick scalar
	//! holds the tempo the follower last APPLIED and nothing reverts it by itself,
	//! so dropping the map without restoring it leaves playback running at the old
	//! mapped tempo until some other writer touches the scalar - a tempo change, a
	//! Link release, a new sample rate. Every count below starts from the scalar AS
	//! IT IS (advancePlayhead() resets it, which would hide exactly this defect).
	void droppingAnAppliedMapRestoresTheEngineRate()
	{
		Song* song = Engine::getSong();
		const sample_rate_t rate = engineSampleRate();
		const int global = song->getTempo();
		// Half the global tempo, so the mapped rate and the engine's own rate are
		// far enough apart for the play head to tell them apart in 16 periods.
		const int mapped = global / 2 >= TempoMapMinTempo ? global / 2 : global * 2;
		QVERIFY2(mapped != global && mapped >= TempoMapMinTempo && mapped <= TempoMapMaxTempo,
			qPrintable(QStringLiteral("no mapped tempo beside the global %1").arg(global)));
		struct RestoreSongState
		{
			Song* song;
			int tempo;
			~RestoreSongState()
			{
				song->stop();
				song->tempoMap().edit([](TempoMap& map) { map.clear(); return true; });
				song->setTempo(tempo);
				Engine::updateFramesPerTick();
			}
		} restore{song, global};

		// The ticks the transport carries in `blocks` periods, from whatever the
		// scalar holds when the run starts.
		const auto ticksFromStart = [song](int blocks)
		{
			song->stop();
			song->setPlayPos(0);
			song->playSong();
			for (int i = 0; i < blocks; ++i) { song->processNextBuffer(); }
			const tick_t advanced = song->getPlayPos().getTicks();
			song->stop();
			return advanced;
		};

		// A project with no map: the scalar is the engine's own expression, and a
		// run of the transport leaves it there.
		song->stop();
		QVERIFY(song->tempoMap().edit([](TempoMap& map) { map.clear(); return true; }));
		Engine::updateFramesPerTick();
		QVERIFY(Engine::framesPerTick() == legacyFramesPerTick(rate, global));
		const tick_t unmappedTicks = ticksFromStart(16);
		QVERIFY2(unmappedTicks > 0, "the transport did not advance at all");
		QVERIFY2(Engine::framesPerTick() == legacyFramesPerTick(rate, global),
			"an inactive map moved the engine's timing scalar");

		// The same event with the map switched ON: the follower applies it, and the
		// transport really runs at it - the precondition every check below needs.
		TempoMapEvent event;
		event.tick = 0;
		event.hasTempo = true;
		event.tempo = mapped;
		QVERIFY(song->tempoMap().edit([&event](TempoMap& map) { return map.addEvent(event); }));
		QVERIFY(song->tempoMap().edit([](TempoMap& map) { map.setActive(true); return true; }));
		const tick_t mappedTicks = ticksFromStart(16);
		QVERIFY2(Engine::framesPerTick() == legacyFramesPerTick(rate, mapped),
			"the active map's tempo is not the rate the transport ran at");
		QVERIFY2(mappedTicks < unmappedTicks,
			qPrintable(QStringLiteral("the map did not retime the transport: %1 ticks mapped, "
				"%2 unmapped").arg(mappedTicks).arg(unmappedTicks)));

		// CLEARED while the mapped rate is the scalar, and NOTHING else writes it
		// afterwards: the follower has to hand the engine's own rate back in the
		// very block that sees the map gone.
		QVERIFY(song->tempoMap().edit([](TempoMap& map) { map.clear(); return true; }));
		const tick_t afterClearTicks = ticksFromStart(16);
		QVERIFY2(Engine::framesPerTick() == legacyFramesPerTick(rate, global),
			qPrintable(QStringLiteral("clearing the map left the engine at %1 frames/tick; "
				"the global tempo %2 is %3").arg(Engine::framesPerTick()).arg(global)
				.arg(legacyFramesPerTick(rate, global))));
		QVERIFY2(afterClearTicks == unmappedTicks,
			qPrintable(QStringLiteral("the transport carried %1 ticks in 16 periods after the "
				"clear, %2 with no map").arg(afterClearTicks).arg(unmappedTicks)));

		// ...and the same when the map is only SWITCHED OFF: its events stay
		// project state, and the rate still comes back.
		QVERIFY(song->tempoMap().edit([&event](TempoMap& map) { return map.addEvent(event); }));
		QVERIFY(song->tempoMap().edit([](TempoMap& map) { map.setActive(true); return true; }));
		(void)ticksFromStart(4);  // the follower applies the mapped tempo again
		QVERIFY(Engine::framesPerTick() == legacyFramesPerTick(rate, mapped));
		QVERIFY(song->tempoMap().edit([](TempoMap& map) { map.setActive(false); return true; }));
		QCOMPARE(song->tempoMap().map().size(), 1);  // switched off, not cleared
		song->setPlayPos(0);
		song->playSong();
		song->processNextBuffer();
		QVERIFY2(Engine::framesPerTick() == legacyFramesPerTick(rate, global),
			qPrintable(QStringLiteral("switching the map off left the engine at %1 frames/tick; "
				"the global tempo %2 is %3").arg(Engine::framesPerTick()).arg(global)
				.arg(legacyFramesPerTick(rate, global))));
		song->stop();
	}

	//! The bounds are one rule in one place, a rejected event changes nothing,
	//! and add-or-replace merges PER PROPERTY.
	void invalidEventsAreRefusedAndChangeNothing()
	{
		TempoMap map;
		TempoMapEvent empty;
		empty.tick = 0;
		QVERIFY(!map.addEvent(empty));  // neither half
		QVERIFY(map.empty());
		QVERIFY(!TempoMap::validEvent(empty));

		TempoMapEvent tooFast;
		tooFast.hasTempo = true;
		tooFast.tempo = TempoMapMaxTempo + 1;
		QVERIFY(!map.addEvent(tooFast));
		TempoMapEvent tooSlow;
		tooSlow.hasTempo = true;
		tooSlow.tempo = TempoMapMinTempo - 1;
		QVERIFY(!map.addEvent(tooSlow));
		QVERIFY(map.empty());

		TempoMapEvent oddMetre;
		oddMetre.hasTimeSignature = true;
		oddMetre.numerator = 7;
		oddMetre.denominator = 3;  // not a power of two
		QVERIFY(!map.addEvent(oddMetre));
		TempoMapEvent badNumerator;
		badNumerator.hasTimeSignature = true;
		badNumerator.numerator = TempoMapMaxNumerator + 1;
		badNumerator.denominator = 4;
		QVERIFY(!map.addEvent(badNumerator));
		QVERIFY(map.empty());

		TempoMapEvent negative;
		negative.tick = -1;
		negative.hasTempo = true;
		QVERIFY(!map.addEvent(negative));

		// The capacity is a bound, not a silent drop.
		for (int i = 0; i < TempoMap::MaxEvents; ++i)
		{
			TempoMapEvent event;
			event.tick = i * DefaultTicksPerBar;
			event.hasTempo = true;
			event.tempo = 100 + (i % 20);
			QVERIFY2(map.addEvent(event), "the map refused an event inside its capacity");
		}
		QCOMPARE(map.size(), TempoMap::MaxEvents);
		TempoMapEvent overflow;
		overflow.tick = TempoMap::MaxEvents * DefaultTicksPerBar;
		overflow.hasTempo = true;
		overflow.tempo = 120;
		QVERIFY(!map.addEvent(overflow));
		QCOMPARE(map.size(), TempoMap::MaxEvents);

		// add-or-replace merges PER PROPERTY: the metre at a tick survives a
		// tempo written at the same tick, and the reverse.
		TempoMap merged;
		TempoMapEvent metre;
		metre.tick = 192;
		metre.hasTimeSignature = true;
		metre.numerator = 5;
		metre.denominator = 8;
		QVERIFY(merged.addEvent(metre));
		TempoMapEvent tempo;
		tempo.tick = 192;
		tempo.hasTempo = true;
		tempo.tempo = 96;
		QVERIFY(merged.addEvent(tempo));
		QCOMPARE(merged.size(), 1);
		QCOMPARE(merged[0].tempo, 96);
		QCOMPARE(merged[0].numerator, 5);
		QCOMPARE(merged[0].denominator, 8);
		QVERIFY(merged.removeEvent(192));
		QCOMPARE(merged.size(), 0);
		QVERIFY(!merged.removeEvent(192));
	}

	//! The publisher's snapshot answers what the map held when the last edit
	//! landed - the audio thread's view of it.
	void thePublisherSnapshotSeesTheLastCompletedEdit()
	{
		TempoMapPublisher publisher;
		QCOMPARE(publisher.snapshot().size(), 0);
		QCOMPARE(publisher.snapshot().tempoAtTick(0, kGlobalTempo()), kGlobalTempo());

		const TempoMap authored = threeEventMap();
		QVERIFY(publisher.edit([&authored](TempoMap& map) { map = authored; return true; }));
		QCOMPARE(publisher.snapshot().size(), 3);
		QCOMPARE(publisher.snapshot().tempoAtTick(0, kGlobalTempo()), kMappedTempo);
		QVERIFY(publisher.snapshot().active());

		QVERIFY(!publisher.edit([](TempoMap& map) { return map.removeEvent(999); }));
		QCOMPARE(publisher.snapshot().size(), 3);
	}

	/*! A writer paused inside edit() must not hold the audio reader in snapshot().
	 *
	 *  The reader's copy attempts are counted through the publisher's test seam
	 *  (setSnapshotProbeForTest), so the verdict needs no clock: the reader
	 *  either ANSWERS while the writer is still paused - one attempt, the map
	 *  as of the last completed edit - or it RETRIES until the writer finishes,
	 *  which is the endless seqlock this publisher no longer has. The wait
	 *  below is woken by either outcome; its timeout is a deadlock guard, not
	 *  part of the verdict.
	 */
	void thePublisherSnapshotIsBoundedWhileAnEditIsInFlight()
	{
		TempoMapPublisher publisher;
		const TempoMap published = threeEventMap();
		QVERIFY(publisher.edit([&published](TempoMap& map) { map = published; return true; }));

		SnapshotProbeState state;
		s_snapshotProbeState = &state;
		publisher.setSnapshotProbeForTest(&countSnapshotAttempt);
		std::atomic<bool> editInFlight{false};  //!< the writer is inside edit()
		testsupport::Latch editEntered(1);
		testsupport::Latch resumeEdit(1);

		std::thread writer([&]()
		{
			publisher.edit([&](TempoMap& map)
			{
				editInFlight.store(true, std::memory_order_release);
				editEntered.count_down();
				resumeEdit.wait();
				TempoMapEvent event;
				event.tick = 1152;
				event.hasTempo = true;
				event.tempo = 120;
				return map.addEvent(event);
			});
			editInFlight.store(false, std::memory_order_release);
		});
		editEntered.wait();  // the writer is inside edit(): the map is mid-edit

		TempoMap observed;
		bool answeredWhileEditInFlight = false;
		std::thread reader([&]()
		{
			observed = publisher.snapshot();
			answeredWhileEditInFlight = editInFlight.load(std::memory_order_acquire);
			const std::lock_guard<std::mutex> lock(state.mutex);
			state.returned = true;
			state.changed.notify_all();
		});

		bool settled = false;
		{
			std::unique_lock<std::mutex> lock(state.mutex);
			settled = state.changed.wait_for(lock, std::chrono::seconds(30),
				[&]() { return state.returned || state.attempts > 1; });
		}

		resumeEdit.count_down();
		reader.join();
		writer.join();
		publisher.setSnapshotProbeForTest(nullptr);
		s_snapshotProbeState = nullptr;

		QVERIFY2(settled, "the reader neither answered nor retried");
		QCOMPARE(state.attempts, 1);  // one copy attempt: no retry, no spin
		QVERIFY(state.returned);
		QVERIFY(answeredWhileEditInFlight);  // it answered while the edit was still in flight
		QCOMPARE(observed.size(), published.size());
		QCOMPARE(observed.tempoAtTick(0, kGlobalTempo()), kMappedTempo);
		QVERIFY(observed.active());
	}

	//! A throwing edit must leave the publisher readable and discard its partial mutation.
	void thePublisherRecoversAfterAThrowingEdit()
	{
		struct EditFailure {};
		// Keep the publisher alive if the regression detects the old endless retry and
		// leaves its bounded-check worker detached until this test process exits.
		static auto* publisher = new TempoMapPublisher;
		publisher->edit([](TempoMap& map) { map = TempoMap{}; return true; });

		bool threw = false;
		try
		{
			publisher->edit([](TempoMap& map) -> bool
			{
				TempoMapEvent event;
				event.tick = 1;
				event.hasTempo = true;
				event.tempo = 111;
				map.addEvent(event);
				throw EditFailure{};
			});
		}
		catch (const EditFailure&)
		{
			threw = true;
		}
		QVERIFY(threw);

		auto completion = std::make_shared<std::promise<TempoMap>>();
		auto snapshot = completion->get_future();
		auto* target = publisher;
		std::thread reader([target, completion]
		{
			completion->set_value(target->snapshot());
		});
		if (snapshot.wait_for(std::chrono::seconds(1)) != std::future_status::ready)
		{
			reader.detach();
			QFAIL("snapshot() did not return after the edit callback threw");
		}
		reader.join();
		QCOMPARE(snapshot.get().size(), 0);
	}

	//! BUG-TEMPOSET: set() refuses two events that share a tick and changes nothing,
	//! as include/TempoMap.h documents. It delegated to addEvent(), which MERGES the
	//! two halves at one tick, and returned that success as its own - so "replace the
	//! whole set" quietly accepted an ambiguous set.
	void setRefusesTwoEventsAtTheSameTick()
	{
		TempoMapEvent tempo;
		tempo.tick = 100;
		tempo.hasTempo = true;
		tempo.tempo = 140;
		TempoMapEvent metre;
		metre.tick = 100; // the SAME tick as `tempo`
		metre.hasTimeSignature = true;
		metre.numerator = 3;
		metre.denominator = 4;
		const std::array<TempoMapEvent, 2> duplicated{tempo, metre};

		// the refusal, and the map it was refused over is untouched
		TempoMap map;
		QVERIFY(!map.set(duplicated));
		QVERIFY(map.empty());
		QCOMPARE(map.size(), 0);

		// the merge stays where it belongs - addEvent() - and still works there
		QVERIFY(map.addEvent(tempo));
		QVERIFY(map.addEvent(metre));
		QCOMPARE(map.size(), 1);

		// positive control: the same two events at DIFFERENT ticks are accepted
		TempoMap populated;
		populated.setActive(true); // an inactive map answers the global metre
		metre.tick = 384;
		const std::array<TempoMapEvent, 2> ordered{tempo, metre};
		QVERIFY(populated.set(ordered));
		QCOMPARE(populated.size(), 2);
		QCOMPARE(populated.tempoAtTick(100, kGlobalTempo()), 140);
		QCOMPARE(populated.timeSignatureAtTick(384, TempoMapTimeSignature{4, 4}), (TempoMapTimeSignature{3, 4}));

		// and a refusal leaves an ALREADY POPULATED map exactly as it was
		QVERIFY(!populated.set(duplicated));
		QCOMPARE(populated.size(), 2);
		QCOMPARE(populated.tempoAtTick(100, kGlobalTempo()), 140);
	}

	//! ED-050 (0.5.0): a ramp moves the tempo along a line to the next tempo event; time across it
	//! is the integral (a logarithm), its inverse lands back on every tick, it serialises as
	//! `ramp="1"` only when set, and frames-per-tick follows the line inside it.
	void aRampMovesTheTempoAlongALine()
	{
		TempoMap map;
		map.setActive(true);
		TempoMapEvent from;
		from.tick = 0;
		from.hasTempo = true;
		from.tempo = 100;
		from.ramp = true;
		TempoMapEvent to;
		to.tick = 192;
		to.hasTempo = true;
		to.tempo = 200;
		QVERIFY(map.addEvent(from));
		QVERIFY(map.addEvent(to));
		QCOMPARE(map.exactTempoAtTick(96, kGlobalTempo()), 150.0);
		QCOMPARE(map.tempoAtTick(96, kGlobalTempo()), 150);
		QCOMPARE(map.tempoAtTick(500, kGlobalTempo()), 200);  // past the last event it holds

		const double perTickAtOneBpm = TimePos::ticksToMilliseconds(1, 1) / 1000.0;
		const double slope = 100.0 / 192.0;
		const double expected = perTickAtOneBpm / slope * std::log(200.0 / 100.0);
		QVERIFY2(std::abs(map.secondsAtTick(192, kGlobalTempo()) - expected) < 1e-9,
			qPrintable(QStringLiteral("seconds across the ramp %1, the integral says %2").arg(map.secondsAtTick(192, kGlobalTempo())).arg(expected)));
		for (const tick_t tick : {1, 48, 95, 96, 150, 191, 192, 300})
		{
			QCOMPARE(map.tickAtSeconds(map.secondsAtTick(tick, kGlobalTempo()), kGlobalTempo()), tick);
		}
		QVERIFY(map.framesPerTickAtTick(96, 48000, kGlobalTempo()) < map.framesPerTickAtTick(0, 48000, kGlobalTempo()));

		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("root"));
		map.saveSettings(doc, root);
		const QDomElement first = root.firstChildElement().firstChildElement(QStringLiteral("event"));
		QCOMPARE(first.attribute(QStringLiteral("ramp")), QStringLiteral("1"));
		QVERIFY(!first.nextSiblingElement(QStringLiteral("event")).hasAttribute(QStringLiteral("ramp")));
		TempoMap loaded;
		QVERIFY(loaded.loadSettings(root.firstChildElement()));
		QVERIFY(loaded == map);
	}
};

QTEST_GUILESS_MAIN(TempoMapTest)
#include "TempoMapTest.moc"
