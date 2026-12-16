/*
 * DspLoadProbeTest.cpp - a stalled period cannot store an infinite load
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

/*! Cluster new-p23-89: `DspLoadProbe` folds `100 * took / period` into an
 *  atomic float, and `SynthesisLoad::fold` (its sibling, sharing the
 *  smoothing) folds `100 * nanos * 1e-9 / periodSeconds` the same way.
 *  `took` is a real clock reading, so the stall that makes the probe's
 *  quotient overflow float (~10^26 years at this tree's periods) cannot be
 *  driven here; the fold's arithmetic is instead driven through its public
 *  seam with an injected (tiny) `periodSeconds`, which produces the same
 *  overflowing percent deterministically - no clock, thread, sleep or race.
 *  An extreme-but-finite percent must saturate to a finite stored load, and
 *  the next ordinary period must bring the figure back down (one bad sample
 *  must not pin the smoothed load at infinity forever). Every assertion
 *  here is on `percent()`, which is finite only when the stored load is. */

#include <QtTest>

#include <cmath>
#include <limits>

#include "RenderDiagnostics.h"

using namespace lmms;

namespace
{

// Folds `nanos` nanoseconds over `periodSeconds` seconds into `load`.
void foldedWith(SynthesisLoad& load, std::uint64_t nanos, double periodSeconds, std::uint64_t period)
{
	load.add(std::chrono::nanoseconds(static_cast<std::int64_t>(nanos)));
	load.fold(period, periodSeconds);
}

// The percent `fold` computes for one nanosecond over 1e-301 s is 1e300 %:
// a finite double far past the largest float.
constexpr double kTinyPeriodSeconds = 1e-301;

} // namespace

class DspLoadProbeTest : public QObject
{
	Q_OBJECT

private slots:
	// The finding: an extreme percent must not store infinity. `percent()`
	// is the readout; an infinite stored load would read back infinite.
	void aHugePercentStaysFinite()
	{
		SynthesisLoad load;
		foldedWith(load, 1, kTinyPeriodSeconds, 1);
		const float percent = load.percent(1);
		QVERIFY2(std::isfinite(percent), "the folded load is not finite");
	}

	// One bad sample must not pin the figure: the next ordinary fold brings
	// it back. With infinity stored, `inf + (next - inf) * 0.1` is NaN and
	// the figure never recovers.
	void theNextOrdinarySampleRecovers()
	{
		SynthesisLoad load;
		foldedWith(load, 1, kTinyPeriodSeconds, 1);
		QVERIFY(std::isfinite(load.percent(1)));

		// One ordinary nanosecond of a millisecond period: ~0.0001 %.
		load.add(std::chrono::nanoseconds(1));
		load.fold(2, 0.001);
		const float percent = load.percent(2);
		QVERIFY2(std::isfinite(percent), "the load did not recover from a huge sample");
		QVERIFY2(percent < static_cast<float>(std::numeric_limits<float>::max()),
			"the load did not come back down from the saturated sample");
	}

	// The normal path is unchanged: an ordinary percent folds exactly as
	// before (`previous + (percent - previous) * Smoothing`). One
	// millisecond at 25 % is 250 microseconds.
	void anOrdinaryPercentFoldsExactly()
	{
		SynthesisLoad load;
		foldedWith(load, 250000, 0.001, 1);
		QCOMPARE(load.percent(1), 2.5f);
	}

	// A zero periodSeconds is refused by `fold` (it returns without
	// touching the stored load), so the figure stays at its start.
	void aZeroPeriodLeavesTheLoadAlone()
	{
		SynthesisLoad load;
		load.add(std::chrono::nanoseconds(250000));
		load.fold(1, 0.0);
		QCOMPARE(load.percent(1), 0.0f);
	}
};

QTEST_GUILESS_MAIN(DspLoadProbeTest)
#include "DspLoadProbeTest.moc"
