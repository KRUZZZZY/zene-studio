/*
 * FrozenTakeCapacityTest.cpp - the frozen take's overlapping-pass allowance is computed on widened spans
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
 *
 */

// Cluster new-p14-354: Track::updateFrozenVoiceCapacity() derived the take's and the loop's length by
// subtracting two tick_t (int32) endpoints. A take from INT32_MIN to INT32_MAX is 2^32 - 1 ticks, which that
// subtraction overflows (it wrapped to -1, i.e. an enormous unsigned length), so the pass allowance jumped to
// the pool maximum instead of the eight the take needs. The allowance is observed through the public path:
// how many overlapping passes Track::play() lets start before it refuses one and counts an overflow.
//
// Those slots hold the allowance steady, but they cannot fail on the old code: signed overflow is undefined, and
// GCC -O2 compiles the old subtraction to the correct 2^32 - 1. capacitySpansNeedNoSignedTickSubtraction() is the
// slot that does, by asking a -fsanitize=signed-integer-overflow build of the product's Track.cpp (see
// tests/CMakeLists.txt, TrackSpanUbsanProbe) whether the function still has a checked tick_t subtraction.

#include <QtTest>
#include <QProcess>
#include <QTemporaryDir>

#include <cstdint>
#include <limits>

#include "AudioEngine.h"
#include "AudioEngineWorkerThread.h"
#include "AudioDevice.h"
#include "Engine.h"
#include "SampleTrack.h"
#include "Song.h"
#include "Track.h"
#include "TakeLaneTestSupport.h"

using namespace lmms;

namespace
{

constexpr int PassAttempts = 40;

//! A fresh sample track frozen to a tone take over [@a takeStart, @a takeEnd) with the song loop set as given.
SampleTrack* freezeWithLoop(QTemporaryDir& scratch, tick_t takeStart, tick_t takeEnd, tick_t loopBegin, tick_t loopEnd)
{
	const QString wav = taketest::writeToneWav(scratch.filePath(QStringLiteral("take.wav")), 440.0);
	if (wav.isEmpty()) { return nullptr; }
	Song* const song = Engine::getSong();
	song->clearProject();
	Timeline& timeline = song->getTimeline(Song::PlayMode::Song);
	timeline.setLoopPoints(TimePos(loopBegin), TimePos(loopEnd));
	timeline.setLoopEnabled(true);
	auto* const track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
	if (track == nullptr) { return nullptr; }
	QString reason;
	return track->freezeTo(wav, takeStart, takeEnd, {}, &reason) ? track : nullptr;
}

//! Starts a new pass at @a position until Track::play() refuses one; returns how many it let start.
//! A mute then unmute ends the previous pass (the take's pass latch), as a stop or loop would.
int passesAllowed(SampleTrack* track, tick_t position)
{
	AudioEngine* const audio = Engine::audioEngine();
	int started = 0;
	for (int i = 0; i < PassAttempts; ++i)
	{
		track->getMutedModel()->setValue(true);
		track->getMutedModel()->setValue(false);
		if (!track->play(TimePos(position), audio->framesPerPeriod(), 0, -1)) { break; }
		++started;
	}
	audio->removePlayHandlesOfTypes(track, PlayHandle::Type::SamplePlayHandle);
	return started;
}

} // namespace

class FrozenTakeCapacityTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();  // the test drives the passes itself
		AudioEngineWorkerThread::setDeterministicProcessing(true);
	}

	void cleanupTestCase()
	{
		AudioEngineWorkerThread::setDeterministicProcessing(false);
		Engine::destroy();
	}

	//! A take of 4800 ticks under a 480-tick loop needs ten overlapping passes (the unchanged path).
	void shortLoopRaisesTheAllowanceAboveEight()
	{
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		SampleTrack* const track = freezeWithLoop(scratch, 0, 4800, 0, 480);
		QVERIFY(track != nullptr);
		QCOMPARE(passesAllowed(track, 0), 10);
	}

	//! The take spans INT32_MIN..INT32_MAX (2^32 - 1 ticks) and the loop is long: five passes would do, so the
	//! former eight-pass allowance holds. The wrapped subtraction made it the pool maximum (40 starts here).
	void fullRangeTakeKeepsTheEightPassAllowance()
	{
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		constexpr tick_t lo = std::numeric_limits<tick_t>::min();
		constexpr tick_t hi = std::numeric_limits<tick_t>::max();
		SampleTrack* const track = freezeWithLoop(scratch, lo, hi, 0, 1000000000);
		QVERIFY(track != nullptr);
		QCOMPARE(passesAllowed(track, lo), 8);
	}

	//! A loop spanning INT32_MIN..INT32_MAX over a take inside it: the loop length must not wrap either.
	void fullRangeLoopKeepsTheEightPassAllowance()
	{
		QTemporaryDir scratch;
		QVERIFY(scratch.isValid());
		constexpr tick_t lo = std::numeric_limits<tick_t>::min();
		constexpr tick_t hi = std::numeric_limits<tick_t>::max();
		SampleTrack* const track = freezeWithLoop(scratch, 0, 4800, lo, hi);
		QVERIFY(track != nullptr);
		QCOMPARE(passesAllowed(track, 0), 8);
	}

#ifdef ZENE_TRACK_UBSAN_PROBE_OBJECT
	//! Track.cpp built with signed-integer-overflow checks: updateFrozenVoiceCapacity() must hold none. Each take
	//! or loop span taken as a tick_t subtraction leaves a __ubsan_handle_sub_overflow call, which the INT32_MIN to
	//! INT32_MAX cases above reach; widened to 64 bits the checks fold away.
	void capacitySpansNeedNoSignedTickSubtraction()
	{
		QProcess objdump;
		objdump.start(QStringLiteral(ZENE_OBJDUMP), {QStringLiteral("-dr"), QStringLiteral("--no-show-raw-insn"),
			QStringLiteral("--disassemble=_ZN4lmms5Track25updateFrozenVoiceCapacityEbii"),
			QStringLiteral(ZENE_TRACK_UBSAN_PROBE_OBJECT)});
		QVERIFY2(objdump.waitForFinished(-1), qPrintable(objdump.errorString()));
		QCOMPARE(objdump.exitCode(), 0);
		const QString listing = QString::fromLocal8Bit(objdump.readAllStandardOutput());
		// Not vacuous: the function was found in the listing (an unknown symbol prints nothing).
		QVERIFY2(listing.contains(QStringLiteral("<_ZN4lmms5Track25updateFrozenVoiceCapacityEbii>:")),
			qPrintable(listing));
		QVERIFY2(!listing.contains(QStringLiteral("__ubsan_handle_")), qPrintable(listing));
	}
#endif
};

QTEST_GUILESS_MAIN(FrozenTakeCapacityTest)
#include "FrozenTakeCapacityTest.moc"
