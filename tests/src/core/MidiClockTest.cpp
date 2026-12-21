/*
 * MidiClockTest.cpp - the ENGINE half of MIDI clock (0.3.0, the `clock.*`
 *                     group): the generator's message set, and the follower's
 *                     measurement of a clock it was never told the rate of.
 *
 * This is the half of the proof that does not need hardware, and it is the
 * reason the socket transcript beside it (tests/control-clock-commands.py,
 * ctest ControlClockCommands) can be honest about what it does NOT cover: an
 * incoming clock cannot be injected into a running instance from outside, so
 * the rate arithmetic is proved HERE, with synthetic timestamps, on the same
 * tracker the MIDI reader thread feeds.
 *
 * The four claims:
 *   1. a pulse stream at a known rate produces that tempo, from the grid alone;
 *   2. the measurement FOLLOWS a tempo change rather than averaging it away;
 *   3. no clock at all means no lock and no tempo - nothing is guessed;
 *   4. a locked stream that STOPS loses its lock (a stale tempo is worse than
 *      none: a follower would keep writing it);
 *   5. the master's message set for a known transport script is exactly
 *      START, the pulses the advanced ticks imply, a Song Position Pointer on a
 *      seek, and STOP - asserted on the emitted SEQUENCE, not on "the call
 *      succeeded";
 *   6. the group's three ids carry the A16 classes the contract table states,
 *      read out of the table itself.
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
 * You should have received a copy of the GNU General Public License along
 * with this program (see COPYING); if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>
#include <vector>

#include <QtTest>

#include <QByteArray>
#include <QStringList>
#include <QVector>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "MidiClient.h"
#include "MidiClock.h"
#include "RetroMidiCapture.h"
#include "Song.h"
#include "TimePos.h"

using namespace lmms;

namespace
{

//! The interval between two clock pulses at \a bpm, in nanoseconds, from the
//! grid: 24 pulses to a quarter note.
quint64 pulseIntervalNs(int bpm)
{
	return 60000000000ULL / (static_cast<quint64>(bpm) * MidiClockPulsesPerQuarter);
}

//! Feed \a pulses clock pulses at \a bpm, starting at \a timestampNs, and return
//! the timestamp AFTER the last one. Synthetic time, exactly the shape the MIDI
//! reader thread's real timestamps have.
quint64 feedPulses(MidiClockTracker& tracker, int bpm, int pulses, quint64 timestampNs)
{
	const quint64 interval = pulseIntervalNs(bpm);
	for (int i = 0; i < pulses; ++i)
	{
		timestampNs += interval;
		tracker.pulse(timestampNs);
	}
	return timestampNs;
}

//! Feed clock pulses through the ENGINE's own input entry point - the one the
//! MIDI client's reader thread calls - rather than into a tracker directly, so
//! the follower test measures the path a real incoming clock takes. The source
//! is empty (Q050-026): this file proves the RATE arithmetic and which source may
//! drive the follower is MidiClockSourceTest's subject.
quint64 feedClockInput(MidiClock* clock, int bpm, int pulses, quint64 timestampNs)
{
	const quint64 interval = pulseIntervalNs(bpm);
	for (int i = 0; i < pulses; ++i)
	{
		timestampNs += interval;
		clock->handleInputMessage(MidiClockMessage::Clock, 0, timestampNs, QString());
	}
	return timestampNs;
}

//! The monitor's fresh messages, OLDEST first, with the pulses left in: the order
//! the master actually emitted since \a sinceTotal was read, which is what a
//! slave would have received.
QStringList emittedSequence(const MidiClock& clock, quint32 sinceTotal)
{
	QStringList out;
	const quint32 fresh = clock.emittedTotal() - sinceTotal;
	const quint32 available = std::min<quint32>(fresh,
		static_cast<quint32>(MidiClock::MonitorCapacity));
	for (quint32 i = available; i-- > 0; )
	{
		out.append(midiClockMessageName(clock.emittedAt(static_cast<int>(i))));
	}
	return out;
}

//! The sequence with the clock pulses removed: the transport messages in order.
QStringList transportMessages(const QStringList& sequence)
{
	QStringList out;
	for (const QString& name : sequence)
	{
		if (name != QStringLiteral("clock")) { out.append(name); }
	}
	return out;
}

//! A raw MIDI client with no device behind it: it captures the bytes emitted by
//! the real raw encoder and can also drive parseData(), the byte-at-a-time
//! assembler the MIDI reader threads feed.
class ParsingRawClient : public MidiClientRaw
{
public:
	void feed(unsigned char byte) { parseData(byte); }
	void send(const MidiEvent& event) { processOutEvent(event, TimePos{}, nullptr); }
	QByteArray bytes;

protected:
	void sendByte(const unsigned char byte) override { bytes.append(static_cast<char>(byte)); }
};


ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The same client, built over POISONED storage: every byte of the object is
//! set to kPoison before its constructor runs, so a parser field that the
//! constructor does not write keeps kPoison instead of whatever the allocator
//! happened to hand out. midiParserData has no constructor of its own and
//! MidiClientRaw's is defaulted, so which of its fields the constructor is
//! obliged to initialise is exactly what this harness measures; the poison is
//! 0x90 (a note-on status byte), the value that turns a leftover counter into
//! a completed event rather than a silent drop.
class PoisonedParsingRawClient
{
public:
	PoisonedParsingRawClient()
	{
		std::memset(m_storage, kPoison, sizeof(m_storage));
		// DEFAULT-initialisation, and that is the whole point of the harness:
		// `new (p) ParsingRawClient()` with empty parentheses would VALUE-
		// initialise, and the compiler's zero-fill would hide exactly the
		// fields under test.
		m_client = new (static_cast<void*>(m_storage)) ParsingRawClient;
	}

	~PoisonedParsingRawClient() { m_client->~ParsingRawClient(); }

	PoisonedParsingRawClient(const PoisonedParsingRawClient&) = delete;
	PoisonedParsingRawClient& operator=(const PoisonedParsingRawClient&) = delete;

	ParsingRawClient& operator*() { return *m_client; }
	ParsingRawClient* operator->() { return m_client; }

private:
	static constexpr unsigned char kPoison = 0x90;

	alignas(ParsingRawClient) unsigned char m_storage[sizeof(ParsingRawClient)];
	ParsingRawClient* m_client = nullptr;
};

} // namespace

class MidiClockTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		QVERIFY(Engine::getSong() != nullptr);
		// The test drives the clock's periods itself; the Dummy device's own periods (Song.cpp's call) would
		// interleave with them - the stray stop and continue of BUGS 10.10.
		Engine::audioEngine()->audioDev()->stopProcessing();
		// The command half of the clock: these slots drive clock.master_set /
		// clock.slave_set over the registry, not the engine directly.
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void cleanup()
	{
		// Never leak a clock mode into the next slot: the singleton is one object
		// for the whole run, and a master left enabled would keep emitting.
		MidiClock* clock = MidiClock::instance();
		QString ignored;
		clock->setMasterEnabled(false, QString(), &ignored);
		clock->setSlaveEnabled(false);
		clock->setSlaveFollowTempo(false);
		clock->restoreMaster(false, QString());
	}

	// ---------------------------------------------------------------- tracker

	//! THE RATE. 48 pulses at 120 BPM - two quarter notes - and the measured
	//! tempo is 120, from the grid and nothing else.
	void trackerMeasuresTheRateOfTheStreamItWasGiven()
	{
		MidiClockTracker tracker;
		QVERIFY(!tracker.locked());
		QCOMPARE(tracker.tempoBpm(), 0.0);

		feedPulses(tracker, 120, 48, 1000000ULL);

		QVERIFY2(tracker.locked(), "48 pulses at 120 BPM must lock");
		QCOMPARE(qRound(tracker.tempoBpm()), 120);
		QCOMPARE(tracker.pulseCount(), 48);
		// One window is one quarter note, whose length at 120 BPM is 500 ms.
		QVERIFY2(std::fabs(tracker.windowMs() - 500.0) < 1.0,
			qPrintable(QStringLiteral("window=%1 ms").arg(tracker.windowMs())));
		// The drift of the last interval from the window's mean, and the error a
		// jittering reader can produce over that window: both are numbers the
		// surface reports, so both are asserted here rather than assumed.
		QVERIFY2(std::fabs(tracker.driftMs()) < 0.001,
			qPrintable(QStringLiteral("drift=%1 ms").arg(tracker.driftMs())));
		QVERIFY2(tracker.tempoErrorBoundBpm() > 0.0 && tracker.tempoErrorBoundBpm() < 5.0,
			qPrintable(QStringLiteral("bound=%1 BPM").arg(tracker.tempoErrorBoundBpm())));
	}

	//! THE TEMPO CHANGE, which is the whole point of following a clock: a stream
	//! that moves from 120 to 140 BPM is measured at 140, not averaged.
	void trackerFollowsATempoChange()
	{
		MidiClockTracker tracker;
		quint64 now = feedPulses(tracker, 120, 48, 1000000ULL);
		QCOMPARE(qRound(tracker.tempoBpm()), 120);

		now = feedPulses(tracker, 140, 48, now);
		QCOMPARE(qRound(tracker.tempoBpm()), 140);
		QVERIFY2(std::fabs(tracker.windowMs() - 428.57) < 2.0,
			qPrintable(QStringLiteral("window=%1 ms").arg(tracker.windowMs())));
	}

	//! NO CLOCK, NO TEMPO. An enabled slave with nothing arriving must report
	//! unlocked and must not invent a rate from one pulse or from nothing.
	void trackerReportsNothingWhenNoClockArrives()
	{
		MidiClockTracker tracker;
		tracker.update(1000000000ULL);
		QVERIFY(!tracker.locked());
		QCOMPARE(tracker.tempoBpm(), 0.0);

		// A single pulse is a position, not a rate: one point cannot measure one.
		tracker.pulse(5000000000ULL);
		tracker.pulse(5000000000ULL + pulseIntervalNs(120));
		QVERIFY2(!tracker.locked(), "two pulses must not lock: the window needs a quarter note");
		QCOMPARE(tracker.tempoBpm(), 0.0);
	}

	//! A STALE LOCK IS WORSE THAN NO LOCK: when the pulses stop, the tempo goes.
	void trackerDropsItsLockWhenTheStreamStops()
	{
		MidiClockTracker tracker;
		const quint64 last = feedPulses(tracker, 120, 48, 1000000ULL);
		QVERIFY(tracker.locked());

		tracker.update(last + 100000000ULL);        // 100 ms later: still live
		QVERIFY(tracker.locked());

		tracker.update(last + 600000000ULL);        // past LockTimeoutMs
		QVERIFY2(!tracker.locked(), "a clock that stopped arriving must unlock");
		QCOMPARE(tracker.tempoBpm(), 0.0);

		// ... and a STOP message unlocks immediately, without waiting it out.
		MidiClockTracker second;
		const quint64 stopAt = feedPulses(second, 120, 48, 1000000ULL);
		QVERIFY(second.locked());
		second.received(MidiClockMessage::Stop, 0, stopAt + 1000);
		QVERIFY2(!second.locked(), "a STOP message ends the lock at once");
	}

	//! The two payload-carrying inputs are decoded and reported: the position in
	//! MIDI beats and the time-code nibble, counted and exposed.
	void trackerReportsSongPositionAndTimeCode()
	{
		MidiClockTracker tracker;
		tracker.received(MidiClockMessage::SongPosition, 97, 1000);
		tracker.received(MidiClockMessage::TimeCode, 0x12, 1001);
		QCOMPARE(tracker.lastSongPosition(), 97);
		QCOMPARE(tracker.lastTimeCode(), 0x02);
		QCOMPARE(tracker.messageCount(MidiClockMessage::SongPosition), 1u);
		QCOMPARE(tracker.messageCount(MidiClockMessage::TimeCode), 1u);
		QCOMPARE(tracker.messageCount(MidiClockMessage::Clock), 0u);
	}

	// ----------------------------------------------------------------- master

	//! THE PULSE ARITHMETIC, exactly. One clock pulse is two engine ticks, the
	//! carry from one period to the next is what keeps the rate from drifting,
	//! and a period that crosses more than one pulse boundary emits more than
	//! one. This is a pure function of (carry, advance), so it is asserted
	//! EXACTLY - which is why the transport script below can be, and is, written
	//! as invariants instead: the device's own thread shares that entry point.
	void thePulseArithmeticIsOnePulsePerTwoTicks()
	{
		double carry = 0.0;
		// One tick and a half: no pulse, and the tick is carried.
		QCOMPARE(MidiClock::pulsesForPeriod(0.0, 1.0, &carry), 0);
		QVERIFY(std::fabs(carry - 1.0) < 1e-9);
		// The carry is what makes the next period reach the boundary.
		QCOMPARE(MidiClock::pulsesForPeriod(carry, 1.0, &carry), 1);
		QVERIFY(std::fabs(carry) < 1e-9);
		// A boundary crossed exactly is a pulse: 2 ticks is the grid, not 1.99.
		QCOMPARE(MidiClock::pulsesForPeriod(1.99, 0.0, &carry), 0);
		QCOMPARE(MidiClock::pulsesForPeriod(2.0, 0.0, &carry), 1);
		// A long period emits as many pulses as it crossed - the rate follows the
		// engine's own frame/tick scalar, whatever it is.
		QCOMPARE(MidiClock::pulsesForPeriod(0.0, 1000.0, &carry), 500);
		// ... and four periods at the engine's current scalar produce the count
		// the transport script's four running periods produce.
		const double advance = 512.0 / static_cast<double>(Engine::framesPerTick());
		double running = 0.0;
		int pulses = 0;
		for (int i = 0; i < 4; ++i) { pulses += MidiClock::pulsesForPeriod(running, advance, &running); }
		QVERIFY2(pulses > 0, qPrintable(QStringLiteral("four periods of 512 frames advanced "
			"nothing: advance=%1").arg(advance)));
	}

	//! THE MASTER'S MESSAGE SET, over a real transport. The pulse count here is
	//! asserted as "at least one" and the SET is asserted on the counters and the
	//! monitor, because this slot shares processAudioPeriod() with the audio
	//! device's own thread: a period of ITS OWN, arriving between two of this
	//! script's calls, is a falling edge that adds messages. That is why the
	//! arithmetic above is a pure function asserted exactly, and why what is
	//! asserted here is what no interleaved period can invent - exactly one
	//! START (a second rising edge at a non-zero position is a CONTINUE, never a
	//! START), a seek reported, a STOP on the falling edge, pulses while running,
	//! and no message at all while stopped or disabled.
	void masterEmitsTheExpectedMessageSet()
	{
		MidiClock* clock = MidiClock::instance();
		const quint32 pulsesBefore = clock->emittedCount(MidiClockMessage::Clock);
		const quint32 startBefore = clock->emittedCount(MidiClockMessage::Start);
		const quint32 queriesBefore = clock->emittedCount(MidiClockMessage::SongPosition);
		const quint32 stopsBefore = clock->emittedCount(MidiClockMessage::Stop);
		const quint32 continuesBefore = clock->emittedCount(MidiClockMessage::Continue);
		const quint32 totalBefore = clock->emittedTotal();

		QString error;
		QVERIFY2(clock->setMasterEnabled(true, QString(), &error), qPrintable(error));
		QVERIFY(clock->masterEnabled());
		QVERIFY2(clock->periodMs() > 0.0, "the engine must report its own period");

		const int frames = 512;
		quint64 now = 1000000000ULL;
		const qint64 tick = 0;
		// Establish the baseline while stopped: no message, and no START.
		clock->processAudioPeriod(frames, false, tick, now);

		// The rising edge at the top of the song is a START.
		clock->processAudioPeriod(frames, true, tick, now += 1000000ULL);
		// Two running periods: the position advances by the engine's own
		// frame/tick scalar.
		const qint64 advance = static_cast<qint64>(static_cast<double>(frames)
			/ static_cast<double>(Engine::framesPerTick()));
		qint64 position = tick + advance;
		clock->processAudioPeriod(frames, true, position, now += 1000000ULL);
		position += advance;
		clock->processAudioPeriod(frames, true, position, now += 1000000ULL);

		// A seek while running: the position jumps far past the period's own
		// advance, which a slave cannot know about unless it is told.
		position += 20000;
		clock->processAudioPeriod(frames, true, position, now += 1000000ULL);

		// The falling edge is a STOP.
		clock->processAudioPeriod(frames, false, position, now += 1000000ULL);

		const QString measured = QStringLiteral("frames=%1 fpt=%2 clock=%3 start=%4 spp=%5 "
			"stop=%6 total=%7 monitor=%8")
			.arg(frames).arg(Engine::framesPerTick())
			.arg(clock->emittedCount(MidiClockMessage::Clock) - pulsesBefore)
			.arg(clock->emittedCount(MidiClockMessage::Start) - startBefore)
			.arg(clock->emittedCount(MidiClockMessage::SongPosition) - queriesBefore)
			.arg(clock->emittedCount(MidiClockMessage::Stop) - stopsBefore)
			.arg(clock->emittedTotal() - totalBefore)
			.arg(emittedSequence(*clock, totalBefore).join(QLatin1Char(',')));

		// Four running periods at 512 frames cross at least one pulse boundary.
		QVERIFY2(clock->emittedCount(MidiClockMessage::Clock) - pulsesBefore > 0,
			qPrintable(measured));
		// Exactly ONE rising edge from tick 0 in this script, and it is the only
		// START that can exist: a later rise is at a non-zero position, which is
		// a CONTINUE.
		QVERIFY2(clock->emittedCount(MidiClockMessage::Start) - startBefore == 1u,
			qPrintable(measured));
		QVERIFY2(clock->emittedCount(MidiClockMessage::SongPosition) - queriesBefore >= 1u,
			qPrintable(measured));
		QVERIFY2(clock->emittedCount(MidiClockMessage::Stop) - stopsBefore >= 1u,
			qPrintable(measured));
		// The counters and the total agree, so the monitor below is the whole of
		// what was emitted. CONTINUE is in the sum (BUGS_FOUND 10.10): an
		// interleaved device period - which this slot's own header allows -
		// is a falling edge, and the script's next running period is then a
		// rising edge at a non-zero position, which is a CONTINUE. Measured
		// once in 30 runs (monitor=start,song_position,stop,continue,...);
		// leaving it out of the sum made the flake the TEST's contradiction of
		// its own model, not the clock's.
		QVERIFY2(clock->emittedTotal() - totalBefore
				== clock->emittedCount(MidiClockMessage::Clock) - pulsesBefore
					+ clock->emittedCount(MidiClockMessage::Start) - startBefore
					+ clock->emittedCount(MidiClockMessage::SongPosition) - queriesBefore
					+ clock->emittedCount(MidiClockMessage::Stop) - stopsBefore
					+ clock->emittedCount(MidiClockMessage::Continue) - continuesBefore,
			qPrintable(measured));

		// THE ORDER, from the monitor: the run opens with the START of the rising
		// edge and closes with the STOP of the falling edge, and a seek was
		// reported in between. No leftover of a previous slot, and nothing after
		// the stop.
		const QStringList sequence = emittedSequence(*clock, totalBefore);
		QVERIFY2(!sequence.isEmpty() && sequence.first() == QStringLiteral("start"),
			qPrintable(measured));
		QVERIFY2(sequence.last() == QStringLiteral("stop"), qPrintable(measured));
		const QStringList transport = transportMessages(sequence);
		QVERIFY2(transport.first() == QStringLiteral("start")
				&& transport.last() == QStringLiteral("stop")
				&& transport.contains(QStringLiteral("song_position")),
			qPrintable(measured));

		// A stopped transport emits nothing further: STOP is an edge, not a state.
		const quint32 afterStop = clock->emittedTotal();
		clock->processAudioPeriod(frames, false, position, now += 1000000ULL);
		clock->processAudioPeriod(frames, false, position, now += 1000000ULL);
		QCOMPARE(clock->emittedTotal(), afterStop);
	}

	//! LUNA 4241: A SWITCHED DESTINATION IS A SWITCH, not a second subscription.
	//! Naming port B used to leave port A subscribed, so a clock the user had
	//! moved off A kept reaching A. The unsubscribe is what makes the setting mean
	//! what it says, and undo restores both halves of it.
	void changingTheClockDestinationUnsubscribesTheOldOne()
	{
		MidiClock* clock = MidiClock::instance();
		QString error;
		QVERIFY2(clock->setMasterEnabled(true, QStringLiteral("zene-a"),
			&error), qPrintable(error));
		QVERIFY2(clock->masterSubscribedTo(QStringLiteral("zene-a")),
			"the named destination must actually be subscribed");

		// The switch: B is added and A must STOP receiving.
		QVERIFY2(clock->setMasterEnabled(true, QStringLiteral("zene-b"),
			&error), qPrintable(error));
		QCOMPARE(clock->masterPort(), QStringLiteral("zene-b"));
		QVERIFY2(clock->masterSubscribedTo(QStringLiteral("zene-b")),
			"the new destination must be subscribed");
		QVERIFY2(!clock->masterSubscribedTo(QStringLiteral("zene-a")),
			"the previous destination must be unsubscribed: a switched clock that "
			"still reaches the old port is not switched");

		// Naming the port it is already on is not a change and must not drop it.
		QVERIFY2(clock->setMasterEnabled(true, QStringLiteral("zene-b"),
			&error), qPrintable(error));
		QVERIFY2(clock->masterSubscribedTo(QStringLiteral("zene-b")),
			"re-naming the current destination must keep it subscribed");

		// Undo: restoring the before-state must bring the old subscription back and
		// take the new one away - the exact inverse of the switch above.
		clock->restoreMaster(true, QStringLiteral("zene-a"));
		QVERIFY2(clock->masterSubscribedTo(QStringLiteral("zene-a")),
			"the restored destination must be subscribed");
		QVERIFY2(!clock->masterSubscribedTo(QStringLiteral("zene-b")),
			"the destination undo moved away from must be unsubscribed");

		// Undoing back to no destination at all unsubscribes everything.
		clock->restoreMaster(true, QString());
		QVERIFY2(!clock->masterSubscribedTo(QStringLiteral("zene-a")),
			"restoring an empty destination must leave nothing subscribed");
	}

	//! LUNA 4243: A MASTER RE-ENABLED DURING PLAYBACK MUST SAY WHERE IT IS.
	//! While the master was off, processAudioPeriod() returned before the
	//! transport was tracked, so the tracked state was stale; re-enabling saw no
	//! rising edge and resumed the pulses with no position and no CONTINUE - a
	//! slave that joined then had pulses with no position to interpret them at.
	void reEnablingTheMasterDuringPlaybackEmitsTheTransportEdge()
	{
		MidiClock* clock = MidiClock::instance();
		QString error;
		const int frames = 512;
		quint64 now = 4000000000ULL;
		const qint64 advance = static_cast<qint64>(static_cast<double>(frames)
			/ static_cast<double>(Engine::framesPerTick()));
		qint64 position = advance;

		QVERIFY2(clock->setMasterEnabled(true, QString(), &error), qPrintable(error));
		clock->processAudioPeriod(frames, true, 0, now += 1000000ULL);

		// Send Clock off mid-playback: pulses stop, nothing else is emitted.
		QVERIFY2(clock->setMasterEnabled(false, QString(), &error), qPrintable(error));
		const quint32 totalWhileOff = clock->emittedTotal();
		clock->processAudioPeriod(frames, true, position, now += 1000000ULL);
		QCOMPARE(clock->emittedTotal(), totalWhileOff);

		// ... and on again while the song is STILL PLAYING, mid-song.
		QVERIFY2(clock->setMasterEnabled(true, QString(), &error), qPrintable(error));
		const quint32 totalBefore = clock->emittedTotal();
		clock->processAudioPeriod(frames, true, position, now += 1000000ULL);

		const QString measured = QStringLiteral("off=%1 before=%2 monitor=%3")
			.arg(totalWhileOff).arg(totalBefore)
			.arg(emittedSequence(*clock, totalBefore).join(QLatin1Char(',')));
		// A mid-song rise is a Song Position Pointer plus a CONTINUE - never a
		// START, which would claim the top of the song.
		QVERIFY2(clock->emittedCount(MidiClockMessage::Continue) >= 1u,
			qPrintable(QStringLiteral("no CONTINUE on re-enable: %1").arg(measured)));
		QVERIFY2(clock->emittedCount(MidiClockMessage::SongPosition) >= 1u,
			qPrintable(QStringLiteral("no position on re-enable: %1").arg(measured)));
		const QStringList transport =
			transportMessages(emittedSequence(*clock, totalBefore));
		QVERIFY2(transport.contains(QStringLiteral("continue"))
				&& transport.contains(QStringLiteral("song_position")),
			qPrintable(QStringLiteral("re-enable emitted %1").arg(measured)));
		QVERIFY2(!transport.contains(QStringLiteral("start")),
			qPrintable(QStringLiteral("a mid-song re-enable claimed a START: %1")
				.arg(measured)));
		// The pulses are back too: the transport edge is not the whole behaviour.
		QVERIFY2(clock->emittedCount(MidiClockMessage::Clock) >= 1u,
			qPrintable(QStringLiteral("no pulses after re-enable: %1").arg(measured)));
	}

	// ------------------------------------------------------------------ slave

	//! THE FOLLOWER WRITES THE SONG'S TEMPO, and only when it has a lock. This is
	//! the same call the control thread's poll makes (MidiClock::applyMeasuredTempo),
	//! driven here with synthetic pulses because an incoming clock cannot be
	//! injected into a running instance from outside the process.
	void slaveAppliesTheMeasuredTempoToTheSong()
	{
		MidiClock* clock = MidiClock::instance();
		Song* song = Engine::getSong();
		song->setTempo(100);

		// Enabled but UNLOCKED: with no clock arriving the transport may not move
		// and the tempo may not be written - the engine half of the contract the
		// socket transcript proves end to end.
		clock->setSlaveEnabled(true);
		QVERIFY(clock->slaveEnabled());
		QVERIFY(!clock->tracker().locked());
		QCOMPARE(clock->applyMeasuredTempo(), 0);
		QCOMPARE(song->getTempo(), 100);
		QVERIFY(!song->isPlaying());

		// Enabled and FOLLOWING: 48 pulses at 140 BPM over synthetic time.
		clock->setSlaveFollowTempo(true);
		const quint64 last = feedClockInput(clock, 140, 48, 1000000ULL);
		QVERIFY(clock->tracker().locked());
		QCOMPARE(qRound(clock->tracker().tempoBpm()), 140);
		QCOMPARE(clock->applyMeasuredTempo(), 140);
		QCOMPARE(song->getTempo(), 140);

		// Inside the dead band nothing is written: a follower that chased the
		// last digit would rewrite the project's tempo on every window.
		QCOMPARE(clock->applyMeasuredTempo(), 0);

		// And with following OFF the measurement is reported but never written.
		song->setTempo(100);
		clock->setSlaveFollowTempo(false);
		QCOMPARE(clock->applyMeasuredTempo(), 0);
		QCOMPARE(song->getTempo(), 100);

		// Leaving slave mode forgets the measurement.
		clock->setSlaveEnabled(false);
		QVERIFY(!clock->tracker().locked());
		QCOMPARE(clock->tracker().pulseCount(), 0);
		QVERIFY(last > 0);
	}

	//! THE FOLLOW PREFERENCE IS CONFIGURATION, THE MEASUREMENT IS NOT. Disabling
	//! the slave forgets the measurement (the tracker is reset), but the saved
	//! follow-tempo choice survives: a re-enable that names no flag must find the
	//! mode it was left in, or a plain stop throws the user's choice away.
	void slaveEnableTogglePreservesFollowTempoPreference()
	{
		MidiClock* clock = MidiClock::instance();
		Engine::getSong()->setTempo(100);
		clock->setSlaveEnabled(true);
		clock->setSlaveFollowTempo(true);
		clock->setSlaveEnabled(false);
		QVERIFY2(clock->slaveFollowTempo(), "disabling the slave cleared its follow preference");
		clock->setSlaveEnabled(true);
		// The pulses carry INJECTED timestamps a minute ahead of the monotonic
		// clock: the tracker drops its lock when no pulse arrived for half a
		// second, and the age it measures is the distance from the last pulse to
		// the audio period's own clock, so a pulse from the future is never aged
		// out. The measured tempo is 120 whatever the wall clock does.
		feedClockInput(clock, 120, 48, MidiClock::nowNs() + 60000000000ULL);
		QCOMPARE(clock->applyMeasuredTempo(), 120);
		QCOMPARE(Engine::getSong()->getTempo(), 120);
	}

	//! THE POINTER'S UNIT. A Song Position Pointer is expressed in MIDI BEATS -
	//! six clock pulses, i.e. a sixteenth note - and this engine resolves a
	//! sixteenth as twelve ticks. It is the one grid conversion that would
	//! otherwise only be checked by a hardware trace, so it is checked here.
	void theSongPositionPointerIsInMidiBeats()
	{
		QCOMPARE(MidiClock::songPositionOf(0), 0u);
		QCOMPARE(MidiClock::songPositionOf(TicksPerMidiBeat), 1u);
		QCOMPARE(MidiClock::songPositionOf(DefaultTicksPerBar), 16u);   // one 4/4 bar
		QCOMPARE(MidiClock::songPositionOf(DefaultTicksPerBar - 1), 15u); // truncated
		QCOMPARE(MidiClock::songPositionOf(-5), 0u);
		const qint64 lastRepresentableTick = static_cast<qint64>(TicksPerMidiBeat) * 0x3FFF;
		QCOMPARE(MidiClock::songPositionOf(lastRepresentableTick), 0x3FFFu);
		QCOMPARE(MidiClock::songPositionOf(lastRepresentableTick + TicksPerMidiBeat), 0x3FFFu);
	}

	//! The state a caller reads back reports the grid, the mode and - the part
	//! that would otherwise be a claim - that this release has no timecode.
	void stateReportsTheGridAndTheAbsentTimecode()
	{
		const QJsonObject state = MidiClock::instance()->stateJson();
		QCOMPARE(state.value(QStringLiteral("ticks_per_pulse")).toInt(), TicksPerMidiClockPulse);
		QCOMPARE(state.value(QStringLiteral("ticks_per_beat")).toInt(), TicksPerMidiBeat);
		QCOMPARE(state.value(QStringLiteral("pulses_per_quarter")).toInt(),
			MidiClockPulsesPerQuarter);
		QCOMPARE(state.value(QStringLiteral("mtc")).toString(), QStringLiteral("absent"));
		QVERIFY(state.contains(QStringLiteral("master")));
		QVERIFY(state.contains(QStringLiteral("slave")));
		const QJsonObject slave = state.value(QStringLiteral("slave")).toObject();
		QVERIFY(slave.contains(QStringLiteral("locked")));
		QVERIFY(slave.contains(QStringLiteral("tempo_error_bound_bpm")));
		QCOMPARE(slave.value(QStringLiteral("locked")).toBool(), false);
	}

	//! THE ASSEMBLER'S BYTE SLOTS. MidiClientRaw::consumeSystemCommon() stores
	//! a system-common payload by counting down from the message's length, and
	//! the completion reads a fixed slot: index 0 for a one-byte time-code
	//! quarter frame, index 0 plus index 1 shifted for a song position pointer.
	//! `2 - remaining` happens to agree for the two-byte form (2->0, 1->1) and
	//! does NOT for the one-byte form, where it wrote index 1 and completion read
	//! index 0 - so a time code reported a stale byte or zero. Both messages go
	//! through the real parser here, not the tracker directly.
	void systemCommonPayloadsLandInTheSlotsCompletionReads()
	{
		MidiClock* clock = MidiClock::instance();
		const MidiClockTracker& tracker = clock->tracker();
		ParsingRawClient client;

		// A song position pointer carries LSB first: beats 97 = 0x61, MSB 0.
		client.feed(0xF2);
		client.feed(0x61);
		client.feed(0x00);
		QCOMPARE(tracker.lastSongPosition(), 97);

		// A time-code quarter frame carries ONE nibble, and it must be the
		// value the engine reports. 0x25 has value 5 in its low nibble; a stale
		// index-0 byte from the message above (0x61) would report 1 instead.
		client.feed(0xF1);
		client.feed(0x25);
		QCOMPARE(tracker.lastTimeCode(), 0x05);

		// A second time code, different nibble, still reports itself rather than
		// the first one's value.
		client.feed(0xF1);
		client.feed(0x3A);
		QCOMPARE(tracker.lastTimeCode(), 0x0A);
	}

	//! An empty 'port' means "keep the current subscription", so the recorded REDO must
	//! re-apply the port the command actually ended up on. Capturing the raw (empty) argument
	//! makes restoreMaster UNSUBSCRIBE the very port the command kept.
	void masterRedoKeepsThePortTheCallKept()
	{
		MidiClock* clock = MidiClock::instance();
		const QString port = QStringLiteral("zene-bunny-test-port");
		const ControlResult first = run(QStringLiteral("clock.master_set"),
			{{QStringLiteral("enabled"), true}, {QStringLiteral("port"), port}});
		QVERIFY2(first.ok, qPrintable(first.errorMessage));
		QCOMPARE(clock->masterPort(), port);

		// Enabled again with NO port: the subscription is kept, and the state says so.
		const ControlResult again = run(QStringLiteral("clock.master_set"), {{QStringLiteral("enabled"), true}});
		QVERIFY2(again.ok, qPrintable(again.errorMessage));
		QCOMPARE(clock->masterPort(), port);

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(run(QStringLiteral("control.redo")).ok);
		QVERIFY2(clock->masterPort() == port,
			qPrintable(QStringLiteral("redo dropped the port subscription: '%1'").arg(clock->masterPort())));
	}

	//! clock.slave_set with only 'enabled: false' stops the follower; it must not also throw
	//! away the follow preference, or enabling it again without naming follow_tempo leaves
	//! following off - the user asked to stop, not to un-follow.
	void disablingTheSlaveKeepsItsFollowPreference()
	{
		MidiClock* clock = MidiClock::instance();
		QVERIFY(run(QStringLiteral("clock.slave_set"),
			{{QStringLiteral("enabled"), true}, {QStringLiteral("follow_tempo"), true}}).ok);
		QVERIFY(clock->slaveFollowTempo());

		QVERIFY(run(QStringLiteral("clock.slave_set"), {{QStringLiteral("enabled"), false}}).ok);
		QVERIFY(!clock->slaveEnabled());
		QVERIFY2(clock->slaveFollowTempo(), "disabling the slave cleared its follow preference");

		// And enabling it again without naming the flag follows again.
		QVERIFY(run(QStringLiteral("clock.slave_set"), {{QStringLiteral("enabled"), true}}).ok);
		QVERIFY(clock->slaveFollowTempo());
	}

	//! Channel pressure and program change carry one data byte; pitch bend is
	//! the 14-bit value in LSB/MSB order.
	void rawOutputEncodesPitchBendPressureAndProgramChange()
	{
		ParsingRawClient client;

		client.send(MidiEvent(MidiPitchBend, 5, 0x2345));
		QCOMPARE(client.bytes, QByteArray::fromHex("e54546"));
		client.bytes.clear();

		client.send(MidiEvent(MidiChannelPressure, 3, 0x64));
		QCOMPARE(client.bytes, QByteArray::fromHex("d364"));
		client.bytes.clear();

		client.send(MidiEvent(MidiProgramChange, 9, 0x2A));
		QCOMPARE(client.bytes, QByteArray::fromHex("c92a"));
	}

	//! THE PARSER'S INITIAL STATE. A raw device that is opened while another
	//! device is mid-message delivers a DATA byte before it has sent a status
	//! byte of its own; that byte belongs to no event this parser is
	//! assembling, so it must be dropped and must leave the parser where it
	//! was. midiParserData has no constructor and MidiClientRaw's is defaulted,
	//! so before this fix m_status / m_channel / m_bytes / m_bytesTotal and
	//! the payload slots were whatever the client's memory happened to hold,
	//! and the stray byte was assembled into an event out of them - over the
	//! storage poisoned to a note-on status, one leading data byte dispatched a
	//! phantom note built from the leftover channel, byte counter and payload,
	//! and a later status byte started counting from that leftover counter
	//! instead of from zero. Both bytes are fed through the real parser.
	void aFreshParserDiscardsALeadingDataByte()
	{
		PoisonedParsingRawClient client;
		client->retroCapture().arm(true);

		// The first byte off this wire is data, not status: nothing of it.
		client->feed(0x40);
		QCOMPARE(static_cast<qulonglong>(client->retroCapture().ring().bufferedCount()),
			static_cast<qulonglong>(0));

		// The parser is therefore still at the start of a message, so the next
		// real message is the first event, with its own key and velocity.
		client->feed(0x90);
		client->feed(0x3C);
		client->feed(0x64);
		QCOMPARE(static_cast<qulonglong>(client->retroCapture().ring().bufferedCount()),
			static_cast<qulonglong>(1));

		std::vector<RetroMidiEvent> window(1);
		QCOMPARE(static_cast<qulonglong>(client->retroCapture().ring().copyOut(window.data(), window.size())),
			static_cast<qulonglong>(1));
		QCOMPARE(static_cast<unsigned>(window[0].type), static_cast<unsigned>(lmms::MidiNoteOn));
		QCOMPARE(static_cast<unsigned>(window[0].param1), 0x3Cu);
		QCOMPARE(static_cast<unsigned>(window[0].param2), 0x64u);
	}

	// ------------------------------------------------------------------- A16

	//! THE CONTRACT ROWS. Not "a row exists" - the CLASS each id declares, read
	//! out of the table, because the whole point of clock.slave_set being
	//! `snapshot` is that a tempo-following slave has no trivially invertible
	//! answer and the table says so instead of the handler asserting otherwise.
	void theGroupCarriesTheDocumentedA16Classes()
	{
		const control::ReversibilityTable& table = control::ReversibilityTable::instance();
		auto cls = [&table](const QString& id) {
			const control::ReversibilityEntry* entry = table.lookup(id);
			return entry != nullptr ? entry->cls : control::ReversibilityClass::NotMutating;
		};
		const control::ReversibilityEntry* state = table.lookup(QStringLiteral("clock.get_state"));
		QVERIFY(state != nullptr);
		QCOMPARE(cls(QStringLiteral("clock.get_state")), control::ReversibilityClass::NotMutating);
		QCOMPARE(cls(QStringLiteral("clock.master_set")), control::ReversibilityClass::TrueInverse);
		QCOMPARE(cls(QStringLiteral("clock.slave_set")), control::ReversibilityClass::Snapshot);
		QVERIFY(!state->reversible);

		// The slave row must NAME the part of the command its inverse cannot
		// restore, and must offer the fallback that does. A row that said only
		// "the configuration is restored" would be the overclaim this class
		// exists to prevent.
		const control::ReversibilityEntry* slave = table.lookup(QStringLiteral("clock.slave_set"));
		QVERIFY(slave != nullptr);
		QVERIFY2(slave->reason.contains(QStringLiteral("trajectory")),
			qPrintable(slave->reason));
		QVERIFY2(slave->fallback.contains(QStringLiteral("transport.set_tempo")),
			qPrintable(slave->fallback));
	}
};

QTEST_GUILESS_MAIN(MidiClockTest)
#include "MidiClockTest.moc"
