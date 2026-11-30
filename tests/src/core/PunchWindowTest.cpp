/*
 * PunchWindowTest.cpp - R2.4: the punch region's frame-accurate audio gate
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

/*! punchFramesForPeriod() decides, once per engine period on the render thread, which frames
 *  the armed recorders take. Every case a punch pass meets is held here as arithmetic, then
 *  the whole pass is held end to end: a long run of periods over a region captures exactly
 *  the region's frames - no frame twice, none missing, none outside.
 */

#include <QtTest>

#include <limits>

#include "PunchWindow.h"

using namespace lmms;

namespace
{

constexpr double kFpt = 100.0;  // frames per tick, so ticks read as hundreds of frames
constexpr f_cnt_t kPeriod = 256;

/*! A value the optimiser cannot see through: it arrives through a volatile, the way a
 *  corrupt tempo or a jammed transport position reaches the render thread. The conversion
 *  is undefined behaviour, so a build may produce any value for it - cluster 3393 records a
 *  GCC 13 build folding a literal NaN to 0, which made a regression test pass. A volatile
 *  load keeps the conversion a runtime one, where this toolchain (GCC 16.2.1) yields 2^63. */
double opaqueDouble(double value)
{
	volatile double stored = value;
	return stored;
}

double opaqueNaN() { return opaqueDouble(std::numeric_limits<double>::quiet_NaN()); }

} // namespace

class PunchWindowTest : public QObject
{
	Q_OBJECT

private slots:
	void noArmedRegionCapturesEverything()
	{
		const PunchFrames all = punchFramesForPeriod(false, false, 12345.0, kFpt, kPeriod, 0, 0);
		QCOMPARE(all.begin, f_cnt_t{0});
		QCOMPARE(all.end, kPeriod);
	}

	void anArmedRegionWithTheTransportStoppedCapturesNothing()
	{
		QCOMPARE(punchFramesForPeriod(true, false, 0.0, kFpt, kPeriod, 0, 100).count(), f_cnt_t{0});
	}

	void aPeriodEntirelyInsideCapturesItWhole()
	{
		// Region ticks [10, 20) = frames [1000, 2000); the period [1200, 1456).
		const PunchFrames inside = punchFramesForPeriod(true, true, 1200.0, kFpt, kPeriod, 10, 20);
		QCOMPARE(inside.begin, f_cnt_t{0});
		QCOMPARE(inside.end, kPeriod);
	}

	void punchInMidPeriodStartsAtThatFrame()
	{
		// The period [900, 1156) meets punch-in at song frame 1000 = its frame 100.
		const PunchFrames in = punchFramesForPeriod(true, true, 900.0, kFpt, kPeriod, 10, 20);
		QCOMPARE(in.begin, f_cnt_t{100});
		QCOMPARE(in.end, kPeriod);
	}

	void punchOutMidPeriodStopsBeforeThatFrame()
	{
		// The period [1900, 2156) meets punch-out at song frame 2000 = its frame 100.
		const PunchFrames out = punchFramesForPeriod(true, true, 1900.0, kFpt, kPeriod, 10, 20);
		QCOMPARE(out.begin, f_cnt_t{0});
		QCOMPARE(out.end, f_cnt_t{100});
	}

	void periodsBeforeAndAfterCaptureNothing()
	{
		QCOMPARE(punchFramesForPeriod(true, true, 0.0, kFpt, kPeriod, 10, 20).count(), f_cnt_t{0});
		QCOMPARE(punchFramesForPeriod(true, true, 2000.0, kFpt, kPeriod, 10, 20).count(), f_cnt_t{0});
	}

	void aRegionInsideOnePeriodIsCutOutOfIt()
	{
		// Ticks [1, 2) = frames [100, 200) inside the period [0, 256).
		const PunchFrames cut = punchFramesForPeriod(true, true, 0.0, kFpt, kPeriod, 1, 2);
		QCOMPARE(cut.begin, f_cnt_t{100});
		QCOMPARE(cut.end, f_cnt_t{200});
	}

