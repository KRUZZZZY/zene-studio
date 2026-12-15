/*
 * EqFilterTest.cpp - EQ filter cutoffs stay strictly inside (0, Nyquist)
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation; either version 2 of
 * the License, or (at your option) any later version.
 */

#include <QtTest>

#include <cmath>
#include <limits>
#include <numbers>

#include "SampleFrame.h"
#include "../../../plugins/Eq/EqFilter.h"

using namespace lmms;

namespace
{

// The documented clamp contract: cutoffs stay within [1 Hz, 0.499 * sample rate].
constexpr float kMaxFrequencyRatio = 0.499f;
constexpr float kMinFrequency = 1.0f;

class ProbePeakFilter : public EqPeakFilter
{
public:
	float frequency() const { return m_freq; }
};

class ProbeLowPassFilter : public EqLp12Filter
{
public:
	float frequency() const { return m_freq; }
};

// Counts coefficient recalculations and exposes the clamped cutoff.
template <typename Base>
class CountingFilter : public Base
{
public:
	float frequency() const { return this->m_freq; }
	int recalculations = 0;

	void calcCoefficents() override
	{
		++recalculations;
		Base::calcCoefficents();
	}
};

// The cookbook biquads become degenerate when sin(w0) reaches 0 or goes negative
// (cutoff at Nyquist in float arithmetic) and when the cutoff is 0 Hz.
template <typename Filter>
void verifyCutoffIsNonDegenerate(Filter& filter, float sampleRate)
{
	const float w0 = 2 * std::numbers::pi_v<float> * filter.frequency() / sampleRate;
	QVERIFY2(filter.frequency() < sampleRate * 0.5f, "cutoff must stay below Nyquist");
	QVERIFY2(filter.frequency() >= 1.0f, "cutoff must stay above a positive floor");
	QVERIFY2(std::sin(w0) > 0.0f, "sin(w0) must stay positive");
	if (filter.frequency() > sampleRate * 0.25f)
	{
		QVERIFY2(std::sin(w0) > 1.0e-3f, "sin(w0) must stay clear of zero near Nyquist");
	}
}

template <typename Filter>
void verifyClampForAllRates(float requested)
{
	for (const float sampleRate : {8000.0f, 22050.0f, 44100.0f, 48000.0f, 96000.0f, 192000.0f})
	{
		Filter bulk;
		bulk.setParameters(sampleRate, requested, 0.707f, 6.0f);
		verifyCutoffIsNonDegenerate(bulk, sampleRate);

		Filter live;
		live.setParameters(sampleRate, 1000.0f, 0.707f, 6.0f);
		live.setFrequency(requested);
		verifyCutoffIsNonDegenerate(live, sampleRate);

		Filter rateChange;
		rateChange.setParameters(192000.0f, requested, 0.707f, 6.0f);
		rateChange.setSampleRate(static_cast<int>(sampleRate));
		verifyCutoffIsNonDegenerate(rateChange, sampleRate);
	}
}

void compareImpulseResponses(EqLp12Filter& actual, EqLp12Filter& expected)
{
	for (int i = 0; i < 32; ++i)
	{
		const float input = i == 0 ? 1.0f : 0.0f;
		QCOMPARE(actual.update(input, 0, 1.0f), expected.update(input, 0, 1.0f));
	}
}

template <typename Filter>
void verifyImpulseResponseIsFinite(Filter& filter)
{
	for (int i = 0; i < 32; ++i)
	{
		const float input = i == 0 ? 1.0f : 0.0f;
		QVERIFY(std::isfinite(filter.update(input, 0, 1.0f)));
	}
}

// With a sample rate that cannot be divided by, every filter must fall back to
// pass-through coefficients: the output equals the input, never NaN.
template <typename Filter>
void verifyPassThrough(Filter& filter)
{
	for (int i = 0; i < 32; ++i)
	{
		const float input = i == 0 ? 1.0f : 0.25f;
		const float output = filter.update(input, 0, 1.0f);
		QVERIFY(std::isfinite(output));
		QCOMPARE(output, input);
	}
}

template <typename Filter>
void verifyInvalidSampleRatesPassThrough()
{
	const float nan = std::numeric_limits<float>::quiet_NaN();
	const float inf = std::numeric_limits<float>::infinity();
	for (const float sampleRate : {0.0f, -48000.0f, nan, inf, -inf})
	{
		Filter bulk;
		bulk.setParameters(sampleRate, 100.0f, 0.707f, 6.0f);
		verifyPassThrough(bulk);

		// The same bad rate arriving after valid settings (live reconfiguration).
		Filter reconfigured;
		reconfigured.setParameters(48000.0f, 100.0f, 0.707f, 6.0f);
		reconfigured.setParameters(sampleRate, 100.0f, 0.707f, 6.0f);
		verifyPassThrough(reconfigured);
	}
}

template <typename Filter>
void verifyZeroIntegerSampleRatePassThrough()
{
	Filter filter;
	filter.setParameters(48000.0f, 100.0f, 0.707f, 6.0f);
	filter.setSampleRate(0);
	verifyPassThrough(filter);

	// Recovering to a valid rate restores real filtering (not pass-through).
	filter.setSampleRate(48000);
	verifyImpulseResponseIsFinite(filter);
	QVERIFY(std::abs(filter.update(1.0f, 0, 1.0f) - 1.0f) > 1.0e-3f);
}

} // namespace

