/*
 * BiquadSectionTest.cpp - channel indexing of the shared biquad section (new-p16-306) and the
 * one-pole smoothing coefficient its devices share (new-p17-238).
 *
 * This file is part of Zene Studio (an LMMS-derived product).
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

#include <QtTest>

#include <cmath>
#include <cstring>
#include <limits>

#include "BiquadDesign.h"

using namespace lmms;

namespace {

// y = x + x1: the output shows the previous input of the same channel, so each channel's state reads back.
BiquadCoefficients delayAndAdd()
{
	return BiquadCoefficients{1.f, 1.f, 0.f, 0.f, 0.f};
}

// The section sits between two sentinels: a write before or after its arrays lands in one of them.
struct Guarded
{
	float before = 7.f;
	BiquadSection<2> section;
	float after = 7.f;
};

} // namespace

class BiquadSectionTest : public QObject
{
	Q_OBJECT

private slots:
	void validChannelsKeepSeparateState();
	void outOfRangeChannelPassesInputThroughAndTouchesNothing();
	void zeroMillisecondsSettleAtOnce();
	void positiveMillisecondsKeepTheExponentialFormula();
};

void BiquadSectionTest::validChannelsKeepSeparateState()
{
	BiquadSection<2> section;
	section.set(delayAndAdd());

	// Channel 0 gets its impulse first and channel 1 a step later: each keeps its own delay line.
	QCOMPARE(section.run(1.f, 0), 1.f);
	QCOMPARE(section.run(0.f, 1), 0.f);
	QCOMPARE(section.run(0.f, 0), 1.f);
	QCOMPARE(section.run(1.f, 1), 1.f);
	QCOMPARE(section.run(0.f, 0), 0.f);
	QCOMPARE(section.run(0.f, 1), 1.f);
}

void BiquadSectionTest::outOfRangeChannelPassesInputThroughAndTouchesNothing()
{
	Guarded g;
	g.section.set(delayAndAdd());
	QCOMPARE(g.section.run(1.f, 0), 1.f);  // channel 0 now holds x = 1 as its delayed sample
	const Guarded snapshot = g;

	// A volatile index keeps the compiler from folding the out-of-range access away.
	volatile int channel = 2;
	QCOMPARE(g.section.run(0.25f, channel), 0.25f);
	channel = -1;
	QCOMPARE(g.section.run(0.25f, channel), 0.25f);

	// Neither the sentinels nor the section's coefficients and channel state may have moved.
	QVERIFY2(std::memcmp(&g, &snapshot, sizeof(Guarded)) == 0,
		"an out-of-range channel wrote outside the section's channel state");

	// And channel 0 still delivers the sample it was holding.
	QCOMPARE(g.section.run(0.f, 0), 1.f);
}

// The failure path: a device's attack or release at 0 ms means "no smoothing", so the value takes
// the new level in the next sample. The coefficient is therefore 0; it used to be exp(-1) = 0.368,
// which kept about 37 % of the previous value every sample.
void BiquadSectionTest::zeroMillisecondsSettleAtOnce()
{
	const float instant = settleCoefficient(0.f, 48000.f);
	QVERIFY2(instant == 0.f, qPrintable(QStringLiteral("0 ms settled with %1, not 0").arg(instant)));
	QVERIFY2(settleCoefficient(0.f, 192000.f) == 0.f, "0 ms must settle at once at any rate");

	// The one-pole every caller runs, y := x + k (y - x), drops the held value in one step.
	float envelope = 1.f;
	const float level = 0.25f;
	envelope = level + instant * (envelope - level);
	QCOMPARE(envelope, level);

	// A time that cannot be used is the same case rather than a slower one: a NaN coefficient
	// would poison the envelope for the rest of the render.
	QVERIFY2(settleCoefficient(-5.f, 48000.f) == 0.f, "a negative time must settle at once");
	QVERIFY2(settleCoefficient(std::numeric_limits<float>::quiet_NaN(), 48000.f) == 0.f,
		"a non-finite time must settle at once");

	// The guard is for a nonpositive time, not a floor at one sample: 0.001 ms at 48 kHz is 0.048
	// of a sample, so the coefficient is exp(-20.8), far under exp(-1) = 0.368.
	QVERIFY2(settleCoefficient(0.001f, 48000.f) < 1e-6f, "a sub-sample time must not be floored to one sample");
}

// The normal path and the reconfiguration paths: a positive time keeps the exponential formula,
// longer times settle slower, a faster rate settles slower for the same time, and nothing is kept
// between calls.
void BiquadSectionTest::positiveMillisecondsKeepTheExponentialFormula()
{
	const double rate = 48000.0;
	for (const float ms : {0.5f, 5.f, 80.f, 250.f, 500.f})
	{
		const float expected = static_cast<float>(std::exp(-1.0 / (static_cast<double>(ms) * 0.001 * rate)));
		const float actual = settleCoefficient(ms, rate);
		QVERIFY2(std::fabs(actual - expected) <= 1e-6f,
			qPrintable(QStringLiteral("%1 ms: %2, expected %3").arg(ms).arg(actual).arg(expected)));
	}

	QVERIFY(settleCoefficient(5.f, 48000.f) < settleCoefficient(80.f, 48000.f));
	QVERIFY(settleCoefficient(80.f, 48000.f) < settleCoefficient(80.f, 96000.f));

	// A very long time is still a valid one-pole coefficient: it approaches 1 without passing it.
	const float veryLong = settleCoefficient(1e5f, 48000.f);
	QVERIFY(veryLong > 0.9999f);
	QVERIFY(veryLong <= 1.f);
}

QTEST_APPLESS_MAIN(BiquadSectionTest)

#include "BiquadSectionTest.moc"
