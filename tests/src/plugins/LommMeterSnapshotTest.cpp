/*
 * LommMeterSnapshotTest.cpp - regression for cluster new-p9-239:
 * the LOMM control dialog must paint one coherent set of meter levels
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
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

//! The finding (cluster new-p9-239) says that the LOMM control dialog's
//! paintEvent() read the meter levels the audio thread writes. The first fix
//! published the twelve levels (three bands, two channels, input and output) as
//! twelve independent atomics. That removes the data race on each float but not
//! the tearing: a paint that runs between two of the twelve stores draws levels
//! from two different periods, so the bars of one frame disagree with each
//! other.
//!
//! The regression stops the writer after k of the twelve stores of a new period,
//! for every k in 1..11, and runs what a paint reads. This is a deterministic
//! interleaving: there is no thread, no clock and no sleep. The paint must still
//! see the previous period's complete set. With independent atomics it sees a
//! mixture from k = 1 on; with the single-writer/single-reader triple buffer the
//! unpublished slot is invisible to the reader until the one publishing
//! exchange. The remaining slots check that a period publishes its final levels,
//! that the snapshot does not alias the audio thread's working levels, that a
//! sample-rate reset publishes one coherent set, and that the hand-off is
//! lock-free.
//!
//! The test compiles against both layouts. The mailbox members do not exist in
//! the old (per-value atomics) layout, and the per-value members do not exist in
//! the new one; SFINAE traits select the code that is valid for the layout at
//! hand, so the same file can be run against the old product code for the red
//! run. The access specifiers are opened for this translation unit only (the
//! LommSampleRateTest pattern); they affect neither the layout nor the name
//! mangling.

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>
#include <utility>
#include <vector>

#include <QtTest>

#include "AudioBufferView.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AudioPlugin.h"
#include "BasicFilters.h"
#include "Engine.h"
#include "LOMMControlDialog.h"

// The effect's meter members are private; the macro is opened for this
// translation unit only (the LommSampleRateTest pattern).
#define private public
#include "LOMMControls.h"
#include "LOMM.h"
#undef private

namespace
{

//! Frames in a short period.
constexpr lmms::f_cnt_t ShortBlock = 16;

//! A nonzero input, so the levels move off their reset value.
constexpr float TestLevel = 0.5f;

//! Base of the synthetic new period: level n is NewBase + n. No real dBFS level
//! of this input can be +100, so a new-period value is never mistaken for an old one.
constexpr float NewBase = 100.f;

//! Number of meter levels: three bands, two channels, input and output.
constexpr int LevelCount = 12;

using Levels = std::array<float, LevelCount>;

//! The rate change a device swap performs: pin the device's rate, then deliver
//! the signal the engine emits after stopProcessing().
void setEngineRate(lmms::AudioEngine* engine, lmms::sample_rate_t rate)
{
	engine->audioDev()->setSampleRateForTesting(rate);
	emit engine->sampleRateChanged();
}

//! Renders one period through the effect.
void render(lmms::LOMMEffect& effect, lmms::f_cnt_t frames)
{
	std::vector<float> samples(static_cast<std::size_t>(frames) * 2, 0.f);
	samples[0] = TestLevel;
	samples[1] = TestLevel;
	effect.processImpl(lmms::InterleavedBufferView<float, 2>{samples.data(), frames});
}

//! Restores the device rate after a test; declared before the effect so the
//! effect is destroyed first and the restore emits to no live slot.
struct RestoreEngineRate
{
	lmms::AudioEngine* engine;
	lmms::sample_rate_t rate;
	~RestoreEngineRate() { setEngineRate(engine, rate); }
};

//! The new layout: a mailbox the writer fills and publishes, a snapshot the reader takes.
template <typename T, typename = void>
struct HasMeterMailbox : std::false_type
{
};

template <typename T>
struct HasMeterMailbox<T, std::void_t<
	decltype(std::declval<T&>().m_meters.writeSlot()),
	decltype(std::declval<T&>().m_meters.publish()),
	decltype(std::declval<T&>().meterSnapshot())>>
	: std::true_type
{
};

//! The old layout: twelve independent atomics read one by one.
template <typename T, typename = void>
struct HasPerValueMeters : std::false_type
{
};

template <typename T>
struct HasPerValueMeters<T, std::void_t<
	decltype(std::declval<T&>().m_publishedIn[0][0]),
	decltype(std::declval<T&>().m_publishedOut[0][0]),
	decltype(std::declval<const T&>().displayIn(0, 0)),
	decltype(std::declval<const T&>().displayOut(0, 0))>>
	: std::true_type
{
};

//! Position of a level in the flattened set: the order the old publishMeters() stored them in.
constexpr std::size_t levelIndex(int band, int channel, int output)
{
	return static_cast<std::size_t>((band * 2 + channel) * 2 + output);
}

//! The twelve levels of an input set and an output set, indexed [band][channel].
template <typename Set>
Levels flatten(const Set& in, const Set& out)
{
	Levels levels{};
	for (int band = 0; band < 3; ++band)
	{
		for (int channel = 0; channel < 2; ++channel)
		{
			levels[levelIndex(band, channel, 0)] = in[band][channel];
			levels[levelIndex(band, channel, 1)] = out[band][channel];
		}
	}
	return levels;
}

//! The levels of the old layout, read one by one the way the old paintEvent() did.
template <typename T>
Levels readPerValue(T& effect)
{
	Levels levels{};
	for (int band = 0; band < 3; ++band)
	{
		for (int channel = 0; channel < 2; ++channel)
		{
			levels[levelIndex(band, channel, 0)] = effect.displayIn(band, channel);
			levels[levelIndex(band, channel, 1)] = effect.displayOut(band, channel);
		}
	}
	return levels;
}

//! The values one paint of the dialog draws.
template <typename T>
Levels readAsDialog(T& effect)
{
	if constexpr (HasMeterMailbox<T>::value)
	{
		const auto levels = effect.meterSnapshot();
		return flatten(levels.in, levels.out);
	}
	else if constexpr (HasPerValueMeters<T>::value)
	{
		return readPerValue(effect);
	}
	else
	{
		Levels levels{};
		levels.fill(std::numeric_limits<float>::quiet_NaN());
		return levels;
	}
}

//! The writer stores level n of a period (n in flatten order) into the layout's publication area.
template <typename T>
void storeLevel(T& effect, int n, float value)
{
	const int band = n / 4;
	const int channel = (n / 2) % 2;
	const bool output = n % 2 != 0;
	if constexpr (HasMeterMailbox<T>::value)
	{
		auto& slot = effect.m_meters.writeSlot();
		(output ? slot.out : slot.in)[band][channel] = value;
	}
	else if constexpr (HasPerValueMeters<T>::value)
	{
		auto& target = output ? effect.m_publishedOut : effect.m_publishedIn;
		target[band][channel].store(value, std::memory_order_relaxed);
	}
}

//! The writer stores levels [first, last) of a new period whose level n is base + n.
template <typename T>
void storeLevels(T& effect, int first, int last, float base)
{
	for (int n = first; n < last; ++n)
	{
		storeLevel(effect, n, base + static_cast<float>(n));
	}
}

//! The writer finishes the period: all twelve stores, then (mailbox only) the publishing exchange.
template <typename T>
void completePublication(T& effect, float base)
{
	storeLevels(effect, 0, LevelCount, base);
	if constexpr (HasMeterMailbox<T>::value)
	{
		effect.m_meters.publish();
	}
}

//! The set a new period with the given base publishes.
Levels newPeriod(float base)
{
	Levels levels{};
	for (int n = 0; n < LevelCount; ++n)
	{
		levels[static_cast<std::size_t>(n)] = base + static_cast<float>(n);
	}
	return levels;
}

//! The first k in 1..11 at which a paint, after the writer stored levels [0, k)
//! of the new period, does not equal the previous period's set; -1 if none.
template <typename T>
int firstMixedPaint(T& effect, const Levels& previous)
{
	for (int k = 1; k < LevelCount; ++k)
	{
		storeLevels(effect, 0, k, NewBase);
		if (readAsDialog(effect) != previous) { return k; }
	}
	return -1;
}

bool hasNaN(const Levels& levels)
{
	for (const float level : levels)
	{
		if (std::isnan(level)) { return true; }
	}
	return false;
}

bool allEqual(const Levels& levels, float value)
{
	for (const float level : levels)
	{
		if (level != value) { return false; }
	}
	return true;
}

} // namespace

class LommMeterSnapshotTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase();
	void cleanupTestCase();
	void aPaintDuringPublicationSeesOnePeriod();
	void aPeriodPublishesItsFinalMeterLevels();
	void theSnapshotIsNotTheWorkingState();
	void theRateResetPublishesOneSet();
	void theWriterLappingTheReaderStillShowsOnePeriod();
	void theHandOffIsLockFree();
};

void LommMeterSnapshotTest::initTestCase()
{
	// The effect reads the engine (output sample rate) when it is constructed.
	lmms::Engine::init(true);
	QVERIFY2(lmms::Engine::audioEngine() != nullptr, "engine failed to initialise");
	QVERIFY2(lmms::Engine::audioEngine()->audioDev() != nullptr, "the engine has no audio device");
}

void LommMeterSnapshotTest::cleanupTestCase()
{
	lmms::Engine::destroy();
}

void LommMeterSnapshotTest::aPaintDuringPublicationSeesOnePeriod()
{
	auto* const engine = lmms::Engine::audioEngine();
	const RestoreEngineRate restore{engine, engine->outputSampleRate()};

	setEngineRate(engine, 48000);
	lmms::LOMMEffect effect(nullptr, nullptr);
	render(effect, ShortBlock);
	const Levels periodA = readAsDialog(effect);
	QVERIFY2(!hasNaN(periodA), "the layout under test exposes no meter levels");

	// The writer is stopped after k of the twelve stores of the next period.
	const int mixedAt = firstMixedPaint(effect, periodA);
	QVERIFY2(mixedAt == -1, qPrintable(QStringLiteral(
		"a paint after %1 of 12 stores of the next period drew levels that are not period A's").arg(mixedAt)));

	completePublication(effect, NewBase);
	QVERIFY2(readAsDialog(effect) == newPeriod(NewBase), "the completed publication did not reach the paint");
}

void LommMeterSnapshotTest::aPeriodPublishesItsFinalMeterLevels()
{
	auto* const engine = lmms::Engine::audioEngine();
	const RestoreEngineRate restore{engine, engine->outputSampleRate()};

	setEngineRate(engine, 48000);
	lmms::LOMMEffect effect(nullptr, nullptr);
	render(effect, ShortBlock);

	// The period moved the working levels off their reset value, so the
	// comparison below is not satisfied by two untouched resets.
	QVERIFY2(effect.m_displayIn[0][0] != lmms::LOMM_MIN_FLOOR, "the period left the meters at their reset value");
	QVERIFY(readAsDialog(effect) == flatten(effect.m_displayIn, effect.m_displayOut));
}

void LommMeterSnapshotTest::theSnapshotIsNotTheWorkingState()
{
	auto* const engine = lmms::Engine::audioEngine();
	const RestoreEngineRate restore{engine, engine->outputSampleRate()};

	setEngineRate(engine, 48000);
	lmms::LOMMEffect effect(nullptr, nullptr);
	render(effect, ShortBlock);
	const Levels snapshot = readAsDialog(effect);

	// The audio thread writes the working levels mid-period.
	effect.m_displayIn[1][0] += 6.f;
	effect.m_displayOut[1][0] -= 6.f;
	QVERIFY2(readAsDialog(effect) == snapshot, "what the dialog draws aliases the audio thread's working levels");
}

void LommMeterSnapshotTest::theRateResetPublishesOneSet()
{
	auto* const engine = lmms::Engine::audioEngine();
	const RestoreEngineRate restore{engine, engine->outputSampleRate()};

	setEngineRate(engine, 48000);
	lmms::LOMMEffect effect(nullptr, nullptr);
	render(effect, ShortBlock);

	// The sample-rate handler resets the working levels and publishes them.
	setEngineRate(engine, 44100);
	QVERIFY2(allEqual(readAsDialog(effect), lmms::LOMM_MIN_FLOOR), "the rate reset did not publish the reset levels");
}

void LommMeterSnapshotTest::theWriterLappingTheReaderStillShowsOnePeriod()
{
	auto* const engine = lmms::Engine::audioEngine();
	const RestoreEngineRate restore{engine, engine->outputSampleRate()};

	setEngineRate(engine, 48000);
	lmms::LOMMEffect effect(nullptr, nullptr);
	render(effect, ShortBlock);

	// The audio thread publishes three periods while the dialog does not paint
	// (a hidden or stalled window); the next paint shows the newest whole one.
	completePublication(effect, NewBase);
	completePublication(effect, 2 * NewBase);
	completePublication(effect, 3 * NewBase);
	const Levels newest = readAsDialog(effect);
	QVERIFY2(newest == newPeriod(3 * NewBase), "after the writer lapped the reader the paint is not the newest period");

	// The writer is now filling the slot the reader gave back: still invisible.
	QCOMPARE(firstMixedPaint(effect, newest), -1);
}

void LommMeterSnapshotTest::theHandOffIsLockFree()
{
	QVERIFY2(HasMeterMailbox<lmms::LOMMEffect>::value, "the effect has no single-writer/single-reader meter mailbox");
	QVERIFY(std::atomic<std::uint8_t>::is_always_lock_free);
}

QTEST_MAIN( LommMeterSnapshotTest )

#include "LommMeterSnapshotTest.moc"