class EqFilterTest : public QObject
{
	Q_OBJECT

private slots:
	void peakFilterAtNyquistProducesFiniteAudio();
	void bulkFrequencyAboveNyquistUsesNyquist();
	void liveFrequencyAboveNyquistUsesNyquist();
	void sampleRateChangeReclampsRequestedFrequency();
	void peakFilterBulkFrequencyIsClamped();
	void peakFilterSampleRateChangeReclampsFrequency();
	void nonFiniteFrequencyFallsBackToFloor();
	void nonFiniteFrequencyKeepsEveryFilterOutputFinite();
	void liveNonFiniteFrequencyKeepsOutputFinite();
	void cutoffAboveNyquistStaysBelowNyquistForEveryFilter();
	void cutoffAtNyquistStaysBelowNyquistForEveryFilter();
	void cutoffBelowFloorIsRaisedForEveryFilter();
	void invalidSampleRateClampsToZeroHertz();
	void clampedFrequencyDoesNotRecalculateEveryFrame();
	void distinctRequestsClampingToSameCutoffDoNotRecalculate();
	void requestedFrequencyIsRetainedForLaterSampleRateChange();
	void invalidSampleRateBypassesNonPeakFilters();
	void zeroIntegerSampleRateBypassesNonPeakFilters();
};

void EqFilterTest::peakFilterAtNyquistProducesFiniteAudio()
{
	lmms::EqPeakFilter filter;
	filter.setParameters(32000.0f, 16000.0f, 0.3f, 12.0f);

	QVERIFY(std::isfinite(filter.update(1.0f, 0, 1.0f)));
}

void EqFilterTest::bulkFrequencyAboveNyquistUsesNyquist()
{
	EqLp12Filter aboveNyquist;
	EqLp12Filter atNyquist;
	aboveNyquist.setParameters(22050.0f, 20000.0f, 0.707f, 1.0f);
	atNyquist.setParameters(22050.0f, 22050.0f * kMaxFrequencyRatio, 0.707f, 1.0f);
	compareImpulseResponses(aboveNyquist, atNyquist);
}

void EqFilterTest::liveFrequencyAboveNyquistUsesNyquist()
{
	EqLp12Filter liveFrequency;
	EqLp12Filter atNyquist;
	liveFrequency.setParameters(22050.0f, 500.0f, 0.707f, 1.0f);
	liveFrequency.setFrequency(20000.0f);
	atNyquist.setParameters(22050.0f, 22050.0f * kMaxFrequencyRatio, 0.707f, 1.0f);
	compareImpulseResponses(liveFrequency, atNyquist);
}