	void aFractionalTickRateIsExactOverAWholePass()
	{
		// 140 BPM at 44.1 kHz is 393.75 frames/tick: a region of 96 ticks is 37800
		// frames. Walk a pass period by period and count what the gate lets through.
		const double fpt = 393.75;
		const tick_t begin = 48;
		const tick_t end = 144;
		long long captured = 0;
		f_cnt_t lastEnd = 0;
		for (double start = 0.0; start < 80000.0; start += kPeriod)
		{
			const PunchFrames window = punchFramesForPeriod(true, true, start, fpt, kPeriod, begin, end);
			QVERIFY(window.begin <= window.end && window.end <= kPeriod);
			captured += window.count();
			lastEnd = window.end;
		}
		Q_UNUSED(lastEnd)
		QCOMPARE(captured, static_cast<long long>((end - begin) * fpt));
	}

	/*! Cluster 3393: a NaN or infinite tempo used to survive the guard (`NaN <= 0.0` is
	 *  false) and reach `static_cast<f_cnt_t>` of a NaN, which the standard leaves
	 *  undefined and which produced a frame index far outside the period. A position the
	 *  gate cannot compute is not a position to record at: it captures nothing, exactly as
	 *  the other invalid states in the same guard do. */
	void aNonFiniteTempoCapturesNothing()
	{
		// Ticks [10, 20) = frames [1000, 2000), the period [1200, 1456): a finite tempo
		// captures it whole (the existing case), an unusable one must capture none of it.
		const PunchFrames nanFpt =
			punchFramesForPeriod(true, true, 1200.0, opaqueNaN(), kPeriod, 10, 20);
		QCOMPARE(nanFpt.begin, f_cnt_t{0});
		QCOMPARE(nanFpt.end, f_cnt_t{0});

		// An infinite tempo passes `framesPerTick <= 0.0` too, and 0 frames/tick * an
		// infinite rate is a NaN: the punch-in at tick 0 is the case that reached the cast.
		const PunchFrames infiniteFpt = punchFramesForPeriod(true, true, 0.0,
			std::numeric_limits<double>::infinity(), kPeriod, 0, 20);
		QCOMPARE(infiniteFpt.begin, f_cnt_t{0});
		QCOMPARE(infiniteFpt.end, f_cnt_t{0});
	}

	/*! The other non-finite input the same guard let through: the period's own start frame. */
	void aNonFinitePeriodStartCapturesNothing()
	{
		const PunchFrames nanStart = punchFramesForPeriod(true, true, opaqueNaN(), kFpt,
			kPeriod, 10, 20);
		QCOMPARE(nanStart.begin, f_cnt_t{0});
		QCOMPARE(nanStart.end, f_cnt_t{0});

		// A period that starts at -infinity puts both bounds at +infinity before the clamp.
		const PunchFrames earlyStart = punchFramesForPeriod(true, true,
			-std::numeric_limits<double>::infinity(), kFpt, kPeriod, 10, 20);
		QCOMPARE(earlyStart.begin, f_cnt_t{0});
		QCOMPARE(earlyStart.end, f_cnt_t{0});
	}

	/*! The guard must reject only what it cannot compute. A tempo large enough that
	 *  tick * rate overflows a double is still a usable rate for the bounds the clamp can
	 *  reach, and a merely very large rate must still cut the region exactly. */
	void aHugeFiniteTempoStillCutsTheRegion()
	{
		// 1e9 frames per tick: ticks [10, 20) = frames [1e10, 2e10). The period starts at
		// 1e10 + 50, so it lies 50 frames inside the region: all of it is captured.
		const PunchFrames inside = punchFramesForPeriod(true, true, 1e10 + 50.0, 1e9, kPeriod, 10, 20);
		QCOMPARE(inside.begin, f_cnt_t{0});
		QCOMPARE(inside.end, kPeriod);

		// 1e308 frames per tick: both bounds clamp to the end of the period (the region is
		// unreachably far ahead), which is arithmetic on infinities, not a NaN.
		const PunchFrames overflowed = punchFramesForPeriod(true, true, 900.0, 1e308, kPeriod, 10, 20);
		QCOMPARE(overflowed.count(), f_cnt_t{0});
	}
};

QTEST_GUILESS_MAIN(PunchWindowTest)
#include "PunchWindowTest.moc"
