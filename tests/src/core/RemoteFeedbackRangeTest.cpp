/*
 * RemoteFeedbackRangeTest.cpp - the control-change byte a remote-control page sends back for a
 *                                parameter whose limits or value are not finite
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
/*! cluster new-p16-192: ccValueOf() (src/core/RemoteControls.cpp) normalised a model's value into a
 *  control-change byte and rounded it with lround(), refusing only a nonpositive span. A parameter
 *  whose limits or value are NaN or infinite makes every comparison false, so that refusal let it
 *  through: lround() of the NaN is a domain error whose result is unspecified, and the cast of that
 *  long to int is undefined. Measured on this box (gcc -O2, glibc): lround(NaN) returns LONG_MIN,
 *  int(LONG_MIN) is 0 by truncation, and FE_INVALID is raised - so the knob shows the minimum, by
 *  accident, through undefined behaviour. The fix checks that the value and both bounds (and the span
 *  they make) are finite before normalising and rounding, so such a parameter reports 0 on purpose.
 *
 *  ccValueOf is reached only through sendPage(), whose writes leave through MidiPort: an in-process
 *  harness cannot read them back (there is no controller on this box). RemoteControls::ccValueFor is
 *  the LMMS_TESTING seam onto the same function, so the byte itself is asserted here; the FP-exception
 *  flag is the second, independent observation, and it is the one that fails WITHOUT the fix, because
 *  on this platform the byte happens to be the intended 0 already. The flag is measured on Linux
 *  x86-64 only - the SSE conversion that implements the rounding is what sets it there; elsewhere the
 *  field is reported as not raised, and the byte assertions are what the test then proves. */

#include <QtTest>

#include <cfenv>
#include <cmath>
#include <limits>

#include <QString>

#include "AutomatableModel.h"
#include "Engine.h"
#include "RemoteControls.h"

using namespace lmms;

namespace
{

//! What the feedback byte is for a parameter holding @a value in @a min .. @a max, and whether
//! computing it raised FE_INVALID (measured on Linux x86-64 only; always false elsewhere).
struct Feedback
{
	int byte = 0;
	bool invalidRaised = false;
};

Feedback feedbackOf(float value, float min, float max)
{
	// The model's own construction is outside the measured window: fittedValue() clamps with float
	// comparisons, which is not what this test is about.
	FloatModel model(value, min, max, 0.f, nullptr, QStringLiteral("remote feedback range"));
#if defined(__linux__) && defined(__x86_64__)
	std::fenv_t previous;
	const bool havePrevious = std::fegetenv(&previous) == 0;
	(void)std::feclearexcept(FE_ALL_EXCEPT);
#endif
	const int byte = RemoteControls::ccValueFor(&model);
#if defined(__linux__) && defined(__x86_64__)
	const bool invalidRaised = std::fetestexcept(FE_INVALID) != 0;
	if (havePrevious) { (void)std::fesetenv(&previous); }
	return Feedback{byte, invalidRaised};
#else
	return Feedback{byte, false};
#endif
}

float notANumber() { return std::numeric_limits<float>::quiet_NaN(); }

float infinity() { return std::numeric_limits<float>::infinity(); }

} // namespace

class RemoteFeedbackRangeTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase() { Engine::init(true); }

	void cleanupTestCase() { Engine::destroy(); }

	//! The premise: a plugin-supplied NaN reaches the model, not just this test's arithmetic.
	//! AutomatableModel::fittedValue() clamps with float comparisons, and every comparison against a
	//! NaN is false, so a NaN value and NaN limits are stored as given rather than rejected.
	void aNaNLimitAndValueReachTheModel()
	{
		FloatModel valued(notANumber(), 0.f, 1.f, 0.f, nullptr, QStringLiteral("NaN value"));
		QVERIFY(std::isnan(valued.value()));
		QCOMPARE(valued.minValue(), 0.f);
		QCOMPARE(valued.maxValue(), 1.f);

		FloatModel ranged(0.5f, notANumber(), notANumber(), 0.f, nullptr, QStringLiteral("NaN limits"));
		QVERIFY(std::isnan(ranged.minValue()));
		QVERIFY(std::isnan(ranged.maxValue()));
		QCOMPARE(ranged.value(), 0.5f);

		// An INFINITE value does not reach ccValueOf through a model - std::clamp compares an infinity
		// normally, so fittedValue() puts it at the end of the range - which is why the table below has
		// NaN as its only non-finite value and takes the infinities from the limits instead.
		FloatModel infinite(infinity(), 0.f, 1.f, 0.f, nullptr, QStringLiteral("infinite value"));
		QCOMPARE(infinite.value(), 1.f);
		QCOMPARE(RemoteControls::ccValueFor(&infinite), 127);
	}

	//! The mapping a working parameter gets, unchanged by the fix: both ends, the middle, and a range
	//! that does not start at zero. This is the negative control for every refusal below.
	void aFiniteParameterInsideItsRangeKeepsItsByte()
	{
		QCOMPARE(feedbackOf(0.f, 0.f, 1.f).byte, 0);
		QCOMPARE(feedbackOf(0.25f, 0.f, 1.f).byte, 32);  // 31.75 rounds to 32
		QCOMPARE(feedbackOf(0.5f, 0.f, 1.f).byte, 64);   // 63.5 rounds to 64
		QCOMPARE(feedbackOf(1.f, 0.f, 1.f).byte, 127);
		QCOMPARE(feedbackOf(0.f, -1.f, 1.f).byte, 64);
		QCOMPARE(feedbackOf(-1.f, -1.f, 1.f).byte, 0);
		QCOMPARE(feedbackOf(3.f, 2.f, 4.f).byte, 64);
		QVERIFY(!feedbackOf(0.5f, 0.f, 1.f).invalidRaised);
	}

	//! Every shape of non-finite input a plugin can report: no normalised value exists, so the knob
	//! reports the minimum, and the rounding is never handed a value it cannot represent - the domain
	//! error is what the old code raised (FE_INVALID), together with an undefined cast of its result.
	void aNonFiniteParameterReportsTheMinimumWithoutADomainError()
	{
		const float nan = notANumber();
		const float inf = infinity();
		const struct
		{
			const char* what;
			float value;
			float min;
			float max;
		} cases[] = {
			{"value NaN", nan, 0.f, 1.f},
			{"both limits NaN", 0.5f, nan, nan},
			{"min NaN", 0.5f, nan, 1.f},
			{"max NaN", 0.5f, 0.f, nan},
			{"min -inf", 0.5f, -inf, 1.f},
			{"max +inf", 0.5f, 0.f, inf},
			{"both limits infinite", 0.f, -inf, inf},
		};
		for (const auto& c : cases)
		{
			const Feedback feedback = feedbackOf(c.value, c.min, c.max);
			QVERIFY2(feedback.byte == 0, c.what);
			QVERIFY2(!feedback.invalidRaised, c.what);
		}
	}

	//! The refusal is per call, not a latch: once the limits are real again the same parameter reports
	//! its value, and a different span maps it differently. A guard that rejected an out-of-range span
	//! or remembered the non-finite one would fail here.
	void aParameterReportsAgainWhenItsLimitsBecomeReal()
	{
		FloatModel model(0.5f, notANumber(), notANumber(), 0.f, nullptr, QStringLiteral("recovered"));
		QCOMPARE(RemoteControls::ccValueFor(&model), 0);
		model.setRange(0.f, 1.f, 0.f);
		QCOMPARE(RemoteControls::ccValueFor(&model), 64);
		model.setRange(0.f, 2.f, 0.f);
		QCOMPARE(RemoteControls::ccValueFor(&model), 32);  // 0.25 * 127 = 31.75
		QCOMPARE(feedbackOf(0.5f, 0.f, 1.f).byte, 64);
	}
};

QTEST_MAIN(RemoteFeedbackRangeTest)
#include "RemoteFeedbackRangeTest.moc"
