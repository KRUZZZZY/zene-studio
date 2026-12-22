/*
 * BassBoosterSampleRateHandoffTest.cpp - regression for cluster new-p10-524:
 * BassBooster's sample-rate request is handed to the audio path, not shared with it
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program (see COPYING); if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

//! The finding (cluster new-p10-524) says BassBooster shares its sample-rate flag unsafely:
//! `BassBoosterControls::changeFrequency()` writes `m_effect->m_frequencyChangeNeeded` on the
//! thread that delivers `AudioEngine::sampleRateChanged()`, while
//! `BassBoosterEffect::processImpl()` reads it and clears it in a second access on the audio
//! thread, with no synchronisation of any kind. The declared type is the defect: a plain
//! `bool` gives the two accesses no ordering, so the update can be lost, and the plugin
//! states no contract that the engine quiesces its audio thread before emitting.
//!
//! The engine's current emitters do stop processing first (`AudioEngine::setAudioDevice()`
//! and `restoreAudioDevice()` call `stopProcessing()` before the emit,
//! src/core/AudioEngine.cpp:1424-1456, and `AudioDevice::stopProcessing()` waits for the open
//! backend callbacks, src/core/audio/AudioDevice.cpp:137-142), so the race is latent rather
//! than reproduced here - the same conclusion the accepted sibling fix for the dynamics
//! processor reached (docs/qwen-fixes-2026-10/cluster-new-p9-130.md). A latent race with a
//! lost update is still a race, and the fix is the flag's type plus a single exchange.
//!
//! So the regression checks the handoff the fix puts in place (an atomic, lock-free flag
//! consumed by one exchange: fails on the historical plain `bool`) and then the behaviour it
//! must not disturb: the real slot publishes a request, the next period consumes it and
//! retunes the filter to the new rate's factor, repeated rate changes keep working, and an
//! idle period retunes nothing. There is no clock, no thread, no sleep and no plugin module
//! in the test: the plugin sources are compiled into this binary (the LommSampleRateTest /
//! DynamicsProcessorSampleRateHandoffTest pattern).
//!
//! The access specifiers are opened for this translation unit only; they affect neither the
//! layout nor the name mangling, so the plugin's own translation units and the link are
//! unaffected.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <type_traits>
#include <vector>

#include <QtTest>

#include "AudioBufferView.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"

// The effect's request flag (protected), its DSP state and the controls' models (private)
// are opened for this translation unit only.
#define protected public
#define private public
#include "BassBoosterControls.h"
#include "BassBooster.h"
#undef protected
#undef private

// The audio thread consumes the request, so the handoff has to stay lock-free on every
// platform this product builds for; a locked load on the audio path would be a wait.
static_assert(std::atomic<bool>::is_always_lock_free,
	"the sample-rate handoff must be lock-free to be consumed on the audio thread");

namespace
{

//! A short period: the effect is measured through the request, not the signal.
constexpr lmms::f_cnt_t ShortBlock = 16;

//! A nonzero input, so the filter state is fed rather than flushed.
constexpr float TestLevel = 0.5f;

//! The rate changes a session can perform, including every direction and a repeated rate.
constexpr std::array<lmms::sample_rate_t, 12> TestRates{
	48000, 96000, 32000, 88200, 44100, 192000, 22050, 96000, 48000, 96000, 44100, 88200};

//! The tuning changeFrequency() applies for a rate: the frequency model's value scaled by
//! the rate's factor, floored at the 10 Hz the filter clamps to
//! (plugins/BassBooster/BassBooster.cpp:101-105, include/DspEffectLibrary.h:228-232).
float tunedFrequency(const lmms::BassBoosterEffect& effect, const lmms::sample_rate_t rate)
{
	const float factor = static_cast<float>(rate) / 44100.0f;
	return std::max(effect.m_bbControls.m_freqModel.value() * factor, 10.0f);
}

//! The tuning the audio path is running on - the filter's own frequency.
float appliedFrequency(lmms::BassBoosterEffect& effect)
{
	return effect.m_bbFX.leftFX().m_frequency;
}

//! True when the two tunings are the same to within the filter's float resolution.
bool sameTuning(const float left, const float right)
{
	return std::abs(left - right) <= 1.0e-3f * std::max(1.0f, std::abs(right));
}

//! The rate change a device swap performs: pin the device's rate, then deliver the signal
//! the engine emits after stopProcessing(). The slot that publishes the request runs here,
//! on this thread, exactly as it does on the control thread.
void setEngineRate(lmms::AudioEngine* engine, const lmms::sample_rate_t rate)
{
	engine->audioDev()->setSampleRateForTesting(rate);
	emit engine->sampleRateChanged();
}

//! Renders one period through the effect, which is the audio thread's entry point.
void render(lmms::BassBoosterEffect& effect, const lmms::f_cnt_t frames)
{
	std::vector<float> samples(static_cast<std::size_t>(frames) * 2, TestLevel);
	effect.processImpl(lmms::InterleavedBufferView<float, 2>{samples.data(), frames});
}

//! True only when the request is handed over through std::atomic<bool>. A plain bool makes
//! the trait false at run time, so the check fails as an assertion without this file having
//! to change for the fix to compile.
template <typename T>
bool isAtomicHandoff(const T&)
{
	return std::is_same_v<T, std::atomic<bool>>;
}

//! Whether a request is pending. Valid for the atomic declaration and for the plain bool the
//! historical code declared, so every slot below compiles against both.
template <typename T>
bool requestPending(const T& flag)
{
	return static_cast<bool>(flag);
}

//! Restores the device rate after a test; declared before the effect so the effect is
//! destroyed first and the restore emits to no live slot.
struct RestoreEngineRate
{
	lmms::AudioEngine* engine;
	lmms::sample_rate_t rate;
	~RestoreEngineRate() { setEngineRate(engine, rate); }
};

} // namespace

class BassBoosterSampleRateHandoffTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase();
	void cleanupTestCase();
	void theSampleRateRequestIsHandedOffThroughAnAtomicFlag();
	void aRateChangeRetunesTheFilterOnTheNextPeriod();
	void repeatedRateChangesAreConsumedExactlyOnce();
	void processingWithoutARequestLeavesTheTuningAlone();
};

void BassBoosterSampleRateHandoffTest::initTestCase()
{
	// The effect reads the engine (its output sample rate) when it is constructed, and the
	// controls connect to the engine signal from their constructor.
	lmms::Engine::init(true);
	QVERIFY2(lmms::Engine::audioEngine() != nullptr, "engine failed to initialise");
	QVERIFY2(lmms::Engine::audioEngine()->audioDev() != nullptr, "the engine has no audio device");
}

void BassBoosterSampleRateHandoffTest::cleanupTestCase()
{
	lmms::Engine::destroy();
}

//! BUG new-p10-524: the request is a flag shared between the control thread
//! (BassBoosterControls::changeFrequency()) and the audio thread (processImpl() reads it and
//! clears it). The declared type is the handoff: a plain bool is the defect, an atomic is
//! the fix.
void BassBoosterSampleRateHandoffTest::theSampleRateRequestIsHandedOffThroughAnAtomicFlag()
{
	auto* const engine = lmms::Engine::audioEngine();
	const RestoreEngineRate restore{engine, engine->outputSampleRate()};

	setEngineRate(engine, 48000);
	lmms::BassBoosterEffect effect(nullptr, nullptr);
	QVERIFY2(!requestPending(effect.m_frequencyChangeNeeded),
		"a freshly constructed effect already requests a sample-rate update");

	QVERIFY2(isAtomicHandoff(effect.m_frequencyChangeNeeded),
		"m_frequencyChangeNeeded is a plain bool: BassBoosterControls::changeFrequency() writes "
		"it on the thread that delivers sampleRateChanged() while BassBoosterEffect::processImpl() "
		"reads and clears it on the audio thread, with no synchronisation "
		"(plugins/BassBooster/BassBooster.h:53, BassBoosterControls.cpp:41,47, "
		"BassBooster.cpp:75-78)");

	// The request still has to reach the effect through the real slot.
	setEngineRate(engine, 96000);
	QVERIFY2(requestPending(effect.m_frequencyChangeNeeded),
		"the sample-rate slot did not publish a request to the effect");
}

//! Normal path: the slot publishes, the next period consumes the request and retunes the
//! filter with the new rate's factor - and the period after that leaves the tuning alone.
void BassBoosterSampleRateHandoffTest::aRateChangeRetunesTheFilterOnTheNextPeriod()
{
	auto* const engine = lmms::Engine::audioEngine();
	const RestoreEngineRate restore{engine, engine->outputSampleRate()};

	setEngineRate(engine, 44100);
	lmms::BassBoosterEffect effect(nullptr, nullptr);
	QVERIFY2(sameTuning(appliedFrequency(effect), tunedFrequency(effect, 44100)),
		"the constructor did not tune the filter to the device's rate");

	// The construction-time state is consumed by the first period, as on the audio path.
	render(effect, ShortBlock);
	QVERIFY2(!requestPending(effect.m_frequencyChangeNeeded),
		"the first period left a sample-rate request pending");

	// The real slot, delivered the way a device change delivers it.
	setEngineRate(engine, 96000);
	QVERIFY2(requestPending(effect.m_frequencyChangeNeeded),
		"the sample-rate change was not published");
	QVERIFY2(sameTuning(appliedFrequency(effect), tunedFrequency(effect, 44100)),
		"the control thread retuned the filter directly; the retune belongs to the audio path");

	const float retuned = tunedFrequency(effect, 96000);
	render(effect, ShortBlock);
	QVERIFY2(requestPending(effect.m_frequencyChangeNeeded) == false,
		"the render period did not consume the sample-rate request");
	QVERIFY2(sameTuning(appliedFrequency(effect), retuned),
		qPrintable(QStringLiteral("the filter runs at %1 Hz, expected %2 Hz at 96000 Hz")
			.arg(appliedFrequency(effect)).arg(retuned)));

	// Consumed means consumed: a second period moves nothing.
	render(effect, ShortBlock);
	QVERIFY2(sameTuning(appliedFrequency(effect), retuned),
		"a period without a request retuned the filter");
}

//! Reconfiguration path: many rate changes, every direction, each published once, consumed by
//! exactly one period and applied with that rate's factor.
void BassBoosterSampleRateHandoffTest::repeatedRateChangesAreConsumedExactlyOnce()
{
	auto* const engine = lmms::Engine::audioEngine();
	const RestoreEngineRate restore{engine, engine->outputSampleRate()};

	setEngineRate(engine, 44100);
	lmms::BassBoosterEffect effect(nullptr, nullptr);
	render(effect, ShortBlock);

	for (std::size_t step = 0; step < TestRates.size(); ++step)
	{
		const lmms::sample_rate_t rate = TestRates[step];
		setEngineRate(engine, rate);
		QVERIFY2(requestPending(effect.m_frequencyChangeNeeded),
			qPrintable(QStringLiteral("step %1 (rate %2): the slot did not publish a request")
				.arg(step).arg(rate)));
		render(effect, ShortBlock);
		QVERIFY2(requestPending(effect.m_frequencyChangeNeeded) == false,
			qPrintable(QStringLiteral("step %1 (rate %2): the period did not consume the request")
				.arg(step).arg(rate)));
		const float expected = tunedFrequency(effect, rate);
		QVERIFY2(sameTuning(appliedFrequency(effect), expected),
			qPrintable(QStringLiteral("step %1 (rate %2): the filter runs at %3 Hz, expected %4 Hz")
				.arg(step).arg(rate).arg(appliedFrequency(effect)).arg(expected)));
	}
}

//! Idle path: with no request, periods leave the tuning alone and never invent a request.
void BassBoosterSampleRateHandoffTest::processingWithoutARequestLeavesTheTuningAlone()
{
	auto* const engine = lmms::Engine::audioEngine();
	const RestoreEngineRate restore{engine, engine->outputSampleRate()};

	setEngineRate(engine, 48000);
	lmms::BassBoosterEffect effect(nullptr, nullptr);
	render(effect, ShortBlock);

	const float tuned = appliedFrequency(effect);
	QVERIFY2(sameTuning(tuned, tunedFrequency(effect, 48000)),
		"the first period did not tune the filter to the device's rate");

	for (int period = 0; period < 4; ++period)
	{
		render(effect, ShortBlock);
		QVERIFY2(requestPending(effect.m_frequencyChangeNeeded) == false,
			qPrintable(QStringLiteral("period %1 invented a sample-rate request").arg(period)));
		QVERIFY2(sameTuning(appliedFrequency(effect), tuned),
			qPrintable(QStringLiteral("period %1 moved the tuning from %2 Hz to %3 Hz")
				.arg(period).arg(tuned).arg(appliedFrequency(effect))));
	}
}

QTEST_MAIN( BassBoosterSampleRateHandoffTest )

#include "BassBoosterSampleRateHandoffTest.moc"