void EqFilterTest::sampleRateChangeReclampsRequestedFrequency()
{
	EqLp12Filter loweredRate;
	EqLp12Filter atNyquist;
	loweredRate.setParameters(44100.0f, 20000.0f, 0.707f, 1.0f);
	loweredRate.setSampleRate(22050);
	atNyquist.setParameters(22050.0f, 22050.0f * kMaxFrequencyRatio, 0.707f, 1.0f);
	compareImpulseResponses(loweredRate, atNyquist);
}

void EqFilterTest::peakFilterBulkFrequencyIsClamped()
{
	ProbePeakFilter filter;
	filter.setParameters(22050.0f, 20000.0f, 1.0f, 6.0f);
	QCOMPARE(filter.frequency(), 22050.0f * kMaxFrequencyRatio);
	QVERIFY(std::isfinite(filter.update(1.0f, 0, 1.0f)));
}

void EqFilterTest::peakFilterSampleRateChangeReclampsFrequency()
{
	ProbePeakFilter filter;
	filter.setParameters(44100.0f, 20000.0f, 1.0f, 6.0f);
	QCOMPARE(filter.frequency(), 20000.0f);
	filter.setParameters(22050.0f, 20000.0f, 1.0f, 6.0f);
	QCOMPARE(filter.frequency(), 22050.0f * kMaxFrequencyRatio);
	QVERIFY(std::isfinite(filter.update(1.0f, 0, 1.0f)));
}

void EqFilterTest::nonFiniteFrequencyFallsBackToFloor()
{
	const float nan = std::numeric_limits<float>::quiet_NaN();

	ProbeLowPassFilter lowPass;
	lowPass.setParameters(44100.0f, nan, 0.707f, 1.0f);
	QCOMPARE(lowPass.frequency(), kMinFrequency);

	ProbePeakFilter peak;
	peak.setParameters(44100.0f, nan, 1.0f, 6.0f);
	QCOMPARE(peak.frequency(), kMinFrequency);
}

void EqFilterTest::nonFiniteFrequencyKeepsEveryFilterOutputFinite()
{
	const float nan = std::numeric_limits<float>::quiet_NaN();

	EqHp12Filter highPass;
	highPass.setParameters(44100.0f, nan, 0.707f, 1.0f);
	verifyImpulseResponseIsFinite(highPass);

	EqLp12Filter lowPass;
	lowPass.setParameters(44100.0f, nan, 0.707f, 1.0f);
	verifyImpulseResponseIsFinite(lowPass);

	EqLowShelfFilter lowShelf;
	lowShelf.setParameters(44100.0f, nan, 0.707f, 6.0f);
	verifyImpulseResponseIsFinite(lowShelf);

	EqHighShelfFilter highShelf;
	highShelf.setParameters(44100.0f, nan, 0.707f, 6.0f);
	verifyImpulseResponseIsFinite(highShelf);

	EqPeakFilter peak;
	peak.setParameters(44100.0f, nan, 1.0f, 6.0f);
	verifyImpulseResponseIsFinite(peak);
}

void EqFilterTest::liveNonFiniteFrequencyKeepsOutputFinite()
{
	const float nan = std::numeric_limits<float>::quiet_NaN();

	EqHp12Filter highPass;
	highPass.setParameters(44100.0f, 1000.0f, 0.707f, 1.0f);
	highPass.setFrequency(nan);
	verifyImpulseResponseIsFinite(highPass);

	EqLp12Filter lowPass;
	lowPass.setParameters(44100.0f, 1000.0f, 0.707f, 1.0f);
	lowPass.setFrequency(nan);
	verifyImpulseResponseIsFinite(lowPass);
}

void EqFilterTest::cutoffAboveNyquistStaysBelowNyquistForEveryFilter()
{
	verifyClampForAllRates<CountingFilter<EqLp12Filter>>(1.0e6f);
	verifyClampForAllRates<CountingFilter<EqHp12Filter>>(1.0e6f);
	verifyClampForAllRates<CountingFilter<EqLowShelfFilter>>(1.0e6f);
	verifyClampForAllRates<CountingFilter<EqHighShelfFilter>>(1.0e6f);
	verifyClampForAllRates<CountingFilter<EqPeakFilter>>(1.0e6f);
	verifyClampForAllRates<CountingFilter<EqLp12Filter>>(std::numeric_limits<float>::infinity());
}

