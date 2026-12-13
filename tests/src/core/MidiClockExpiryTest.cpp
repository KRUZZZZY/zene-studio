/*
 * MidiClockExpiryTest.cpp - the lock timeout belongs to the pulse WINDOW, not to
 *                           the lock (cluster new-p17-98)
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

/*! A clock pulse stream is measured over a WINDOW of 24 intervals, and a stream
 *  that stops mid-window has no more timing to offer: the window is aged out
 *  after `MidiClockTracker::LockTimeoutMs` whether or not it ever locked.
 *  `update()` used to return at once while the tracker was unlocked, so the ten
 *  timestamps of a partial stream outlived the pause, and the pulses that came
 *  after it measured ACROSS the gap - a window several times too slow (the
 *  failure this file was written against reported 1500 ms for a stream that
 *  paused for one second) whose drift check then threw the lock away, so the
 *  follower needed a whole extra quarter note before it locked at all.
 *
 *  Siblings held here: a pause SHORTER than the timeout keeps its window (the
 *  expiry may not become "drop the window on any update"), and the expiry runs
 *  through `MidiClock::processAudioPeriod()` - the ONE caller of `update()` in
 *  the tree - not only through a direct call a test could special-case.
 *
 *  Every timestamp is injected; there is no sleep, no wall clock and no thread
 *  in this file, so the result cannot depend on the machine's speed.
 *
 *  Own binary rather than a slot in MidiClockTest.cpp: that file is at exactly
 *  500 code lines, which is this fork's file-length ratchet
 *  (tests/file-length-gate.sh), so the regression lives in its own source and
 *  target - the same reason BrowserPreviewWindowTest.cpp has one (cluster 102).
 */

#include <QtTest>

#include <cmath>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "MidiClock.h"

using namespace lmms;

namespace
{

//! The interval between two clock pulses at \a bpm, in nanoseconds, from the
//! grid: MidiClockPulsesPerQuarter pulses to a quarter note.
quint64 pulseIntervalNs(int bpm)
{
	return 60000000000ULL / (static_cast<quint64>(bpm) * MidiClockPulsesPerQuarter);
}

//! Feed \a pulses clock pulses at \a bpm into \a tracker from \a timestampNs, and
//! return the timestamp of the LAST one. Synthetic time, the shape the MIDI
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

//! The same pulses through the ENGINE's own input entry point - the one the MIDI
//! client's reader thread calls - so the caller half is measured on its real path.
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

} // namespace

class MidiClockExpiryTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		QVERIFY(Engine::audioEngine() != nullptr);
		// The test drives the clock's periods itself; the Dummy device's own periods
		// (Song.cpp's call) would interleave with the one this file calls.
		Engine::audioEngine()->audioDev()->stopProcessing();
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void cleanup()
	{
		// The clock is one object for the whole run: never leave a follower on.
		MidiClock::instance()->setSlaveEnabled(false);
	}

	//! THE WINDOW AGES WHETHER OR NOT IT LOCKED. Ten pulses (nine intervals) are
	//! not a window yet; a pause past the timeout must drop them, so the resumed
	//! stream is measured over one quarter note of its OWN pulses and locks at its
	//! own rate. Without the fix the same feed stays unlocked and reports the
	//! window that spans the pause.
	void trackerAgesOutAPartialStreamThatNeverLocked()
	{
		MidiClockTracker tracker;
		const quint64 paused = feedPulses(tracker, 120, 10, 1000000ULL);
		QVERIFY2(!tracker.locked(), "ten pulses are not a window: 24 intervals are");

		// The audio period ages the tracker while it is still unlocked. Nothing may
		// lock on a stale partial stream, so only the window is dropped.
		tracker.update(paused + 600000000ULL);
		QVERIFY2(!tracker.locked(), "a stale partial stream must not lock on its own");

		feedPulses(tracker, 120, 25, paused + 1000000000ULL);
		const QString measured = QStringLiteral("locked=%1 tempo=%2 window=%3 ms")
			.arg(tracker.locked()).arg(tracker.tempoBpm()).arg(tracker.windowMs());
		QVERIFY2(tracker.locked(),
			qPrintable(QStringLiteral("the resumed stream did not lock: %1").arg(measured)));
		QCOMPARE(qRound(tracker.tempoBpm()), 120);
		QVERIFY2(std::fabs(tracker.windowMs() - 500.0) < 1.0,
			qPrintable(QStringLiteral("the measured window spans the pause: %1").arg(measured)));
	}

	//! THE SAME LIMIT FROM THE OTHER SIDE: a pause SHORTER than the timeout keeps
	//! the window it opened, exactly as it keeps the lock. Fifteen intervals then
	//! finish the quarter note opened BEFORE the pause; a discarded window would
	//! need 24 more and could not lock here.
	void trackerKeepsAPartialWindowAcrossAShortPause()
	{
		MidiClockTracker tracker;
		const quint64 opened = feedPulses(tracker, 120, 10, 1000000ULL);
		tracker.update(opened + 100000000ULL);
		QVERIFY(!tracker.locked());

		feedPulses(tracker, 120, 15, opened + 100000000ULL);
		QVERIFY2(tracker.locked(), "a pause inside LockTimeoutMs discarded the open window");
	}

	//! ... AND THROUGH ITS ONE CALLER. The audio period is what ages the tracker,
	//! so a follower's period - not a direct `update()` - has to drop the stale
	//! partial window for a resumed device to lock again.
	void slaveAgesAPartialStreamThroughTheAudioPeriod()
	{
		MidiClock* clock = MidiClock::instance();
		clock->setSlaveEnabled(true);
		const quint64 paused = feedClockInput(clock, 120, 10, 1000000ULL);
		QVERIFY2(!clock->tracker().locked(), "ten pulses must not lock");

		clock->processAudioPeriod(512, false, 0, paused + 600000000ULL);
		QVERIFY2(!clock->tracker().locked(), "a stale partial stream must not lock on its own");

		feedClockInput(clock, 120, 25, paused + 1000000000ULL);
		QVERIFY2(clock->tracker().locked(),
			"the follower's own period kept the stale window: the resumed stream cannot lock");
		QCOMPARE(qRound(clock->tracker().tempoBpm()), 120);
	}
};

QTEST_GUILESS_MAIN(MidiClockExpiryTest)
#include "MidiClockExpiryTest.moc"
