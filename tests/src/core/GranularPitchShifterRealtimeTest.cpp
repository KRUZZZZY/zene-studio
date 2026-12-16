/*
 * GranularPitchShifterRealtimeTest.cpp - sample-rate handoff regression test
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
 * You should have received a copy of the GNU General Public License
 * along with this program (see COPYING); if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <QtTest>

#include <QDomDocument>
#include <QLibrary>
#include <QPointer>
#include <QTimer>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <numbers>
#include <thread>

#include "AllocationProbe.h"
#include "AudioBus.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "Effect.h"
#include "GranularPitchShifterEffect.h"
#include "Plugin.h"
#include "RealtimeScope.h"
#include "SampleFrame.h"

using namespace lmms;

namespace
{

constexpr sample_rate_t InitialRate = 44100;
constexpr sample_rate_t ChangedRate = 48000;
constexpr f_cnt_t RenderFrames = 128;
constexpr std::size_t CaptureFrames = 24000;
constexpr std::size_t IgnoreFrames = 2400;
constexpr double InputFrequency = 440.0;
constexpr double ExpectedShiftedFrequency = InputFrequency * 1.0594630943592953;

class FixedRateAudioDevice final : public AudioDevice
{
public:
	FixedRateAudioDevice(AudioEngine* engine, sample_rate_t sampleRate) :
		AudioDevice(DEFAULT_CHANNELS, engine)
	{
		setSampleRateForTesting(sampleRate);
	}

private:
	void startProcessingImpl() override {}
	void stopProcessingImpl() override {}
};

struct RenderState
{
	std::array<float, CaptureFrames> rendered{};
	std::atomic<sample_rate_t> inputRate{InitialRate};
	std::atomic<std::uint32_t> blocksProcessed{0};
	std::atomic<bool> captureAfterRateChange{false};
	std::atomic<bool> captureComplete{false};
	std::atomic<bool> stopAudio{false};
	std::size_t capturedFrames = 0;
	std::uint64_t callbackAllocations = 0;
	std::uint64_t callbackFrees = 0;
	std::uint64_t maxCallbackNanoseconds = 0;
};

void renderAudioCallbacks(Effect* effect, RenderState& state)
{
	std::array<SampleFrame, RenderFrames> samples{};
	SampleFrame* busData[1] = {samples.data()};
	AudioBus bus{busData, 1, RenderFrames};
	double phase = 0.0;
	test::resetAllocationCount();

	while (!state.stopAudio.load(std::memory_order_acquire))
	{
		const double rate = static_cast<double>(state.inputRate.load(std::memory_order_acquire));
		const double phaseStep = 2.0 * std::numbers::pi * InputFrequency / rate;
		for (f_cnt_t frame = 0; frame < RenderFrames; ++frame)
		{
			const float sample = static_cast<float>(0.5 * std::sin(phase));
			phase += phaseStep;
			if (phase >= 2.0 * std::numbers::pi) { phase -= 2.0 * std::numbers::pi; }
			samples[frame][0] = sample;
			samples[frame][1] = sample;
		}
		bus.quietChannels().reset();

		const auto callbackStart = std::chrono::steady_clock::now();
		test::tlCountAllocations = true;
		{
			RealtimeScope realtime;
			effect->processAudioBuffer(bus);
		}
		test::tlCountAllocations = false;
		const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
			std::chrono::steady_clock::now() - callbackStart).count();
		state.maxCallbackNanoseconds = std::max(state.maxCallbackNanoseconds,
			static_cast<std::uint64_t>(elapsed));
		state.blocksProcessed.fetch_add(1, std::memory_order_release);

		if (state.captureAfterRateChange.load(std::memory_order_acquire))
		{
			for (f_cnt_t frame = 0; frame < RenderFrames && state.capturedFrames < CaptureFrames; ++frame)
			{
				state.rendered[state.capturedFrames++] = samples[frame][0];
			}
			if (state.capturedFrames == CaptureFrames)
			{
				state.captureComplete.store(true, std::memory_order_release);
				state.stopAudio.store(true, std::memory_order_release);
			}
		}
	}

	state.callbackAllocations = test::tlAllocationCount;
	state.callbackFrees = test::tlFreeCount;
}

void renderOneBlock(Effect* effect, std::array<SampleFrame, RenderFrames>& samples)
{
	SampleFrame* busData[1] = {samples.data()};
	AudioBus bus{busData, 1, RenderFrames};
	bus.quietChannels().reset();
	effect->processAudioBuffer(bus);
}

} // namespace

class GranularPitchShifterRealtimeTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase();
	void cleanupTestCase();
	void sampleRateHandoffDoesNotAllocateAndKeepsPitchShift();
	void sampleRateHandoffCompletesBeforeTheNextBlock();
	void retiredBuffersAreReclaimedWithoutAnotherUpdate();
	void destructorStopsReclaimTimerFirst();
	void savedOutOfRangeValueIsBoundedByTheControlModel();

private:
	QLibrary m_plugin;
	using PluginEntry = Plugin* (*)(Model*, void*);
	PluginEntry m_pluginEntry = nullptr;
};

void GranularPitchShifterRealtimeTest::initTestCase()
{
#ifdef Q_OS_WIN
	QSKIP("a test host cannot load plugin modules on Windows; the product loads them inside zene.exe");
#endif

	Engine::init(true);
	Engine::audioEngine()->audioDev()->stopProcessing();
	Engine::audioEngine()->setAudioDevice(
		new FixedRateAudioDevice(Engine::audioEngine(), InitialRate), false);

	m_plugin.setFileName(QStringLiteral(GRANULAR_PLUGIN_PATH));
	m_plugin.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(m_plugin.load(), qPrintable(m_plugin.errorString()));
	m_pluginEntry = reinterpret_cast<PluginEntry>(m_plugin.resolve("lmms_plugin_main"));
	QVERIFY(m_pluginEntry != nullptr);
}

void GranularPitchShifterRealtimeTest::cleanupTestCase()
{
	Engine::destroy();
}

void GranularPitchShifterRealtimeTest::sampleRateHandoffDoesNotAllocateAndKeepsPitchShift()
{
	auto effect = std::unique_ptr<Effect>(
		static_cast<Effect*>(m_pluginEntry(nullptr, nullptr)));
	QVERIFY(effect != nullptr);

	RenderState state;
	std::thread audioThread([&] { renderAudioCallbacks(effect.get(), state); });

	const auto warmDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (state.blocksProcessed.load(std::memory_order_acquire) < 32 &&
		std::chrono::steady_clock::now() < warmDeadline)
	{
		std::this_thread::yield();
	}
	const bool warmed = state.blocksProcessed.load(std::memory_order_acquire) >= 32;

	Engine::audioEngine()->setAudioDevice(
		new FixedRateAudioDevice(Engine::audioEngine(), ChangedRate), false);
	state.inputRate.store(ChangedRate, std::memory_order_release);
	QCoreApplication::processEvents();
	// Changing the persisted range invokes the same control path as a UI change.
	// With the old implementation this sets the callback flag, so the next block
	// resizes the ring buffer on the audio thread and the allocation probe fails.
	QDomDocument settings;
	QVERIFY(settings.setContent(QStringLiteral(
		"<effect><GranularPitchShifterControls><range value=\"1\"/></GranularPitchShifterControls></effect>")));
	effect->loadSettings(settings.documentElement());
	state.captureAfterRateChange.store(true, std::memory_order_release);

	const auto captureDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (!state.captureComplete.load(std::memory_order_acquire) &&
		std::chrono::steady_clock::now() < captureDeadline)
	{
		std::this_thread::yield();
	}
	state.stopAudio.store(true, std::memory_order_release);
	audioThread.join();

	QVERIFY2(warmed, "the effect did not render its initial-rate blocks");
	QVERIFY2(state.captureComplete.load(std::memory_order_acquire), "the changed-rate render timed out");
	QCOMPARE(state.callbackAllocations, std::uint64_t{0});
	QCOMPARE(state.callbackFrees, std::uint64_t{0});
	QVERIFY2(state.maxCallbackNanoseconds < 100000000,
		qPrintable(QStringLiteral("callback took %1 ns").arg(state.maxCallbackNanoseconds)));

	std::size_t risingCrossings = 0;
	for (std::size_t frame = IgnoreFrames + 1; frame < CaptureFrames; ++frame)
	{
		if (state.rendered[frame - 1] <= 0.0f && state.rendered[frame] > 0.0f) { ++risingCrossings; }
	}
	const double measuredFrequency = static_cast<double>(risingCrossings) * ChangedRate /
		static_cast<double>(CaptureFrames - IgnoreFrames);
	qInfo("Granular rate handoff: callback allocations=%llu, frees=%llu, max callback=%llu ns, "
		"measured pitch=%g Hz (expected %g Hz)",
		static_cast<unsigned long long>(state.callbackAllocations),
		static_cast<unsigned long long>(state.callbackFrees),
		static_cast<unsigned long long>(state.maxCallbackNanoseconds), measuredFrequency,
		ExpectedShiftedFrequency);
	QVERIFY2(std::fabs(measuredFrequency - ExpectedShiftedFrequency) < 18.0,
		qPrintable(QStringLiteral("pitch render measured %1 Hz; expected near %2 Hz")
			.arg(measuredFrequency).arg(ExpectedShiftedFrequency)));
}

void GranularPitchShifterRealtimeTest::sampleRateHandoffCompletesBeforeTheNextBlock()
{
	// The finding's ordering, without a device thread and without the event loop: the rate is
	// injected and the blocks are rendered by hand, so a handoff that only reaches the effect
	// through a queued call is still pending when the first new-rate block runs.
	Engine::audioEngine()->setAudioDevice(
		new FixedRateAudioDevice(Engine::audioEngine(), InitialRate), false);
	QCOMPARE(Engine::audioEngine()->outputSampleRate(), InitialRate);

	auto effect = std::unique_ptr<Effect>(
		static_cast<Effect*>(m_pluginEntry(nullptr, nullptr)));
	QVERIFY(effect != nullptr);
	auto* granular = static_cast<GranularPitchShifterEffect*>(effect.get());

	std::array<SampleFrame, RenderFrames> samples{};
	renderOneBlock(granular, samples); // applies the constructor's state
	QCOMPARE(granular->m_sampleRate, static_cast<float>(InitialRate));
	QCOMPARE(granular->m_ringBuf.size(),
		static_cast<std::size_t>(static_cast<double>(InitialRate) * RangeSeconds[0]));

	// The device swap.  AudioEngine::setAudioDevice() and restoreAudioDevice() stop the
	// backend, swap the device, announce the rate and only then let audio run again
	// (src/core/AudioEngine.cpp:1420-1429 and :1446-1456); that is why every slot connected
	// to sampleRateChanged must run in the emitting thread (src/core/ProjectRenderer.cpp:265).
	Engine::audioEngine()->setAudioDevice(
		new FixedRateAudioDevice(Engine::audioEngine(), ChangedRate), false);
	QCOMPARE(Engine::audioEngine()->outputSampleRate(), ChangedRate);

	// The first block after the announce is already governed by the new rate: the grain
	// length (:145), the minimum latency (:132) and the glide coefficient (:141) are derived
	// from it, and the ring buffer must cover the chosen range at the new rate.
	renderOneBlock(granular, samples);
	QCOMPARE(granular->m_sampleRate, static_cast<float>(ChangedRate));
	QCOMPARE(granular->m_ringBuf.size(),
		static_cast<std::size_t>(static_cast<double>(ChangedRate) * RangeSeconds[0]));

	// Reconfiguration: two announces before the next block.  The pending state is replaced,
	// not dropped, so the block still runs at the newest rate.
	Engine::audioEngine()->setAudioDevice(
		new FixedRateAudioDevice(Engine::audioEngine(), InitialRate), false);
	Engine::audioEngine()->setAudioDevice(
		new FixedRateAudioDevice(Engine::audioEngine(), ChangedRate), false);
	renderOneBlock(granular, samples);
	QCOMPARE(granular->m_sampleRate, static_cast<float>(ChangedRate));
	QCOMPARE(granular->m_ringBuf.size(),
		static_cast<std::size_t>(static_cast<double>(ChangedRate) * RangeSeconds[0]));

	// Leave the shared device at the rate the other slots set up.
	Engine::audioEngine()->setAudioDevice(
		new FixedRateAudioDevice(Engine::audioEngine(), InitialRate), false);
	renderOneBlock(granular, samples);
	QCOMPARE(granular->m_sampleRate, static_cast<float>(InitialRate));
}


void GranularPitchShifterRealtimeTest::retiredBuffersAreReclaimedWithoutAnotherUpdate()
{
	auto effect = std::unique_ptr<Effect>(
		static_cast<Effect*>(m_pluginEntry(nullptr, nullptr)));
	QVERIFY(effect != nullptr);

	std::array<SampleFrame, RenderFrames> samples{};
	renderOneBlock(effect.get(), samples); // applies the constructor's 5 s buffer

	QDomDocument settings;
	QVERIFY(settings.setContent(QStringLiteral(
		"<effect><GranularPitchShifterControls><range value=\"4\"/></GranularPitchShifterControls></effect>")));
	effect->loadSettings(settings.documentElement()); // prepares the 120 s buffer off the audio thread
	renderOneBlock(effect.get(), samples); // applies it and retires the old 5 s ring buffer

	QTimer* reclaimTimer = effect->findChild<QTimer*>(
		QStringLiteral("granularRetiredBufferReclaimTimer"));
	if (reclaimTimer == nullptr)
	{
		// Earlier code used an unnamed zero-interval timer.  Find it only to report
		// the real defect (a spinning control timer), never to let the test pass.
		for (QTimer* candidate : effect->findChildren<QTimer*>())
		{
			if (candidate->isActive() && candidate->interval() == 0)
			{
				reclaimTimer = candidate;
				break;
			}
		}
	}
	QVERIFY2(reclaimTimer != nullptr,
		"no control-thread timer is scheduled to reclaim a retired ring buffer");
	QVERIFY2(reclaimTimer->isActive(), "the retired-buffer reclamation timer is not running");
	QVERIFY2(reclaimTimer->interval() > 0, "the reclamation timer must not spin the event loop");
	reclaimTimer->stop(); // fire the tick ourselves: no wall-clock waiting in this test

	// The audio thread retired a buffer during the swap above.  No further
	// sample-rate/range update follows, so only the control-thread tick can free it.
	test::resetAllocationCount();
	test::tlCountAllocations = true;
	QMetaObject::invokeMethod(reclaimTimer, "timeout", Qt::DirectConnection);
	test::tlCountAllocations = false;
	const std::uint64_t reclaimed = test::tlFreeCount;
	QVERIFY2(reclaimed > 0, "the retired ring buffer was not freed: nothing followed the swap");

	// A second tick has nothing left to reclaim and must not free anything again.
	test::resetAllocationCount();
	test::tlCountAllocations = true;
	QMetaObject::invokeMethod(reclaimTimer, "timeout", Qt::DirectConnection);
	test::tlCountAllocations = false;
	QCOMPARE(test::tlFreeCount, std::uint64_t{0});
}


void GranularPitchShifterRealtimeTest::destructorStopsReclaimTimerFirst()
{
	auto effect = std::unique_ptr<Effect>(
		static_cast<Effect*>(m_pluginEntry(nullptr, nullptr)));
	QVERIFY(effect != nullptr);

	std::array<SampleFrame, RenderFrames> samples{};
	renderOneBlock(effect.get(), samples); // applies the constructor's 5 s buffer

	QDomDocument settings;
	QVERIFY(settings.setContent(QStringLiteral(
		"<effect><GranularPitchShifterControls><range value=\"4\"/></GranularPitchShifterControls></effect>")));
	effect->loadSettings(settings.documentElement()); // prepares the 120 s buffer off the audio thread
	renderOneBlock(effect.get(), samples); // applies it and retires the old 5 s ring buffer

	QTimer* reclaimTimer = effect->findChild<QTimer*>(
		QStringLiteral("granularRetiredBufferReclaimTimer"));
	QVERIFY2(reclaimTimer != nullptr,
		"the named retired-buffer reclamation timer is missing");
	QVERIFY2(reclaimTimer->isActive(),
		"the reclamation timer must be running before destruction, otherwise this test observes nothing");
	const QPointer<QTimer> reclaimTimerGuard = reclaimTimer;

	// Qt emits QObject::destroyed() after the derived destructor body and its member
	// destructors have run, and destroys child objects only afterwards, so this
	// handler sees the timer exactly as the destructor left it: still active if the
	// body never stopped it, inactive only if the body stopped it before reclaiming.
	// No event loop, sleep or wall-clock timing is involved.
	bool destroyedObserved = false;
	bool reclaimTimerAliveAtDestroyed = false;
	bool reclaimTimerActiveAtDestroyed = false;
	QObject::connect(effect.get(), &QObject::destroyed, this, [&] {
		destroyedObserved = true;
		reclaimTimerAliveAtDestroyed = !reclaimTimerGuard.isNull();
		reclaimTimerActiveAtDestroyed =
			reclaimTimerAliveAtDestroyed && reclaimTimerGuard->isActive();
	});

	effect.reset(); // frees the prepared buffers and reclaims the retired ring buffer

	QVERIFY2(destroyedObserved, "the effect's destroyed() signal was not observed");
	QVERIFY2(reclaimTimerAliveAtDestroyed,
		"the child timer was already gone at destroyed(): Qt destroys children after "
		"this signal, so the observation point would be invalid");
	QVERIFY2(!reclaimTimerActiveAtDestroyed,
		"the reclamation timer was still active when the destructor finished freeing "
		"the prepared/retired buffers; it must be stopped before that reclaim starts");
}


void GranularPitchShifterRealtimeTest::savedOutOfRangeValueIsBoundedByTheControlModel()
{
	auto effect = std::unique_ptr<Effect>(
		static_cast<Effect*>(m_pluginEntry(nullptr, nullptr)));
	QVERIFY(effect != nullptr);

	// A malformed project can store any number for the range.  The saved value
	// must be bounded before it can become an index into RangeSeconds.
	QDomDocument settings;
	QVERIFY(settings.setContent(QStringLiteral(
		"<effect><GranularPitchShifterControls><range value=\"99\"/></GranularPitchShifterControls></effect>")));
	effect->loadSettings(settings.documentElement());

	const auto comboModels = effect->controls()->findChildren<ComboBoxModel*>();
	QCOMPARE(static_cast<int>(comboModels.size()), 1);
	QCOMPARE(comboModels.front()->value(), 4);
	QCOMPARE(comboModels.front()->maxValue(), 4);

	std::array<SampleFrame, RenderFrames> samples{};
	renderOneBlock(effect.get(), samples);
}

QTEST_GUILESS_MAIN(GranularPitchShifterRealtimeTest)

#include "GranularPitchShifterRealtimeTest.moc"