void EqFilterTest::cutoffAtNyquistStaysBelowNyquistForEveryFilter()
{
	// A cutoff of exactly Nyquist is what the unfixed clamp produced; in float
	// arithmetic sin(w0) is negative there for 8000, 48000, 96000 and 192000 Hz.
	for (const float sampleRate : {8000.0f, 44100.0f, 48000.0f, 96000.0f, 192000.0f})
	{
		CountingFilter<EqLp12Filter> lowPass;
		lowPass.setParameters(sampleRate, sampleRate * 0.5f, 0.707f, 1.0f);
		verifyCutoffIsNonDegenerate(lowPass, sampleRate);

		CountingFilter<EqPeakFilter> peak;
		peak.setParameters(sampleRate, sampleRate * 0.5f, 1.0f, 6.0f);
		verifyCutoffIsNonDegenerate(peak, sampleRate);
	}
}

void EqFilterTest::cutoffBelowFloorIsRaisedForEveryFilter()
{
	verifyClampForAllRates<CountingFilter<EqLp12Filter>>(0.0f);
	verifyClampForAllRates<CountingFilter<EqHp12Filter>>(-50.0f);
	verifyClampForAllRates<CountingFilter<EqLowShelfFilter>>(0.0f);
	verifyClampForAllRates<CountingFilter<EqHighShelfFilter>>(-std::numeric_limits<float>::infinity());
	verifyClampForAllRates<CountingFilter<EqPeakFilter>>(0.0f);
	verifyClampForAllRates<CountingFilter<EqLp12Filter>>(std::numeric_limits<float>::quiet_NaN());
}

void EqFilterTest::invalidSampleRateClampsToZeroHertz()
{
	for (const float sampleRate : {0.0f, -44100.0f})
	{
		CountingFilter<EqLp12Filter> lowPass;
		lowPass.setParameters(sampleRate, 1000.0f, 0.707f, 1.0f);
		QCOMPARE(lowPass.frequency(), 0.0f);

		CountingFilter<EqPeakFilter> peak;
		peak.setParameters(sampleRate, 1000.0f, 1.0f, 6.0f);
		QCOMPARE(peak.frequency(), 0.0f);
		QVERIFY(std::isfinite(peak.update(1.0f, 0, 1.0f)));
	}
}

void EqFilterTest::clampedFrequencyDoesNotRecalculateEveryFrame()
{
	CountingFilter<EqLp12Filter> lowPass;
	CountingFilter<EqPeakFilter> peak;
	lowPass.setParameters(44100.0f, 1.0e6f, 0.707f, 1.0f);
	peak.setParameters(44100.0f, 1.0e6f, 1.0f, 6.0f);
	const int lowPassCount = lowPass.recalculations;
	const int peakCount = peak.recalculations;
	QVERIFY(lowPassCount > 0);
	QVERIFY(peakCount > 0);

	for (int frame = 0; frame < 16; ++frame)
	{
		lowPass.setParameters(44100.0f, 1.0e6f, 0.707f, 1.0f);
		lowPass.setFrequency(1.0e6f);
		peak.setParameters(44100.0f, 1.0e6f, 1.0f, 6.0f);
	}
	QCOMPARE(lowPass.recalculations, lowPassCount);
	QCOMPARE(peak.recalculations, peakCount);
}

