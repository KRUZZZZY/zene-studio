/*
 * MathTest.cpp
 *
 * Copyright (c) 2023 Johannes Lorenz <jlsf2013$users.sourceforge.net, $=@>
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

#include <QObject>
#include <QProcess>
#include <cstdint>
#include <limits>
#include <thread>
#include <type_traits>
#include <QtTest>

#include <cmath>
#include <limits>
#include <numbers>
#include <string>

#include "lmms_math.h"
// Expose only Lfo's state in this translation unit so tests can seed it
// deterministically against both the fixed and original implementations.
#define private public
#include "../../../plugins/Delay/Lfo.h"
#undef private
#include "../../../plugins/Delay/Lfo.cpp"

static void initializeLfoStateForTest(lmms::Lfo& lfo)
{
	constexpr int sampleRate = 48000;
	lfo.m_frequency = 1.0;
	lfo.m_phase = 0.0;
	lfo.m_twoPiOverSr = 2 * std::numbers::pi_v<float> / sampleRate;
	lfo.m_increment = lfo.m_frequency * lfo.m_twoPiOverSr;
	lfo.m_samplerate = sampleRate;
}

class MathTest : public QObject
{
	Q_OBJECT
private slots:
	void FastRandExtremeExclusiveRangeTest()
	{
		using namespace lmms;
		const auto value = fastRand(std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
		QVERIFY(value > std::numeric_limits<int>::min());
	}

	void FastRandExtremeInclusiveRangeTest()
	{
		using namespace lmms;
		const auto value = fastRandInc(std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
		QVERIFY(value > std::numeric_limits<int>::min());
	}

	// cluster new-p14-154: the overflow branch divides by 32767 while fastRand()
	// tops out at 32767 (% 32768), so the max draw maps onto the full width and
	// the inclusive high endpoint is reachable. The line-101 doc claimed a
	// 32766 max, under which the endpoint could never be produced. Runs on a
	// fresh thread, whose thread_local seed starts at 1, so the endpoint is
	// hit at draw 58509 (0-indexed 58508). The 1,000,000 cap is far past that.
	void FastRandIncWideRangeReachesHighEndpointTest()
	{
		using namespace lmms;
		constexpr int kMin = std::numeric_limits<int>::min();
		bool sawHighEnd = false;
		bool inBounds = true;
		std::thread worker([&] {
			for (int i = 0; i < 1000000 && !sawHighEnd; ++i)
			{
				const int value = fastRandInc(kMin, 0);
				inBounds = inBounds && value >= kMin && value <= 0;
				sawHighEnd = value == 0;
			}
		});
		worker.join();
		QVERIFY2(inBounds, "fastRandInc(INT_MIN, 0) escaped its range");
		QVERIFY2(sawHighEnd, "fastRandInc(INT_MIN, 0) never returned its high endpoint 0");
	}

	// cluster new-p14-154 (round 2): for 64-bit overflow widths the multiply
	// form (draw * width * 1/32767) can round one ULP below the width
	// (width 18446744073709371393 = 2^64-180223 truncates to width-1), so the
	// max draw never reaches the inclusive high endpoint. Range starts at
	// INT64_MIN so it takes the overflow branch. Fresh thread: max draw at
	// iteration 58508; the 1,000,000 cap is a safety bound.
	void FastRandIncWideInt64OverflowRangeReachesHighEndpointTest()
	{
		using namespace lmms;
		using Int64 = std::int64_t;
		constexpr Int64 kMin = std::numeric_limits<Int64>::min();
		constexpr auto kHigh = static_cast<Int64>(static_cast<std::uint64_t>(kMin) + 18446744073709371393ULL);
		bool sawHighEnd = false;
		bool inBounds = true;
		std::thread worker([&] {
			for (int i = 0; i < 1000000 && !sawHighEnd; ++i)
			{
				const Int64 value = fastRandInc(kMin, kHigh);
				inBounds = inBounds && value >= kMin && value <= kHigh;
				sawHighEnd = value == kHigh;
			}
		});
		worker.join();
		QVERIFY2(inBounds, "fastRandInc(INT64_MIN, INT64_MIN+width) escaped its range");
		QVERIFY2(sawHighEnd, "fastRandInc(INT64_MIN, ...) never returned its high endpoint for overflow width 2^64-180223");
	}

	// cluster new-p14-154 (round 3): binary64-faithful regression. On
	// platforms where long double is double (MSVC), converting the high
	// endpoint through long double loses the low bit (9223372036854595585
	// becomes ...584), so the endpoint must be returned as the original
	// integer. This forces double arithmetic on every platform: it
	// replicates the overflow branch in double, asserts the converted
	// result misses the endpoint, and asserts the real call returns the
	// exact integer endpoint on the max draw.
	void FastRandIncInt64EndpointExactUnderBinary64Test()
	{
		using namespace lmms;
		using Int64 = std::int64_t;
		constexpr Int64 kMin = std::numeric_limits<Int64>::min();
		constexpr auto kHigh = static_cast<Int64>(static_cast<std::uint64_t>(kMin) + 18446744073709371393ULL);
		QCOMPARE(kHigh, Int64{9223372036854595585LL});
		const double lowD = static_cast<double>(kMin);
		const double highD = static_cast<double>(kHigh);
		const double widthD = highD - lowD;
		const double offsetD = std::trunc(32767.0 * widthD * (1.0 / 32767));
		const auto viaDouble = static_cast<Int64>(lowD + offsetD);
		QVERIFY2(viaDouble != kHigh, "binary64 conversion unexpectedly preserved the endpoint");
		bool sawExact = false;
		std::thread worker([&] {
			for (int i = 0; i < 1000000 && !sawExact; ++i)
			{
				sawExact = fastRandInc(kMin, kHigh) == kHigh;
			}
		});
		worker.join();
		QVERIFY2(sawExact, "fastRandInc did not return the exact integer high endpoint 9223372036854595585");
	}

	void FastRandNarrowRangeReturnTypeTest()
	{
		using namespace lmms;
		using ShortLimits = std::numeric_limits<short>;
		static_assert(std::is_same_v<decltype(fastRand(ShortLimits::min(), ShortLimits::max())), int>);
		static_assert(std::is_same_v<decltype(fastRandInc(ShortLimits::min(), ShortLimits::max())), int>);
		const auto exclusive = fastRand(ShortLimits::min(), ShortLimits::max());
		const auto inclusive = fastRandInc(ShortLimits::min(), ShortLimits::max());
		QVERIFY(exclusive >= ShortLimits::min());
		QVERIFY(exclusive < ShortLimits::max());
		QVERIFY(inclusive >= ShortLimits::min());
		QVERIFY(inclusive <= ShortLimits::max());
	}

	void NumDigitsTest()
	{
		using namespace lmms;
		QCOMPARE(numDigitsAsInt(1.f), 1);
		QCOMPARE(numDigitsAsInt(9.9f), 2);
		QCOMPARE(numDigitsAsInt(10.f), 2);
		QCOMPARE(numDigitsAsInt(0.f), 1);
		QCOMPARE(numDigitsAsInt(-100.f), 4);
		QCOMPARE(numDigitsAsInt(-99.f), 3);
		QCOMPARE(numDigitsAsInt(-0.4f), 1); // there is no "-0" for LED spinbox
		QCOMPARE(numDigitsAsInt(-0.99f), 2);
		QCOMPARE(numDigitsAsInt(1000000000), 10);
		QCOMPARE(numDigitsAsInt(-1000000000), 11);
		QCOMPARE(numDigitsAsInt(900000000), 9);
		QCOMPARE(numDigitsAsInt(-900000000), 10);
	}

	// cluster new-p10-217: the digit loop counts at most 1e9, so every larger
	// magnitude saturates there (10 digits, 11 with a minus sign) instead of
	// being converted to int, which is undefined outside int's range. NaN
	// shows no digits, like 0.
	void NumDigitsAsIntExtremeFloat_data()
	{
		QTest::addColumn<float>("input");
		QTest::addColumn<int>("expected");

		// float(INT_MAX) rounds up to 2^31, one past int's range; the largest
		// float below that is 2^31 - 2^7.
		constexpr float belowIntMax = 2147483520.0f;
		constexpr float intMin = -2147483648.0f; // exactly -2^31: negating it overflows
		const float maxFloat = std::numeric_limits<float>::max();
		const float nan = std::numeric_limits<float>::quiet_NaN();

		QTest::newRow("1e9") << 1000000000.0f << 10;
		QTest::newRow("-1e9") << -1000000000.0f << 11;
		QTest::newRow("2^30") << 1073741824.0f << 10;
		QTest::newRow("-2^30") << -1073741824.0f << 11;
		QTest::newRow("2e9") << 2000000000.0f << 10;
		QTest::newRow("-2e9") << -2000000000.0f << 11;
		QTest::newRow("just below INT_MAX") << belowIntMax << 10;
		QTest::newRow("just above INT_MIN") << -belowIntMax << 11;
		QTest::newRow("INT_MIN") << intMin << 11;
		QTest::newRow("1e10") << 1e10f << 10;
		QTest::newRow("-1e10") << -1e10f << 11;
		QTest::newRow("1e30") << 1e30f << 10;
		QTest::newRow("-1e30") << -1e30f << 11;
		QTest::newRow("FLT_MAX") << maxFloat << 10;
		QTest::newRow("-FLT_MAX") << -maxFloat << 11;
		QTest::newRow("+inf") << std::numeric_limits<float>::infinity() << 10;
		QTest::newRow("-inf") << -std::numeric_limits<float>::infinity() << 11;
		QTest::newRow("NaN") << nan << 1;
	}

	void NumDigitsAsIntExtremeFloat()
	{
		QFETCH(float, input);
		QFETCH(int, expected);
		QCOMPARE(lmms::numDigitsAsInt(input), expected);
	}

	void NonFiniteLfoFrequencyIsIgnored()
	{
		lmms::Lfo lfo(48000);
		initializeLfoStateForTest(lfo);
		lfo.setFrequency(std::numeric_limits<double>::quiet_NaN());

		for (int i = 0; i < 4; ++i)
		{
			QVERIFY(std::isfinite(lfo.tick()));
		}
	}

	void ZeroLfoSampleRateIsIgnored()
	{
		lmms::Lfo lfo(48000);
		initializeLfoStateForTest(lfo);
		lfo.setSampleRate(0);
		lfo.setFrequency(0.0);

		for (int i = 0; i < 4; ++i)
		{
			QVERIFY(std::isfinite(lfo.tick()));
		}
	}

	void LfoSampleRateChangeClampsFrequencyToNyquist()
	{
		// 20 kHz is valid at 48 kHz; at 8 kHz the Nyquist limit is 4 kHz.
		lmms::Lfo lfo(48000);
		initializeLfoStateForTest(lfo);
		lfo.setFrequency(20000.0);
		QCOMPARE(lfo.m_frequency, 20000.0);

		lfo.setSampleRate(8000);

		QCOMPARE(lfo.m_frequency, 4000.0);
		QCOMPARE(lfo.m_increment, lfo.m_frequency * lfo.m_twoPiOverSr);
		// A phase step above pi per sample is an alias of a lower frequency.
		QVERIFY(lfo.m_increment <= std::numbers::pi + 1e-6);
	}

	void LfoSampleRateChangeKeepsValidFrequency()
	{
		lmms::Lfo lfo(48000);
		initializeLfoStateForTest(lfo);
		lfo.setFrequency(440.0);

		// Downward, but 440 Hz stays below the new 4 kHz Nyquist limit.
		lfo.setSampleRate(8000);
		QCOMPARE(lfo.m_frequency, 440.0);
		QCOMPARE(lfo.m_increment, 440.0 * lfo.m_twoPiOverSr);

		// Upward: 440 Hz is still valid, so nothing changes.
		lfo.setSampleRate(96000);
		QCOMPARE(lfo.m_frequency, 440.0);

		// 20 kHz is valid at 96 kHz, and still valid at 48 kHz (24 kHz limit).
		lfo.setFrequency(20000.0);
		lfo.setSampleRate(48000);
		QCOMPARE(lfo.m_frequency, 20000.0);

		// An ignored (non-positive) sample rate must not touch the frequency.
		lfo.setSampleRate(0);
		QCOMPARE(lfo.m_frequency, 20000.0);
		QCOMPARE(lfo.m_samplerate, 48000);
	}

	void FastRandIncReversedUnsignedBoundsTest()
	{
		using namespace lmms;
		for (int i = 0; i < 32; ++i)
		{
			const auto result = fastRandInc(10u, 3u);
			QVERIFY(result >= 3u && result <= 10u);
		}
	}

	void OneInZeroTest()
	{
		QProcess process;
		process.start(QCoreApplication::applicationFilePath(), {"--one-in-zero-child"});
		QVERIFY2(process.waitForStarted(), qPrintable(process.errorString()));
		QVERIFY2(process.waitForFinished(), qPrintable(process.errorString()));
		QCOMPARE(process.exitStatus(), QProcess::NormalExit);
		QCOMPARE(process.exitCode(), 0);
	}

	//! Adjacent floats are one ULP apart, which is hundreds of times F_EPSILON
	//! at ordinary magnitudes. The helper must treat them as approximately
	//! equal there (cluster new-p9-230).
	void ApproximatelyEqualAdjacentFloatsTest()
	{
		using namespace lmms;
		const float magnitudes[] = {1.0e-4f, 1.0e-3f, 0.1f, 0.5f, 1.0f, 2.0f,
			3.5f, 440.0f, 48000.0f, 1.0e6f, -1.0f, -440.0f};
		for (const float value : magnitudes)
		{
			const float up = std::nextafter(value, std::numeric_limits<float>::infinity());
			const float down = std::nextafter(value, -std::numeric_limits<float>::infinity());
			const std::string what = "neighbour of " + std::to_string(value);
			QVERIFY2(approximatelyEqual(value, up), what.c_str());
			QVERIFY2(approximatelyEqual(up, value), what.c_str());
			QVERIFY2(approximatelyEqual(value, down), what.c_str());
			QVERIFY2(approximatelyEqual(down, value), what.c_str());
		}
	}

	//! A widened tolerance must not swallow real parameter steps: values more
	//! than a few ULPs apart stay distinct (cluster new-p9-230).
	void ApproximatelyEqualKeepsDistinctValuesTest()
	{
		using namespace lmms;
		const struct { float a; float b; } distinct[] = {
			{1.0f, 1.001f},           // 0.001 at 1.0
			{1.0f, 1.0f + 1.0e-5f},   // ~84 ULPs at 1.0
			{440.0f, 440.001f},       // 0.001 Hz
			{1.0e6f, 1.0e6f + 1.0f},  // 16 ULPs at 1e6
			{0.0f, 1.0e-9f},          // above the absolute floor
			{1.0f, 2.0f},
			{-1.0f, 1.0f},
		};
		for (const auto& pair : distinct)
		{
			const std::string what = std::to_string(pair.a) + " vs " + std::to_string(pair.b);
			QVERIFY2(!approximatelyEqual(pair.a, pair.b), what.c_str());
			QVERIFY2(!approximatelyEqual(pair.b, pair.a), what.c_str());
		}
		// The absolute floor near zero is part of the contract and is unchanged.
		QVERIFY(approximatelyEqual(0.0f, 1.0e-11f));
		QVERIFY(approximatelyEqual(-0.0f, 0.0f));
	}

	//! Non-finite operands and the ends of the float range (cluster new-p9-230).
	void ApproximatelyEqualNonFiniteValuesTest()
	{
		using namespace lmms;
		const auto nan = std::numeric_limits<float>::quiet_NaN();
		const auto inf = std::numeric_limits<float>::infinity();
		const auto max = std::numeric_limits<float>::max();
		QVERIFY(approximatelyEqual(inf, inf));
		QVERIFY(approximatelyEqual(-inf, -inf));
		QVERIFY(!approximatelyEqual(inf, -inf));
		// A relative tolerance must not make every huge value equal to infinity.
		QVERIFY(!approximatelyEqual(inf, max));
		QVERIFY(!approximatelyEqual(max, inf));
		QVERIFY(!approximatelyEqual(nan, nan));
		QVERIFY(!approximatelyEqual(nan, 1.0f));
		QVERIFY(!approximatelyEqual(1.0f, nan));
		// The largest finite float still has a neighbour one ULP away.
		QVERIFY(approximatelyEqual(max, std::nextafter(max, 0.0f)));
		// Denormal neighbours are already below the absolute floor.
		QVERIFY(approximatelyEqual(0.0f, std::numeric_limits<float>::denorm_min()));
	}
};

int main(int argc, char* argv[])
{
	QCoreApplication application(argc, argv);
	if (argc == 2 && QByteArray(argv[1]) == "--one-in-zero-child")
	{
		return lmms::oneIn(0) ? 1 : 0;
	}

	MathTest test;
	return QTest::qExec(&test, argc, argv);
}

#include "MathTest.moc"