void EqFilterTest::distinctRequestsClampingToSameCutoffDoNotRecalculate()
{
	CountingFilter<EqLp12Filter> lowPass;
	CountingFilter<EqPeakFilter> peak;
	lowPass.setParameters(44100.0f, 1.0e6f, 0.707f, 1.0f);
	peak.setParameters(44100.0f, 1.0e6f, 1.0f, 6.0f);
	const float ceiling = lowPass.frequency();
	QCOMPARE(peak.frequency(), ceiling);
	const int lowPassCount = lowPass.recalculations;
	const int peakCount = peak.recalculations;

	// Different out-of-range requests, same effective cutoff: nothing to recompute.
	for (const float request : {2.0e6f, 5.0e4f, 3.0e7f, std::numeric_limits<float>::infinity()})
	{
		lowPass.setParameters(44100.0f, request, 0.707f, 1.0f);
		lowPass.setFrequency(request * 1.5f);
		peak.setParameters(44100.0f, request, 1.0f, 6.0f);
	}
	QCOMPARE(lowPass.frequency(), ceiling);
	QCOMPARE(peak.frequency(), ceiling);
	QCOMPARE(lowPass.recalculations, lowPassCount);
	QCOMPARE(peak.recalculations, peakCount);

	// Same for requests below the floor (including NaN).
	lowPass.setParameters(44100.0f, 0.0f, 0.707f, 1.0f);
	peak.setParameters(44100.0f, 0.0f, 1.0f, 6.0f);
	const float floorFrequency = lowPass.frequency();
	QCOMPARE(floorFrequency, kMinFrequency);
	const int lowPassFloorCount = lowPass.recalculations;
	const int peakFloorCount = peak.recalculations;
	for (const float request : {-1.0f, -500.0f, 0.5f, std::numeric_limits<float>::quiet_NaN()})
	{
		lowPass.setParameters(44100.0f, request, 0.707f, 1.0f);
		lowPass.setFrequency(request);
		peak.setParameters(44100.0f, request, 1.0f, 6.0f);
	}
	QCOMPARE(lowPass.recalculations, lowPassFloorCount);
	QCOMPARE(peak.recalculations, peakFloorCount);

	// A change of another coefficient input still recalculates.
	lowPass.setParameters(44100.0f, -1.0f, 0.9f, 1.0f);
	peak.setParameters(44100.0f, -1.0f, 1.0f, 9.0f);
	QCOMPARE(lowPass.recalculations, lowPassFloorCount + 1);
	QCOMPARE(peak.recalculations, peakFloorCount + 1);
}

void EqFilterTest::requestedFrequencyIsRetainedForLaterSampleRateChange()
{
	// Requested 20 kHz is clamped at 22.05 kHz, then restored when the rate rises.
	CountingFilter<EqLp12Filter> lowPass;
	lowPass.setParameters(22050.0f, 20000.0f, 0.707f, 1.0f);
	lowPass.setFrequency(30000.0f);
	QCOMPARE(lowPass.frequency(), 22050.0f * kMaxFrequencyRatio);
	lowPass.setSampleRate(96000);
	QCOMPARE(lowPass.frequency(), 30000.0f);

	CountingFilter<EqPeakFilter> peak;
	peak.setParameters(22050.0f, 20000.0f, 1.0f, 6.0f);
	peak.setParameters(22050.0f, 30000.0f, 1.0f, 6.0f);
	QCOMPARE(peak.frequency(), 22050.0f * kMaxFrequencyRatio);
	peak.setParameters(96000.0f, 30000.0f, 1.0f, 6.0f);
	QCOMPARE(peak.frequency(), 30000.0f);
}

void EqFilterTest::invalidSampleRateBypassesNonPeakFilters()
{
	verifyInvalidSampleRatesPassThrough<EqHp12Filter>();
	verifyInvalidSampleRatesPassThrough<EqLp12Filter>();
	verifyInvalidSampleRatesPassThrough<EqLowShelfFilter>();
	verifyInvalidSampleRatesPassThrough<EqHighShelfFilter>();
	// The peak filter already guarded this; keep it consistent with its siblings.
	verifyInvalidSampleRatesPassThrough<EqPeakFilter>();
}

void EqFilterTest::zeroIntegerSampleRateBypassesNonPeakFilters()
{
	verifyZeroIntegerSampleRatePassThrough<EqHp12Filter>();
	verifyZeroIntegerSampleRatePassThrough<EqLp12Filter>();
	verifyZeroIntegerSampleRatePassThrough<EqLowShelfFilter>();
	verifyZeroIntegerSampleRatePassThrough<EqHighShelfFilter>();
}

QTEST_GUILESS_MAIN(EqFilterTest)
#include "EqFilterTest.moc"
